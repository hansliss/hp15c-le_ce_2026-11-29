"""Write the clean board's CRC-16/CCITT-FALSE flash trailer."""
import binascii
import sys
from pathlib import Path


def main():
    image = Path(sys.argv[1])
    data = image.read_bytes()
    if len(data) != 128 * 1024 or data[-2:] != b"\xff\xff":
        raise ValueError("Expected 128 KiB of flash with an erased checksum trailer")
    checksum = binascii.crc_hqx(data[:-2], 0xffff)
    image.write_bytes(data[:-2] + checksum.to_bytes(2, "little"))


if __name__ == "__main__":
    main()
