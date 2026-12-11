#!/usr/bin/env bash
# Erase the chip, map the flash banks in their default order and flash
# wolfBoot + v1.
# Usage: factory.sh <ST-LINK SN> [image directory]
set -eu
OUT=${2:-$(cd "$(dirname "$0")" && pwd)/out}
PROG=${PROG:-STM32_Programmer_CLI}
cli() { "$PROG" -c port=swd sn="$1" mode=UR "${@:2}"; }
images() { cli "$1" -d "$OUT/wolfboot.bin" 0x08000000 \
    -d "$OUT/app_v1_signed.bin" 0x08010000 -v "${@:2}"; }

if cli "$1" -ob displ | grep -q 'SWAP_BANK *: 0x1'; then
    # A dual-bank wolfBoot must be erased before SWAP_BANK can be cleared. The
    # option bytes are then reloaded with the images in place, because a
    # reload with empty flash leaves the chip in the ST bootloader.
    cli "$1" -e all
    cli "$1" -ob SWAP_BANK=0
    images "$1"
    cli "$1" -ob SWAP_BANK=1
    cli "$1" -ob SWAP_BANK=0
    cli "$1" -rst
else
    cli "$1" -e all
    images "$1" -rst
fi
