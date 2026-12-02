# STM32H573I-DK: Cortex-M33 HSI 64 MHz. FULL crypto (AES+HASH+RNG+SAES+PKA
# +DHUK). Same chip and feature set as h573; VCP is USART1 PA9/PA10.
include $(TOP)/boards/families/h5xx/family.mk
b_chip   := h573
b_core   := m33f
b_serial := 004F00313133511939363430
b_extra_defs := -DSTM32_BOARD_H573
USE_CUBE_PROGRAMMER := 1
