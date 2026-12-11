# NUCLEO-H755ZI-Q: dual-core, Cortex-M7 (double-precision FPU) + M4. The test
# runs on the M7. CRYP + HASH + RNG. Core supplied by the on-chip SMPS alone.
include $(TOP)/boards/families/h7xx/family.mk
b_chip       := h755
b_core       := m7dp
b_extra_defs := -DCORE_CM7 -DHSE_VALUE=8000000UL -DUSE_PWR_DIRECT_SMPS_SUPPLY
b_serial     := 002F004C3435510A37353232
# Dual-bank H7: upstream OpenOCD flash read fails -- use CubeProgrammer.
USE_CUBE_PROGRAMMER := 1
