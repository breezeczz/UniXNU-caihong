// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include "PadBattery.h"

class AppleSmartBatteryPack : public IOService {
    OSDeclareDefaultStructors(AppleSmartBatteryPack)
public:
    void refresh(const int32_t *v, uint32_t valid) {
        const uint32_t cap = static_cast<uint32_t>((v[Capacity] + 50) / 100);
        const uint32_t rawCap = static_cast<uint32_t>(v[Charge] / 1000);
        const uint32_t fullCap = (valid & (1u << Full)) && v[Full] > 0 ? static_cast<uint32_t>(v[Full] / 1000) : rawCap;
        const uint32_t designCap = (valid & (1u << DesignCapacity)) && v[DesignCapacity] > 0
            ? static_cast<uint32_t>(v[DesignCapacity] / 1000) : fullCap;
        const uint32_t mv = static_cast<uint32_t>(v[Voltage] / 1000);
        const int32_t ma = -(v[Current] / 1000);
        uint32_t maxPct = 100;
        if (fullCap && designCap) {
            uint64_t pct = (static_cast<uint64_t>(fullCap) * 100ULL + designCap / 2ULL) / designCap;
            maxPct = pct > 100 ? 100 : static_cast<uint32_t>(pct);
        }
        setProperty("ID", 0ULL, 32);
        setProperty("PackIndex", 0ULL, 32);
        setProperty("PackID", 0ULL, 32);
        setProperty("BankCount", 0ULL, 32);
        setProperty("Serial", "OPDE04F9D16");
        setProperty("BatterySerialNumber", "OPDE04F9D16");
        setProperty("CurrentCapacity", cap, 32);
        setProperty("MaxCapacity", 100ULL, 32);
        setProperty("RemainingCapacity", rawCap, 32);
        setProperty("AppleRawCurrentCapacity", rawCap, 32);
        setProperty("AppleRawMaxCapacity", fullCap, 32);
        setProperty("NominalChargeCapacity", fullCap, 32);
        setProperty("DesignCapacity", designCap, 32);
        setProperty("MaximumCapacityPercent", maxPct, 32);
        setProperty("Voltage", mv, 32);
        setProperty("AverageCurrent", static_cast<uint64_t>(static_cast<int64_t>(ma)), 32);
        setProperty("CycleCount", 0ULL, 32);
        setProperty("BatteryInstalled", v[Present] == 1);
        setProperty("FullyCharged", v[Present] == 1 && v[Status] == 4);
        setProperty("PermanentFailureStatus", 0ULL, 32);
        if (OSDictionary *bd = OSDictionary::withCapacity(10)) {
            auto putU32 = [&](const char *k, uint32_t val) {
                if (OSNumber *n = OSNumber::withNumber(val, 32)) { bd->setObject(k, n); n->release(); }
            };
            if (OSString *s = OSString::withCString("OPDE04F9D16")) { bd->setObject("Serial", s); s->release(); }
            putU32("CycleCount", 0);
            putU32("DesignCapacity", designCap);
            putU32("AppleRawMaxCapacity", fullCap);
            putU32("NominalChargeCapacity", fullCap);
            putU32("RemainingCapacity", rawCap);
            putU32("Voltage", mv);
            putU32("Qmax", fullCap);
            setProperty("BatteryData", bd);
            bd->release();
        }
    }
};
OSDefineMetaClassAndStructors(AppleSmartBatteryPack, IOService)

class CaihongBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(CaihongBattery)
    AppleSmartBatteryPack *pack0 = nullptr;
    void flag(const char *name, bool value) {
        const OSSymbol *key = OSSymbol::withCString(name);
        if (key) setPSProperty(key, value ? kOSBooleanTrue : kOSBooleanFalse);
        OSSafeReleaseNULL(key);
    }
    void number(const char *name, uint32_t value) {
        const OSSymbol *key = OSSymbol::withCString(name);
        OSNumber *n = OSNumber::withNumber(value, 32);
        if (key && n) setPSProperty(key, n);
        OSSafeReleaseNULL(key);
        OSSafeReleaseNULL(n);
    }
    void string(const char *name, const char *value) {
        const OSSymbol *key = OSSymbol::withCString(name);
        OSString *s = OSString::withCString(value);
        if (key && s) setPSProperty(key, s);
        OSSafeReleaseNULL(key);
        OSSafeReleaseNULL(s);
    }
public:
    void attachPack(const int32_t *v, uint32_t valid) {
        if (pack0) { pack0->refresh(v, valid); return; }
        auto *p = new AppleSmartBatteryPack;
        if (!p) return;
        if (!p->init() || !p->attach(this)) { p->release(); return; }
        p->refresh(v, valid);
        p->registerService();
        pack0 = p;
    }
    void refresh(const int32_t *v, uint32_t valid) {
        const bool present = (v[Present] == 1);
        const bool online = (v[Online] == 1);
        const bool fullyCharged = (present && v[Status] == 4);
        // The firmware can report CHARGING while the adapter is supplying only
        // part of the system load. The gauge measures the current into the cell.
        const bool charging = (present && online && v[Status] == 1 && v[Current] < 0);
        setBatteryInstalled(present);
        setExternalConnected(online);
        flag("AppleRawExternalConnected", online);
        flag("FullyCharged", fullyCharged);
        setIsCharging(charging);
        setCurrentCapacity((v[Capacity] + 50) / 100);
        setMaxCapacity(100);
        setVoltage(v[Voltage] / 1000);
        // OnePlus reports negative battery current into the cell; IOKit expects positive.
        setAmperage(-(v[Current] / 1000));
        number("InstantAmperage", static_cast<uint32_t>(-(v[Current] / 1000)));
        number("AppleRawCurrentCapacity", v[Charge] / 1000);
        const uint32_t fullCap = (valid & (1u << Full)) && v[Full] > 0 ? static_cast<uint32_t>(v[Full] / 1000) : 0;
        const uint32_t designCap = (valid & (1u << DesignCapacity)) && v[DesignCapacity] > 0
            ? static_cast<uint32_t>(v[DesignCapacity] / 1000) : 0;
        if (fullCap) {
            number("AppleRawMaxCapacity", fullCap);
            number("NominalChargeCapacity", fullCap);
        }
        if (designCap) number("DesignCapacity", designCap);
        if (fullCap && designCap) {
            uint64_t pct = (static_cast<uint64_t>(v[Full]) * 100ULL + static_cast<uint64_t>(v[DesignCapacity]) / 2ULL) /
                           static_cast<uint64_t>(v[DesignCapacity]);
            if (pct > 100) pct = 100;
            number("MaximumCapacityPercent", static_cast<uint32_t>(pct));
        }
        // PMIC GLINK reports centi-Celsius (e.g. 2300 = 23.00 C); IOPMPowerSource expects deci-Kelvin (2962 = 296.2 K).
        if (v[Temperature] >= -4000 && v[Temperature] <= 12000)
            number("Temperature", static_cast<uint32_t>((v[Temperature] + 27315) / 10));
        if (valid & (1u << UsbLimit)) setExternalChargeCapable(online && v[UsbLimit] > 0);
        number("CycleCount", 0);
        number("BatteryPackCount", 1);
        string("Serial", "OPDE04F9D16");
        string("BatterySerialNumber", "OPDE04F9D16");
        if (OSDictionary *bd = OSDictionary::withCapacity(8)) {
            auto putU32 = [&](const char *k, uint32_t val) {
                if (OSNumber *n = OSNumber::withNumber(val, 32)) { bd->setObject(k, n); n->release(); }
            };
            if (OSString *s = OSString::withCString("OPDE04F9D16")) { bd->setObject("Serial", s); s->release(); }
            putU32("CycleCount", 0);
            if (designCap) putU32("DesignCapacity", designCap);
            if (fullCap) {
                putU32("AppleRawMaxCapacity", fullCap);
                putU32("NominalChargeCapacity", fullCap);
            }
            putU32("RemainingCapacity", static_cast<uint32_t>(v[Charge] / 1000));
            putU32("Voltage", static_cast<uint32_t>(v[Voltage] / 1000));
            const OSSymbol *bdKey = OSSymbol::withCString("BatteryData");
            if (bdKey) { setPSProperty(bdKey, bd); bdKey->release(); }
            bd->release();
        }
        if (OSDictionary *chargerData = OSDictionary::withCapacity(2)) {
            if (OSNumber *ncr = OSNumber::withNumber(0ULL, 32)) {
                chargerData->setObject("NotChargingReason", ncr);
                ncr->release();
            }
            const OSSymbol *cdKey = OSSymbol::withCString("ChargerData");
            if (cdKey) {
                setPSProperty(cdKey, chargerData);
                cdKey->release();
            }
            chargerData->release();
        }
        PadChargerState chg{};
        const bool haveChg = opd2404_charger_state(&chg);
        if (online) {
            const uint32_t usbMv = (valid & (1u << UsbVoltage)) && v[UsbVoltage] > 0
                ? static_cast<uint32_t>(v[UsbVoltage] / 1000) : 5000u;
            uint32_t usbMa = (valid & (1u << UsbLimit)) && v[UsbLimit] > 0
                ? static_cast<uint32_t>(v[UsbLimit] / 1000) : 500u;
            if ((valid & (1u << UsbCurrent)) && v[UsbCurrent] > 0) {
                const uint32_t curMa = static_cast<uint32_t>(v[UsbCurrent] / 1000);
                if (curMa > usbMa) usbMa = curMa;
            }
            const uint32_t watts = static_cast<uint32_t>((static_cast<uint64_t>(usbMv) * usbMa + 500000ULL) / 1000000ULL);
            const char *desc = "USB Power Adapter";
            if (haveChg) {
                switch (chg.mode) {
                case 6: desc = "USB-C PD Fast Charger (9V)"; break;
                case 5: desc = "USB-C PD Power Adapter"; break;
                case 8: desc = "Quick Charge Fast Charger (9V)"; break;
                case 7: desc = "Quick Charge Power Adapter"; break;
                case 4: desc = "USB-C Power Adapter"; break;
                case 3: desc = "USB Wall Charger"; break;
                case 2: desc = "USB CDP Port"; break;
                case 1: desc = "USB Host Port"; break;
                default: break;
                }
            }
            if (OSDictionary *ad = OSDictionary::withCapacity(6)) {
                auto putU32 = [&](const char *k, uint32_t val) {
                    if (OSNumber *n = OSNumber::withNumber(val, 32)) { ad->setObject(k, n); n->release(); }
                };
                putU32("Watts", watts ? watts : 1u);
                putU32("AdapterVoltage", usbMv);
                putU32("Current", usbMa);
                ad->setObject("IsWireless", kOSBooleanFalse);
                if (OSString *s = OSString::withCString(desc)) {
                    ad->setObject("Name", s);
                    ad->setObject("Description", s);
                    s->release();
                }
                const OSSymbol *adKey = OSSymbol::withCString("AdapterDetails");
                if (adKey) { setPSProperty(adKey, ad); adKey->release(); }
                ad->release();
            }
        } else {
            const OSSymbol *adKey = OSSymbol::withCString("AdapterDetails");
            if (adKey) { removeProperty(adKey); adKey->release(); }
        }
        if (haveChg) {
            if (OSDictionary *cc = OSDictionary::withCapacity(28)) {
                auto putU32 = [&](const char *k, uint32_t val) {
                    if (OSNumber *n = OSNumber::withNumber(val, 32)) { cc->setObject(k, n); n->release(); }
                };
                putU32("FastChargeEnabled", chg.fastchgEnabled);
                putU32("Mode", chg.mode);
                putU32("HvStage", chg.hvStage);
                putU32("ThermalSuspended", chg.thermalSuspended);
                putU32("AdapterType", (valid & (1u << AdapterType)) ? static_cast<uint32_t>(v[AdapterType]) : 0u);
                putU32("AdapterSubtype", (valid & (1u << AdapterSubtype)) ? static_cast<uint32_t>(v[AdapterSubtype]) : 0u);
                putU32("UsbVoltageMV", (valid & (1u << UsbVoltage)) && v[UsbVoltage] > 0 ? static_cast<uint32_t>(v[UsbVoltage] / 1000) : 0u);
                putU32("UsbVoltageMaxMV", (valid & (1u << UsbVoltageMax)) && v[UsbVoltageMax] > 0 ? static_cast<uint32_t>(v[UsbVoltageMax] / 1000) : 0u);
                putU32("UsbCurrentMA", (valid & (1u << UsbCurrent)) && v[UsbCurrent] > 0 ? static_cast<uint32_t>(v[UsbCurrent] / 1000) : 0u);
                putU32("UsbLimitMA", (valid & (1u << UsbLimit)) && v[UsbLimit] > 0 ? static_cast<uint32_t>(v[UsbLimit] / 1000) : 0u);
                putU32("UsbMaxMA", (valid & (1u << UsbMax)) && v[UsbMax] > 0 ? static_cast<uint32_t>(v[UsbMax] / 1000) : 0u);
                putU32("VbusCollapse", (valid & (1u << VbusCollapse)) ? static_cast<uint32_t>(v[VbusCollapse]) : 0u);
                putU32("RequestedPDMV", chg.pdRequestedMv);
                putU32("RequestedQCMV", chg.qcRequestedMv);
                putU32("AppliedFVMV", chg.appliedFvMv);
                putU32("TargetICLMA", chg.targetIclUa / 1000u);
                putU32("AppliedICLMA", chg.appliedIclUa / 1000u);
                putU32("TargetFCCMA", chg.targetFccUa / 1000u);
                putU32("AppliedFCCMA", chg.appliedFccUa / 1000u);
                putU32("CollapseCeilingMA", chg.collapseCeilingUa / 1000u);
                putU32("CmdSent", chg.cmdSent);
                putU32("CmdOk", chg.cmdOk);
                putU32("CmdErr", chg.cmdErr);
                putU32("CmdTimeout", chg.cmdTimeout);
                putU32("LastSetOp", chg.lastSetOp);
                putU32("LastSetId", chg.lastSetId);
                putU32("LastSetRc", static_cast<uint32_t>(chg.lastSetRc));
                setProperty("CaihongCharger", cc);
                cc->release();
            }
        }
        updateStatus();
        attachPack(v, valid);
    }
};
OSDefineMetaClassAndStructors(CaihongBattery, IOPMPowerSource)

extern kmod_info_t g_kernel_kmod_info;
extern "C" void pad_battery_class_init() __asm__("__GLOBAL__sub_I_PadBattery.cpp");

// Called only on the PMIC transport thread.
extern "C" void opd2404_touch_power_connected(bool) __attribute__((weak_import));
extern "C" bool opd2404_battery_update(const PadBatteryReading *r)
{
    const int32_t *v = r->value;
    if ((r->valid & 0xff) != 0xff || unsigned(v[Capacity]) > 10000 ||
        unsigned(v[Online]) > 1 || unsigned(v[Present]) > 1 || unsigned(v[Status]) > 4 ||
        v[Voltage] <= 0 || v[Charge] < 0) return false;
    if (opd2404_touch_power_connected) opd2404_touch_power_connected(v[Online] != 0);
    static CaihongBattery *battery;
    static bool registeredClass;
    static bool failedRegistration;
    if (!registeredClass) {
        if (failedRegistration) return false;
        void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (!handle) return false;
        pad_battery_class_init();
        if (OSMetaClass::postModLoad(handle) != 0) {
            failedRegistration = true;
            return false;
        }
        registeredClass = true;
    }
    opd2404_smc_update(*r);
    if (battery) { battery->refresh(v, r->valid); return true; }
    CaihongBattery *source = new CaihongBattery;
    if (!source) return false;
    if (!source->init() || !source->attach(IOService::getPlatform())) { source->release(); return false; }
    source->refresh(v, r->valid);
    source->registerService();
    battery = source;
    return true;
}
