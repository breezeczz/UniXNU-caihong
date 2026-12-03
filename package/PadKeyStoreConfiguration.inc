// SPDX-License-Identifier: BSD-2-Clause-Patent
        // OPD2404 macOS 26C5035r AppleKeyStore selector completion & telemetry
        // (adapted from ios-on-switch-lmao AKSSelectors.h).
        // Selector 31 queries one bag handle and reads a DER dictionary; the
        // local unencrypted Data profile has no per-bag configuration.
        case 31: {
            if (args->scalarInputCount != 1 || !args->scalarInput || args->scalarOutputCount != 0 ||
                args->structureInputSize != 0 || args->structureInputDescriptor) {
                rc = kIOReturnBadArgument;
                break;
            }
            constexpr uint8_t emptyConfiguration[] = {0x31, 0x00}; // Empty DER SET.
            rc = writeOutput(args, emptyConfiguration, sizeof emptyConfiguration);
            if (rc == kIOReturnSuccess)
                __atomic_fetch_add(&opd2404_aks_stats[5], 1ULL, __ATOMIC_RELAXED);
            break;
        }
        // kSelLockDevice (8), kSelLockDeviceNow (32), kSelAssertPromote (100):
        // harmless no-op acknowledgements in an unencrypted software-ACM profile.
        case 8:
        case 32:
        case 100:
            args->scalarOutputCount = 0;
            rc = kIOReturnSuccess;
            __atomic_fetch_add(&opd2404_aks_stats[1], 1ULL, __ATOMIC_RELAXED);
            break;
        // kSelNotifyStateSet (102) / kSelNotifyStateIsSet (103): track persisted
        // notification-armed flag so clients polling selector 103 succeed instead
        // of receiving kAksUnsupported.
        case 102:
            __atomic_store_n(&opd2404_aks_stats[4], 1ULL, __ATOMIC_RELEASE);
            args->scalarOutputCount = 0;
            rc = kIOReturnSuccess;
            __atomic_fetch_add(&opd2404_aks_stats[1], 1ULL, __ATOMIC_RELAXED);
            break;
        case 103:
            if (args->scalarOutputCount < 1 || !args->scalarOutput) {
                rc = kIOReturnBadArgument;
                break;
            }
            args->scalarOutput[0] = __atomic_load_n(&opd2404_aks_stats[4], __ATOMIC_ACQUIRE);
            args->scalarOutputCount = 1;
            rc = kIOReturnSuccess;
            __atomic_fetch_add(&opd2404_aks_stats[1], 1ULL, __ATOMIC_RELAXED);
            break;
        // kSelSeSupportInRecovery (107): report no hardware SE in recovery cleanly.
        case 107:
            if (args->scalarInputCount != 0 || args->scalarOutputCount != 1 || !args->scalarOutput) {
                rc = kIOReturnBadArgument;
                break;
            }
            args->scalarOutput[0] = 0;
            rc = kIOReturnSuccess;
            __atomic_fetch_add(&opd2404_aks_stats[1], 1ULL, __ATOMIC_RELAXED);
            break;
