# SPDX-License-Identifier: GPL-2.0-only
#
# FPC1022 TEE fingerprint driver
#
FP_DIR := $(DEVICE_MODULES_PATH)/drivers/input/fingerprint
TEEI_400_DIR := $(DEVICE_MODULES_PATH)/drivers/tee/teei/400

ccflags-y += -I$(FP_DIR)/goodix
ccflags-y += -I$(TEEI_400_DIR)/tz_driver/include
ccflags-y += -I$(TEEI_400_DIR)/common/include
# selene wiring (reset pinctrl states only, no spi_cs_* states)
ccflags-y += -DCONFIG_TARGET_PRODUCT_SELENE

obj-$(CONFIG_FPC_FINGERPRINT) += fpc1022_tee.o
