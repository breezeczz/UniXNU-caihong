// SPDX-License-Identifier: BSD-2-Clause-Patent
    static int padApiPowerTrampoline(void *owner, unsigned long ordinal)
    {
        return static_cast<int>(static_cast<NativeLegacyDisplay *>(owner)->setAPIPowerState(ordinal, nullptr));
    }

    IOReturn setAPIPowerState(unsigned long ordinal, IOService *) override
    {
        opd2404_register_gop_power_fn(&NativeLegacyDisplay::padApiPowerTrampoline);
        opd2404_note_gop_power_request(ordinal);
        if (ordinal > 1 || !logicalPM || !primary || !bootMapping)
            return kIOReturnUnsupported;
#ifndef OPD2404_DIRECT_GOP
        if (!ordinal) return kIOReturnUnsupported;
#endif
        auto *loop = getWorkLoop();
        if (!loop)
            return kIOReturnNotReady;
        return loop->runAction([](OSObject *owner, void *argument, void *, void *, void *) -> IOReturn {
            auto *display = static_cast<NativeLegacyDisplay *>(owner);
            const uint32_t on = argument != nullptr;
#ifdef OPD2404_DIRECT_GOP
            const bool wasBlanked = display->padBlanked;
            if (!on && !display->padBlankForSleep()) {
                native_legacy_pm_observed(5, kIOReturnNotReady, on);
                return kIOReturnNotReady;
            }
            if (on && native_ufs_dpu_step) {
                native_ufs_dpu_step(70u, display->padActivePanelHz,
                                    display->padDeepAsleep ? 1u : 0u,
                                    display->padDsiAsleep ? 1u : 0u,
                                    wasBlanked ? 1u : 0u, 0u, 0u);
            }
#if PAD_BACKLIGHT_PM
            // On wake, bring physical MDSS/DSI/panel online BEFORE notifying the display
            // family (applyStateRequest(1)) so no WindowServer/CoreDisplay callback can
            // observe controller=ON while MDSS_CORE_GDSC is still collapsed.
            if (on && !display->padPanelStandby(false)) {
                IOLog("OPD2404 DPU: setAPIPowerState(1) padPanelStandby(false) failed (hz=%u fail=%u pkt=%#x)\n",
                      display->padActivePanelHz, padPanelDiag.failure, padPanelDiag.failedPacket);
                if (native_ufs_dpu_step) {
                    native_ufs_dpu_step(63u, display->padActivePanelHz, 1u,
                                        padPanelDiag.failure, 1u, padPanelDiag.esdFailures,
                                        padPanelDiag.failedPacket);
                }
                display->padBlanked = wasBlanked;
                display->padArmVblank();
                native_legacy_pm_observed(5, kIOReturnNotReady, on);
                return kIOReturnNotReady;
            }
#endif
#endif
            // Only mark controller/panel power ON when waking; forcing them ON
            // during ordinal==0 breaks macOS display sleep state transitions.
            if (on) opd2404_note_gop_power_on(display);
            OriginalLegacyStateRequest state{0, on, 0, on, 1, {}};
            const IOReturn status = display->applyStateRequest(&state, false);
#ifdef OPD2404_DIRECT_GOP
            if (status == kIOReturnSuccess) {
#if PAD_BACKLIGHT_PM
                if (on && native_ufs_dpu_step) {
                    native_ufs_dpu_step(76u, display->padActivePanelHz, 0u, 0u, 1u, 0u, 0u);
                }
                // The glass has already left DCS sleep on wake; now turn LEDs on.
                // On sleep, darken LEDs first, then put panel/DSI/MDSS to sleep.
                if (!opd2404_backlight_power(on) ||
                    (!on && !display->padPanelStandby(true))) {
                    IOLog("OPD2404 DPU: setAPIPowerState(%u) physical transition failed (hz=%u fail=%u pkt=%#x)\n",
                          on, display->padActivePanelHz, padPanelDiag.failure, padPanelDiag.failedPacket);
                    if (native_ufs_dpu_step) {
                        native_ufs_dpu_step(on ? 63u : 62u, display->padActivePanelHz, 0u,
                                            padPanelDiag.failure, on, padPanelDiag.esdFailures,
                                            padPanelDiag.failedPacket);
                    }
                    // Undo both the family power state and physical
                    // transition on failure. Preserve the last successful
                    // sleep state for the next request.
                    if (wasBlanked) {
                        (void)opd2404_backlight_power(false);
                        (void)display->padPanelStandby(true);
                    } else if (display->padPanelStandby(false)) {
                        (void)opd2404_backlight_power(true);
                    }
                    const uint32_t prior = wasBlanked ? 0u : 1u;
                    OriginalLegacyStateRequest rollback{0,prior,0,prior,1,{}};
                    (void)display->applyStateRequest(&rollback,false);
                    display->padBlanked = wasBlanked;
                    display->padArmVblank();
                    native_legacy_pm_observed(5, kIOReturnNotReady, on);
                    return kIOReturnNotReady;
                }
#endif
                display->padBlanked = !on;
                opd2404_gop_set_asleep(!on);
                if (!on) __atomic_store_n(&opd2404_dpu_stuck_since_cnt, 0ULL, __ATOMIC_RELEASE);
                IOLog("OPD2404 DPU: setAPIPowerState(%u) ok (hz=%u deep=%u)\n",
                      on, display->padActivePanelHz, display->padDeepAsleep ? 1u : 0u);
                if (native_ufs_dpu_step) {
                    native_ufs_dpu_step(on ? 61u : 60u, display->padActivePanelHz,
                                        display->padDeepAsleep ? 1u : 0u, 0u, on, 0u, 0u);
                }
                display->padArmVblank();
            } else {
                if (on && wasBlanked) {
                    (void)opd2404_backlight_power(false);
                    (void)display->padPanelStandby(true);
                }
                display->padBlanked = wasBlanked;
            }
#endif
            native_legacy_pm_observed(5, status, on);
            return status;
        }, this, reinterpret_cast<void *>(ordinal));
    }
