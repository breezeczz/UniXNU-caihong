// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// The first eight fields must all come from the same complete poll.
enum PadBatteryField { Online, Status, Present, Capacity, Voltage, Current, Charge, Temperature,
                       UsbVoltage, UsbCurrent, UsbLimit, Full, UsbMax, ChargerEnabled, Health, ChargeType,
                       AdapterType, DesignCapacity, UsbVoltageMax, AdapterSubtype, VbusCollapse,
                       BatteryVoltageMax, FieldCount };
struct PadBatteryReading {
    uint32_t valid;
    int32_t value[FieldCount];
};
struct PadChargerState {
    uint32_t fastchgEnabled;
    uint32_t thermalSuspended;
    uint32_t pdRequestedMv;
    uint32_t qcRequestedMv;
    uint32_t targetIclUa;
    uint32_t appliedIclUa;
    uint32_t targetFccUa;
    uint32_t appliedFccUa;
    uint32_t appliedFvMv;
    uint32_t collapseCeilingUa;
    uint32_t cmdSent;
    uint32_t cmdOk;
    uint32_t cmdErr;
    uint32_t cmdTimeout;
    uint32_t lastSetOp;
    uint32_t lastSetId;
    uint32_t lastSetVal;
    int32_t lastSetRc;
    uint8_t qcDetectSent;
    uint8_t hvStage; // 0=idle, 1=drop_icl_500, 2=wait_9v, 3=active_9v, 4=fallback_5v
    uint8_t mode; // 0=battery, 1=sdp, 2=cdp, 3=dcp, 4=typec, 5=pd5v, 6=pd9v, 7=qc5v, 8=qc9v
};
extern "C" bool opd2404_battery_update(const PadBatteryReading *);
extern "C" bool opd2404_charger_state(PadChargerState *);
void opd2404_smc_update(const PadBatteryReading &);
void opd2404_smc_publish();
