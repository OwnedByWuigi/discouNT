#!/bin/bash
#
# configure.sh - Install build dependencies for discouNT on Debian/Ubuntu
#
# Usage: ./configure.sh
#

set -e

echo "discouNT build environment setup"
echo "================================="
echo

# Check if running on Debian/Ubuntu
if ! command -v apt-get >/dev/null 2>&1; then
    echo "Error: This script requires apt-get (Debian/Ubuntu)"
    exit 1
fi

# Detect if we're on Debian (not Ubuntu)
if grep -qi debian /etc/os-release 2>/dev/null && ! grep -qi ubuntu /etc/os-release 2>/dev/null; then
    SKIP_PPA=1
fi

# Check for and fix any broken packages from previous runs
if dpkg --audit 2>/dev/null | grep -qE "(gcc|libnewlib|libi86|binutils)-ia16-elf"; then
    echo "Detected broken ia16-elf packages from previous run"
    echo "Cleaning up..."
    sudo dpkg --remove --force-remove-reinstreq gcc-ia16-elf 2>/dev/null || true
    sudo dpkg --remove --force-remove-reinstreq libnewlib-ia16-elf 2>/dev/null || true
    sudo dpkg --remove --force-remove-reinstreq libi86-ia16-elf 2>/dev/null || true
    sudo dpkg --remove --force-remove-reinstreq binutils-ia16-elf 2>/dev/null || true
    sudo apt-get install -f -y || true
fi

# Update package list
echo "Updating package list..."
sudo apt-get update

# Install basic build tools
echo "Installing build tools..."
sudo apt-get install -y \
    build-essential \
    gcc \
    flex \
    bison \
    nasm \
    upx-ucl

# Install ISO creation tools
# grub-pc-bin provides the i386-pc GRUB modules needed for BIOS-bootable
# ISOs (without it, grub-mkrescue only produces EFI ISOs and SeaBIOS-based
# VMs fail with "Could not read from CDROM (code 0009)")
# mtools is needed for the EFI system image
echo "Installing ISO tools..."
sudo apt-get install -y xorriso grub-pc-bin grub-common mtools

# Try to install ia16-elf-gcc from PPA (Ubuntu) or via alien (Debian)
if [ "${SKIP_PPA:-0}" = "1" ]; then
    echo
    echo "Debian detected - attempting to install ia16-elf-gcc from Ubuntu packages"
    echo
    
    # Install alien for package conversion
    echo "Installing alien package converter..."
    sudo apt-get install -y alien dpkg-dev
    
    # Create temporary directory
    TEMP_DIR=$(mktemp -d)
    cd "$TEMP_DIR"
    
    echo "Downloading ia16-elf-gcc packages from Ubuntu PPA..."
    
    # Download packages for Ubuntu 24.04 (noble) using launchpad.net direct links
    echo "  - Downloading gcc-ia16-elf..."
    wget --progress=bar:force https://launchpad.net/~tkchia/+archive/ubuntu/build-ia16/+files/gcc-ia16-elf_6.3.0-20261227.07-ppa261227163~noble_amd64.deb || { echo "ERROR: Failed to download gcc-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
    
    echo "  - Downloading binutils-ia16-elf..."
    wget --progress=bar:force https://launchpad.net/~tkchia/+archive/ubuntu/build-ia16/+files/binutils-ia16-elf_2.39-20260423.22-ppa260423231~noble_amd64.deb || { echo "ERROR: Failed to download binutils-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
    
    echo "  - Downloading libi86-ia16-elf..."
    wget --progress=bar:force https://launchpad.net/~tkchia/+archive/ubuntu/build-ia16/+files/libi86-ia16-elf_20260727-stage1gcc6.3.0-20261227.07-binutils2.39-20260423.22-ppa261227163~noble_amd64.deb || { echo "ERROR: Failed to download libi86-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
    
    echo "  - Downloading libnewlib-ia16-elf..."
    wget --progress=bar:force https://launchpad.net/~tkchia/+archive/ubuntu/build-ia16/+files/libnewlib-ia16-elf_2.4.0-20261227.07-stage1gcc6.3.0-20261227.07-binutils2.39-20260423.22-ppa261227163~noble_amd64.deb || { echo "ERROR: Failed to download libnewlib-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
    
    if ls *.deb 1> /dev/null 2>&1; then
        echo "Converting Ubuntu packages to Debian packages..."
        
        # Remove any previously installed broken packages
        sudo dpkg --remove --force-remove-reinstreq gcc-ia16-elf 2>/dev/null || true
        sudo dpkg --remove --force-remove-reinstreq libnewlib-ia16-elf 2>/dev/null || true
        sudo dpkg --remove --force-remove-reinstreq libi86-ia16-elf 2>/dev/null || true
        sudo dpkg --remove --force-remove-reinstreq binutils-ia16-elf 2>/dev/null || true
        
        # Install in correct dependency order:
        # libnewlib-ia16-elf (base library)
        # libi86-ia16-elf (depends on libnewlib)
        # binutils-ia16-elf (no deps on other ia16 packages)
        # gcc-ia16-elf (depends on libnewlib, libi86, binutils)
        echo "  - Installing libnewlib-ia16-elf..."
        sudo dpkg --no-force-overwrite -i libnewlib-ia16-elf_*.deb || { echo "ERROR: Failed to install libnewlib-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
        
        echo "  - Installing libi86-ia16-elf..."
        sudo dpkg --no-force-overwrite -i libi86-ia16-elf_*.deb || { echo "ERROR: Failed to install libi86-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
        
        echo "  - Installing binutils-ia16-elf..."
        sudo dpkg --no-force-overwrite -i binutils-ia16-elf_*.deb || { echo "ERROR: Failed to install binutils-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
        
        echo "  - Installing gcc-ia16-elf..."
        sudo dpkg --no-force-overwrite -i gcc-ia16-elf_*.deb || { echo "ERROR: Failed to install gcc-ia16-elf"; cd /; rm -rf "$TEMP_DIR"; exit 1; }
        
        echo "Cleaning up..."
        cd /
        sudo rm -rf "$TEMP_DIR"
        
        echo "ia16-elf-gcc installation complete"
    else
        echo "Warning: Failed to download packages"
        echo "You may need to install ia16-elf-gcc manually"
        echo
        echo "Alternative options:"
        echo "  1. Build from source: https://gitlab.com/tkchia/build-ia16"
        echo "  2. Use Docker container with pre-built toolchain"
        echo "  3. Install manually from released binaries"
        echo
        cd /
        sudo rm -rf "$TEMP_DIR"
    fi
else
    echo "Adding tkchia PPA for ia16-elf-gcc..."
    if sudo add-apt-repository -y ppa:tkchia/build-ia16 2>/dev/null; then
        echo "PPA added successfully"
        echo "Updating package list..."
        sudo apt-get update
        
        echo "Installing ia16-elf-gcc toolchain..."
        if sudo apt-get install -y build-ia16; then
            echo "ia16-elf-gcc toolchain installed successfully"
        else
            echo "Warning: build-ia16 installation failed"
            echo "You may need to install it manually"
        fi
    else
        echo "Warning: Could not add PPA"
        echo "ia16-elf-gcc will not be installed"
        echo
        echo "Alternative options:"
        echo "  1. Build from source: https://gitlab.com/tkchia/build-ia16"
        echo "  2. Use Docker container with pre-built toolchain"
        echo "  3. Install manually from released binaries"
        echo
    fi
fi

# Verify installations
echo
echo "Verifying installations..."
echo

missing=0

for cmd in gcc nasm flex upx; do
    if command -v $cmd >/dev/null 2>&1; then
        echo "✓ $cmd: $(command -v $cmd)"
    else
        echo "✗ $cmd: NOT FOUND"
        missing=1
    fi
done

if command -v xorriso >/dev/null 2>&1; then
    echo "✓ xorriso: $(command -v xorriso)"
else
    echo "✗ xorriso: NOT FOUND"
    missing=1
fi

if [ -d /usr/lib/grub/i386-pc ]; then
    echo "✓ grub i386-pc modules: /usr/lib/grub/i386-pc"
else
    echo "✗ grub i386-pc modules: NOT FOUND (ISOs will not be BIOS-bootable)"
    missing=1
fi

if command -v ia16-elf-gcc >/dev/null 2>&1; then
    echo "✓ ia16-elf-gcc: $(command -v ia16-elf-gcc)"
else
    echo "✗ ia16-elf-gcc: NOT FOUND (needed for FreeDOS build)"
fi

echo
if [ $missing -eq 0 ]; then
    echo "Setup complete! Basic build tools installed."
    echo "You can now run: make"
else
    echo "Setup incomplete. Some tools are missing."
    exit 1
fi
