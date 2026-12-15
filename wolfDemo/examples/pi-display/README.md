# Raspberry Pi wolfDemo benchmark display

This turns a Raspberry Pi into a standalone display for the wolfDemo board.
A Pi Zero will do, a Pi 3 or later is smoother. Plug the board into the Pi's
USB port, connect a monitor to the HDMI port, and
[bench_dash.py](../bench_dash.py) fills the screen on boot.

There is no desktop. A systemd service runs the dashboard on the first
console, drawing straight to the Linux framebuffer at the monitor's native
resolution. It shows a waiting message when the board is not plugged in, and
the board can be unplugged and plugged back in at any time. Nothing needs a
network once it is set up.

The display appears about 20 seconds after a Pi 3B+ is switched on, and
about 80 seconds after a Pi Zero W is.

## Hardware

* A Raspberry Pi: a Pi 3B+ or later, or a Raspberry Pi Zero W (the board is
  marked "Zero W V1.1") or Raspberry Pi Zero.
* microSD card, 8 GB or larger.
* An HDMI cable, with a mini HDMI adapter for a Pi Zero.
* A 5V 2.5A micro USB power supply. The wolfDemo board is powered from the
  Pi, so a weak supply will cause under-voltage problems.
* A USB-A to USB-C cable for the wolfDemo board and, for a Pi Zero, a micro
  USB OTG adapter (micro USB male to USB-A female).

The Pi Zero has two micro USB ports. The one in the middle marked "USB" is the
data port for the wolfDemo board, the one at the corner marked "PWR IN" is for
the power supply.

## Install

1. Use [Raspberry Pi Imager](https://www.raspberrypi.com/software/) to write
   **Raspberry Pi OS Lite (32-bit)** to the microSD card. In the customisation
   settings set a hostname (such as `wolfdemo`), a username and password,
   enable SSH and, for the Zero W, set up WiFi.

   The plain Pi Zero has no WiFi. For setup, use a USB Ethernet adapter on the
   OTG port in place of the wolfDemo board.

2. Boot the Pi and copy `bench_dash.py`, `wolfssl_logo.svg` and this
   directory to it. From `wolfDemo/examples`:

   ```
   scp -rp bench_dash.py wolfssl_logo.svg pi-display <user>@wolfdemo.local:
   ```

3. Run the setup script on the Pi and reboot:

   ```
   ssh <user>@wolfdemo.local
   sudo ./pi-display/setup.sh
   sudo reboot
   ```

The setup script:

* Installs pygame, numpy and pyserial from the Raspberry Pi OS packages. This
  is the only step that needs a network.
* Copies `bench_dash.py` and `wolfssl_logo.svg` to `/opt/wolfdemo`.
* Adds a udev rule so that the wolfDemo board's CH340 USB UART always appears
  as `/dev/wolfdemo`.
* Installs and enables `wolfdemo-display.service`, which replaces the login
  prompt on tty1. It runs as the `wolfdemo` system user, which may use the
  serial port and the framebuffer and nothing else.
* Hides the boot logo and rainbow splash. The system console moves from tty1
  to tty3, so boot messages are not shown on the HDMI display. The original
  `cmdline.txt` is saved as `cmdline.txt.orig` in `/boot/firmware`.

To update the dashboard later, copy the new `bench_dash.py` over and run the
setup script again, or:

```
sudo install -m 0644 bench_dash.py /opt/wolfdemo/
sudo systemctl restart wolfdemo-display
```

## Speed

On a Pi Zero W with a 1920x1080 display a frame of the animation takes about
35 ms, so it runs at a little under 30 frames per second, with the Pi's one
core a third to a half used. That is watchable, but a faster Pi is
smoother: a Pi 3B+ keeps to 30 frames per second using about an eighth of
one core. A lower display resolution is also less work, as the picture
scales to the screen.

## Troubleshooting

* `journalctl -u wolfdemo-display` shows any errors from the dashboard, and
  `journalctl -b` shows the boot messages.
* `ls -l /dev/wolfdemo` checks that the board was detected.
* `vcgencmd get_throttled` should return `throttled=0x0`. Anything else means
  the power supply is not good enough.
* For a login prompt on the Pi itself, plug in a keyboard and press Alt+F2.
  Alt+F1 goes back to the display.
* To take a screenshot of the display, as a user in the `video` group:

  ```
  cat /dev/fb0 > screen.raw
  ffmpeg -f rawvideo -pix_fmt rgb565le -s 1920x1080 -i screen.raw screen.png
  ```

The Pi is usually switched off by pulling the power, which can corrupt the
microSD card. Once everything is working, enable the read-only overlay file
system using `sudo raspi-config` under Performance Options, Overlay File
System. Turn it off again in the same place before making any changes.
