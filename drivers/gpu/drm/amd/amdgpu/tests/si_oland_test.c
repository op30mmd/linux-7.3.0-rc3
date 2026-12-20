// SPDX-License-Identifier: GPL-2.0
/*
 * KUnit tests for the Southern Islands (SI) / Oland amdgpu code paths.
 *
 * The tests drive the real amdgpu IP block entry points for an Oland
 * (CHIP_OLAND) device whose MMIO space is a plain memory buffer. Register
 * reads return whatever the previous register writes stored, or the
 * preloaded values provided by a test, which is enough to exercise the
 * programming sequences without hardware.
 */

#include <kunit/test.h>

#include "amdgpu.h"
#include "si.h"
#include "amdgpu_wb.h"
#include "hwmgr.h"
#include "atombios.h"
#include "pptable.h"
#include "../../pm/powerplay/hwmgr/si_hwmgr.h"
#include "amdgpu_si_kunit.h"

static void si_oland_set_ip_blocks(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;

	adev = si_kunit_adev_init(test, &ctx, CHIP_OLAND);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev);

	KUNIT_ASSERT_EQ(test, si_set_ip_blocks(adev), 0);
	KUNIT_EXPECT_GT(test, adev->num_ip_blocks, 0);
}

static void si_oland_ip_early_init(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;
	unsigned int i;

	adev = si_kunit_adev_init(test, &ctx, CHIP_OLAND);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev);
	KUNIT_ASSERT_EQ(test, si_set_ip_blocks(adev), 0);

	adev->pm.dpm_enabled = false;

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->early_init)
			funcs->early_init(&adev->ip_blocks[i]);
	}
}

static void si_oland_ip_early_late_sw_init(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;
	unsigned int i;

	adev = si_kunit_adev_init(test, &ctx, CHIP_OLAND);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev);
	KUNIT_ASSERT_EQ(test, si_set_ip_blocks(adev), 0);

	adev->pm.dpm_enabled = false;

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->early_init)
			funcs->early_init(&adev->ip_blocks[i]);
	}

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->late_init)
			funcs->late_init(&adev->ip_blocks[i]);
	}

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->sw_init)
			funcs->sw_init(&adev->ip_blocks[i]);
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC)
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
	}
}

static void si_kunit_fake_ring(struct kunit *test, struct amdgpu_device *adev,
			       struct amdgpu_ring *ring)
{
	if (!ring->funcs)
		return;
	if (!ring->adev)
		ring->adev = adev;
	if (!ring->ring_size)
		ring->ring_size = 4096;
	ring->ptr_mask = ring->ring_size - 1;
	if (!ring->ring)
		ring->ring = kunit_kzalloc(test, ring->ring_size, GFP_KERNEL);
	if (!ring->wptr_cpu_addr)
		ring->wptr_cpu_addr = kunit_kzalloc(test, sizeof(u32), GFP_KERNEL);
	if (!ring->rptr_cpu_addr)
		ring->rptr_cpu_addr = kunit_kzalloc(test, sizeof(u32), GFP_KERNEL);
}

static void si_kunit_fake_rings(struct kunit *test, struct amdgpu_device *adev)
{
	unsigned int i;

	si_kunit_fake_ring(test, adev, &adev->gfx.gfx_ring[0]);
	for (i = 0; i < AMDGPU_MAX_COMPUTE_RINGS * AMDGPU_MAX_GC_INSTANCES; i++)
		si_kunit_fake_ring(test, adev, &adev->gfx.compute_ring[i]);
	for (i = 0; i < AMDGPU_MAX_GC_INSTANCES; i++)
		si_kunit_fake_ring(test, adev, &adev->gfx.kiq[i].ring);
	for (i = 0; i < adev->sdma.num_instances; i++)
		si_kunit_fake_ring(test, adev, &adev->sdma.instance[i].ring);
}

static void si_oland_ip_hw_init(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;
	unsigned int i;

	adev = si_kunit_adev_init(test, &ctx, CHIP_OLAND);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev);
	KUNIT_ASSERT_EQ(test, si_set_ip_blocks(adev), 0);

	adev->pm.dpm_enabled = false;

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->early_init)
			funcs->early_init(&adev->ip_blocks[i]);
	}
	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->late_init)
			funcs->late_init(&adev->ip_blocks[i]);
	}
	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->sw_init)
			funcs->sw_init(&adev->ip_blocks[i]);
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC)
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
	}

	si_kunit_fake_rings(test, adev);

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_SMC ||
		    adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_UVD ||
		    adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_VCE)
			continue;
		if (funcs->hw_init)
			funcs->hw_init(&adev->ip_blocks[i]);
	}
}

#define SI_KUNIT_PP_TABLE_SIZE	1024

static u8 si_kunit_pp_table_buf[SI_KUNIT_PP_TABLE_SIZE];

/*
 * Build a minimal PowerPlay table (format revision 6, i.e. the V2 state
 * array) with a single boot-classified DPM state. This is the minimum the
 * PowerPlay backend needs to create its power state table and continue
 * initializing.
 */
static void si_kunit_build_pp_table(void)
{
	ATOM_PPLIB_POWERPLAYTABLE *pp =
		(ATOM_PPLIB_POWERPLAYTABLE *)si_kunit_pp_table_buf;
	ATOM_PPLIB_STATE_V2 *state;
	ATOM_PPLIB_SI_CLOCK_INFO *clk;
	ATOM_PPLIB_NONCLOCK_INFO *nonclk;
	StateArray *states;
	ClockInfoArray *clocks;
	NonClockInfoArray *nonclocks;
	unsigned int off;

	memset(si_kunit_pp_table_buf, 0, sizeof(si_kunit_pp_table_buf));

	pp->sHeader.usStructureSize = sizeof(*pp);
	pp->sHeader.ucTableFormatRevision = 6;
	pp->sHeader.ucTableContentRevision = 1;
	pp->usTableSize = sizeof(*pp);
	pp->ucNumStates = 1;

	off = ALIGN(sizeof(*pp), 4);
	pp->usStateArrayOffset = off;
	states = (StateArray *)(si_kunit_pp_table_buf + off);
	states->ucNumEntries = 1;
	state = &states->states[0];
	state->ucNumDPMLevels = 1;
	state->nonClockInfoIndex = 0;
	state->clockInfoIndex[0] = 0;

	off = ALIGN(off + 1 + 1 + 1, 4);
	pp->usClockInfoArrayOffset = off;
	clocks = (ClockInfoArray *)(si_kunit_pp_table_buf + off);
	clocks->ucNumEntries = 1;
	clocks->ucEntrySize = sizeof(*clk);
	clk = (ATOM_PPLIB_SI_CLOCK_INFO *)clocks->clockInfo;
	clk->usEngineClockLow = 50000;	/* 500 MHz */
	clk->usMemoryClockLow = 30000;	/* 300 MHz */
	clk->usVDDC = 1000;
	clk->usVDDCI = 1000;
	clk->ucPCIEGen = 2;

	off = ALIGN(off + 2 + sizeof(*clk), 4);
	pp->usNonClockInfoArrayOffset = off;
	nonclocks = (NonClockInfoArray *)(si_kunit_pp_table_buf + off);
	nonclocks->ucNumEntries = 1;
	nonclocks->ucEntrySize = sizeof(*nonclk);
	nonclk = (ATOM_PPLIB_NONCLOCK_INFO *)nonclocks->nonClockInfo;
	nonclk->usClassification = ATOM_PPLIB_CLASSIFICATION_BOOT;
}

static void si_oland_pp_hw_init(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;
	struct pp_hwmgr *hwmgr;
	ATOM_FIRMWARE_INFO_V1_4 *fw_info;
	unsigned int i;

	adev = si_kunit_adev_init(test, &ctx, CHIP_OLAND);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev);
	KUNIT_ASSERT_EQ(test, si_set_ip_blocks(adev), 0);

	adev->pm.dpm_enabled = false;

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->early_init)
			funcs->early_init(&adev->ip_blocks[i]);
	}
	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->late_init)
			funcs->late_init(&adev->ip_blocks[i]);
	}
	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_DCE)
			continue;
		if (funcs->sw_init)
			funcs->sw_init(&adev->ip_blocks[i]);
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC)
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
	}

	si_kunit_fake_rings(test, adev);

	hwmgr = adev->powerplay.pp_handle;
	KUNIT_ASSERT_NOT_NULL(test, hwmgr);
	si_kunit_build_pp_table();
	hwmgr->soft_pp_table = si_kunit_pp_table_buf;
	hwmgr->soft_pp_table_size = sizeof(si_kunit_pp_table_buf);

	/*
	 * No VBIOS is available in KUnit, so give the backend plausible
	 * boot clocks. si_hwmgr_backend_init() copies these into the VBIOS
	 * boot state that si_patch_boot_state() later applies.
	 */
	adev->clock.default_sclk = 50000;
	adev->clock.default_mclk = 30000;

	fw_info = si_kunit_atom_table(&ctx,
				      GetIndexIntoMasterTable(DATA, FirmwareInfo),
				      sizeof(*fw_info));
	KUNIT_ASSERT_NOT_NULL(test, fw_info);
	fw_info->sHeader.usStructureSize = sizeof(*fw_info);
	fw_info->sHeader.ucTableFormatRevision = 1;
	fw_info->sHeader.ucTableContentRevision = 4;

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (adev->ip_blocks[i].version->type != AMD_IP_BLOCK_TYPE_SMC)
			continue;
		if (funcs->hw_init)
			funcs->hw_init(&adev->ip_blocks[i]);
	}
}

static struct kunit_case si_oland_cases[] = {
	KUNIT_CASE(si_oland_set_ip_blocks),
	KUNIT_CASE(si_oland_ip_early_init),
	KUNIT_CASE(si_oland_ip_early_late_sw_init),
	KUNIT_CASE(si_oland_ip_hw_init),
	KUNIT_CASE(si_oland_pp_hw_init),
	{}
};

static struct kunit_suite si_oland_suite = {
	.name = "amdgpu_si_oland",
	.test_cases = si_oland_cases,
};

kunit_test_suite(si_oland_suite);
