# Quantum Painter: ST7789 over SPI
QUANTUM_PAINTER_DRIVERS += st7789_spi

# PB8/PB9 are not SPI pins on the STM32F103, so QMK's hardware SPI driver (ChibiOS SPI HAL +
# platforms/chibios/drivers/spi_master.c) is replaced by the bit-banged soft_spi_master.c.
# `override` stops quantum/painter/rules.mk from switching SPI_DRIVER_REQUIRED back on.
override SPI_DRIVER_REQUIRED := no
SRC += soft_spi_master.c

SRC += ui.c
SRC += lyrics.c
SRC += graphics/robotomono20.qff.c
