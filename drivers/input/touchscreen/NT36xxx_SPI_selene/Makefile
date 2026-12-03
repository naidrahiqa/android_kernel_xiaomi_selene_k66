# SPDX-License-Identifier: GPL-2.0-only
#
# Makefile for the Novatek NT36xxx SPI touchscreen driver (selene).
#

ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/gpu/drm/mediatek/mediatek_v2/

obj-$(CONFIG_TOUCHSCREEN_NT36XXX_SPI_SELENE) += nt36xxx_spi_selene.o
nt36xxx_spi_selene-y := nt36xxx.o nt36xxx_fw_update.o nt36xxx_ext_proc.o nt36xxx_mp_ctrlram.o
