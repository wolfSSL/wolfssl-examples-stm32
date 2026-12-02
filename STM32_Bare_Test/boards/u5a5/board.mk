# NUCLEO-U5A5ZJ-Q: Cortex-M33, 4 MB flash. SAES + PKA + DHUK. Same crypto IP
# set as u585, so it shares that settings arm; VCP is USART1 PA9/PA10.
include $(TOP)/boards/families/u5xx/family.mk
b_chip   := u5a5
b_core   := m33f
b_serial := 002E003A3335510633383531
b_extra_defs := -DSTM32_BOARD_U585
