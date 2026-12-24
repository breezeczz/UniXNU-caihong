// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 (SM8650) USB-C DisplayPort AltMode Controller:
//   - WCD939x USB-C SBU1/SBU2 DP AUX switch on QUP1 SE3 I2C (0x00a8c000, addr 0x0e)
//   - QMP v6 (4nm-v1.1) USB3+DP Combo PHY (0x088e8000..0x088eb000)
//   - SM8650 DISPCC DPTX0 clocks (0x0af00000)
//   - SM8650 DisplayPort 1.4 Controller (0x0af54000..0x0af5709c):
//       AUX, DPCD, EDID (base + CEA/DisplayID), Link Training (RBR/HBR/HBR2/HBR3),
//       MSA/TU/MVID/NVID, and TPG/Mainlink Video Output.

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "GeniI2c.h"
#include "PadDp.h"
#include "PadDpuColor.h"
#include "PadDpuPower.h"
#include "PadQupSerialVote.h"

extern "C" {
void qcom_qmp_set_dp_mode(bool dpActive, bool fourLane, bool reverse) __attribute__((weak_import));
uint32_t native_ufs_dpu_map(unsigned slot, const uint64_t *pages, unsigned count) __attribute__((weak_import));
extern volatile uint32_t native_ufs_dpu_state __attribute__((weak_import));
void opd2404_ext_vblank_enable(bool on) __attribute__((weak_import));
uint32_t opd2404_ext_vblank_count(void) __attribute__((weak_import));
void opd2404_ext_display_stats(uint32_t out[12]) __attribute__((weak_import));
int opd2404_ext_display_attach(void) __attribute__((weak_import));
void clean_dcache64(addr64_t addr, unsigned length, int phys);
}

namespace {

// ---------------------------------------------------------------------------
// Hardware Physical Addresses (OPD2404 / SM8650 stock-fdt.bin)
// ---------------------------------------------------------------------------
constexpr uint64_t kGccBase      = 0x00100000ULL;
constexpr uint64_t kTlmmBase     = 0x0f100000ULL;
constexpr uint64_t kQup1Se3Base  = 0x00a8c000ULL; // i2c@a8c000 -> wcd939x_i2c@e
constexpr uint64_t kQmpPhyBase   = 0x088e8000ULL; // ssphy@88e8000 (0x3000 bytes)
constexpr uint64_t kDispCcBase   = 0x0af00000ULL; // clock-controller@af00000
constexpr uint64_t kMdssBase     = 0x0ae00000ULL; // SM8650 MDSS / DPU 10.0 (size 0x80000)
constexpr uint64_t kDpAhbBase    = 0x0af54000ULL; // dp_ahb (0x104) + dp_aux (+0x200)
constexpr uint64_t kDpLinkBase   = 0x0af55000ULL; // dp_link (0x770)
constexpr uint64_t kDpP0Base     = 0x0af56000ULL; // dp_p0 (0x9c)

// SM8650 DPU 10.0 second display pipeline (100% disjoint from internal DSI CTL_0/VIG0..3/DMA0..3/LM0..3/INTF1..2)
// All offsets are relative to kMdssBase (0x0ae00000) = catalog offset + 0x1000.
constexpr uint32_t kDpuVig0      = 0x05000u; // read-only QoS/LUT template from ABL-tuned VIG0
constexpr uint32_t kDpuCtl1      = 0x17000u; // CTL_1
constexpr uint32_t kDpuDma4      = 0x2d000u; // SSPP_DMA4 (left / single pipe)
constexpr uint32_t kDpuDma5      = 0x2f000u; // SSPP_DMA5 (right pipe when width > 2560)
constexpr uint32_t kDpuIntf0     = 0x35000u; // INTF_0 (INTF_DP -> DP0)
constexpr uint32_t kDpuLm4       = 0x49000u; // LM_4 (paired with PP_4)
constexpr uint32_t kDpuLm5       = 0x4a000u; // LM_5 (paired with PP_5)
constexpr uint32_t kDpuMerge3d2  = 0x51000u; // MERGE_3D_2 (PP_4 + PP_5)
constexpr uint32_t kDpuPp4       = 0x6e000u; // PINGPONG_4
constexpr uint32_t kDpuPp5       = 0x6f000u; // PINGPONG_5

// QUP1 SE3 (WCD939x I2C) clocks & pins from gcc-pineapple.c + pinctrl-pineapple.c
constexpr uint32_t kGccVoteOff      = 0x52008u;
constexpr uint32_t kGccQup1Common   = (0xfu << 18); // CORE_2X(18), CORE(19), M_AHB(20), S_AHB(21)
constexpr uint32_t kGccQup1S3Bit    = (1u << 25);   // S3(25)
constexpr uint32_t kGccQup1S3Rcg    = 0x18290u;
constexpr uint32_t kGccQup1S3Halt   = 0x18284u;
constexpr uint32_t kGccUsbComAux    = 0x39060u;     // gcc_usb3_prim_phy_com_aux_clk
constexpr uint8_t  kWcdI2cAddr      = 0x0eu;
constexpr uint32_t kGeniClkCfg400k  = (2u << 4) | 1u;                      // 19.2 MHz / 2 -> 9.6 MHz
constexpr uint32_t kGeniScl400k     = (7u << 20) | (10u << 10) | 24u;      // 400 kHz I2C

// DISPCC DPTX0 clock offsets (dispcc-pineapple.c)
constexpr uint32_t kDispAuxCbcr      = 0x8058u;
constexpr uint32_t kDispAuxRcg       = 0x81bcu;
constexpr uint32_t kDispLinkCbcr     = 0x8040u;
constexpr uint32_t kDispRouterCbcr   = 0x8044u;
constexpr uint32_t kDispLinkIntfCbcr = 0x8048u;
constexpr uint32_t kDispCryptoCbcr   = 0x804cu;
constexpr uint32_t kDispLinkRcg      = 0x8170u;
constexpr uint32_t kDispLinkDiv      = 0x8188u;
constexpr uint32_t kDispPixel0Cbcr   = 0x8050u;
constexpr uint32_t kDispPixel0Rcg    = 0x818cu;
constexpr uint32_t kDispMdssGdsc     = 0x9000u;

// QMP v6 Combo PHY sub-block offsets inside kQmpPhyBase (0x088e8000)
constexpr uint32_t kQmpComOff     = 0x0000u;
constexpr uint32_t kQmpDpSerdes   = 0x2000u; // 0x088ea000
constexpr uint32_t kQmpDpTx0      = 0x2200u; // 0x088ea200
constexpr uint32_t kQmpDpTx1      = 0x2600u; // 0x088ea600
constexpr uint32_t kQmpDpPhy      = 0x2a00u; // 0x088eaa00

// QMP COM registers (relative to kQmpComOff)
constexpr uint32_t kComPhyModeCtrl  = 0x00u;
constexpr uint32_t kComSwReset      = 0x04u;
constexpr uint32_t kComPowerDown    = 0x08u;
constexpr uint32_t kComSwiCtrl      = 0x0cu;
constexpr uint32_t kComTypecCtrl    = 0x10u;
constexpr uint32_t kComResetOvrd    = 0x1cu;

// QMP v6 DP PHY registers (relative to kQmpDpPhy)
constexpr uint32_t kDpPhyCfg         = 0x010u;
constexpr uint32_t kDpPhyCfg1        = 0x014u;
constexpr uint32_t kDpPhyPdCtl       = 0x018u;
constexpr uint32_t kDpPhyMode        = 0x01cu;
constexpr uint32_t kDpPhyAuxCfg1     = 0x024u;
constexpr uint32_t kDpPhyAuxCfg2     = 0x028u;
constexpr uint32_t kDpPhyAuxIntMask  = 0x054u;
constexpr uint32_t kDpPhyAuxIntClr   = 0x058u; // QMP v6 (dp_catalog_aux_clear_hw_int_v420)
constexpr uint32_t kDpPhyVcoDiv      = 0x070u;
constexpr uint32_t kDpPhyTx01LaneCtl = 0x078u;
constexpr uint32_t kDpPhyTx23LaneCtl = 0x09cu;
constexpr uint32_t kDpPhySpare0      = 0x0c8u; // dp_catalog_ctrl_phy_lane_cfg_v420
constexpr uint32_t kDpPhyAuxIntStat  = 0x0e0u; // QMP v6 (dp_catalog_aux_clear_hw_int_v420)
constexpr uint32_t kDpPhyStatus      = 0x0e4u;

// QSERDES v6 COM registers (relative to kQmpDpSerdes)
constexpr uint32_t kComBiasEnClkBuf  = 0x0dcu;
constexpr uint32_t kComResetsmCntrl  = 0x118u;
constexpr uint32_t kComCmnStatus     = 0x1d0u;
constexpr uint32_t kComCReadyStatus  = 0x1f8u;

// QSERDES v6 TX registers (relative to kQmpDpTx0 / kQmpDpTx1)
constexpr uint32_t kTxEmpPost1Lvl    = 0x00cu;
constexpr uint32_t kTxDrvLvl         = 0x014u;
constexpr uint32_t kTxTransBiasEn    = 0x054u;
constexpr uint32_t kTxHighzDrvrEn    = 0x058u;
constexpr uint32_t kTxPolInv         = 0x05cu;

// DP AHB registers (relative to kDpAhbBase = 0x0af54000)
constexpr uint32_t kDpHwVersion      = 0x000u;
constexpr uint32_t kDpSwReset        = 0x010u; // dp_catalog_ctrl_reset
constexpr uint32_t kDpPhyCtrl        = 0x014u;
constexpr uint32_t kDpIntrStatus     = 0x020u;
constexpr uint32_t kDpIntrStatus2    = 0x024u;

// DP AUX registers (relative to kDpAhbBase + 0x200 = 0x0af54200)
constexpr uint32_t kDpAuxOff         = 0x200u;
constexpr uint32_t kDpHpdIntMask     = 0x00cu;
constexpr uint32_t kDpAuxCtrl        = 0x030u;
constexpr uint32_t kDpAuxData        = 0x034u;
constexpr uint32_t kDpAuxTransCtrl   = 0x038u;
constexpr uint32_t kDpAuxTimeoutCnt  = 0x03cu;
constexpr uint32_t kDpAuxLimits      = 0x040u;

// DP INTR_STATUS bits (status = bit 3*k, ack = bit 3*k+1, mask = bit 3*k+2)
constexpr uint32_t kDpIntrAuxDone     = (1u << 3);
constexpr uint32_t kDpIntrWrongAddr   = (1u << 6);
constexpr uint32_t kDpIntrTimeout     = (1u << 9);
constexpr uint32_t kDpIntrNackDefer   = (1u << 12);
constexpr uint32_t kDpIntrWrongCnt    = (1u << 15);
constexpr uint32_t kDpIntrI2cNack     = (1u << 18);
constexpr uint32_t kDpIntrI2cDefer    = (1u << 21);
constexpr uint32_t kDpIntrAuxErr      = (1u << 27);
constexpr uint32_t kDpIntrAuxAll      = kDpIntrAuxDone | kDpIntrWrongAddr | kDpIntrTimeout |
                                        kDpIntrNackDefer | kDpIntrWrongCnt | kDpIntrI2cNack |
                                        kDpIntrI2cDefer | kDpIntrAuxErr;

// DP LINK registers (relative to kDpLinkBase = 0x0af55000)
constexpr uint32_t kDpMainlinkCtrl   = 0x000u;
constexpr uint32_t kDpStateCtrl      = 0x004u;
constexpr uint32_t kDpConfigCtrl     = 0x008u;
constexpr uint32_t kDpSwMvid         = 0x010u;
constexpr uint32_t kDpSwNvid         = 0x018u;
constexpr uint32_t kDpTotalHorVer    = 0x01cu;
constexpr uint32_t kDpStartHorVer    = 0x020u;
constexpr uint32_t kDpHsyncVsyncPol  = 0x024u;
constexpr uint32_t kDpActiveHorVer   = 0x028u;
constexpr uint32_t kDpMisc1Misc0     = 0x02cu;
constexpr uint32_t kDpValidBoundary  = 0x030u;
constexpr uint32_t kDpValidBoundary2 = 0x034u;
constexpr uint32_t kDpLaneMapping    = 0x038u;
constexpr uint32_t kDpMainlinkReady  = 0x040u;
constexpr uint32_t kDpMainlinkLevels = 0x044u;
constexpr uint32_t kDpTu             = 0x04cu;
constexpr uint32_t kDpHbr2ScramReset = 0x054u;
constexpr uint32_t kDpMisrCtrl       = 0x0d0u; // exact dp_catalog_ctrl_setup_misr (0x501)
constexpr uint32_t kDpMisrR          = 0x0d4u;
constexpr uint32_t kDpMisrG          = 0x0d8u;
constexpr uint32_t kDpMisrB          = 0x0dcu;
constexpr uint32_t kDpSrcCrcRg       = 0x154u;
constexpr uint32_t kDpSrcCrcB        = 0x158u;
constexpr uint32_t kDpSrcCrcCtrl     = 0x15cu; // 0x101 enables DP source frame RGB CRC
constexpr uint32_t kDpCompModeCtrl   = 0x180u;
constexpr uint32_t kDpAudioCfg       = 0x200u; // MMSS_DP_AUDIO_CFG (bit 0 = AUDIO_EN)
constexpr uint32_t kDpAudioStatus    = 0x204u; // MMSS_DP_AUDIO_STATUS
constexpr uint32_t kDpAudioAcrCtrl   = 0x210u; // MMSS_DP_AUDIO_ACR_CTRL
constexpr uint32_t kDpSdpCfg         = 0x228u; // MMSS_DP_SDP_CFG
constexpr uint32_t kDpSdpCfg2        = 0x22cu; // MMSS_DP_SDP_CFG2
constexpr uint32_t kDpAudioTs0       = 0x230u; // MMSS_DP_AUDIO_TIMESTAMP_0
constexpr uint32_t kDpAudioTs1       = 0x234u; // MMSS_DP_AUDIO_TIMESTAMP_1
constexpr uint32_t kDpAudioStream0   = 0x240u; // MMSS_DP_AUDIO_STREAM_0
constexpr uint32_t kDpAudioStream1   = 0x244u; // MMSS_DP_AUDIO_STREAM_1
constexpr uint32_t kDpAudioCopy0     = 0x278u; // MMSS_DP_AUDIO_COPYMANAGEMENT_0
constexpr uint32_t kDpAudioCopy1     = 0x27cu; // MMSS_DP_AUDIO_COPYMANAGEMENT_1
constexpr uint32_t kDpAudioIsrc0     = 0x290u; // MMSS_DP_AUDIO_ISRC_0
constexpr uint32_t kDpAudioIsrc1     = 0x294u; // MMSS_DP_AUDIO_ISRC_1
constexpr uint32_t kDpAudioInfo0     = 0x2a8u; // MMSS_DP_AUDIO_INFOFRAME_0
constexpr uint32_t kDpAudioInfo1     = 0x2acu; // MMSS_DP_AUDIO_INFOFRAME_1
constexpr uint32_t kDpStream0Flush   = 0x2f8u; // dp_catalog_panel_dp_flush (stream 0)

// DP P0 registers (relative to kDpP0Base = 0x0af56000)
constexpr uint32_t kDpP0BistEnable      = 0x000u;
constexpr uint32_t kDpP0TimingEngEn     = 0x010u; // bit 0=TPG/BIST timing, bit 8=P0 stream enable
constexpr uint32_t kDpP0IntfConfig      = 0x014u; // bit 4=DP_INTF_CONFIG_DATABUS_WIDEN
constexpr uint32_t kDpP0IntfHsyncCtl    = 0x018u;
constexpr uint32_t kDpP0IntfVsyncPerF0  = 0x01cu;
constexpr uint32_t kDpP0IntfVsyncPerF1  = 0x020u;
constexpr uint32_t kDpP0IntfVsyncPwF0   = 0x024u;
constexpr uint32_t kDpP0IntfVsyncPwF1   = 0x028u;
constexpr uint32_t kDpP0DispVStartF0    = 0x02cu;
constexpr uint32_t kDpP0DispVStartF1    = 0x030u;
constexpr uint32_t kDpP0DispVEndF0      = 0x034u;
constexpr uint32_t kDpP0DispVEndF1      = 0x038u;
constexpr uint32_t kDpP0ActiveVStartF0  = 0x03cu;
constexpr uint32_t kDpP0ActiveVStartF1  = 0x040u;
constexpr uint32_t kDpP0ActiveVEndF0    = 0x044u;
constexpr uint32_t kDpP0ActiveVEndF1    = 0x048u;
constexpr uint32_t kDpP0DispHctl        = 0x04cu;
constexpr uint32_t kDpP0ActiveHctl      = 0x050u;
constexpr uint32_t kDpP0PolarityCtl     = 0x058u;
constexpr uint32_t kDpP0TpgMainCtrl     = 0x060u;
constexpr uint32_t kDpP0TpgVideoCfg     = 0x064u;
constexpr uint32_t kDpP0DscDto          = 0x07cu;
constexpr uint32_t kDpP0StreamCfg       = 0x088u; // dp_catalog_panel_config_ctrl: (MAINLINK_CTRL >> 8) & 1

struct RegPair {
    uint16_t off;
    uint8_t val;
};

// SM8650 QMP v6 DP SERDES & TX init tables (Linux phy-qcom-qmp-combo.c sm8650_usb3dpphy_cfg)
constexpr RegPair kQmpV6DpSerdes[] = {
    {0x17c, 0x15}, // SVS_MODE_CLK_SEL
    {0x110, 0x3b}, // SYSCLK_EN_SEL
    {0x0e4, 0x02}, // SYS_CLK_CTRL
    {0x0e0, 0x0c}, // CLK_ENABLE1
    {0x0e8, 0x06}, // SYSCLK_BUF_ENABLE
    {0x164, 0x30}, // CLK_SELECT
    {0x0f4, 0x0f}, // PLL_IVCO
    {0x078, 0x36}, // PLL_CCTRL_MODE0
    {0x074, 0x16}, // PLL_RCTRL_MODE0
    {0x070, 0x06}, // CP_CTRL_MODE0
    {0x090, 0x00}, // DIV_FRAC_START1_MODE0
    {0x174, 0x12}, // CMN_CONFIG_1
    {0x0a0, 0x3f}, // INTEGLOOP_GAIN0_MODE0
    {0x0a4, 0x00}, // INTEGLOOP_GAIN1_MODE0
    {0x140, 0x00}, // VCO_TUNE_MAP
    {0x0bc, 0x0a}, // BG_TIMER
    {0x07c, 0x14}, // PLL_CORE_CLK_DIV_MODE0
    {0x13c, 0x00}, // VCO_TUNE_CTRL
    {0x0dc, 0x17}, // PLL_BIAS_EN_CLK_BUFLR_EN
    {0x170, 0x0f}, // CORE_CLK_EN
};

constexpr RegPair kQmpV6DpSerdesRbr[] = {
    {0x03c, 0x05}, // HSCLK_SEL_1
    {0x088, 0x34}, // DEC_START_MODE0
    {0x094, 0xc0}, // DIV_FRAC_START2_MODE0
    {0x098, 0x0b}, // DIV_FRAC_START3_MODE0
    {0x080, 0x37}, // LOCK_CMP1_MODE0
    {0x084, 0x04}, // LOCK_CMP2_MODE0
    {0x120, 0x04}, // LOCK_CMP_EN
    {0x058, 0x71}, // BIN_VCOCAL_CMP_CODE1_MODE0
    {0x05c, 0x0c}, // BIN_VCOCAL_CMP_CODE2_MODE0
};

constexpr RegPair kQmpV6DpSerdesHbr[] = {
    {0x03c, 0x03},
    {0x088, 0x34},
    {0x094, 0xc0},
    {0x098, 0x0b},
    {0x080, 0x07},
    {0x084, 0x07},
    {0x120, 0x08},
    {0x058, 0x71},
    {0x05c, 0x0c},
};

constexpr RegPair kQmpV6DpSerdesHbr2[] = {
    {0x03c, 0x01},
    {0x088, 0x46},
    {0x094, 0x00},
    {0x098, 0x05},
    {0x080, 0x0f},
    {0x084, 0x0e},
    {0x120, 0x08},
    {0x058, 0x97},
    {0x05c, 0x10},
};

constexpr RegPair kQmpV6DpSerdesHbr3[] = {
    {0x03c, 0x00},
    {0x088, 0x34},
    {0x094, 0xc0},
    {0x098, 0x0b},
    {0x080, 0x17},
    {0x084, 0x15},
    {0x120, 0x08},
    {0x058, 0x71},
    {0x05c, 0x0c},
};

constexpr RegPair kQmpV6DpTx[] = {
    {0x0c8, 0x40}, // QSERDES_V6_TX_VMODE_CTRL1
    {0x020, 0x30}, // QSERDES_V6_TX_PRE_STALL_LDO_BOOST_EN
    {0x02c, 0x3b}, // QSERDES_V6_TX_INTERFACE_SELECT
    {0x008, 0x0f}, // QSERDES_V6_TX_CLKBUF_ENABLE
    {0x01c, 0x03}, // QSERDES_V6_TX_RESET_TSYNC_EN
    {0x0c0, 0x0f}, // QSERDES_V6_TX_TRAN_DRVR_EMP_EN
    {0x060, 0x00}, // QSERDES_V6_TX_PARRATE_REC_DETECT_IDLE_EN
    {0x0c4, 0x00}, // QSERDES_V6_TX_TX_INTERFACE_MODE
    {0x03c, 0x0c}, // QSERDES_V6_TX_RES_CODE_LANE_OFFSET_TX
    {0x040, 0x0c}, // QSERDES_V6_TX_RES_CODE_LANE_OFFSET_RX
    {0x024, 0x04}, // QSERDES_V6_TX_TX_BAND
};

// OPD2404 stock-fdt.bin qcom,aux-cfg0..9-settings
constexpr RegPair kFdtAuxCfg[] = {
    {0x20, 0x00}, {0x24, 0x13}, {0x28, 0xa4}, {0x2c, 0x00}, {0x30, 0x0a},
    {0x34, 0x26}, {0x38, 0x0a}, {0x3c, 0x03}, {0x40, 0xb7}, {0x44, 0x03},
};

// OPD2404 stock-fdt.bin swing / pre-emphasis tables [v_level 0..3][p_level 0..3]
constexpr uint8_t kFdtSwingHbrRbr[4][4] = {
    {0x07, 0x0f, 0x16, 0x1f},
    {0x11, 0x1e, 0x1f, 0xff},
    {0x18, 0x1f, 0xff, 0xff},
    {0x1f, 0xff, 0xff, 0xff},
};
constexpr uint8_t kFdtPreHbrRbr[4][4] = {
    {0x00, 0x0d, 0x14, 0x1a},
    {0x00, 0x0e, 0x15, 0xff},
    {0x01, 0x0e, 0xff, 0xff},
    {0x02, 0xff, 0xff, 0xff},
};
constexpr uint8_t kFdtSwingHbr23[4][4] = {
    {0x02, 0x12, 0x16, 0x1a},
    {0x09, 0x19, 0x1f, 0xff},
    {0x10, 0x1f, 0xff, 0xff},
    {0x1f, 0xff, 0xff, 0xff},
};
constexpr uint8_t kFdtPreHbr23[4][4] = {
    {0x00, 0x0c, 0x15, 0x1b},
    {0x02, 0x0e, 0x16, 0xff},
    {0x02, 0x11, 0xff, 0xff},
    {0x04, 0xff, 0xff, 0xff},
};

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

static constexpr unsigned kMaxEdidBytes = 512;
static constexpr unsigned kMaxModes = 24;

struct DpState {
    IOLock *lock = nullptr;
    bool started = false;
    bool mapped = false;

    // MMIO maps
    Region gcc18, gcc23, gcc39, gccVote;
    Region tlmm44, tlmm45;
    Region qupSe3;
    Region qmpPhy;
    Region dispCc;
    Region mdss;
    Region dpAhb;
    Region dpLink;
    Region dpP0;

    // WCD939x I2C state & diagnostics
    GeniI2c wcdBus{};
    bool wcdReady = false;
    uint8_t wcdCurPage = 0xff;
    uint8_t wcdLastOri = 0;
    uint8_t wcdR403 = 0, wcdR404 = 0, wcdR407 = 0;
    uint32_t wcdFail = 0;
    uint32_t wcdVotes = 0, wcdHalt = 0, wcdFw = 0, wcdClk = 0, wcdScl = 0;
    int wcdErr = 0;

    // DISPCC / QMP clock diagnostics
    uint32_t dispGdsc = 0, dispAuxCbcr = 0, usbComAux = 0;
    bool auxClkOn = false, linkClkOn = false, pixelClkOn = false;
    uint32_t phyAuxIntStat = 0;

    // AltMode live state (updated by PadPmicGlink)
    uint32_t altCount = 0;
    uint16_t altSvid = 0;
    uint8_t altPort = 0;
    uint8_t altOri = 0;      // 0 = normal (CC1), 1 = reverse (CC2)
    uint8_t altMux = 0;      // 2 = DP4LN, 3 = USB3+DP2LN
    uint8_t altPin = 0;      // 3=C(4ln), 4=D(2ln), 5=E(4ln), 6=F(2ln)
    uint8_t altHpd = 0;      // 1 = HPD high
    uint8_t altHpdIrq = 0;
    uint32_t altW0 = 0, altW1 = 0, altW2 = 0, altW3 = 0;
    bool dirty = false;

    // Controller / PHY / Link / EDID state
    int stage = 0;
    int ctrlCmd = 0;
    uint32_t hwVersion = 0;
    bool phyAuxReady = false;
    bool phyPowered = false;
    uint32_t phyCReady = 0, phyCmn = 0, phyStat = 0;
    uint32_t auxCfgIdx = 0;
    uint32_t auxOk = 0, auxErr = 0, auxLastStat = 0;

    bool dpcdOk = false;
    uint8_t dpcd[16] = {};
    uint8_t sinkCount = 0;

    uint8_t edid[kMaxEdidBytes] = {};
    unsigned edidLen = 0;
    char mfgId[4] = {};
    uint16_t productId = 0;
    uint8_t widthCm = 0, heightCm = 0;
    char monName[16] = {};

    PadDpTiming modes[kMaxModes] = {};
    unsigned modeCount = 0;
    PadDpTiming activeMode{};
    bool activeModeValid = false;

    bool trained = false;
    bool crOk = false, eqOk = false;
    uint32_t linkRateKhz = 0; // 162000, 270000, 540000, 810000
    uint8_t linkLanes = 0;    // 1, 2, 4
    uint8_t trainV = 0, trainP = 0;
    uint8_t linkStatus[6] = {};
    bool mainlinkReady = false;
    bool tpgEnabled = false;
    uint32_t mainlinkReadyRaw = 0;
    uint32_t mvid = 0, nvid = 0;
    uint32_t pixelM = 0, pixelN = 0;

    // SM8650 DPU INTF_0 second scanout pipeline state
    bool dpuActive = false;
    bool dpuRestarting = false;
    bool dpuDual = false;
    uint32_t dpuWidth = 0, dpuHeight = 0, dpuIova = 0, dpuStride = 0;
    uint32_t dpuFlips = 0;
    OSSharedPtr<IOBufferMemoryDescriptor> testBuf;
    uint32_t testIova = 0;
    uint32_t testW = 0, testH = 0, testStride = 0;

    // Hotplug callback for Phase 3 PadExternalDisplay
    PadDpHotplugCb hotplugCb = nullptr;
    void *hotplugCtx = nullptr;
    bool hotplugNotified = false;
    bool extAttached = false;
    bool manualDisabled = false;

    // Live DPCD / Sink CRC diagnostic capture (cmd=24)
    uint8_t diag200[8] = {};
    uint8_t diag100[9] = {};
    uint8_t diagCrc[7] = {};
    uint8_t diagPwr = 0;
    uint32_t diagSeq = 0;

    // DisplayPort audio state (CEA-861 EDID + DPTX0 audio SDP/ACR/CFG engine)
    bool audioBasic = false;
    bool audioEdidSupported = false;
    bool audioLpcm48k = false;
    bool audioForce = false;
    bool audioEnabled = false;
    uint8_t audioSadCount = 0;
    uint8_t audioMaxCh = 0;
    uint32_t audioChannels = 0;
    uint32_t audioPrepares = 0;
    uint32_t audioShutdowns = 0;
};

DpState gDp;

// ---------------------------------------------------------------------------
// MMIO Helpers
// ---------------------------------------------------------------------------
inline void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }

bool mapRegion(uint64_t phys, uint64_t length, Region &r) {
    if (r.va) return true;
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, length);
    if (!mem) return false;
    r.keep = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    r.va = r.keep ? static_cast<uintptr_t>(r.keep->getVirtualAddress()) : 0;
    return r.va != 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<volatile uint32_t *>(base + off);
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    barrier();
}

bool waitMask(uintptr_t base, uint32_t off, uint32_t mask, uint32_t want, unsigned tries, unsigned delayUs) {
    for (unsigned i = 0; i < tries; ++i) {
        if ((rd32(base, off) & mask) == want) return true;
        IODelay(delayUs);
    }
    return (rd32(base, off) & mask) == want;
}

// ---------------------------------------------------------------------------
// Block A: WCD939x I2C SBU1/SBU2 DP AUX Switch (QUP1 SE3 @ 0x00a8c000, addr 0x0e)
// ---------------------------------------------------------------------------
uint32_t wcdIoRd(void *ctx, uint32_t reg) { return rd32(reinterpret_cast<uintptr_t>(ctx), reg); }
void wcdIoWr(void *ctx, uint32_t reg, uint32_t val) {
    if (reg == GENI_SE_IRQ_EN) val &= ~GENI_SE_M_IRQ_EN;
    wr32(reinterpret_cast<uintptr_t>(ctx), reg, val);
}

int wcdGeniPoll(GeniI2c &g) {
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        for (unsigned i = 0; i < 4000; ++i) {
            const int r = geni_i2c_poll(&g);
            if (r == GeniDone) return 0;
            if (r == GeniFailed) { ++gDp.wcdFail; return -1; }
            IODelay(10);
        }
        if (geni_i2c_timeout(&g) == GeniDone) return 0;
    }
    ++gDp.wcdFail;
    return -2;
}

bool wcdInitBus() {
    if (gDp.wcdReady) return true;
    gDp.wcdErr = 0;
    if (!mapRegion(kGccBase + 0x18000ULL, 0x1000, gDp.gcc18) ||
        !mapRegion(kGccBase + 0x23000ULL, 0x1000, gDp.gcc23) ||
        !mapRegion(kGccBase + 0x52000ULL, 0x1000, gDp.gccVote) ||
        !mapRegion(kTlmmBase + 44ULL * 0x1000ULL, 0x1000, gDp.tlmm44) ||
        !mapRegion(kTlmmBase + 45ULL * 0x1000ULL, 0x1000, gDp.tlmm45) ||
        !mapRegion(kQup1Se3Base, 0x4000, gDp.qupSe3)) {
        gDp.wcdErr = -12;
        return false;
    }

    // Match PadBacklight.cpp: check QUP1 common votes (0xf << 18) and wrapper halts first
    auto *voteReg = reinterpret_cast<volatile uint32_t *>(gDp.gccVote.va + (kGccVoteOff & 0xfffu));
    gDp.wcdVotes = *voteReg;
    if (gDp.wcdVotes == UINT32_MAX) { gDp.wcdErr = -19; return false; }

    const uint32_t needBits = kGccQup1Common | kGccQup1S3Bit;
    if ((gDp.wcdVotes & needBits) != needBits) {
        gDp.wcdVotes = padUpdateQupSerialVotes(voteReg, needBits, needBits);
        if (gDp.wcdVotes == UINT32_MAX) { gDp.wcdErr = -19; return false; }
    }

    // Check QUP1 common wrapper branches (CORE_2X, CORE, M_AHB, S_AHB) before touching SE3
    const unsigned commonOffs[4] = {0x154u, 0x144u, 0x13cu, 0x140u};
    for (unsigned i = 0; i < 4; ++i) {
        const uint32_t v = rd32(gDp.gcc23.va, commonOffs[i]);
        if (v == UINT32_MAX || ((v >> 31) && !(i >= 2 && (v & 2u)))) {
            gDp.wcdHalt = v;
            gDp.wcdErr = -20 - static_cast<int>(i);
            return false;
        }
    }

    // Wait for QUP1 SE3 branch (0x18284) to unhalt; DO NOT blindly write DFS-owned RCG!
    bool unhalted = false;
    for (unsigned i = 0; i < 100; ++i) {
        gDp.wcdHalt = rd32(gDp.gcc18.va, kGccQup1S3Halt & 0xfffu);
        if (!(gDp.wcdHalt & (1u << 31))) { unhalted = true; break; }
        IODelay(20);
    }
    if (!unhalted) {
        // Only touch RCG if DFS mode (offset +0x18 bit 0) is NOT enabled
        const uint32_t rcgOff = kGccQup1S3Rcg & 0xfffu;
        const uint32_t dfs = rd32(gDp.gcc18.va, rcgOff + 0x18u);
        if (!(dfs & 1u)) {
            wr32(gDp.gcc18.va, rcgOff + 4u, 0u);
            wr32(gDp.gcc18.va, rcgOff, rd32(gDp.gcc18.va, rcgOff) | 1u);
            waitMask(gDp.gcc18.va, rcgOff, 1u, 0u, 1000, 5);
            for (unsigned i = 0; i < 100; ++i) {
                gDp.wcdHalt = rd32(gDp.gcc18.va, kGccQup1S3Halt & 0xfffu);
                if (!(gDp.wcdHalt & (1u << 31))) { unhalted = true; break; }
                IODelay(20);
            }
        }
    }
    if (!unhalted) {
        gDp.wcdErr = -110;
        return false; // NEVER touch 0x00a8c000 while SE3 clock is halted!
    }

    // Ensure GPIO44/45 mux = 1 (qup1_se3_l0/l1) with pull-up
    const uint32_t p44 = rd32(gDp.tlmm44.va, 0);
    const uint32_t p45 = rd32(gDp.tlmm45.va, 0);
    if (((p44 >> 2) & 0xfu) != 1u) wr32(gDp.tlmm44.va, 0, (1u << 2) | 3u);
    if (((p45 >> 2) & 0xfu) != 1u) wr32(gDp.tlmm45.va, 0, (1u << 2) | 3u);

    const uintptr_t se = gDp.qupSe3.va;
    gDp.wcdFw  = rd32(se, GENI_FW_REVISION);
    gDp.wcdClk = rd32(se, GENI_CLK_CFG);
    gDp.wcdScl = rd32(se, GENI_SCL_COUNTERS);
    const uint32_t proto = (gDp.wcdFw >> 8) & 0xffu;
    if (proto != GENI_PROTO_I2C) {
        gDp.wcdErr = -95;
        return false;
    }

    // Never write GENI_FORCE_DEFAULT_REG; only initialize clk/scl if firmware left them zero
    wr32(se, GENI_SE_IRQ_EN, rd32(se, GENI_SE_IRQ_EN) & ~GENI_SE_M_IRQ_EN);
    if (!(gDp.wcdClk & 1u)) {
        wr32(se, GENI_CLK_CFG, kGeniClkCfg400k);
        gDp.wcdClk = rd32(se, GENI_CLK_CFG);
    }
    if (!gDp.wcdScl) {
        wr32(se, GENI_SCL_COUNTERS, kGeniScl400k);
        gDp.wcdScl = rd32(se, GENI_SCL_COUNTERS);
    }

    const GeniIo io = {wcdIoRd, wcdIoWr, reinterpret_cast<void *>(se)};
    uint32_t cfg = 0;
    if (geni_i2c_prepare(&gDp.wcdBus, &io, kWcdI2cAddr, &cfg) != 0) {
        gDp.wcdErr = -5;
        return false;
    }
    gDp.wcdReady = true;
    gDp.wcdCurPage = 0xff;
    return true;
}

bool wcdSelectPage(uint8_t page) {
    if (gDp.wcdCurPage == page) return true;
    if (geni_i2c_start_write(&gDp.wcdBus, 0x00u, page) != 0) { ++gDp.wcdFail; return false; }
    if (wcdGeniPoll(gDp.wcdBus) != 0) return false;
    gDp.wcdCurPage = page;
    return true;
}

bool wcdReadReg(uint16_t reg, uint8_t &val) {
    if (!wcdInitBus()) return false;
    if (!wcdSelectPage(static_cast<uint8_t>(reg >> 8))) return false;
    if (geni_i2c_start_read(&gDp.wcdBus, static_cast<uint8_t>(reg & 0xffu)) != 0) {
        ++gDp.wcdFail;
        return false;
    }
    if (wcdGeniPoll(gDp.wcdBus) != 0) return false;
    val = gDp.wcdBus.data;
    return true;
}

bool wcdWriteReg(uint16_t reg, uint8_t val) {
    if (!wcdInitBus()) return false;
    if (!wcdSelectPage(static_cast<uint8_t>(reg >> 8))) return false;
    if (geni_i2c_start_write(&gDp.wcdBus, static_cast<uint8_t>(reg & 0xffu), val) != 0) {
        ++gDp.wcdFail;
        return false;
    }
    return wcdGeniPoll(gDp.wcdBus) == 0;
}

bool wcdUpdateBits(uint16_t reg, uint8_t mask, uint8_t val) {
    uint8_t cur = 0;
    if (!wcdReadReg(reg, cur)) return false;
    const uint8_t next = static_cast<uint8_t>((cur & ~mask) | (val & mask));
    return wcdWriteReg(reg, next);
}

// Exact sequence from stock wcd_usbss_i2c.ko:
//   wcd_usbss_update_reg_init + wcd_usbss_pd_pu_enable +
//   wcd_usbss_standby_control_locked(0) + DP switch compliance (0x81/0x80) +
//   wcd_usbss_display_port_switch_update
// wcdOri: 1 = normal (CC1 -> SBU1=AUX_P, SBU2=AUX_N), 2 = reverse (CC2 -> swapped)
bool wcdSetDpAuxSwitch(uint8_t wcdOri) {
    if (!wcdInitBus()) return false;

    // 1. wcd_usbss_update_reg_init (charge pump, bias, CLSH)
    wcdUpdateBits(0x0413u, 0x03u, 0x01u);
    wcdUpdateBits(0x0020u, 0x09u, 0x09u);
    wcdUpdateBits(0x0027u, 0x24u, 0x24u);
    wcdUpdateBits(0x002bu, 0x24u, 0x24u);
    wcdUpdateBits(0x0415u, 0x80u, 0x00u);
    wcdUpdateBits(0x00a1u, 0xffu, 0xffu);

    // 2. wcd_usbss_pd_pu_enable (disable 2K pulldown on SBU1/SBU2, enable pull paths)
    wcdUpdateBits(0x0002u, 0x20u, 0x00u);
    wcdUpdateBits(0x002cu, 0x20u, 0x00u);
    wcdUpdateBits(0x001fu, 0x01u, 0x01u);
    wcdUpdateBits(0x0022u, 0x01u, 0x01u);
    wcdUpdateBits(0x0025u, 0x01u, 0x01u);
    wcdUpdateBits(0x0029u, 0x01u, 0x01u);

    // 3. wcd_usbss_standby_control_locked(0): exit STANDBY mode + 10ms settle
    wcdUpdateBits(0x0419u, 0x10u, 0x00u);
    IOSleep(12);

    // 4. Disable SBU switches (0x403 bits [6:5] = 0)
    if (!wcdUpdateBits(0x0403u, 0x60u, 0x00u)) return false;
    if (wcdOri == 0) {
        wcdReadReg(0x0403u, gDp.wcdR403);
        wcdReadReg(0x0404u, gDp.wcdR404);
        wcdReadReg(0x0407u, gDp.wcdR407);
        gDp.wcdLastOri = 0;
        return true;
    }

    // 5. Stock wcd_usbss_switch_update(ctype=1/2) DP compliance bias (0x81, 0x80)
    wcdUpdateBits(0x0081u, 0x07u, 0x01u);
    wcdUpdateBits(0x0080u, 0xe0u, 0xe0u);

    // 6. Select orientation in 0x404 bits [7:6]: 0x40 (ori=1) or 0x80 (ori=2)
    const uint8_t sel = (wcdOri == 1) ? 0x40u : 0x80u;
    if (!wcdUpdateBits(0x0404u, 0xc0u, sel)) return false;
    // 7. Re-enable SBU switches (0x403 bits [6:5] = 0x60)
    if (!wcdUpdateBits(0x0403u, 0x60u, 0x60u)) return false;
    IODelay(200);
    // 8. Verify status in 0x407 & 0xcc == 0x48 (ori=1) or 0x84 (ori=2)
    wcdReadReg(0x0403u, gDp.wcdR403);
    wcdReadReg(0x0404u, gDp.wcdR404);
    wcdReadReg(0x0407u, gDp.wcdR407);
    gDp.wcdLastOri = wcdOri;
    const uint8_t expect = (wcdOri == 1) ? 0x48u : 0x84u;
    return (gDp.wcdR407 & 0xccu) == expect;
}

// Switch WCD939x USB-SS I2C mux (0x0e on QUP1 SE3) between USB/normal mode and USB-C
// Analog Audio Accessory (AATC) mode per mainline drivers/usb/typec/mux/wcd939x-usbss.c.
bool wcdSetAudioAccessorySwitch(bool enable, bool reverse) {
    if (!wcdInitBus()) return false;
    // Exit standby before modifying switches
    wcdUpdateBits(0x0419u, 0x10u, 0x00u);
    IOSleep(10);
    // Disable all switches & clear selections
    if (!wcdUpdateBits(0x0403u, 0x7fu, 0x00u)) return false;
    wcdUpdateBits(0x0404u, 0xffu, 0x00u);
    wcdUpdateBits(0x0405u, 0x01u, 0x00u);
    wcdUpdateBits(0x0415u, 0x80u, 0x00u);
    wcdWriteReg(0x0433u, 0x01u); // AUDIO_FSM_START
    IODelay(100);
    if (!enable) {
        // Restore USB mode (mode=5), DNL=DN(1<<4), DPR=DP(1<<2), enable DNL+DPR (0x18)
        wcdUpdateBits(0x0419u, 0x07u, 0x05u);
        wcdUpdateBits(0x0404u, 0x3cu, 0x14u);
        wcdUpdateBits(0x0403u, 0x18u, 0x18u);
        wcdReadReg(0x0403u, gDp.wcdR403);
        wcdReadReg(0x0404u, gDp.wcdR404);
        wcdReadReg(0x0407u, gDp.wcdR407);
        return true;
    }
    // AATC mode (mode=2), DNL=L(0), DPR=R(0), orient MIC/SENSE/AGND
    wcdUpdateBits(0x0419u, 0x07u, 0x02u);
    if (reverse) {
        wcdUpdateBits(0x0404u, 0x03u, 0x01u); // MIC=MG2, SENSE=SBU1
        wcdUpdateBits(0x0405u, 0x01u, 0x00u); // AGND=MG1
    } else {
        wcdUpdateBits(0x0404u, 0x03u, 0x02u); // MIC=MG1, SENSE=SBU2
        wcdUpdateBits(0x0405u, 0x01u, 0x01u); // AGND=MG2
    }
    wcdUpdateBits(0x0403u, 0x07u, 0x07u); // SENSE + MIC + AGND
    wcdUpdateBits(0x0403u, 0x18u, 0x18u); // DNL + DPR (L/R analog audio)
    wcdWriteReg(0x0411u, 0x02u);          // DELAY_L_SW
    wcdWriteReg(0x040du, 0x02u);          // DELAY_R_SW
    wcdWriteReg(0x040eu, 0x01u);          // DELAY_MIC_SW
    wcdWriteReg(0x0433u, 0x01u);          // AUDIO_FSM_START
    IODelay(200);
    wcdReadReg(0x0403u, gDp.wcdR403);
    wcdReadReg(0x0404u, gDp.wcdR404);
    wcdReadReg(0x0407u, gDp.wcdR407);
    return true;
}

// ---------------------------------------------------------------------------
// Block B: DISPCC (0x0af00000) DPTX0 Clocks
// ---------------------------------------------------------------------------
void rationalBestApprox(uint64_t num, uint64_t den, uint64_t maxNum, uint64_t maxDen,
                        uint64_t *bestNum, uint64_t *bestDen) {
    uint64_t n0 = 0, d0 = 1, n1 = 1, d1 = 0;
    uint64_t n = num, d = den;
    while (d != 0) {
        const uint64_t a = n / d;
        const uint64_t r = n % d;
        const uint64_t n2 = n0 + a * n1;
        const uint64_t d2 = d0 + a * d1;
        if (n2 > maxNum || d2 > maxDen) {
            uint64_t k = 0;
            if (n1 && d1) {
                const uint64_t kn = (maxNum - n0) / n1;
                const uint64_t kd = (maxDen - d0) / d1;
                k = kn < kd ? kn : kd;
            }
            if (k > 0) {
                const uint64_t nc = n0 + k * n1;
                const uint64_t dc = d0 + k * d1;
                if (2 * k > a || (2 * k == a && d0 * num > n0 * den)) {
                    n1 = nc;
                    d1 = dc;
                }
            }
            break;
        }
        n0 = n1; d0 = d1;
        n1 = n2; d1 = d2;
        n = d; d = r;
    }
    *bestNum = n1 ? n1 : 1;
    *bestDen = d1 ? d1 : 1;
}

bool dispccBranchEnable(uint32_t cbcrOff, bool on) {
    uint32_t v = rd32(gDp.dispCc.va, cbcrOff);
    if (on) {
        v |= 1u;
        wr32(gDp.dispCc.va, cbcrOff, v);
        return waitMask(gDp.dispCc.va, cbcrOff, 1u << 31, 0u, 2000, 5);
    } else {
        v &= ~1u;
        wr32(gDp.dispCc.va, cbcrOff, v);
        return true;
    }
}

bool dispccUpdateRcg(uint32_t cmdOff) {
    wr32(gDp.dispCc.va, cmdOff, rd32(gDp.dispCc.va, cmdOff) | 1u);
    return waitMask(gDp.dispCc.va, cmdOff, 1u, 0u, 2000, 5);
}

bool dispccEnableAuxClk() {
    // Ensure MDSS GDSC is on (internal DSI already owns it, never turn it off)
    uint32_t gdsc = rd32(gDp.dispCc.va, kDispMdssGdsc);
    if (!(gdsc & (1u << 31))) {
        wr32(gDp.dispCc.va, kDispMdssGdsc, (gdsc & ~1u) | (1u << 11));
        waitMask(gDp.dispCc.va, kDispMdssGdsc, 1u << 31, 1u << 31, 2000, 50);
        gdsc = rd32(gDp.dispCc.va, kDispMdssGdsc);
    }
    gDp.dispGdsc = gdsc;
    if (!(gdsc & (1u << 31))) return false;
    // AUX RCG = BI_TCXO (src=0, div=0)
    wr32(gDp.dispCc.va, kDispAuxRcg + 4u, 0u);
    dispccUpdateRcg(kDispAuxRcg);
    const bool ok = dispccBranchEnable(kDispAuxCbcr, true);
    gDp.dispAuxCbcr = rd32(gDp.dispCc.va, kDispAuxCbcr);
    gDp.auxClkOn = ok;
    return ok;
}

bool dispccEnableLinkClks(uint32_t /*linkRateKhz*/) {
    // Parent 1 = P_DP0_PHY_PLL_LINK_CLK (disp_cc_parent_map_7)
    // Note: disp_cc_mdss_dptx0_link_div_clk_src (0x8188) is read-only on SM8650 (clk_regmap_div_ro_ops).
    wr32(gDp.dispCc.va, kDispLinkRcg + 4u, (1u << 8) | 0u);
    dispccUpdateRcg(kDispLinkRcg);
    const bool ok1 = dispccBranchEnable(kDispLinkCbcr, true);
    const bool ok2 = dispccBranchEnable(kDispLinkIntfCbcr, true);
    gDp.linkClkOn = ok1 && ok2;
    return gDp.linkClkOn;
}

void dispccDisableLinkClks() {
    if (gDp.pixelClkOn) {
        gDp.pixelClkOn = false;
        __asm__ volatile("dsb sy" ::: "memory");
        dispccBranchEnable(kDispPixel0Cbcr, false);
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 4u, 0u);
        dispccUpdateRcg(kDispPixel0Rcg);
    }
    if (gDp.linkClkOn) {
        gDp.linkClkOn = false;
        __asm__ volatile("dsb sy" ::: "memory");
        dispccBranchEnable(kDispLinkIntfCbcr, false);
        dispccBranchEnable(kDispLinkCbcr, false);
        wr32(gDp.dispCc.va, kDispLinkRcg + 4u, 0u);
        dispccUpdateRcg(kDispLinkRcg);
    }
}

bool dispccEnablePixelClk(uint32_t pclkKhz, uint32_t linkRateKhz, uint32_t *outM, uint32_t *outN) {
    // Parent 2 = P_DP0_PHY_PLL_VCO_DIV_CLK (disp_cc_parent_map_4)
    // vco_div_clk: RBR -> 810000 kHz, HBR/HBR2/HBR3 -> 1350000 kHz
    const uint32_t vcoDivKhz = (linkRateKhz == 162000u) ? 810000u : 1350000u;
    uint64_t m = 1, n = 1;
    rationalBestApprox(pclkKhz, vcoDivKhz, 0xffffu, 0xffffu, &m, &n);
    if (m > n) m = n;

    uint32_t cfg = (2u << 8) | 0u; // src=2 (vco_div_clk), hid_div=0 (/1)
    if (m != n) {
        cfg |= (2u << 12); // DUAL_EDGE MND mode
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 0x08u, static_cast<uint32_t>(m));
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 0x0cu, static_cast<uint32_t>((~(n - m)) & 0xffffu));
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 0x10u, static_cast<uint32_t>((~n) & 0xffffu));
    } else {
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 0x08u, 0u);
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 0x0cu, 0u);
        wr32(gDp.dispCc.va, kDispPixel0Rcg + 0x10u, 0u);
    }
    wr32(gDp.dispCc.va, kDispPixel0Rcg + 4u, cfg);
    dispccUpdateRcg(kDispPixel0Rcg);
    if (outM) *outM = static_cast<uint32_t>(m);
    if (outN) *outN = static_cast<uint32_t>(n);
    gDp.pixelClkOn = dispccBranchEnable(kDispPixel0Cbcr, true);
    return gDp.pixelClkOn;
}

// ---------------------------------------------------------------------------
// Block C: QMP v6 Combo DP PHY (0x088e8000..0x088eb000)
// ---------------------------------------------------------------------------
void phyWriteTbl(uintptr_t base, const RegPair *tbl, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        wr32(base, tbl[i].off, tbl[i].val);
    }
}

void phyEnsureComDpMode(bool fourLane, bool reverse) {
    if (&qcom_qmp_set_dp_mode) {
        qcom_qmp_set_dp_mode(true, fourLane, reverse);
    } else {
        const uintptr_t com = gDp.qmpPhy.va + kQmpComOff;
        wr32(com, kComPowerDown, rd32(com, kComPowerDown) | 1u);
        wr32(com, kComTypecCtrl, (1u << 1) | (reverse ? 1u : 0u));
        wr32(com, kComPhyModeCtrl, fourLane ? 2u : 3u);
        wr32(com, kComResetOvrd, rd32(com, kComResetOvrd) & (fourLane ? ~0x3u : ~0xfu));
        wr32(com, kComSwiCtrl, rd32(com, kComSwiCtrl) & ~0x3u);
        wr32(com, kComSwReset, rd32(com, kComSwReset) & ~1u);
    }
}

bool phyAuxInit(bool fourLane, bool reverse) {
    // Verify GCC USB3 PHY COM AUX clock (0x00139060) is unhalted BEFORE touching 0x088e8000!
    if (!mapRegion(kGccBase + 0x39000ULL, 0x1000, gDp.gcc39)) return false;
    gDp.usbComAux = rd32(gDp.gcc39.va, kGccUsbComAux & 0xfffu);
    if (gDp.usbComAux & (1u << 31)) {
        return false; // USB3 QMP PHY not powered/clocked yet; do not risk NOC hang
    }

    phyEnsureComDpMode(fourLane, reverse);

    // Pulse DP PHY soft reset in DP AHB controller (REG_DP_PHY_CTRL)
    wr32(gDp.dpAhb.va, kDpPhyCtrl, 0x5u); // SW_RESET | SW_RESET_PLL
    IODelay(1000);
    wr32(gDp.dpAhb.va, kDpPhyCtrl, 0x0u);

    const uintptr_t serdes = gDp.qmpPhy.va + kQmpDpSerdes;
    const uintptr_t dpPhy  = gDp.qmpPhy.va + kQmpDpPhy;

    // Exact stock dp_catalog_aux_setup_v420 sequence
    wr32(dpPhy, kDpPhyPdCtl, 0x67u);
    wr32(serdes, kComBiasEnClkBuf, 0x17u);

    // Program exact OPD2404 FDT aux-cfg0..9 settings
    phyWriteTbl(dpPhy, kFdtAuxCfg, sizeof(kFdtAuxCfg) / sizeof(kFdtAuxCfg[0]));
    wr32(dpPhy, kDpPhyAuxIntMask, 0x1fu);
    gDp.phyAuxReady = true;
    return true;
}

void phyCalibrateAux() {
    static const uint8_t kCfg1[] = {0x13, 0x23, 0x1d};
    gDp.auxCfgIdx = (gDp.auxCfgIdx + 1u) % 3u;
    wr32(gDp.qmpPhy.va + kQmpDpPhy, kDpPhyAuxCfg1, kCfg1[gDp.auxCfgIdx]);
}

bool phySetSwingPre(uint32_t linkRateKhz, uint8_t vLevel, uint8_t pLevel) {
    if (vLevel > 3) vLevel = 3;
    if (pLevel > 3) pLevel = 3;
    const bool high = (linkRateKhz > 270000u);
    uint8_t swing = high ? kFdtSwingHbr23[vLevel][pLevel] : kFdtSwingHbrRbr[vLevel][pLevel];
    uint8_t pre   = high ? kFdtPreHbr23[vLevel][pLevel]   : kFdtPreHbrRbr[vLevel][pLevel];
    if (swing == 0xff && pre == 0xff) return false;
    swing |= 0x20u; // MUX_EN
    pre   |= 0x20u; // MUX_EN
    const uintptr_t tx0 = gDp.qmpPhy.va + kQmpDpTx0;
    const uintptr_t tx1 = gDp.qmpPhy.va + kQmpDpTx1;
    wr32(tx0, kTxDrvLvl, swing);
    wr32(tx0, kTxEmpPost1Lvl, pre);
    wr32(tx1, kTxDrvLvl, swing);
    wr32(tx1, kTxEmpPost1Lvl, pre);
    return true;
}

// Phase 1 of QMP v6 DP PHY power-on (BEFORE enabling DISPCC link clocks):
// Programs SPARE0, SERDES PLL, TX lane init, PD_CTL, DP_PHY_MODE, VCO_DIV, and locks PLL.
bool phyPllEnable(uint32_t linkRateKhz, uint8_t lanes, bool reverse) {
    const uintptr_t serdes = gDp.qmpPhy.va + kQmpDpSerdes;
    const uintptr_t tx0    = gDp.qmpPhy.va + kQmpDpTx0;
    const uintptr_t tx1    = gDp.qmpPhy.va + kQmpDpTx1;
    const uintptr_t dpPhy  = gDp.qmpPhy.va + kQmpDpPhy;

    // 0. Stock dp_catalog_ctrl_phy_lane_cfg_v420 -> DP_PHY_SPARE0 (0xc8)
    wr32(dpPhy, kDpPhySpare0, ((reverse ? 0x20u : 0x10u) | (lanes & 0x0fu)));

    // 1. Configure DP PHY mode & lane power FIRST (exact msm_drm.ko dp_config_vco_rate_4nm order)
    wr32(dpPhy, kDpPhyCfg1, 0x0fu);
    uint32_t pdCtl = 0x01u | 0x04u | 0x20u | 0x40u; // PWRDN | AUX | PLL | CLAMP
    if (lanes == 4 || reverse)  pdCtl |= 0x08u;     // LANE_0_1
    if (lanes == 4 || !reverse) pdCtl |= 0x10u;     // LANE_2_3
    wr32(dpPhy, kDpPhyPdCtl, pdCtl);

    // 2. SERDES common + rate-specific PLL settings (4nm-v1.1)
    phyWriteTbl(serdes, kQmpV6DpSerdes, sizeof(kQmpV6DpSerdes) / sizeof(kQmpV6DpSerdes[0]));
    uint32_t vcoDiv = 1u;
    switch (linkRateKhz) {
        case 162000u:
            phyWriteTbl(serdes, kQmpV6DpSerdesRbr, sizeof(kQmpV6DpSerdesRbr) / sizeof(kQmpV6DpSerdesRbr[0]));
            vcoDiv = 1u;
            break;
        case 270000u:
            phyWriteTbl(serdes, kQmpV6DpSerdesHbr, sizeof(kQmpV6DpSerdesHbr) / sizeof(kQmpV6DpSerdesHbr[0]));
            vcoDiv = 1u;
            break;
        case 540000u:
            phyWriteTbl(serdes, kQmpV6DpSerdesHbr2, sizeof(kQmpV6DpSerdesHbr2) / sizeof(kQmpV6DpSerdesHbr2[0]));
            vcoDiv = 2u;
            break;
        case 810000u:
            phyWriteTbl(serdes, kQmpV6DpSerdesHbr3, sizeof(kQmpV6DpSerdesHbr3) / sizeof(kQmpV6DpSerdesHbr3[0]));
            vcoDiv = 0u;
            break;
        default:
            return false;
    }

    // 3. DP_PHY_VCO_DIV + DP_PHY_MODE + AUX_CFG + TX lane ctl + TX init + VCO_DIV (exact stock 4nm-v1.1 log)
    wr32(dpPhy, kDpPhyVcoDiv, vcoDiv);
    wr32(dpPhy, kDpPhyMode, reverse ? 0x4cu : 0x5cu);
    wr32(dpPhy, kDpPhyAuxCfg1, 0x13u);
    wr32(dpPhy, kDpPhyAuxCfg2, 0xa4u);
    wr32(dpPhy, kDpPhyTx01LaneCtl, 0x05u);
    phyWriteTbl(tx0, kQmpV6DpTx, sizeof(kQmpV6DpTx) / sizeof(kQmpV6DpTx[0]));
    wr32(dpPhy, kDpPhyTx23LaneCtl, 0x05u);
    phyWriteTbl(tx1, kQmpV6DpTx, sizeof(kQmpV6DpTx) / sizeof(kQmpV6DpTx[0]));
    wr32(dpPhy, kDpPhyVcoDiv, vcoDiv);

    // 4. Release PLL & PHY reset sequence (dp_pll_prepare in msm_drm.ko)
    wr32(dpPhy, kDpPhyCfg, 0x01u);
    wr32(dpPhy, kDpPhyCfg, 0x05u);
    wr32(dpPhy, kDpPhyCfg, 0x01u);
    wr32(dpPhy, kDpPhyCfg, 0x09u);
    wr32(serdes, kComResetsmCntrl, 0x20u);

    const bool cRdy = waitMask(serdes, kComCReadyStatus, 1u, 1u, 100, 200);
    const bool cmn0 = waitMask(serdes, kComCmnStatus, 1u, 1u, 100, 200);
    const bool cmn1 = waitMask(serdes, kComCmnStatus, 2u, 2u, 100, 200);
    gDp.phyCReady = rd32(serdes, kComCReadyStatus);
    gDp.phyCmn    = rd32(serdes, kComCmnStatus);
    if (!cRdy || !cmn0 || !cmn1) {
        gDp.phyStat = rd32(dpPhy, kDpPhyStatus);
        return false;
    }

    wr32(dpPhy, kDpPhyCfg, 0x19u);
    const bool phy0 = waitMask(dpPhy, kDpPhyStatus, 1u, 1u, 100, 200);
    const bool phy1 = waitMask(dpPhy, kDpPhyStatus, 2u, 2u, 100, 200);
    gDp.phyStat = rd32(dpPhy, kDpPhyStatus);
    if (!phy0 || !phy1) return false;

    gDp.phyPowered = true;
    return true;
}

// Phase 2 of QMP v6 DP PHY power-on (MUST run AFTER DISPCC link_clk is enabled!):
// Configures TX lane bias/High-Z, pulses DP_PHY_CFG 0x18->0x19 to sync link FIFO, and sets polarity/swing.
bool phyConfigureLanesPostClk(uint32_t linkRateKhz, uint8_t lanes, bool reverse) {
    const uintptr_t tx0   = gDp.qmpPhy.va + kQmpDpTx0;
    const uintptr_t tx1   = gDp.qmpPhy.va + kQmpDpTx1;
    const uintptr_t dpPhy = gDp.qmpPhy.va + kQmpDpPhy;

    uint32_t bias0, bias1, drvr0, drvr1;
    if (lanes == 1) {
        bias0 = reverse ? 0x3eu : 0x15u;
        bias1 = reverse ? 0x15u : 0x3eu;
        drvr0 = reverse ? 0x13u : 0x10u;
        drvr1 = reverse ? 0x10u : 0x13u;
    } else if (lanes == 2) {
        bias0 = reverse ? 0x3fu : 0x15u;
        bias1 = reverse ? 0x15u : 0x3fu;
        drvr0 = 0x10u;
        drvr1 = 0x10u;
    } else {
        bias0 = 0x3fu;
        bias1 = 0x3fu;
        drvr0 = 0x10u;
        drvr1 = 0x10u;
    }
    wr32(tx0, kTxHighzDrvrEn, drvr0);
    wr32(tx0, kTxTransBiasEn, bias0);
    wr32(tx1, kTxHighzDrvrEn, drvr1);
    wr32(tx1, kTxTransBiasEn, bias1);

    // Sync serializer to newly enabled DISPCC link_clk!
    wr32(dpPhy, kDpPhyCfg, 0x18u);
    IODelay(2000);
    wr32(dpPhy, kDpPhyCfg, 0x19u);
    const bool phy1b = waitMask(dpPhy, kDpPhyStatus, 2u, 2u, 100, 200);
    gDp.phyStat = rd32(dpPhy, kDpPhyStatus);
    if (!phy1b) return false;

    wr32(tx0, kTxPolInv, 0x0au);
    wr32(tx1, kTxPolInv, 0x0au);
    wr32(tx0, kTxDrvLvl, 0x2au);
    wr32(tx1, kTxDrvLvl, 0x2au);
    wr32(tx0, kTxEmpPost1Lvl, 0x20u);
    wr32(tx1, kTxEmpPost1Lvl, 0x20u);
    phySetSwingPre(linkRateKhz, 0, 0);
    return true;
}

void phyPowerOff(bool keepAux) {
    if (!gDp.qmpPhy.va) return;
    const uintptr_t dpPhy = gDp.qmpPhy.va + kQmpDpPhy;
    // Clear DP_PHY_CFG (reset PLL/serializer) before powering down rails (exact stock dp_pll_disable)
    wr32(dpPhy, kDpPhyCfg, 0x00u);
    IODelay(100);
    // keepAux=true keeps AUX + clamp alive (0x67) during link-rate retries!
    wr32(dpPhy, kDpPhyPdCtl, keepAux ? 0x67u : 0x02u);
    if (!keepAux) gDp.phyAuxReady = false;
    gDp.phyPowered = false;
}

// ---------------------------------------------------------------------------
// Block D: SM8650 DP AUX Controller (polled, IRQ masked -> zero MDSS SPI 83 conflict)
// ---------------------------------------------------------------------------
// Exact QMP v6 sequence from stock msm_drm.ko:dp_catalog_aux_clear_hw_int_v420
void dpAuxClearPhyIrq() {
    const uintptr_t dpPhy = gDp.qmpPhy.va + kQmpDpPhy;
    const uint32_t st = rd32(dpPhy, kDpPhyAuxIntStat);
    if (st) gDp.phyAuxIntStat = st;
    wr32(dpPhy, kDpPhyAuxIntClr, 0x1fu);
    wr32(dpPhy, kDpPhyAuxIntClr, 0x9fu);
    wr32(dpPhy, kDpPhyAuxIntClr, 0x00u);
}

void dpAuxReset() {
    const uintptr_t aux = gDp.dpAhb.va + kDpAuxOff;
    uint32_t ctrl = rd32(aux, kDpAuxCtrl);
    wr32(aux, kDpAuxCtrl, ctrl | 2u);
    IODelay(1000);
    wr32(aux, kDpAuxCtrl, ctrl & ~2u);
}

void dpAuxEnable() {
    // Keep ALL DP interrupt masks = 0 so MDSS SPI 83 never sees an unowned DP IRQ!
    wr32(gDp.dpAhb.va, kDpIntrStatus, 0u);
    wr32(gDp.dpAhb.va, kDpIntrStatus2, 0u);

    const uintptr_t aux = gDp.dpAhb.va + kDpAuxOff;
    wr32(aux, kDpHpdIntMask, 0u);
    // Match stock Android dp_catalog_hpd_config_hpd (HPD_EN=1, reftimer/event times, IRQ mask stays 0!)
    wr32(aux, 0x018u, 0x00010013u); // DP_HPD_REFTIMER
    wr32(aux, 0x01cu, 0x03e800fau); // DP_HPD_EVENT_TIME_0
    wr32(aux, 0x020u, 0x01f407d0u); // DP_HPD_EVENT_TIME_1
    wr32(aux, 0x000u, 0x00000001u); // DP_HPD_CTRL = DP_HPD_EN
    wr32(aux, kDpAuxTimeoutCnt, 0xffffu);
    wr32(aux, kDpAuxLimits, 0xffffu);
    dpAuxReset();
    wr32(aux, kDpAuxCtrl, rd32(aux, kDpAuxCtrl) | 1u);
}

// Returns bytes read/written (>=0) or negative error (-1=NACK, -2=DEFER, -3=TIMEOUT/ERR)
int dpAuxTransferOnce(bool native, bool isRead, uint32_t addr, uint8_t *buf, uint8_t size,
                      bool noSendAddr, bool noSendStop) {
    if (!size || size > 16) return -4;
    const uintptr_t ahb = gDp.dpAhb.va;
    const uintptr_t aux = ahb + kDpAuxOff;

    // Clear any stale AUX status bits (write ack bits with mask=0)
    const uint32_t stale = rd32(ahb, kDpIntrStatus) & kDpIntrAuxAll;
    if (stale) wr32(ahb, kDpIntrStatus, stale << 1);

    uint8_t hdr[4];
    hdr[0] = static_cast<uint8_t>(((addr >> 16) & 0x0fu) | (isRead ? 0x10u : 0x00u));
    hdr[1] = static_cast<uint8_t>((addr >> 8) & 0xffu);
    hdr[2] = static_cast<uint8_t>(addr & 0xffu);
    hdr[3] = static_cast<uint8_t>(size - 1u);

    const unsigned txLen = isRead ? 0u : static_cast<unsigned>(size);
    for (unsigned i = 0; i < txLen + 4u; ++i) {
        const uint8_t b = (i < 4u) ? hdr[i] : buf[i - 4u];
        uint32_t reg = (static_cast<uint32_t>(b) << 8) & 0x0000ff00u;
        if (i == 0) reg |= 0x80000000u; // INDEX_WRITE = 0
        wr32(aux, kDpAuxData, reg);
    }

    wr32(aux, kDpAuxTransCtrl, 0u);
    dpAuxClearPhyIrq();

    uint32_t tc = 0x200u; // GO
    if (!native) {
        tc |= 0x100u; // I2C
        if (noSendAddr) tc |= 0x400u;
        if (noSendStop) tc |= 0x800u;
    }
    wr32(aux, kDpAuxTransCtrl, tc);

    // Poll REG_DP_INTR_STATUS up to 50 ms
    uint32_t st = 0;
    for (unsigned i = 0; i < 2500; ++i) {
        st = rd32(ahb, kDpIntrStatus) & kDpIntrAuxAll;
        if (st) break;
        IODelay(20);
    }
    gDp.auxLastStat = st;
    if (st) wr32(ahb, kDpIntrStatus, st << 1); // ack without setting mask bits

    // Clear GO bit
    wr32(aux, kDpAuxTransCtrl, rd32(aux, kDpAuxTransCtrl) & ~0x200u);

    if (!st || (st & (kDpIntrTimeout | kDpIntrAuxErr | kDpIntrWrongAddr | kDpIntrWrongCnt))) {
        ++gDp.auxErr;
        dpAuxReset();
        return -3;
    }
    if (st & (kDpIntrNackDefer | kDpIntrI2cDefer)) {
        return -2;
    }
    if (st & kDpIntrI2cNack) {
        return -1;
    }
    if (!(st & kDpIntrAuxDone)) {
        ++gDp.auxErr;
        return -3;
    }

    if (isRead) {
        wr32(aux, kDpAuxData, 0x80000000u | 1u); // INDEX_WRITE | READ
        (void)rd32(aux, kDpAuxData);             // discard dummy first word
        for (unsigned i = 0; i < size; ++i) {
            const uint32_t d = rd32(aux, kDpAuxData);
            buf[i] = static_cast<uint8_t>((d >> 8) & 0xffu);
        }
    }
    ++gDp.auxOk;
    return static_cast<int>(size);
}

bool dpcdRead(uint32_t addr, uint8_t *buf, uint8_t size) {
    for (unsigned tries = 0; tries < 10; ++tries) {
        const int rc = dpAuxTransferOnce(true, true, addr, buf, size, false, false);
        if (rc == static_cast<int>(size)) return true;
        if (rc == -3 && (tries == 3 || tries == 6)) phyCalibrateAux();
        IODelay(rc == -2 ? 1000 : 2000);
    }
    return false;
}

bool dpcdWrite(uint32_t addr, const uint8_t *buf, uint8_t size) {
    uint8_t tmp[16];
    if (size > sizeof(tmp)) return false;
    memcpy(tmp, buf, size);
    for (unsigned tries = 0; tries < 10; ++tries) {
        const int rc = dpAuxTransferOnce(true, false, addr, tmp, size, false, false);
        if (rc == static_cast<int>(size)) return true;
        if (rc == -3 && (tries == 3 || tries == 6)) phyCalibrateAux();
        IODelay(rc == -2 ? 1000 : 2000);
    }
    return false;
}

bool dpcdWriteByte(uint32_t addr, uint8_t v) {
    return dpcdWrite(addr, &v, 1);
}

bool dpI2cWriteByte(uint8_t i2cAddr, uint8_t val, bool noStop) {
    for (unsigned tries = 0; tries < 8; ++tries) {
        uint8_t b = val;
        const int rc = dpAuxTransferOnce(false, false, i2cAddr, &b, 1, false, noStop);
        if (rc == 1) return true;
        IODelay(1500);
    }
    return false;
}

bool dpI2cReadChunk(uint8_t i2cAddr, uint8_t *dst, uint8_t len) {
    for (unsigned tries = 0; tries < 10; ++tries) {
        const int rc = dpAuxTransferOnce(false, true, i2cAddr, dst, len, false, false);
        if (rc == static_cast<int>(len)) return true;
        IODelay(1500);
    }
    return false;
}

bool dpReadEdidBlock(unsigned blockIdx, uint8_t out[128]) {
    const uint8_t seg = static_cast<uint8_t>(blockIdx / 2u);
    const uint8_t baseOff = static_cast<uint8_t>((blockIdx & 1u) * 128u);
    for (unsigned off = 0; off < 128u; off += 16u) {
        if (seg > 0) {
            dpI2cWriteByte(0x30u, seg, true);
        }
        if (!dpI2cWriteByte(0x50u, static_cast<uint8_t>(baseOff + off), true)) {
            return false;
        }
        if (!dpI2cReadChunk(0x50u, out + off, 16u)) {
            return false;
        }
    }
    uint8_t sum = 0;
    for (unsigned i = 0; i < 128u; ++i) sum = static_cast<uint8_t>(sum + out[i]);
    return sum == 0;
}

// ---------------------------------------------------------------------------
// EDID Parser (Base 128B + CEA-861 DTDs & Standard Modes)
// ---------------------------------------------------------------------------
void addModeUnique(const PadDpTiming &m) {
    if (!m.hActive || !m.vActive || !m.pixelClockKhz || m.hActive > 4096 || m.vActive > 2160) return;
    if (m.refreshHz < 24 || m.refreshHz > 165) return;
    for (unsigned i = 0; i < gDp.modeCount; ++i) {
        if (gDp.modes[i].hActive == m.hActive &&
            gDp.modes[i].vActive == m.vActive &&
            gDp.modes[i].refreshHz == m.refreshHz) {
            if (m.preferred) gDp.modes[i].preferred = 1;
            return;
        }
    }
    if (gDp.modeCount < kMaxModes) {
        gDp.modes[gDp.modeCount++] = m;
    }
}

void parseDtd(const uint8_t d[18], bool preferred) {
    const uint32_t pclk10k = static_cast<uint32_t>(d[0]) | (static_cast<uint32_t>(d[1]) << 8);
    if (!pclk10k) return;
    PadDpTiming m{};
    m.pixelClockKhz = pclk10k * 10u;
    m.hActive     = static_cast<uint16_t>(d[2] | ((d[4] & 0xf0u) << 4));
    m.hBlank      = static_cast<uint16_t>(d[3] | ((d[4] & 0x0fu) << 8));
    m.vActive     = static_cast<uint16_t>(d[5] | ((d[7] & 0xf0u) << 4));
    m.vBlank      = static_cast<uint16_t>(d[6] | ((d[7] & 0x0fu) << 8));
    m.hFrontPorch = static_cast<uint16_t>(d[8] | ((d[11] & 0xc0u) << 2));
    m.hSyncWidth  = static_cast<uint16_t>(d[9] | ((d[11] & 0x30u) << 4));
    m.vFrontPorch = static_cast<uint16_t>((d[10] >> 4) | ((d[11] & 0x0cu) << 2));
    m.vSyncWidth  = static_cast<uint16_t>((d[10] & 0x0fu) | ((d[11] & 0x03u) << 4));
    // Interlaced bit (d[17] bit 7) skipped
    if (d[17] & 0x80u) return;
    if ((d[17] & 0x18u) == 0x18u) { // Digital separate sync
        m.hSyncNeg = (d[17] & 0x02u) ? 0u : 1u;
        m.vSyncNeg = (d[17] & 0x04u) ? 0u : 1u;
    }
    const uint64_t hTot = static_cast<uint64_t>(m.hActive) + m.hBlank;
    const uint64_t vTot = static_cast<uint64_t>(m.vActive) + m.vBlank;
    if (!hTot || !vTot) return;
    m.refreshHz = static_cast<uint16_t>((static_cast<uint64_t>(m.pixelClockKhz) * 1000ULL + (hTot * vTot) / 2ULL) / (hTot * vTot));
    m.preferred = preferred ? 1u : 0u;
    addModeUnique(m);
}

void parseEdid(const uint8_t *edid, unsigned len) {
    gDp.modeCount = 0;
    bzero(gDp.mfgId, sizeof(gDp.mfgId));
    bzero(gDp.monName, sizeof(gDp.monName));
    gDp.productId = 0;
    gDp.widthCm = 0;
    gDp.heightCm = 0;
    gDp.audioBasic = false;
    gDp.audioEdidSupported = false;
    gDp.audioLpcm48k = false;
    gDp.audioSadCount = 0;
    gDp.audioMaxCh = 0;
    if (len < 128) return;

    // Header check
    static const uint8_t kHdr[8] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
    if (memcmp(edid, kHdr, 8) != 0) return;

    const uint16_t mfg = static_cast<uint16_t>((edid[8] << 8) | edid[9]);
    gDp.mfgId[0] = static_cast<char>('@' + ((mfg >> 10) & 0x1f));
    gDp.mfgId[1] = static_cast<char>('@' + ((mfg >> 5) & 0x1f));
    gDp.mfgId[2] = static_cast<char>('@' + (mfg & 0x1f));
    gDp.mfgId[3] = 0;
    gDp.productId = static_cast<uint16_t>(edid[10] | (edid[11] << 8));
    gDp.widthCm  = edid[21];
    gDp.heightCm = edid[22];

    // Base block 4 x 18-byte descriptors
    for (unsigned i = 0; i < 4; ++i) {
        const uint8_t *d = edid + 54 + i * 18;
        if (d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == 0xfcu) {
            unsigned p = 0;
            for (unsigned j = 5; j < 18 && p + 1 < sizeof(gDp.monName); ++j) {
                const char c = static_cast<char>(d[j]);
                if (c == '\n' || c == '\r' || c == 0) break;
                gDp.monName[p++] = c;
            }
            while (p > 0 && gDp.monName[p - 1] == ' ') --p;
            gDp.monName[p] = 0;
        } else if (d[0] != 0 || d[1] != 0) {
            parseDtd(d, i == 0);
        }
    }

    // CEA-861 extension blocks (tag 0x02) -> parse audio data blocks + extra DTDs
    for (unsigned blk = 1; blk * 128u < len; ++blk) {
        const uint8_t *x = edid + blk * 128u;
        if (x[0] == 0x02u && x[2] >= 4u && x[2] <= 127u) {
            if (x[3] & 0x40u) {
                gDp.audioBasic = true;
                gDp.audioEdidSupported = true;
                if (gDp.audioMaxCh < 2u) gDp.audioMaxCh = 2u;
                gDp.audioLpcm48k = true;
            }
            unsigned pos = 4u;
            const unsigned dtdOff = x[2];
            while (pos < dtdOff) {
                const uint8_t hdr = x[pos++];
                const uint8_t tag = (hdr >> 5) & 0x07u;
                const uint8_t blen = hdr & 0x1fu;
                if (pos + blen > dtdOff) break;
                if (tag == 1u) { // CEA-861 Audio Data Block (3-byte SADs)
                    for (unsigned s = 0; s + 3u <= blen; s += 3u) {
                        const uint8_t b0 = x[pos + s];
                        const uint8_t b1 = x[pos + s + 1u];
                        const uint8_t fmt = (b0 >> 3) & 0x0fu;
                        const uint8_t ch = static_cast<uint8_t>((b0 & 0x07u) + 1u);
                        ++gDp.audioSadCount;
                        if (fmt == 1u) { // LPCM
                            gDp.audioEdidSupported = true;
                            if (ch > gDp.audioMaxCh) gDp.audioMaxCh = ch;
                            if (b1 & 0x04u) gDp.audioLpcm48k = true; // 48 kHz bit
                        }
                    }
                }
                pos += blen;
            }
            for (unsigned off = x[2]; off + 18u <= 127u; off += 18u) {
                if (x[off] == 0 && x[off + 1] == 0) break;
                parseDtd(x + off, false);
            }
        }
    }

    // Add standard fallback 1080p60 / 720p60 if EDID had no valid DTDs
    if (gDp.modeCount == 0) {
        PadDpTiming fhd{148500, 1920, 280, 88, 44, 1080, 45, 4, 5, 60, 0, 0, 1};
        addModeUnique(fhd);
    }
}

bool readFullEdid() {
    bzero(gDp.edid, sizeof(gDp.edid));
    gDp.edidLen = 0;
    if (!dpReadEdidBlock(0, gDp.edid)) return false;
    gDp.edidLen = 128;
    unsigned ext = gDp.edid[126];
    if (ext > 3) ext = 3;
    for (unsigned b = 1; b <= ext; ++b) {
        if (!dpReadEdidBlock(b, gDp.edid + b * 128u)) break;
        gDp.edidLen = (b + 1u) * 128u;
    }
    parseEdid(gDp.edid, gDp.edidLen);
    return true;
}

// ---------------------------------------------------------------------------
// Block E: DP Link Training (CR + EQ) + Mainlink Timing / TU / MVID / TPG
// ---------------------------------------------------------------------------
uint8_t linkRateToBwCode(uint32_t rateKhz) {
    switch (rateKhz) {
        case 162000u: return 0x06u;
        case 270000u: return 0x0au;
        case 540000u: return 0x14u;
        case 810000u: return 0x1eu;
        default:      return 0x0au;
    }
}

uint32_t bwCodeToLinkRate(uint8_t code) {
    if (code >= 0x1eu) return 810000u;
    if (code >= 0x14u) return 540000u;
    if (code >= 0x0au) return 270000u;
    return 162000u;
}

void dpCtrlSwReset() {
    const uintptr_t ahb = gDp.dpAhb.va;
    const uint32_t v = rd32(ahb, kDpSwReset);
    wr32(ahb, kDpSwReset, v | 1u);
    IODelay(1000);
    wr32(ahb, kDpSwReset, v & ~1u);
}

bool dpCtrlMainlinkEnable() {
    const uintptr_t lnk = gDp.dpLink.va;
    // Exact stock msm_drm.ko dp_catalog_ctrl_mainlink_ctrl(true):
    // preserve FB_BOUNDARY_SEL (bit 25) and keep flush mode bits [24:23] = 0!
    uint32_t ctrl = rd32(lnk, kDpMainlinkCtrl);
    ctrl &= ~(1u | 2u | (1u << 8) | (3u << 23));
    ctrl |= (1u << 25); // FB_BOUNDARY_SEL
    wr32(lnk, kDpMainlinkCtrl, ctrl);
    wr32(lnk, kDpMainlinkCtrl, ctrl | 2u);
    wr32(lnk, kDpMainlinkCtrl, ctrl);
    wr32(lnk, kDpMainlinkCtrl, ctrl | 1u);
    return true;
}

void dpCtrlMainlinkDisable() {
    const uintptr_t lnk = gDp.dpLink.va;
    wr32(lnk, kDpStateCtrl, 1u << 8); // PUSH_IDLE
    IODelay(2000);
    wr32(lnk, kDpMainlinkCtrl, rd32(lnk, kDpMainlinkCtrl) & ~1u);
    // Exact stock dp_ctrl_off: clear DP_STATE_CTRL = 0 while link_clk is STILL running!
    wr32(lnk, kDpStateCtrl, 0u);
    wr32(lnk, kDpSrcCrcCtrl, 0u);
    wr32(lnk, kDpMisrCtrl, 0u);
}

void dpCtrlConfigLink(uint8_t lanes) {
    const uintptr_t lnk = gDp.dpLink.va;
    // Default logical->physical lane mapping {0, 1, 2, 3}
    wr32(lnk, kDpLaneMapping, 0xe4u);
    // CRITICAL: Keep HBR2_COMPLIANCE_SCRAMBLER_RESET at hardware default 0x2000!
    // Writing 0x00010000 (BIT(16) = DP_HBR2_ERM_PATTERN) hijacks mainlink into compliance mode (READY=0x400)!
    wr32(lnk, kDpHbr2ScramReset, 0x00002000u);
    // Disable DSC compression (P0 DSC DTO is written in dpProgramStream once pixelClkOn)
    wr32(lnk, kDpCompModeCtrl, 0u);

    uint32_t cfg = (2u << 13); // LSCLK_DIV = 1/4 LCLK
    cfg |= (static_cast<uint32_t>(lanes - 1u) << 4);
    if (gDp.dpcd[2] & 0x80u) cfg |= (1u << 6); // ENHANCED_FRAMING
    cfg |= (1u << 2);  // progressive video
    cfg |= (1u << 1);  // STATIC_DYNAMIC_CN (static MVID)
    cfg |= (1u << 0);  // SYNC_ASYNC_CLK (sync clock)
    cfg |= (1u << 8);  // BPC = 1 (8 bpc = 24 bpp)
    wr32(lnk, kDpConfigCtrl, cfg);

    // MISC0: sync clock (bit 0) + 8bpc (1 << 5) + legacy RGB (0 << 1)
    wr32(lnk, kDpMisc1Misc0, 0x01u | (1u << 5));
}

bool dpCtrlSetPatternBit(unsigned pat) {
    const uintptr_t lnk = gDp.dpLink.va;
    wr32(lnk, kDpStateCtrl, 0u);
    if (pat >= 1 && pat <= 4) {
        const uint32_t stateBit = 1u << (pat - 1u);
        const uint32_t readyBit = 1u << (pat + 2u); // bit 3=TP1, 4=TP2, 5=TP3, 6=TP4
        wr32(lnk, kDpStateCtrl, stateBit);
        return waitMask(lnk, kDpMainlinkReady, readyBit, readyBit, 100, 100);
    }
    return true;
}

bool dpCtrlWriteLaneSwing(uint32_t rateKhz, uint8_t lanes, uint8_t v, uint8_t p) {
    phySetSwingPre(rateKhz, v, p);
    uint8_t byte = static_cast<uint8_t>((v & 3u) | ((p & 3u) << 3));
    if (v >= 3) byte |= (1u << 2); // MAX_SWING_REACHED
    if (p >= 3) byte |= (1u << 5); // MAX_PRE_EMPHASIS_REACHED
    uint8_t buf[4] = {byte, byte, byte, byte};
    return dpcdWrite(0x0103u, buf, lanes); // DP_TRAINING_LANE0_SET..3
}

bool dpCheckCr(const uint8_t st[6], uint8_t lanes) {
    for (uint8_t i = 0; i < lanes; ++i) {
        const uint8_t s = (st[i / 2] >> ((i & 1) * 4)) & 0x0fu;
        if (!(s & 0x01u)) return false; // CR_DONE
    }
    return true;
}

bool dpCheckEq(const uint8_t st[6], uint8_t lanes) {
    if (!(st[2] & 0x01u)) return false; // INTERLANE_ALIGN_DONE
    for (uint8_t i = 0; i < lanes; ++i) {
        const uint8_t s = (st[i / 2] >> ((i & 1) * 4)) & 0x0fu;
        if ((s & 0x07u) != 0x07u) return false; // CR_DONE | EQ_DONE | SYMBOL_LOCKED
    }
    return true;
}

void dpAdjustLevels(const uint8_t st[6], uint8_t lanes, uint8_t &v, uint8_t &p) {
    uint8_t maxV = 0, maxP = 0;
    for (uint8_t i = 0; i < lanes; ++i) {
        const uint8_t req = (st[4 + i / 2] >> ((i & 1) * 4)) & 0x0fu;
        const uint8_t rv = req & 0x03u;
        const uint8_t rp = (req >> 2) & 0x03u;
        if (rv > maxV) maxV = rv;
        if (rp > maxP) maxP = rp;
    }
    // Clamp to valid table entries (v+p <= 3 for DP spec)
    if (maxV + maxP > 3) maxP = static_cast<uint8_t>(3 - maxV);
    v = maxV;
    p = maxP;
}

bool dpTrainAt(uint32_t rateKhz, uint8_t lanes, bool reverse) {
    gDp.trained = false;
    gDp.crOk = false;
    gDp.eqOk = false;

    // Tear down any previous link clocks cleanly before reconfiguring PHY PLL (keep AUX alive!)
    if (gDp.linkClkOn) dpCtrlMainlinkDisable();
    dispccDisableLinkClks();
    if (gDp.phyPowered) phyPowerOff(true);
    IODelay(1000);

    // Wake sink (DP_SET_POWER = D0)
    dpcdWriteByte(0x0600u, 0x01u);
    IODelay(2000);

    // 1. Power on QMP DP PHY PLL at requested link rate & lane count
    if (!phyPllEnable(rateKhz, lanes, reverse)) {
        IOLog("pad-dp: phyPllEnable failed rate=%u lanes=%u cRdy=%#x cmn=%#x st=%#x\n",
              rateKhz, lanes, gDp.phyCReady, gDp.phyCmn, gDp.phyStat);
        return false;
    }

    // 2. Enable DISPCC link_clk and link_intf_clk FIRST!
    if (!dispccEnableLinkClks(rateKhz)) {
        IOLog("pad-dp: dispccEnableLinkClks failed rate=%u\n", rateKhz);
        return false;
    }

    // 3. Configure TX lane bias/High-Z + DP_PHY_CFG 0x18->0x19 sync AFTER link_clk is running!
    if (!phyConfigureLanesPostClk(rateKhz, lanes, reverse)) {
        IOLog("pad-dp: phyConfigureLanesPostClk failed rate=%u st=%#x\n", rateKhz, gDp.phyStat);
        return false;
    }

    // Exact stock msm_drm.ko dp_ctrl_configure_source_link_params(true) -> dp_ctrl_setup_main_link() order:
    // lane_mapping -> config_ctrl -> mainlink_levels -> mainlink_ctrl(true) -> dp_catalog_ctrl_reset (WITH link_clk ON!)
    dpCtrlConfigLink(lanes);
    const uint32_t safeLevel = (lanes >= 4u) ? 5u : ((lanes == 2u) ? 8u : 14u);
    wr32(gDp.dpLink.va, kDpMainlinkLevels, (rd32(gDp.dpLink.va, kDpMainlinkLevels) & 0xfe0u) | safeLevel);
    dpCtrlMainlinkEnable();
    dpCtrlSwReset();
    // Safety net: if SW_RESET cleared MAINLINK_CTRL or AUX_CTRL on this revision, re-apply cleanly
    if (!(rd32(gDp.dpLink.va, kDpMainlinkCtrl) & 1u)) {
        dpCtrlConfigLink(lanes);
        wr32(gDp.dpLink.va, kDpMainlinkLevels, (rd32(gDp.dpLink.va, kDpMainlinkLevels) & 0xfe0u) | safeLevel);
        dpCtrlMainlinkEnable();
    }
    if (!(rd32(gDp.dpAhb.va + kDpAuxOff, kDpAuxCtrl) & 1u)) {
        dpAuxEnable();
    }

    // Program DPCD LINK_BW_SET (0x100) and LANE_COUNT_SET (0x101)
    uint8_t linkCfg[2];
    linkCfg[0] = linkRateToBwCode(rateKhz);
    linkCfg[1] = static_cast<uint8_t>(lanes | ((gDp.dpcd[2] & 0x80u) ? 0x80u : 0x00u));
    if (!dpcdWrite(0x0100u, linkCfg, 2)) return false;

    // DOWNSPREAD_CTRL (0x107) + MAIN_LINK_CHANNEL_CODING_SET (0x108 = ANSI 8b/10b) as individual writes
    dpcdWriteByte(0x0107u, 0x00u);
    dpcdWriteByte(0x0108u, 0x01u);

    // --- Phase 1: Clock Recovery (TPS1) ---
    uint8_t v = 0, p = 0;
    dpCtrlSetPatternBit(1);
    dpcdWriteByte(0x0102u, 0x21u); // TPS1 | SCRAMBLING_DISABLE
    dpCtrlWriteLaneSwing(rateKhz, lanes, v, p);

    uint8_t st[6] = {};
    bool crOk = false;
    uint8_t sameCount = 0;
    for (unsigned tries = 0; tries < 10; ++tries) {
        IODelay(1000);
        if (!dpcdRead(0x0202u, st, 6)) break;
        memcpy(gDp.linkStatus, st, 6);
        if (dpCheckCr(st, lanes)) {
            crOk = true;
            break;
        }
        const uint8_t prevV = v, prevP = p;
        dpAdjustLevels(st, lanes, v, p);
        if (v == prevV && p == prevP) {
            if (++sameCount >= 5) break;
        } else {
            sameCount = 0;
        }
        dpCtrlWriteLaneSwing(rateKhz, lanes, v, p);
    }
    gDp.crOk = crOk;
    gDp.trainV = v;
    gDp.trainP = p;
    if (!crOk) {
        dpcdWriteByte(0x0102u, 0x00u);
        wr32(gDp.dpLink.va, kDpStateCtrl, 0u);
        return false;
    }

    // --- Phase 2: Channel Equalization (TPS2 / TPS3 / TPS4, exact dp_ctrl.c) ---
    unsigned pat = 2;
    uint8_t dpcdPat = 0x22u; // TPS2 | SCRAMBLING_DISABLE
    if (gDp.dpcd[3] & 0x80u) {
        pat = 4;
        dpcdPat = 0x07u; // TPS4 (scrambler enabled per DP 1.4)
    } else if (gDp.dpcd[2] & 0x40u) {
        pat = 3;
        dpcdPat = 0x23u; // TPS3 | SCRAMBLING_DISABLE
    }
    dpCtrlSetPatternBit(pat);
    dpcdWriteByte(0x0102u, dpcdPat);
    dpCtrlWriteLaneSwing(rateKhz, lanes, v, p);

    // AUX RD interval from DPCD 0x000e
    const uint32_t rdIntervalUs = (gDp.dpcd[14] & 0x7fu) ? static_cast<uint32_t>(gDp.dpcd[14] & 0x7fu) * 4000u : 4000u;
    bool eqOk = false;
    for (unsigned tries = 0; tries < 6; ++tries) {
        IODelay(rdIntervalUs);
        if (!dpcdRead(0x0202u, st, 6)) break;
        memcpy(gDp.linkStatus, st, 6);
        if (!dpCheckCr(st, lanes)) break;
        if (dpCheckEq(st, lanes)) {
            eqOk = true;
            break;
        }
        dpAdjustLevels(st, lanes, v, p);
        dpCtrlWriteLaneSwing(rateKhz, lanes, v, p);
    }

    // Clear training pattern -> normal operation
    dpcdWriteByte(0x0102u, 0x00u);
    wr32(gDp.dpLink.va, kDpStateCtrl, 0u);
    IODelay(1000);

    gDp.eqOk = eqOk;
    gDp.trainV = v;
    gDp.trainP = p;
    if (eqOk) {
        gDp.trained = true;
        gDp.linkRateKhz = rateKhz;
        gDp.linkLanes = lanes;
    }
    return eqOk;
}

void dpProgramStream(const PadDpTiming &m, bool enableTpg, bool sendVideo = true) {
    const uintptr_t lnk = gDp.dpLink.va;
    const uintptr_t p0  = gDp.dpP0.va;

    // 1. Pixel clock via DISPCC MND from DP0 PHY VCO_DIV_CLK (SM8650 widebus=1 -> pclk / 2!)
    uint32_t pixM = 1, pixN = 1;
    if (!dispccEnablePixelClk(m.pixelClockKhz / 2u, gDp.linkRateKhz, &pixM, &pixN)) {
        return;
    }
    gDp.pixelM = pixM;
    gDp.pixelN = pixN;
    wr32(p0, kDpP0DscDto, 0u);

    // 1b. Re-apply lane mapping, CONFIGURATION_CTRL, MISC1_MISC0 with pixel0_clk active (exact dp_panel_hw_cfg)
    dpCtrlConfigLink(gDp.linkLanes);

    // 2. MVID / NVID (exact stock SM8650 dp_catalog_panel_config_msa_v420: nvid=0x8000, mvid=pclk*0x8000/lclk)
    //    Uses FULL pixel clock (e.g. 148500 kHz), NOT widebus-halved pixel0_clk!
    const uint32_t nvid = 0x8000u;
    const uint32_t mvid = gDp.linkRateKhz
        ? static_cast<uint32_t>((static_cast<uint64_t>(m.pixelClockKhz) * nvid + (gDp.linkRateKhz / 2u)) / gDp.linkRateKhz)
        : 0x4666u;
    gDp.mvid = mvid;
    gDp.nvid = nvid;
    wr32(lnk, kDpSwMvid, mvid);
    wr32(lnk, kDpSwNvid, nvid);

    // 3. MSA timing registers (DP LINK)
    const uint32_t hTotal = static_cast<uint32_t>(m.hActive) + m.hBlank;
    const uint32_t vTotal = static_cast<uint32_t>(m.vActive) + m.vBlank;
    const uint32_t hBackPorch = (m.hBlank > m.hFrontPorch + m.hSyncWidth)
        ? (static_cast<uint32_t>(m.hBlank) - m.hFrontPorch - m.hSyncWidth) : 16u;
    const uint32_t vBackPorch = (m.vBlank > m.vFrontPorch + m.vSyncWidth)
        ? (static_cast<uint32_t>(m.vBlank) - m.vFrontPorch - m.vSyncWidth) : 4u;
    const uint32_t hStart = m.hSyncWidth + hBackPorch;
    const uint32_t vStart = m.vSyncWidth + vBackPorch;

    wr32(lnk, kDpTotalHorVer, (vTotal << 16) | hTotal);
    wr32(lnk, kDpStartHorVer, (vStart << 16) | hStart);
    wr32(lnk, kDpHsyncVsyncPol,
         (static_cast<uint32_t>(m.vSyncNeg & 1u) << 31) |
         (static_cast<uint32_t>(m.vSyncWidth) << 16) |
         (static_cast<uint32_t>(m.hSyncNeg & 1u) << 15) |
         static_cast<uint32_t>(m.hSyncWidth));
    wr32(lnk, kDpActiveHorVer, (static_cast<uint32_t>(m.vActive) << 16) | m.hActive);

    // 4. Transfer Unit (exact Qualcomm _dp_panel_calc_tu: DP_TU = 64 (0x40), NOT tu - 1!)
    //    Compute exact upper/lower valid boundary + moderation counts for TU=64!
    const uint32_t tuSize = 64u;
    const uint64_t pclkBytes = static_cast<uint64_t>(m.pixelClockKhz) * 3ULL;
    const uint64_t linkBytes = static_cast<uint64_t>(gDp.linkRateKhz) * static_cast<uint64_t>(gDp.linkLanes);
    uint32_t validUpper = 32u;
    uint32_t vb2 = 0u;
    if (linkBytes) {
        const uint64_t num = static_cast<uint64_t>(tuSize) * pclkBytes;
        const uint32_t fl = static_cast<uint32_t>(num / linkBytes);
        const uint64_t rem = num % linkBytes;
        if (rem == 0ULL) {
            validUpper = fl ? fl : 1u;
            vb2 = 0u;
        } else {
            validUpper = (fl + 1u <= tuSize) ? (fl + 1u) : tuSize;
            const uint32_t validLower = fl ? fl : 1u;
            // Find best (uCnt, lCnt) in 1..15 approximating frac = rem / linkBytes = uCnt / (uCnt + lCnt)
            uint32_t bestU = 1u, bestL = 1u;
            uint64_t bestErr = ~0ULL;
            for (uint32_t u = 1u; u <= 15u; ++u) {
                for (uint32_t l = 1u; l <= 15u; ++l) {
                    const uint64_t lhs = static_cast<uint64_t>(u) * linkBytes;
                    const uint64_t rhs = static_cast<uint64_t>(u + l) * rem;
                    const uint64_t diff = (lhs >= rhs) ? (lhs - rhs) : (rhs - lhs);
                    const uint64_t err = diff / (u + l);
                    if (err < bestErr) {
                        bestErr = err;
                        bestU = u;
                        bestL = l;
                        if (diff == 0ULL) break;
                    }
                }
            }
            vb2 = 1u | (validLower << 1) | (bestU << 16) | (bestL << 20);
        }
    }
    // DP 1.4 / Qualcomm TU delay_start: must exceed (tuSize - validUpper) + FIFO sync margin
    // so the first TU of every active line never underflows the DP mainlink pixel FIFO
    // (critical at HBR2 540 MHz and lower-pclk modes like 720p60 where ratio < 0.5!).
    uint32_t delayStart = (tuSize > validUpper ? (tuSize - validUpper) : 0u) + 8u;
    if (delayStart < 16u) delayStart = 16u;
    const uint64_t hBlankLink = (static_cast<uint64_t>(m.hBlank) * gDp.linkRateKhz) / (m.pixelClockKhz ? m.pixelClockKhz : 1u);
    if (hBlankLink > 8u && delayStart > hBlankLink - 4u) {
        delayStart = static_cast<uint32_t>(hBlankLink - 4u);
    }
    wr32(lnk, kDpValidBoundary, (delayStart << 16) | validUpper);
    wr32(lnk, kDpTu, tuSize - 1u); // DP_TU [5:0] = tu_size_minus1 (0x3f for TU=64!)
    wr32(lnk, kDpValidBoundary2, vb2);

    // 5. Stock SM8650 msm_drm.ko dp_catalog_panel_config_ctrl + dp_catalog_panel_timing_cfg (widebus=1!):
    //    - P0 + 0x88 = (MAINLINK_CTRL >> 8) & 1
    //    - P0 + 0x10 |= 0x100 (route pixel stream from DPU INTF_0 into DP mainlink)
    //    - P0 + 0x14 |= BIT(4) (DP_INTF_CONFIG_DATABUS_WIDEN = 1 for SM8650 widebus 2px/clk!)
    wr32(p0, kDpP0StreamCfg, (rd32(lnk, kDpMainlinkCtrl) >> 8) & 1u);
    wr32(p0, kDpP0IntfConfig, rd32(p0, kDpP0IntfConfig) | (1u << 4));

    // 6. Optional internal TPG (Checkered pattern directly from DP P0 -> HDMI monitor, widebus=1!)
    if (enableTpg) {
        const uint32_t tpgHAct = m.hActive / 2u; // widebus=1 halves active pixel count in P0 TPG
        const uint32_t tpgHTot = tpgHAct + hBackPorch + m.hSyncWidth + m.hFrontPorch;
        const uint32_t hsyncStartX = hStart;
        const uint32_t hsyncEndX   = tpgHTot - m.hFrontPorch - 1u;
        const uint32_t dispVStart  = vStart * tpgHTot + hStart;
        const uint32_t dispVEnd    = (vStart + m.vActive) * tpgHTot - m.hFrontPorch - 1u;

        wr32(p0, kDpP0IntfHsyncCtl, (tpgHTot << 16) | m.hSyncWidth);
        wr32(p0, kDpP0IntfVsyncPerF0, vTotal * tpgHTot);
        wr32(p0, kDpP0IntfVsyncPwF0, m.vSyncWidth * tpgHTot);
        wr32(p0, kDpP0IntfVsyncPerF1, 0u);
        wr32(p0, kDpP0IntfVsyncPwF1, 0u);
        wr32(p0, kDpP0DispHctl, (hsyncEndX << 16) | hsyncStartX);
        wr32(p0, kDpP0ActiveHctl, 0u);
        wr32(p0, kDpP0DispVStartF0, dispVStart);
        wr32(p0, kDpP0DispVEndF0, dispVEnd);
        wr32(p0, kDpP0DispVStartF1, 0u);
        wr32(p0, kDpP0DispVEndF1, 0u);
        wr32(p0, kDpP0ActiveVStartF0, 0u);
        wr32(p0, kDpP0ActiveVEndF0, 0u);
        wr32(p0, kDpP0ActiveVStartF1, 0u);
        wr32(p0, kDpP0ActiveVEndF1, 0u);
        wr32(p0, kDpP0PolarityCtl, 0u);

        wr32(p0, kDpP0TpgMainCtrl, 0x100u); // CHECKERED_RECT_PATTERN
        wr32(p0, kDpP0TpgVideoCfg, 0x05u);  // 8BIT | RGB
        wr32(p0, kDpP0BistEnable, 1u);
        wr32(p0, kDpP0TimingEngEn, rd32(p0, kDpP0TimingEngEn) | 0x101u);
        gDp.tpgEnabled = true;
    } else {
        wr32(p0, kDpP0TpgMainCtrl, 0u);
        wr32(p0, kDpP0BistEnable, 0u);
        // Clear bit 0 (BIST/TPG timing engine), KEEP/SET bit 8 (0x100 = P0 DPU pixel path enable)!
        wr32(p0, kDpP0TimingEngEn, (rd32(p0, kDpP0TimingEngEn) & ~1u) | 0x100u);
        gDp.tpgEnabled = false;
    }

    // 7. Stock SM8650 msm_drm.ko NEVER sets FLUSH_MODE=3 (3<<23); keep DP_MAINLINK_CTRL = 0x2000001!
    const uint32_t safeLevel = (gDp.linkLanes >= 4u) ? 5u : ((gDp.linkLanes == 2u) ? 8u : 14u);
    wr32(lnk, kDpMainlinkLevels, (rd32(lnk, kDpMainlinkLevels) & 0xfe0u) | safeLevel);
    uint32_t ml = rd32(lnk, kDpMainlinkCtrl);
    ml &= ~(3u << 23);
    wr32(lnk, kDpMainlinkCtrl, ml | 1u | (1u << 25));

    // Enable DP PHY + DP LINK MISR + DP Source Frame RGB CRC (exact stock Android dump: 0x15c=0x101!)
    if (gDp.qmpPhy.va) {
        const uintptr_t dpPhy = gDp.qmpPhy.va + kQmpDpPhy;
        wr32(dpPhy, 0xc0u, 3u);
        wr32(dpPhy, 0xc0u, 1u);
    }
    wr32(lnk, kDpMisrCtrl, 0x501u);
    wr32(lnk, kDpSrcCrcCtrl, 0x101u);

    if (sendVideo) {
        wr32(lnk, kDpStateCtrl, 0u);
        IODelay(200);
        wr32(lnk, kDpStateCtrl, 0x80u); // SEND_VIDEO (clean 0 -> 0x80 transition!)
        gDp.mainlinkReady = waitMask(lnk, kDpMainlinkReady, 1u, 1u, 100, 500);
        gDp.mainlinkReadyRaw = rd32(lnk, kDpMainlinkReady);
    }
    gDp.activeMode = m;
    gDp.activeModeValid = true;
}

// Forward declarations for Block G helpers
bool ensureMapped();
bool pickBestModeForBudget(uint8_t maxLanes, uint32_t maxRateKhz, PadDpTiming *out);
uint32_t chooseLinkRateForMode(const PadDpTiming &m, uint8_t lanes, uint32_t maxRateKhz);
void dpBringUpLocked(bool enableTpg);

// ---------------------------------------------------------------------------
// Block G: SM8650 DPU 10.0 External Scanout Pipeline
//   CTL_1 (0x17000) + DMA4/5 (0x2d000/0x2f000) + LM_4/5 (0x49000/0x4a000) +
//   PP_4/5 (0x6e000/0x6f000) + MERGE_3D_2 (0x51000) + INTF_0 (0x35000)
//   100% disjoint from internal DSI (CTL_0/VIG0..3/DMA0..3/LM0..3/PP0..3/INTF1..2)
// ---------------------------------------------------------------------------
bool dpDpuEnsureMapped() {
    return mapRegion(kMdssBase, 0x80000, gDp.mdss);
}

void dpDpuProgramSspp(uint32_t dmaBase, uint32_t sx, uint32_t sw, uint32_t sh,
                      uint32_t iova, uint32_t stride, bool solidBlack) {
    const uintptr_t m = gDp.mdss.va;
    // Copy ABL-tuned SM8650 QoS/LUT/CDP/CLK defaults from VIG0
    const uint32_t fetchCfg  = rd32(m, kDpuVig0 + 0x048u);
    const uint32_t dangerLut = rd32(m, kDpuVig0 + 0x060u);
    const uint32_t safeLut   = rd32(m, kDpuVig0 + 0x064u);
    const uint32_t qosCtrl   = rd32(m, kDpuVig0 + 0x06cu);
    const uint32_t creq0     = rd32(m, kDpuVig0 + 0x074u);
    const uint32_t creq1     = rd32(m, kDpuVig0 + 0x078u);
    const uint32_t cdpCntl   = rd32(m, kDpuVig0 + 0x134u);
    const uint32_t clkCtrl   = rd32(m, kDpuVig0 + 0x330u);

    const uint32_t sz = (sh << 16) | sw;
    wr32(m, dmaBase + 0x000u, sz);            // SRC_SIZE
    wr32(m, dmaBase + 0x008u, sx);            // SRC_XY (sy=0, sx=sx)
    wr32(m, dmaBase + 0x00cu, sz);            // OUT_SIZE
    wr32(m, dmaBase + 0x010u, 0u);            // OUT_XY
    wr32(m, dmaBase + 0x014u, iova);          // SRC0_ADDR
    wr32(m, dmaBase + 0x024u, stride);        // SRC_YSTRIDE0
    wr32(m, dmaBase + 0x030u, 0x000237ffu);   // SRC_FORMAT: BGRX/BGRA8888 (exact LIVE_DMA0)
    wr32(m, dmaBase + 0x034u, 0x03020001u);   // SRC_UNPACK_PATTERN: BGRA
    wr32(m, dmaBase + 0x038u, solidBlack ? 0x80400000u : 0x80000000u); // SRC_OP_MODE
    wr32(m, dmaBase + 0x044u, 0u);            // SRC_CONSTANT_COLOR (black)
    wr32(m, dmaBase + 0x048u, fetchCfg);
    wr32(m, dmaBase + 0x060u, dangerLut);
    wr32(m, dmaBase + 0x064u, safeLut);
    wr32(m, dmaBase + 0x06cu, qosCtrl);
    wr32(m, dmaBase + 0x074u, creq0);
    wr32(m, dmaBase + 0x078u, creq1);
    wr32(m, dmaBase + 0x0b4u, 0u);
    wr32(m, dmaBase + 0x134u, cdpCntl);
    wr32(m, dmaBase + 0x170u, 0u);
    wr32(m, dmaBase + 0x200u, 0u); // FP16 off
    wr32(m, dmaBase + 0x700u, 0u); // UCSC off
    wr32(m, dmaBase + 0x330u, clkCtrl);
    opd2404_dpu_setup_pipe_qos(dmaBase == kDpuDma4 ? 8u : 9u, false, false, true, true);
}

void dpDpuStopLocked() {
    if (&opd2404_ext_vblank_enable) opd2404_ext_vblank_enable(false);
    if (!gDp.dpuActive || !gDp.mdss.va) {
        if (gDp.dpuActive) (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_DP, false);
        gDp.dpuActive = false;
        opd2404_dpu_rm_release_dp();
        return;
    }
    const uintptr_t m = gDp.mdss.va;
    wr32(m, kDpuIntf0 + 0x000u, 0u); // INTF_TIMING_ENGINE_EN = 0
    IODelay(20000);
    wr32(m, kDpuCtl1 + 0x010u, 0u);  // CTL_LAYER(LM_4)
    wr32(m, kDpuCtl1 + 0x024u, 0u);  // CTL_LAYER(LM_5)
    wr32(m, kDpuCtl1 + 0x0c8u, 0u);  // CTL_LAYER_EXT4(LM_4)
    wr32(m, kDpuCtl1 + 0x0ccu, 0u);  // CTL_LAYER_EXT4(LM_5)
    wr32(m, kDpuCtl1 + 0x0fcu, 0u);  // CTL_FETCH_PIPE_ACTIVE
    wr32(m, kDpuCtl1 + 0x0e4u, 0u);  // CTL_MERGE_3D_ACTIVE
    wr32(m, kDpuCtl1 + 0x0f4u, 0u);  // CTL_INTF_ACTIVE
    wr32(m, kDpuCtl1 + 0x134u, 0u);  // CTL_INTF_MASTER
    wr32(m, kDpuCtl1 + 0x110u, 1u);  // CTL_INTF_FLUSH (INTF_0)
    wr32(m, kDpuCtl1 + 0x018u, (1u << 17) | (1u << 31)); // CTL_FLUSH
    wr32(m, kDpuDma4 + 0x200u, 0u);
    wr32(m, kDpuDma4 + 0x700u, 0u);
    if (gDp.dpuDual) {
        wr32(m, kDpuDma5 + 0x200u, 0u);
        wr32(m, kDpuDma5 + 0x700u, 0u);
    }
    wr32(m, kDpuIntf0 + 0x25cu, 0xf000fu); // unbind INTF_MUX
    gDp.dpuActive = false;
    gDp.dpuDual = false;
    (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_DP, false);
    opd2404_dpu_rm_release_dp();
}

bool dpDpuStartLocked(const PadDpTiming &mode, uint32_t iova, uint32_t stride, bool solidBlack) {
    if (!ensureMapped() || !dpDpuEnsureMapped()) return false;
    if (!gDp.trained) return false;

    // A stream that was running is cut here, or was stopped right before a mode change.
    const bool cut = gDp.dpuActive || gDp.dpuRestarting;
    // Stop previous DPU INTF_0 session cleanly before reprogramming timing
    if (gDp.dpuActive) dpDpuStopLocked();

    // Pause active DP video stream cleanly before switching pixel0_clk / MSA / TU (mode switch safe!)
    if (gDp.linkClkOn && gDp.dpLink.va) {
        wr32(gDp.dpLink.va, kDpStateCtrl, 1u << 8); // PUSH_IDLE
        IODelay(2000);
        wr32(gDp.dpLink.va, kDpStateCtrl, 0u);
    }

    // Retrain the link after a stream cut (docks/HDMI bridges lose lock with lanes=0/0 on mode changes
    // per UniXNU-sheng PR #288) or when the requested mode requires a higher link rate.
    const uint32_t prevRate = gDp.linkRateKhz;
    const uint8_t prevLanes = gDp.linkLanes;
    uint32_t targetRate = prevRate;
    const uint64_t curCapKhz = (static_cast<uint64_t>(prevRate) * prevLanes * 1000ULL) / 3150ULL;
    if (mode.pixelClockKhz > curCapKhz) {
        const uint32_t dpcdMaxRate = bwCodeToLinkRate(gDp.dpcd[1]);
        const uint32_t needRate = chooseLinkRateForMode(mode, prevLanes, dpcdMaxRate);
        if (needRate > prevRate && needRate <= dpcdMaxRate) {
            targetRate = needRate;
        }
    }
    if (cut || targetRate != prevRate) {
        const bool reverse = (gDp.altOri == 1);
        if (!dpTrainAt(targetRate, prevLanes, reverse)) {
            if (targetRate != prevRate) (void)dpTrainAt(prevRate, prevLanes, reverse);
            return false;
        }
    }

    // Program DP pixel clock + MSA + TU + P0 (TPG off, defer SEND_VIDEO until INTF_0 is streaming!)
    dpProgramStream(mode, false, false);
    if (!gDp.pixelClkOn) return false;
    (void)opd2404_dpu_power_ref(OPD2404_DPU_CLIENT_DP, true);
    // Reclaim DMA4/5 from internal CTL0 RM borrow before programming CTL1.
    (void)opd2404_dpu_rm_acquire_dp();

    const uintptr_t m = gDp.mdss.va;
    const uint32_t w = mode.hActive;
    const uint32_t h = mode.vActive;
    const bool dual = (w > 2560u);
    const uint32_t sliceW = dual ? (w / 2u) : w;

    // 1. Disable INTF_0 timing engine while reconfiguring
    wr32(m, kDpuIntf0 + 0x000u, 0u);

    // 2. Program DMA4 (and DMA5 if dual-LM > 2560px)
    dpDpuProgramSspp(kDpuDma4, 0u, sliceW, h, iova, stride, solidBlack);
    if (dual) {
        dpDpuProgramSspp(kDpuDma5, sliceW, w - sliceW, h, iova, stride, solidBlack);
    }

    // 3. Program LM_4 (and LM_5 if dual-LM) with opaque Stage-0 blend
    wr32(m, kDpuLm4 + 0x000u, 0u);                      // LM_OP_MODE
    wr32(m, kDpuLm4 + 0x004u, (h << 16) | sliceW);      // LM_OUT_SIZE
    wr32(m, kDpuLm4 + 0x008u, 0u);                      // BORDER_COLOR_0
    wr32(m, kDpuLm4 + 0x010u, 0u);                      // BORDER_COLOR_1
    wr32(m, kDpuLm4 + 0x024u, 0x00ff0000u);             // BLEND0_CONST_ALPHA (fg=0xff, bg=0)
    wr32(m, kDpuLm4 + 0x020u, 0x00000400u);             // BLEND0_OP (opaque FG replace)
    if (dual) {
        wr32(m, kDpuLm5 + 0x000u, 1u << 31);            // right half of split LM pair
        wr32(m, kDpuLm5 + 0x004u, (h << 16) | (w - sliceW));
        wr32(m, kDpuLm5 + 0x008u, 0u);
        wr32(m, kDpuLm5 + 0x010u, 0u);
        wr32(m, kDpuLm5 + 0x024u, 0x00ff0000u);
        wr32(m, kDpuLm5 + 0x020u, 0x00000400u);
    }

    // 4. Program PP_4/5 & MERGE_3D_2 (PP_DITHER is at +0xe0, stock qcom,sde-dither-off)
    wr32(m, kDpuPp4 + 0x0e0u, 0u);                      // PP_DITHER_EN = 0
    if (dual) wr32(m, kDpuPp5 + 0x0e0u, 0u);
    // The mux at +0 selects the source. H_ROW_INT is mode 2 encoded
    // as ENABLE | ((mode-1)<<1) at +4, as on the two clone mergers.
    wr32(m, kDpuMerge3d2 + 0x004u, dual ? 3u : 0u);

    // 5. Program INTF_0 (EXACT stock Android SM8650 widebus=1 golden register values!)
    //    Stock Android @ 1920x1080@60Hz:
    //      0x004=0x00800000, 0x008=0x044c0016 (hTot=1100, hSw=22), 0x00c=0x0012e1fc,
    //      0x014=0x0000157c, 0x01c=0x0000c1e8, 0x024=0x0012e1fb, 0x02c=0x0000c1e8,
    //      0x034=0x0012e287, 0x03c=0x044b008c, 0x040=0x044b008c, 0x060=0x01000011,
    //      0x064=0x044b008c, 0x090=0x00002100, 0x25c=0x000f0004!
    const uint32_t hAct = w / 2u;
    const uint32_t hFp  = mode.hFrontPorch / 2u;
    const uint32_t hSw  = mode.hSyncWidth / 2u;
    const uint32_t hBlankHalf = mode.hBlank / 2u;
    const uint32_t hBp  = (hBlankHalf > hFp + hSw) ? (hBlankHalf - hFp - hSw) : 8u;
    const uint32_t hTotal = hAct + hFp + hSw + hBp;
    const uint32_t vTotal = static_cast<uint32_t>(mode.vActive) + mode.vBlank;
    const uint32_t vBackPorch = (mode.vBlank > mode.vFrontPorch + mode.vSyncWidth)
        ? (static_cast<uint32_t>(mode.vBlank) - mode.vFrontPorch - mode.vSyncWidth) : 4u;

    const uint32_t hsyncStartX = hSw + hBp;
    const uint32_t hsyncEndX   = hsyncStartX + hAct - 1u;
    const uint32_t dispVStart  = (mode.vSyncWidth + vBackPorch) * hTotal + hsyncStartX;
    const uint32_t dispVEnd    = (vTotal - mode.vFrontPorch) * hTotal - hFp - 1u;
    const uint32_t actVStart   = dispVStart;
    const uint32_t actVEnd     = actVStart + h * hTotal - 1u;
    const uint32_t dispHctl    = (hsyncEndX << 16) | hsyncStartX;
    const uint32_t polCtl      = ((mode.vSyncNeg & 1u) << 1) | (mode.hSyncNeg & 1u);

    wr32(m, kDpuIntf0 + 0x25cu, 0x000f0004u);                 // INTF_MUX = PINGPONG_4 (exact stock!)
    wr32(m, kDpuIntf0 + 0x008u, (hTotal << 16) | hSw);        // INTF_HSYNC_CTL
    wr32(m, kDpuIntf0 + 0x00cu, vTotal * hTotal);             // INTF_VSYNC_PERIOD_F0
    wr32(m, kDpuIntf0 + 0x014u, mode.vSyncWidth * hTotal);    // INTF_VSYNC_PULSE_WIDTH_F0
    wr32(m, kDpuIntf0 + 0x03cu, dispHctl);                    // INTF_DISPLAY_HCTL
    wr32(m, kDpuIntf0 + 0x01cu, dispVStart);                  // INTF_DISPLAY_V_START_F0
    wr32(m, kDpuIntf0 + 0x024u, dispVEnd);                    // INTF_DISPLAY_V_END_F0
    wr32(m, kDpuIntf0 + 0x040u, dispHctl);                    // INTF_ACTIVE_HCTL
    wr32(m, kDpuIntf0 + 0x02cu, actVStart);                   // INTF_ACTIVE_V_START_F0
    wr32(m, kDpuIntf0 + 0x034u, actVEnd);                     // INTF_ACTIVE_V_END_F0
    wr32(m, kDpuIntf0 + 0x044u, 0u);                          // INTF_BORDER_COLOR
    wr32(m, kDpuIntf0 + 0x048u, 0u);                          // INTF_UNDERFLOW_COLOR
    wr32(m, kDpuIntf0 + 0x04cu, 0u);                          // INTF_HSYNC_SKEW
    wr32(m, kDpuIntf0 + 0x050u, polCtl);                      // INTF_POLARITY_CTL
    wr32(m, kDpuIntf0 + 0x0a8u, 3u);                          // INTF_FRAME_LINE_COUNT_EN
    wr32(m, kDpuIntf0 + 0x004u, (1u << 23) | (1u << 29) | (1u << 30)); // INTF_CONFIG (exact stock 0x00800000!)
    wr32(m, kDpuIntf0 + 0x090u, 0x2100u);                     // INTF_PANEL_FORMAT (exact stock!)
    wr32(m, kDpuIntf0 + 0x060u, 0x01000011u);                 // INTF_CONFIG2 (BIT24 | DATA_HCTL_EN | DATABUS_WIDEN!)
    wr32(m, kDpuIntf0 + 0x064u, dispHctl);                    // INTF_DISPLAY_DATA_HCTL
    wr32(m, kDpuIntf0 + 0x068u, 0u);                          // INTF_ACTIVE_DATA_HCTL

    // 6. Program CTL_1 active path & initial flush (SM8650 DPU 10.0 ACTIVE_CTL = 0xf0000000!)
    wr32(m, kDpuCtl1 + 0x014u, 0xf0000000u);                  // CTL_TOP (CTL_ACTIVE_CTL video mode, exact sde_hw_ctl_intf_cfg_v1)
    wr32(m, kDpuCtl1 + 0x0e8u, 0u);                           // CTL_DSC_ACTIVE
    wr32(m, kDpuCtl1 + 0x0ecu, 0u);                           // CTL_WB_ACTIVE
    wr32(m, kDpuCtl1 + 0x0f0u, 0u);                           // CTL_CWB_ACTIVE
    wr32(m, kDpuCtl1 + 0x0e4u, dual ? (1u << 2) : 0u);        // CTL_MERGE_3D_ACTIVE (MERGE_3D_2)
    wr32(m, kDpuCtl1 + 0x0f4u, 1u);                           // CTL_INTF_ACTIVE (INTF_0)
    wr32(m, kDpuCtl1 + 0x134u, 1u);                           // CTL_INTF_MASTER (INTF_0)
    wr32(m, kDpuCtl1 + 0x0fcu, dual ? ((1u << 4) | (1u << 5)) : (1u << 4)); // FETCH_PIPE_ACTIVE (DMA4[/5])

    wr32(m, kDpuCtl1 + 0x010u, 1u << 24);                     // CTL_LAYER(LM_4) = BORDER_OUT
    wr32(m, kDpuCtl1 + 0x0c8u, 2u);                           // CTL_LAYER_EXT4(LM_4): DMA4 @ SDE_STAGE_0 (2 -> BLEND0!)
    wr32(m, kDpuCtl1 + 0x024u, dual ? (1u << 24) : 0u);       // CTL_LAYER(LM_5)
    wr32(m, kDpuCtl1 + 0x0ccu, dual ? (2u << 4) : 0u);        // CTL_LAYER_EXT4(LM_5): DMA5 @ SDE_STAGE_0 (2 -> BLEND0!)

    wr32(m, kDpuCtl1 + 0x100u, dual ? (1u << 2) : 0u);        // CTL_MERGE_3D_FLUSH
    wr32(m, kDpuCtl1 + 0x110u, 1u);                           // CTL_INTF_FLUSH (INTF_0)
    wr32(m, kDpuCtl1 + 0x128u, 1u);                           // CTL_PERIPH_FLUSH (INTF_0 -> DP0)
    uint32_t flush = (1u << 13) | (1u << 10) | (1u << 31) | (1u << 30) | (1u << 17);
    if (dual) flush |= (1u << 14) | (1u << 20) | (1u << 23);
    wr32(m, kDpuCtl1 + 0x018u, flush);                        // CTL_FLUSH
    wr32(m, kDpuCtl1 + 0x01cu, 1u);                           // CTL_START (exact sde_hw_ctl_trigger_start!)

    // 7. Enable INTF_0 timing engine & VSync IRQ!
    wr32(m, kDpuIntf0 + 0x000u, 1u);                          // INTF_TIMING_ENGINE_EN = 1
    if (&opd2404_ext_vblank_enable) opd2404_ext_vblank_enable(true);

    // Wait briefly for INTF_0 to begin streaming pixels into DP P0, then cleanly assert SEND_VIDEO (0 -> 0x80)!
    IODelay(2000);
    wr32(gDp.dpLink.va, kDpStateCtrl, 0u);
    IODelay(200);
    wr32(gDp.dpLink.va, kDpStateCtrl, 0x80u);
    gDp.mainlinkReady = waitMask(gDp.dpLink.va, kDpMainlinkReady, 1u, 1u, 200, 500);
    gDp.mainlinkReadyRaw = rd32(gDp.dpLink.va, kDpMainlinkReady);

    gDp.dpuActive = true;
    gDp.dpuDual = dual;
    gDp.dpuWidth = w;
    gDp.dpuHeight = h;
    gDp.dpuIova = iova;
    gDp.dpuStride = stride;
    return true;
}

bool dpDpuFlipLocked(uint32_t iova, uint32_t stride, uint32_t width, uint32_t height, bool solidBlack,
                     uint32_t fourcc = 0u, uint8_t transfer = 0u,
                     bool ubwc = false, uint32_t pixelOffset = 0u, uint32_t flagPitch = 0u,
                     uint8_t dstTransfer = 0u, uint8_t flip = 0u) {
    if (!gDp.dpuActive || !gDp.mdss.va) return false;
    const uintptr_t m = gDp.mdss.va;
    const uint32_t w = width ? width : gDp.dpuWidth;
    const uint32_t h = height ? height : gDp.dpuHeight;
    const bool dual = gDp.dpuDual;
    const uint32_t sliceW = dual ? (w / 2u) : w;

    pad_dpu::PixelFormat pf{0x000237ffu, 0x03020001u, 4u, false, false, false};
    if (!ubwc && fourcc && fourcc != 0x42475241u && fourcc != 0x26424741u)
        (void)pad_dpu::decodePixelFormat(fourcc, 0u, 0x000237ffu, 0x03020001u, pf);
    const auto tr = static_cast<pad_dpu::Transfer>(transfer);
    const auto dstTr = static_cast<pad_dpu::Transfer>(dstTransfer);
    const uint32_t fp16 = (!ubwc && pf.isFp16) ? pad_dpu::fp16OpMode(tr, dstTr) : 0u;
    const uint32_t ucsc = (!ubwc && !pf.isFp16) ? pad_dpu::ucscOpMode(tr, dstTr) : 0u;
    const uint32_t fetchCfg = ubwc ? (0x87u | (3u << 18)) : (rd32(m, kDpuVig0 + 0x048u) & ~(3u << 18));
    const uint32_t flipBits = solidBlack ? 0u : (((flip & 1u) ? (1u << 13) : 0u) | ((flip & 2u) ? (1u << 14) : 0u));
    const bool hFlip = !solidBlack && ((flip & 1u) != 0u);

    auto prog = [&](uint32_t d, unsigned pipeIdx, uint32_t sx, uint32_t sw) {
        wr32(m, d + 0x000u, (h << 16) | sw);
        wr32(m, d + 0x008u, sx);
        wr32(m, d + 0x00cu, (h << 16) | sw);
        if (ubwc && !solidBlack) {
            wr32(m, d + 0x014u, iova + pixelOffset);
            wr32(m, d + 0x01cu, iova);
            wr32(m, d + 0x024u, stride);
            wr32(m, d + 0x028u, flagPitch);
            wr32(m, d + 0x030u, 0x000237ffu | (2u << 30));
            wr32(m, d + 0x034u, 0x03010002u);
            wr32(m, d + 0x038u, 0x80000001u | flipBits);
            wr32(m, d + 0x044u, 0x40000000u);
        } else {
            wr32(m, d + 0x014u, iova);
            wr32(m, d + 0x01cu, 0u);
            wr32(m, d + 0x024u, stride);
            wr32(m, d + 0x028u, 0u);
            wr32(m, d + 0x030u, pf.srcFormat);
            wr32(m, d + 0x034u, pf.unpackPattern);
            wr32(m, d + 0x038u, solidBlack ? 0x80400000u : (0x80000000u | flipBits));
            wr32(m, d + 0x044u, 0u);
        }
        wr32(m, d + 0x048u, fetchCfg);
        wr32(m, d + 0x200u, fp16);
        wr32(m, d + 0x700u, ucsc);
        opd2404_dpu_setup_pipe_qos(pipeIdx, ubwc && !solidBlack, false, true, true);
    };
    prog(kDpuDma4, 8u, (dual && hFlip) ? (w - sliceW) : 0u, sliceW);
    uint32_t flush = (1u << 13) | (1u << 10) | (1u << 17);
    if (dual) {
        prog(kDpuDma5, 9u, hFlip ? 0u : sliceW, w - sliceW);
        flush |= (1u << 14) | (1u << 20);
    }
    wr32(m, kDpuCtl1 + 0x018u, flush);
    gDp.dpuIova = iova;
    gDp.dpuStride = stride;
    ++gDp.dpuFlips;
    return true;
}

bool dpDpuStartTestBarsLocked() {
    // Never steal SMMU slot 8 while PadExternalDisplay is registered & owning slots 8..11!
    if (gDp.hotplugCb != nullptr) return false;
    if (!gDp.trained) {
        dpBringUpLocked(false);
        if (!gDp.trained) return false;
    }
    if (!&native_ufs_dpu_map || !&native_ufs_dpu_state || !(native_ufs_dpu_state >> 31)) {
        return false;
    }
    PadDpTiming mode = gDp.activeModeValid ? gDp.activeMode : PadDpTiming{};
    if (!gDp.activeModeValid) pickBestModeForBudget(gDp.linkLanes, gDp.linkRateKhz, &mode);

    const uint32_t w = mode.hActive;
    const uint32_t h = mode.vActive;
    const uint32_t stride = (w * 4u + 63u) & ~63u;
    const uint32_t bytes = (stride * h + 16383u) & ~16383u;
    if (bytes > (32u << 20)) return false;

    if (!gDp.testBuf || gDp.testW != w || gDp.testH != h) {
        gDp.testBuf = OSSharedPtr<IOBufferMemoryDescriptor>(
            IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
                static_cast<IOOptionBits>(kIODirectionInOut), bytes, 16384), OSNoRetain);
        if (!gDp.testBuf) return false;

        uint32_t *px = static_cast<uint32_t *>(gDp.testBuf->getBytesNoCopy());
        if (!px) return false;

        // Draw crisp 8-column SMPTE color bars (BGRA8888) + 4px white frame border
        static const uint32_t kBars[8] = {
            0xffebebeb, 0xff00ebeb, 0xffebeb00, 0xff00eb00,
            0xffeb00eb, 0xff0000eb, 0xffeb0000, 0xff101010,
        };
        const uint32_t wordsPerRow = stride / 4u;
        for (uint32_t y = 0; y < h; ++y) {
            uint32_t *row = px + y * wordsPerRow;
            const bool borderY = (y < 4u || y >= h - 4u);
            for (uint32_t x = 0; x < w; ++x) {
                if (borderY || x < 4u || x >= w - 4u) {
                    row[x] = 0xffffffffu;
                } else {
                    row[x] = kBars[(x * 8u) / w];
                }
            }
        }
        clean_dcache64(reinterpret_cast<addr64_t>(px), bytes, 0);

        const unsigned pageCount = bytes / 4096u;
        uint64_t *pages = static_cast<uint64_t *>(IOMallocData(pageCount * sizeof(uint64_t)));
        if (!pages) return false;
        bool ok = true;
        for (unsigned i = 0; i < pageCount; ++i) {
            IOByteCount segLen = 0;
            const uint64_t pa = gDp.testBuf->getPhysicalSegment(static_cast<IOByteCount>(i) * 4096u,
                                                                 &segLen, kIOMemoryMapperNone);
            if (!pa || segLen < 4096u || (pa & 4095u) || pa >= (1ULL << 36)) {
                ok = false;
                break;
            }
            pages[i] = pa;
        }
        const uint32_t iova = ok ? native_ufs_dpu_map(8u, pages, pageCount) : 0u;
        IOFreeData(pages, pageCount * sizeof(uint64_t));
        if (!iova) return false;
        gDp.testIova = iova;
        gDp.testW = w;
        gDp.testH = h;
        gDp.testStride = stride;
    }

    return dpDpuStartLocked(mode, gDp.testIova, gDp.testStride, false);
}

uint32_t chooseLinkRateForMode(const PadDpTiming &m, uint8_t lanes, uint32_t maxRateKhz) {
    // Required link symbol rate per lane (with 8b/10b overhead = 10/8, 24bpp = 3 bytes/px):
    // link_rate_khz * lanes * 0.96 >= pclk_khz * 3  =>  link_rate_khz >= pclk_khz * 3125 / (1000 * lanes)
    const uint64_t need = (static_cast<uint64_t>(m.pixelClockKhz) * 3200ULL) / (1000ULL * lanes);
    const uint32_t rates[] = {162000u, 270000u, 540000u, 810000u};
    for (uint32_t r : rates) {
        if (r <= maxRateKhz && r >= need) return r;
    }
    return maxRateKhz;
}

bool pickBestModeForBudget(uint8_t maxLanes, uint32_t maxRateKhz, PadDpTiming *out) {
    const uint64_t maxPclk = (static_cast<uint64_t>(maxRateKhz) * maxLanes * 1000ULL) / 3150ULL;
    // First prefer the EDID preferred mode if it fits the link budget
    for (unsigned i = 0; i < gDp.modeCount; ++i) {
        if (gDp.modes[i].preferred && gDp.modes[i].pixelClockKhz <= maxPclk) {
            *out = gDp.modes[i];
            return true;
        }
    }
    // Otherwise pick the highest pixel-count mode that fits
    unsigned best = kMaxModes;
    uint64_t bestScore = 0;
    for (unsigned i = 0; i < gDp.modeCount; ++i) {
        if (gDp.modes[i].pixelClockKhz > maxPclk) continue;
        const uint64_t score = static_cast<uint64_t>(gDp.modes[i].hActive) * gDp.modes[i].vActive * gDp.modes[i].refreshHz;
        if (score > bestScore) {
            bestScore = score;
            best = i;
        }
    }
    if (best < gDp.modeCount) {
        *out = gDp.modes[best];
        return true;
    }
    // Safe 1080p60 fallback
    *out = PadDpTiming{148500, 1920, 280, 88, 44, 1080, 45, 4, 5, 60, 0, 0, 1};
    return true;
}

bool ensureMapped() {
    if (gDp.mapped) return true;
    if (!mapRegion(kQmpPhyBase, 0x3000, gDp.qmpPhy) ||
        !mapRegion(kDispCcBase, 0x20000, gDp.dispCc) ||
        !mapRegion(kDpAhbBase, 0x1000, gDp.dpAhb) ||
        !mapRegion(kDpLinkBase, 0x1000, gDp.dpLink) ||
        !mapRegion(kDpP0Base, 0x1000, gDp.dpP0)) {
        return false;
    }
    gDp.mapped = true;
    return true;
}

void dpAudioShutdownLocked();

void dpTeardownLocked() {
    dpAudioShutdownLocked();
    gDp.dpuRestarting = false;
    dpDpuStopLocked();
    if (gDp.mapped) {
        // NEVER touch dpP0 without pixel0_clk or dpLink without link_clk (causes SM8650 NOC hang!)
        if (gDp.pixelClkOn) {
            wr32(gDp.dpP0.va, kDpP0TpgMainCtrl, 0u);
            wr32(gDp.dpP0.va, kDpP0BistEnable, 0u);
            wr32(gDp.dpP0.va, kDpP0TimingEngEn, 0u);
        }
        if (gDp.linkClkOn) {
            dpCtrlMainlinkDisable();
        }
        dispccDisableLinkClks();
        if (gDp.phyPowered) {
            phyPowerOff(false);
        }
    }
    if (gDp.wcdLastOri != 0) {
        wcdSetDpAuxSwitch(0);
    }
    gDp.trained = false;
    gDp.dpcdOk = false;
    gDp.mainlinkReady = false;
    gDp.tpgEnabled = false;
    gDp.stage = 1;
}

void dpBringUpLocked(bool enableTpg) {
    if (!ensureMapped()) { gDp.stage = -1; return; }
    gDp.stage = 2;

    const bool reverse  = (gDp.altOri == 1);
    const bool fourLane = (gDp.altMux == 2) || (gDp.altPin == 3) || (gDp.altPin == 5);
    const uint8_t altLanes = fourLane ? 4u : 2u;

    // 1. Switch WCD939x SBU1/SBU2 to DP AUX
    const uint8_t wcdOri = reverse ? 2u : 1u;
    if (!wcdSetDpAuxSwitch(wcdOri)) {
        IOLog("pad-dp: wcd939x switch warn ori=%u r403=%#x r404=%#x r407=%#x fail=%u\n",
              wcdOri, gDp.wcdR403, gDp.wcdR404, gDp.wcdR407, gDp.wcdFail);
    }
    gDp.stage = 3;

    // 2. Enable DISPCC DPTX0 AUX clock, reset DP controller (dp_catalog_ctrl_reset), and read HW version
    if (!dispccEnableAuxClk()) {
        gDp.stage = -3;
        return;
    }
    dpCtrlSwReset();
    gDp.hwVersion = rd32(gDp.dpAhb.va, kDpHwVersion);
    gDp.stage = 4;

    // 3. Initialize QMP v6 DP PHY AUX + DP AUX controller
    if (!phyAuxInit(fourLane, reverse)) {
        gDp.stage = -4;
        return;
    }
    dpAuxEnable();
    IODelay(2000);
    gDp.stage = 5;

    // 4. Read DPCD capabilities (0x0000..0x000f)
    bzero(gDp.dpcd, sizeof(gDp.dpcd));
    gDp.dpcdOk = dpcdRead(0x0000u, gDp.dpcd, 16u);
    if (!gDp.dpcdOk) {
        // Retry with opposite WCD SBU orientation once in case dock/cable reverses SBU
        const uint8_t altWcdOri = (wcdOri == 1u) ? 2u : 1u;
        wcdSetDpAuxSwitch(altWcdOri);
        IODelay(2000);
        gDp.dpcdOk = dpcdRead(0x0000u, gDp.dpcd, 16u);
        if (!gDp.dpcdOk) {
            wcdSetDpAuxSwitch(wcdOri); // restore
            gDp.stage = -5;
            return;
        }
    }
    uint8_t sc = 0;
    if (dpcdRead(0x0200u, &sc, 1u)) gDp.sinkCount = sc & 0x3fu;
    gDp.stage = 6;

    // 5. Read Monitor EDID
    readFullEdid();
    gDp.stage = 7;

    // 6. Pick mode & train link (with graceful rate/lane fallback!)
    const uint8_t dpcdMaxLanes = gDp.dpcd[2] & 0x1fu;
    uint8_t maxLanes = (dpcdMaxLanes && dpcdMaxLanes < altLanes) ? dpcdMaxLanes : altLanes;
    if (maxLanes > 4) maxLanes = 4;
    if (maxLanes == 3) maxLanes = 2;
    if (maxLanes == 0) maxLanes = 2;
    const uint32_t dpcdMaxRate = bwCodeToLinkRate(gDp.dpcd[1]);

    PadDpTiming mode{};
    pickBestModeForBudget(maxLanes, dpcdMaxRate, &mode);
    const uint32_t prefRate = chooseLinkRateForMode(mode, maxLanes, dpcdMaxRate);

    // Try preferred rate, then fallback descending down to RBR
    const uint32_t tryRates[] = {prefRate, dpcdMaxRate, 540000u, 270000u, 162000u};
    bool ok = false;
    for (unsigned i = 0; i < 5 && !ok; ++i) {
        const uint32_t r = tryRates[i];
        if (!r || r > dpcdMaxRate) continue;
        bool dup = false;
        for (unsigned j = 0; j < i; ++j) if (tryRates[j] == r) dup = true;
        if (dup) continue;
        ok = dpTrainAt(r, maxLanes, reverse);
    }
    if (!ok && maxLanes > 2) {
        ok = dpTrainAt(270000u, 2u, reverse) || dpTrainAt(162000u, 2u, reverse);
    }
    if (!ok) {
        gDp.stage = -8;
        return;
    }
    gDp.stage = 8;

    // Re-pick mode if link rate fell back below initial budget
    pickBestModeForBudget(gDp.linkLanes, gDp.linkRateKhz, &mode);
    dpProgramStream(mode, enableTpg);
    gDp.stage = 10;
    IOLog("pad-dp: ready mon='%s' (%s:%04x) %ux%u@%uHz pclk=%ukHz link=%ux%uMHz tpg=%u\n",
          gDp.monName, gDp.mfgId, gDp.productId, mode.hActive, mode.vActive, mode.refreshHz,
          mode.pixelClockKhz, gDp.linkLanes, gDp.linkRateKhz / 1000u, enableTpg ? 1u : 0u);
}

void dpRunStepLocked(int cmd) {
    const bool reverse  = (gDp.altOri == 1);
    const bool fourLane = (gDp.altMux == 2) || (gDp.altPin == 3) || (gDp.altPin == 5);
    const uint8_t altLanes = fourLane ? 4u : 2u;
    const uint8_t wcdOri = reverse ? 2u : 1u;

    if (cmd == 10 || cmd == 17 || cmd == 18) {
        const uint8_t targetOri = (cmd == 17) ? 1u : (cmd == 18 ? 2u : wcdOri);
        gDp.stage = 100;
        const bool ok = wcdSetDpAuxSwitch(targetOri);
        gDp.stage = ok ? 101 : -101;
        return;
    }
    if (cmd == 11) {
        gDp.stage = 110;
        if (!ensureMapped()) { gDp.stage = -111; return; }
        if (!dispccEnableAuxClk()) { gDp.stage = -112; return; }
        gDp.hwVersion = rd32(gDp.dpAhb.va, kDpHwVersion);
        gDp.stage = 111;
        return;
    }
    if (cmd == 12) {
        gDp.stage = 120;
        if (!ensureMapped()) { gDp.stage = -121; return; }
        if (!dispccEnableAuxClk()) { gDp.stage = -122; return; }
        if (!phyAuxInit(fourLane, reverse)) { gDp.stage = -123; return; }
        dpAuxEnable();
        IODelay(2000);
        bzero(gDp.dpcd, sizeof(gDp.dpcd));
        gDp.dpcdOk = dpcdRead(0x0000u, gDp.dpcd, 16u);
        if (gDp.dpcdOk) {
            uint8_t sc = 0;
            if (dpcdRead(0x0200u, &sc, 1u)) gDp.sinkCount = sc & 0x3fu;
        }
        gDp.stage = gDp.dpcdOk ? 121 : -124;
        return;
    }
    if (cmd == 13) {
        gDp.stage = 130;
        if (!gDp.phyAuxReady) { gDp.stage = -131; return; }
        const bool ok = readFullEdid();
        gDp.stage = ok ? 131 : -132;
        return;
    }
    if (cmd == 14) {
        gDp.stage = 140;
        if (!gDp.dpcdOk) { gDp.stage = -141; return; }
        const uint8_t dpcdMaxLanes = gDp.dpcd[2] & 0x1fu;
        uint8_t maxLanes = (dpcdMaxLanes && dpcdMaxLanes < altLanes) ? dpcdMaxLanes : altLanes;
        if (maxLanes > 4) maxLanes = 4;
        if (maxLanes == 3) maxLanes = 2;
        if (maxLanes == 0) maxLanes = 2;
        const uint32_t dpcdMaxRate = bwCodeToLinkRate(gDp.dpcd[1]);
        PadDpTiming mode{};
        pickBestModeForBudget(maxLanes, dpcdMaxRate, &mode);
        const uint32_t prefRate = chooseLinkRateForMode(mode, maxLanes, dpcdMaxRate);
        const uint32_t tryRates[] = {prefRate, dpcdMaxRate, 540000u, 270000u, 162000u};
        bool ok = false;
        for (unsigned i = 0; i < 5 && !ok; ++i) {
            const uint32_t r = tryRates[i];
            if (!r || r > dpcdMaxRate) continue;
            bool dup = false;
            for (unsigned j = 0; j < i; ++j) if (tryRates[j] == r) dup = true;
            if (dup) continue;
            ok = dpTrainAt(r, maxLanes, reverse);
        }
        if (!ok && maxLanes > 2) {
            ok = dpTrainAt(270000u, 2u, reverse) || dpTrainAt(162000u, 2u, reverse);
        }
        gDp.stage = ok ? 141 : -142;
        return;
    }
    if (cmd == 15) {
        gDp.stage = 150;
        if (!gDp.trained) { gDp.stage = -151; return; }
        PadDpTiming mode{};
        pickBestModeForBudget(gDp.linkLanes, gDp.linkRateKhz, &mode);
        dpProgramStream(mode, true);
        gDp.stage = gDp.mainlinkReady ? 151 : -152;
        return;
    }
    if (cmd == 19) {
        gDp.stage = 190;
        const bool ok = dpDpuStartTestBarsLocked();
        gDp.stage = ok ? 191 : -191;
        return;
    }
    if (cmd == 16) {
        dpTeardownLocked();
        return;
    }
    if (cmd == 24) {
        // Live DPCD status + Sink CRC + MISR refresh (100% safe!)
        if (gDp.auxClkOn && gDp.phyAuxReady) {
            bzero(gDp.diag200, sizeof(gDp.diag200));
            bzero(gDp.diag100, sizeof(gDp.diag100));
            bzero(gDp.diagCrc, sizeof(gDp.diagCrc));
            gDp.diagPwr = 0;
            dpcdRead(0x0200u, gDp.diag200, 8u);
            dpcdRead(0x0100u, gDp.diag100, 9u);
            dpcdRead(0x0600u, &gDp.diagPwr, 1u);
            // Enable Sink CRC (DPCD 0x0270 = 0x01) and sample after 3 frames (~50ms)
            dpcdWriteByte(0x0270u, 0x01u);
            if (gDp.linkClkOn && gDp.dpLink.va && gDp.qmpPhy.va) {
                wr32(gDp.qmpPhy.va + kQmpDpPhy, 0xc0u, 3u);
                wr32(gDp.qmpPhy.va + kQmpDpPhy, 0xc0u, 1u);
                wr32(gDp.dpLink.va, kDpMisrCtrl, 0x501u);
                wr32(gDp.dpLink.va, kDpSrcCrcCtrl, 0x101u);
            }
            IODelay(50000);
            dpcdRead(0x0240u, gDp.diagCrc, 7u);
            ++gDp.diagSeq;
        }
        gDp.stage = 241;
        return;
    }
    if (cmd == 31) {
        // Safe HBR2 540 MHz retrain test (restores previous rate on failure)
        if (gDp.dpcdOk && gDp.trained && bwCodeToLinkRate(gDp.dpcd[1]) >= 540000u) {
            const uint32_t prevRate = gDp.linkRateKhz;
            const uint8_t prevLanes = gDp.linkLanes;
            const bool wasDpu = gDp.dpuActive;
            const PadDpTiming savedMode = gDp.activeMode;
            const uint32_t savedIova = gDp.dpuIova;
            const uint32_t savedStride = gDp.dpuStride;
            if (wasDpu) dpDpuStopLocked();
            bool ok = dpTrainAt(540000u, prevLanes, reverse);
            if (!ok) dpTrainAt(prevRate, prevLanes, reverse);
            if (gDp.trained) {
                if (wasDpu) {
                    dpDpuStartLocked(savedMode, savedIova, savedStride, savedIova == 0u);
                } else {
                    dpProgramStream(savedMode, gDp.tpgEnabled);
                }
            }
            gDp.stage = ok ? 311 : -311;
        }
        return;
    }
    if (cmd == 32) {
        gDp.audioForce = true;
        return;
    }
    if (cmd == 33) {
        gDp.audioForce = false;
        dpAudioShutdownLocked();
        return;
    }
}

// ---------------------------------------------------------------------------
// Block H: DisplayPort External Audio Engine (SM8650 DPTX0 LINK SDP/ACR/CFG)
// Exact mainline drivers/gpu/drm/msm/dp/dp_audio.c + dp_utils.c
// ---------------------------------------------------------------------------
uint8_t dpSdpG0(uint8_t data) {
    const uint8_t c0 = (data >> 0) & 1u, c1 = (data >> 1) & 1u, c2 = (data >> 2) & 1u, c3 = (data >> 3) & 1u;
    return static_cast<uint8_t>((c3 << 0) | ((c0 ^ c3) << 1) | (c1 << 2) | (c2 << 3));
}

uint8_t dpSdpG1(uint8_t data) {
    const uint8_t c0 = (data >> 0) & 1u, c1 = (data >> 1) & 1u, c2 = (data >> 2) & 1u, c3 = (data >> 3) & 1u;
    return static_cast<uint8_t>(((c0 ^ c3) << 0) | ((c0 ^ c1 ^ c3) << 1) | ((c1 ^ c2) << 2) | ((c2 ^ c3) << 3));
}

uint8_t dpSdpParity(uint8_t byte) {
    uint8_t x0 = 0, x1 = 0;
    for (unsigned i = 0; i < 2u; ++i) {
        const uint8_t nib = static_cast<uint8_t>((byte >> (i * 4u)) & 0x0fu);
        const uint8_t ci = nib ^ x1;
        x1 = x0 ^ dpSdpG1(ci);
        x0 = dpSdpG0(ci);
    }
    return static_cast<uint8_t>(x1 | (x0 << 4));
}

void dpPackSdpHeader(uint8_t hb0, uint8_t hb1, uint8_t hb2, uint8_t hb3, uint32_t out[2]) {
    out[0] = static_cast<uint32_t>(hb0) |
             (static_cast<uint32_t>(dpSdpParity(hb0)) << 8) |
             (static_cast<uint32_t>(hb1) << 16) |
             (static_cast<uint32_t>(dpSdpParity(hb1)) << 24);
    out[1] = static_cast<uint32_t>(hb2) |
             (static_cast<uint32_t>(dpSdpParity(hb2)) << 8) |
             (static_cast<uint32_t>(hb3) << 16) |
             (static_cast<uint32_t>(dpSdpParity(hb3)) << 24);
}

bool dpAudioPrepareLocked(uint32_t channels) {
    if (!gDp.mapped || !gDp.linkClkOn || !gDp.dpLink.va || !gDp.trained || !gDp.mainlinkReady)
        return false;
    if (channels < 1u || channels > 8u) channels = 2u;
    const uintptr_t lnk = gDp.dpLink.va;

    uint32_t sdpCfg = rd32(lnk, kDpSdpCfg);
    sdpCfg |= (1u << 1) | (1u << 2) | (1u << 5) | (1u << 6) | (1u << 20);
    wr32(lnk, kDpSdpCfg, sdpCfg);

    uint32_t sdpCfg2 = rd32(lnk, kDpSdpCfg2);
    sdpCfg2 &= ~((1u << 0) | (1u << 1));
    wr32(lnk, kDpSdpCfg2, sdpCfg2);

    uint32_t hdr[2];
    dpPackSdpHeader(0x00u, 0x02u, 0x00u, static_cast<uint8_t>(channels - 1u), hdr);
    wr32(lnk, kDpAudioStream0, hdr[0]);
    wr32(lnk, kDpAudioStream1, hdr[1]);

    dpPackSdpHeader(0x00u, 0x01u, 0x17u, static_cast<uint8_t>(0x11u << 2), hdr);
    wr32(lnk, kDpAudioTs0, hdr[0]);
    wr32(lnk, kDpAudioTs1, hdr[1]);

    dpPackSdpHeader(0x00u, 0x84u, 0x1bu, static_cast<uint8_t>(0x11u << 2), hdr);
    wr32(lnk, kDpAudioInfo0, hdr[0]);
    wr32(lnk, kDpAudioInfo1, hdr[1]);

    dpPackSdpHeader(0x00u, 0x05u, 0x0fu, 0x00u, hdr);
    wr32(lnk, kDpAudioCopy0, hdr[0]);
    wr32(lnk, kDpAudioCopy1, hdr[1]);

    const uint8_t isrcHb3 = static_cast<uint8_t>((rd32(lnk, kDpAudioIsrc1) >> 16) & 0xffu);
    dpPackSdpHeader(0x00u, 0x06u, 0x0fu, isrcHb3, hdr);
    wr32(lnk, kDpAudioIsrc0, hdr[0]);
    wr32(lnk, kDpAudioIsrc1, hdr[1]);

    uint32_t sel = 0u;
    switch (linkRateToBwCode(gDp.linkRateKhz)) {
        case 0x06u: sel = 0u; break;
        case 0x0au: sel = 1u; break;
        case 0x14u: sel = 2u; break;
        case 0x1eu: sel = 3u; break;
        default:    sel = 0u; break;
    }
    wr32(lnk, kDpAudioAcrCtrl, (sel << 4) | (1u << 31) | (1u << 8) | (1u << 14));

    const uint32_t safe = (gDp.linkLanes == 4u) ? 5u : (gDp.linkLanes == 2u) ? 8u : 14u;
    const uint32_t lvls = (rd32(lnk, kDpMainlinkLevels) & 0xfe0u) | safe;
    wr32(lnk, kDpMainlinkLevels, lvls);

    wr32(lnk, kDpAudioCfg, rd32(lnk, kDpAudioCfg) | 1u);
    barrier();

    gDp.audioChannels = channels;
    gDp.audioEnabled = true;
    ++gDp.audioPrepares;
    return true;
}

void dpAudioShutdownLocked() {
    if (!gDp.audioEnabled) return;
    if (gDp.mapped && gDp.linkClkOn && gDp.dpLink.va) {
        wr32(gDp.dpLink.va, kDpAudioCfg, rd32(gDp.dpLink.va, kDpAudioCfg) & ~1u);
        barrier();
    }
    gDp.audioEnabled = false;
    ++gDp.audioShutdowns;
}

void dpWorker(void *, wait_result_t) {
    // Wait for internal DPU SMMU bring-up before attaching external display or touching DP MMIO
    for (unsigned w = 0; w < 60; ++w) {
        if (&native_ufs_dpu_state && (native_ufs_dpu_state >> 31)) break;
        IOSleep(500);
    }
    // Settle so USB DWC3 QMP PHY COM clocks and WindowServer are fully up
    IOSleep(4000);

    // Cold-boot bring-up: if an external DP monitor is already connected at boot,
    // train DP first so PadExternalDisplay::start() immediately publishes real EDID & modes!
    {
        bool bootHpd = false;
        IOLockLock(gDp.lock);
        bootHpd = (gDp.altSvid == 0xff01u && (gDp.altMux == 2u || gDp.altMux == 3u) && gDp.altHpd != 0);
        IOLockUnlock(gDp.lock);

        if (bootHpd) {
            for (unsigned attempt = 0; attempt < 3; ++attempt) {
                bool done = false;
                IOLockLock(gDp.lock);
                if (!gDp.trained && !gDp.manualDisabled) {
                    dpBringUpLocked(false);
                }
                done = gDp.trained;
                IOLockUnlock(gDp.lock);
                if (done) break;
                IOSleep(1500);
            }
        }

        // Attach PadExternalDisplay once outside gDp.lock (starts connected if DP is trained, else ready for hotplug)
        if (&opd2404_ext_display_attach) {
            const int rc = opd2404_ext_display_attach();
            IOLockLock(gDp.lock);
            gDp.extAttached = (rc == 0);
            IOLockUnlock(gDp.lock);
        }

        // If PadExternalDisplay was already attached earlier in boot before DP finished training,
        // explicitly deliver the initial plug notification now so Display 2 starts immediately!
        PadDpHotplugCb bootCb = nullptr;
        void *bootCbCtx = nullptr;
        bool needBootNotify = false;
        IOLockLock(gDp.lock);
        if (gDp.trained && !gDp.dpuActive && gDp.hotplugCb) {
            bootCb = gDp.hotplugCb;
            bootCbCtx = gDp.hotplugCtx;
            needBootNotify = true;
        }
        IOLockUnlock(gDp.lock);
        if (needBootNotify && bootCb) {
            bootCb(true, bootCbCtx);
        }
    }

    uint32_t lastAltCount = 0;
    bool lastHpdHigh = false;
    unsigned autoRetries = 0;
    unsigned autoWaitTicks = 0;

    IOLockLock(gDp.lock);
    lastAltCount = gDp.altCount;
    lastHpdHigh = (gDp.altSvid == 0xff01u && (gDp.altMux == 2u || gDp.altMux == 3u) && gDp.altHpd != 0);
    IOLockUnlock(gDp.lock);

    for (;;) {
        bool needAction = false;
        int cmd = 0;
        bool hpdHigh = false;
        uint32_t altCount = 0;
        bool isTrained = false;
        bool isPowered = false;
        bool manualOff = false;
        bool extAttached = false;

        IOLockLock(gDp.lock);
        if (gDp.dirty) {
            needAction = true;
            gDp.dirty = false;
        }
        cmd = gDp.ctrlCmd;
        altCount = gDp.altCount;
        hpdHigh = (gDp.altSvid == 0xff01u && (gDp.altMux == 2u || gDp.altMux == 3u) && gDp.altHpd != 0);
        isTrained = gDp.trained;
        isPowered = gDp.trained || gDp.phyAuxReady || gDp.wcdLastOri != 0;
        manualOff = gDp.manualDisabled;
        extAttached = gDp.extAttached;
        IOLockUnlock(gDp.lock);

        if (altCount != lastAltCount || hpdHigh != lastHpdHigh) {
            if (hpdHigh && !lastHpdHigh) {
                // Physical replug edge: re-enable auto bring-up and settle 500ms for dock/monitor power
                IOLockLock(gDp.lock);
                gDp.manualDisabled = false;
                IOLockUnlock(gDp.lock);
                manualOff = false;
                autoRetries = 0;
                autoWaitTicks = 2;
            } else if (!hpdHigh) {
                autoRetries = 0;
                autoWaitTicks = 0;
            }
            lastAltCount = altCount;
            lastHpdHigh = hpdHigh;
        }

        if (cmd == 21) {
            IOLockLock(gDp.lock);
            gDp.ctrlCmd = 0;
            IOLockUnlock(gDp.lock);
            const int rc = (!extAttached && &opd2404_ext_display_attach) ? opd2404_ext_display_attach() : 0;
            IOLockLock(gDp.lock);
            if (rc == 0) gDp.extAttached = true;
            gDp.stage = (rc == 0) ? 211 : (-210 + rc);
            IOLockUnlock(gDp.lock);
            IOSleep(250);
            continue;
        }

        if (cmd == 4) {
            // Safe teardown order: stop PadExternalDisplay (DPU + WindowServer) FIRST, then tear down DP clocks/PHY!
            PadDpHotplugCb cb = nullptr;
            void *cbCtx = nullptr;
            IOLockLock(gDp.lock);
            gDp.ctrlCmd = 0;
            gDp.manualDisabled = true;
            cb = gDp.hotplugCb;
            cbCtx = gDp.hotplugCtx;
            IOLockUnlock(gDp.lock);

            if (cb) cb(false, cbCtx);

            IOLockLock(gDp.lock);
            if (gDp.trained || gDp.phyAuxReady || gDp.wcdLastOri != 0) {
                dpTeardownLocked();
            }
            IOLockUnlock(gDp.lock);
            IOSleep(250);
            continue;
        }

        if (cmd == 3) {
            PadDpHotplugCb cb = nullptr;
            void *cbCtx = nullptr;
            bool ok = false;
            IOLockLock(gDp.lock);
            gDp.ctrlCmd = 0;
            gDp.manualDisabled = false;
            if (!gDp.trained) dpBringUpLocked(false);
            ok = gDp.trained;
            cb = gDp.hotplugCb;
            cbCtx = gDp.hotplugCtx;
            IOLockUnlock(gDp.lock);

            autoRetries = 0;
            if (ok && cb) cb(true, cbCtx);
            IOSleep(250);
            continue;
        }

        if (cmd != 0 && needAction) {
            IOLockLock(gDp.lock);
            if ((cmd >= 10 && cmd <= 19) || cmd == 24 || cmd == 31) {
                gDp.ctrlCmd = 0;
                dpRunStepLocked(cmd);
            } else if (cmd == 1) {
                gDp.ctrlCmd = 0;
                if (!gDp.trained) dpBringUpLocked(true);
                else dpProgramStream(gDp.activeMode, true);
            } else if (cmd == 2) {
                gDp.ctrlCmd = 0;
                if (gDp.trained) dpProgramStream(gDp.activeMode, false);
            } else {
                gDp.ctrlCmd = 0;
            }
            IOLockUnlock(gDp.lock);
            IOSleep(250);
            continue;
        }

        // Automatic hotplug UNPLUG: stop PadExternalDisplay first, then tear down DP/PHY/WCD
        if (!hpdHigh && isPowered) {
            PadDpHotplugCb cb = nullptr;
            void *cbCtx = nullptr;
            IOLockLock(gDp.lock);
            cb = gDp.hotplugCb;
            cbCtx = gDp.hotplugCtx;
            IOLockUnlock(gDp.lock);

            if (cb) cb(false, cbCtx);

            IOLockLock(gDp.lock);
            dpTeardownLocked();
            IOLockUnlock(gDp.lock);
            autoRetries = 0;
            IOSleep(250);
            continue;
        }

        // Automatic hotplug PLUG (with settle + bounded backoff retries)
        if (hpdHigh && !isTrained && !manualOff && autoRetries < 4) {
            if (autoWaitTicks > 0) {
                --autoWaitTicks;
            } else {
                PadDpHotplugCb cb = nullptr;
                void *cbCtx = nullptr;
                bool ok = false;
                IOLockLock(gDp.lock);
                dpBringUpLocked(false);
                ok = gDp.trained;
                cb = gDp.hotplugCb;
                cbCtx = gDp.hotplugCtx;
                IOLockUnlock(gDp.lock);

                if (ok) {
                    autoRetries = 0;
                    if (cb) cb(true, cbCtx);
                } else {
                    ++autoRetries;
                    autoWaitTicks = 8; // 2s backoff between retries
                }
            }
        }

        IOSleep(250);
    }
}

} // namespace

extern "C" {

void opd2404_dp_start(void) {
    if (gDp.started) return;
    gDp.lock = IOLockAlloc();
    if (!gDp.lock) return;
    unsigned forceAudio = 0;
    if ((PE_parse_boot_argn("dp-audio-force", &forceAudio, sizeof(forceAudio)) && forceAudio) ||
        (PE_parse_boot_argn("dpaf", &forceAudio, sizeof(forceAudio)) && forceAudio)) {
        gDp.audioForce = true;
    }
    gDp.started = true;
    gDp.stage = 1;
    thread_t th = nullptr;
    if (kernel_thread_start(dpWorker, nullptr, &th) == KERN_SUCCESS && th) {
        thread_deallocate(th);
    }
}

void opd2404_dp_altmode_notify(uint16_t svid, uint8_t portIdx, uint8_t orientation,
                               uint8_t muxCtrl, uint32_t w0, uint32_t w1,
                               uint32_t w2, uint32_t w3) {
    if (!gDp.lock) {
        // Store early notification before opd2404_dp_start()
        gDp.altSvid = svid;
        gDp.altPort = portIdx;
        gDp.altOri = orientation;
        gDp.altMux = muxCtrl;
        gDp.altW0 = w0; gDp.altW1 = w1; gDp.altW2 = w2; gDp.altW3 = w3;
        const uint8_t dpByte = static_cast<uint8_t>(w2 & 0xffu);
        gDp.altPin = dpByte & 0x3fu;
        gDp.altHpd = (dpByte >> 6) & 1u;
        gDp.altHpdIrq = (dpByte >> 7) & 1u;
        ++gDp.altCount;
        gDp.dirty = true;
        return;
    }
    IOLockLock(gDp.lock);
    const uint8_t dpByte = static_cast<uint8_t>(w2 & 0xffu);
    const uint8_t newPin = dpByte & 0x3fu;
    const uint8_t newHpd = (dpByte >> 6) & 1u;
    const uint8_t newIrq = (dpByte >> 7) & 1u;
    const bool changed = (svid != gDp.altSvid) || (orientation != gDp.altOri) ||
                         (muxCtrl != gDp.altMux) || (newPin != gDp.altPin) ||
                         (newHpd != gDp.altHpd) || (newIrq != 0);
    gDp.altSvid = svid;
    gDp.altPort = portIdx;
    gDp.altOri = orientation;
    gDp.altMux = muxCtrl;
    gDp.altPin = newPin;
    gDp.altHpd = newHpd;
    if (newIrq) gDp.altHpdIrq = 1;
    gDp.altW0 = w0; gDp.altW1 = w1; gDp.altW2 = w2; gDp.altW3 = w3;
    ++gDp.altCount;
    if (changed) gDp.dirty = true;
    IOLockUnlock(gDp.lock);
}

int opd2404_dp_set_control(int cmd) {
    if (cmd < 0 || cmd > 35) return -1;
    if (!gDp.lock) return -2;
    IOLockLock(gDp.lock);
    gDp.ctrlCmd = cmd;
    gDp.dirty = true;
    IOLockUnlock(gDp.lock);
    return 0;
}

int opd2404_dp_get_control(void) {
    return gDp.ctrlCmd;
}

bool opd2404_dp_is_ready(void) {
    return gDp.trained && gDp.activeModeValid;
}

unsigned opd2404_dp_get_edid(uint8_t *out, unsigned maxBytes) {
    if (!out || !maxBytes || !gDp.lock) return 0;
    IOLockLock(gDp.lock);
    const unsigned n = gDp.edidLen < maxBytes ? gDp.edidLen : maxBytes;
    if (n) memcpy(out, gDp.edid, n);
    IOLockUnlock(gDp.lock);
    return n;
}

unsigned opd2404_dp_get_modes(PadDpTiming *out, unsigned maxModes) {
    if (!out || !maxModes || !gDp.lock) return 0;
    IOLockLock(gDp.lock);
    const unsigned n = gDp.modeCount < maxModes ? gDp.modeCount : maxModes;
    for (unsigned i = 0; i < n; ++i) out[i] = gDp.modes[i];
    IOLockUnlock(gDp.lock);
    return n;
}

bool opd2404_dp_get_active_mode(PadDpTiming *out) {
    if (!out || !gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = gDp.activeModeValid;
    if (ok) *out = gDp.activeMode;
    IOLockUnlock(gDp.lock);
    return ok;
}

bool opd2404_dp_set_mode(const PadDpTiming *mode, bool enableTpg) {
    if (!mode || !gDp.lock) return false;
    IOLockLock(gDp.lock);
    bool ok = gDp.trained;
    if (ok) {
        dpProgramStream(*mode, enableTpg);
        ok = gDp.pixelClkOn;
    }
    IOLockUnlock(gDp.lock);
    return ok;
}

void opd2404_dp_get_identity(char mfgOut[4], uint16_t *prodOut, uint8_t *wCmOut, uint8_t *hCmOut,
                             char nameOut[16]) {
    if (!gDp.lock) return;
    IOLockLock(gDp.lock);
    if (mfgOut) memcpy(mfgOut, gDp.mfgId, 4);
    if (prodOut) *prodOut = gDp.productId;
    if (wCmOut) *wCmOut = gDp.widthCm;
    if (hCmOut) *hCmOut = gDp.heightCm;
    if (nameOut) memcpy(nameOut, gDp.monName, 16);
    IOLockUnlock(gDp.lock);
}

void opd2404_dp_set_hotplug_cb(PadDpHotplugCb cb, void *ctx) {
    if (!gDp.lock) {
        gDp.hotplugCb = cb;
        gDp.hotplugCtx = ctx;
        return;
    }
    IOLockLock(gDp.lock);
    gDp.hotplugCb = cb;
    gDp.hotplugCtx = ctx;
    IOLockUnlock(gDp.lock);
}

bool opd2404_dp_dpu_start(const PadDpTiming *mode, uint32_t iova, uint32_t stride) {
    if (!mode || !gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = dpDpuStartLocked(*mode, iova, stride, iova == 0u);
    gDp.dpuRestarting = false;
    IOLockUnlock(gDp.lock);
    return ok;
}

bool opd2404_dp_dpu_flip(uint32_t iova, uint32_t stride, uint32_t width, uint32_t height, bool solidBlack) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = dpDpuFlipLocked(iova, stride, width, height, solidBlack);
    IOLockUnlock(gDp.lock);
    return ok;
}

bool opd2404_dp_dpu_flip_ex(uint32_t iova, uint32_t stride, uint32_t width, uint32_t height,
                            bool solidBlack, uint32_t fourcc, uint8_t transfer,
                            bool ubwc, uint32_t pixelOffset, uint32_t flagPitch,
                            uint8_t dstTransfer, uint8_t flip) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = dpDpuFlipLocked(iova, stride, width, height, solidBlack,
                                    fourcc, transfer, ubwc, pixelOffset, flagPitch,
                                    dstTransfer, flip);
    IOLockUnlock(gDp.lock);
    return ok;
}

void opd2404_dp_dpu_stop(void) {
    if (!gDp.lock) return;
    IOLockLock(gDp.lock);
    const bool hpdHigh = (gDp.altSvid == 0xff01u && (gDp.altMux == 2u || gDp.altMux == 3u) && gDp.altHpd != 0);
    gDp.dpuRestarting = gDp.dpuActive && !gDp.manualDisabled && hpdHigh;
    dpDpuStopLocked();
    IOLockUnlock(gDp.lock);
}

bool opd2404_dp_is_active(void) {
    return gDp.trained && gDp.dpuActive;
}

uint32_t opd2404_dp_dpu_frame_count(void) {
    if (!gDp.dpuActive || !gDp.mdss.va) return 0u;
    return rd32(gDp.mdss.va, kDpuIntf0 + 0x0acu);
}

bool opd2404_dp_dpu_flush_pending(void) {
    if (!gDp.dpuActive || !gDp.mdss.va) return false;
    const uint32_t mask = gDp.dpuDual ? ((1u << 13) | (1u << 14)) : (1u << 13);
    return (rd32(gDp.mdss.va, kDpuCtl1 + 0x018u) & mask) != 0u;
}

uint32_t opd2404_dp_max_pclk_khz(void) {
    if (gDp.dpcdOk) {
        const uint8_t dpcdMaxLanes = gDp.dpcd[2] & 0x1fu;
        const bool fourLane = (gDp.altMux == 2) || (gDp.altPin == 3) || (gDp.altPin == 5);
        const uint8_t altLanes = fourLane ? 4u : 2u;
        uint8_t maxLanes = (dpcdMaxLanes && dpcdMaxLanes < altLanes) ? dpcdMaxLanes : altLanes;
        if (maxLanes > 4) maxLanes = 4;
        if (maxLanes == 3) maxLanes = 2;
        if (maxLanes == 0) maxLanes = 2;
        const uint32_t maxRate = bwCodeToLinkRate(gDp.dpcd[1]);
        return static_cast<uint32_t>((static_cast<uint64_t>(maxRate) * maxLanes * 1000ULL) / 3150ULL);
    }
    if (gDp.trained && gDp.linkRateKhz && gDp.linkLanes) {
        return static_cast<uint32_t>((static_cast<uint64_t>(gDp.linkRateKhz) * gDp.linkLanes * 1000ULL) / 3150ULL);
    }
    return 0u;
}

bool opd2404_dp_audio_is_available(void) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = gDp.trained && gDp.mainlinkReady && gDp.linkClkOn &&
                    (gDp.audioEdidSupported || gDp.audioForce);
    IOLockUnlock(gDp.lock);
    return ok;
}

bool opd2404_dp_audio_edid_supported(void) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = gDp.trained && gDp.audioEdidSupported;
    IOLockUnlock(gDp.lock);
    return ok;
}

bool opd2404_dp_audio_prepare(uint32_t channels) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    const bool ok = dpAudioPrepareLocked(channels);
    IOLockUnlock(gDp.lock);
    return ok;
}

void opd2404_dp_audio_shutdown(void) {
    if (!gDp.lock) return;
    IOLockLock(gDp.lock);
    dpAudioShutdownLocked();
    IOLockUnlock(gDp.lock);
}

void opd2404_dp_audio_set_force(bool force) {
    if (!gDp.lock) return;
    IOLockLock(gDp.lock);
    gDp.audioForce = force;
    if (!force && !gDp.audioEdidSupported) dpAudioShutdownLocked();
    IOLockUnlock(gDp.lock);
}

unsigned opd2404_dp_report(char *out, size_t capacity) {
    if (!out || capacity < 64) return 0;
    if (gDp.lock) IOLockLock(gDp.lock);
    const uint32_t intfFc = (gDp.dpuActive && gDp.mdss.va) ? rd32(gDp.mdss.va, kDpuIntf0 + 0x0acu) : 0u;
    const uint32_t intfLc = (gDp.dpuActive && gDp.mdss.va) ? rd32(gDp.mdss.va, kDpuIntf0 + 0x0b0u) : 0u;
    const uint32_t intfUr = (gDp.dpuActive && gDp.mdss.va) ? rd32(gDp.mdss.va, kDpuIntf0 + 0x268u) : 0u;
    const uint32_t extVs  = &opd2404_ext_vblank_count ? opd2404_ext_vblank_count() : 0u;
    const uint32_t mlNow  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMainlinkReady) : gDp.mainlinkReadyRaw;
    const uint32_t mlCtrl = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMainlinkCtrl) : 0u;
    const uint32_t stCtrl = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpStateCtrl) : 0u;
    const uint32_t cfgCtl = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpConfigCtrl) : 0u;
    const uint32_t tuReg  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpTu) : 0u;
    const uint32_t vbReg  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpValidBoundary) : 0u;
    const uint32_t vb2Reg = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpValidBoundary2) : 0u;
    const uint32_t flReg  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpStream0Flush) : 0u;
    const uint32_t is2Reg = (gDp.auxClkOn  && gDp.dpAhb.va)  ? rd32(gDp.dpAhb.va,  kDpIntrStatus2) : 0u;
    const uint32_t p0Te   = (gDp.pixelClkOn && gDp.dpP0.va)  ? rd32(gDp.dpP0.va,   kDpP0TimingEngEn) : 0u;
    const uint32_t p0Ic   = (gDp.pixelClkOn && gDp.dpP0.va)  ? rd32(gDp.dpP0.va,   kDpP0IntfConfig) : 0u;
    const uint32_t p0Sc   = (gDp.pixelClkOn && gDp.dpP0.va)  ? rd32(gDp.dpP0.va,   kDpP0StreamCfg) : 0u;
    const uint32_t ctlFl  = (gDp.dpuActive && gDp.mdss.va)   ? rd32(gDp.mdss.va,   kDpuCtl1 + 0x018u) : 0u;
    const uint32_t ctlE4  = (gDp.dpuActive && gDp.mdss.va)   ? rd32(gDp.mdss.va,   kDpuCtl1 + 0x0c8u) : 0u;
    const uint32_t cLnk   = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispLinkCbcr) : 0u;
    const uint32_t cRtr   = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispRouterCbcr) : 0u;
    const uint32_t cIntf  = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispLinkIntfCbcr) : 0u;
    const uint32_t cCryp  = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispCryptoCbcr) : 0u;
    const uint32_t cPix0  = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispPixel0Cbcr) : 0u;
    const uint32_t cLdiv  = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispLinkDiv) : 0u;
    const uint32_t cLrcg  = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispLinkRcg + 4u) : 0u;
    const uint32_t cPrcg  = gDp.dispCc.va ? rd32(gDp.dispCc.va, kDispPixel0Rcg + 4u) : 0u;
    const uint32_t crcRg  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpSrcCrcRg) : 0u;
    const uint32_t crcB   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpSrcCrcB) : 0u;
    const uint32_t misrR  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMisrR) : 0u;
    const uint32_t misrG  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMisrG) : 0u;
    const uint32_t misrB  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMisrB) : 0u;
    const uint32_t lTot   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpTotalHorVer) : 0u;
    const uint32_t lAct   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpActiveHorVer) : 0u;
    const uint32_t lMisc  = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMisc1Misc0) : 0u;
    const uint32_t lLvl   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpMainlinkLevels) : 0u;
    const uint32_t is3Reg = (gDp.auxClkOn  && gDp.dpAhb.va)  ? rd32(gDp.dpAhb.va,  0x28u) : 0u;
    const uint32_t is4Reg = (gDp.auxClkOn  && gDp.dpAhb.va)  ? rd32(gDp.dpAhb.va,  0x34u) : 0u;
    const uint32_t is5Reg = (gDp.auxClkOn  && gDp.dpAhb.va)  ? rd32(gDp.dpAhb.va,  0x38u) : 0u;
    const uint32_t pMisrS = (gDp.phyPowered && gDp.qmpPhy.va) ? rd32(gDp.qmpPhy.va + kQmpDpPhy, 0x10cu) : 0u;
    const uint32_t pMisr0 = (gDp.phyPowered && gDp.qmpPhy.va) ? rd32(gDp.qmpPhy.va + kQmpDpPhy, 0x110u) : 0u;
    const uint32_t intfSel = gDp.mdss.va ? rd32(gDp.mdss.va, 0x1004u) : 0u;
    const uint32_t i0Cfg  = (gDp.dpuActive && gDp.mdss.va) ? rd32(gDp.mdss.va, kDpuIntf0 + 0x004u) : 0u;
    const uint32_t i0Cfg2 = (gDp.dpuActive && gDp.mdss.va) ? rd32(gDp.mdss.va, kDpuIntf0 + 0x060u) : 0u;
    const uint32_t i0Mux  = (gDp.dpuActive && gDp.mdss.va) ? rd32(gDp.mdss.va, kDpuIntf0 + 0x25cu) : 0u;
    const uint32_t aCfg   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpAudioCfg) : 0u;
    const uint32_t aSt    = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpAudioStatus) : 0u;
    const uint32_t aAcr   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpAudioAcrCtrl) : 0u;
    const uint32_t aSdp   = (gDp.linkClkOn && gDp.dpLink.va) ? rd32(gDp.dpLink.va, kDpSdpCfg) : 0u;
    uint32_t es[12] = {};
    if (&opd2404_ext_display_stats) opd2404_ext_display_stats(es);
    int n = snprintf(out, capacity,
        "OPD2404 dp: stage=%d ctrl=%d hw=%#x alt(cnt=%u svid=%#x mux=%u ori=%u pin=%u hpd=%u irq=%u w=%x/%x/%x/%x)\n"
        "  wcd: rdy=%u err=%d ori=%u r403=%#x r404=%#x r407=%#x fail=%u votes=%#x halt=%#x fw=%#x clk=%#x scl=%#x\n"
        "  clk: gdsc=%#x aux=%#x lnk=%#x rtr=%#x intf=%#x cryp=%#x pix0=%#x ldiv=%#x lrcg=%#x prcg=%#x usb_com_aux=%#x on=%u/%u/%u\n"
        "  phy: aux=%u pwr=%u crdy=%#x cmn=%#x st=%#x phy_aux_int=%#x aux_ok=%u aux_err=%u last=%#x cfg=%u pmisr=%#x/%#x\n"
        "  dpcd: ok=%u rev=%#x max_bw=%#x max_ln=%#x sc=%u | train: ok=%u cr=%u eq=%u %ux%uMHz v=%u p=%u st=%02x:%02x:%02x ready=%u(%#x) tpg=%u mvid=%#x nvid=%#x pm=%u/%u\n"
        "  regs: ml=%#x st=%#x cfg=%#x tu=%#x vb=%#x vb2=%#x fl=%#x lvl=%#x misc=%#x tot=%#x act=%#x is=%#x/%#x/%#x/%#x p0=(te=%#x ic=%#x sc=%#x) ctl1=(fl=%#x e4=%#x) crc=(%#x/%#x misr=%#x/%#x/%#x)\n"
        "  dpu: on=%u dual=%u %ux%u iova=%#x str=%u flips=%u fc=%u lc=%#x ur=%u vsync=%u isel=%#x i0=(%#x/%#x/%#x)\n"
        "  diag(%u): pwr=%#x d200=%02x:%02x:%02x:%02x:%02x:%02x:%02x:%02x d100=%02x:%02x:%02x:%02x:%02x:%02x:%02x:%02x:%02x scrc=%02x%02x/%02x%02x/%02x%02x(c=%#x)\n"
        "  ext: conn=%u mode=%ux%u@%uHz(tid=%u) val=%u/%u(r=%u) flips=%u ret=%u vsync=%u hp=%u\n"
        "  audio: edid=%u(basic=%u sads=%u ch=%u lpcm48=%u) force=%u en=%u prep=%u shut=%u cfg=%#x st=%#x acr=%#x sdp=%#x\n"
        "  edid: len=%u mfg=%s prod=%#x name='%s' cm=%ux%u modes=%u active=%ux%u@%uHz(%ukHz)\n",
        gDp.stage, gDp.ctrlCmd, gDp.hwVersion,
        gDp.altCount, gDp.altSvid, gDp.altMux, gDp.altOri, gDp.altPin, gDp.altHpd, gDp.altHpdIrq,
        gDp.altW0, gDp.altW1, gDp.altW2, gDp.altW3,
        gDp.wcdReady ? 1u : 0u, gDp.wcdErr, gDp.wcdLastOri, gDp.wcdR403, gDp.wcdR404, gDp.wcdR407, gDp.wcdFail,
        gDp.wcdVotes, gDp.wcdHalt, gDp.wcdFw, gDp.wcdClk, gDp.wcdScl,
        gDp.dispGdsc, gDp.dispAuxCbcr, cLnk, cRtr, cIntf, cCryp, cPix0, cLdiv, cLrcg, cPrcg, gDp.usbComAux,
        gDp.auxClkOn ? 1u : 0u, gDp.linkClkOn ? 1u : 0u, gDp.pixelClkOn ? 1u : 0u,
        gDp.phyAuxReady ? 1u : 0u, gDp.phyPowered ? 1u : 0u, gDp.phyCReady, gDp.phyCmn, gDp.phyStat, gDp.phyAuxIntStat,
        gDp.auxOk, gDp.auxErr, gDp.auxLastStat, gDp.auxCfgIdx, pMisrS, pMisr0,
        gDp.dpcdOk ? 1u : 0u, gDp.dpcd[0], gDp.dpcd[1], gDp.dpcd[2], gDp.sinkCount,
        gDp.trained ? 1u : 0u, gDp.crOk ? 1u : 0u, gDp.eqOk ? 1u : 0u,
        gDp.linkLanes, gDp.linkRateKhz / 1000u, gDp.trainV, gDp.trainP,
        gDp.linkStatus[0], gDp.linkStatus[1], gDp.linkStatus[2],
        gDp.mainlinkReady ? 1u : 0u, mlNow, gDp.tpgEnabled ? 1u : 0u, gDp.mvid, gDp.nvid, gDp.pixelM, gDp.pixelN,
        mlCtrl, stCtrl, cfgCtl, tuReg, vbReg, vb2Reg, flReg, lLvl, lMisc, lTot, lAct, is2Reg, is3Reg, is4Reg, is5Reg,
        p0Te, p0Ic, p0Sc, ctlFl, ctlE4, crcRg, crcB, misrR, misrG, misrB,
        gDp.dpuActive ? 1u : 0u, gDp.dpuDual ? 1u : 0u, gDp.dpuWidth, gDp.dpuHeight, gDp.dpuIova, gDp.dpuStride,
        gDp.dpuFlips, intfFc, intfLc, intfUr, extVs, intfSel, i0Cfg, i0Cfg2, i0Mux,
        gDp.diagSeq, gDp.diagPwr,
        gDp.diag200[0], gDp.diag200[1], gDp.diag200[2], gDp.diag200[3],
        gDp.diag200[4], gDp.diag200[5], gDp.diag200[6], gDp.diag200[7],
        gDp.diag100[0], gDp.diag100[1], gDp.diag100[2], gDp.diag100[3], gDp.diag100[4],
        gDp.diag100[5], gDp.diag100[6], gDp.diag100[7], gDp.diag100[8],
        gDp.diagCrc[1], gDp.diagCrc[0], gDp.diagCrc[3], gDp.diagCrc[2], gDp.diagCrc[5], gDp.diagCrc[4], gDp.diagCrc[6],
        es[0], es[1], es[2], es[3], es[4], es[5], es[6], es[7], es[8], es[9], es[10], es[11],
        gDp.audioEdidSupported ? 1u : 0u, gDp.audioBasic ? 1u : 0u, gDp.audioSadCount, gDp.audioMaxCh,
        gDp.audioLpcm48k ? 1u : 0u, gDp.audioForce ? 1u : 0u, gDp.audioEnabled ? 1u : 0u,
        gDp.audioPrepares, gDp.audioShutdowns, aCfg, aSt, aAcr, aSdp,
        gDp.edidLen, gDp.mfgId[0] ? gDp.mfgId : "?", gDp.productId, gDp.monName,
        gDp.widthCm, gDp.heightCm, gDp.modeCount,
        gDp.activeMode.hActive, gDp.activeMode.vActive, gDp.activeMode.refreshHz, gDp.activeMode.pixelClockKhz);
    if (n < 0) {
        if (gDp.lock) IOLockUnlock(gDp.lock);
        return 0;
    }
    size_t pos = static_cast<size_t>(n);
    for (unsigned i = 0; i < gDp.modeCount && i < 8 && pos + 40 < capacity; ++i) {
        const auto &m = gDp.modes[i];
        int w = snprintf(out + pos, capacity - pos, "  mode[%u]: %ux%u@%uHz pclk=%u%s\n",
                         i, m.hActive, m.vActive, m.refreshHz, m.pixelClockKhz, m.preferred ? "*" : "");
        if (w > 0) pos += static_cast<size_t>(w);
    }
    if (gDp.lock) IOLockUnlock(gDp.lock);
    return static_cast<unsigned>(pos < capacity ? pos : capacity - 1);
}

bool opd2404_dp_set_sink_power(bool on) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    bool ok = false;
    if (gDp.trained && gDp.auxClkOn && gDp.dpAhb.va) {
        // DPCD 0x0600 SET_POWER: 0x01 = D0 (normal), 0x02 = D3 (sink power down / standby)
        ok = dpcdWriteByte(0x0600u, on ? 0x01u : 0x02u);
        if (ok) gDp.diagPwr = on ? 0x01u : 0x02u;
    }
    IOLockUnlock(gDp.lock);
    return ok;
}

bool opd2404_wcd_usbss_set_audio(bool enable, bool reverse) {
    if (!gDp.lock) return false;
    IOLockLock(gDp.lock);
    bool ok = false;
    // Never disturb an active DP AltMode SBU AUX connection
    if (!enable || !gDp.altHpd) {
        ok = wcdSetAudioAccessorySwitch(enable, reverse);
    }
    IOLockUnlock(gDp.lock);
    return ok;
}

} // extern "C"
