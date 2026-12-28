#
# Copyright (C) 2015 MediaTek Inc.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 2 as
# published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#

# Connectivity combo driver
# If KERNELRELEASE is defined, we've been invoked from the
# kernel build system and can use its language.
ifneq ($(KERNELRELEASE),)
    subdir-ccflags-y += -I$(srctree)/
    subdir-ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/base/power/include
    subdir-ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/clkbuf/src
    subdir-ccflags-y += -Werror -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/include/mt-plat
    subdir-ccflags-y += -I$(srctree)/drivers/mmc/core
    subdir-ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/eccci/
    subdir-ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/clk/mediatek/
    subdir-ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/pinctrl/mediatek/
    subdir-ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/power_throttling/

    # Do Nothing, move to standalone repo
    MODULE_NAME := connadp
    obj-$(CONFIG_MTK_COMBO) += $(MODULE_NAME).o

    $(MODULE_NAME)-objs += common/connectivity_build_in_adapter.o
    $(MODULE_NAME)-objs += common/wmt_build_in_adapter.o
    $(MODULE_NAME)-objs += power_throttling/adapter.o
    $(MODULE_NAME)-objs += power_throttling/core.o
    ifeq ($(CONFIG_CONN_PWR_DEBUG),y)
        $(MODULE_NAME)-objs += power_throttling/test.o
    endif


    ifeq ($(CONFIG_MTK_COMBO), y)
        ccflags-y += -D CFG_CONNADP_BUILD_IN
    endif
    ifeq ($(CONFIG_DEVICE_MODULES_ALLOW_BUILTIN),y)
    ifeq ($(CONFIG_MTK_COMBO),y)
        # Preserve the vendor hierarchy for relative includes in BT and FM.
        conn_root := $(realpath $(DEVICE_MODULES_PATH)/../vendor/mediatek/kernel_modules/connectivity)
        conn_link := $(srctree)/$(src)/external
        ifeq ($(conn_root),)
            $(error Fetch pinned connectivity sources with scripts/ci-connectivity.py first)
        endif
        ifneq ($(realpath $(conn_link)),$(conn_root))
            $(shell ln -sT $(conn_root) $(conn_link))
            ifneq ($(realpath $(conn_link)),$(conn_root))
                $(error Cannot link $(conn_link) to $(conn_root))
            endif
        endif

        export CONFIG_WLAN_DRV_BUILD_IN := y
        export MTK_CONSYS_ADIE := MT6631
        export BT_PLATFORM := connac1x
        export CONNAC_VER := 1_0
        export WLAN_BUILD_COMMON := 1
        export CONFIG_MTK_COMBO_WIFI_HIF := axi
        export MTK_COMBO_CHIP := CONNAC
        export WLAN_CHIP_ID := 6768
        export MTK_ANDROID_WMT := y
        export MTK_ANDROID_EMI := y

        obj-y += external/connfem/ external/common/
        obj-$(CONFIG_MTK_COMBO_BT) += external/bt/mt66xx/wmt/
        obj-$(CONFIG_MTK_COMBO_WIFI) += external/wlan/adaptor/ external/wlan/core/gen4m/
        obj-$(CONFIG_MTK_COMBO_GPS) += external/gps/
        obj-$(CONFIG_MTK_FMRADIO) += external/fmradio/Build/mt6631/
    endif
    endif

# Otherwise we were called directly from the command line;
# invoke the kernel build system.
else
    KERNELDIR ?= /lib/modules/$(shell uname -r)/build
    PWD  := $(shell pwd)
default:
	$(MAKE) -C $(KERNELDIR) M=$(PWD) modules
endif
