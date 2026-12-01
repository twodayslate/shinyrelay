"""Pack a licensed Cart Clinic bitmap into the writer's CGB graphics data."""

import argparse
from pathlib import Path
from struct import pack, unpack_from


WIDTH, HEIGHT = 160, 144
MAX_TILES = 128
FIRST_ART_TILE = 40  # cf_writer_hud.inc reserves tiles 0 through 39 for the writer font.


def read_bitmap(path):
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        raise ValueError("Expected an uncompressed 24-bit BMP")
    offset, header_size, width, height, planes, depth, compression = unpack_from("<IIiiHHI", data, 10)
    if (header_size < 40 or offset < 14 + header_size or width != WIDTH
            or abs(height) != HEIGHT or (planes, depth, compression) != (1, 24, 0)):
        raise ValueError("Expected a 160 x 144 uncompressed 24-bit BMP")
    stride = (3 * width + 3) & ~3
    if offset + stride * HEIGHT > len(data):
        raise ValueError("Bitmap pixel data is truncated")

    rows = []
    for y in range(HEIGHT):
        row_offset = offset + (HEIGHT - 1 - y if height > 0 else y) * stride
        rows.append([tuple(data[i:i + 3][::-1]) for i in range(row_offset, row_offset + 3 * WIDTH, 3)])
    return rows


def rgb555(color):
    r, g, b = ((channel * 31 + 127) // 255 for channel in color)
    return pack("<H", r | g << 5 | b << 10)


def pack_art(rows):
    palette = list(dict.fromkeys(color for row in rows for color in row))
    if len(palette) > 4:
        raise ValueError("Cart Clinic artwork must fit in one four-color CGB palette")
    palette[1:] = sorted(palette[1:], key=sum, reverse=True)  # index 1 is the footer's ink
    pixel_indices = {color: index for index, color in enumerate(palette)}
    tiles = {}
    tile_map = bytearray([FIRST_ART_TILE]) * (32 * 32)
    for y in range(0, HEIGHT, 8):
        for x in range(0, WIDTH, 8):
            tile = bytearray()
            for row in rows[y:y + 8]:
                low = high = 0
                for color in row[x:x + 8]:
                    index = pixel_indices[color]
                    low = (low << 1) | (index & 1)
                    high = (high << 1) | (index >> 1)
                tile.extend((low, high))
            tile_index = tiles.setdefault(bytes(tile), len(tiles))
            if tile_index >= MAX_TILES:
                raise ValueError("Cart Clinic artwork exceeds the writer's 128 tile slots")
            tile_map[(y // 8) * 32 + x // 8] = FIRST_ART_TILE + tile_index

    return b"".join(tiles).ljust(MAX_TILES * 16, b"\0") + tile_map + b"".join(map(rgb555, palette)).ljust(8, b"\0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bitmap", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    try:
        data = pack_art(read_bitmap(args.bitmap))
        with args.header.open("w", encoding="ascii") as out:
            out.write("/* Generated from locally supplied Cart Clinic artwork. */\n")
            out.write("#include <stdint.h>\nstatic const uint8_t cf_cart_clinic_art[] = {\n")
            for start in range(0, len(data), 16):
                out.write("    " + ", ".join(f"0x{byte:02x}" for byte in data[start:start + 16]) + ",\n")
            out.write("};\n")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
