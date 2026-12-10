import hashlib
import mmap
import struct
import sys
from pathlib import Path


def extract(image: Path, destination: Path) -> None:
    with image.open("rb") as disc:
        with mmap.mmap(disc.fileno(), 0, access=mmap.ACCESS_READ) as contents:
            partition = next(
                (
                    offset
                    for offset in (0, 0xFB20, 0x20600, 0x2080000, 0xFD90000)
                    if contents[offset + 65536 : offset + 65556] == b"MICROSOFT*XBOX*MEDIA"
                ),
                None,
            )
            if partition is None:
                raise ValueError("Xbox 360 game partition was not found")

            root_sector = struct.unpack_from("<I", contents, partition + 65536 + 20)[0]
            root = partition + root_sector * 2048
            visited = set()
            pending = [0]
            while pending:
                ordinal = pending.pop()
                if ordinal in visited:
                    continue
                visited.add(ordinal)
                entry = root + ordinal * 4
                left, right, sector, size, attributes, name_size = struct.unpack_from(
                    "<HHIIBB", contents, entry
                )
                name = contents[entry + 14 : entry + 14 + name_size].lower()
                if name == b"default.xex" and not attributes & 0x10:
                    start = partition + sector * 2048
                    xex = contents[start : start + size]
                    digest = hashlib.sha1(xex).hexdigest()
                    if digest != "aec598f88cf51181fc377b148e0b1ad30db4485c":
                        raise ValueError(f"Unsupported default.xex SHA-1: {digest}")
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(xex)
                    print(f"Extracted {destination} ({size} bytes, SHA-1 {digest})")
                    return
                if left:
                    pending.append(left)
                if right:
                    pending.append(right)
            raise ValueError("default.xex was not found")


extract(Path(sys.argv[1]), Path(sys.argv[2]))
