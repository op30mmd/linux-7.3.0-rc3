/* SPDX-License-Identifier: GPL-2.0 */
/*
 * KUnit helpers for amdgpu Southern Islands (SI) / Oland tests.
 *
 * The helpers build a minimally initialized amdgpu_device whose MMIO space
 * is an emulated I/O memory region backed by a plain register file. Register
 * reads return what previous writes stored (or preloaded values), which is
 * enough to drive the SI register programming sequences without hardware.
 */

#ifndef __AMDGPU_SI_KUNIT_H__
#define __AMDGPU_SI_KUNIT_H__

#include <linux/io.h>
#include <linux/types.h>
#include <kunit/test.h>

#include "amdgpu.h"

#define SI_KUNIT_MMIO_BASE	0xd0000000UL
#define SI_KUNIT_MMIO_SIZE	SZ_1M
#define SI_KUNIT_REG(reg)	((reg) < (SI_KUNIT_MMIO_SIZE / sizeof(u32)))

struct si_kunit_ctx {
	struct amdgpu_device *adev;
	struct pci_dev *pdev;
	struct pci_bus *bus;
	struct pci_host_bridge *host;
	struct atom_context *atom;
	struct amdgpu_reset_domain *reset_domain;
	u8 *atom_bios;
	unsigned int atom_next;
	u32 *regs;
	resource_size_t regs_size;
};

struct amdgpu_device *si_kunit_adev_init(struct kunit *test,
					struct si_kunit_ctx *ctx,
					enum amd_asic_type chip);
void *si_kunit_atom_table(struct si_kunit_ctx *ctx, int index, size_t size);
void si_kunit_aper_init(struct kunit *test, struct amdgpu_device *adev);
void si_kunit_reg_write(struct si_kunit_ctx *ctx, u32 reg, u32 val);
u32 si_kunit_reg_read(struct si_kunit_ctx *ctx, u32 reg);

#endif /* __AMDGPU_SI_KUNIT_H__ */
