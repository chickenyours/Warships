"""Carry authored BC3 and BC5 water-mask mips into UE's BGRA8 DDS importer."""

import hashlib
import io
import json
from pathlib import Path
import struct

from PIL import Image


ROOT = Path(__file__).resolve().parents[1] / "Assets" / "OceanV2" / "SourceMasks"
SEA = Path("system/maps/sea")
MASKS = (SEA / "FoamMapLowFreq.dds", SEA / "FoamMapHighFreq.dds", SEA / "waves_variation.dds",
         Path("spaces/01_solomon_islands/space_variation_map.dds"))


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def bgra_header(width, height, mip_count):
    header = bytearray(128)
    struct.pack_into("<4s7I", header, 0, b"DDS ", 124, 0x2100F,
                     height, width, 4 * width, 0, mip_count)
    struct.pack_into("<8I", header, 76, 32, 0x41, 0, 32,
                     0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    struct.pack_into("<I", header, 108, 0x401008)
    return header


def decode_water_mask(source):
    if len(source) < 128 or source[:4] != b"DDS ":
        raise ValueError("Expected a DDS texture")

    fourcc = source[84:88]
    if fourcc == b"DX10" and len(source) >= 148:
        dxgi_format, dimension, misc, array_size, _ = struct.unpack_from("<5I", source, 128)
        if dxgi_format not in (77, 83) or (dimension, misc, array_size) != (3, 0, 1):
            raise ValueError("Expected a single BC3_UNORM or BC5_UNORM 2D texture")
        offset = 148
    elif fourcc in (b"ATI2", b"BC5U", b"DXT5"):
        offset = 128
    else:
        raise ValueError(f"Unsupported water-mask FourCC {fourcc!r}")

    height, width = struct.unpack_from("<II", source, 12)
    mip_count, = struct.unpack_from("<I", source, 28)
    if not (width and height and mip_count == max(width, height).bit_length()):
        raise ValueError("Expected a complete authored mip chain")

    header = bytearray(source[:offset])
    decoded = bgra_header(width, height, mip_count)
    mips = []
    for level in range(mip_count):
        size = ((width + 3) // 4) * ((height + 3) // 4) * 16
        compressed = source[offset:offset + size]
        if len(compressed) != size:
            raise ValueError(f"Incomplete authored mip {level}")
        struct.pack_into("<IIIII", header, 12, height, width, size, 0, 1)
        with Image.open(io.BytesIO(header + compressed)) as image:
            pixels = image.convert("RGBA").tobytes("raw", "BGRA")
        decoded.extend(pixels)
        mips.append({"level": level, "width": width, "height": height,
                     "source_offset": offset, "bgra8_sha256": sha256(pixels)})
        offset += size
        width, height = max(1, width // 2), max(1, height // 2)

    if offset != len(source):
        raise ValueError("Unexpected bytes after authored mip chain")
    return decoded, mips


def main():
    destination = ROOT / "Decoded"
    destination.mkdir(parents=True, exist_ok=True)
    records = []
    for relative_path in MASKS:
        source_path = ROOT / relative_path
        source = source_path.read_bytes()
        decoded, mips = decode_water_mask(source)
        target = destination / source_path.name
        target.write_bytes(decoded)
        records.append({"source": source_path.relative_to(ROOT).as_posix(),
                        "source_sha256": sha256(source),
                        "decoded": target.relative_to(ROOT).as_posix(),
                        "decoded_sha256": sha256(decoded), "mips": mips})
        print(f"{target.name}: {len(mips)} authored mips, SHA-256 {sha256(decoded)}")
    (destination / "manifest.json").write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
