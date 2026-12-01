"""The builder's and player's original tank icon, drawn in code so no artwork file is needed."""
import shutil
import struct
import subprocess
import zlib
from pathlib import Path


def png(size: int = 256) -> bytes:
    """An original, simple tank icon, drawn here so no artwork file is needed."""
    pixels = bytearray()
    for y in range(size):
        pixels.append(0)
        for x in range(size):
            u, v = x / size, y / size
            color = (24, 38, 54, 255)
            if 0.18 < u < 0.82 and 0.52 < v < 0.72:
                color = (92, 128, 70, 255)                        # hull
            if 0.32 < u < 0.64 and 0.38 < v < 0.54:
                color = (110, 150, 84, 255)                       # turret
            if 0.62 < u < 0.92 and 0.43 < v < 0.48:
                color = (110, 150, 84, 255)                       # barrel
            if 0.16 < u < 0.84 and 0.70 < v < 0.80:
                color = (40, 44, 48, 255)                         # tracks
            if (0.06 > abs(v - 0.15) and 0.06 > abs(u - 0.5)):
                color = (255, 199, 102, 255)                      # star
            pixels.extend(color)
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(bytes(pixels), 9)) + chunk(b"IEND", b""))


def write_icns(destination: Path, work: Path) -> None:
    """AppIcon.icns through the system's iconutil, from PNGs drawn by png()."""
    iconset = Path(work) / "AppIcon.iconset"
    iconset.mkdir(parents=True)
    try:
        for size in (16, 32, 128, 256, 512):
            (iconset / f"icon_{size}x{size}.png").write_bytes(png(size))
            (iconset / f"icon_{size}x{size}@2x.png").write_bytes(png(size * 2))
        subprocess.run(["iconutil", "-c", "icns", str(iconset), "-o", str(destination)], check=True)
    finally:
        shutil.rmtree(iconset, ignore_errors=True)
