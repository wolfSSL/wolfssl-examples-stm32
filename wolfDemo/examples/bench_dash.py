#!/usr/bin/env python3
# bench_dash.py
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

"""Full screen dashboard for the wolfDemo wolfCrypt benchmark.

Reads the benchmark output of the wolfDemo board from its UART and shows it
in the style of the board's own displays: the speedometer for the result
that has just been measured, a chart of the whole run, a table of every
result and the stack use.

The "make multi" firmware has three builds of the benchmark, which take
turns: standard C, with assembly, and with the STM32 hardware and assembly.
For that, the tiles under the speedometer show the result of each build for
the algorithm that has just been measured, side by side.

It draws with pygame, in a window on a desktop or straight to the Linux
framebuffer from the console of a Raspberry Pi. It is written for an original
Pi Zero: everything that is drawn is made once at the start, and only the
parts of the screen that change are redrawn and sent to the display.
"""

import argparse
import io
import json
import math
import mmap
import os
import queue
import re
import signal
import struct
import sys
import threading
import time

# ----- Colours ---------------------------------------------------------------

BLACK = (0, 0, 0)
WHITE = (255, 255, 255)
GREY = (130, 140, 150)
TEXT = (226, 231, 236)
STALE = (104, 112, 122)
RULE = (36, 48, 62)
CYAN = (0, 215, 255)

SYM, PK, PQ = 0, 1, 2

# Gauge colours at the low end, the middle and the high end, then the colour
# of labels. The same as the displays on the board.
THEMES = (
    ((0, 70, 255), (0, 215, 255), (190, 255, 235), (0, 215, 255)),
    ((255, 0, 110), (255, 130, 0), (255, 235, 90), (255, 160, 30)),
    ((0, 105, 45), (40, 215, 105), (205, 255, 170), (70, 240, 150)),
)
THEME_NAMES = ("SYMMETRIC / HASH", "PUBLIC KEY", "POST-QUANTUM")
THEME_SCALES = ("0.1 to 100 MiB/s, log scale", "1 to 3162 ops/s, log scale",
                "1 to 3162 ops/s, log scale")

# ----- Layout, on a 1920 x 1080 canvas that is scaled to the screen ----------

V_W, V_H = 1920, 1080
MARGIN = 48

HEAD_RULE_Y = 100
# The wolfSSL logo, which is looked for next to this script. The wolf is
# the part of it above the name: this much of its height.
LOGO_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                         "wolfssl_logo.svg")
LOGO_WOLF = 0.61
LOGO_H = 88

GAUGE_CX, GAUGE_CY = 368, 432
GAUGE_R = 300.0
GAUGE_SEGS = 35
GAUGE_GAP_DEG = 40.0
GAUGE_SWEEP_DEG = 360.0 - 2.0 * GAUGE_GAP_DEG
GAUGE_T_MIN = 17.0
GAUGE_T_MAX = 39.0
GAUGE_SEG_GAP = 0.24

DIGIT_W, DIGIT_H = 77, 116
DIGIT_ADV, DOT_ADV = 87, 39
DIGIT_STROKE = 8.0

TILES_Y = 772           # with a second row, for the baseline
TILES_Y_ONE = 824       # with one row
TILE_W, TILE_H = 308, 136
TILE_GAP = 24
TILES_W = 2 * TILE_W + TILE_GAP
BUILD_TILE_H = 204      # the tiles of the builds, one row of them
BUILD_TILE_GAP = 20

RIGHT_X = 728
RIGHT_W = V_W - MARGIN - RIGHT_X
CHART_LABEL_Y = 120
CHART_Y = 160
CHART_H = 170
CHART_KEY_Y = CHART_Y + CHART_H + 10

TABLE_Y = 404
TABLE_H = V_H - 28 - TABLE_Y
TABLE_COLS = 3
TABLE_GAP = 20
TABLE_ROW_MAX = 28

# Results in a run, for the chart and the table, until a run has been seen
DEFAULT_TOTAL = 96

ANIM_S = 0.65
BOOT_S = 1.1
IDLE_S = 5.0
WAITING = "waiting for the board"

UNIT_NAMES = {"M": "MiB/s", "K": "KiB/s", "O": "ops/s"}

ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
RESULT_RE = re.compile(r"^(.*\S)\s+(\d+)\s*([A-Za-z]+)\s+took\s(.*)$")


def clamp01(v):
    return 0.0 if v < 0.0 else (1.0 if v > 1.0 else v)


def ease_out(u):
    v = 1.0 - u
    return 1.0 - v * v * v


def ease_out_back(u):
    v = u - 1.0
    return 1.0 + 2.2 * v * v * v + 1.2 * v * v


def mix(a, b, f):
    return tuple(int(a[i] + (b[i] - a[i]) * f) for i in range(3))


def gauge_colour(theme, pos, bright=1.0):
    lo, mid, hi = THEMES[theme][:3]
    if pos < 0.5:
        c = mix(lo, mid, pos * 2.0)
    else:
        c = mix(mid, hi, (pos - 0.5) * 2.0)
    return tuple(int(v * bright) for v in c)


def format_value(v):
    """Four significant digits: 9.137, 17.85, 216.3 or 1049"""
    if v >= 999.95:
        return "%d" % min(int(v + 0.5), 9999)
    if v >= 99.995:
        return "%.1f" % v
    if v >= 9.9995:
        return "%.2f" % v
    return "%.3f" % max(v, 0.0)


class Result(object):
    def __init__(self):
        self.key = ""       # the name as the benchmark prints it
        self.title = ""
        self.sub = ""
        self.value = 0.0
        self.unit = "M"
        self.theme = SYM
        self.gauge = 0.0
        self.stack = None

    def rate(self):
        """The result in MiB/s or ops/s, to compare runs with"""
        return self.value / 1024.0 if self.unit == "K" else self.value


def compare_name(key):
    """What a result is of, the same for every build. The benchmark names
    some results after the code that was used: "GMAC Table 4-bit" in C is
    "GMAC arm asm" with assembly."""
    if key.startswith("GMAC"):
        key = "GMAC"
    return key


def compare_key(r):
    return compare_name(r.key)


def format_ratio(v):
    """How many times faster: x 4.76, x 12.4 or x 153"""
    if v >= 99.95:
        return "x %d" % int(v + 0.5)
    if v >= 9.995:
        return "x %.1f" % v
    return "x %.2f" % v


def tidy(s):
    return s.upper().replace("_", " ").replace("-", " ")


def name_stream(name, r):
    """A cipher, hash or MAC: "AES-128-GCM-enc-no_AAD", "GMAC ARM ASM"."""
    split = None
    for i, ch in enumerate(name):
        if ch == " ":
            split = i
            break
        if name[i:i + 4] in ("-enc", "-dec") and \
                (i + 4 == len(name) or name[i + 4] == "-"):
            r.title = name[:i]
            r.sub = ("ENCRYPT" if name[i + 1] == "e" else "DECRYPT") + \
                tidy(name[i + 4:])
            return
    if split is None and len(name) > 13:
        # Too long for the board's displays: break it at the last dash
        i = name.rfind("-")
        if i > 0:
            split = i
    if split is None:
        r.title = name
    else:
        r.title = name[:split]
        r.sub = tidy(name[split + 1:].strip())


def name_ops(name, r):
    """A public key operation: "RSA 2048 public", "ECDSA [ SECP256R1] 256
    sign" or "ML-KEM 512 128 key gen"."""
    toks = []
    for part in re.findall(r"\[[^\]]*\]|[^\s\[\]]+", name):
        if part.startswith("["):
            toks.extend((t, True) for t in part.strip("[]").split())
        else:
            toks.append((part, False))
    if not toks:
        return

    # The operation is the last word, or the last two for "key gen"
    nop = 2 if len(toks) >= 3 and toks[-2][0] == "key" else 1
    if len(toks) > nop:
        r.sub = tidy(" ".join(t for t, _ in toks[-nop:]))
        toks = toks[:-nop]

    # "CURVE 25519" and "ED 448" read better as Curve25519 and Ed448
    first = toks[0][0]
    joined = True
    if first == "CURVE":
        title = "Curve"
    elif first == "ED":
        title = "Ed"
    else:
        title = first
        joined = False

    numbers = 0
    skip_number = False
    for tok, bracket in toks[1:]:
        if bracket:
            # A curve: SECP256R1 is P-256. The key size follows it.
            m = re.match(r"SECP(\d{3})R1$", tok)
            title += " " + ("P-" + m.group(1) if m else tok)
            skip_number = True
            continue
        if tok.isdigit():
            numbers += 1
            # Leave out the key size after a curve, the security strength
            # of ML-KEM and the RNG's reseed size
            if skip_number or (numbers == 2 and first == "ML-KEM") or \
                    first == "RNG":
                skip_number = False
                continue
        title += tok if joined else " " + tok
        joined = False
    r.title = title


def parse_result(line):
    """Returns a Result for a line with a benchmark result, None for any
    other line. Results look like
      AES-128-CBC-enc      11 MiB took 1.001 seconds,   11.073 MiB/s ...
      RSA  2048  public   218 ops took 1.008 sec, avg 4.624 ms, 216.2 ops/sec
    """
    m = RESULT_RE.match(line)
    if not m:
        return None
    name, _, unit, rest = m.groups()
    r = Result()
    r.key = " ".join(name.split())
    if unit == "ops":
        rate = re.search(r"([\d.]+)\s*ops/sec", rest)
        if not rate:
            return None
        r.unit = "O"
        r.value = float(rate.group(1))
        name_ops(name, r)
        r.theme = PQ if r.title.startswith("ML-") else PK
        r.gauge = clamp01(math.log10(r.value) / 3.5) if r.value > 0 else 0.0
    else:
        rate = re.search(r"seconds,\s*([\d.]+)\s*([KMG])iB/s", rest)
        if not rate:
            return None
        r.value = float(rate.group(1))
        r.unit = "K" if rate.group(2) == "K" else "M"
        if rate.group(2) == "G":
            r.value *= 1024.0
        name_stream(name, r)
        r.gauge = clamp01((math.log10(r.rate()) + 1.0) / 3.0) \
            if r.value > 0 else 0.0
    stack = re.search(r"stack (\d+) bytes", rest)
    if stack:
        r.stack = int(stack.group(1))
    return r


# ----- Where the lines come from ---------------------------------------------

DEMO_NAMES = (
    ("AES-128-CBC-enc", 11.1), ("AES-128-CBC-dec", 10.9),
    ("AES-256-GCM-enc", 9.4), ("AES-256-GCM-dec", 9.3),
    ("CHACHA", 16.2), ("CHA-POLY", 5.0), ("POLY1305", 31.2),
    ("SHA-256", 17.9), ("SHA-384", 1.5), ("SHA3-256", 1.2),
    ("HMAC-SHA256", 17.9),
    ("RSA     2048   public", 216.0), ("RSA     2048  private", 12.4),
    ("ECC   [      SECP256R1]   256  key gen", 250.0),
    ("ECDSA [      SECP256R1]   256     sign", 240.0),
    ("ECDSA [      SECP256R1]   256   verify", 53.0),
    ("CURVE  25519  key gen", 571.0), ("ED     25519     sign", 520.0),
    ("ML-KEM 512    128  key gen", 880.0),
    ("ML-KEM 768    192    encap", 510.0),
    ("ML-DSA    44     sign", 38.0), ("ML-DSA    65   verify", 61.0),
)


# The builds of the "make multi" firmware: the name, what the banner says,
# how fast the made up results are and which of them it has. The hardware
# build runs only what the hardware is faster at.
DEMO_BUILDS = (("C", "standard C", 0.3, ""), ("ASM", "ASM optimised", 0.7, ""),
               ("HW", "hardware accelerated", 1.0,
                r"AES-\d+-(CBC|GCM)|SHA-256|HMAC-SHA256"))

# The made up results that are in ops/s, whatever the build makes of them
DEMO_OPS = r"RSA|ECC|ECDSA|CURVE|ED |ML-"


def demo_lines(stop):
    """Made up output, to try the dashboard without a board"""
    run = 0
    while not stop.is_set():
        build = run % len(DEMO_BUILDS)
        run += 1
        yield "\x1b[2J\x1b[HwolfSSL STM32U585 @ 160 MHz, demo data, %s" % \
            DEMO_BUILDS[build][1]
        yield "wolfSSL 5.9.4 (CONFIG=demo), benchmark run %d" % run
        yield "Build %d of %d: %s" % (build + 1, len(DEMO_BUILDS),
                                      ", ".join(b[0] for b in DEMO_BUILDS))
        time.sleep(BOOT_S)
        for i, (name, value) in enumerate(DEMO_NAMES):
            if not re.match(DEMO_BUILDS[build][3], name):
                continue
            time.sleep(1.0)
            value *= DEMO_BUILDS[build][2]
            value *= 1.0 + 0.01 * ((run * 7 + i * 3) % 5)
            ops = re.match(DEMO_OPS, name) is not None
            stack = 384 + 64 * ((i * 5) % 11) + (2000 if ops else 0)
            if ops:
                yield "%s %d ops took 1.000 sec, avg 1.000 ms, %.3f " \
                    "ops/sec [heap 0 bytes (0 allocs), stack %d bytes]" % \
                    (name, int(value), value, stack)
            else:
                yield "%s %d MiB took 1.000 seconds, %.3f MiB/s " \
                    "[heap 0 bytes (0 allocs), stack %d bytes]" % \
                    (name, int(value), value, stack)
        yield "Benchmark complete"
        time.sleep(IDLE_S)


def replay_lines(path, speed, stop):
    """A capture of the UART, at about the pace of the board"""
    while not stop.is_set():
        with open(path, "r", errors="replace") as f:
            for line in f:
                if stop.is_set():
                    return
                if " took " in line:
                    time.sleep(2.05 / speed)
                elif "\x1b[2J" in line:
                    time.sleep((IDLE_S + BOOT_S) / speed)
                yield line


def serial_lines(port, baud, stop, status):
    """Lines from the UART. The port is opened again if it goes away, so the
    board can be unplugged and plugged back in."""
    try:
        import serial
    except ImportError:
        serial = None
    while not stop.is_set():
        fd = None
        try:
            if serial is not None:
                dev = serial.Serial(port, baud, timeout=0.2)
                dev.reset_input_buffer()
                read = lambda: dev.read(256)
                close = dev.close
            else:
                import termios
                fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                attr = termios.tcgetattr(fd)
                attr[0] = attr[1] = attr[3] = 0
                attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
                attr[4] = attr[5] = getattr(termios, "B%d" % baud)
                termios.tcsetattr(fd, termios.TCSANOW, attr)
                termios.tcflush(fd, termios.TCIFLUSH)
                import select

                def read():
                    if not select.select([fd], [], [], 0.2)[0]:
                        return b""
                    data = os.read(fd, 256)
                    if not data:
                        raise OSError("port closed")
                    return data

                def close():
                    os.close(fd)
        except Exception:  # pylint: disable=broad-except
            status("waiting for %s" % port)
            if fd is not None:
                os.close(fd)
            stop.wait(1.0)
            continue
        status("")
        buf = b""
        # The port is most likely opened in the middle of a line
        part = True
        try:
            while not stop.is_set():
                buf += read()
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    if part:
                        part = False
                        continue
                    yield line.decode("ascii", "replace")
                if len(buf) > 4096:
                    buf = b""
        except Exception:  # pylint: disable=broad-except
            pass
        try:
            close()
        except Exception:  # pylint: disable=broad-except
            pass


# ----- Where the picture goes ------------------------------------------------

class WindowOutput(object):
    """A pygame window, or the whole screen. The dashboard draws on a
    surface of its own and the parts that change are copied to the window.
    A window system can throw away what a window holds, or give it a new
    surface of another size, most of all for a window that fills the
    screen, so the whole picture is put back whenever the window is
    uncovered, moved to another surface or resized."""

    XRGB = (0xFF0000, 0x00FF00, 0x0000FF, 0)
    SETTLE_S = 0.25         # for the window system to place a new window
    REDRAW = ("VIDEOEXPOSE", "VIDEORESIZE", "ACTIVEEVENT", "WINDOWSHOWN",
              "WINDOWEXPOSED", "WINDOWRESIZED", "WINDOWSIZECHANGED",
              "WINDOWMAXIMIZED", "WINDOWRESTORED", "WINDOWFOCUSGAINED")

    def __init__(self, pygame, size):
        self.pygame = pygame
        pygame.display.init()
        if size:
            pygame.display.set_mode(size)
        else:
            pygame.display.set_mode((0, 0), pygame.FULLSCREEN)
            pygame.mouse.set_visible(False)
        pygame.display.set_caption("wolfCrypt benchmark")
        # The window may not get the size that was asked for: a desktop
        # can shrink one that is as large as the screen. Find out before
        # the picture is laid out.
        until = time.monotonic() + self.SETTLE_S
        while time.monotonic() < until:
            pygame.event.pump()
            time.sleep(0.02)
        window = pygame.display.get_surface()
        self.surface = pygame.Surface(window.get_size(), 0, 32, self.XRGB)
        self.redraw = set(getattr(pygame, name) for name in self.REDRAW
                          if hasattr(pygame, name))
        self.whole = True       # the window needs all of the picture

    def present(self, rects):
        pygame = self.pygame
        window = pygame.display.get_surface()
        if window is None:
            return
        picture = self.surface
        if window.get_size() != picture.get_size():
            # No longer the size the picture was laid out for: fit it in
            pw, ph = picture.get_size()
            ww, wh = window.get_size()
            scale = min(ww / float(pw), wh / float(ph))
            size = (max(1, int(pw * scale)), max(1, int(ph * scale)))
            window.fill(BLACK)
            window.blit(pygame.transform.smoothscale(picture, size),
                        ((ww - size[0]) // 2, (wh - size[1]) // 2))
            pygame.display.flip()
            return
        if self.whole:
            self.whole = False
            rects = [window.get_rect()]
        for rect in rects:
            window.blit(picture, rect, rect)
        pygame.display.update(rects)

    def quit_requested(self):
        pygame = self.pygame
        for event in pygame.event.get():
            if event.type == pygame.QUIT:
                return True
            if event.type == pygame.KEYDOWN and \
                    event.key in (pygame.K_ESCAPE, pygame.K_q):
                return True
            if event.type in self.redraw:
                self.whole = True
        if self.whole:
            self.present([])
        return False

    def close(self):
        self.pygame.display.quit()


class FramebufferOutput(object):
    """The Linux framebuffer, for a console with no desktop. pygame draws
    into a 32 bit surface, which it is quickest at, and the parts that
    changed are copied across, by way of a surface with the pixel format of
    the framebuffer if that is different."""

    FBIOGET_VSCREENINFO = 0x4600
    KDSETMODE = 0x4B3A
    KD_TEXT, KD_GRAPHICS = 0, 1
    VT_SETMODE = 0x5602
    VT_RELDISP = 0x5605
    VT_AUTO, VT_PROCESS, VT_ACKACQ = 0, 1, 2
    XRGB = (0xFF0000, 0x00FF00, 0x0000FF, 0)

    def __init__(self, pygame, dev, mode):
        self.pygame = pygame
        os.environ["SDL_VIDEODRIVER"] = "dummy"
        pygame.display.init()
        pygame.display.set_mode((1, 1))

        self.file = open(dev, "r+b", buffering=0)
        stride = None
        if mode:
            width, height, bpp = mode
            masks = (0xF800, 0x07E0, 0x001F, 0) if bpp == 16 else self.XRGB
        else:
            import fcntl
            info = fcntl.ioctl(self.file, self.FBIOGET_VSCREENINFO,
                               bytes(160))
            width, height = struct.unpack_from("2I", info, 0)
            bpp = struct.unpack_from("I", info, 24)[0]
            # Offset and length of red, green and blue in a pixel
            masks = []
            for i in range(3):
                offset, length = struct.unpack_from("2I", info, 32 + 12 * i)
                masks.append(((1 << length) - 1) << offset)
            masks = tuple(masks) + (0,)
            try:
                with open("/sys/class/graphics/%s/stride" %
                          os.path.basename(dev)) as f:
                    stride = int(f.read())
            except (IOError, OSError, ValueError):
                pass
        if bpp not in (16, 32):
            raise RuntimeError("%s is %d bits per pixel, need 16 or 32" %
                               (dev, bpp))
        self.bytes = bpp // 8
        self.stride = stride or width * self.bytes
        self.map = mmap.mmap(self.file.fileno(), self.stride * height)
        self.surface = pygame.Surface((width, height), 0, 32, self.XRGB)
        self.stage = None
        if bpp != 32 or masks != self.XRGB:
            self.stage = pygame.Surface((width, height), 0, bpp, masks)

        # numpy copies a rectangle in one go. Without it, row by row.
        self.numpy = self.pixels = None
        try:
            import numpy
            self.numpy = numpy
            self.dtype = numpy.uint16 if bpp == 16 else numpy.uint32
            self.pixels = numpy.frombuffer(self.map, self.dtype).reshape(
                height, self.stride // self.bytes)
        except Exception:  # pylint: disable=broad-except
            self.numpy = self.pixels = None
        self.tty = self.grab_console()

    def grab_console(self):
        """Stop the text console drawing over the picture. The kernel will
        not change to another console from one that is showing graphics,
        unless the program on it agrees to each change. So ask to be
        signalled: Alt+F2 on a keyboard still gets to a login prompt."""
        import fcntl
        self.shown = True       # this console is the one on the display
        self.leave = self.enter = False
        for name in ("/dev/tty", "/dev/tty0", "/dev/tty1"):
            try:
                tty = open(name, "r+b", buffering=0)
            except (IOError, OSError):
                continue
            try:
                fcntl.ioctl(tty, self.KDSETMODE, self.KD_GRAPHICS)
            except (IOError, OSError):
                tty.close()
                continue
            try:
                signal.signal(signal.SIGUSR1, self.on_leave)
                signal.signal(signal.SIGUSR2, self.on_enter)
                fcntl.ioctl(tty, self.VT_SETMODE, struct.pack(
                    "bbhhh", self.VT_PROCESS, 0, signal.SIGUSR1,
                    signal.SIGUSR2, 0))
            except (IOError, OSError, ValueError):
                pass
            return tty
        return None

    def on_leave(self, *_):
        self.leave = True

    def on_enter(self, *_):
        self.enter = True

    def change_console(self):
        """Let go of the display when another console is wanted, and put
        the whole picture back when this one returns"""
        import fcntl
        if self.leave:
            self.leave = False
            self.shown = False
            fcntl.ioctl(self.tty, self.VT_RELDISP, 1)
        if self.enter:
            self.enter = False
            self.shown = True
            fcntl.ioctl(self.tty, self.VT_RELDISP, self.VT_ACKACQ)
            self.present([self.surface.get_rect()])

    def present(self, rects):
        if not self.shown:
            return
        source = self.surface
        full = source.get_rect()
        rects = [rect.clip(full) for rect in rects]
        if self.stage is not None:
            for rect in rects:
                self.stage.blit(source, rect, rect)
            source = self.stage
        pitch = source.get_pitch()
        size = self.bytes
        # The surface is locked for as long as there is a view of it
        view = memoryview(source.get_buffer())
        try:
            if self.pixels is not None:
                pixels = self.numpy.frombuffer(view, self.dtype).reshape(
                    full.h, pitch // size)
                for rect in rects:
                    self.pixels[rect.top:rect.bottom, rect.left:rect.right] = \
                        pixels[rect.top:rect.bottom, rect.left:rect.right]
                del pixels
            else:
                for rect in rects:
                    x = rect.x * size
                    n = rect.w * size
                    for y in range(rect.top, rect.bottom):
                        self.map[y * self.stride + x:
                                 y * self.stride + x + n] = \
                            view[y * pitch + x:y * pitch + x + n]
        finally:
            view.release()
            del view

    def quit_requested(self):
        if self.leave or self.enter:
            self.change_console()
        return False

    def close(self):
        if self.tty is not None:
            import fcntl
            try:
                fcntl.ioctl(self.tty, self.VT_SETMODE, struct.pack(
                    "bbhhh", self.VT_AUTO, 0, 0, 0, 0))
                fcntl.ioctl(self.tty, self.KDSETMODE, self.KD_TEXT)
            except (IOError, OSError):
                pass
            self.tty.close()
        self.pixels = None
        self.map.close()
        self.file.close()


# ----- Drawing ---------------------------------------------------------------

# The large digits are strokes through a grid of 5 x 9 points, as on the
# board's round display. Each path is a list of points and whether it is a
# loop; a point with True after it keeps a square corner.
DIGIT_PATHS = (
    ((True, ((0, 0), (4, 0), (4, 8), (0, 8))),),
    ((False, ((1, 2), (3, 0, True), (3, 8))),),
    ((False, ((0, 0), (4, 0), (4, 4), (0, 4, True), (0, 8, True), (4, 8))),),
    ((False, ((0, 0), (4, 0), (4, 8), (0, 8))), (False, ((1, 4), (4, 4)))),
    ((False, ((0, 0), (0, 5, True), (4, 5))), (False, ((4, 0), (4, 8)))),
    ((False, ((4, 0), (0, 0, True), (0, 4, True), (4, 4), (4, 8), (0, 8))),),
    ((False, ((4, 0), (0, 0), (0, 8), (4, 8), (4, 4), (0, 4))),),
    ((False, ((0, 0), (4, 0, True), (2, 8))),),
    ((True, ((0, 0), (4, 0), (4, 8), (0, 8))), (False, ((0, 4), (4, 4)))),
    ((False, ((4, 4), (0, 4), (0, 0), (4, 0), (4, 8), (0, 8))),),
)
DIGIT_CORNER = 22.0     # how much of each stroke a rounded corner takes
SUPERSAMPLE = 3


class Screen(object):
    """The surface that is drawn on, the scale from the canvas to it, and
    text and shapes in canvas coordinates"""

    def __init__(self, pygame, surface):
        self.pygame = pygame
        self.surface = surface
        width, height = surface.get_size()
        self.s = min(width / float(V_W), height / float(V_H))
        self.ox = (width - V_W * self.s) / 2.0
        self.oy = (height - V_H * self.s) / 2.0
        self.fonts = {}
        self.texts = {}
        self.dirty = []
        self.noting = False     # keep the bounds of what is drawn
        self.box = None
        self.MAX = pygame.BLEND_RGB_MAX
        self.MULT = pygame.BLEND_RGB_MULT

    def x(self, v):
        return int(self.ox + v * self.s + 0.5)

    def y(self, v):
        return int(self.oy + v * self.s + 0.5)

    def px(self, v):
        return max(1, int(v * self.s + 0.5))

    def rect(self, x, y, w, h):
        x0, y0 = self.x(x), self.y(y)
        return self.pygame.Rect(x0, y0, max(1, self.x(x + w) - x0),
                                max(1, self.y(y + h) - y0))

    def new(self, size):
        """A black 32 bit surface to make a sprite on"""
        surface = self.pygame.Surface(size, 0, 32)
        surface.fill(BLACK)
        return surface

    def finish(self, surface):
        """A sprite in the format of the screen, which is quicker to draw"""
        return surface.convert(self.surface)

    def dimmed(self, surface, level):
        """A copy of a sprite at brightness level 0..1"""
        if level >= 1.0:
            return surface
        copy = surface.copy()
        v = int(clamp01(level) * 255.0)
        copy.fill((v, v, v), special_flags=self.MULT)
        return copy

    def font(self, size):
        px = max(8, int(size * self.s + 0.5))
        if px not in self.fonts:
            self.fonts[px] = self.pygame.font.Font(None, px)
        return self.fonts[px]

    def text_surface(self, string, size, colour):
        key = (string, size, colour)
        surface = self.texts.get(key)
        if surface is None:
            if len(self.texts) > 1500:
                self.texts.clear()
            surface = self.finish(self.font(size).render(string, True, colour,
                                                         BLACK))
            self.texts[key] = surface
        return surface

    def text(self, string, size, colour, x, y, anchor="l", level=1.0,
             clip_w=None):
        """Text at canvas position x, y: the left, centre or right of its
        middle line. Sprites and text are light on black and are drawn by
        keeping the lighter pixel, so they can overlap."""
        if not string or level <= 0.0:
            return
        surface = self.dimmed(self.text_surface(string, size, colour), level)
        w, h = surface.get_size()
        px = self.x(x)
        if anchor == "c":
            px -= w // 2
        elif anchor == "r":
            px -= w
        area = None
        if clip_w is not None and w > self.px(clip_w):
            area = (0, 0, self.px(clip_w), h)
        self.blit(surface, (px, self.y(y) - h // 2), area)

    def text_width(self, string, size):
        return self.font(size).size(string)[0] / self.s

    def blit(self, sprite, pos, area=None):
        """A sprite at a place on the screen, keeping the lighter pixel"""
        self.note(self.surface.blit(sprite, pos, area,
                                    special_flags=self.MAX))

    def fill(self, colour, x, y, w, h):
        self.note(self.surface.fill(colour, self.rect(x, y, w, h)))

    def note(self, rect):
        if self.noting:
            self.box = rect.copy() if self.box is None else \
                self.box.union(rect)

    def mark(self, rect):
        self.dirty.append(rect)


class Gauge(object):
    """The speedometer. Every segment is drawn once, anti-aliased, and kept
    as a sprite in each theme's colours."""

    def __init__(self, screen):
        pygame = screen.pygame
        self.screen = screen
        s = screen.s
        self.cx, self.cy = screen.x(GAUGE_CX), screen.y(GAUGE_CY)
        half = int(GAUGE_R * s) + 4
        self.rect = pygame.Rect(self.cx - half, self.cy - half, 2 * half,
                                2 * half)
        self.r = GAUGE_R * s
        self.pos = []       # where each sprite goes
        self.area = []      # and the part of the screen it covers
        self.white = []     # each segment in white
        self.lit = [[] for _ in THEMES]
        self.base = []      # the whole gauge unlit, in each theme

        ss = SUPERSAMPLE
        for seg in range(GAUGE_SEGS):
            pts = self.segment(seg)
            x0 = int(math.floor(min(p[0] for p in pts))) - 1
            y0 = int(math.floor(min(p[1] for p in pts))) - 1
            w = int(math.ceil(max(p[0] for p in pts))) + 2 - x0
            h = int(math.ceil(max(p[1] for p in pts))) + 2 - y0
            big = screen.new((w * ss, h * ss))
            pygame.draw.polygon(big, WHITE, [((p[0] - x0) * ss,
                                              (p[1] - y0) * ss) for p in pts])
            mask = pygame.transform.smoothscale(big, (w, h))
            self.pos.append((self.cx + x0, self.cy + y0))
            self.area.append(pygame.Rect(self.cx + x0, self.cy + y0, w, h))
            self.white.append(screen.finish(mask))
            for theme in range(len(THEMES)):
                sprite = mask.copy()
                sprite.fill(gauge_colour(theme, seg / (GAUGE_SEGS - 1.0)),
                            special_flags=screen.MULT)
                self.lit[theme].append(screen.finish(sprite))

        for theme in range(len(THEMES)):
            base = screen.new(self.rect.size)
            for seg in range(GAUGE_SEGS):
                x, y = self.pos[seg]
                base.blit(screen.dimmed(self.lit[theme][seg], 0.13),
                          (x - self.rect.x, y - self.rect.y),
                          special_flags=screen.MAX)
            self.base.append(screen.finish(base))
        self.reset()

    def reset(self):
        """Nothing that is on the screen can be relied on"""
        self.theme = None   # the theme the gauge was last drawn in
        self.states = []    # how each segment was drawn
        self.inside = None  # the bounds of what was drawn inside it
        self.cleared = None

    def segment(self, seg):
        """The outline of a segment, relative to the centre. The gauge is a
        wedge: thin at the low end and thick at the high end."""
        steps = 6
        lo = (seg + GAUGE_SEG_GAP / 2.0) / GAUGE_SEGS
        hi = (seg + 1.0 - GAUGE_SEG_GAP / 2.0) / GAUGE_SEGS
        s = self.screen.s
        outer = []
        inner = []
        for k in range(steps + 1):
            pos = lo + (hi - lo) * k / steps
            # Degrees clockwise from straight down
            a = math.radians(GAUGE_GAP_DEG + pos * GAUGE_SWEEP_DEG)
            thick = GAUGE_T_MIN + (GAUGE_T_MAX - GAUGE_T_MIN) * pos
            for ring, r in ((outer, GAUGE_R), (inner, GAUGE_R - thick)):
                ring.append((-r * s * math.sin(a), r * s * math.cos(a)))
        return outer + inner[::-1]

    def draw(self, theme, fill, hot=0.0, shimmer=0.0):
        """The gauge filled to fill 0..1. hot 0..1 whitens the leading
        segment and shimmer 0..1 runs a highlight along the lit segments.
        This clears what was drawn inside the gauge the last time. What is
        drawn with the screen's text, blit and fill from here until done()
        is taken to be inside the gauge.

        Only the segments that have changed are drawn again, and only they
        and what is inside the gauge are sent to the display: the whole
        gauge every frame is too much for a Pi Zero."""
        screen = self.screen
        surface = screen.surface
        lit = clamp01(fill) * GAUGE_SEGS
        states = [(0.0, 0.0)] * GAUGE_SEGS
        for seg in range(GAUGE_SEGS):
            level = min(1.0, lit - seg)
            if level <= 0.0:
                break
            white = hot if lit - seg <= 1.0 else 0.0
            if 0.0 < shimmer < 1.0:
                d = abs(seg - shimmer * (lit + 4.0) + 2.0)
                if d < 3.0:
                    white = max(white, 0.6 * (1.0 - d / 3.0))
            states[seg] = (level, white)

        box = self.inside
        if theme != self.theme:
            surface.blit(self.base[theme], self.rect)
            screen.mark(self.rect)
            self.theme = theme
            self.states = [(0.0, 0.0)] * GAUGE_SEGS
            box = None
        elif box is not None:
            surface.fill(BLACK, box)

        # A segment is drawn again if it has changed, or if clearing the
        # inside took a piece out of it. The sprites of neighbours overlap,
        # so they are drawn again as well.
        again = set()
        old = self.states
        hit = box.collidelistall(self.area) if box is not None else ()
        for seg in [i for i in range(GAUGE_SEGS)
                    if states[i] != old[i] or i in hit]:
            area = self.area[seg]
            surface.blit(self.base[theme], area,
                         area.move(-self.rect.x, -self.rect.y))
            screen.mark(area)
            again.update(range(max(0, seg - 2), min(GAUGE_SEGS, seg + 3)))
        for seg in sorted(again):
            level, white = states[seg]
            if level <= 0.0:
                continue
            surface.blit(screen.dimmed(self.lit[theme][seg],
                                       0.13 + 0.87 * level),
                         self.pos[seg], special_flags=screen.MAX)
            if white > 0.0:
                surface.blit(screen.dimmed(self.white[seg], white * level),
                             self.pos[seg], special_flags=screen.MAX)
        self.states = states
        self.cleared = box
        screen.box = None
        screen.noting = True

    def done(self):
        """Everything inside the gauge has been drawn"""
        screen = self.screen
        screen.noting = False
        box = screen.box
        if box is not None:
            box = box.clip(self.rect)
        cleared = self.cleared
        if box is not None and cleared is not None and \
                box.colliderect(cleared):
            screen.mark(box.union(cleared))
        else:
            for rect in (box, cleared):
                if rect is not None:
                    screen.mark(rect)
        self.inside = box

    def pulse(self, theme, radius, strength):
        """A ring of the accent colour, radius in canvas pixels"""
        if strength <= 0.01:
            return
        from pygame import gfxdraw
        surface = self.screen.surface
        accent = THEMES[theme][3]
        r = radius * self.screen.s
        half = self.screen.px(4)
        surface.set_clip(self.rect)
        for k in range(-half, half + 1):
            level = strength * (1.0 - abs(k) / (half + 1.0))
            if r + k >= 1:
                gfxdraw.aacircle(surface, self.cx, self.cy, int(r + k),
                                 tuple(int(c * level) for c in accent))
        surface.set_clip(None)
        reach = int(r) + half + 1
        self.screen.note(self.screen.pygame.Rect(
            self.cx - reach, self.cy - reach, 2 * reach + 1,
            2 * reach + 1).clip(self.rect))


class Digits(object):
    """The large digits of the result, shading from white at the top to the
    accent colour of each theme at the bottom"""

    def __init__(self, screen):
        pygame = screen.pygame
        self.screen = screen
        s = screen.s
        self.w, self.h = screen.px(DIGIT_W), screen.px(DIGIT_H)
        ss = SUPERSAMPLE
        k = s * ss
        stroke = DIGIT_STROKE * k
        margin = DIGIT_STROKE + 2.0
        sx = (DIGIT_W - 2.0 * margin) / 4.0
        sy = (DIGIT_H - 2.0 * margin) / 8.0

        masks = []
        for paths in DIGIT_PATHS:
            big = screen.new((self.w * ss, self.h * ss))
            for closed, points in paths:
                line = self.rounded(points, closed, margin, sx, sy)
                self.stroke(big, [(x * k, y * k) for x, y in line], stroke)
            masks.append(pygame.transform.smoothscale(big, (self.w, self.h)))
        # The decimal point sits on the base line, in a narrower cell
        big = screen.new((self.w * ss, self.h * ss))
        pygame.draw.circle(big, WHITE,
                           (int((DOT_ADV - 12.0) / 2.0 * k),
                            int((DIGIT_H - margin) * k)),
                           int(stroke * 1.25))
        masks.append(pygame.transform.smoothscale(big, (self.w, self.h)))

        self.sprites = []
        for theme in range(len(THEMES)):
            bottom = mix(WHITE, THEMES[theme][3], 110 / 255.0)
            shade = screen.new((self.w, self.h))
            for y in range(self.h):
                shade.fill(mix(WHITE, bottom, y / float(self.h - 1)),
                           (0, y, self.w, 1))
            sprites = []
            for mask in masks:
                sprite = mask.copy()
                sprite.blit(shade, (0, 0), special_flags=screen.MULT)
                sprites.append(screen.finish(sprite))
            self.sprites.append(sprites)

    @staticmethod
    def rounded(points, closed, margin, sx, sy):
        """The path with every rounded corner replaced by a curve"""
        n = len(points)
        pts = [(margin + p[0] * sx, margin + p[1] * sy) for p in points]
        out = []
        for i in range(n):
            cx, cy = pts[i]
            square = len(points[i]) > 2
            if square or (not closed and i in (0, n - 1)):
                out.append((cx, cy))
                continue
            ax, ay = pts[(i - 1) % n]
            bx, by = pts[(i + 1) % n]
            la = math.hypot(ax - cx, ay - cy)
            lb = math.hypot(bx - cx, by - cy)
            ca = min(la / 2.0, DIGIT_CORNER)
            cb = min(lb / 2.0, DIGIT_CORNER)
            ax, ay = cx + (ax - cx) * ca / la, cy + (ay - cy) * ca / la
            bx, by = cx + (bx - cx) * cb / lb, cy + (by - cy) * cb / lb
            for step in range(9):
                t = step / 8.0
                u = 1.0 - t
                out.append((u * u * ax + 2 * u * t * cx + t * t * bx,
                            u * u * ay + 2 * u * t * cy + t * t * by))
        if closed:
            out.append(out[0])
        return out

    def stroke(self, surface, line, half):
        """A line with round ends and joins, half is half its width"""
        draw = self.screen.pygame.draw
        for (x0, y0), (x1, y1) in zip(line, line[1:]):
            length = math.hypot(x1 - x0, y1 - y0)
            if length > 0.0:
                nx = -(y1 - y0) / length * half
                ny = (x1 - x0) / length * half
                draw.polygon(surface, WHITE, ((x0 + nx, y0 + ny),
                                              (x1 + nx, y1 + ny),
                                              (x1 - nx, y1 - ny),
                                              (x0 - nx, y0 - ny)))
        for x, y in line:
            draw.circle(surface, WHITE, (int(x), int(y)), int(half))

    def draw(self, theme, string, cx, top):
        """A number centred on canvas position cx with its top at top"""
        screen = self.screen
        width = sum(DOT_ADV if ch == "." else DIGIT_ADV for ch in string) - \
            (DIGIT_ADV - DIGIT_W)
        x = cx - width / 2.0
        for ch in string:
            glyph = 10 if ch == "." else ord(ch) - ord("0")
            if 0 <= glyph <= 10:
                screen.blit(self.sprites[theme][glyph],
                            (screen.x(x), screen.y(top)))
            x += DOT_ADV if ch == "." else DIGIT_ADV


# ----- The dashboard ---------------------------------------------------------

class Dashboard(object):
    def __init__(self, pygame, surface, baseline=None, logo=LOGO_FILE):
        pygame.font.init()
        self.pygame = pygame
        self.screen = Screen(pygame, surface)
        self.gauge = Gauge(self.screen)
        self.digits = Digits(self.screen)
        self.baseline = baseline or {}
        self.tiles_y = TILES_Y if self.baseline else TILES_Y_ONE
        self.logo = self.load_logo(logo)

        self.info = ["wolfDemo", WAITING]
        self.status = ""
        self.run = 0
        # The "make multi" firmware has several builds that take turns: their
        # names and which one this run is of. None for one build on its own.
        self.builds = []
        self.build = None
        self.build_said = False     # the board has said so for this run
        self.kept_runs = {}     # the last whole run of each build
        self.kept_totals = {}   # and how many results it had
        self.latest = {}        # the newest of each result, for each build
        self.orphans = []       # the run before, when its build is not known
        self.total = 0          # results in a run, 0 until one has been seen
        self.results = []       # this run
        self.ghosts = []        # the run before of the same build
        self.before = {}        # the run before, of whichever build
        self.before_build = None    # and which build that was
        self.shown = None       # the result on the gauge
        self.previous = None    # the one it is changing from
        self.peak = None        # the result that used the most stack
        self.ratios = []        # this run against the baseline
        self.complete = False
        self.whole = False      # this run was seen from its start, no gaps
        self.scene = "wait"     # wait, boot, result or idle
        self.scene_start = 0.0
        self.scene_done = False
        self.bar_cache = {}
        self.layout()
        self.draw_all()

    # ----- Layout of the chart and the table ---------------------------------

    def count(self):
        """How many results the chart and the table have room for"""
        return max(self.total or DEFAULT_TOTAL, len(self.results))

    def layout(self):
        n = self.count()
        self.slots = n
        self.rows = (n + TABLE_COLS - 1) // TABLE_COLS
        self.row_h = min(TABLE_ROW_MAX, TABLE_H // self.rows)
        self.col_w = (RIGHT_W - (TABLE_COLS - 1) * TABLE_GAP) // TABLE_COLS
        self.bar_cache.clear()

    def bar_x(self, i):
        return RIGHT_X + i * RIGHT_W // self.slots

    def result(self, i):
        """The result in slot i and whether it is from the run before"""
        if i < len(self.results):
            return self.results[i], False
        if i < len(self.ghosts):
            return self.ghosts[i], True
        return None, False

    # ----- Things on the screen ----------------------------------------------

    def draw_all(self):
        screen = self.screen
        screen.surface.fill(BLACK)
        self.gauge.reset()
        self.draw_header()
        self.draw_gauge(0.0)
        self.draw_tiles()
        self.draw_chart()
        self.draw_table()
        screen.dirty = [screen.surface.get_rect()]

    def load_logo(self, path):
        """The wolf of the wolfSSL logo as a sprite, or None if there is no
        logo file or it cannot be read. In the file the wolf is black, for
        a white page. Here it is white, and the arcs are the blue of the
        rest of the display."""
        pygame = self.pygame
        screen = self.screen
        try:
            with open(path, "rb") as f:
                data = f.read()
            data = data.replace(b'<path d=', b'<path fill="#FFFFFF" d=')
            data = data.replace(b"#1FBECB", ("#%02X%02X%02X" % CYAN).encode())
            image = pygame.image.load(io.BytesIO(data), "logo.svg")
            width, height = image.get_size()
            top = image.subsurface((0, 0, width, int(height * LOGO_WOLF)))
            box = top.get_bounding_rect()
            # On black before it is made smaller, for clean edges
            wolf = screen.new(box.size)
            wolf.blit(top, (0, 0), box)
            h = screen.px(LOGO_H)
            wolf = pygame.transform.smoothscale(
                wolf, (max(1, box.w * h // box.h), h))
            return screen.finish(wolf)
        except Exception:  # pylint: disable=broad-except
            return None

    def draw_header(self):
        screen = self.screen
        screen.fill(BLACK, 0, 0, V_W, HEAD_RULE_Y + 2)
        x = MARGIN
        if self.logo is not None:
            w, h = self.logo.get_size()
            screen.blit(self.logo, (screen.x(x), screen.y(48) - h // 2))
            x += w / screen.s + 20
        screen.text("wolf", 104, WHITE, x, 52)
        x += screen.text_width("wolf", 104)
        screen.text("SSL", 104, CYAN, x, 52)
        x += screen.text_width("SSL", 104)
        screen.text("wolfCrypt benchmark", 40, GREY, x + 28, 60)
        screen.text(self.info[0], 40, TEXT, V_W - MARGIN, 36, "r")
        line = self.info[1]
        if self.status:
            line = self.status
        elif self.run:
            line += "   run %d" % self.run
        screen.text(line, 32, GREY, V_W - MARGIN, 74, "r")
        screen.fill(RULE, MARGIN, HEAD_RULE_Y, V_W - 2 * MARGIN, 2)
        screen.mark(screen.rect(0, 0, V_W, HEAD_RULE_Y + 2))

    def draw_progress(self, theme, part=None):
        """The result counter and the progress of the run, in the gap at the
        bottom of the gauge"""
        screen = self.screen
        accent = THEMES[theme][3]
        n = len(self.results)
        if part is None:
            if n == 0:
                return
            label = "%d / %d" % (n, self.total) if self.total >= n \
                else "%d" % n
            screen.text(label, 44, GREY, GAUGE_CX, GAUGE_CY + 184, "c")
            if self.total < n:
                return
            part = n / float(self.total)
        screen.fill(mix(BLACK, accent, 0.2), GAUGE_CX - 100, GAUGE_CY + 214,
                    200, 8)
        screen.fill(accent, GAUGE_CX - 100, GAUGE_CY + 214,
                    max(0.01, 200 * clamp01(part)), 8)

    def draw_gauge(self, t):
        """The gauge and everything inside it for the scene, t 0..1"""
        screen = self.screen
        if self.scene == "result":
            self.draw_result(t)
        elif self.scene == "boot":
            u = clamp01(t / 0.85)
            sweep = ease_out(u * 2.0) if u < 0.5 else \
                1.0 - ease_out((u - 0.5) * 2.0)
            level = clamp01(t / 0.35)
            self.gauge.draw(SYM, sweep, 1.0)
            self.gauge.pulse(SYM, 20 + 240 * ease_out(clamp01(t / 0.5)),
                             1.0 - clamp01(t / 0.5))
            screen.text("wolf", 120, WHITE, GAUGE_CX - 4, GAUGE_CY - 50, "r",
                        level)
            screen.text("SSL", 120, CYAN, GAUGE_CX - 4, GAUGE_CY - 50, "l",
                        level)
            screen.text("wolfCrypt benchmark", 46, CYAN, GAUGE_CX,
                        GAUGE_CY + 30, "c", level)
            if self.build is not None:
                screen.text(self.builds[self.build], 64, WHITE, GAUGE_CX,
                            GAUGE_CY + 104, "c", level)
            screen.text("run %d" % self.run, 44, GREY, GAUGE_CX,
                        GAUGE_CY + 184, "c", level)
        elif self.scene == "idle":
            beat = (t * IDLE_S) % 1.0
            accent = THEMES[PQ][3]
            self.gauge.draw(PQ, 1.0 - t, 0.5, beat)
            if t < 1.0:
                # Not in what is left on the screen until the next run
                self.gauge.pulse(PQ, 20 + 240 * ease_out(beat),
                                 (1.0 - beat) * (1.0 - beat) * 0.8)
            screen.text("run %d" % self.run, 60, WHITE, GAUGE_CX,
                        GAUGE_CY - 150, "c")
            screen.text("COMPLETE", 46, accent, GAUGE_CX, GAUGE_CY - 102, "c")
            self.digits.draw(PQ, "%d" % len(self.results), GAUGE_CX,
                             GAUGE_CY - 75)
            screen.text("results", 46, accent, GAUGE_CX, GAUGE_CY + 78, "c")
        else:
            self.gauge.draw(SYM, 0.0)
            screen.text("wolf", 120, WHITE, GAUGE_CX - 4, GAUGE_CY - 50, "r")
            screen.text("SSL", 120, CYAN, GAUGE_CX - 4, GAUGE_CY - 50, "l")
            screen.text(self.status or "waiting for a result", 40, GREY,
                        GAUGE_CX, GAUGE_CY + 30, "c")
        self.gauge.done()

    def draw_result(self, t):
        """The change from one result to the next, as on the round display:
        a ring pulses out, the number counts and the gauge sweeps"""
        screen = self.screen
        to = self.shown
        old = self.previous
        theme = to.theme
        accent = THEMES[theme][3]
        u_text = clamp01(t / 0.30)
        u_sweep = clamp01((t - 0.08) / 0.72)
        u_pulse = clamp01(t / 0.55)

        old_gauge = old.gauge if old else 0.0
        if old and old.unit == to.unit:
            value = old.value + (to.value - old.value) * ease_out(u_sweep)
        else:
            value = to.value * ease_out(u_sweep)

        self.gauge.draw(theme,
                        old_gauge + (to.gauge - old_gauge) *
                        ease_out_back(u_sweep),
                        0.35 + 0.65 * (1.0 - clamp01((t - 0.75) / 0.25)),
                        clamp01((t - 0.25) / 0.60))
        self.gauge.pulse(theme, 20 + 240 * ease_out(u_pulse),
                         (1.0 - u_pulse) * (1.0 - u_pulse))

        for size, colour, y, new, was in (
                (60, WHITE, -150, to.title, old.title if old else ""),
                (46, accent, -102, to.sub, old.sub if old else ""),
                (46, accent, 78, UNIT_NAMES[to.unit],
                 UNIT_NAMES[old.unit] if old else "")):
            if new == was or u_text >= 1.0:
                screen.text(new, size, colour, GAUGE_CX, GAUGE_CY + y, "c")
            else:
                # The old text rises out and the new text rises in
                screen.text(was, size, colour, GAUGE_CX,
                            GAUGE_CY + y - 18 * u_text, "c", 1.0 - u_text)
                screen.text(new, size, colour, GAUGE_CX,
                            GAUGE_CY + y + 18 * (1.0 - u_text), "c", u_text)
        self.digits.draw(theme, format_value(value), GAUGE_CX, GAUGE_CY - 75)
        self.draw_progress(theme)

    def tile(self, n, label, value, detail="", colour=TEXT, wide=False):
        """One of the tiles under the gauge. A wide one has its row to
        itself."""
        screen = self.screen
        x = MARGIN + (n % 2) * (TILE_W + TILE_GAP)
        y = self.tiles_y + (n // 2) * (TILE_H + TILE_GAP)
        w = 2 * TILE_W + TILE_GAP if wide else TILE_W
        screen.fill(BLACK, x, y, w, TILE_H)
        screen.fill(RULE, x, y, w, 2)
        screen.text(label, 30, GREY, x, y + 28, clip_w=w)
        screen.text(value, 64, colour, x, y + 72, clip_w=w)
        screen.text(detail, 30, GREY, x, y + 116, clip_w=w)
        screen.mark(screen.rect(x, y, w, TILE_H))

    def clear_tiles(self):
        """All the room there is for tiles, for when they change places"""
        screen = self.screen
        screen.fill(BLACK, MARGIN, TILES_Y, TILES_W, V_H - TILES_Y)
        screen.mark(screen.rect(MARGIN, TILES_Y, TILES_W, V_H - TILES_Y))

    def draw_build_tiles(self):
        """A tile for each build of the firmware: its result for what is on
        the gauge, from this run for the build that is running and from
        their last runs for the others. From the second build on, how many
        times faster it is than the first."""
        screen = self.screen
        n = len(self.builds)
        w = (TILES_W - (n - 1) * BUILD_TILE_GAP) / float(n)
        y = TILES_Y
        shown = self.shown
        key = compare_key(shown) if shown else None
        first = self.latest.get(0, {}).get(key)
        accent = THEMES[shown.theme][3] if shown else CYAN
        screen.fill(BLACK, MARGIN, y, TILES_W, BUILD_TILE_H)
        for i, name in enumerate(self.builds):
            x = MARGIN + i * (w + BUILD_TILE_GAP)
            running = i == self.build
            r = shown if running else self.latest.get(i, {}).get(key)
            if running:
                screen.fill(accent, x, y, w, 4)
            else:
                screen.fill(RULE, x, y, w, 2)
            screen.text(name, 32, WHITE if running else GREY, x, y + 30,
                        clip_w=w)
            if r is None:
                screen.text("-", 68, STALE, x, y + 80)
                continue
            screen.text(format_value(r.value), 68,
                        WHITE if running else mix(BLACK, TEXT, 0.72),
                        x, y + 80, clip_w=w)
            screen.text(UNIT_NAMES[r.unit], 28, GREY, x, y + 126)
            if i == 0:
                continue
            if first is not None and first.rate() > 0 and r.rate() > 0:
                ratio = r.rate() / first.rate()
                if ratio >= 1.05:
                    colour = THEMES[PQ][3]
                elif ratio < 0.95:
                    colour = THEMES[PK][3]
                else:
                    colour = GREY
                screen.text(format_ratio(ratio), 46, colour, x, y + 174)
        screen.mark(screen.rect(MARGIN, y, TILES_W, BUILD_TILE_H))

    def draw_tiles(self):
        if self.builds:
            self.draw_build_tiles()
            return
        r = self.shown
        if r is not None and r.stack is not None:
            self.tile(0, "STACK USED", "%d B" % r.stack,
                      (r.title + " " + r.sub.lower()).strip())
        else:
            self.tile(0, "STACK USED", "-")
        if self.peak is not None:
            self.tile(1, "PEAK STACK", "%d B" % self.peak.stack,
                      (self.peak.title + " " + self.peak.sub.lower()).strip(),
                      THEMES[self.peak.theme][3])
        else:
            self.tile(1, "PEAK STACK", "-")
        if self.baseline:
            base = self.baseline.get("results", {}).get(compare_key(r)) \
                if r else None
            label = "VS " + self.baseline.get("label", "baseline").upper()
            if base and r.rate() > 0:
                mean = math.exp(sum(math.log(v) for v in self.ratios) /
                                len(self.ratios)) if self.ratios else 1.0
                self.tile(2, label, "x %.2f" % (r.rate() / base),
                          "x %.2f over this run" % mean,
                          THEMES[PQ][3], wide=True)
            else:
                self.tile(2, label, "-", wide=True)

    def bar_sprite(self, theme, width, ghost):
        """A bar of the chart at its full height: the gauge colours from
        the bottom to the top"""
        key = (theme, width, ghost)
        sprite = self.bar_cache.get(key)
        if sprite is None:
            screen = self.screen
            h = screen.px(CHART_H)
            sprite = screen.new((width, h))
            for y in range(h):
                sprite.fill(gauge_colour(theme, 1.0 - y / float(h - 1),
                                         0.24 if ghost else 1.0),
                            (0, y, width, 1))
            sprite = screen.finish(sprite)
            self.bar_cache[key] = sprite
        return sprite

    def before_names(self):
        """The run before, to draw faintly behind the chart of this one, as
        what was measured and the result. With several builds that take
        turns it was of the build before this one, or of the one before
        that when it ran only a few of what this one runs: a build can be
        of just the algorithms it is there to show."""
        self.before_build = None
        if self.build is None:
            return dict((compare_key(r), r) for r in self.ghosts)
        # How many results this build has, or until it has had a whole run
        # the most that another has
        total = self.total or max([len(names) for build, names in
                                   self.latest.items()
                                   if build != self.build] or [0])
        for back in range(1, len(self.builds)):
            other = (self.build - back) % len(self.builds)
            names = self.latest.get(other, {})
            if names and 2 * len(names) >= total:
                self.before_build = other
                return dict(names)
        return {}

    def draw_bar(self, i, grow=1.0, hot=False, marked=False):
        """Bar i of the chart, over the bar of the same result in the run
        before, which shows above it or as a notch in it. grow 0..1 is how
        much of its height it has, a hot bar has a white tip and a marked
        one is picked out on the base line."""
        screen = self.screen
        x0 = screen.x(self.bar_x(i))
        x1 = screen.x(self.bar_x(i + 1))
        w = max(1, x1 - x0 - (screen.px(3) if x1 - x0 > 6 else 1))
        top = screen.y(CHART_Y)
        h = screen.px(CHART_H)
        rect = self.pygame.Rect(x0, top, x1 - x0, h + screen.px(6))
        screen.surface.fill(BLACK, rect)

        # What is, or will be, measured here says which result of the run
        # before goes behind it
        r, _ = self.result(i)
        behind = self.before.get(compare_key(r)) if r is not None else None
        was = 0
        for r, ghost in ((behind, True),
                         (self.results[i] if i < len(self.results) else None,
                          False)):
            if r is None:
                continue
            bar = max(screen.px(4), int(h * r.gauge *
                                         (1.0 if ghost else grow)))
            screen.surface.blit(self.bar_sprite(r.theme, w, ghost),
                                (x0, top + h - bar), (0, h - bar, w, bar))
            if ghost:
                was = bar
            elif bar - was >= screen.px(8) and was > 0:
                # The bar hides the one behind it: a notch where its top is
                screen.surface.fill(BLACK, (x0, top + h - was, w,
                                            screen.px(3)))
            if hot and not ghost:
                screen.surface.fill(WHITE, (x0, top + h - bar, w,
                                            screen.px(4)))
        screen.surface.fill(WHITE if marked else RULE,
                            (x0, top + h + screen.px(2), x1 - x0,
                             screen.px(3)))
        screen.mark(rect)

    def draw_chart_label(self):
        screen = self.screen
        screen.fill(BLACK, RIGHT_X, CHART_LABEL_Y - 18, RIGHT_W, 36)
        if self.shown is None:
            screen.text("THE RUN SO FAR", 32, GREY, RIGHT_X, CHART_LABEL_Y)
        else:
            theme = self.shown.theme
            screen.text(THEME_NAMES[theme], 32, THEMES[theme][3], RIGHT_X,
                        CHART_LABEL_Y)
            screen.text(THEME_SCALES[theme], 32, GREY, V_W - MARGIN,
                        CHART_LABEL_Y, "r")
        screen.mark(screen.rect(RIGHT_X, CHART_LABEL_Y - 18, RIGHT_W, 36))

    def draw_chart_key(self):
        """Under the chart: a line under the bars of each kind of algorithm
        in its colour, and which colour is which"""
        screen = self.screen
        screen.fill(BLACK, RIGHT_X, CHART_KEY_Y, RIGHT_W, 34)
        start = 0
        while start < self.slots:
            r, _ = self.result(start)
            if r is None:
                break
            end = start
            while end + 1 < self.slots:
                nxt, _ = self.result(end + 1)
                if nxt is None or nxt.theme != r.theme:
                    break
                end += 1
            x0 = self.bar_x(start)
            x1 = self.bar_x(end + 1) - 3
            accent = THEMES[r.theme][3]
            screen.fill(mix(BLACK, accent, 0.6), x0, CHART_KEY_Y, x1 - x0, 3)
            start = end + 1
        x = RIGHT_X
        for theme in (SYM, PK, PQ):
            accent = THEMES[theme][3]
            screen.fill(accent, x, CHART_KEY_Y + 13, 14, 14)
            screen.text(THEME_NAMES[theme], 26, accent, x + 24,
                        CHART_KEY_Y + 20)
            x += 24 + screen.text_width(THEME_NAMES[theme], 26) + 44
        if self.before_build is not None:
            # Whose run the faint bars and the notches are
            label = "FAINT BARS: " + self.builds[self.before_build]
            x = V_W - MARGIN - screen.text_width(label, 26)
            screen.fill(mix(BLACK, GREY, 0.45), x - 24, CHART_KEY_Y + 13,
                        14, 14)
            screen.text(label, 26, GREY, x, CHART_KEY_Y + 20)
        screen.mark(screen.rect(RIGHT_X, CHART_KEY_Y, RIGHT_W, 34))

    def draw_chart(self):
        self.draw_chart_label()
        for i in range(self.slots):
            self.draw_bar(i)
        self.draw_chart_key()

    def draw_row(self, i, newest=False):
        """Row i of the table: the name and the result over a bar. Results
        of the run before are greyed until they are measured again."""
        screen = self.screen
        col, row = divmod(i, self.rows)
        x = RIGHT_X + col * (self.col_w + TABLE_GAP)
        y = TABLE_Y + row * self.row_h
        h = self.row_h - 3
        # No larger than the longest names have room for, when a run is of
        # just a few results
        size = min(23, int(self.row_h * 1.12))
        screen.fill(BLACK, x, y, self.col_w, self.row_h)
        r, ghost = self.result(i)
        if r is not None:
            accent = THEMES[r.theme][3]
            if newest:
                bar, name, value = 0.62, WHITE, WHITE
            elif ghost:
                bar, name, value = 0.10, STALE, STALE
            else:
                bar, name, value = 0.30, TEXT, TEXT
            screen.fill(mix(BLACK, accent, 0.07), x, y, self.col_w, h)
            screen.fill(mix(BLACK, accent, bar), x, y,
                        max(2, self.col_w * r.gauge), h)
            unit = UNIT_NAMES[r.unit]
            unit_w = screen.text_width("MiB/s", size - 6)
            screen.text(unit, size - 6, name if newest else
                        mix(BLACK, accent, 0.45 if ghost else 0.9),
                        x + self.col_w - 8, y + h / 2.0 + 1, "r")
            number = format_value(r.value)
            screen.text(number, size, value, x + self.col_w - 16 - unit_w,
                        y + h / 2.0, "r")
            label = r.title + ("  " + r.sub.lower() if r.sub else "")
            screen.text(label, size, name, x + 8, y + h / 2.0,
                        clip_w=self.col_w - 40 - unit_w -
                        screen.text_width(number, size))
        screen.mark(screen.rect(x, y, self.col_w, self.row_h))

    def draw_table(self):
        screen = self.screen
        screen.fill(BLACK, RIGHT_X, TABLE_Y, RIGHT_W, TABLE_H)
        for i in range(self.slots):
            self.draw_row(i)
        # All of it, as the rows may not reach as far as they did before
        screen.mark(screen.rect(RIGHT_X, TABLE_Y, RIGHT_W, TABLE_H))

    # ----- What the board says -----------------------------------------------

    def set_status(self, status):
        if status != self.status:
            self.status = status
            if status:
                # The port has gone, and some of the run with it
                self.whole = False
            self.draw_header()
            if self.scene == "wait":
                self.draw_gauge(0.0)

    def start_scene(self, scene, now):
        self.scene = scene
        self.scene_start = now
        self.scene_done = False

    def handle_line(self, raw, now):
        """A line of output from the board"""
        banner = "\x1b[2J" in raw
        line = ANSI_RE.sub("", raw).strip()
        if banner:
            self.start_run(line, now)
            return
        m = re.match(r"wolfSSL (\S+) \((.*)\), benchmark run (\d+)", line)
        if m:
            self.info[1] = "wolfSSL %s (%s)" % (m.group(1), m.group(2))
            self.run = int(m.group(3))
            self.draw_header()
            return
        m = re.match(r"Build (\d+) of (\d+): (.+)$", line)
        if m:
            names = [name.strip() for name in m.group(3).split(",")]
            index = int(m.group(1)) - 1
            if len(names) == int(m.group(2)) and 0 <= index < len(names):
                self.set_builds(names, index)
            return
        if line.startswith("Benchmark complete"):
            self.end_run(now)
            return
        r = parse_result(line)
        if r is not None:
            self.add_result(r, now)

    def start_run(self, line, now):
        """The banner at the start of a run: "wolfSSL STM32U585 @ 160 MHz,
        hardware accelerated\""""
        if line.startswith("wolfSSL "):
            line = line[8:]
        self.info[0] = line or self.info[0]
        if self.whole:
            # What there was of the last run, in front of the one before it
            # of the same build. A run that was joined part way through is
            # not in the order of this one, so is not kept.
            self.kept_runs[self.build] = \
                self.results + self.ghosts[len(self.results):]
        self.whole = True
        # A run that was joined part way through has no build until this one
        # says which it is, see set_builds()
        self.orphans = self.results if self.build is None else []
        self.results = []
        # The builds take turns. The board says which one this is in a
        # moment, see set_builds().
        build = self.build
        if self.builds:
            build = 0 if build is None else (build + 1) % len(self.builds)
        self.build_said = False
        self.use_build(build)
        self.ratios = []
        self.peak = None
        self.shown = None
        self.previous = None
        self.complete = False
        self.run += 1           # until the next line says which it is
        if self.count() != self.slots:
            self.layout()
        self.screen.texts.clear()
        self.start_scene("boot", now)
        self.draw_header()
        self.draw_tiles()
        self.draw_chart()
        self.draw_table()

    def use_build(self, build):
        """Which build this run is of. The table and the size of the chart
        start as the last run of the same build."""
        self.build = build
        self.ghosts = self.kept_runs.get(build, [])
        self.total = self.kept_totals.get(build, 0)
        self.before = self.before_names()

    def set_builds(self, names, index):
        """The board has said which builds it has and which one this run is
        of, just after the banner. No builds and None are for a board that
        has one build."""
        self.build_said = True
        if names == self.builds and index == self.build:
            return
        if names != self.builds:
            # Not the firmware it was
            self.builds = names
            self.kept_runs = {}
            self.kept_totals = {}
            self.latest = {}
            if names:
                # The run before this one was of the build before this one
                other = (index - 1) % len(names)
                for r in self.orphans:
                    self.latest.setdefault(other, {})[compare_key(r)] = r
            self.clear_tiles()
        self.use_build(index)
        self.layout()
        self.draw_tiles()
        self.draw_chart()
        self.draw_table()

    def end_run(self, now):
        if self.whole and self.results:
            # Only a run seen from its start says how many results there are
            self.total = len(self.results)
            self.kept_totals[self.build] = self.total
        self.complete = True
        if self.results:
            self.draw_bar(len(self.results) - 1)
            self.draw_row(len(self.results) - 1)
        self.draw_tiles()
        self.start_scene("idle", now)

    def add_result(self, r, now):
        if self.builds and self.whole and not self.build_said:
            # A run from its start that did not say which build it is: the
            # firmware is no longer the one with several
            self.set_builds([], None)
        index = len(self.results)
        if self.info[1] == WAITING:
            self.info[1] = "joined part way through a run"
            self.draw_header()
        if index > 0:
            # The result before this one is no longer the newest
            self.draw_bar(index - 1)
            self.draw_row(index - 1)
        self.results.append(r)
        if index >= self.slots:
            # More results than there was room for: make room
            self.layout()
            self.draw_chart()
            self.draw_table()

        if r.stack is not None and (self.peak is None or
                                    r.stack > self.peak.stack):
            self.peak = r
        if self.build is not None:
            self.latest.setdefault(self.build, {})[compare_key(r)] = r
        base = self.baseline.get("results", {}).get(compare_key(r))
        if base and r.rate() > 0:
            self.ratios.append(r.rate() / base)

        changed = self.shown is None or self.shown.theme != r.theme
        self.previous = self.shown
        self.shown = r
        self.draw_row(index, True)
        self.draw_tiles()
        if changed:
            self.draw_chart_label()
        if index == 0 or changed:
            self.draw_chart_key()
        self.start_scene("result", now)

    # ----- Every frame -------------------------------------------------------

    def animating(self):
        return not self.scene_done and self.scene != "wait"

    def update(self, now):
        """Draw what has changed by now. Returns the parts of the screen to
        send to the display."""
        screen = self.screen
        if self.animating():
            length = {"boot": BOOT_S, "result": ANIM_S, "idle": IDLE_S}
            t = clamp01((now - self.scene_start) / length[self.scene])
            self.draw_gauge(t)
            if self.scene == "result":
                grow = clamp01(ease_out_back(clamp01((t - 0.08) / 0.72)))
                self.draw_bar(len(self.results) - 1, grow, t < 1.0, True)
            if t >= 1.0:
                self.scene_done = True

        # Each part once, however many times it was drawn on
        dirty = []
        seen = set()
        for rect in screen.dirty:
            key = tuple(rect)
            if key not in seen:
                seen.add(key)
                dirty.append(rect)
        screen.dirty = []
        return dirty

    def record(self):
        """This run as a baseline for another to be compared with"""
        return {"label": self.info[0].split(", ")[-1],
                "results": dict((compare_key(r), r.rate())
                                for r in self.results)}


# ----- Main ------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(
        description="Full screen dashboard for the wolfDemo wolfCrypt "
                    "benchmark")
    ap.add_argument("port", nargs="?",
                    help="serial port of the board, like /dev/ttyUSB0 or COM3")
    ap.add_argument("baud", nargs="?", type=int, default=115200,
                    help="baud rate (default 115200)")
    ap.add_argument("--demo", action="store_true",
                    help="show made up results, without a board")
    ap.add_argument("--replay", metavar="FILE",
                    help="show a capture of the board's output")
    ap.add_argument("--speed", type=float, default=1.0,
                    help="how many times faster to replay a capture")
    ap.add_argument("--window", metavar="WxH",
                    help="a window of this size instead of the whole screen")
    ap.add_argument("--fb", metavar="DEV",
                    help="draw to this Linux framebuffer, like /dev/fb0 "
                         "(the default on a console with no desktop)")
    ap.add_argument("--fb-mode", metavar="WxHxBPP",
                    help="the size and depth of the framebuffer, if it "
                         "cannot be read from it")
    ap.add_argument("--fps", type=float, default=30.0,
                    help="most frames per second to draw (default 30)")
    ap.add_argument("--stats", action="store_true",
                    help="say how long the frames took, when it exits")
    ap.add_argument("--logo", metavar="FILE", default=LOGO_FILE,
                    help="the wolfSSL logo as an SVG file (default "
                         "wolfssl_logo.svg, next to this script)")
    ap.add_argument("--baseline", metavar="FILE",
                    help="compare each result with a run saved by --record")
    ap.add_argument("--record", metavar="FILE",
                    help="save each complete run to compare others with")
    args = ap.parse_args()
    if not (args.port or args.demo or args.replay):
        ap.error("give a serial port, --demo or --replay FILE")

    os.environ.setdefault("PYGAME_HIDE_SUPPORT_PROMPT", "1")
    try:
        import pygame
    except ImportError:
        sys.exit("pygame is needed: sudo apt install python3-pygame, or "
                 "pip3 install pygame")

    baseline = None
    if args.baseline:
        with open(args.baseline) as f:
            baseline = json.load(f)
        # One saved before the names were made the same for every build
        baseline["results"] = dict(
            (compare_name(k), v)
            for k, v in baseline.get("results", {}).items())

    # With no desktop to open a window on, draw to the framebuffer
    fb = args.fb
    if not fb and not args.window and sys.platform.startswith("linux") and \
            not os.environ.get("DISPLAY") and \
            not os.environ.get("WAYLAND_DISPLAY") and \
            os.path.exists("/dev/fb0"):
        fb = "/dev/fb0"
    if fb:
        mode = None
        if args.fb_mode:
            mode = tuple(int(v) for v in args.fb_mode.lower().split("x"))
        out = FramebufferOutput(pygame, fb, mode)
    else:
        size = None
        if args.window:
            size = tuple(int(v) for v in args.window.lower().split("x"))
        out = WindowOutput(pygame, size)

    stop = threading.Event()
    lines = queue.Queue()
    for name in ("SIGINT", "SIGTERM", "SIGHUP"):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), lambda *_: stop.set())

    def reader():
        if args.demo:
            source = demo_lines(stop)
        elif args.replay:
            source = replay_lines(args.replay, args.speed, stop)
        else:
            source = serial_lines(args.port, args.baud, stop,
                                  lambda s: lines.put(("status", s)))
        for line in source:
            lines.put(("line", line))
            if stop.is_set():
                break

    thread = threading.Thread(target=reader)
    thread.daemon = True
    thread.start()

    stats = [0, 0.0, 0.0]       # frames, seconds in all, the longest
    try:
        dash = Dashboard(pygame, out.surface, baseline, args.logo)
        out.present(dash.update(time.monotonic()))
        frame = 1.0 / args.fps
        while not stop.is_set():
            start = time.monotonic()
            try:
                # Wait for a line when there is nothing to animate
                kind, value = lines.get(timeout=0.001 if dash.animating()
                                        else 0.1)
                while True:
                    if kind == "status":
                        dash.set_status(value)
                    else:
                        was_complete = dash.complete
                        dash.handle_line(value, time.monotonic())
                        # Only a run seen from its start to its end: one
                        # that the board was unplugged in the middle of
                        # would replace a whole one with a part
                        if args.record and dash.complete and \
                                not was_complete and dash.whole and \
                                dash.results:
                            with open(args.record, "w") as f:
                                json.dump(dash.record(), f, indent=1)
                    kind, value = lines.get_nowait()
            except queue.Empty:
                pass
            drawing = time.monotonic()
            rects = dash.update(drawing)
            if rects:
                out.present(rects)
                took = time.monotonic() - drawing
                stats[0] += 1
                stats[1] += took
                stats[2] = max(stats[2], took)
            if out.quit_requested():
                break
            spare = frame - (time.monotonic() - start)
            if dash.animating() and spare > 0.0:
                time.sleep(spare)
    finally:
        stop.set()
        out.close()
    if args.stats and stats[0]:
        print("%d frames, %.1f ms each, %.1f ms the longest" %
              (stats[0], 1000.0 * stats[1] / stats[0], 1000.0 * stats[2]))


if __name__ == "__main__":
    main()
