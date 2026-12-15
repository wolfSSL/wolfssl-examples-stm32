# wolfDemo wolfCrypt Benchmark & Test

Bare-metal wolfCrypt benchmark and self-test for the **wolfDemo** board
(STM32U585CIT6). Demonstrates wolfCrypt with the STM32U5 hardware crypto
engines (AES, HASH, PKA and TRNG), with wolfSSL's Thumb-2 assembly for the
algorithms the hardware does not cover.

The benchmark runs in a loop with a 5 second pause between runs. Each line of
output makes the wolf bark, a quick fade along the LED "bark bars" from the
smallest to the largest. The output can be shown as a live table with
[bench_tui.py](../bench_tui.py), or as a full screen dashboard with
[bench_dash.py](../bench_dash.py).

Each bark takes about a third of a second and holds up the output while it
runs. The benchmark stops its timer before it prints each result, so the
barks make each run longer but do not change the results.

With `DISPLAY3=1` the results are also shown on a round
[IPS Display 3 Click](#speedometer), animated just before each bark. With
`DISPLAY2=1` a square [IPS Display 2 Click](#results-board) keeps a board of
the run. The board can have either of them or both.

`make multi` puts [three builds of the benchmark](#three-builds-in-one-image)
on the board, which take turns: standard C, with assembly, and with the STM32
hardware and assembly.

## Board

| Item | Value |
|------|-------|
| MCU | STM32U585CIT6 (Cortex-M33, 160 MHz) |
| Flash | 2 MB |
| SRAM | 768 KB (+ 16 KB SRAM4, unused) |
| UART | USART1 - PA9 (TX), PA10 (RX) via the CH340G on the USB-C port, 115200 8N1 |
| Clock | HSE 8 MHz -> PLL1 -> 160 MHz, HSI48 for the TRNG |
| Crypto HW | AES (TinyAES), HASH, PKA, TRNG |
| LEDs | PB12, PB13, PB14, PB15 (right to left, smallest bar to largest) |
| Buttons | BT1 - PB4, BT2 - PB5 |
| Display | Optional IPS Display 3 Click (`DISPLAY3=1`) and IPS Display 2 Click (`DISPLAY2=1`) on SPI1 in the mikroBUS sockets |

## Requirements

* [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
  (`arm-none-eabi-gcc`) 11.3 or newer. The linker script uses the `READONLY`
  keyword, which needs binutils 2.38 or newer.
* A wolfSSL source tree. By default the Makefile expects it to be checked out
  next to this repository. The default build needs wolfSSL `master`: the
  latest release ([v5.9.4-stable](https://github.com/wolfSSL/wolfssl/releases))
  fails the AES test when the Thumb-2 assembly and the STM32 AES are used
  together, which was fixed in
  [wolfSSL PR #11747](https://github.com/wolfSSL/wolfssl/pull/11747). Build
  with `ARMASM=0` to use v5.9.4-stable.
* The STM32CubeU5 firmware package. STM32CubeMX / STM32CubeIDE download this
  to `~/STM32Cube/Repository/`, or it can be cloned from
  [GitHub](https://github.com/STMicroelectronics/STM32CubeU5) with its
  submodules. The Makefile defaults to V1.8.0, set `STM32CUBE_FW_U5` for any
  other version (this example was tested with V1.7.0).
* For flashing: [OpenOCD](https://openocd.org/) with an ST-Link or J-Link on
  the JTAG header, or the UART bootloader (see below).

## Quick Start

```bash
# Build the wolfCrypt benchmark (STM32 HW crypto + Thumb-2 assembly)
make

# Flash via OpenOCD with an ST-Link
make flash

# Flash via OpenOCD with a J-Link
make flash OPENOCD_INTERFACE=jlink

# Build and flash the wolfCrypt self-test
make test
make flash TARGET=test

# Standard C benchmark, for comparison
make CONFIG=c bench
make flash CONFIG=c

# Software with wolfSSL's assembly, no STM32 crypto hardware
make CONFIG=asm bench
make flash CONFIG=asm

# All three in one image, which runs them in turn
make multi
make flash-multi

# Benchmark with an IPS Display 3 Click in mikroBUS socket 1
make DISPLAY3=1
make flash DISPLAY3=1

# Benchmark with an IPS Display 2 Click in mikroBUS socket 2
make DISPLAY2=1
make flash DISPLAY2=1

# Benchmark with both of them
make DISPLAY3=1 DISPLAY2=1
make flash DISPLAY3=1 DISPLAY2=1
```

If wolfSSL or STM32CubeU5 are somewhere else:

```bash
make WOLFSSL_ROOT=$HOME/src/wolfssl \
     STM32CUBE_FW_U5=$HOME/STM32Cube/Repository/STM32Cube_FW_U5_V1.7.0
```

`TARGET` and `CONFIG` can also be given as variables, for example
`make TARGET=test CONFIG=c`.

## Build Variants

| CONFIG | AES | HASH | ECDSA | RSA / DH / ECC math | Other algorithms | Description |
|--------|-----|------|-------|---------------------|------------------|-------------|
| `hw` (default) | STM32 AES | STM32 HASH | STM32 PKA | SP Cortex-M assembly | Thumb-2 assembly | Hardware crypto + assembly |
| `asm` | Thumb-2 assembly | Thumb-2 assembly | SP Cortex-M assembly | SP Cortex-M assembly | Thumb-2 assembly | Software with assembly |
| `c` | C | C | SP C | SP C (sp_c32.c) | C | Standard C, no acceleration |

Every variant seeds the DRBG from the STM32 TRNG.

With `CONFIG=hw` the STM32 hardware handles AES and SHA-256, and wolfSSL's
Thumb-2 assembly (`WOLFSSL_ARMASM`) handles SHA-384/512, SHA-3/SHAKE, GHASH,
ChaCha20, Poly1305, Curve25519/Ed25519 and ML-KEM. `ARMASM=0` leaves the
assembly out, so those algorithms use C.

`CONFIG=asm` uses none of the STM32 crypto hardware apart from the TRNG. It
has the same assembly, and the Thumb-2 assembly for AES and SHA-256 as well.
Like the default build it needs wolfSSL `master`.

| TARGET | Description |
|--------|-------------|
| `bench` (default) | wolfCrypt benchmark, repeated forever. Each line includes the heap and stack used |
| `test` | wolfCrypt self-test, run once |

## Algorithms Enabled

- **Symmetric**: AES-128/256 (CBC, GCM, CCM, CTR, ECB, CMAC, GMAC),
  ChaCha20-Poly1305. AES-192 is not available with `CONFIG=hw` because the
  TinyAES engine does not support 192-bit keys.
- **Hash**: SHA-256, SHA-384, SHA-512, SHA-3, SHAKE128/256, HMAC, HKDF
- **RSA**: 2048-bit (SP math)
- **DH**: 2048-bit FFDHE (SP math)
- **ECC**: P-256, P-384 (ECDHE, ECDSA)
- **Curve25519 / Ed25519, Curve448 / Ed448**
- **Post-quantum**: ML-KEM 512/768/1024, ML-DSA 44/65/87

SHA-1, MD5, DES3 and DSA are disabled.

## Running

Connect to the USB-C port at 115200 8N1. Every run clears the terminal and
prints a banner, followed by the benchmark:

```
wolfSSL STM32U585 @ 160 MHz, hardware accelerated + asm
wolfSSL 5.9.4 (CONFIG=hw), benchmark run 1
setting stack relative offset reference mark in benchmark_test to +112
wolfCrypt Benchmark (block bytes 1024, min 1.0 sec each)
AES-128-CBC-enc             11 MiB took 1.001 seconds,   11.097 MiB/s [heap 0 bytes (0 allocs), stack 416 bytes]
...
Benchmark complete
total   Allocs   =      3151
total   Deallocs =      3151
total   Bytes    =  21921700
peak    Bytes    =    123060
current Bytes    =         0
```

The memory summary at the end comes from wolfSSL's memory tracker, which
also provides the per-line heap figures.

To show it as a live table, see [bench_tui.py](../README.md#bench_tuipy). To
fill a screen with it, see [bench_dash.py](../README.md#bench_dashpy).

Hold **BT2** while pressing RESET (or powering on) to run an LED-only demo
instead, which cross-fades the LED bars.

### Flashing over UART

The STM32 ROM bootloader can be used instead of a debug probe. Set the BOOT0
switch to "PROG", press RESET and flash `build/bench-hw/app.hex` (or
`build/bench-multi/app.hex`) with STM32CubeProgrammer or `stm32flash`:

```bash
stm32flash /dev/ttyUSB0 -b115200 -w build/bench-hw/app.hex
```

On macOS the port is `/dev/cu.usbserial-*` instead of `/dev/ttyUSB0`.

Then set the switch back to "RUN" and press RESET.

## Three builds in one image

wolfCrypt picks its implementation of each algorithm when it is compiled, so
comparing them takes a build for each. `make multi` builds the benchmark
three times and puts all three on the board:

| Build | CONFIG | Name | Starts at |
|-------|--------|------|-----------|
| 1 | `c` | C | `0x08000000` |
| 2 | `asm` | ASM | `0x080AA000` |
| 3 | `hw` | HW | `0x08154000` |

```bash
make multi DISPLAY3=1 DISPLAY2=1
make flash-multi DISPLAY3=1 DISPLAY2=1
```

The image is `build/bench-multi/app.hex`, and the three builds it is made
from are in `build/bench-multi/c`, `asm` and `hw`. It takes the same
`DISPLAY3`, `DISPLAY2`, `OPT` and `WOLFSSL_ROOT` variables as the other
builds, and it needs wolfSSL `master`.

Each build runs the benchmark once, then resets the MCU into the next one,
so every run starts from the same state: C, ASM, HW, and C again. After
the banner each run says which build it is, which
[bench_dash.py](../README.md#bench_dashpy) uses to show the three side by
side:

```
wolfSSL STM32U585 @ 160 MHz, ASM optimised
wolfSSL 5.9.4 (CONFIG=asm), benchmark run 2
Build 2 of 3: C, ASM, HW
```

The C and ASM builds run the whole benchmark. The HW build is the `hw`
variant with the assembly, but it runs only the algorithms that the AES and
HASH peripherals are faster at than the assembly: AES-CBC, AES-GCM, GMAC,
SHA-256 and HMAC-SHA256. The rest of its results would be those of the ASM
build again, or are slower through the hardware than in assembly: AES-ECB,
CTR, CCM and CMAC, which go to the peripheral a block at a time, and most of
the ECC operations through the PKA. Its run takes about 20 seconds. The
list is `bench_args` in [src/main_bench.c](src/main_bench.c), in the form of
the benchmark's command line options. A `hw` build on its own, with `make`,
still runs everything.

A reset always starts the first build, which jumps straight to the build
whose turn it is ([src/builds.c](src/builds.c)). That is kept in the last
4 KB of SRAM, which the startup code leaves alone, along with the number of
the run and what the displays show of each build's last run. A reset does
not clear it, so pressing RESET starts the same build again. Switching the
power off does, and then the board starts with the C build.

Each build has 680 KB of the 2 MB of flash. At `-O3` with both displays the
largest, the C build, uses 643 KB of it.

## Display

The benchmark can show its results on two MIKROE clicks. Each is a build
option of its own, with the mikroBUS socket it is in, so the board can have
either of them or both:

| Click | Option | Socket | Shows |
|-------|--------|--------|-------|
| IPS Display 3 Click, round | `DISPLAY3=1` | `DISPLAY3_SOCKET`, `1` unless set | The [speedometer](#speedometer) |
| IPS Display 2 Click, square | `DISPLAY2=1` | `DISPLAY2_SOCKET`, `2` unless set | The [results board](#results-board) |

```bash
# The round display in socket 2 and the square one in socket 1
make DISPLAY3=1 DISPLAY3_SOCKET=2 DISPLAY2=1 DISPLAY2_SOCKET=1

# Only the square display, in socket 1
make DISPLAY2=1 DISPLAY2_SOCKET=1
```

The two cannot be in the same socket. Neither click can be detected, so
they are off by default: a build for a display that is not fitted still
takes the time to draw it. With either or both, each result takes about 0.7
seconds longer to show, as the animations of the two run together. The chip
select of both sockets is held idle, so a click that is fitted but not built
for stays off the bus.

### Speedometer

`make DISPLAY3=1` adds a dashboard on a
[MIKROE IPS Display 3 Click](https://www.mikroe.com/ips-display-3-click), a
0.99" round IPS panel of 128x115 pixels with a GC9107 controller. Fit the
click in mikroBUS socket 1, or in socket 2 and build with
`DISPLAY3_SOCKET=2`.

The panel is a circle with a flat bottom edge, so the dashboard is laid out
as a speedometer:

- A segmented gauge runs clockwise from the bottom left to the bottom right.
  It is a log scale, from 0.1 to 100 MiB/s for ciphers, hashes and MACs and
  from 1 to 3162 ops/s for public key operations.
- Inside it are the algorithm, the operation, the result to four digits and
  its unit.
- The gap at the bottom has the number of the result, and from the second run
  on the number of results in a run and a progress bar.
- The colours follow the kind of algorithm: blue for ciphers, hashes and
  MACs, orange for public key and green for post-quantum.

When a result is printed a ring pulses out from the centre of the display,
the number counts from the previous result to the new one and the gauge
sweeps to its new position. The wolf then barks, so the pulse appears to
carry on up the LED bars. The gauge also sweeps up and back at the start of
each run, with the name of the build under the title, and counts down the
pause between runs.

The animation takes about 0.65 seconds and, like the bark, it holds up the
output while it runs and nothing is drawn while a benchmark is being timed.
It makes each run about a minute longer and does not change the results.

The click has no MISO connection, so it cannot be detected and the display
is off by default. `TARGET=test` does not use it.

| Click | mikroBUS | Socket 1 | Socket 2 | Use |
|-------|----------|----------|----------|-----|
| SCK | SCK | PA1 | PA1 | SPI1 clock, 20 MHz |
| SDI | MOSI | PA7 | PA7 | SPI1 data |
| CS | CS | PA0 | PA3 | Chip select |
| DC | INT | PB1 | PB2 | Data / command |
| BCK | PWM | PA8 | PA11 | Backlight |
| RST | RST | NRST | NRST | Reset, shared with the MCU |

### Results board

`make DISPLAY2=1` adds a board of the results on a
[MIKROE IPS Display 2 Click](https://www.mikroe.com/ips-display-2-click), a
1.54" square IPS panel of 240x240 pixels with an ST7789V2 controller. Fit
the click in mikroBUS socket 2, or in socket 1 and build with
`DISPLAY2_SOCKET=1`. The speedometer shows the result that has just been
measured and this one keeps the rest of the run in view. From top to bottom
it has:

- The MCU, its clock, the wolfSSL version and whether the build uses the
  STM32 crypto hardware and the assembly.
- A chart with a bar for every result of the run, on the same log scale and
  in the same colours as the gauge. The bars of the previous run stay behind
  it, dimmed, so the chart is always full after the first run. With
  `make multi` they are the bars of the same build's previous run.
- The last four results. Each has the algorithm and the result, with the
  operation, the peak stack use the benchmark reported and the unit under
  them, and a bar. The list scrolls up as each result arrives.
- The run number, the result counter and a progress bar.

Between runs the list is replaced by a summary: how long the run took and
which result used the most stack.

It is drawn at the same moments as the speedometer's animation, so having
both does not make a run longer than having one. Only the parts of the
picture that change are sent to the panel.

Its pins are the same as the IPS Display 3 Click's apart from the
backlight, which is on AN:

| Click | mikroBUS | Socket 1 | Socket 2 | Use |
|-------|----------|----------|----------|-----|
| SCK | SCK | PA1 | PA1 | SPI1 clock, 20 MHz |
| SDI | MOSI | PA7 | PA7 | SPI1 data |
| CS | CS | PA0 | PA3 | Chip select |
| RS | INT | PB1 | PB2 | Data / command |
| BCK | AN | PA2 | PA4 | Backlight |
| RST | RST | NRST | NRST | Reset, shared with the MCU |

If the picture is the wrong way up for how the click sits on the board, set
`LCD2_ROTATION` in [src/lcd.c](src/lcd.c) to 90, 180 or 270.

## Example Results

wolfSSL `master` at 160 MHz, built with the default `OPT=-O3`. One run of
each build of a `make multi` image, so `hw` here is with `ARMASM=1`:

| Algorithm | `hw` | `asm` | `c` | Unit |
|-----------|-----:|------:|----:|------|
| AES-128-CBC encrypt | 11.097 | 3.171 | 2.332 | MiB/s |
| AES-128-GCM encrypt | 10.975 | 1.591 | 1.272 | MiB/s |
| AES-256-GCM encrypt | 9.448 | 1.335 | 1.069 | MiB/s |
| ChaCha20-Poly1305 encrypt | 4.971 | 4.956 | 4.328 | MiB/s |
| SHA-256 | 17.871 | 3.331 | 2.041 | MiB/s |
| SHA-512 | 1.493 | 1.485 | 1.425 | MiB/s |
| SHA3-256 | 1.527 | 1.527 | 1.141 | MiB/s |
| HMAC-SHA256 | 17.902 | 3.301 | 2.024 | MiB/s |
| RSA 2048 public | 216.270 | 231.076 | 71.785 | ops/s |
| RSA 2048 private | 6.047 | 5.994 | 2.092 | ops/s |
| DH 2048 agree | 14.559 | 14.559 | 4.870 | ops/s |
| ECDHE P-256 agree | 112.537 | 112.648 | 42.718 | ops/s |
| ECDSA P-256 sign | 54.528 | 119.284 | 63.555 | ops/s |
| ECDSA P-256 verify | 51.587 | 103.792 | 40.115 | ops/s |
| ECDSA P-384 sign | 21.339 | 28.708 | 22.642 | ops/s |
| ECDSA P-384 verify | 19.305 | 12.545 | 14.122 | ops/s |
| Curve25519 agree | 254.000 | 254.000 | 95.904 | ops/s |
| Ed25519 sign | 383.234 | 384.462 | 199.601 | ops/s |
| Ed25519 verify | 223.108 | 220.457 | 91.908 | ops/s |
| ML-KEM-768 key gen | 220.238 | 220.238 | 168.000 | ops/s |
| ML-KEM-768 encapsulate | 213.360 | 213.360 | 153.693 | ops/s |
| ML-KEM-768 decapsulate | 166.667 | 166.832 | 119.880 | ops/s |
| ML-DSA-65 verify | 46.065 | 46.110 | 37.328 | ops/s |

## Directory Layout

```
wolfCrypt-bench/
|-- Makefile                 # Build system (TARGET / CONFIG variants)
|-- user_settings.h          # wolfSSL configuration
|-- README.md
|-- .gitignore
|-- src/
|   |-- main_bench.c         # wolfCrypt benchmark entry (loops forever)
|   |-- builds.c             # Taking turns with the other builds (make multi)
|   |-- main_test.c          # wolfCrypt self-test entry
|   |-- board.h              # Board support API
|   |-- hw_init.c            # Clock, GPIO, UART, printf retarget, crypto MSP
|   |-- leds.c               # LED bark for each line and the BT2 LED demo
|   |-- display.c            # Benchmark output and animation timing for the
|   |                        # displays
|   |-- display3.c           # Speedometer for the round display (DISPLAY3=1)
|   |-- display2.c           # Results board for the square display (DISPLAY2=1)
|   |-- display.h            # What they share
|   |-- lcd.c, lcd.h         # IPS Display 3 Click (GC9107) and IPS Display 2
|   |                        # Click (ST7789V2) panel drivers
|   |-- stubs.c              # _sbrk, time() and file syscall stubs
|   |-- stm32u5xx_hal_conf.h # HAL module selection
|   |-- stm32u5xx_it.c       # Interrupt handlers (SysTick)
|   |-- system_stm32u5xx.c   # CMSIS SystemInit
|   `-- startup_stm32u585xx.s # Vector table + reset handler
`-- linker/
    `-- stm32u585ci_flat.ld  # 2 MB flash, 764 KB SRAM, 128 KB stack
```

## Make Variables

| Variable | Default | Description |
|----------|---------|-------------|
| `WOLFSSL_ROOT` | `../../../../wolfssl` | wolfSSL source tree |
| `STM32CUBE_FW_U5` | `~/STM32Cube/Repository/STM32Cube_FW_U5_V1.8.0` | ST STM32CubeU5 package |
| `CONFIG` | `hw` | Build variant: `hw`, `asm` or `c` |
| `TARGET` | `bench` | Entry point: `bench` or `test` |
| `OPENOCD_INTERFACE` | `stlink` | OpenOCD probe for `make flash`: `stlink` or `jlink` |
| `OPT` | `-O3` | Compiler optimisation. `-O2` gives a `CONFIG=hw` image about 100 KB smaller and about 6% slower |
| `ARMASM` | `1` | `0` leaves the Thumb-2 assembly out of `CONFIG=hw` (needed for wolfSSL v5.9.4-stable) |
| `DISPLAY3` | `0` | `1` shows the [speedometer](#speedometer) on an IPS Display 3 Click |
| `DISPLAY3_SOCKET` | `1` | mikroBUS socket the IPS Display 3 Click is in: `1` or `2` |
| `DISPLAY2` | `0` | `1` shows the [results board](#results-board) on an IPS Display 2 Click |
| `DISPLAY2_SOCKET` | `2` | mikroBUS socket the IPS Display 2 Click is in: `1` or `2` |

Changing `OPT`, `ARMASM`, `DISPLAY3` or any other compiler flag rebuilds
`build/<TARGET>-<CONFIG>` from scratch, and for `make multi` the builds in
`build/bench-multi`.

## Notes

- The wolfSSL STM32 port (`wolfcrypt/src/port/st/stm32.c`) is used through the
  STM32Cube HAL (`WOLFSSL_STM32_CUBEMX`). The application provides the PKA
  handle (`hpka` in `src/hw_init.c`).
- The PKA does not finish initialising unless the RNG peripheral is clocked,
  so the RNG clock is left running.
- On the STM32U5 the PKA signs a little slower than the pure C SP math
  (`CONFIG=c`), and verifies about a third faster. ECC key generation and
  ECDHE use the SP math assembly.
- The STM32 HASH only does SHA-256 here, so SHA-384/512 and SHA-3 use the
  Thumb-2 assembly in `CONFIG=hw`. Against `CONFIG=c`, the assembly makes
  Curve25519 / Ed25519 about 2-6x faster, ML-KEM 25-30% faster, and SHA-3
  about 25% faster, which also speeds up ML-DSA by about 17%.
- ML-DSA signing uses rejection sampling, so its result varies from run to
  run.
- wolfSSL 5.9.x only benchmarks the DRBG ("RNG" row) when there is a software
  seed source, so that row is not shown when seeding from the TRNG.
