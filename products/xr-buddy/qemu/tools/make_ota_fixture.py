#!/usr/bin/env python3
"""Build the P5 Flash fixture for the QEMU xr872 machine (8 MiB flash-file).

Layout written (see products/xr-buddy/port/xr872_flash.h):
  0x000000  boot section header + body (AWIH, next_addr 0x8000)
  0x008000  app section header + body ("APP0" marker)     slot 0
  0x0FF000  sysinfo: blank (all 0xFF)
  0x100000  OTA cfg fdcm: seq 0 VERIFIED (image_raw_cfg 0x5555/0x9669)
  0x101000  slot 1: blank (all 0xFF)
  0x200000  scratch: blank
  0x210000  NV: blank
  0x220000  golden: blank
  0x300000  OTA source image for the guest self-test ("APP1" variant):
            same boot section + app section with different body, used as
            the bytes the guest streams into vb_ota_ops.write()

The section checksums follow the SDK rule: 16-bit little-endian word sum
(checksum16) of header == 0xFFFF and data_chksum + checksum16(body) == 0xFFFF.
The boot header priv[] carries the frozen OTA geometry:
  priv[0] = flash 0xFF (-> device 0) | ota_size 0x1000 << 8
  priv[1] = ota_addr 0x100000
  priv[2] = img_max_size 0x03fc (1020 KiB) | xz_max 0xffff << 16

Usage: make_ota_fixture.py <out.img> [--size 8388608]
"""
import argparse
import struct
import sys

MAGIC = 0x48495741  # "AWIH"
IMAGE_HEADER_SIZE = 64
FLASH_BOOT = 0x8000
OTA_ADDR = 0x100000
OTA_SIZE = 0x1000
SYSINFO_ADDR = 0x0FF000
SYSINFO_SIZE = 0x1000
SLOT1_ADDR = 0x101000
SRC_ADDR = 0x300000
MAP_SIZE = 0x400000
BOOT_ID = 0xA5FF5A00
APP_ID = 0xA5FE5A01
IMG_MAX_K = 1020
XZ_MAX_K = 0xFFFF


def checksum16(data: bytes) -> int:
    s = 0
    n = len(data)
    i = 0
    while n - i >= 4:
        w = struct.unpack_from("<I", data, i)[0]
        s = (s + (w & 0xFFFF) + (w >> 16)) & 0xFFFF
        i += 4
    while n - i >= 2:
        s = (s + struct.unpack_from("<H", data, i)[0]) & 0xFFFF
        i += 2
    if n - i:
        s = (s + data[i]) & 0xFFFF
    return s


def section_header(section_id, data, load_addr, entry, next_addr, priv):
    # section_header_t (64 bytes little-endian):
    # magic u32, version u32, header_chksum u16, data_chksum u16,
    # data_size u32, load_addr u32, entry u32, body_len u32, attribute u32,
    # next_addr u32, id u32, priv[6] u32
    hdr = bytearray(IMAGE_HEADER_SIZE)
    struct.pack_into("<II", hdr, 0, MAGIC, 4)
    data_chksum = (0xFFFF - checksum16(data)) & 0xFFFF
    struct.pack_into("<HH", hdr, 8, 0, data_chksum)
    struct.pack_into("<IIIIIII", hdr, 12, len(data), load_addr, entry,
                     len(data), 1, next_addr, section_id)
    for i in range(6):
        struct.pack_into("<I", hdr, 40 + 4 * i, priv[i] if i < len(priv) else 0xFFFFFFFF)
    hdr_chksum = (0xFFFF - checksum16(hdr)) & 0xFFFF
    struct.pack_into("<H", hdr, 8, hdr_chksum)
    assert checksum16(hdr) == 0xFFFF
    return bytes(hdr) + data


def build_image(app_tag: bytes) -> bytes:
    boot_priv = [
        (OTA_SIZE << 8) | 0xFF,  # ota_flash 0xFF (fallback to flash 0)
        OTA_ADDR,
        (XZ_MAX_K << 16) | IMG_MAX_K,
        0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF,
    ]
    boot_body = b"BOOTP5" + b"\x00" * 57
    boot = section_header(BOOT_ID, boot_body, 0x00268000, 0x00268101,
                          FLASH_BOOT, boot_priv)
    app_body = app_tag + bytes((i * 7 + 3) & 0xFF for i in range(192))
    app = section_header(APP_ID, app_body, 0x00201000, 0x00201101,
                         0xFFFFFFFF, [0xFFFFFFFF] * 6)
    img = bytearray(FLASH_BOOT + len(app))
    img[0:len(boot)] = boot
    img[FLASH_BOOT:FLASH_BOOT + len(app)] = app
    return bytes(img)


def ota_cfg_area() -> bytes:
    """fdcm record holding image_raw_cfg_t {raw_seq=0x5555, raw_state=0x9669}."""
    data = struct.pack("<HH", 0x5555, 0x9669)
    bitmap_size = (OTA_SIZE - 8 - 1) // (len(data) * 8 + 1) + 1
    area = bytearray(OTA_SIZE)
    for i in range(OTA_SIZE):
        area[i] = 0xFF
    struct.pack_into("<IHH", area, 0, 0xA55A5AA5, bitmap_size, len(data))
    area[8] = 0xFE
    start = 8 + bitmap_size
    area[start:start + len(data)] = data
    return bytes(area)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--size", type=lambda x: int(x, 0), default=8 * 1024 * 1024)
    args = ap.parse_args()
    if args.size < MAP_SIZE:
        print("flash size must cover the frozen map", file=sys.stderr)
        return 2
    flash = bytearray(b"\xFF" * args.size)
    img0 = build_image(b"APP0")
    img1 = build_image(b"APP1")
    flash[0:len(img0)] = img0
    flash[SYSINFO_ADDR:SYSINFO_ADDR + SYSINFO_SIZE] = b"\xFF" * SYSINFO_SIZE
    cfg = ota_cfg_area()
    flash[OTA_ADDR:OTA_ADDR + OTA_SIZE] = cfg
    flash[SRC_ADDR:SRC_ADDR + len(img1)] = img1
    with open(args.out, "wb") as f:
        f.write(flash)
    print("wrote %s: %d bytes, img0 %d, img1 %d at 0x%x"
          % (args.out, len(flash), len(img0), len(img1), SRC_ADDR))
    return 0



if __name__ == "__main__":
    sys.exit(main())
