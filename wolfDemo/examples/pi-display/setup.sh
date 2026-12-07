#!/bin/sh
# setup.sh
#
# Copyright (C) 2026 wolfSSL Inc.
#
# This file is part of wolfssl-examples.
#
# wolfssl-examples is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# wolfssl-examples is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; if not, write to the Free Software
# Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1335, USA
#
# Turns a Raspberry Pi running Raspberry Pi OS Lite into a display for the
# wolfDemo board. After a reboot bench_dash.py runs full screen on the HDMI
# display, and shows the benchmark whenever the board is plugged into the USB
# port. There is no desktop: it draws straight to the framebuffer.
#
# Usage: sudo ./setup.sh [directory with bench_dash.py and wolfssl_logo.svg]

set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${1:-$HERE/..}

if [ "$(id -u)" -ne 0 ]; then
    echo "Run this as root: sudo $0" >&2
    exit 1
fi
if [ ! -f "$SRC/bench_dash.py" ]; then
    echo "Cannot find bench_dash.py in $SRC" >&2
    exit 1
fi
if [ -d /boot/firmware ]; then
    BOOT=/boot/firmware
else
    BOOT=/boot
fi

echo "Installing packages"
apt-get update
apt-get install -y --no-install-recommends python3-pygame python3-numpy \
    python3-serial

echo "Installing the display service"
if ! id wolfdemo >/dev/null 2>&1; then
    useradd --system --no-create-home --home-dir /var/lib/wolfdemo \
        --shell /usr/sbin/nologin wolfdemo
fi
# The serial port and the framebuffer
usermod -a -G dialout,video wolfdemo
install -d /opt/wolfdemo
install -m 0644 "$SRC/bench_dash.py" /opt/wolfdemo/
# The wolf in the corner of the display. It is left out if this is missing.
if [ -f "$SRC/wolfssl_logo.svg" ]; then
    install -m 0644 "$SRC/wolfssl_logo.svg" /opt/wolfdemo/
fi
install -m 0644 "$HERE/99-wolfdemo.rules" /etc/udev/rules.d/
install -m 0644 "$HERE/wolfdemo-display.service" /etc/systemd/system/

echo "Configuring $BOOT/cmdline.txt"
# Hide the boot messages and logo. The system console moves to tty3 so that
# kernel, systemd and cloud-init messages do not appear on tty1, which the
# display uses.
CMDLINE=$BOOT/cmdline.txt
[ -f "$CMDLINE.orig" ] || cp "$CMDLINE" "$CMDLINE.orig"
ARGS=""
set -f
# shellcheck disable=SC2013 # cmdline.txt is one line of words
for arg in $(cat "$CMDLINE"); do
    case $arg in
        console=tty[0-9]*) ARGS="$ARGS console=tty3" ;;
        quiet|logo.nologo) ;;
        *) ARGS="$ARGS $arg" ;;
    esac
done
set +f
echo "${ARGS# } quiet logo.nologo" > "$CMDLINE"

# Hide the rainbow splash screen. Later lines override earlier ones, so this
# also overrides an earlier disable_splash=0.
if ! grep -q '^disable_splash=1' "$BOOT/config.txt"; then
    printf '\n[all]\ndisable_splash=1\n' >> "$BOOT/config.txt"
fi

udevadm control --reload-rules
udevadm trigger --subsystem-match=tty
systemctl daemon-reload
systemctl disable getty@tty1.service
systemctl enable wolfdemo-display.service

echo "Done, reboot to start the display"
