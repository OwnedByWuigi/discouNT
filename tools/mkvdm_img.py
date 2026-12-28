#!/usr/bin/env python3
"""
mkvdm_img.py - Build a FAT12 floppy image for the discouNT FreeDOS VDM.

The image contains:
- Boot sector (from FreeDOS kernel build or minimal FAT12 boot sector)
- KERNEL.SYS (128KB FreeDOS kernel binary)
- FREECON.COM (console driver, optional)

Usage:
    ./tools/mkvdm_img.py [-o output.img] [--boot-sesector=FILE] \
                         --kernel=FILE [--freecon=FILE]

If --boot-sector is not specified, a minimal FAT12 boot sector is generated.
"""

import argparse
import struct
import sys
from pathlib import Path

def create_minimal_boot_sector(label="DISCOUNT"):
    """Create a minimal 512-byte FAT12 boot sector."""
    sector = bytearray(512)
    
    # Jump instruction (3 bytes) - skip to BPB
    sector[0:3] = b'\xEB\x3E\x90'
    
    # OEM name (8 bytes)
    oem = b'MSDOS5.0'
    sector[3:11] = oem.ljust(8, b' ')
    
    # BIOS Parameter Block (BPB)
    sector[11:12] = struct.pack('<H', 512)          # bytes per sector
    sector[12] = 1                                   # sectors per cluster
    sector[13:15] = struct.pack('<H', 1)            # reserved sectors
    sector[15] = 2                                   # number of FATs
    sector[16:18] = struct.pack('<H', 224)          # root directory entries
    sector[18:20] = struct.pack('<H', 2880)         # total sectors (1.44MB)
    sector[20] = 0xF0                               # media descriptor (1.44MB)
    sector[21:23] = struct.pack('<H', 9)            # sectors per FAT
    sector[23:25] = struct.pack('<H', 18)           # sectors per track
    sector[25:27] = struct.pack('<H', 2)            # number of heads
    sector[27:31] = struct.pack('<I', 0)            # hidden sectors
    sector[31:35] = struct.pack('<I', 2880)         # total sectors (large)
    
    # Extended BPB
    sector[36] = 0x80                               # drive number (floppy A:)
    sector[37] = 0x00                               # reserved
    sector[38] = 0x29                               # boot signature
    sector[39:43] = struct.pack('<I', 0x12345678)  # volume ID
    label_bytes = label.encode('ascii').ljust(11, b' ')
    sector[43:54] = label_bytes                     # volume label
    sector[54:62] = b'FAT12   '                     # filesystem type
    
    # Boot code (minimal, just loads and executes)
    boot_code = bytearray([
        0xB8, 0x00, 0x60,                         # mov ax, 0x6000
        0x8E, 0xD8,                                # mov ds, ax
        0x8E, 0xC0,                                # mov es, ax
        0xBE, 0x00, 0x7C,                         # mov si, 0x7C00
        0xBF, 0x00, 0x06,                         # mov di, 0x0600
        0xB9, 0x00, 0x01,                         # mov cx, 0x100
        0xF3, 0xA4,                                # rep movsb
        0xEA, 0x00, 0x06, 0x00, 0x60,             # jmp 0x6000:0x0000
    ])
    sector[62:62+len(boot_code)] = boot_code
    
    # Boot signature
    sector[510] = 0x55
    sector[511] = 0xAA
    
    return bytes(sector)

def build_image(output_path, kernel_path, boot_sector_path=None, freecon_path=None):
    """Build a FAT12 floppy image with kernel and optional freecon."""
    
    # Read boot sector
    if boot_sector_path:
        with open(boot_sector_path, 'rb') as f:
            boot_sector = f.read()
        if len(boot_sector) < 512:
            print(f"Error: boot sector {boot_sector_path} is too small", file=sys.stderr)
            return False
        boot_sector = boot_sector[:512]
    else:
        boot_sector = create_minimal_boot_sector()
    
    # Read kernel
    with open(kernel_path, 'rb') as f:
        kernel_data = f.read()
    
    if len(kernel_data) > 128 * 1024:
        print(f"Error: kernel {kernel_path} exceeds 128KB", file=sys.stderr)
        return False
    
    # Read freecon if provided
    freecon_data = None
    if freecon_path:
        with open(freecon_path, 'rb') as f:
            freecon_data = f.read()
    
    # Calculate image size (1.44 MB = 1440 * 1024 bytes)
    image_size = 1440 * 1024
    image = bytearray(image_size)
    
    # Place boot sector
    image[0:512] = boot_sector
    
    # Place kernel at sector 1 (offset 512)
    kernel_offset = 512
    image[kernel_offset:kernel_offset + len(kernel_data)] = kernel_data
    
    # Place freecon after kernel if provided (at 128KB + 512)
    if freecon_data:
        freecon_offset = kernel_offset + 128 * 1024
        image[freecon_offset:freecon_offset + len(freecon_data)] = freecon_data
    
    # Write image
    output_path = Path(output_path)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    with open(output_path, 'wb') as f:
        f.write(image)
    
    print(f"Built VDM image: {output_path}")
    print(f"  Kernel: {kernel_path} ({len(kernel_data)} bytes)")
    if freecon_data:
        print(f"  FreeCON: {freecon_path} ({len(freecon_data)} bytes)")
    print(f"  Total size: {image_size} bytes ({image_size // 1024} KB)")
    
    return True

def main():
    parser = argparse.ArgumentParser(description="Build FAT12 floppy image for discouNT VDM")
    parser.add_argument('-o', '--output', default='build/vdm.img', help='Output image path')
    parser.add_argument('--boot-sector', help='Boot sector file (optional, generates minimal if not specified)')
    parser.add_argument('--kernel', required=True, help='KERNEL.SYS file')
    parser.add_argument('--freecon', help='FREECON.COM file (optional)')
    
    args = parser.parse_args()
    
    if not build_image(args.output, args.kernel, args.boot_sector, args.freecon):
        sys.exit(1)

if __name__ == '__main__':
    main()
