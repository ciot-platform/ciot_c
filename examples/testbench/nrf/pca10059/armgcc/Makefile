# The testbench for the nRF52840 dongle: the nRF example build with another chip, SoftDevice and
# memory layout, and with the USB driver
EXAMPLE_DIR := ../../../../nrf
APP_DIR := ../../..
BOARD_DIR ?= ..

BOARD := pca10059
BOARD_NAME := PCA10059
CHIP := NRF52840_XXAA
CHIP_FILES := nrf52840
SOFTDEVICE := s140
SOFTDEVICE_NAME := S140
# No CONFIG_GPIO_AS_PINRESET: the reset pin is set at the factory, and the application never writes the UICR
BOARD_FLAGS := -DUSE_APP_CONFIG
BOARD_LINKER_SCRIPT := $(BOARD_DIR)/armgcc/pca10059.ld
BOARD_CONFIG_DIR := $(BOARD_DIR)/config
BOARD_SRC_FILES = \
  $(SDK_ROOT)/components/libraries/usbd/app_usbd.c \
  $(SDK_ROOT)/components/libraries/usbd/app_usbd_core.c \
  $(SDK_ROOT)/components/libraries/usbd/app_usbd_serial_num.c \
  $(SDK_ROOT)/components/libraries/usbd/app_usbd_string_desc.c \
  $(SDK_ROOT)/components/libraries/usbd/class/cdc/acm/app_usbd_cdc_acm.c \
  $(SDK_ROOT)/integration/nrfx/legacy/nrf_drv_power.c \
  $(SDK_ROOT)/modules/nrfx/drivers/src/nrfx_usbd.c

include $(EXAMPLE_DIR)/pca10040/armgcc/Makefile
