"""Pad a CE application and write the stock 8-bit additive checksum."""
import sys
from pathlib import Path


def main():
    path = Path(sys.argv[1])
    payload = path.read_bytes()
    image_size = 112 * 1024
    checksum_offset = image_size - 17
    if len(payload) > checksum_offset:
        raise ValueError("CE application overlaps the checksum trailer")
    image = bytearray(image_size)
    image[:len(payload)] = payload
    image[checksum_offset] = sum(payload) & 0xff
    path.write_bytes(image)


if __name__ == "__main__":
    main()
