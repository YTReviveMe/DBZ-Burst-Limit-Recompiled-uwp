#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <bcrypt.h>
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
#include <fileapifromapp.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#else
#include <commdlg.h>
#endif

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/filesystem/devices/disc_image_device.h>
#include <rex/filesystem/devices/disc_image_entry.h>
#include <rex/filesystem/entry.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/overlay/overlay_text.h>
#include <rex/ui/overlay/quick_menu.h>

int BurstLimitButtonStyleNow();
rex::ui::ButtonGlyphs BurstLimitGlyphsForStyle(int style);

#pragma comment(lib, "bcrypt.lib")
#if WINAPI_FAMILY != WINAPI_FAMILY_APP
#pragma comment(lib, "comdlg32.lib")
#endif

REXCVAR_DEFINE_STRING(install_iso, "", "Setup",
                      "First start without the game files: install from this disc image "
                      "instead of asking for one");

#if WINAPI_FAMILY == WINAPI_FAMILY_APP
std::filesystem::path BurstLimitFindIso() {
  for (const auto& folder : {std::filesystem::path(L"E:\\BurstLimit"),
                             std::filesystem::path(L"D:\\developmentfiles\\BurstLimit")}) {
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileExFromAppW((folder / L"*.iso").c_str(), FindExInfoBasic,
                                            &found, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) continue;
    std::filesystem::path image;
    do {
      if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        image = folder / found.cFileName;
        break;
      }
    } while (FindNextFileW(search, &found));
    FindClose(search);
    if (!image.empty()) {
      return image;
    }
  }
  return {};
}
#endif

namespace {

constexpr char kUsaXexSha1[] = "aec598f88cf51181fc377b148e0b1ad30db4485c";

std::string Sha1Hex(const uint8_t* data, size_t size) {
  uint8_t digest[20] = {};
  if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0,
                                 const_cast<uint8_t*>(data), ULONG(size), digest,
                                 sizeof(digest)))) {
    return {};
  }
  static constexpr char kHex[] = "0123456789abcdef";
  std::string hex;
  for (uint8_t byte : digest) {
    hex += kHex[byte >> 4];
    hex += kHex[byte & 15];
  }
  return hex;
}

std::string GigaBytes(uint64_t bytes) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.1f GB", double(bytes) / (1024.0 * 1024.0 * 1024.0));
  return text;
}

const rex::filesystem::Entry* FindChild(const rex::filesystem::Entry* entry,
                                        const char* name) {
  for (const auto& child : entry->children()) {
    if (_stricmp(child->name().c_str(), name) == 0) {
      return child.get();
    }
  }
  return nullptr;
}

struct CopyItem {
  const rex::filesystem::DiscImageEntry* entry;
  std::filesystem::path relative;
};

void CollectFiles(const rex::filesystem::Entry* entry, const std::filesystem::path& relative,
                  std::vector<CopyItem>& out) {
  for (const auto& child : entry->children()) {
    const std::filesystem::path path = relative / std::filesystem::u8path(child->name());
    if (child->attributes() & rex::filesystem::kFileAttributeDirectory) {
      if (relative.empty() && _stricmp(child->name().c_str(), "$SystemUpdate") == 0) {
        continue;
      }
      CollectFiles(child.get(), path, out);
    } else {
      out.push_back({static_cast<const rex::filesystem::DiscImageEntry*>(child.get()), path});
    }
  }
}

#if WINAPI_FAMILY == WINAPI_FAMILY_APP
struct DiscFile {
  std::filesystem::path path;
  uint64_t offset;
  uint32_t size;
};

class DiscReader {
 public:
  explicit DiscReader(const std::filesystem::path& path) {
    if (_wcsicmp(path.root_name().c_str(), L"D:") == 0) {
      CREATEFILE2_EXTENDED_PARAMETERS options = {};
      options.dwSize = sizeof(options);
      options.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
      options.dwFileFlags = FILE_FLAG_SEQUENTIAL_SCAN;
      source_ = CreateFile2FromAppW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    OPEN_EXISTING, &options);
      if (source_ == INVALID_HANDLE_VALUE) {
        throw winrt::hresult_error(HRESULT_FROM_WIN32(GetLastError()));
      }
      LARGE_INTEGER size = {};
      if (!GetFileSizeEx(source_, &size)) {
        const DWORD error = GetLastError();
        CloseHandle(source_);
        source_ = INVALID_HANDLE_VALUE;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(error));
      }
      size_ = size.QuadPart;
    } else {
      stream_ = OpenFile(path).OpenReadAsync().get();
      size_ = stream_.Size();
    }
  }

  ~DiscReader() {
    if (source_ != INVALID_HANDLE_VALUE) {
      CloseHandle(source_);
    }
  }

  bool Read(uint64_t offset, uint8_t* bytes, uint32_t size) const {
    if (offset > size_ || size > size_ - offset) {
      return false;
    }
    if (source_ != INVALID_HANDLE_VALUE) {
      LARGE_INTEGER position;
      position.QuadPart = offset;
      DWORD read = 0;
      return SetFilePointerEx(source_, position, nullptr, FILE_BEGIN) &&
             ReadFile(source_, bytes, size, &read, nullptr) && read == size;
    }
    winrt::Windows::Storage::Streams::DataReader reader(stream_.GetInputStreamAt(offset));
    if (reader.LoadAsync(size).get() != size) {
      return false;
    }
    reader.ReadBytes(winrt::array_view<uint8_t>(bytes, bytes + size));
    return true;
  }

  bool List(std::vector<DiscFile>& files) const {
    static constexpr uint64_t offsets[] = {0, 0xFB20, 0x20600, 0x2080000, 0xFD90000};
    uint8_t header[32] = {};
    for (uint64_t base : offsets) {
      if (!Read(base + 32 * 2048, header, sizeof(header)) ||
          std::memcmp(header, "MICROSOFT*XBOX*MEDIA", 20) != 0) {
        continue;
      }
      const uint32_t sector = Value32(header + 20);
      const uint32_t size = Value32(header + 24);
      return ReadFolder(base, sector, size, {}, files, 0);
    }
    return false;
  }

 private:
  static winrt::Windows::Storage::StorageFile OpenFile(const std::filesystem::path& path) {
    using namespace winrt::Windows::Storage;
    if (_wcsicmp(path.root_name().c_str(), L"E:") == 0) {
      for (const auto& drive : KnownFolders::RemovableDevices().GetFoldersAsync().get()) {
        if (_wcsicmp(drive.Path().c_str(), path.root_path().c_str()) == 0) {
          return drive.GetFolderAsync(path.parent_path().filename().wstring())
              .get()
              .GetFileAsync(path.filename().wstring())
              .get();
        }
      }
      throw winrt::hresult_error(E_ACCESSDENIED);
    }
    return StorageFile::GetFileFromPathAsync(path.wstring()).get();
  }

  static uint16_t Value16(const uint8_t* bytes) {
    return uint16_t(bytes[0]) | (uint16_t(bytes[1]) << 8);
  }

  static uint32_t Value32(const uint8_t* bytes) {
    return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
           (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
  }

  bool ReadFolder(uint64_t base, uint32_t sector, uint32_t size,
                  const std::filesystem::path& parent, std::vector<DiscFile>& files,
                  unsigned depth) const {
    if (depth > 32 || size < 14 || size > (32u << 20)) {
      return false;
    }
    std::vector<uint8_t> folder(size);
    if (!Read(base + uint64_t(sector) * 2048, folder.data(), size)) {
      return false;
    }
    std::vector<uint8_t> visited((size + 3) / 4);
    std::function<bool(uint16_t)> node = [&](uint16_t ordinal) {
      const size_t at = size_t(ordinal) * 4;
      if (at + 14 > size || visited[ordinal]) {
        return false;
      }
      visited[ordinal] = 1;
      const uint8_t* entry = folder.data() + at;
      const uint16_t left = Value16(entry);
      const uint16_t right = Value16(entry + 2);
      const uint32_t file_sector = Value32(entry + 4);
      const uint32_t file_size = Value32(entry + 8);
      const uint8_t attributes = entry[12];
      const uint8_t name_size = entry[13];
      if (!name_size || at + 14 + name_size > size ||
          (left && !node(left))) {
        return false;
      }
      const std::string name(reinterpret_cast<const char*>(entry + 14), name_size);
      if (name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos) {
        return false;
      }
      if (!(parent.empty() && _stricmp(name.c_str(), "$SystemUpdate") == 0)) {
        const auto path = parent / std::filesystem::u8path(name);
        if (attributes & 0x10) {
          if (file_size && !ReadFolder(base, file_sector, file_size, path, files, depth + 1)) {
            return false;
          }
        } else {
          const uint64_t offset = base + uint64_t(file_sector) * 2048;
          if (offset > size_ || file_size > size_ - offset) {
            return false;
          }
          files.push_back({path, offset, file_size});
        }
      }
      return !right || node(right);
    };
    return node(0);
  }

  winrt::Windows::Storage::Streams::IRandomAccessStreamWithContentType stream_{nullptr};
  HANDLE source_ = INVALID_HANDLE_VALUE;
  uint64_t size_ = 0;
};
#endif

class Installer final : public rex::ui::ImGuiDialog {
 public:
  Installer(rex::ui::ImGuiDrawer* drawer, std::filesystem::path target,
            std::function<void(std::filesystem::path)> done,
            std::function<void(std::function<void()>)> defer)
      : ImGuiDialog(drawer),
        target_(std::move(target)),
        done_(std::move(done)),
        defer_(std::move(defer)) {}

  void StartIfGiven() {
    const std::string image = REXCVAR_GET(install_iso);
    if (!image.empty()) {
      Start(std::filesystem::u8path(image));
    }
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
    else if (const auto found = BurstLimitFindIso(); !found.empty()) {
      Start(found);
    }
#endif
  }

  ~Installer() override {
    cancel_ = true;
    if (worker_.joinable()) {
      worker_.join();
    }
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    ImGui::SetCurrentContext(io.Ctx);
    const State state = state_.load();
    if (state == State::kDone) {
      return;
    }
    namespace text = rex::ui::overlay_text;
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const int style = BurstLimitButtonStyleNow();
    rex::ui::SetButtonGlyphs(BurstLimitGlyphsForStyle(style));
    const float frame_w = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f);
    const float u = frame_w / 1280.0f;
    const ImVec2 origin((io.DisplaySize.x - frame_w) * 0.5f,
                        (io.DisplaySize.y - frame_w * 9.0f / 16.0f) * 0.5f);
    auto at = [&](float x, float y) { return ImVec2(origin.x + x * u, origin.y + y * u); };

    draw->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 255));
    draw->AddRectFilledMultiColor(at(0, 0), at(1280, 720), IM_COL32(58, 10, 16, 255),
                                  IM_COL32(104, 26, 30, 255), IM_COL32(52, 12, 18, 255),
                                  IM_COL32(18, 4, 8, 255));
    for (int i = 0; i < 8; ++i) {
      draw->AddCircleFilled(at(940, 300), (360.0f - 40.0f * float(i)) * u,
                            IM_COL32(170, 70, 70, 7), 96);
    }
    if (rex::ui::QuickMenuDialog::IsOpen()) {
      pad_seen_ = false;
      return;
    }

    auto outlined = [&](float size, ImVec2 pos, ImU32 color, const char* value) {
      const float o = std::max(1.5f, size * 0.06f);
      for (const ImVec2 d : {ImVec2(-o, 0), ImVec2(o, 0), ImVec2(0, -o), ImVec2(0, o),
                             ImVec2(-o, -o), ImVec2(o, -o), ImVec2(-o, o), ImVec2(o, o)}) {
        text::Draw(draw, size, ImVec2(pos.x + d.x, pos.y + d.y), IM_COL32(30, 6, 10, 255), value);
      }
      text::Draw(draw, size, pos, color, value);
    };
    {
      const float big_size = 74.0f * u, mid_size = 64.0f * u, small_size = 30.0f * u;
      const float right = 1240.0f;
      const ImVec2 a = text::Measure(big_size, "DRAGON BALL Z");
      const ImVec2 b = text::Measure(mid_size, "BURST LIMIT");
      const ImVec2 c = text::Measure(small_size, "RECOMPILED");
      outlined(big_size, at(right - a.x / u, 30.0f), IM_COL32(255, 214, 40, 255), "DRAGON BALL Z");
      outlined(mid_size, at(right - b.x / u, 30.0f + a.y / u - 6.0f), IM_COL32(236, 190, 90, 255),
               "BURST LIMIT");
      outlined(small_size, at(right - c.x / u, 30.0f + (a.y + b.y) / u - 6.0f),
               IM_COL32(255, 255, 255, 255), "RECOMPILED");
    }

    std::string help, detail;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      detail = message_;
    }

    const float x0 = 86.0f, x1 = 616.0f, y0 = 60.0f;
    const float first_row = y0 + 30.0f, pitch = 42.0f, bar = 38.0f, item = 26.0f;
    const bool working = state == State::kWorking;
    const int rows = working ? 1 : 2;
    const float y1 = first_row + float(rows) * pitch + (working ? 58.0f : 22.0f);
    const float radius = 14.0f * u;
    draw->AddRectFilledMultiColor(at(x0, y0 + 14.0f), at(x1, y1 - 14.0f),
                                  IM_COL32(16, 6, 10, 245), IM_COL32(16, 6, 10, 245),
                                  IM_COL32(64, 10, 98, 245), IM_COL32(64, 10, 98, 245));
    draw->AddRectFilled(at(x0, y0), at(x1, y0 + 28.0f), IM_COL32(16, 6, 10, 245), radius,
                        ImDrawFlags_RoundCornersTop);
    draw->AddRectFilled(at(x0, y1 - 28.0f), at(x1, y1), IM_COL32(64, 10, 98, 245), radius,
                        ImDrawFlags_RoundCornersBottom);
    auto highlight = [&](float top) {
      const float mid = x0 + (x1 - x0) * 0.45f;
      draw->AddRectFilledMultiColor(at(x0 + 3.0f, top), at(mid, top + bar),
                                    IM_COL32(150, 120, 214, 255), IM_COL32(89, 47, 131, 255),
                                    IM_COL32(89, 47, 131, 255), IM_COL32(150, 120, 214, 255));
      draw->AddRectFilledMultiColor(at(mid, top), at(x1 - 3.0f, top + bar),
                                    IM_COL32(89, 47, 131, 255), IM_COL32(54, 9, 85, 120),
                                    IM_COL32(54, 9, 85, 120), IM_COL32(89, 47, 131, 255));
    };
    auto row_text = [&](float top, const char* value, ImU32 color) {
      const ImVec2 size = text::Measure(item * u, value);
      outlined(item * u, ImVec2(at(x0 + 24.0f, 0).x, at(0, top).y + (bar * u - size.y) * 0.5f),
               color, value);
    };

    int activated = -1;
    const bool menu_open = rex::ui::QuickMenuDialog::IsOpen();
    if (working) {
      const uint64_t total = total_.load();
      const uint64_t done = done_bytes_.load();
      const float fraction = total ? float(double(done) / double(total)) : 0.0f;
      highlight(first_row);
      char line[96];
      std::snprintf(line, sizeof(line), "Installing...  %d%%", int(fraction * 100.0f));
      row_text(first_row, line, IM_COL32(255, 255, 255, 255));
      const ImVec2 track_min = at(x0 + 24.0f, first_row + pitch + 6.0f);
      const ImVec2 track_max = at(x1 - 24.0f, first_row + pitch + 26.0f);
      draw->AddRectFilled(track_min, track_max, IM_COL32(18, 4, 32, 255), 8.0f * u);
      if (fraction > 0.0f) {
        draw->AddRectFilledMultiColor(
            track_min, ImVec2(track_min.x + (track_max.x - track_min.x) * std::min(fraction, 1.0f),
                              track_max.y),
            IM_COL32(255, 220, 60, 255), IM_COL32(255, 150, 10, 255),
            IM_COL32(255, 150, 10, 255), IM_COL32(255, 220, 60, 255));
      }
      draw->AddRect(track_min, track_max, IM_COL32(194, 180, 142, 160), 8.0f * u, 0, 1.5f * u);
      help = "Installing the game files: " + GigaBytes(done) + " of " + GigaBytes(total) +
             ". This only happens once.";
    } else {
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
      const char* labels[2] = {state == State::kError ? "Check .iso..." : "Install from .iso...",
                               "Quit"};
#else
      const char* labels[2] = {state == State::kError ? "Choose another .iso..." : "Choose .iso...",
                               "Quit"};
#endif
      const rex::ui::QuickMenuDialog::PadState pads = rex::ui::ReadGamepadsBeforeGame();
      uint16_t buttons = pads.buttons;
      if (pads.thumb_ly > 16000) buttons |= 0x0001;
      if (pads.thumb_ly < -16000) buttons |= 0x0002;
      const uint16_t pressed = pad_seen_ ? uint16_t(buttons & ~pad_buttons_) : 0;
      pad_buttons_ = buttons;
      pad_seen_ = true;
      if (!menu_open && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) ||
                         ImGui::IsKeyPressed(ImGuiKey_UpArrow) || (pressed & 0x0003))) {
        selected_ = 1 - selected_;
      }
      for (int row = 0; row < 2; ++row) {
        const float top = first_row + float(row) * pitch;
        const ImVec2 min = at(x0 + 3.0f, top), max = at(x1 - 3.0f, top + bar);
        const bool hover = io.MousePos.x >= min.x && io.MousePos.x < max.x &&
                           io.MousePos.y >= min.y && io.MousePos.y < max.y;
        if (!menu_open && hover && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
          selected_ = row;
        }
        if (!menu_open && hover && io.MouseClicked[0]) {
          activated = row;
        }
        if (selected_ == row) {
          highlight(top);
        }
        row_text(top, labels[row], IM_COL32(255, 255, 255, 255));
      }
      if (!menu_open && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                         ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                         (pressed & (0x1000 | 0x0010)))) {
        activated = selected_;
      }
      if (selected_ == 0) {
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
        help = "Put the USA .iso in E:\\BurstLimit or D:\\developmentfiles\\BurstLimit, "
               "then press A. About 3.3 GB is extracted beside the .iso.";
#else
        help = "The game files weren't found. Choose your Dragon Ball Z: Burst Limit (USA) "
               "Xbox 360 disc image (.iso): its files are copied next to burstlimit.exe "
               "(about 3.3 GB). This only happens once, and the .iso isn't changed.";
#endif
      } else {
        help = "Close the game.";
      }
    }
    draw->AddRect(at(x0, y0), at(x1, y1), IM_COL32(194, 180, 142, 255), radius, 0, 3.0f * u);

    const float band_top = 516.0f, band_bottom = 680.0f;
    draw->AddRectFilled(at(0, band_top - 6.0f), at(1280, band_top - 3.0f),
                        IM_COL32(255, 255, 255, 200));
    draw->AddRectFilledMultiColor(at(0, band_top), at(1280, band_bottom),
                                  IM_COL32(10, 3, 12, 235), IM_COL32(10, 3, 12, 235),
                                  IM_COL32(86, 24, 98, 235), IM_COL32(86, 24, 98, 235));
    const float help_size = 24.0f * u;
    text::Draw(draw, help_size, at(104.0f, 532.0f), IM_COL32(255, 255, 255, 255), help,
               1070.0f * u);
    if (!detail.empty() && state != State::kChoose) {
      text::Draw(draw, 20.0f * u, at(104.0f, 604.0f),
                 state == State::kError ? IM_COL32(255, 130, 120, 255) : IM_COL32(200, 180, 230, 255),
                 detail, 1070.0f * u);
    }
    if (!working) {
      const float prompt = 26.0f * u, r = 13.0f * u;
      const ImVec2 select_size = text::Measure(prompt, "Select");
      const ImVec2 confirm_size = text::Measure(prompt, "Confirm");
      const float total = 2.0f * r * 2.0f + 6.0f * u + select_size.x + 18.0f * u + 2.0f * r +
                          6.0f * u + confirm_size.x;
      float px = at(1200.0f, 0).x - total;
      const float mid = at(0, 654.0f).y;
      for (int i = 0; i < 2; ++i) {
        const float cx = px + r + float(i) * 2.0f * r, h = r * 0.9f;
        const ImU32 yellow = IM_COL32(255, 222, 0, 255);
        if (i == 0) {
          draw->AddTriangleFilled(ImVec2(cx, mid - h), ImVec2(cx + h * 0.8f, mid + h * 0.2f),
                                  ImVec2(cx - h * 0.8f, mid + h * 0.2f), yellow);
          draw->AddRectFilled(ImVec2(cx - h * 0.3f, mid), ImVec2(cx + h * 0.3f, mid + h), yellow);
        } else {
          draw->AddTriangleFilled(ImVec2(cx, mid + h), ImVec2(cx - h * 0.8f, mid - h * 0.2f),
                                  ImVec2(cx + h * 0.8f, mid - h * 0.2f), yellow);
          draw->AddRectFilled(ImVec2(cx - h * 0.3f, mid - h), ImVec2(cx + h * 0.3f, mid), yellow);
        }
      }
      px += 4.0f * r + 6.0f * u;
      outlined(prompt, ImVec2(px, mid - select_size.y * 0.5f), IM_COL32(255, 255, 255, 255),
               "Select");
      px += select_size.x + 18.0f * u;
      const ImVec2 c(px + r, mid);
      if (style == 1) {
        draw->AddCircleFilled(c, r, IM_COL32(34, 38, 46, 255), 32);
        draw->AddCircle(c, r - 0.75f, IM_COL32(92, 100, 114, 255), 32, 1.5f);
        const float k = r * 0.46f, t = std::max(1.5f, r * 0.15f);
        draw->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), IM_COL32(124, 178, 236, 255), t);
        draw->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), IM_COL32(124, 178, 236, 255), t);
      } else {
        draw->AddCircleFilled(c, r, style == 2 ? IM_COL32(58, 60, 66, 255) : IM_COL32(22, 150, 62, 255), 32);
        const char* letter = style == 2 ? "B" : "A";
        const ImVec2 ls = text::Measure(r * 1.27f, letter);
        text::Draw(draw, r * 1.27f, ImVec2(c.x - ls.x * 0.5f, c.y - ls.y * 0.5f),
                   IM_COL32(255, 255, 255, 255), letter);
      }
      px += 2.0f * r + 6.0f * u;
      outlined(prompt, ImVec2(px, mid - confirm_size.y * 0.5f), IM_COL32(255, 255, 255, 255),
               "Confirm");
    }
    const std::string version = std::string("Recompiled ") + BURSTLIMIT_VERSION;
    text::Draw(draw, 18.0f * u, at(14.0f, 694.0f), IM_COL32(255, 255, 255, 150), version);
    if (activated == 0) {
      defer_([this] { ChooseImage(); });
    } else if (activated == 1) {
      ExitProcess(0);
    }
  }

 private:
  enum class State { kChoose, kWorking, kError, kDone };
  uint16_t pad_buttons_ = 0;
  bool pad_seen_ = false;

  void ChooseImage() {
    if (choosing_ || state_ == State::kWorking) {
      return;
    }
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
    const auto image = BurstLimitFindIso();
    if (image.empty()) {
      Fail("Put the USA Burst Limit disc image in E:\\BurstLimit or "
           "D:\\developmentfiles\\BurstLimit, then choose again.");
    } else {
      Start(image);
    }
#else
    choosing_ = true;
    wchar_t file[MAX_PATH * 4] = {};
    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFilter = L"Xbox 360 disc image (*.iso)\0*.iso\0All files\0*.*\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = DWORD(std::size(file));
    dialog.lpstrTitle = L"Select your Dragon Ball Z: Burst Limit (USA) disc image";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    const bool picked = GetOpenFileNameW(&dialog) != 0;
    choosing_ = false;
    if (picked) {
      Start(std::filesystem::path(file));
    }
#endif
  }

  void Start(const std::filesystem::path& image) {
    if (worker_.joinable()) {
      worker_.join();
    }
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
    target_ = image.parent_path();
#endif
    total_ = 0;
    done_bytes_ = 0;
    SetMessage("Reading the disc image...");
    state_ = State::kWorking;
    worker_ = std::thread([this, image] { Install(image); });
  }

  void SetMessage(std::string message) {
    std::lock_guard<std::mutex> lock(mutex_);
    message_ = std::move(message);
  }

  void Fail(std::string message) {
    REXLOG_ERROR("Install: {}", message);
    SetMessage(std::move(message));
    state_ = State::kError;
  }

#if WINAPI_FAMILY == WINAPI_FAMILY_APP
  void InstallUwp(const std::filesystem::path& image) {
    try {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      DiscReader disc(image);
      std::vector<DiscFile> files;
      if (!disc.List(files)) {
        Fail("This file isn't a readable Xbox 360 disc image.");
        return;
      }
      const auto xex = std::find_if(files.begin(), files.end(), [](const DiscFile& file) {
        return _stricmp(file.path.generic_string().c_str(), "default.xex") == 0;
      });
      if (xex == files.end()) {
        Fail("This disc image has no default.xex.");
        return;
      }
      std::vector<uint8_t> xex_bytes(xex->size);
      if (!disc.Read(xex->offset, xex_bytes.data(), xex->size)) {
        Fail("Couldn't read default.xex from the disc image.");
        return;
      }
      const auto sha1 = Sha1Hex(xex_bytes.data(), xex_bytes.size());
      if (sha1 != kUsaXexSha1) {
        REXLOG_ERROR("Install: default.xex SHA-1 {} (size {})", sha1, xex->size);
        Fail("This isn't the Dragon Ball Z: Burst Limit USA disc.");
        return;
      }
      const auto xex_path = xex->path;
      std::stable_sort(files.begin(), files.end(), [&](const DiscFile& a, const DiscFile& b) {
        if ((a.path == xex_path) != (b.path == xex_path)) {
          return b.path == xex_path;
        }
        return a.offset < b.offset;
      });
      uint64_t total = 0;
      for (const auto& file : files) {
        total += file.size;
      }
      total_ = total;
      std::error_code error;
      const auto space = std::filesystem::space(target_, error);
      if (!error && space.available < total + (64ull << 20)) {
        Fail("The game needs " + GigaBytes(total) + " of free space beside the .iso.");
        return;
      }
      std::vector<uint8_t> buffer(8u << 20);
      for (const auto& file : files) {
        if (cancel_) {
          return;
        }
        SetMessage(file.path.generic_string());
        const auto path = target_ / file.path;
        auto parent = target_;
        for (const auto& part : file.path.parent_path()) {
          parent /= part;
          if (!CreateDirectoryFromAppW(parent.c_str(), nullptr) &&
              GetLastError() != ERROR_ALREADY_EXISTS) {
            Fail("Couldn't create " + file.path.generic_string());
            return;
          }
        }
        CREATEFILE2_EXTENDED_PARAMETERS options = {};
        options.dwSize = sizeof(options);
        options.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
        options.dwFileFlags = FILE_FLAG_SEQUENTIAL_SCAN;
        HANDLE out = CreateFile2FromAppW(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS,
                                         &options);
        if (out == INVALID_HANDLE_VALUE) {
          Fail("Couldn't write " + file.path.generic_string());
          return;
        }
        bool copied = true;
        uint64_t remaining = file.size;
        uint64_t offset = file.offset;
        while (remaining && !cancel_) {
          const DWORD chunk = DWORD(std::min<uint64_t>(remaining, buffer.size()));
          DWORD written = 0;
          if (!disc.Read(offset, buffer.data(), chunk) ||
              !WriteFile(out, buffer.data(), chunk, &written, nullptr) || written != chunk) {
            Fail("Couldn't copy " + file.path.generic_string());
            copied = false;
            break;
          }
          offset += chunk;
          remaining -= chunk;
          done_bytes_ += chunk;
        }
        CloseHandle(out);
        if (!copied || cancel_) {
          DeleteFileFromAppW(path.c_str());
          return;
        }
      }
      REXLOG_INFO("Install: {} files, {} copied to {}", files.size(), GigaBytes(total),
                  target_.string());
      state_ = State::kDone;
      defer_([this] {
        auto done = done_;
        auto target = target_;
        done(target);
      });
    } catch (const winrt::hresult_error& error) {
      REXLOG_ERROR("Install: Windows storage error {:#x}", uint32_t(error.code()));
      if (_wcsicmp(image.root_name().c_str(), L"D:") == 0 &&
          error.code() == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)) {
        Fail("Xbox denied access to D:. Use E:\\BurstLimit or check D: permissions.");
      } else {
        Fail("Couldn't access the disc image or its game folder.");
      }
    }
  }
#endif

  void Install(const std::filesystem::path& image) {
    REXLOG_INFO("Install: from {}", image.string());
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
    InstallUwp(image);
#else
    rex::filesystem::DiscImageDevice disc("\\Device\\BurstLimitInstall", image);
    if (!disc.Initialize() || !disc.root()) {
      Fail("This file isn't an Xbox 360 disc image.");
      return;
    }
    const auto* xex = static_cast<const rex::filesystem::DiscImageEntry*>(
        FindChild(disc.root(), "default.xex"));
    if (!xex) {
      Fail("This disc image has no default.xex - it isn't an Xbox 360 game disc.");
      return;
    }
    const uint8_t* xex_data = xex->mmap()->data() + xex->data_offset();
    const std::string sha1 = Sha1Hex(xex_data, xex->data_size());
    if (sha1 != kUsaXexSha1) {
      REXLOG_ERROR("Install: default.xex SHA-1 {} (size {})", sha1, xex->data_size());
      Fail("This isn't the Dragon Ball Z: Burst Limit USA (NTSC-U) disc. The recompilation "
           "only works with the USA version.");
      return;
    }

    std::vector<CopyItem> files;
    CollectFiles(disc.root(), {}, files);
    std::stable_sort(files.begin(), files.end(), [xex](const CopyItem& a, const CopyItem& b) {
      if ((a.entry == xex) != (b.entry == xex)) {
        return b.entry == xex;
      }
      return a.entry->data_offset() < b.entry->data_offset();
    });
    uint64_t total = 0;
    for (const CopyItem& item : files) {
      total += item.entry->data_size();
    }
    total_ = total;

    std::error_code error;
    std::filesystem::create_directories(target_, error);
    const auto space = std::filesystem::space(target_, error);
    if (!error && space.available < total + (64ull << 20)) {
      Fail("Not enough free space next to burstlimit.exe: the game needs " + GigaBytes(total) +
           ", " + GigaBytes(space.available) + " is free.");
      return;
    }

#if WINAPI_FAMILY == WINAPI_FAMILY_APP
    CREATEFILE2_EXTENDED_PARAMETERS source_options = {};
    source_options.dwSize = sizeof(source_options);
    source_options.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    source_options.dwFileFlags = FILE_FLAG_SEQUENTIAL_SCAN;
    HANDLE source = CreateFile2(image.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                OPEN_EXISTING, &source_options);
#else
    HANDLE source = CreateFileW(image.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
#endif
    if (source == INVALID_HANDLE_VALUE) {
      Fail("Couldn't open the disc image.");
      return;
    }
    std::vector<uint8_t> buffer(8u << 20);
    bool ok = true;
    for (const CopyItem& item : files) {
      if (cancel_) {
        ok = false;
        break;
      }
      SetMessage(item.relative.generic_string());
      const std::filesystem::path path = target_ / item.relative;
      std::filesystem::create_directories(path.parent_path(), error);
#if WINAPI_FAMILY == WINAPI_FAMILY_APP
      CREATEFILE2_EXTENDED_PARAMETERS output_options = {};
      output_options.dwSize = sizeof(output_options);
      output_options.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
      output_options.dwFileFlags = FILE_FLAG_SEQUENTIAL_SCAN;
      HANDLE out = CreateFile2(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, &output_options);
#else
      HANDLE out = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
#endif
      if (out == INVALID_HANDLE_VALUE) {
        Fail("Couldn't write " + path.string());
        ok = false;
        break;
      }
      LARGE_INTEGER position;
      position.QuadPart = LONGLONG(item.entry->data_offset());
      SetFilePointerEx(source, position, nullptr, FILE_BEGIN);
      uint64_t left = item.entry->data_size();
      while (left && !cancel_) {
        const DWORD chunk = DWORD(std::min<uint64_t>(left, buffer.size()));
        DWORD read = 0, written = 0;
        if (!ReadFile(source, buffer.data(), chunk, &read, nullptr) || read != chunk) {
          Fail("Couldn't read the disc image (" + item.relative.generic_string() + ").");
          ok = false;
          break;
        }
        if (!WriteFile(out, buffer.data(), chunk, &written, nullptr) || written != chunk) {
          Fail("Couldn't write " + path.string() + " - is the drive full?");
          ok = false;
          break;
        }
        left -= chunk;
        done_bytes_ += chunk;
      }
      CloseHandle(out);
      if (!ok || cancel_) {
        std::filesystem::remove(path, error);
        break;
      }
    }
    CloseHandle(source);
    if (!ok || cancel_) {
      return;
    }
    std::filesystem::remove(target_ / "PUT_GAME_FILES_HERE.txt", error);
    REXLOG_INFO("Install: {} files, {} copied to {}", files.size(), GigaBytes(total),
                target_.string());
    state_ = State::kDone;
    defer_([this] {
      auto done = done_;
      auto target = target_;
      done(target);
    });
#endif
  }

  std::filesystem::path target_;
  std::function<void(std::filesystem::path)> done_;
  std::function<void(std::function<void()>)> defer_;
  std::atomic<State> state_{State::kChoose};
  std::atomic<uint64_t> total_{0};
  std::atomic<uint64_t> done_bytes_{0};
  std::atomic<bool> cancel_{false};
  bool choosing_ = false;
  int selected_ = 0;
  std::mutex mutex_;
  std::string message_;
  std::thread worker_;
};

}  // namespace

std::unique_ptr<rex::ui::ImGuiDialog> BurstLimitCreateInstaller(
    rex::ui::ImGuiDrawer* drawer, const std::filesystem::path& target,
    std::function<void(std::filesystem::path)> done,
    std::function<void(std::function<void()>)> defer) {
  auto installer = std::make_unique<Installer>(drawer, target, std::move(done), std::move(defer));
  installer->StartIfGiven();
  return installer;
}
