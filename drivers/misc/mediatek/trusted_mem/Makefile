# SPDX-License-Identifier: GPL-2.0
#
# Copyright (C) 2018 MediaTek Inc.
#

ifeq ($(CONFIG_MTK_GCOV_KERNEL),y)
GCOV_PROFILE := y
endif

# Modules Feature Options
include $(DEVICE_MODULES_PATH)/drivers/misc/mediatek/trusted_mem/Makefile.configs

# Force strictly compiler check
ccflags-y += -Werror

#==========================================================================
# Trusted Memory Subsystem Driver
#==========================================================================
# Ensure module is built only when option is enabled
obj-$(CONFIG_MTK_TRUSTED_MEMORY_SUBSYSTEM) = trusted_mem.o
trusted_mem-y += dev_mgr.o
trusted_mem-y += entry.o
trusted_mem-y += region_mgr.o
trusted_mem-y += ssmr_mgr.o
trusted_mem-y += peer_mgr.o
trusted_mem-y += proc.o
trusted_mem-y += ssheap_proc.o
trusted_mem-y += alloc_api.o
trusted_mem-y += ssmr/memory_ssmr.o
trusted_mem-y += ssheap/ssheap_lib.o
ifneq ($(filter y m,$(CONFIG_ALLOC_TMEM_WITH_HIGH_FREQ)),)
trusted_mem-y += tmemperf/tmemperf.o
endif # !CONFIG_ALLOC_TMEM_WITH_HIGH_FREQ

ifneq ($(filter y m,$(CONFIG_ARM_FFA_TRANSPORT)),)
obj-m += tmem_ffa.o
tmem_ffa-y += dev_mgr.o
tmem_ffa-y += entry.o
tmem_ffa-y += region_mgr.o
tmem_ffa-y += ssmr_mgr.o
tmem_ffa-y += peer_mgr.o
tmem_ffa-y += proc.o
tmem_ffa-y += ssheap_proc.o
tmem_ffa-y += alloc_api.o
tmem_ffa-y += ssmr/memory_ssmr.o
tmem_ffa-y += ssheap/ssheap_lib.o
ifneq ($(filter y m,$(CONFIG_ALLOC_TMEM_WITH_HIGH_FREQ)),)
tmem_ffa-y += tmemperf/tmemperf.o
endif # !CONFIG_ALLOC_TMEM_WITH_HIGH_FREQ

obj-m += ffa_v11.o
ffa_v11-y += ffa_v11/bus.o
ffa_v11-y += ffa_v11/driver.o
ffa_v11-y += ffa_v11/smccc.o
endif # CONFIG_ARM_FFA_TRANSPORT

ifeq ($(TCORE_PROFILING_SUPPORT),y)
trusted_mem-y += profiler.o
ccflags-y += -DTCORE_PROFILING_SUPPORT
ifeq ($(TCORE_PROFILING_AUTO_DUMP),y)
ccflags-y += -DTCORE_PROFILING_AUTO_DUMP
endif # !TCORE_PROFILING_AUTO_DUMP
endif # !TCORE_PROFILING_SUPPORT

ifeq ($(TCORE_MEMORY_LEAK_DETECTION_SUPPORT),y)
trusted_mem-y += mld_helper.o
ifneq ($(filter y m,$(CONFIG_ARM_FFA_TRANSPORT)),)
tmem_ffa-y += mld_helper.o
endif
ccflags-y += -DTCORE_MEMORY_LEAK_DETECTION_SUPPORT
endif # !TCORE_KERN_MEMORY_LEAK_DETECTION_SUPPORT

ifneq ($(filter y m,$(CONFIG_TEST_MTK_TRUSTED_MEMORY)),)
trusted_mem-y += tests/ut_common.o
trusted_mem-y += tests/ut_server.o
trusted_mem-y += tests/ut_cases.o
trusted_mem-y += tests/ut_ssheap.o
endif # !CONFIG_TEST_MTK_TRUSTED_MEMORY

ifneq ($(filter y m,$(CONFIG_ARM_FFA_TRANSPORT)),)
ifeq ($(CONFIG_TEST_MTK_TRUSTED_MEMORY),m)
tmem_ffa-y += tests/ut_common.o
tmem_ffa-y += tests/ut_server.o
tmem_ffa-y += tests/ut_cases.o
tmem_ffa-y += tests/ut_ssheap.o
endif
endif

ifneq ($(filter y m,$(CONFIG_MTK_TRUSTED_MEMORY_SUBSYSTEM)),)
#==========================================================================
# TEE Seecure Memory Devices & Trustzone Peer Driver
#==========================================================================
ifneq ($(filter y m,$(CONFIG_MTK_SECURE_MEM_SUPPORT)\
				  $(CONFIG_MTK_WFD_SMEM_SUPPORT)\
				  $(CONFIG_MTK_SDSP_SHARED_PERM_VPU_TEE)),)
trusted_mem-y += tee_devices.o
ccflags-y += -DTEE_DEVICES_SUPPORT
trusted_mem-y += tee_impl/tee_invoke.o

ifneq ($(filter y m,$(CONFIG_ARM_FFA_TRANSPORT)),)
tmem_ffa-y += tee_devices.o
tmem_ffa-y += tee_impl/tee_invoke.o
endif

ifneq ($(filter y m,$(CONFIG_MICROTRUST_TEE_SUPPORT)\
				  $(CONFIG_TRUSTONIC_TEE_SUPPORT)),)
trusted_mem-y += tee_impl/tee_ops.o
ifneq ($(filter y m,$(CONFIG_ARM_FFA_TRANSPORT)),)
tmem_ffa-y += tee_impl/tee_ops.o
endif
endif

endif

#==========================================================================
# MTEE Multiple Chunk Devices & Geniezone Peer Driver
#==========================================================================
# mtee_ops.c uses KREE_SHAREDMEM_PARAM and KREE_AppendSecureMultichunkmem
# unguarded; only its <kree/*.h> includes sit behind CONFIG_MTK_GZ_KREE. It can
# only be compiled when that config is on.
# mtee_devices.c calls get_mtee_peer_ops(), which mtee_ops.c defines, so the two
# objects have to move together.
# 4.19 keeps exactly this shape:
#     ifneq ($(filter y m,$(CONFIG_MTK_PROT_MEM_SUPPORT) \
#                     $(CONFIG_MTK_MTEE_MULTI_CHUNK_SUPPORT) \
#                     $(CONFIG_MTK_SVP_ON_MTEE_SUPPORT)),)
#         trusted_mem-y += mtee_devices.o
#         ccflags-y += -DMTEE_DEVICES_SUPPORT
#     endif
#     ifneq ($(filter y m,$(CONFIG_MTK_GZ_KREE)),)
#         trusted_mem-y += mtee_impl/mtee_ops.o
#         trusted_mem-y += mtee_impl/mtee_invoke.o
#     endif
# This tree listed all of them unconditionally, which only worked while GZ_KREE
# was always enabled. selene (following 4.19 dieD) disables GZ_KREE and has no
# PROT_MEM/MTEE_MULTI_CHUNK/SVP_ON_MTEE, so nothing from this block is built.
ifneq ($(filter y m,$(CONFIG_MTK_PROT_MEM_SUPPORT) \
		$(CONFIG_MTK_MTEE_MULTI_CHUNK_SUPPORT) \
		$(CONFIG_MTK_SVP_ON_MTEE_SUPPORT)),)
trusted_mem-y += mtee_devices.o
ccflags-y += -DMTEE_DEVICES_SUPPORT
endif

ifneq ($(filter y m,$(CONFIG_MTK_GZ_KREE)),)
trusted_mem-y += mtee_impl/mtee_ops.o
trusted_mem-y += mtee_impl/mtee_invoke.o
endif

# tmem_carveout_heap.c is 6.6-only (absent from the 4.19 tree) and is the
# NON-FF-A fallback, not part of the FF-A path: it provides stub definitions of
# tmem_register_ffa_module, tmem_{ffa,carveout}_region/page/carveout_{alloc,
# create,destroy,...} that just log "Not Support FF-A" and return 0. The real
# implementations live in mtee_impl/tmem_ffa.c, which is only linked into the
# separate tmem_ffa.ko. Upstream adds this object unconditionally, and it must
# stay that way: mtee_ops.o is built whenever GZ_KREE is on and calls
# tmem_ffa_region_alloc/tmem_carveout_create, so dropping these stubs leaves
# trusted_mem.ko with undefined symbols at modpost time:
#   ERROR: modpost: "tmem_carveout_create" [trusted_mem.ko] undefined!
# Gating it on CONFIG_ARM_FFA_TRANSPORT was inverted: FFA=m made it build only
# in the configuration that does not need the fallback.
trusted_mem-y += mtee_impl/tmem_carveout_heap.o

ifneq ($(filter y m,$(CONFIG_ARM_FFA_TRANSPORT)),)
ifneq ($(filter y m,$(CONFIG_MTK_PROT_MEM_SUPPORT) \
		$(CONFIG_MTK_MTEE_MULTI_CHUNK_SUPPORT) \
		$(CONFIG_MTK_SVP_ON_MTEE_SUPPORT)),)
tmem_ffa-y += mtee_devices.o
endif
ifneq ($(filter y m,$(CONFIG_MTK_GZ_KREE)),)
tmem_ffa-y += mtee_impl/mtee_ops.o
tmem_ffa-y += mtee_impl/mtee_invoke.o
endif
tmem_ffa-y += mtee_impl/tmem_ffa.o
endif
endif # !CONFIG_MTK_TRUSTED_MEMORY_SUBSYSTEM

#==========================================================================
# Trusted Memory Subsystem Common Headers
#==========================================================================
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/trusted_mem/
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/trusted_mem/public/
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/trusted_mem/ssmr
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/trusted_mem/ssheap
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/include/

#==========================================================================
# Other Modules Include Header Paths
#==========================================================================
ifneq ($(filter y m,$(CONFIG_MTK_GZ_KREE)),)
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/geniezone/public
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/include/mt-plat/gz/
endif # !CONFIG_MTK_GZ_KREE

ifneq ($(filter y m,$(CONFIG_TRUSTONIC_TEE_SUPPORT)),)
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/tee/gud/$(CONFIG_TRUSTONIC_TEE_VERSION)/MobiCoreDriver/public
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/tee/gud/$(CONFIG_TRUSTONIC_TEE_VERSION)/MobiCoreDriver/public/GP
endif # !CONFIG_TRUSTONIC_TEE_SUPPORT

ifneq ($(filter y m,$(CONFIG_MICROTRUST_TEE_SUPPORT)),)
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/tee/teei/$(CONFIG_MICROTRUST_TEE_VERSION)/common/include
endif # !CONFIG_MICROTRUST_TEE_SUPPORT

ifneq ($(filter y m,$(CONFIG_BLOWFISH_TEE_SUPPORT)),)
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/tzdev
endif # !CONFIG_BLOWFISH_TEE_SUPPORT

ifneq ($(filter y m,$(CONFIG_ALLOC_TMEM_WITH_HIGH_FREQ)),)
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/trusted_mem/tmemperf
endif # !CONFIG_ALLOC_TMEM_WITH_HIGH_FREQ
