# wolfDemo STM32U585 board examples

The wolfDemo board is designed by wolfSSL as an example board to show wolfSSL
projects at events such as trade shows. These are example projects for the
board.

## [blinky](blinky)

This is a demo to PWM the LED "bark bars" on the wolfDemo board to show a give a
nice visual display.

## [wolfCrypt-bench](wolfCrypt-bench)

This runs the wolfCrypt benchmark in a loop with the STM32 hardware crypto
(AES, HASH, PKA and TRNG) enabled. It is built with `make` against a wolfSSL
source tree and the STM32CubeU5 package, and can also build a standard C
variant, a software variant with assembly and the wolfCrypt self-test.
`make multi` puts all three variants of the benchmark on the board, which
take turns so that they can be compared. See its
[README](wolfCrypt-bench/README.md) for details.

Each log line output makes the wolf bark, fading the LED "bark bars" from the
smallest to the largest. Log data will be output on the USB's UART at
115200bps. Hold BT2 during reset for an LED-only demo.

It can also show the results on a MIKROE IPS Display 3 Click, a small round
display, with `make DISPLAY3=1`, and a board of the whole run on a MIKROE
IPS Display 2 Click, a square one, with `make DISPLAY2=1`. Each is its own
build option and goes in either mikroBUS socket, so the board can have one
of them or both.

## [wolfTPM-bench](wolfTPM-bench)

This runs the wolfTPM benchmark. It requires the wolfDemo ST33K TPM addon board
to be inserted in mikroBus socket 1. It talks to this board via SPI.

Each log line will cycle the LED "bark bars" one step. The log data will also
be output on the USB's UART at 115200bps.

### NOTE

This is using a patch to fix a bug in the SPI driver for the STM32 HAL. If you
regenerate from the `.ioc` file, this patch will be erased it it will no longer
be able to talk to the TPM. Make sure you backup `stm32h7xx_hal_spi.c` first.

The wolfTPM configuration will also be erased by such an action, and that should
be backed-up too.

## [bench_dash.py](bench_dash.py)

This script takes the live wolfCrypt benchmark output via UART and fills a
screen with it, in the style of the board's own displays: the speedometer for
the result that has just been measured, a chart of the whole run with the run
before it faintly behind, a table of every result, and the stack use. It is
meant for a Raspberry Pi and a monitor next to the board at a trade show, and
is light enough for an original Pi Zero.

With the [three builds in one image](wolfCrypt-bench/README.md#three-builds-in-one-image)
firmware (`make multi`) the builds take turns, and the dashboard compares
them as they run:

- Under the speedometer there is a tile for each build, C, ASM and HW, in
  place of the stack use. Each has that build's result for the algorithm
  that has just been measured: from this run for the build that is running,
  which is picked out, and from their last runs for the other two. Under the
  ASM and HW results is how many times faster they are than C.
- The faint bars behind the chart are the results of the build that ran
  before this one, each behind the bar of the same algorithm. Where the new
  bar is taller and hides it, a notch in the bar marks its height. The key
  under the chart says which build that was. The HW build runs only a few
  of the algorithms, so the run after it, of the C build, has the ASM build
  behind it.
- The table starts each run as the last run of the same build, greyed.

An algorithm that a build does not have, such as AES-192 with the STM32
hardware, shows as "-" in that build's tile.

It needs Python 3 with `pygame`, and `pyserial` if it is there. Nothing else
is used at run time, so it works with no network, but install these while
there is one:

```
sudo apt install python3-pygame python3-serial
```

Usage (on a Raspberry Pi, or any Linux console with no desktop):

```
python3 bench_dash.py /dev/ttyUSB0
```

With no desktop running it draws straight to the framebuffer, `/dev/fb0`, so
Pi OS Lite is all it needs. The user has to be in the `video` and `dialout`
groups, which the first user of Pi OS is. Ctrl-C stops it.

To make a Pi into a display that starts this when it is switched on, see
[pi-display](pi-display/README.md).

The board can be plugged in before or after the script starts, and unplugged
and plugged back in: the script waits for the port. The numbering of the
results and the comparison with the run before start with the first run it
sees from the beginning, and the comparison of the builds needs a run of
each.

The picture scales to the screen. `--stats` prints how long the frames took
when the script stops.

Usage (on a desktop, in Linux, macOS or Windows):

```
pip3 install pygame pyserial
python3 bench_dash.py /dev/ttyUSB0
```

This fills the screen, and Esc or `q` leaves. `--window 1280x720` uses a
window instead.

The wolf in the corner is drawn from [wolfssl_logo.svg](wolfssl_logo.svg),
which the script looks for next to itself, and is left out if the file is not
there.

Other options:

| Option | What it does |
|--------|--------------|
| `--logo FILE` | Another SVG file for the logo |
| `--demo` | Made up results for three builds, with no board |
| `--replay FILE` | Play back a capture of the UART output, `--speed N` times faster |
| `--record FILE` | Save each complete run, to compare others with |
| `--baseline FILE` | Show each result against a run saved with `--record`, such as a `CONFIG=c` run against the hardware one. Not used with the three builds firmware, which is compared with itself |
| `--fb DEV`, `--fb-mode WxHxBPP` | Draw to a framebuffer other than `/dev/fb0`, or to a file |

## [bench_tui.py](bench_tui.py)

This script takes the live wolfCrypt benchmark output via UART and displays it
in a easy to consume table form. This requires Python `rich` to be installed
using the following, or by using your package manager:

```
pip3 install rich
```

Usage (in Linux):

```
python bench_tui.py /dev/ttyUSB0 115200
```

Usage (in Windows):

1. Install Python 3 from the Windows Store
2. Find the COM port for the CH340 on the wolfDemo board (usually `COM3`) by using:

```
pnputil /enum-devices /class Ports
```

3. Install dependencies (PowerShell or Command Prompt):

```
pip install rich pyserial
```

4. Run:

```
python bench_tui.py COM3 115200
```

Usage (in macOS):

```
ls /dev/tty.usbserial*
```

Note the result, and then do the following (assuming the result is
tty.usbserial-1440):

```
python3 bench_tui.py /dev/tty.usbserial-1440
```

A demo mode can be executed using:

```
python bench_tui.py --demo
```

## [bench_tpm_tui.py](bench_tpm_tui.py)

This is very similar to `bench_tui.py`, but is designed to work with the
wolfTPM benchmark output.

Usage (in Linux):

```
python bench_tpm_tui.py /dev/ttyUSB0 115200
```

Usage (in Windows):

```
python bench_tpm_tui.py COM3 115200
```

A demo mode can be executed using:

```
python bench_tpm_tui.py --demo
```
