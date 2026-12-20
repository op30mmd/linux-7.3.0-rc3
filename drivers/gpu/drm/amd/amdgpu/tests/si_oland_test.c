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
#include <drm/drm_crtc_helper.h>
#include <drm/drm_modeset_helper_vtables.h>
#include <drm/drm_modes.h>

#include "amdgpu.h"
#include "si.h"
#include "amdgpu_wb.h"
#include "hwmgr.h"
#include "atombios.h"
#include "pptable.h"
#include "../../pm/powerplay/hwmgr/si_hwmgr.h"
#include "amdgpu_si_kunit.h"

/* pp_psm.c, not declared in a public header. */
int psm_init_power_state_table(struct pp_hwmgr *hwmgr);

static void si_kunit_ip_fini(struct amdgpu_device *adev)
{
	unsigned int i;

	for (i = adev->num_ip_blocks; i-- > 0;) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->hw_fini)
			funcs->hw_fini(&adev->ip_blocks[i]);
	}
	for (i = adev->num_ip_blocks; i-- > 0;) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (funcs->sw_fini)
			funcs->sw_fini(&adev->ip_blocks[i]);
	}
}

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
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC) {
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
			si_kunit_aper_init(test, adev);
		}
	}

	si_kunit_ip_fini(adev);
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
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC) {
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
			si_kunit_aper_init(test, adev);
		}
	}

	si_kunit_fake_rings(test, adev);

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_SMC)
			continue;
		if (funcs->hw_init)
			funcs->hw_init(&adev->ip_blocks[i]);
	}

	si_kunit_ip_fini(adev);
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
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC) {
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
			si_kunit_aper_init(test, adev);
		}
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
		/*
		 * pp_hw_init() is intentionally not called: its error path
		 * leaves delayed thermal work armed. The manual sequence below
		 * covers the same DPM enable path with control over the
		 * intermediate state.
		 */
		(void)funcs;
	}

	/*
	 * pp_hw_init() aborts in the middle of the DPM enable sequence when a
	 * VBIOS-derived table is missing, and its error path frees the
	 * backend. Run the same sequence manually so the backend state can be
	 * adjusted between the steps.
	 */
	{
		struct si_hwmgr *si_data;
		int ret;

		hwmgr->pm_en = true;
		KUNIT_ASSERT_EQ(test, hwmgr->pptable_func->pptable_init(hwmgr), 0);
		KUNIT_ASSERT_EQ(test, hwmgr->hwmgr_func->backend_init(hwmgr), 0);
		KUNIT_ASSERT_EQ(test, psm_init_power_state_table(hwmgr), 0);

		si_data = hwmgr->backend;
		KUNIT_ASSERT_NOT_NULL(test, si_data);
		si_data->enable_cac = false;
		si_data->thermal_protection = false;

		/* Oland TDP limits normally come from the VBIOS tables. */
		adev->pm.dpm.tdp_limit = 32;
		adev->pm.dpm.near_tdp_limit_adjusted = 28;
		hwmgr->platform_descriptor.TDPLimit = 32;
		hwmgr->platform_descriptor.nearTDPLimit = 28;
		hwmgr->platform_descriptor.nearTDPLimitAdjusted = 28;
		hwmgr->platform_descriptor.TDPODLimit = 20;
		si_data->tdp_od_limit = 20;

		ret = hwmgr->hwmgr_func->dynamic_state_management_enable(hwmgr);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (!ret) {
			u32 tmp = 0;
			enum BACO_STATE baco = BACO_STATE_IN;

			if (hwmgr->hwmgr_func->get_sclk)
				hwmgr->hwmgr_func->get_sclk(hwmgr, false);
			if (hwmgr->hwmgr_func->get_mclk)
				hwmgr->hwmgr_func->get_mclk(hwmgr, false);
			if (hwmgr->hwmgr_func->get_fan_control_mode)
				hwmgr->hwmgr_func->get_fan_control_mode(hwmgr);
			if (hwmgr->hwmgr_func->get_fan_speed_pwm)
				hwmgr->hwmgr_func->get_fan_speed_pwm(hwmgr, &tmp);
			if (hwmgr->hwmgr_func->pre_display_config_changed)
				hwmgr->hwmgr_func->pre_display_config_changed(hwmgr);
			if (hwmgr->hwmgr_func->display_config_changed)
				hwmgr->hwmgr_func->display_config_changed(hwmgr);
			if (hwmgr->hwmgr_func->notify_smc_display_config_after_ps_adjustment)
				hwmgr->hwmgr_func->notify_smc_display_config_after_ps_adjustment(hwmgr);
			if (hwmgr->hwmgr_func->get_asic_baco_state)
				hwmgr->hwmgr_func->get_asic_baco_state(hwmgr, &baco);

			{
				struct amd_pp_clocks clocks = {};
				struct pp_clock_levels_with_latency cl_lat = {};
				struct pp_clock_levels_with_voltage cl_vol = {};

				if (hwmgr->hwmgr_func->power_state_set) {
					struct phm_set_power_state_input states = {
						.pcurrent_state = &hwmgr->boot_ps->hardware,
						.pnew_state = &hwmgr->boot_ps->hardware,
					};

					hwmgr->hwmgr_func->power_state_set(hwmgr, &states);
				}
				if (hwmgr->hwmgr_func->force_dpm_level) {
					hwmgr->hwmgr_func->force_dpm_level(hwmgr,
									  AMD_DPM_FORCED_LEVEL_HIGH);
					hwmgr->hwmgr_func->force_dpm_level(hwmgr,
									  AMD_DPM_FORCED_LEVEL_AUTO);
				}
				if (hwmgr->hwmgr_func->get_clock_by_type)
					hwmgr->hwmgr_func->get_clock_by_type(hwmgr,
									    amd_pp_disp_clock,
									    &clocks);
				if (hwmgr->hwmgr_func->get_clock_by_type_with_latency)
					hwmgr->hwmgr_func->get_clock_by_type_with_latency(hwmgr,
											 amd_pp_mem_clock,
											 &cl_lat);
				if (hwmgr->hwmgr_func->get_clock_by_type_with_voltage)
					hwmgr->hwmgr_func->get_clock_by_type_with_voltage(hwmgr,
											 amd_pp_sys_clock,
											 &cl_vol);
				if (hwmgr->hwmgr_func->set_fan_speed_pwm)
					hwmgr->hwmgr_func->set_fan_speed_pwm(hwmgr, 128);
				if (hwmgr->hwmgr_func->set_max_fan_pwm_output)
					hwmgr->hwmgr_func->set_max_fan_pwm_output(hwmgr, 255);
				if (hwmgr->hwmgr_func->reset_fan_speed_to_default)
					hwmgr->hwmgr_func->reset_fan_speed_to_default(hwmgr);
				if (hwmgr->hwmgr_func->powergate_uvd) {
					hwmgr->hwmgr_func->powergate_uvd(hwmgr, true);
					hwmgr->hwmgr_func->powergate_uvd(hwmgr, false);
				}
				if (hwmgr->hwmgr_func->powergate_vce) {
					hwmgr->hwmgr_func->powergate_vce(hwmgr, true);
					hwmgr->hwmgr_func->powergate_vce(hwmgr, false);
				}
				if (hwmgr->hwmgr_func->disable_clock_power_gating)
					hwmgr->hwmgr_func->disable_clock_power_gating(hwmgr);
				if (hwmgr->hwmgr_func->set_cpu_power_state)
					hwmgr->hwmgr_func->set_cpu_power_state(hwmgr);
				if (hwmgr->hwmgr_func->store_cc6_data)
					hwmgr->hwmgr_func->store_cc6_data(hwmgr, 50,
									 false, false, false);
				if (hwmgr->hwmgr_func->check_smc_update_required_for_display_configuration)
					hwmgr->hwmgr_func->check_smc_update_required_for_display_configuration(hwmgr);
			}

			/* Suspend/resume the SMC block while DPM is active. */
			for (i = 0; i < adev->num_ip_blocks; i++) {
				const struct amd_ip_funcs *f =
					adev->ip_blocks[i].version->funcs;

				if (adev->ip_blocks[i].version->type !=
				    AMD_IP_BLOCK_TYPE_SMC)
					continue;
				if (f->suspend)
					f->suspend(&adev->ip_blocks[i]);
				if (f->resume)
					f->resume(&adev->ip_blocks[i]);
			}

			cancel_delayed_work_sync(&hwmgr->swctf_delayed_work);
			cancel_work_sync(&si_data->thermal_work);

			hwmgr->hwmgr_func->dynamic_state_management_disable(hwmgr);
			hwmgr->hwmgr_func->backend_fini(hwmgr);
		}
	}
}

static void si_oland_legacy_dpm(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;
	unsigned int i;
	int saved = amdgpu_si_powerplay;

	/* Force the legacy si_dpm backend instead of PowerPlay. */
	amdgpu_si_powerplay = 0;
	adev = si_kunit_adev_init(test, &ctx, CHIP_OLAND);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, adev);
	KUNIT_ASSERT_EQ(test, si_set_ip_blocks(adev), 0);

	adev->pm.dpm_enabled = true;

	/*
	 * Legacy si_dpm_init() re-parses the PowerPlay table through the ATOM
	 * data table interface, so publish the same synthetic table there.
	 */
	si_kunit_build_pp_table();
	{
		void *pp_table = si_kunit_atom_table(&ctx,
						     GetIndexIntoMasterTable(DATA, PowerPlayInfo),
						     SI_KUNIT_PP_TABLE_SIZE);

		KUNIT_ASSERT_NOT_NULL(test, pp_table);
		memcpy(pp_table, si_kunit_pp_table_buf, SI_KUNIT_PP_TABLE_SIZE);
	}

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
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC) {
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
			si_kunit_aper_init(test, adev);
		}
	}

	si_kunit_fake_rings(test, adev);

	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (adev->ip_blocks[i].version->type != AMD_IP_BLOCK_TYPE_SMC)
			continue;
		if (funcs->hw_init)
			funcs->hw_init(&adev->ip_blocks[i]);
	}
	for (i = 0; i < adev->num_ip_blocks; i++) {
		const struct amd_ip_funcs *funcs = adev->ip_blocks[i].version->funcs;

		if (adev->ip_blocks[i].version->type != AMD_IP_BLOCK_TYPE_SMC)
			continue;
		if (funcs->suspend)
			funcs->suspend(&adev->ip_blocks[i]);
		if (funcs->resume)
			funcs->resume(&adev->ip_blocks[i]);
		if (funcs->hw_fini)
			funcs->hw_fini(&adev->ip_blocks[i]);
	}

	amdgpu_si_powerplay = saved;
}

static void si_oland_dce_crtc(struct kunit *test)
{
	struct si_kunit_ctx ctx;
	struct amdgpu_device *adev;
	struct drm_display_mode mode = {
		.clock = 25175,
		.hdisplay = 640, .hsync_start = 656, .hsync_end = 752, .htotal = 800,
		.vdisplay = 480, .vsync_start = 490, .vsync_end = 492, .vtotal = 525,
	};
	struct drm_display_mode adjusted = mode;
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
		if (adev->ip_blocks[i].version->type == AMD_IP_BLOCK_TYPE_GMC) {
			KUNIT_ASSERT_EQ(test, amdgpu_wb_init(adev), 0);
			si_kunit_aper_init(test, adev);
		}
	}

	drm_mode_set_name(&mode);

	for (i = 0; i < adev->mode_info.num_crtc; i++) {
		struct amdgpu_crtc *acrtc = adev->mode_info.crtcs[i];
		struct drm_crtc *crtc;
		const struct drm_crtc_helper_funcs *helper;

		KUNIT_ASSERT_NOT_NULL(test, acrtc);
		crtc = &acrtc->base;
		helper = crtc->helper_private;
		KUNIT_ASSERT_NOT_NULL(test, helper);

		if (helper->mode_fixup)
			helper->mode_fixup(crtc, &mode, &adjusted);
		if (helper->mode_set)
			helper->mode_set(crtc, &mode, &adjusted, 0, 0, NULL);
		if (helper->prepare)
			helper->prepare(crtc);
		if (helper->commit)
			helper->commit(crtc);
		if (helper->dpms) {
			helper->dpms(crtc, DRM_MODE_DPMS_ON);
			helper->dpms(crtc, DRM_MODE_DPMS_OFF);
		}
	}
}

static struct kunit_case si_oland_cases[] = {
	KUNIT_CASE(si_oland_set_ip_blocks),
	KUNIT_CASE(si_oland_ip_early_init),
	KUNIT_CASE(si_oland_ip_early_late_sw_init),
	KUNIT_CASE(si_oland_ip_hw_init),
	KUNIT_CASE(si_oland_pp_hw_init),
	KUNIT_CASE(si_oland_legacy_dpm),
	KUNIT_CASE(si_oland_dce_crtc),
	{}
};

static struct kunit_suite si_oland_suite = {
	.name = "amdgpu_si_oland",
	.test_cases = si_oland_cases,
};

kunit_test_suite(si_oland_suite);
