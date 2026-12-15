# ---------------------------------------------------------------------------
# wolfDemo (STM32U585CI) - wolfCrypt benchmark / test
#
# Board: wolfDemo with STM32U585CIT6
# UART:  USART1 on PA9/PA10 via the CH340G (USB-C), 115200 8N1
# Clock: HSE 8 MHz -> PLL1 -> 160 MHz
#
# Usage:
#   make                        # wolfCrypt benchmark, STM32 HW crypto + asm
#   make CONFIG=c    bench      # wolfCrypt benchmark, standard C
#   make CONFIG=asm  bench      # wolfCrypt benchmark, software with asm
#   make CONFIG=hw   test       # wolfCrypt test, STM32 HW crypto + asm
#   make CONFIG=c    test       # wolfCrypt test, standard C
#   make DISPLAY3=1             # benchmark with an IPS Display 3 Click
#   make DISPLAY2=1             # benchmark with an IPS Display 2 Click
#   make DISPLAY3=1 DISPLAY2=1  # benchmark with both, one in each socket
#   make multi                  # the benchmark of all three CONFIGs in one
#                               # image, which runs them in turn
#   make size-report            # aggregate size across all built configs
#   make flash                  # OpenOCD flash (same TARGET / CONFIG vars)
#   make flash-multi            # OpenOCD flash of the "make multi" image
#
# Make/env variables:
#   WOLFSSL_ROOT      = ../../../../wolfssl         (wolfSSL source tree)
#   STM32CUBE_FW_U5   = $(HOME)/STM32Cube/Repository/STM32Cube_FW_U5_V1.8.0
#   OPENOCD_INTERFACE = stlink                      (or jlink)
#   OPT               = -O3                         (compiler optimisation)
#   ARMASM            = 1                           (0: no Thumb-2 asm in hw)
#   DISPLAY3          = 0                           (1: IPS Display 3 Click)
#   DISPLAY3_SOCKET   = 1                           (mikroBUS socket, 1 or 2)
#   DISPLAY2          = 0                           (1: IPS Display 2 Click)
#   DISPLAY2_SOCKET   = 2                           (mikroBUS socket, 1 or 2)
# ---------------------------------------------------------------------------

# ----- Toolchain -----------------------------------------------------------
CROSS        ?= arm-none-eabi-
CC            = $(CROSS)gcc
AS            = $(CROSS)gcc -x assembler-with-cpp
OBJCOPY       = $(CROSS)objcopy
SIZE          = $(CROSS)size

# ----- Repos / paths -------------------------------------------------------
TOP          := $(abspath .)
# Repo layout: .../<dir>/wolfssl-examples-stm32/wolfDemo/examples/wolfCrypt-bench/
# Siblings (e.g. wolfssl) live at .../<dir>/<repo> - 4 levels up from $(TOP).
REPO_SIBLING := $(abspath $(TOP)/../../../..)

WOLFSSL_ROOT    ?= $(REPO_SIBLING)/wolfssl
STM32CUBE_FW_U5 ?= $(HOME)/STM32Cube/Repository/STM32Cube_FW_U5_V1.8.0

# ----- Target / build config -----------------------------------------------
TARGET   ?= bench
CONFIG   ?= hw

ifeq ($(filter $(TARGET),test bench),)
  $(error TARGET must be one of: test | bench)
endif
ifeq ($(filter $(CONFIG),c asm hw),)
  $(error CONFIG must be one of: c | asm | hw)
endif

# CONFIG=asm is software only, with wolfSSL's Thumb-2 and Cortex-M assembly
# for every algorithm that has it.
#
# ARMASM=1 adds the Thumb-2 assembly to CONFIG=hw for the algorithms the
# STM32 has no hardware for. It needs wolfSSL master: v5.9.4-stable runs the
# assembly on the STM32 AES key for ECB and CTR and fails the AES test (fixed
# in wolfSSL PR #11747). Use ARMASM=0 with v5.9.4-stable.
ARMASM   ?= 1
ifeq ($(filter $(ARMASM),0 1),)
  $(error ARMASM must be one of: 0 | 1)
endif
HW_ARMASM := $(and $(filter hw,$(CONFIG)),$(filter 1,$(ARMASM)))
USE_ARMASM := $(or $(filter asm,$(CONFIG)),$(HW_ARMASM))

# The benchmark results can be shown on two MIKROE clicks, each on its own or
# both together (src/display.c, src/lcd.c):
#
#   DISPLAY3=1  a speedometer on a round IPS Display 3 Click in mikroBUS
#               socket DISPLAY3_SOCKET (src/display3.c)
#   DISPLAY2=1  a board of the results on a square IPS Display 2 Click in
#               mikroBUS socket DISPLAY2_SOCKET (src/display2.c)
#
# The clicks cannot be detected, so they are off by default: each result
# takes about 0.7 s longer to show with either or both. TARGET=test does not
# use them. They are named for the clicks: DISPLAY alone is what an X11
# desktop has in the environment of every command.
DISPLAY3        ?= 0
DISPLAY3_SOCKET ?= 1
DISPLAY2        ?= 0
DISPLAY2_SOCKET ?= 2
ifeq ($(filter $(DISPLAY3),0 1),)
  $(error DISPLAY3 must be one of: 0 | 1)
endif
ifeq ($(filter $(DISPLAY3_SOCKET),1 2),)
  $(error DISPLAY3_SOCKET must be one of: 1 | 2)
endif
ifeq ($(filter $(DISPLAY2),0 1),)
  $(error DISPLAY2 must be one of: 0 | 1)
endif
ifeq ($(filter $(DISPLAY2_SOCKET),1 2),)
  $(error DISPLAY2_SOCKET must be one of: 1 | 2)
endif
BENCH_DISPLAY3 := $(and $(filter bench,$(TARGET)),$(filter 1,$(DISPLAY3)))
BENCH_DISPLAY2 := $(and $(filter bench,$(TARGET)),$(filter 1,$(DISPLAY2)))
BENCH_DISPLAY  := $(or $(BENCH_DISPLAY3),$(BENCH_DISPLAY2))
ifneq ($(and $(BENCH_DISPLAY3),$(BENCH_DISPLAY2)),)
  ifeq ($(DISPLAY3_SOCKET),$(DISPLAY2_SOCKET))
    $(error DISPLAY3 and DISPLAY2 are both in mikroBUS socket \
      $(DISPLAY3_SOCKET): set DISPLAY3_SOCKET or DISPLAY2_SOCKET)
  endif
endif

# "make multi" builds the benchmark for each of MULTI_CONFIGS and puts them
# in one image, MULTI_SIZE bytes apart in the flash. Each build runs the
# benchmark once and resets the MCU into the next (src/builds.c), so the
# three can be compared on one board. The 2 MB of flash is 256 pages of 8 KB:
# each build has 85 of them. The hw build of the three runs only what the
# hardware is faster at than the assembly (WOLFDEMO_HW_ONLY, src/main_bench.c):
# the rest of its results would be those of the asm build again.
#
# BUILD is the place of a build in the image. "make multi" sets it for each
# build in turn, it is not for the command line.
MULTI_CONFIGS := c asm hw
MULTI_SIZE    := 0xAA000
MULTI_DIR     := $(TOP)/build/bench-multi
BUILD         ?=

ifneq ($(filter multi flash-multi,$(MAKECMDGOALS)),)
  ifneq ($(ARMASM),1)
    $(error make multi needs ARMASM=1)
  endif
endif

ifeq ($(BUILD),)
  BUILD_DIR := $(TOP)/build/$(TARGET)-$(CONFIG)
else
  BUILD_DIR := $(MULTI_DIR)/$(CONFIG)
endif

# ----- MCU / arch flags ----------------------------------------------------
MCU_FLAGS := -mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard
CPU_DEFS  := -DSTM32U585xx -DUSE_HAL_DRIVER

# ----- Variant overlays ----------------------------------------------------
VARIANT_DEFS := -DBUILD_CONFIG_NAME=\"$(CONFIG)\"
ifeq ($(CONFIG),hw)
  VARIANT_DEFS += -DWOLFDEMO_CONFIG_HW
endif
ifneq ($(USE_ARMASM),)
  VARIANT_DEFS += -DWOLFDEMO_ARMASM
endif
ifeq ($(TARGET),bench)
  VARIANT_DEFS += -DWOLFDEMO_BENCH
endif
ifneq ($(BENCH_DISPLAY),)
  VARIANT_DEFS += -DWOLFDEMO_DISPLAY
endif
ifneq ($(BENCH_DISPLAY3),)
  VARIANT_DEFS += -DWOLFDEMO_DISPLAY3 \
                  -DWOLFDEMO_DISPLAY3_SOCKET=$(DISPLAY3_SOCKET)
endif
ifneq ($(BENCH_DISPLAY2),)
  VARIANT_DEFS += -DWOLFDEMO_DISPLAY2 \
                  -DWOLFDEMO_DISPLAY2_SOCKET=$(DISPLAY2_SOCKET)
endif
ifneq ($(BUILD),)
  VARIANT_DEFS += -DWOLFDEMO_BUILD=$(BUILD) \
                  -DWOLFDEMO_BUILDS=$(words $(MULTI_CONFIGS)) \
                  -DWOLFDEMO_BUILD_SIZE=$(MULTI_SIZE)
  ifeq ($(CONFIG),hw)
    VARIANT_DEFS += -DWOLFDEMO_HW_ONLY
  endif
endif

# ----- Include paths -------------------------------------------------------
INCLUDES := \
  -I$(TOP) \
  -I$(TOP)/src \
  -I$(STM32CUBE_FW_U5)/Drivers/CMSIS/Core/Include \
  -I$(STM32CUBE_FW_U5)/Drivers/CMSIS/Device/ST/STM32U5xx/Include \
  -I$(STM32CUBE_FW_U5)/Drivers/STM32U5xx_HAL_Driver/Inc \
  -I$(STM32CUBE_FW_U5)/Drivers/STM32U5xx_HAL_Driver/Inc/Legacy \
  -I$(WOLFSSL_ROOT)

# ----- Compile / link flags ------------------------------------------------
COMMON_DEFS := -DWOLFSSL_USER_SETTINGS $(CPU_DEFS) $(VARIANT_DEFS)

# -fomit-frame-pointer is required for the SP math and Thumb-2 inline asm
# register allocation. -O2 and -O3 both pass the wolfCrypt test on the
# board. -O3 is about 6% faster than -O2 for CONFIG=hw and 2% for CONFIG=c,
# for a 100-125 KB bigger image.
OPT      ?= -O3
CFLAGS    = $(MCU_FLAGS) $(INCLUDES) $(COMMON_DEFS) \
            $(OPT) -g -fomit-frame-pointer \
            -ffunction-sections -fdata-sections \
            -Wall -Wno-unused-function -Wno-unused-variable \
            -fno-common -fno-strict-aliasing \
            -MMD -MP -std=gnu11

ASFLAGS  := $(MCU_FLAGS) -c -g3

# make only tracks sources and headers, so changing OPT, ARMASM or any other
# compiler flag would reuse objects built with the old flags. The flags of the
# last build are kept in the build directory, and its objects and image are
# dropped when they change. This runs while the Makefile is read, before make
# looks at any object, so it does not depend on file timestamps. The test and
# bench goals re-run make with TARGET set, which does the check.
BUILD_FLAGS := $(strip $(CFLAGS) $(ASFLAGS))
FLAGS_FILE  := $(BUILD_DIR)/flags.txt
ifeq ($(filter clean distclean size-report test bench multi flash-multi,$(MAKECMDGOALS)),)
  ifneq ($(shell cat $(FLAGS_FILE) 2>/dev/null),$(BUILD_FLAGS))
    $(shell rm -rf $(BUILD_DIR)/obj $(BUILD_DIR)/app.elf $(BUILD_DIR)/app.bin \
      $(BUILD_DIR)/app.hex $(BUILD_DIR)/app.map; mkdir -p $(BUILD_DIR)/obj; \
      printf '%s\n' '$(BUILD_FLAGS)' > $(FLAGS_FILE))
  endif
endif

LDSCRIPT := $(TOP)/linker/stm32u585ci_flat.ld
# newlib-nano needs _printf_float for the benchmark's %f output
LDFLAGS  := $(MCU_FLAGS) \
            -T$(LDSCRIPT) \
            --specs=nosys.specs --specs=nano.specs \
            -u _printf_float \
            -Wl,--gc-sections \
            -Wl,-Map=$(BUILD_DIR)/app.map \
            -Wl,--print-memory-usage

# A build of "make multi" is linked for its own part of the flash
ifneq ($(BUILD),)
LDFLAGS  += -Wl,--defsym=FLASH_ORIGIN=$(shell printf '0x%08X' \
                $$((0x08000000 + $(BUILD) * $(MULTI_SIZE)))) \
            -Wl,--defsym=FLASH_LENGTH=$(MULTI_SIZE)
endif

LDLIBS   := -lc -lm

# ----- Sources -------------------------------------------------------------
# Application / glue
SRC_C  := \
  src/main_$(TARGET).c \
  src/hw_init.c \
  src/leds.c \
  src/stubs.c \
  src/system_stm32u5xx.c \
  src/stm32u5xx_it.c

ifneq ($(BENCH_DISPLAY),)
SRC_C += \
  src/display.c \
  src/lcd.c
endif
ifneq ($(BENCH_DISPLAY3),)
SRC_C += src/display3.c
endif
ifneq ($(BENCH_DISPLAY2),)
SRC_C += src/display2.c
endif
ifneq ($(BUILD),)
SRC_C += src/builds.c
endif

SRC_ASM := src/startup_stm32u585xx.s

# STM32Cube HAL - compile only modules enabled in hal_conf.h
HAL_SRC_DIR := $(STM32CUBE_FW_U5)/Drivers/STM32U5xx_HAL_Driver/Src
HAL_SOURCES := \
  stm32u5xx_hal.c \
  stm32u5xx_hal_cortex.c \
  stm32u5xx_hal_dma.c \
  stm32u5xx_hal_dma_ex.c \
  stm32u5xx_hal_exti.c \
  stm32u5xx_hal_flash.c \
  stm32u5xx_hal_flash_ex.c \
  stm32u5xx_hal_gpio.c \
  stm32u5xx_hal_icache.c \
  stm32u5xx_hal_pwr.c \
  stm32u5xx_hal_pwr_ex.c \
  stm32u5xx_hal_rcc.c \
  stm32u5xx_hal_rcc_ex.c \
  stm32u5xx_hal_rng.c \
  stm32u5xx_hal_rng_ex.c \
  stm32u5xx_hal_tim.c \
  stm32u5xx_hal_tim_ex.c \
  stm32u5xx_hal_uart.c \
  stm32u5xx_hal_uart_ex.c

# HW crypto variant adds AES + HASH + PKA drivers
ifeq ($(CONFIG),hw)
HAL_SOURCES += \
  stm32u5xx_hal_cryp.c \
  stm32u5xx_hal_cryp_ex.c \
  stm32u5xx_hal_hash.c \
  stm32u5xx_hal_hash_ex.c \
  stm32u5xx_hal_pka.c
endif

# The displays are on SPI1
ifneq ($(BENCH_DISPLAY),)
HAL_SOURCES += \
  stm32u5xx_hal_spi.c \
  stm32u5xx_hal_spi_ex.c
endif

HAL_SRC := $(addprefix $(HAL_SRC_DIR)/,$(HAL_SOURCES))

# wolfCrypt - compile the whole wolfcrypt/src tree; user_settings gates out
# what isn't needed.
WC_SRC_DIR := $(WOLFSSL_ROOT)/wolfcrypt/src
WC_ALL     := $(wildcard $(WC_SRC_DIR)/*.c)
# Always exclude these
WC_EXCLUDE := \
  $(WC_SRC_DIR)/evp.c \
  $(WC_SRC_DIR)/misc.c \
  $(WC_SRC_DIR)/selftest.c \
  $(WC_SRC_DIR)/async.c \
  $(WC_SRC_DIR)/wolfcrypt_first.c \
  $(WC_SRC_DIR)/wolfcrypt_last.c \
  $(WC_SRC_DIR)/fips.c \
  $(WC_SRC_DIR)/fips_test.c

WC_SRC := $(filter-out $(WC_EXCLUDE),$(WC_ALL)) \
          $(WC_SRC_DIR)/port/st/stm32.c

# Thumb-2 assembly for CONFIG=asm and for CONFIG=hw ARMASM=1 (WOLFSSL_ARMASM
# in user_settings.h). With CONFIG=hw AES and SHA-256 run on the STM32
# hardware, so there is no SHA-256 assembly there and thumb2-aes-asm_c.c is
# built for its GHASH.
ifeq ($(CONFIG),asm)
WC_SRC += $(WC_SRC_DIR)/port/arm/thumb2-sha256-asm_c.c
endif
ifneq ($(USE_ARMASM),)
WC_SRC += \
  $(WC_SRC_DIR)/port/arm/thumb2-aes-asm_c.c \
  $(WC_SRC_DIR)/port/arm/thumb2-sha512-asm_c.c \
  $(WC_SRC_DIR)/port/arm/thumb2-sha3-asm_c.c \
  $(WC_SRC_DIR)/port/arm/thumb2-chacha-asm_c.c \
  $(WC_SRC_DIR)/port/arm/thumb2-poly1305-asm_c.c \
  $(WC_SRC_DIR)/port/arm/thumb2-curve25519_c.c \
  $(WC_SRC_DIR)/port/arm/thumb2-mlkem-asm_c.c
endif

# Target entry point
ifeq ($(TARGET),test)
  SRC_C += $(WOLFSSL_ROOT)/wolfcrypt/test/test.c
endif
ifeq ($(TARGET),bench)
  SRC_C += $(WOLFSSL_ROOT)/wolfcrypt/benchmark/benchmark.c
endif

ALL_C_SRC := $(SRC_C) $(WC_SRC) $(HAL_SRC)

# ----- Object files --------------------------------------------------------
rel_obj = $(BUILD_DIR)/obj/$(subst /,__,$(patsubst /%,%,$(1))).o

C_OBJ   := $(foreach s,$(ALL_C_SRC),$(call rel_obj,$(s)))
ASM_OBJ := $(foreach s,$(SRC_ASM),$(call rel_obj,$(s)))
OBJS    := $(C_OBJ) $(ASM_OBJ)
DEPS    := $(OBJS:.o=.d)

# ----- Default target -------------------------------------------------------
.PHONY: all test bench multi build check-deps flash flash-multi size clean \
        distclean size-report

all: build

test:
	$(MAKE) build TARGET=test

bench:
	$(MAKE) build TARGET=bench

build: check-deps $(BUILD_DIR)/app.bin $(BUILD_DIR)/app.hex size

# Each build in its place, then their hex files as one: all the records but
# the start address and end of file records of each, and one end of file
multi: check-deps
	@n=0; for c in $(MULTI_CONFIGS); do \
	  $(MAKE) build TARGET=bench CONFIG=$$c BUILD=$$n || exit 1; \
	  n=$$((n + 1)); \
	done
	@echo "  HEX  $(MULTI_DIR)/app.hex"
	@{ for c in $(MULTI_CONFIGS); do \
	    grep -v -e '^:00000001FF' -e '^:0400000[35]' \
	      $(MULTI_DIR)/$$c/app.hex; \
	  done; \
	  printf ':00000001FF\r\n'; } > $(MULTI_DIR)/app.hex

check-deps:
	@test -f $(WOLFSSL_ROOT)/wolfssl/wolfcrypt/settings.h || \
	  { echo "wolfSSL not found at WOLFSSL_ROOT=$(WOLFSSL_ROOT)"; exit 1; }
	@test -d $(HAL_SRC_DIR) || \
	  { echo "STM32CubeU5 not found at STM32CUBE_FW_U5=$(STM32CUBE_FW_U5)"; exit 1; }

# ----- Rules ----------------------------------------------------------------
$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)/obj

define COMPILE_C_TEMPLATE
$(call rel_obj,$(1)): $(1) | $(BUILD_DIR)
	@echo "  CC   $$<"
	@mkdir -p $$(@D)
	@$(CC) $(CFLAGS) -c $$< -o $$@
endef

define COMPILE_ASM_TEMPLATE
$(call rel_obj,$(1)): $(1) | $(BUILD_DIR)
	@echo "  AS   $$<"
	@mkdir -p $$(@D)
	@$(AS) $(ASFLAGS) -c $$< -o $$@
endef

$(foreach s,$(ALL_C_SRC),$(eval $(call COMPILE_C_TEMPLATE,$(s))))
$(foreach s,$(SRC_ASM),$(eval $(call COMPILE_ASM_TEMPLATE,$(s))))

$(BUILD_DIR)/app.elf: $(OBJS) $(LDSCRIPT)
	@echo "  LD   $@"
	@$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

$(BUILD_DIR)/app.bin: $(BUILD_DIR)/app.elf
	@echo "  BIN  $@"
	@$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/app.hex: $(BUILD_DIR)/app.elf
	@$(OBJCOPY) -O ihex $< $@

size: $(BUILD_DIR)/app.elf
	@echo
	@echo "----- size: $(TARGET)-$(CONFIG) -----"
	@$(SIZE) $<

OPENOCD_INTERFACE ?= stlink

flash: check-deps $(BUILD_DIR)/app.elf
	openocd -f interface/$(OPENOCD_INTERFACE).cfg \
	    $(if $(filter jlink,$(OPENOCD_INTERFACE)),-c "transport select swd") \
	    -f target/stm32u5x.cfg \
	    -c "program $(BUILD_DIR)/app.elf verify reset exit"

flash-multi: multi
	openocd -f interface/$(OPENOCD_INTERFACE).cfg \
	    $(if $(filter jlink,$(OPENOCD_INTERFACE)),-c "transport select swd") \
	    -f target/stm32u5x.cfg \
	    -c "program $(MULTI_DIR)/app.hex verify reset exit"

size-report:
	@echo "== wolfDemo wolfCrypt-bench size report =="
	@for d in build/* build/bench-multi/*; do \
	  if [ -f $$d/app.elf ]; then \
	    echo "--- $$d ---"; \
	    $(SIZE) $$d/app.elf; \
	  fi \
	done

clean:
	rm -rf $(BUILD_DIR)

distclean:
	rm -rf build

# ----- Dependency files -----------------------------------------------------
-include $(DEPS)
