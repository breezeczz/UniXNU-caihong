// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2404 PM8550 battery manager. PILDxe or the board's loader owns ADSP startup.
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <pexpert/pexpert.h>
#include "QcomGlink.h"
#include "QcomScm.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"
#include "ShengGpr.h"
#include "PadBattery.h"

extern "C" {
void qcom_dwc3_vbus(int) __attribute__((weak_import));
void qcom_dwc3_orientation(int, uint32_t) __attribute__((weak_import));
uint32_t qcom_ucsi_start(uint8_t *) __attribute__((weak_import));
uint32_t qcom_ucsi_receive(const uint8_t *, uint32_t, uint8_t *) __attribute__((weak_import));
uint32_t qcom_ucsi_tick(uint8_t *) __attribute__((weak_import));
bool qcom_ucsi_polling(void) __attribute__((weak_import));
bool opd2404_sc8547_init(void) __attribute__((weak_import));
bool opd2404_sc8547_set_pdqc_config(void) __attribute__((weak_import));
unsigned opd2404_sc8547_report(char *, size_t) __attribute__((weak_import));
extern volatile int32_t opd2404_thermal_now[5] __attribute__((weak_import));
}

namespace {
constexpr uint32_t kSmemSize = 0x200000, kOwner = 32778, kUcsiOwner = 32779, kAltmodeOwner = 32780;
constexpr uint32_t kBatteryGet = 0x30, kBatterySet = 0x31, kUsbGet = 0x32, kUsbSet = 0x33;
constexpr uint32_t kBattPropFv = 8, kBattPropFcc = 10, kBattPropChgEnable = 24, kBattPropPdConfig = 25, kBattPropQcConfig = 26;
constexpr uint32_t kUsbPropIcl = 5;
constexpr uint8_t kHvIdle = 0, kHvDropIcl = 1, kHvWait9V = 2, kHvActive9V = 3, kHvFallback5V = 4;
constexpr uint32_t kUcsiBufMax = 560;
// qcom,intents for the stock adsp_apps channel is <0x200 0x14>.
constexpr unsigned audioIntentCount = 20, audioBufferBytes = GPR_MAX_PACKET * audioIntentCount;
struct Property { uint32_t op, id; };
struct SetCmd { uint32_t op, id, value; };
// Order matches PadBatteryField. See oplus_hal_sm8350 / oplus_chg_v2.ko BC_BATTERY_STATUS_GET/BC_USB_STATUS_GET.
constexpr Property properties[] = {{kUsbGet,0},{kBatteryGet,0},{kBatteryGet,2},{kBatteryGet,4},
    {kBatteryGet,7},{kBatteryGet,9},{kBatteryGet,14},{kBatteryGet,12},{kUsbGet,1},{kUsbGet,3},
    {kUsbGet,5},{kBatteryGet,17},{kUsbGet,4},{kBatteryGet,24},{kBatteryGet,1},{kBatteryGet,3},
    {kUsbGet,7},{kBatteryGet,16},{kUsbGet,2},{kUsbGet,13},{kUsbGet,14},{kBatteryGet,8}};
static_assert(sizeof(properties) / sizeof(properties[0]) == FieldCount, "battery field count");
struct Session {
    QcomGlink link;
    uint8_t buffers[8 * 1024];
    uint8_t *audioBuffers;
    GprSpfProbe spf;
    uint64_t nextAudioAction, audioDeadline;
    PadBatteryReading reading;
    int cursor;
    int gaugeResult;
    bool waiting;
    bool changed;
    // Fast-charging SET command queue & state (serialized with GET polls on caihong-pmic-glink).
    SetCmd cmdQueue[8];
    uint8_t cmdHead, cmdTail;
    bool cmdWaiting;
    SetCmd activeCmd;
    uint64_t cmdDeadline;
    uint32_t attachPolls;
    uint32_t hvWaitPolls;
    bool weSuspendedCharger;
    bool bypassActive;
    bool fccInitialized;
    bool fastPollNeeded;
    uint32_t fastPollMs;
    PadChargerState chg;
    // UCSI + Altmode PAN state on PMIC_RTR_ADSP_APPS
    uint8_t ucsiTx[kUcsiBufMax];
    uint32_t ucsiTxLen;
    bool ucsiNeedStart;
    bool altmodeNeedEnable;
    bool altmodeNeedAck;
    uint32_t altmodeAckPort;
    uint64_t nextUcsiTick;
};
struct PowerTrace {
    unsigned cycles, up, rx, tx, published;
    unsigned audioUp;
    GprSpfProbe spf;
    int gaugeResult;
    PadBatteryReading reading;
    PadChargerState chg;
};
PowerTrace trace;
IOLock *traceLock;
IOLock *glinkLock;
Session *activeSession;
QcomGlinkChannel *activeAudioChannel;
typedef void (*Opd2404AdspRxFn)(void *ctx, const uint8_t *data, uint32_t length);
Opd2404AdspRxFn audioRxCallback;
void *audioRxContext;
volatile unsigned audioActive;
volatile int fastchgEnabled = 1;
unsigned started;
int step;
void phase(int value) { __atomic_store_n(&step, value, __ATOMIC_RELEASE); }

OSSharedPtr<IOMemoryMap> window(uint64_t address, size_t size) {
    OSSharedPtr<IOMemoryDescriptor> m(IOMemoryDescriptor::withPhysicalAddress(address, size, kIODirectionInOut), OSNoRetain);
    return OSSharedPtr<IOMemoryMap>(m ? m->map(kIOMapInhibitCache) : nullptr, OSNoRetain);
}

void kick(void *ctx) {
    *static_cast<volatile uint32_t *>(ctx) = qcom_ipcc_id(QCOM_IPCC_CLIENT_LPASS, QCOM_IPCC_SIGNAL_GLINK_QMP);
    __asm__ volatile("dsb sy" ::: "memory");
}
void resetFastChargeSession(Session *s) {
    s->attachPolls = 0;
    s->hvWaitPolls = 0;
    s->weSuspendedCharger = false;
    s->bypassActive = false;
    s->fccInitialized = false;
    s->fastPollNeeded = false;
    s->fastPollMs = 2000u;
    s->chg.thermalSuspended = 0;
    s->chg.pdRequestedMv = 0;
    s->chg.qcRequestedMv = 0;
    s->chg.targetIclUa = 0;
    s->chg.appliedIclUa = 0;
    s->chg.targetFccUa = 0;
    s->chg.appliedFccUa = 0;
    s->chg.appliedFvMv = 0;
    s->chg.collapseCeilingUa = 0;
    s->chg.qcDetectSent = 0;
    s->chg.hvStage = kHvIdle;
    s->chg.mode = 0;
}

bool enqueueSetCmd(Session *s, uint32_t op, uint32_t id, uint32_t value) {
    const uint8_t nextTail = static_cast<uint8_t>((s->cmdTail + 1u) & 7u);
    if (nextTail == s->cmdHead) return false;
    s->cmdQueue[s->cmdTail] = {op, id, value};
    s->cmdTail = nextTail;
    return true;
}

void evaluateFastCharge(Session *s, const PadBatteryReading &r) {
    const uint32_t valid = r.valid;
    const int32_t *v = r.value;
    const bool enabled = __atomic_load_n(&fastchgEnabled, __ATOMIC_ACQUIRE) != 0;
    s->chg.fastchgEnabled = enabled ? 1u : 0u;
    s->fastPollNeeded = false;
    s->fastPollMs = 2000u;

    const bool online = (valid & (1u << Online)) && v[Online] == 1;
    if (!online) {
        resetFastChargeSession(s);
        return;
    }

    if (!enabled) {
        if (s->chg.pdRequestedMv > 5000u) {
            enqueueSetCmd(s, kBatterySet, kBattPropPdConfig, 5000u);
            s->chg.pdRequestedMv = 5000u;
            s->fastPollNeeded = true;
        }
        if (s->chg.qcRequestedMv > 5000u) {
            enqueueSetCmd(s, kBatterySet, kBattPropQcConfig, 5000u);
            s->chg.qcRequestedMv = 5000u;
            s->fastPollNeeded = true;
        }
        if (s->weSuspendedCharger) {
            enqueueSetCmd(s, kBatterySet, kBattPropChgEnable, 1u);
            s->weSuspendedCharger = false;
            s->chg.thermalSuspended = 0;
        }
        s->chg.hvStage = kHvIdle;
        s->chg.mode = 0;
        return;
    }

    ++s->attachPolls;
    const bool tempOk = (valid & (1u << Temperature)) && v[Temperature] >= -4000 && v[Temperature] <= 12000;
    const int32_t temp = tempOk ? v[Temperature] : 2500; // centi-Celsius (2500 = 25.00 C)

    // Official OPD2404 FDT thermal boundaries (oplus,comm batt-them-thr: 0C, 5C, 45C, 53C).
    if (!tempOk || temp < 0 || temp >= 5300) {
        s->chg.thermalSuspended = 1;
    } else if (s->chg.thermalSuspended && temp >= 200 && temp <= 5000) {
        s->chg.thermalSuspended = 0;
    }

    const bool coldBand = !s->chg.thermalSuspended && temp < 500;
    const bool warmBand = !s->chg.thermalSuspended && temp >= 4500;
    const bool normalBand = !s->chg.thermalSuspended && !coldBand && !warmBand;

    const int32_t vbusUv = (valid & (1u << UsbVoltage)) ? v[UsbVoltage] : 0;
    const int32_t vbattUv = (valid & (1u << Voltage)) ? v[Voltage] : 0;
    const int32_t ibattUa = (valid & (1u << Current)) ? v[Current] : 0;
    const int32_t status = (valid & (1u << Status)) ? v[Status] : 0;
    // OPD2404 FDT oplus_spec,vbus_ov_thr_mv = 10200 mV. Never exceed 9V on PM8550B buck.
    const bool vbusOverVolt = vbusUv > 10000000;
    const bool isFullOrTail = (status == 4) || (vbattUv >= 4420000 && ibattUa > -500000);
    const bool allowHv = normalBand && !vbusOverVolt && !isFullOrTail;

    // Exact Android oplus_chg_8350_get_charger_type mapping (verified from oplus_chg_v2.ko):
    //   adap == 6 (PD), 7 (PD_DRP), 8 (PPS), 17 (PD_SDP)
    //   subtype == 4 -> QC2 (type 11); subtype == 1 -> VOOC (type 13); subtype == 2 -> SVOOC (type 14)
    const int32_t adap = (valid & (1u << AdapterType)) ? v[AdapterType] : 0;
    const int32_t sub = (valid & (1u << AdapterSubtype)) ? v[AdapterSubtype] : 0;
    const bool isPd = (adap == 6 || adap == 7 || adap == 8 || adap == 17);
    const bool isQc = !isPd && (sub == 4);
    const bool isVooc = !isPd && (sub == 1 || sub == 2);
    const bool isDcp = !isPd && !isQc && !isVooc && (adap == 2 || adap == 9);
    const bool isTypeC = !isPd && !isQc && !isVooc && (adap == 5);
    const bool isCdp = !isPd && !isQc && !isVooc && (adap == 3);

    if (s->chg.thermalSuspended) {
        if (s->chg.pdRequestedMv > 5000u) {
            enqueueSetCmd(s, kBatterySet, kBattPropPdConfig, 5000u);
            s->chg.pdRequestedMv = 5000u;
        }
        if (s->chg.qcRequestedMv > 5000u) {
            enqueueSetCmd(s, kBatterySet, kBattPropQcConfig, 5000u);
            s->chg.qcRequestedMv = 5000u;
        }
        if (!(valid & (1u << ChargerEnabled)) || v[ChargerEnabled] != 0) {
            enqueueSetCmd(s, kBatterySet, kBattPropChgEnable, 0u);
            s->weSuspendedCharger = true;
        }
        s->chg.hvStage = kHvIdle;
        s->chg.targetIclUa = 500000u;
        s->chg.targetFccUa = 0u;
        return;
    }

    if (s->weSuspendedCharger && (valid & (1u << ChargerEnabled)) && v[ChargerEnabled] == 0) {
        enqueueSetCmd(s, kBatterySet, kBattPropChgEnable, 1u);
        s->weSuspendedCharger = false;
        s->fastPollNeeded = true;
    }

    // 0. Match Android oplus,comm official Float Voltage via BATT_VOLT_MAX (0x31:8, in uV):
    //    0..5C -> 4430 mV, 5..45C -> 4455 mV, 45..53C -> 4130 mV.
    const uint32_t wantFvMv = warmBand ? 4130u : (coldBand ? 4430u : 4455u);
    if (s->chg.appliedFvMv != wantFvMv) {
        if (enqueueSetCmd(s, kBatterySet, kBattPropFv, wantFvMv * 1000u)) {
            s->chg.appliedFvMv = wantFvMv;
        }
    }

    // 1. Exact Android oplus_wired_qc_config_work / oplus_wired_pd_config_work HV sequence:
    //    Step A: Trigger QC detect once on dedicated DCP chargers (never on SDP/CDP).
    if (isDcp && allowHv && !s->chg.qcDetectSent && s->attachPolls >= 2) {
        enqueueSetCmd(s, kBatterySet, kBattPropQcConfig, 0u);
        s->chg.qcDetectSent = 1;
        s->fastPollNeeded = true;
        s->fastPollMs = 1000u;
    }

    const bool vbusHigh = vbusUv >= 7800000;
    if (isPd || isQc) {
        if (!allowHv || vbusOverVolt) {
            // Step down to 5V on warm/cold/full/OVP.
            if (isPd && s->chg.pdRequestedMv != 5000u) {
                enqueueSetCmd(s, kBatterySet, kBattPropPdConfig, 5000u);
                s->chg.pdRequestedMv = 5000u;
                s->fastPollNeeded = true;
                s->fastPollMs = 800u;
            } else if (isQc && s->chg.qcRequestedMv != 5000u) {
                enqueueSetCmd(s, kBatterySet, kBattPropQcConfig, 5000u);
                s->chg.qcRequestedMv = 5000u;
                s->fastPollNeeded = true;
                s->fastPollMs = 800u;
            }
            if (s->chg.hvStage != kHvFallback5V) s->chg.hvStage = kHvIdle;
        } else if (vbusHigh) {
            s->chg.hvStage = kHvActive9V;
            s->hvWaitPolls = 0;
        } else if (s->chg.hvStage == kHvIdle) {
            // Match Android: configure SC8547A master+slave PDQC OVP & drop ICL to 500 mA BEFORE requesting 9V!
            if (opd2404_sc8547_set_pdqc_config) opd2404_sc8547_set_pdqc_config();
            enqueueSetCmd(s, kUsbSet, kUsbPropIcl, 500000u);
            s->chg.appliedIclUa = 500000u;
            s->chg.targetIclUa = 500000u;
            s->chg.hvStage = kHvDropIcl;
            s->hvWaitPolls = 0;
            s->fastPollNeeded = true;
            s->fastPollMs = 500u;
            return;
        } else if (s->chg.hvStage == kHvDropIcl) {
            // Now ICL == 500 mA has settled; request 9000 mV over PD or QC.
            if (isPd) {
                enqueueSetCmd(s, kBatterySet, kBattPropPdConfig, 9000u);
                s->chg.pdRequestedMv = 9000u;
            } else {
                enqueueSetCmd(s, kBatterySet, kBattPropQcConfig, 9000u);
                s->chg.qcRequestedMv = 9000u;
            }
            s->chg.hvStage = kHvWait9V;
            s->hvWaitPolls = 0;
            s->fastPollNeeded = true;
            s->fastPollMs = 600u;
            return;
        } else if (s->chg.hvStage == kHvWait9V) {
            ++s->hvWaitPolls;
            if (s->hvWaitPolls < 2) {
                s->fastPollNeeded = true;
                s->fastPollMs = 600u;
                return;
            }
            // Exact Android oplus_chg_8350_set_qc_config fallback: VBUS < 8000 mV -> reset request to 5000 mV.
            if (isPd) {
                enqueueSetCmd(s, kBatterySet, kBattPropPdConfig, 5000u);
                s->chg.pdRequestedMv = 5000u;
            } else {
                enqueueSetCmd(s, kBatterySet, kBattPropQcConfig, 5000u);
                s->chg.qcRequestedMv = 5000u;
            }
            s->chg.hvStage = kHvFallback5V;
            s->fastPollNeeded = true;
            s->fastPollMs = 1000u;
        }
    }

    // 2. Check VBUS collapse / weak cable brownout and cap ICL if needed.
    const bool collapsed = ((valid & (1u << VbusCollapse)) && v[VbusCollapse] != 0) ||
                           (vbusHigh && vbusUv < 7800000) ||
                           (!vbusHigh && vbusUv > 2000000 && vbusUv < 4400000);
    if (collapsed && s->chg.appliedIclUa > 750000u) {
        const uint32_t reduced = s->chg.appliedIclUa - 250000u;
        const uint32_t floorUa = reduced < 500000u ? 500000u : reduced;
        if (!s->chg.collapseCeilingUa || floorUa < s->chg.collapseCeilingUa) {
            s->chg.collapseCeilingUa = floorUa;
        }
    }

    // 3. Select safe ICL / FCC matching Android OPD2404 FDT (oplus,wired).
    const uint32_t usbMaxUa = (valid & (1u << UsbMax)) && v[UsbMax] > 0 ? static_cast<uint32_t>(v[UsbMax]) : 0u;
    uint32_t targetIcl = 500000u;
    uint32_t targetFcc = 1000000u;
    if (isPd) {
        if (vbusHigh) {
            // 9V PD buck fast charge: official pd-iclmax-ma = 2000 mA (18W), led_on-fccmax = 4000 mA.
            targetIcl = (usbMaxUa >= 500000u && usbMaxUa < 2000000u) ? usbMaxUa : 2000000u;
            targetFcc = 4000000u;
            s->chg.mode = 6;
        } else {
            // 5V PD: up to 5V 3A (15W) per adapter UsbMax.
            targetIcl = (usbMaxUa >= 500000u) ? (usbMaxUa > 3000000u ? 3000000u : usbMaxUa) : 1500000u;
            targetFcc = targetIcl + 200000u;
            if (targetFcc > 3000000u) targetFcc = 3000000u;
            s->chg.mode = 5;
        }
    } else if (isQc) {
        if (vbusHigh) {
            // 9V QC buck fast charge: official qc-iclmax-ma = 2000 mA (18W), led_on-fccmax = 4000 mA.
            targetIcl = 2000000u;
            targetFcc = 4000000u;
            s->chg.mode = 8;
        } else {
            // 5V fallback on QC/high-current wall adapter (e.g. max_ua >= 3A): up to 3A (15W) with collapse guard.
            targetIcl = (usbMaxUa >= 2500000u) ? (usbMaxUa > 3000000u ? 3000000u : usbMaxUa) : 2000000u;
            targetFcc = targetIcl >= 2500000u ? 3000000u : 2200000u;
            s->chg.mode = 7;
        }
    } else if (isVooc || isDcp) {
        targetIcl = (usbMaxUa >= 2500000u) ? (usbMaxUa > 3000000u ? 3000000u : usbMaxUa) : 2000000u;
        targetFcc = targetIcl >= 2500000u ? 3000000u : 2200000u;
        s->chg.mode = 3;
    } else if (isTypeC) {
        targetIcl = (usbMaxUa >= 500000u) ? (usbMaxUa > 3000000u ? 3000000u : usbMaxUa) : 1500000u;
        targetFcc = targetIcl + 200000u;
        if (targetFcc > 3000000u) targetFcc = 3000000u;
        s->chg.mode = 4;
    } else if (isCdp) {
        targetIcl = 1500000u; // 5V 1.5A = 7.5W
        targetFcc = 1600000u;
        s->chg.mode = 2;
    } else {
        // SDP / unknown host port: strictly honor host USB budget (500 mA USB2 / 900 mA USB3).
        targetIcl = (usbMaxUa >= 500000u && usbMaxUa <= 900000u) ? usbMaxUa : 500000u;
        targetFcc = 1000000u;
        s->chg.mode = 1;
    }

    if (coldBand) {
        if (targetIcl > 1000000u) targetIcl = 1000000u;
        if (targetFcc > 1000000u) targetFcc = 1000000u;
    } else if (warmBand) {
        if (targetIcl > 1200000u) targetIcl = 1200000u;
        if (targetFcc > 1000000u) targetFcc = 1000000u;
    }
    if (s->chg.collapseCeilingUa && targetIcl > s->chg.collapseCeilingUa) {
        targetIcl = s->chg.collapseCeilingUa;
    }

    // 3b. Full-charge & gaming thermal bypass: keep full USB ICL powering VSYS directly
    // from the wall adapter while dropping battery FCC to 0 uA when already full (100% CV tail)
    // or hot under load (SoC >= 72 C with >= 90% SoC), eliminating 4+ W of charging heat.
    const int32_t socPct = (valid & (1u << Capacity)) && v[Capacity] >= 0 ? (v[Capacity] + 50) / 100 : 0;
    int32_t maxSocTempMc = 0;
    if (&opd2404_thermal_now) {
        for (unsigned ti = 0; ti < 5; ++ti) {
            const int32_t tmc = __atomic_load_n(&opd2404_thermal_now[ti], __ATOMIC_RELAXED);
            if (tmc > maxSocTempMc && tmc < 150000) maxSocTempMc = tmc;
        }
    }
    const bool fullCutoff = (status == 4) || (socPct >= 100 && vbattUv >= 4420000);
    const bool hotBypass = (socPct >= 90 && maxSocTempMc >= 72000);
    if (!s->bypassActive) {
        if (fullCutoff || hotBypass) s->bypassActive = true;
    } else {
        if (socPct < 85 || (socPct <= 95 && maxSocTempMc < 65000)) s->bypassActive = false;
    }
    if (s->bypassActive) {
        targetFcc = 0u;
    }

    s->chg.targetIclUa = targetIcl;
    s->chg.targetFccUa = targetFcc;

    // 4. Ramp ICL safely in +500 mA steps so weak cables never hard-collapse.
    const uint32_t curIcl = (valid & (1u << UsbLimit)) && v[UsbLimit] > 0 ? static_cast<uint32_t>(v[UsbLimit]) : 500000u;
    uint32_t stepIcl = targetIcl;
    if (stepIcl > curIcl + 500000u) {
        stepIcl = curIcl + 500000u;
        s->fastPollNeeded = true;
    }

    if (!s->fccInitialized || s->chg.appliedFccUa != targetFcc) {
        if (enqueueSetCmd(s, kBatterySet, kBattPropFcc, targetFcc)) {
            s->chg.appliedFccUa = targetFcc;
            s->fccInitialized = true;
        }
    }
    const bool iclDrifted = !collapsed && ((curIcl + 100000u < stepIcl) || (stepIcl + 100000u < curIcl));
    if (s->chg.appliedIclUa != stepIcl || iclDrifted) {
        if (enqueueSetCmd(s, kUsbSet, kUsbPropIcl, stepIcl)) {
            s->chg.appliedIclUa = stepIcl;
            if (stepIcl < targetIcl) s->fastPollNeeded = true;
        }
    }
    if (s->attachPolls <= 4) s->fastPollNeeded = true;
}

void state(void *ctx, QcomGlinkChannel *, int up) {
    auto *s = static_cast<Session *>(ctx);
    s->waiting = false; s->cursor = -2; s->gaugeResult = -1; s->changed = true; s->reading = {};
    s->cmdHead = s->cmdTail = 0;
    s->cmdWaiting = false;
    resetFastChargeSession(s);
    s->ucsiTxLen = 0;
    s->ucsiNeedStart = (up != 0);
    s->altmodeNeedEnable = (up != 0);
    s->altmodeNeedAck = false;
    s->nextUcsiTick = 0;
}
// The official oplus_ap_init_adsp_gague sends this once when the service opens.
constexpr Property gaugeInit{0x31, 38};  // BATT_ADSP_GAUGE_INIT
void receive(void *ctx, QcomGlinkChannel *, const uint8_t *data, uint32_t bytes) {
    auto *s = static_cast<Session *>(ctx);
    uint32_t header[3];
    if (bytes < sizeof(header)) return;
    memcpy(header, data, sizeof(header));
    if (header[0] == kUcsiOwner) {
        if (qcom_ucsi_receive) {
            const uint32_t n = qcom_ucsi_receive(data, bytes, s->ucsiTx);
            if (n && n <= sizeof(s->ucsiTx)) s->ucsiTxLen = n;
        }
        return;
    }
    if (header[0] == kAltmodeOwner) {
        const uint32_t op = header[2] & 0xffu;
        if (op == 0x16u && bytes >= 16) { // USBC_NOTIFY_IND (SM8550/SM8650)
            const uint8_t portIdx = data[12];
            const uint8_t ori = data[13];
            const uint8_t mux = data[14];
            if (qcom_dwc3_orientation) qcom_dwc3_orientation(ori <= 1 ? static_cast<int>(ori) : -1, mux);
            s->altmodeAckPort = portIdx;
            s->altmodeNeedAck = true;
        } else if (op == 0x13u && bytes >= 16) { // USBC_SC8180X_NOTIFY_IND fallback
            uint32_t notif = 0;
            memcpy(&notif, data + 12, 4);
            const uint8_t portIdx = static_cast<uint8_t>(notif & 0xffu);
            const uint8_t ori = static_cast<uint8_t>((notif >> 8) & 0xffu);
            const uint8_t mux = static_cast<uint8_t>((notif >> 16) & 0xffu);
            if (qcom_dwc3_orientation) qcom_dwc3_orientation(ori <= 1 ? static_cast<int>(ori) : -1, mux);
            s->altmodeAckPort = portIdx;
            s->altmodeNeedAck = true;
        }
        return;
    }
    if (header[0] != kOwner) return;
    if (header[2] == 0x07 && header[1] == 2 && bytes == 16) { // BC_NOTIFY_IND
        s->changed = true;
        return;
    }
    if (s->cmdWaiting && header[1] == 1 && header[2] == s->activeCmd.op) {
        if (bytes == 24) {
            uint32_t msg[6];
            memcpy(msg, data, sizeof(msg));
            if (msg[3] == s->activeCmd.id) {
                s->chg.lastSetRc = static_cast<int32_t>(msg[5]);
                if (msg[5] == 0) ++s->chg.cmdOk;
                else ++s->chg.cmdErr;
                s->cmdWaiting = false;
                return;
            }
        } else if (bytes == 16) {
            uint32_t msg[4];
            memcpy(msg, data, sizeof(msg));
            s->chg.lastSetRc = static_cast<int32_t>(msg[3]);
            if (msg[3] == 0) ++s->chg.cmdOk;
            else ++s->chg.cmdErr;
            s->cmdWaiting = false;
            return;
        }
    }
    if (s->cursor == -2) {
        if (s->waiting && header[2] == 0x04) {
            s->waiting = false;
            ++s->cursor;
        }
        return;
    }
    uint32_t msg[6];
    if (bytes != sizeof(msg) || !s->waiting || s->cursor >= FieldCount) return;
    memcpy(msg, data, sizeof(msg));
    const auto &p = s->cursor < 0 ? gaugeInit : properties[s->cursor];
    if (msg[0] != kOwner || msg[1] != 1 || msg[2] != p.op || msg[3] != p.id) return;
    if (s->cursor < 0) {
        s->gaugeResult = static_cast<int>(msg[5]);
    } else if (msg[5] == 0) {
        s->reading.value[s->cursor] = static_cast<int32_t>(msg[4]);
        s->reading.valid |= 1u << s->cursor;
    }
    ++s->cursor;
    s->waiting = false;
}

void audioState(void *ctx, QcomGlinkChannel *, int up) {
    auto *s = static_cast<Session *>(ctx);
    const uint32_t lastToken = s->spf.token;
    gpr_spf_init(&s->spf, 0x2001, 3);
    s->spf.token = lastToken;
    s->nextAudioAction = 0;
    if (up) clock_interval_to_deadline(15000, kMillisecondScale, &s->audioDeadline);
}

void audioReceive(void *ctx, QcomGlinkChannel *, const uint8_t *data, uint32_t length) {
    auto *s = static_cast<Session *>(ctx);
    auto *cb = __atomic_load_n(&audioRxCallback, __ATOMIC_ACQUIRE);
    if (cb) cb(__atomic_load_n(&audioRxContext, __ATOMIC_RELAXED), data, length);
    GprPacket packet{};
    if (gpr_decode(data, length, &packet) != GprOk || packet.dst_domain != GPR_DOMAIN_APPS ||
        packet.src_port != GPR_PORT_APM) return;
    if (gpr_spf_receive(&s->spf, data, length) != SpfIgnored)
        clock_interval_to_deadline(500, kMillisecondScale, &s->nextAudioAction);
}

void queryAudio(Session *s, QcomGlinkChannel *channel, uint64_t now) {
    if (!channel || !channel->up || now < s->nextAudioAction ||
        s->spf.state == SpfReady || s->spf.state == SpfGaveUp) return;
    if (s->spf.state == SpfWaiting) {
        gpr_spf_timeout(&s->spf);
        clock_interval_to_deadline(500, kMillisecondScale, &s->nextAudioAction);
        return;
    }
    if (now >= s->audioDeadline) {
        s->spf.state = SpfGaveUp;
        return;
    }
    uint8_t request[GPR_HEADER_BYTES];
    auto next = s->spf;
    const uint32_t bytes = gpr_spf_next(&next, request);
    const bool sent = bytes && qcom_glink_send(&s->link, channel, request, bytes) == QcomGlinkOk;
    if (sent) s->spf = next;
    clock_interval_to_deadline(sent ? 1500 : 250, kMillisecondScale, &s->nextAudioAction);
}

int run(Session *s) {
    auto memory = window(0x81d00000, kSmemSize);
    auto ipcc = window(0x406000, 0x1000);
    auto mutex = window(0x1f43000, 0x1000);
    if (!memory || !ipcc || !mutex) return -1;
    QcomSmem smem{reinterpret_cast<volatile uint8_t *>(memory->getVirtualAddress()), kSmemSize};
    QcomSmemPartition part{};
    if (qcom_smem_partition(&smem, 0, 2, &part) != 0) return -2;
    auto item = [&](uint16_t id, uint32_t &size) -> volatile uint8_t * {
        uint32_t at = 0;
        if (qcom_smem_find(&smem, &part, id, &at, &size) || at & 3 ||
            at > kSmemSize || size > kSmemSize - at) return nullptr;
        return smem.base + at;
    };
    phase(2);
    auto *lock = reinterpret_cast<volatile uint32_t *>(mutex->getVirtualAddress());
    bool locked = false;
    for (unsigned n = 0; n < 1000; ++n) {
        *lock = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        if (*lock == 1) { locked = true; break; }
        IODelay(10);
    }
    if (!locked) return -4;
    int outRc = qcom_smem_alloc(&smem, &part, 429, QCOM_SMP2P_ITEM_BYTES);
    int descRc = qcom_smem_alloc(&smem, &part, 478, 32);
    int txRc = qcom_smem_alloc(&smem, &part, 479, 16384);
    __asm__ volatile("dsb sy" ::: "memory");
    *lock = 0;
    __asm__ volatile("dsb sy" ::: "memory");
    if ((outRc && outRc != QcomSmemExists) || (descRc && descRc != QcomSmemExists) || (txRc && txRc != QcomSmemExists)) return -5;
    uint32_t descSize = 0, txSize = 0;
    auto *d = reinterpret_cast<volatile uint32_t *>(item(478, descSize));
    auto *tx = item(479, txSize);
    if (!d || descSize != 32 || !tx || txSize != 16384) return -6;
    // Linux initializes the AP side first. The DSP may only create its FIFO
    // after the AP has signaled VERSION and published its SMP2P state.
    uint32_t outSize, rxSize;
    auto *out = reinterpret_cast<volatile uint32_t *>(item(429, outSize));
    if (!out || outSize < QCOM_SMP2P_ITEM_BYTES) return -13;
    if (d[0] || d[1] || d[2] || (d[3] & 7)) return -7;
    auto *send = reinterpret_cast<volatile uint32_t *>(ipcc->getVirtualAddress() + QCOM_IPCC_SEND);
    QcomSmp2p peer{};
    if (outRc == QcomSmemOk) {
        qcom_smp2p_init_out(&peer, out, 0, 2);
        qcom_smp2p_add_entry(&peer, "master-kernel");
    } else {
        if (qcom_smp2p_check_in(out, 2, 0)) return -14;
        peer.out = out;
        peer.remote_pid = 2;
    }
    *send = qcom_ipcc_id(3, QCOM_IPCC_SIGNAL_SMP2P);
    __asm__ volatile("dsb sy" ::: "memory");
    qcom_glink_init(&s->link, {&d[1], &d[0], tx, txSize}, {&d[3], &d[2], nullptr, 0},
                    kick, const_cast<uint32_t *>(send));
    const QcomGlinkClient client{state, receive};
    auto *channel = qcom_glink_channel(&s->link, "PMIC_RTR_ADSP_APPS", 1024, 8, s->buffers, &client, s, 0);
    if (!channel) return -8;
    const QcomGlinkClient audioClient{audioState, audioReceive};
    auto *audio = qcom_glink_channel(&s->link, "adsp_apps", GPR_MAX_PACKET, audioIntentCount, s->audioBuffers, &audioClient, s, 0);
    IOLockLock(glinkLock);
    activeSession = s;
    activeAudioChannel = audio;
    IOLockUnlock(glinkLock);
    phase(3);
    uint64_t deadline = 0, nextPoll = 0, earliestChangePoll = 0;
    for (;;) {
        if (!peer.in) {
            uint32_t n;
            auto *in = reinterpret_cast<volatile uint32_t *>(item(443, n));
            if (in && n >= QCOM_SMP2P_ITEM_BYTES) peer.in = in;
        }
        uint32_t value, changed;
        if (qcom_smp2p_service(&peer, "slave-kernel", &value, &changed)) {
            *send = qcom_ipcc_id(3, QCOM_IPCC_SIGNAL_SMP2P);
            __asm__ volatile("dsb sy" ::: "memory");
        }
        if (value & 1) {
            IOLockLock(glinkLock);
            activeSession = nullptr;
            activeAudioChannel = nullptr;
            IOLockUnlock(glinkLock);
            return -15;
        }
        IOLockLock(glinkLock);
        if (!s->link.rx.data) {
            if (auto *rx = item(480, rxSize)) {
                if (rxSize < 64 || rxSize > part.size || (rxSize & 7) || d[3] >= rxSize) {
                    activeSession = nullptr;
                    activeAudioChannel = nullptr;
                    IOLockUnlock(glinkLock);
                    return -3;
                }
                qcom_glink_set_rx(&s->link, rx, rxSize);
            }
        }
        if (qcom_glink_poll(&s->link) < 0) {
            activeSession = nullptr;
            activeAudioChannel = nullptr;
            IOLockUnlock(glinkLock);
            return -9;
        }
        const uint64_t now = mach_absolute_time();
        if (s->changed && now >= earliestChangePoll) {
            s->changed = false;
            nextPoll = 0;
        }
        if (channel->up) {
            if (s->ucsiNeedStart && qcom_ucsi_start && !s->ucsiTxLen) {
                const uint32_t n = qcom_ucsi_start(s->ucsiTx);
                if (n && n <= sizeof(s->ucsiTx)) s->ucsiTxLen = n;
                s->ucsiNeedStart = false;
            }
            if (s->ucsiTxLen) {
                if (qcom_glink_send(&s->link, channel, s->ucsiTx, s->ucsiTxLen) == QcomGlinkOk) {
                    s->ucsiTxLen = 0;
                }
            } else if (qcom_ucsi_polling && qcom_ucsi_tick && qcom_ucsi_polling() && now >= s->nextUcsiTick) {
                const uint32_t n = qcom_ucsi_tick(s->ucsiTx);
                if (n && n <= sizeof(s->ucsiTx) &&
                    qcom_glink_send(&s->link, channel, s->ucsiTx, n) != QcomGlinkOk) {
                    s->ucsiTxLen = n;
                }
                clock_interval_to_deadline(20, kMillisecondScale, &s->nextUcsiTick);
            }
            if (s->altmodeNeedEnable) {
                uint32_t req[6] = {kAltmodeOwner, 1u, 0x15u, 0x10u, 0u, 0u}; // ALTMODE_PAN_EN
                if (qcom_glink_send(&s->link, channel, req, sizeof(req)) == QcomGlinkOk) {
                    s->altmodeNeedEnable = false;
                }
            } else if (s->altmodeNeedAck) {
                uint32_t req[6] = {kAltmodeOwner, 1u, 0x15u, 0x11u, s->altmodeAckPort, 0u}; // ALTMODE_PAN_ACK
                if (qcom_glink_send(&s->link, channel, req, sizeof(req)) == QcomGlinkOk) {
                    s->altmodeNeedAck = false;
                }
            }
        }
        // Drain queued fast-charge SET commands serialized cleanly with GET polls.
        if (channel->up && !s->waiting && (s->cmdWaiting || s->cmdHead != s->cmdTail)) {
            if (s->cmdWaiting && now >= s->cmdDeadline) {
                s->cmdWaiting = false;
                ++s->chg.cmdTimeout;
            }
            if (!s->cmdWaiting && s->cmdHead != s->cmdTail) {
                const SetCmd cmd = s->cmdQueue[s->cmdHead];
                uint32_t req[6] = {kOwner, 1u, cmd.op, 0u, cmd.id, cmd.value};
                if (qcom_glink_send(&s->link, channel, req, sizeof(req)) == QcomGlinkOk) {
                    s->cmdHead = static_cast<uint8_t>((s->cmdHead + 1u) & 7u);
                    s->activeCmd = cmd;
                    s->cmdWaiting = true;
                    ++s->chg.cmdSent;
                    s->chg.lastSetOp = cmd.op;
                    s->chg.lastSetId = cmd.id;
                    s->chg.lastSetVal = cmd.value;
                    clock_interval_to_deadline(1500, kMillisecondScale, &s->cmdDeadline);
                }
            }
        } else if (channel->up && now >= nextPoll) {
            if (s->waiting && now >= deadline) { s->waiting = false; ++s->cursor; }
            if (s->cursor == FieldCount) {
                if (qcom_dwc3_vbus && (s->reading.valid & (1u << Online))) {
                    qcom_dwc3_vbus(s->reading.value[Online]);
                }
                evaluateFastCharge(s, s->reading);
                IOLockLock(traceLock);
                trace.chg = s->chg;
                IOLockUnlock(traceLock);
                bool published = opd2404_battery_update(&s->reading);
                const bool online = (s->reading.valid & (1u << Online)) && s->reading.value[Online] == 1;
                const uint32_t pollMs = s->fastPollNeeded
                    ? (s->fastPollMs ? s->fastPollMs : 1000u)
                    : ((s->cmdHead != s->cmdTail) ? 1000u : (online ? 5000u : 10000u));
                IOLockLock(traceLock);
                trace.reading = s->reading;
                trace.chg = s->chg;
                trace.published = published;
                ++trace.cycles;
                IOLockUnlock(traceLock);
                s->reading = {}; s->cursor = 0;
                clock_interval_to_deadline(pollMs, kMillisecondScale, &nextPoll);
                clock_interval_to_deadline(1000, kMillisecondScale, &earliestChangePoll);
            } else if (!s->waiting) {
                uint32_t request[7] = {kOwner, 2, 0x04}; // BC_SET_NOTIFY_REQ
                unsigned bytes = sizeof(request);
                if (s->cursor != -2) {
                    const auto &p = s->cursor < 0 ? gaugeInit : properties[s->cursor];
                    request[1] = 1; request[2] = p.op; request[4] = p.id;
                    request[5] = s->cursor < 0 ? 1u : 0u;
                    bytes = 6 * sizeof(uint32_t);
                }
                if (!qcom_glink_send(&s->link, channel, request, bytes)) {
                    s->waiting = true;
                    clock_interval_to_deadline(1500, kMillisecondScale, &deadline);
                }
            }
        }
        queryAudio(s, audio, now);
        IOLockUnlock(glinkLock);
        IOLockLock(traceLock);
        trace.audioUp = audio && audio->up;
        trace.spf = s->spf;
        trace.gaugeResult = s->gaugeResult;
        trace.chg = s->chg;
        trace.up = channel->up; trace.rx = s->link.rx_messages; trace.tx = s->link.tx_messages;
        IOLockUnlock(traceLock);
        const bool fastAudio = __atomic_load_n(&audioActive, __ATOMIC_ACQUIRE) != 0;
        const bool fastUcsi = channel->up && (s->ucsiTxLen != 0 || (qcom_ucsi_polling && qcom_ucsi_polling()));
        const bool fastCmd = channel->up && (s->cmdWaiting || s->cmdHead != s->cmdTail);
        IOSleep(fastAudio ? 2 : ((channel->up && now >= nextPoll) || fastUcsi || fastCmd ? 10 : 100));
    }
}

extern "C" void opd2404_adsp_audio_attach(Opd2404AdspRxFn rx, void *ctx) {
    __atomic_store_n(&audioRxContext, ctx, __ATOMIC_RELEASE);
    __atomic_store_n(&audioRxCallback, rx, __ATOMIC_RELEASE);
}

extern "C" void opd2404_adsp_audio_set_active(bool active) {
    __atomic_store_n(&audioActive, active ? 1u : 0u, __ATOMIC_RELEASE);
}

extern "C" bool opd2404_adsp_audio_is_ready(void) {
    if (__atomic_load_n(&step, __ATOMIC_ACQUIRE) != 3 || !traceLock) return false;
    IOLockLock(traceLock);
    const bool ready = trace.audioUp && trace.spf.state == SpfReady;
    IOLockUnlock(traceLock);
    return ready;
}

extern "C" int opd2404_adsp_audio_send(const void *data, uint32_t length) {
    if (!glinkLock || !data || !length) return -1;
    IOLockLock(glinkLock);
    int rc = -2;
    if (activeSession && activeAudioChannel && activeAudioChannel->up) {
        rc = qcom_glink_send(&activeSession->link, activeAudioChannel, data, length) == QcomGlinkOk ? 0 : -3;
    }
    IOLockUnlock(glinkLock);
    return rc;
}

extern "C" unsigned opd2404_audio_report(char *out, size_t room) {
    const int stage = __atomic_load_n(&step, __ATOMIC_ACQUIRE);
    if (!stage || stage == -11) return 0;
    IOLockLock(traceLock);
    const auto spf = trace.spf;
    const unsigned up = trace.audioUp;
    IOLockUnlock(traceLock);
    const int n = snprintf(out, room, "glink=%d channel=%u ready=%u state=%u queries=%u replies=%u errors=%u timeouts=%u dsp_status=%u\n",
        stage, up, stage == 3 && up && spf.state == SpfReady ? 1u : 0u,
        spf.state, spf.queries, spf.answers, spf.errors, spf.timeouts, spf.last_status);
    return n > 0 && size_t(n) < room ? unsigned(n) : 0;
}
void worker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "caihong-pmic-glink");
    if (opd2404_sc8547_init) opd2404_sc8547_init();
    auto *session = IONewZero(Session, 1);
    if (session) session->audioBuffers = IONewZero(uint8_t, audioBufferBytes);
    phase(session ? run(session) : -10);
    if (session) {
        if (session->audioBuffers) IODelete(session->audioBuffers, uint8_t, audioBufferBytes);
        IODelete(session, Session, 1);
    }
    thread_terminate(current_thread());
}
}

extern "C" void opd2404_charger_start() {
    unsigned initial = 0;
    if (!__atomic_compare_exchange_n(&started, &initial, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    unsigned fastchgArg = 1;
    if (PE_parse_boot_argn("opd2404-fastchg", &fastchgArg, sizeof(fastchgArg))) {
        __atomic_store_n(&fastchgEnabled, fastchgArg != 0 ? 1 : 0, __ATOMIC_RELEASE);
    }
    traceLock = IOLockAlloc();
    glinkLock = IOLockAlloc();
    if (!traceLock || !glinkLock) { phase(-11); return; }
    opd2404_smc_publish();
    phase(1);
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else phase(-12);
}

extern "C" bool opd2404_charger_state(PadChargerState *out) {
    if (!out || !traceLock || __atomic_load_n(&step, __ATOMIC_ACQUIRE) != 3) return false;
    IOLockLock(traceLock);
    *out = trace.chg;
    IOLockUnlock(traceLock);
    return true;
}

extern "C" int opd2404_fastchg_get_enable(void) {
    return __atomic_load_n(&fastchgEnabled, __ATOMIC_ACQUIRE);
}

extern "C" int opd2404_fastchg_set_enable(int enable) {
    __atomic_store_n(&fastchgEnabled, enable != 0 ? 1 : 0, __ATOMIC_RELEASE);
    if (glinkLock) {
        IOLockLock(glinkLock);
        if (activeSession) activeSession->changed = true;
        IOLockUnlock(glinkLock);
    }
    return 0;
}

extern "C" unsigned opd2404_pmic_report(char *out, size_t room) {
    int stage = __atomic_load_n(&step, __ATOMIC_ACQUIRE);
    if (!stage || stage == -11) return 0;
    IOLockLock(traceLock);
    auto t = trace;
    IOLockUnlock(traceLock);
    const auto &v = t.reading.value;
    const auto &c = t.chg;
    int n = snprintf(out, room,
        "OPD2404 pmic: stage=%d up=%u rx=%u tx=%u cycles=%u valid=%x online=%d status=%d soc=%d "
        "batt_uv=%d batt_ua=%d uah=%d temp=%d usb_uv=%d usb_vmax=%d usb_ua=%d icl_ua=%d max_ua=%d "
        "enabled=%d health=%d type=%d gauge=%d adapter=%d subtype=%d collapse=%d fv=%d published=%u "
        "fastchg=%u mode=%u hv=%u therm_susp=%u pd_mv=%u qc_mv=%u fv_set=%u tgt_icl=%u app_icl=%u "
        "tgt_fcc=%u app_fcc=%u ceil_icl=%u cmd=%u/%u/%u/%u last=%x:%u=%u(rc=%d)\n",
        stage, t.up, t.rx, t.tx, t.cycles, t.reading.valid, v[Online], v[Status], v[Capacity],
        v[Voltage], v[Current], v[Charge], v[Temperature], v[UsbVoltage], v[UsbVoltageMax],
        v[UsbCurrent], v[UsbLimit], v[UsbMax], v[ChargerEnabled], v[Health], v[ChargeType],
        t.gaugeResult, v[AdapterType], v[AdapterSubtype], v[VbusCollapse], v[BatteryVoltageMax],
        t.published, c.fastchgEnabled, c.mode, c.hvStage, c.thermalSuspended, c.pdRequestedMv,
        c.qcRequestedMv, c.appliedFvMv, c.targetIclUa, c.appliedIclUa, c.targetFccUa, c.appliedFccUa,
        c.collapseCeilingUa, c.cmdSent, c.cmdOk, c.cmdErr, c.cmdTimeout, c.lastSetOp, c.lastSetId,
        c.lastSetVal, c.lastSetRc);
    if (n <= 0 || static_cast<size_t>(n) >= room) return 0;
    size_t used = static_cast<size_t>(n);
    if (opd2404_sc8547_report && used + 1 < room) {
        used += opd2404_sc8547_report(out + used, room - used);
    }
    return static_cast<unsigned>(used);
}
