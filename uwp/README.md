# Xbox Dev Mode UWP build

This build requires the USA Xbox 360 disc image. The build extracts `default.xex` from your image to generate game code. The image, extracted files, generated code, and signing certificate are not part of the source package.

Install Visual Studio 2022 with the UWP C++ tools, Windows SDK 10.0.26100.0, LLVM clang-cl 19, CMake, Ninja, Git, and Python. Run this from the repository root in PowerShell:

```powershell
.\uwp\build_uwp.ps1 -Compiler 'C:\path\to\clang-cl.exe' -IsoPath 'E:\BurstLimit\BurstLimit.iso'
```

The script prepares pinned dependency sources, builds the host code generator and UWP libraries, then builds `out\build\uwp-source-release\burstlimit.exe`. It checks the USA `default.xex` before code generation. To make an installable package, add `-PackagePath 'C:\path\to\BurstLimit.appx'` and optionally `-CertificateThumbprint '<thumbprint>'` for a certificate in your personal certificate store.

Install the package and its Microsoft.VCLibs.140.00 dependency through Xbox Device Portal. Assign the package the Game type in Dev Home. On first launch, place the USA disc image in `E:\BurstLimit` or `D:\developmentfiles\BurstLimit`. The installer extracts the game files beside the image in the same folder.

Put each mod in its own folder under `E:\BurstLimit\mods` or `D:\developmentfiles\BurstLimit\mods`, whichever folder contains the installed game. The Mods menu writes `mods.toml` there. Select storage at the game's title screen to load its save. Install newer UWP package revisions over the existing app to retain saves.
