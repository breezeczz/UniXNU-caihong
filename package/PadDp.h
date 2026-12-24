// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 (SM8650) USB-C DisplayPort AltMode, WCD939x SBU AUX Switch,
// QMP v6 Combo DP PHY, and SM8650 DisplayPort Controller (0x0af54000).
#pragma once

#include <stddef.h>
#include <stdint.h>

struct PadDpTiming {
    uint32_t pixelClockKhz; // e.g. 148500 for 1080p60
    uint16_t hActive;
    uint16_t hBlank;
    uint16_t hFrontPorch;
    uint16_t hSyncWidth;
    uint16_t vActive;
    uint16_t vBlank;
    uint16_t vFrontPorch;
    uint16_t vSyncWidth;
    uint16_t refreshHz;     // rounded integer Hz (e.g. 60, 75, 120)
    uint8_t hSyncNeg;       // 1 = active low
    uint8_t vSyncNeg;       // 1 = active low
    uint8_t preferred;      // 1 = preferred EDID DTD
};

#ifdef __cplusplus
extern "C" {
#endif

void opd2404_dp_start(void);
void opd2404_dp_altmode_notify(uint16_t svid, uint8_t portIdx, uint8_t orientation,
                               uint8_t muxCtrl, uint32_t w0, uint32_t w1,
                               uint32_t w2, uint32_t w3);
unsigned opd2404_dp_report(char *out, size_t capacity);
int opd2404_dp_set_control(int cmd);
int opd2404_dp_get_control(void);

// Phase 2/3 hooks for DPU INTF_0 and PadExternalDisplay:
typedef void (*PadDpHotplugCb)(bool connected, void *ctx);

bool opd2404_dp_is_ready(void);
unsigned opd2404_dp_get_edid(uint8_t *out, unsigned maxBytes);
unsigned opd2404_dp_get_modes(PadDpTiming *out, unsigned maxModes);
bool opd2404_dp_get_active_mode(PadDpTiming *out);
bool opd2404_dp_set_mode(const PadDpTiming *mode, bool enableTpg);
void opd2404_dp_get_identity(char mfgOut[4], uint16_t *prodOut, uint8_t *wCmOut, uint8_t *hCmOut,
                             char nameOut[16]);
void opd2404_dp_set_hotplug_cb(PadDpHotplugCb cb, void *ctx);

// DPU INTF_0 second scanout pipeline (CTL_1 + DMA4/5 + LM_4/5 + PP_4/5 + MERGE_3D_2 + INTF_0):
bool opd2404_dp_dpu_start(const PadDpTiming *mode, uint32_t iova, uint32_t stride);
bool opd2404_dp_dpu_flip(uint32_t iova, uint32_t stride, uint32_t width, uint32_t height, bool solidBlack);
bool opd2404_dp_dpu_flip_ex(uint32_t iova, uint32_t stride, uint32_t width, uint32_t height,
                            bool solidBlack, uint32_t fourcc, uint8_t transfer,
                            bool ubwc, uint32_t pixelOffset, uint32_t flagPitch,
                            uint8_t dstTransfer, uint8_t flip);
void opd2404_dp_dpu_stop(void);
uint32_t opd2404_dp_dpu_frame_count(void);
bool opd2404_dp_dpu_flush_pending(void);
uint32_t opd2404_dp_max_pclk_khz(void);

// DisplayPort external audio (DPTX0 SDP/ACR/AUDIO_CFG + CEA-861 EDID audio capability):
bool opd2404_dp_audio_is_available(void);
bool opd2404_dp_audio_edid_supported(void);
bool opd2404_dp_audio_prepare(uint32_t channels);
void opd2404_dp_audio_shutdown(void);
void opd2404_dp_audio_set_force(bool force);

// DisplayPort sink D0/D3 power control (DPCD 0x0600) & thread-safe WCD-USBSS audio switch:
bool opd2404_dp_set_sink_power(bool on);
bool opd2404_wcd_usbss_set_audio(bool enable, bool reverse);

#ifdef __cplusplus
}
#endif
