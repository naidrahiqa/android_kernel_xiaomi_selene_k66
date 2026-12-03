# SPDX-License-Identifier: GPL-2.0-only
#
# Goodix TEE fingerprint driver (SPI)
#
FP_DIR := $(DEVICE_MODULES_PATH)/drivers/input/fingerprint
TEEI_400_DIR := $(DEVICE_MODULES_PATH)/drivers/tee/teei/400

ccflags-y += -I$(FP_DIR)/goodix
ccflags-y += -I$(TEEI_400_DIR)/tz_driver/include
ccflags-y += -I$(TEEI_400_DIR)/common/include
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/gpu/drm/mediatek/mediatek_v2
# selene wiring (reset/spi_mode pinctrl states, no spi_cs_* states)
ccflags-y += -DCONFIG_TARGET_PRODUCT_SELENE

obj-$(CONFIG_GOODIX_FINGERPRINT) += goodix_fp.o
goodix_fp-y := gf_spi_tee.o
