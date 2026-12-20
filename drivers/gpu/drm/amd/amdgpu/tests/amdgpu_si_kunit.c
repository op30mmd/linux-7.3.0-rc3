// SPDX-License-Identifier: GPL-2.0
/*
 * KUnit helpers for amdgpu Southern Islands (SI) / Oland tests.
 */

#include <kunit/test.h>
#include <linux/ioport.h>
#include <linux/logic_iomem.h>
#include <linux/pci.h>
#include <drm/drm_kunit_helpers.h>
#include <drm/drm_managed.h>

/* Internal DRM helper (drivers/gpu/drm/drm_internal.h). */
int drm_gem_init(struct drm_device *dev);

#include "amdgpu.h"
#include "atom.h"
#include "amdgpu_reset.h"
#include "bif/bif_3_0_d.h"
#include "gmc/gmc_6_0_d.h"
#include "smu/smu_6_0_d.h"
#include "smu/smu_6_0_sh_mask.h"
#include "amdgpu_si_kunit.h"

/* Emulated MMIO register file shared by all SI KUnit tests. */
static u32 si_kunit_regfile[SI_KUNIT_MMIO_SIZE / sizeof(u32)];

/*
 * Shadow of the SMC SRAM, accessed through SMC_IND_INDEX_0/SMC_IND_DATA_0.
 * The real SMC firmware is not available in KUnit, so the mailbox is
 * emulated: a message written to SMC_MESSAGE_0 is answered with an OK
 * response in SMC_RESP_0, and the SRAM holds a preloaded firmware header
 * so si_process_firmware_header() can validate the image.
 */
#define SI_KUNIT_SMC_SRAM_SIZE	SZ_256K
#define SI_KUNIT_SMC_FW_HEADER	0x10000
#define SI_KUNIT_SMC_SYSCON_BASE	0x80000000
#define SI_KUNIT_SMC_SYSCON_SIZE	0x100

static u32 si_kunit_smc_sram[SI_KUNIT_SMC_SRAM_SIZE / sizeof(u32)];
static u32 si_kunit_smc_syscon[SI_KUNIT_SMC_SYSCON_SIZE / sizeof(u32)];
static u32 si_kunit_smc_addr;
static bool si_kunit_smc_auto_incr;

static u32 *si_kunit_smc_ptr(u32 addr)
{
	if (addr >= SI_KUNIT_SMC_SYSCON_BASE &&
	    addr < SI_KUNIT_SMC_SYSCON_BASE + SI_KUNIT_SMC_SYSCON_SIZE)
		return &si_kunit_smc_syscon[(addr - SI_KUNIT_SMC_SYSCON_BASE) /
					    sizeof(u32)];
	if (addr < SI_KUNIT_SMC_SRAM_SIZE)
		return &si_kunit_smc_sram[addr / sizeof(u32)];
	return NULL;
}

static unsigned long si_kunit_iomem_read(void *priv, unsigned int offset,
					 int size)
{
	u32 reg = offset / sizeof(u32);
	unsigned long val = 0;

	if (size != sizeof(u32) || offset >= SI_KUNIT_MMIO_SIZE)
		return 0;

	if (reg == mmSMC_IND_DATA_0) {
		u32 *ptr = si_kunit_smc_ptr(si_kunit_smc_addr);

		val = ptr ? *ptr : 0;
		if (si_kunit_smc_auto_incr)
			si_kunit_smc_addr += sizeof(u32);
		return val;
	}

	memcpy(&val, (u8 *)si_kunit_regfile + offset, size);
	return val;
}

static void si_kunit_iomem_write(void *priv, unsigned int offset, int size,
				 unsigned long val)
{
	u32 reg = offset / sizeof(u32);

	if (size != sizeof(u32) || offset >= SI_KUNIT_MMIO_SIZE)
		return;

	switch (reg) {
	case mmSMC_IND_INDEX_0:
		si_kunit_smc_addr = val;
		break;
	case mmSMC_IND_DATA_0: {
		u32 *ptr = si_kunit_smc_ptr(si_kunit_smc_addr);

		if (ptr)
			*ptr = val;
		if (si_kunit_smc_auto_incr)
			si_kunit_smc_addr += sizeof(u32);
		break;
	}
	case mmSMC_IND_ACCESS_CNTL:
		si_kunit_smc_auto_incr =
			!!(val & SMC_IND_ACCESS_CNTL__AUTO_INCREMENT_IND_0_MASK);
		break;
	case mmSMC_MESSAGE_0:
		/* Emulated firmware: acknowledge every mailbox message. */
		si_kunit_regfile[mmSMC_MESSAGE_0] = val;
		si_kunit_regfile[mmSMC_RESP_0] = 1; /* PPSMC_Result_OK */
		break;
	default:
		break;
	}

	memcpy((u8 *)si_kunit_regfile + offset, &val, size);
}

static const struct logic_iomem_ops si_kunit_iomem_ops = {
	.read = si_kunit_iomem_read,
	.write = si_kunit_iomem_write,
};

static long si_kunit_iomem_map(unsigned long offset, size_t size,
			       const struct logic_iomem_ops **ops,
			       void **priv)
{
	*ops = &si_kunit_iomem_ops;
	*priv = NULL;
	return 0;
}

static const struct logic_iomem_region_ops si_kunit_region_ops = {
	.map = si_kunit_iomem_map,
};

static struct resource si_kunit_mmio_res = {
	.name = "si-kunit-mmio",
	.start = SI_KUNIT_MMIO_BASE,
	.end = SI_KUNIT_MMIO_BASE + SI_KUNIT_MMIO_SIZE - 1,
	.flags = IORESOURCE_MEM,
};

/*
 * Emulated VRAM aperture (BAR0). Only the address space is registered;
 * accesses are discarded, which is enough for the driver to map VRAM
 * buffer objects for CPU access.
 */
#define SI_KUNIT_APER_BASE	0xe0000000UL
#define SI_KUNIT_APER_SIZE	SZ_64M

static unsigned long si_kunit_aper_read(void *priv, unsigned int offset,
					int size)
{
	return 0;
}

static void si_kunit_aper_write(void *priv, unsigned int offset, int size,
				unsigned long val)
{
}

static void si_kunit_aper_set(void *priv, unsigned int offset, u8 value,
			      int size)
{
}

static void si_kunit_aper_copy_from(void *priv, void *buffer,
				    unsigned int offset, int size)
{
	memset(buffer, 0, size);
}

static void si_kunit_aper_copy_to(void *priv, unsigned int offset,
				  const void *buffer, int size)
{
}

static const struct logic_iomem_ops si_kunit_aper_ops = {
	.read = si_kunit_aper_read,
	.write = si_kunit_aper_write,
	.set = si_kunit_aper_set,
	.copy_from = si_kunit_aper_copy_from,
	.copy_to = si_kunit_aper_copy_to,
};

static long si_kunit_aper_map(unsigned long offset, size_t size,
			      const struct logic_iomem_ops **ops,
			      void **priv)
{
	*ops = &si_kunit_aper_ops;
	*priv = NULL;
	return 0;
}

static const struct logic_iomem_region_ops si_kunit_aper_region_ops = {
	.map = si_kunit_aper_map,
};

static struct resource si_kunit_aper_res = {
	.name = "si-kunit-aperture",
	.start = SI_KUNIT_APER_BASE,
	.end = SI_KUNIT_APER_BASE + SI_KUNIT_APER_SIZE - 1,
	.flags = IORESOURCE_MEM,
};

static bool si_kunit_iomem_registered;

static resource_size_t si_kunit_aper_base;

static int si_kunit_pci_read(struct pci_bus *bus, unsigned int devfn,
			     int where, int size, u32 *val)
{
	*val = 0;
	return PCIBIOS_SUCCESSFUL;
}

static int si_kunit_pci_write(struct pci_bus *bus, unsigned int devfn,
			      int where, int size, u32 val)
{
	return PCIBIOS_SUCCESSFUL;
}

static struct pci_ops si_kunit_pci_ops = {
	.read = si_kunit_pci_read,
	.write = si_kunit_pci_write,
};

static void si_kunit_free_host_bridge(void *host)
{
	pci_free_host_bridge(host);
}

#define SI_KUNIT_ATOM_BIOS_SIZE		SZ_64K
#define SI_KUNIT_ATOM_DATA_TABLE	0x100
#define SI_KUNIT_ATOM_CMD_TABLE		0x200
#define SI_KUNIT_ATOM_CMD_ENTRIES	128
#define SI_KUNIT_ATOM_CMD_BLOB		0x400

/*
 * Every ATOM command index resolves to a table containing only an
 * end-of-table opcode. The interpreter then returns success without doing
 * anything, which lets callers that would otherwise need real VBIOS
 * command tables run to completion.
 */
static void si_kunit_atom_cmd_table(struct si_kunit_ctx *ctx)
{
	u16 *mct = (u16 *)(ctx->atom_bios + SI_KUNIT_ATOM_CMD_TABLE + 4);
	u8 *blob = ctx->atom_bios + SI_KUNIT_ATOM_CMD_BLOB;
	unsigned int i;

	ctx->atom->cmd_table = SI_KUNIT_ATOM_CMD_TABLE;
	for (i = 0; i < SI_KUNIT_ATOM_CMD_ENTRIES; i++)
		mct[i] = SI_KUNIT_ATOM_CMD_BLOB;

	*(u16 *)(blob + ATOM_CT_SIZE_PTR) = 1;
	blob[2] = 1;	/* table format revision */
	blob[3] = 5;	/* table content revision (SI) */
	blob[ATOM_CT_WS_PTR] = 0;
	blob[ATOM_CT_PS_PTR] = 0;
	blob[ATOM_CT_CODE_PTR] = ATOM_OP_EOT;
}

/*
 * Add a data table to the synthetic ATOM context. Returns a zeroed buffer
 * holding the table header followed by the table data; the caller fills in
 * the header (usStructureSize, revisions) and the table fields.
 */
void *si_kunit_atom_table(struct si_kunit_ctx *ctx, int index, size_t size)
{
	u16 *mdt = (u16 *)(ctx->atom_bios + SI_KUNIT_ATOM_DATA_TABLE + 4);
	unsigned int off = ctx->atom_next;

	if (off + size > SI_KUNIT_ATOM_BIOS_SIZE)
		return NULL;

	ctx->atom_next = ALIGN(off + size, 4);
	mdt[index] = off;
	memset(ctx->atom_bios + off, 0, size);

	return ctx->atom_bios + off;
}

static void si_kunit_iomem_setup(struct kunit *test)
{
	static const resource_size_t candidates[] = {
		0x8000000000ULL, 0x4000000000ULL, 0x1000000000ULL,
		SI_KUNIT_APER_BASE,
	};
	int ret;
	unsigned int i;

	if (si_kunit_iomem_registered)
		return;

	ret = logic_iomem_add_region(&si_kunit_mmio_res, &si_kunit_region_ops);
	KUNIT_ASSERT_EQ(test, ret, 0);

	for (i = 0; i < ARRAY_SIZE(candidates); i++) {
		si_kunit_aper_res.start = candidates[i];
		si_kunit_aper_res.end = candidates[i] + SI_KUNIT_APER_SIZE - 1;
		ret = logic_iomem_add_region(&si_kunit_aper_res,
					     &si_kunit_aper_region_ops);
		if (!ret) {
			si_kunit_aper_base = candidates[i];
			break;
		}
	}
	KUNIT_ASSERT_EQ(test, ret, 0);
	si_kunit_iomem_registered = true;
}

struct amdgpu_device *si_kunit_adev_init(struct kunit *test,
					struct si_kunit_ctx *ctx,
					enum amd_asic_type chip)
{
	struct drm_device *drm;
	struct device *dev;
	struct amdgpu_device *adev;

	memset(ctx, 0, sizeof(*ctx));
	si_kunit_iomem_setup(test);

	dev = drm_kunit_helper_alloc_device(test);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, dev);

	drm = __drm_kunit_helper_alloc_drm_device(test, dev,
						 sizeof(struct amdgpu_device),
						 offsetof(struct amdgpu_device, ddev),
						 DRIVER_MODESET | DRIVER_ATOMIC);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, drm);
	adev = drm_to_adev(drm);
	ctx->adev = adev;

	/*
	 * The mock DRM driver does not advertise DRIVER_GEM, so the GEM
	 * initialization (including the VMA offset manager needed by TTM)
	 * has to be done explicitly.
	 */
	if (!drm->vma_offset_manager) {
		KUNIT_ASSERT_EQ(test, drm_gem_init(drm), 0);
	}

	adev->rmmio = ioremap(SI_KUNIT_MMIO_BASE, SI_KUNIT_MMIO_SIZE);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev->rmmio);
	KUNIT_ASSERT_EQ(test,
			kunit_add_action(test, (kunit_action_t *)iounmap,
					 adev->rmmio),
			0);
	ctx->regs = si_kunit_regfile;
	ctx->regs_size = SI_KUNIT_MMIO_SIZE;
	adev->rmmio_size = ctx->regs_size;

	/* Plausible Oland register defaults: 2 GiB VRAM, 2 memory channels. */
	memset(si_kunit_regfile, 0, sizeof(si_kunit_regfile));
	ctx->regs[mmCONFIG_MEMSIZE] = 64;
	ctx->regs[mmMC_SHARED_CHMAP] = 0x1;
	ctx->regs[mmMC_ARB_RAMCFG] = 0x0;
	ctx->regs[mmMC_SEQ_MISC0] = 0x0;

	/*
	 * Preload the emulated SMC SRAM with a firmware header version, which
	 * si_process_firmware_header() validates after uploading the ucode.
	 * The SMC is considered running because the reset/clock registers
	 * read as zero.
	 */
	memset(si_kunit_smc_sram, 0, sizeof(si_kunit_smc_sram));
	memset(si_kunit_smc_syscon, 0, sizeof(si_kunit_smc_syscon));
	si_kunit_smc_addr = 0;
	si_kunit_smc_auto_incr = false;
	si_kunit_smc_sram[SI_KUNIT_SMC_FW_HEADER / sizeof(u32)] = 0x00010000;
	/*
	 * Firmware header table offsets (relative to the header at 0x10000).
	 * They must be non-zero, below SI_SMC_RAM_END (0x20000) and leave
	 * room for the tables the driver uploads.
	 */
	{
		static const struct { u16 off; u32 val; } hdr[] = {
			{ 0x0c, 0x11000 },	/* softRegisters */
			{ 0x10, 0x12000 },	/* stateTable */
			{ 0x14, 0x13000 },	/* fanTable */
			{ 0x18, 0x14000 },	/* CacConfigTable */
			{ 0x24, 0x15000 },	/* mcRegisterTable */
			{ 0x30, 0x16000 },	/* mcArbDramAutoRefreshTable */
			{ 0x38, 0x17000 },	/* spllTable */
			{ 0x40, 0x18000 },	/* DteConfiguration */
			{ 0x48, 0x19000 },	/* PAPMParameters */
		};
		unsigned int i;

		for (i = 0; i < ARRAY_SIZE(hdr); i++)
			si_kunit_smc_sram[(SI_KUNIT_SMC_FW_HEADER + hdr[i].off) /
					  sizeof(u32)] = hdr[i].val;
	}
	/* SMC starts held in reset with its clock disabled. */
	si_kunit_smc_syscon[0] = 1;	/* SYSCON_RESET_CNTL.RST_REG */
	si_kunit_smc_syscon[1] = 1;	/* SYSCON_CLOCK_CNTL_0.CK_DISABLE */

	ctx->pdev = kunit_kzalloc(test, sizeof(*ctx->pdev), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx->pdev);
	ctx->pdev->device = 0x6610;
	ctx->pdev->vendor = PCI_VENDOR_ID_ATI;

	ctx->bus = kunit_kzalloc(test, sizeof(*ctx->bus), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx->bus);
	ctx->bus->ops = &si_kunit_pci_ops;
	ctx->bus->number = 0;
	INIT_LIST_HEAD(&ctx->bus->resources);
	INIT_LIST_HEAD(&ctx->bus->devices);
	INIT_LIST_HEAD(&ctx->bus->children);
	INIT_LIST_HEAD(&ctx->bus->slots);

	ctx->host = pci_alloc_host_bridge(0);
	KUNIT_ASSERT_NOT_NULL(test, ctx->host);
	ctx->host->bus = ctx->bus;
	ctx->bus->bridge = &ctx->host->dev;
	KUNIT_ASSERT_EQ(test,
			kunit_add_action(test, si_kunit_free_host_bridge,
					 ctx->host),
			0);

	ctx->pdev->bus = ctx->bus;
	ctx->pdev->devfn = PCI_DEVFN(1, 0);
	dev_set_name(&ctx->pdev->dev, "0000:00:01.0");

	/* BAR0 covers VRAM so the driver skips PCIe BAR resizing. */
	ctx->pdev->resource[0] = (struct resource) {
		.name = "si-kunit-BAR0",
		.start = si_kunit_aper_base,
		.end = si_kunit_aper_base + SI_KUNIT_APER_SIZE - 1,
		.flags = IORESOURCE_MEM,
	};

	adev->pdev = ctx->pdev;
	adev->dev = dev;

	ctx->atom_bios = kunit_kzalloc(test, SI_KUNIT_ATOM_BIOS_SIZE, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx->atom_bios);
	ctx->atom = kunit_kzalloc(test, sizeof(*ctx->atom), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx->atom);
	mutex_init(&ctx->atom->mutex);
	ctx->atom->bios = ctx->atom_bios;
	ctx->atom->bios_size = SI_KUNIT_ATOM_BIOS_SIZE;
	ctx->atom->data_table = SI_KUNIT_ATOM_DATA_TABLE;
	ctx->atom_next = SI_KUNIT_ATOM_CMD_BLOB + 0x20;
	adev->mode_info.atom_context = ctx->atom;
	si_kunit_atom_cmd_table(ctx);

	ctx->reset_domain = kunit_kzalloc(test, sizeof(*ctx->reset_domain),
					  GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx->reset_domain);
	kref_init(&ctx->reset_domain->refcount);
	init_rwsem(&ctx->reset_domain->sem);
	atomic_set(&ctx->reset_domain->in_gpu_reset, 0);
	adev->reset_domain = ctx->reset_domain;

	adev->asic_type = chip;
	adev->family = AMDGPU_FAMILY_SI;
	adev->flags = 0;

	adev->gmc.vram_type = AMDGPU_VRAM_TYPE_GDDR5;
	adev->gmc.mc_vram_size = SZ_2G;
	adev->gmc.real_vram_size = SZ_2G;
	adev->gmc.visible_vram_size = SZ_256M;

	/* Standard SI reference clocks (10 kHz units); normally from ATOM. */
	adev->clock.spll.reference_freq = 10000;
	adev->clock.mpll.reference_freq = 10000;

	return adev;
}

static void si_kunit_vfree_action(void *ptr)
{
	vfree(ptr);
}

/*
 * Replace the mapped VRAM aperture with ordinary memory. The driver's
 * contiguous VRAM buffer objects are then CPU-mapped into real memory
 * instead of a UML logic_iomem token, which only readl()/writel() can
 * dereference.
 */
void si_kunit_aper_init(struct kunit *test, struct amdgpu_device *adev)
{
	if (adev->mman.aper_base_kaddr)
		iounmap(adev->mman.aper_base_kaddr);

	adev->mman.aper_base_kaddr = vzalloc(adev->gmc.visible_vram_size);
	KUNIT_ASSERT_NOT_NULL(test, adev->mman.aper_base_kaddr);
	KUNIT_ASSERT_EQ(test,
			kunit_add_action(test, si_kunit_vfree_action,
					 adev->mman.aper_base_kaddr),
			0);
}

void si_kunit_reg_write(struct si_kunit_ctx *ctx, u32 reg, u32 val)
{
	if (SI_KUNIT_REG(reg))
		ctx->regs[reg] = val;
}

u32 si_kunit_reg_read(struct si_kunit_ctx *ctx, u32 reg)
{
	return SI_KUNIT_REG(reg) ? ctx->regs[reg] : 0;
}
