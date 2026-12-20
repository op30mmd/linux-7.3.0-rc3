# SPDX-License-Identifier: GPL-2.0
#
# amdgpu SI/Oland KUnit tests

ccflags-y += -I$(src)/..
ccflags-y += -I$(src)/../../include
ccflags-y += -I$(src)/../../include/asic_reg
ccflags-y += -I$(src)/../../pm/inc
ccflags-y += -I$(src)/../../acp/include
ccflags-y += -I$(src)/../../display
ccflags-y += -I$(src)/../../display/amdgpu_dm
ccflags-y += -I$(src)/../../display/include
ccflags-y += -I$(src)/../../display/modules/inc
ccflags-y += -I$(src)/../../display/dc
ccflags-y += -I$(src)/../../amdkfd
ccflags-y += -I$(src)/../../ras/ras_mgr
ccflags-y += -Wno-override-init

obj-$(CONFIG_DRM_AMDGPU_KUNIT_TEST) += amdgpu_si_kunit.o
obj-$(CONFIG_DRM_AMDGPU_KUNIT_TEST) += si_oland_test.o
