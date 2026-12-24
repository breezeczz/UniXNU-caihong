// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8650 (pineapple) MDSS/DPU 10.0 power, DISPCC clock/PLL/DVFS, DSI PHY/PLL,
// VBIF/QoS/CDP, and guarded hardware register dump shared by internal DSI and DP.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Client bitmasks for opd2404_dpu_power_ref().
#define OPD2404_DPU_CLIENT_INTERNAL (1u << 0)
#define OPD2404_DPU_CLIENT_DP       (1u << 1)

// Runtime toggles (default enabled = 1, override = 0).
extern volatile int opd2404_dpu_qos_enable;
extern volatile int opd2404_dpu_dvfs_enable;
extern volatile int opd2404_dpu_deep_sleep_enable;
extern volatile int opd2404_dpu_mdp_override_khz;

// Initialize cached MMIO mappings (GCC_DISP, DISPCC, DPU, VBIF) safely once.
bool opd2404_dpu_power_init(void);

// Returns true when GCC_DISP_AHB, MDSS_CORE_GDSC, and disp_cc_mdss_ahb_clk are live.
bool opd2404_dpu_bus_live(void);

// Lock-free atomic fast guards updated strictly before collapse / after bringup.
bool opd2404_dpu_bus_live_fast(void);
bool opd2404_dpu_dsi_live_fast(void);

// Snapshot boot VBIF state and apply stock-FDT memtype, OT limits, write-gather,
// and 8-level RT/CWB/LUT QoS remaps (when opd2404_dpu_qos_enable != 0).
bool opd2404_dpu_vbif_init(void);

// Clear per-pipe QoS write cache (call after MDSS_CORE_GDSC collapse/bring-up).
void opd2404_dpu_invalidate_qos_cache(void);

// Program stock-FDT SSPP danger/safe/creq QoS LUTs and CDP for pipeIdx:
//   0..3 = VIG0..3, 4..9 = DMA0..5.
void opd2404_dpu_setup_pipe_qos(unsigned pipeIdx, bool isUbwc, bool isScaled,
                                bool landscape, bool cdpEnable);

// Program stock-FDT WB CWB QoS LUTs and CDP for wbIdx (0 = WB1, 1 = WB2).
void opd2404_dpu_setup_wb_qos(unsigned wbIdx, bool cdpEnable);

// Shared refcount between internal panel (CTL0) and external DP (CTL1).
// Collapses MDSS_CORE_GDSC and drops DPU RPMh votes when refcount drops to 0
// and opd2404_dpu_deep_sleep_enable != 0.
bool opd2404_dpu_power_ref(uint32_t clientMask, bool on);
uint32_t opd2404_dpu_power_refmask(void);

// Read live MDP core clock in kHz from DISPCC PLL0/PLL1 + mdp_clk_src RCG.
// Returns 0 if clocks/bus are offline.
uint32_t opd2404_dpu_read_mdp_khz(void);

// Switch DISPCC MDP core clock glitch-free to the nearest SM8650 OPP
// (150/200/325/402/514 MHz) via PLL1 park, scaling coordinated RPMh votes.
// Must be called from thread context (never interrupt context).
bool opd2404_dpu_set_mdp_khz(uint32_t targetKhz);

// Policy-driven MDP DVFS with 150 ms downclock hysteresis.
// Fast lock-free exit when already at target OPP. Thread context only.
void opd2404_dpu_update_perf(unsigned hz, unsigned layers, bool scaled,
                             bool cwb, bool dpActive, bool anyUnderrun);

// Capture live UEFI/boot DSI0/1 host & PHY0/1 & PLL0 calibration for warm wake.
void opd2404_dpu_dsi_capture_boot(void);

// Power up DSI_PHY0/1, lock shared DSI_PLL0, switch DISPCC pclk0/1 & byte0/1
// RCGs + CBCRs, and program DSI_CTRL0/1 hosts (video engine optional for LP11).
bool opd2404_dpu_dsi_power_on(bool enableVideo);

// Toggle VIDEO_MODE_EN on DSI_CTRL0/1 without resetting PHY/PLL.
void opd2404_dpu_dsi_set_video(bool on);

// Stop DSI_CTRL0/1 hosts, gate & park pclk0/1 & byte0/1 on XO, disable PHY/PLL.
void opd2404_dpu_dsi_power_off(void);

// Enable/disable disp_cc_mdss_mdp_lut_clk (0x8018) around REG_DMA/LUTDMA transfers.
bool opd2404_dpu_lut_clk(bool enable);

// Shared DMA4/5 ownership lease between internal CTL0 (RM borrow) and external DP CTL1.
typedef bool (*Opd2404DpuRmReleaseFn)(void);
void opd2404_dpu_rm_register_release(Opd2404DpuRmReleaseFn fn);
bool opd2404_dpu_rm_acquire_dp(void);
void opd2404_dpu_rm_release_dp(void);
bool opd2404_dpu_rm_dp_active(void);

// Compact power, clock, DVFS, DSI, VBIF/QoS, and RPMh status summary.
unsigned opd2404_dpu_power_report(char *buf, size_t size);

// Full guarded read-only dump of GCC_DISP, DISPCC, DPU, VBIF, DSI0/1,
// DSI_PHY0/1, DSI_PLL0/1, DISP_RSCC, and AOP cmd-db ARC/VRM/BCM tables.
unsigned opd2404_dpu_dump_report(char *buf, size_t size);

#ifdef __cplusplus
}
#endif
