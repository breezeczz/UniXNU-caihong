#!/usr/bin/env python3
"""Compose the board's macOS GOP backend and its startup providers."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys


TREE = Path(__file__).resolve().parents[1]
DEVICE = Path(os.environ["UNIXNU_DEVICE"]).resolve()


def main():
    if os.environ.get("XNU_SOURCE_STORAGE") != "1":
        print("OPD2404 display archive is prepared only in the storage build")
        return
    sys.path.insert(0, str(TREE / "scripts"))
    sys.path.insert(0, str(TREE / "kits/XnuPrelink"))
    from kc_image import Image
    abi = json.loads((TREE / "scripts/legacy-display-26C5035r.json").read_text())
    cache = (DEVICE / "out/build/ipsw/26C5035r/kernelcache.decompressed").read_bytes()
    if hashlib.sha256(cache).hexdigest() != abi["kernelcache_sha256"]:
        raise SystemExit("Original display ABI belongs to a different kernelcache")
    root = Image(cache)
    pointers = root.fixups()
    base = int(abi["vtable"], 16)
    oracle_record = json.loads((DEVICE / "evidence/display-oracle-source.json").read_text())
    oracle_bytes = (DEVICE / oracle_record["decompressed_path"]).read_bytes()
    if hashlib.sha256(oracle_bytes).hexdigest() != oracle_record["decompressed_sha256"]:
        raise SystemExit("Concrete original display reference differs from its recorded input")
    oracle = Image(oracle_bytes)
    oracle_pointers = oracle.fixups()
    entry = Image(oracle_bytes, oracle.entries["com.apple.driver.AppleParavirtGPUIOGPUFamily"][1])
    original_family = Image(cache, root.entries["com.apple.iokit.IOMobileGraphicsFamily"][1])
    # The original user client tests byte 0x8c before dispatching setAPIPowerState.
    # The donor display enables it in start_hardware after accepting scanout.
    if (entry.read(0xfffffe00086c9da8, 8) != bytes.fromhex("2800805268320239")
            or original_family.read(0xfffffe000ac19c50, 8) != bytes.fromhex("08304239e8020036")):
        raise SystemExit("Review the original macOS framebuffer API-power capability")
    if (original_family.read(0xfffffe000ac30cec, 4) != bytes.fromhex("a8d661b9")
            or original_family.read(0xfffffe000ac30d54, 4) != bytes.fromhex("a8da61b9")
            or original_family.read(0xfffffe000ac27ce0, 4) != bytes.fromhex("c8d661b9")):
        raise SystemExit("Review the original macOS framebuffer controller and panel power fields")
    oracle_table = next(address for address, names in entry.symbols().items()
                        if "__ZTV20AppleParavirtDisplay" in names) + 16
    oracle_family = Image(oracle_bytes, oracle.entries["com.apple.iokit.IOMobileGraphicsFamily"][1])
    family_table = next(address for address, names in oracle_family.symbols().items()
                        if "__ZTV25IOMobileFramebufferLegacy" in names) + 16
    timing_query = oracle_pointers[oracle_table + 470 * 8][0]
    cleanup = oracle_pointers[family_table + 471 * 8][0]
    if ("__ZNK20AppleParavirtDisplay19are_timings_enabledEv" not in entry.symbols().get(timing_query, ())
            or "__ZN25IOMobileFramebufferLegacy25clear_up_swap_queue_gatedEv" not in oracle_family.symbols().get(cleanup, ())
            or oracle_pointers[oracle_table + 471 * 8][0] != cleanup
            or int(abi["bindings"]["__ZN25IOMobileFramebufferLegacy25clear_up_swap_queue_gatedEv"], 16)
            != pointers[base + 471 * 8][0]):
        raise SystemExit("Review the original macOS timing predicate and gated swap cleanup")
    overridden_pure = []
    for index, (target, diversity) in enumerate(abi["slots"]):
        expected = (int(target, 16), 1, 0, int(diversity, 16), 1)
        # The reviewed fixture stores the address point (slot 0), not _ZTV's
        # preceding offset-to-top and RTTI words.
        actual = pointers.get(base + index * 8)
        if not actual or oracle_pointers.get(family_table + index * 8)[1:] != actual[1:]:
            raise SystemExit("Concrete reference carries a different original display family")
        if actual != expected:
            concrete = oracle_pointers.get(oracle_table + index * 8)
            if (index not in (318, 320, 361, 362) or actual[0] != int(abi["pure_target"], 16)
                    or expected[0] != actual[0] or actual[1:3] != (1, 0) or actual[4] != 1
                    or not concrete or concrete[1:] != expected[1:]):
                raise SystemExit(f"Original display vtable slot {index} differs from the qualified fixture")
            overridden_pure.append(index)
    reference = DEVICE / "sources/UniXNU-sheng/scripts/build-gop-legacy-display-27.py"
    reference_source = reference.read_text()
    source = reference_source[:reference_source.index("# The keystore state service (AppleKeyStoreState)")]
    source = source.replace("ROOT / 'kits/sheng/LegacyDisplayProbe.cpp'", "ROOT / 'kits/opd2404/PadLegacyDisplay.cpp'")
    original_name = "    mangled = f'_ZN25IOMobileFramebufferLegacy{len(name)}{name}{suffix}'"
    if source.count(original_name) != 1:
        raise SystemExit("Review the original display discriminator recipe")
    source = source.replace(original_name,
        "    cv = 'K' if PROTOTYPES.get(base, '').endswith(' const') else ''\n"
        "    mangled = f'_ZN{cv}25IOMobileFramebufferLegacy{len(name)}{name}{suffix}'")
    driver_dir = DEVICE / "sources/UniXNU/drivers/GopFramebuffer"
    board_power = DEVICE / "package/PadLegacyFramebufferPower.inc"
    board_mode = DEVICE / "package/PadLegacyDigitalMode.inc"
    display_source = (driver_dir / "NativeLegacyDisplay.cpp").read_text()
    queue_start = display_source.index("    // swap_wait_gated gives up on a swap")
    queue_end = display_source.index("\n    }\n#endif", queue_start) + len("\n    }")
    if display_source[queue_start:queue_end].count("bool cancelSwapsAfterTimeout() override") != 1:
        raise SystemExit("Review the upstream swap queue cleanup")
    board_queue = DEVICE / "package/PadLegacySwapQueue.inc"
    display_source = (display_source[:queue_start] + board_queue.read_text().rstrip()
                      + display_source[queue_end:])
    # The firmware GOP presents BGRX with the sRGB primaries published by
    # GopFramebuffer. Report that same default to macOS when it selects a mode.
    for previous, selected in (
        ('attributes->setObject("DefaultColorSpaceIsSRGB",kOSBooleanFalse)',
         'attributes->setObject("DefaultColorSpaceIsSRGB",kOSBooleanTrue)'),
        # EDID 1.4 feature bits: preferred timing and standard sRGB. The
        # existing primaries, gamma, timing and checksum code apply to both.
        ("edid[24]=0x02;", "edid[24]=0x06;"),
        # NativeAdrenoMetalV2 writes linear BGRA8888 rows at plane 0 offset 0
        # for both plain 'BGRA' (0x42475241) and Apple's '&BGA' (0x26424741,
        # 1 plane) CAMetalLayer drawables (framebufferOnly=YES). Advertise
        # compression support so WindowServer detaches '&BGA' CAMetalLayers
        # directly to the SM8650 DPU using plane 0's linear stride.
        ('!putNumber(source,"IOMFBMaxCompressedSizeInBytes",0)',
         '!putNumber(source,"IOMFBMaxCompressedSizeInBytes",32u*1024u*1024u) ||\n'
         '               !putNumber(source,"IOMFBCompressionSupport",1) ||\n'
         '               !putNumber(source,"IOMFBAsyncRGBCompressionSupport",0)'),
        ('extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);',
         'extern "C" uint64_t native_legacy_surface_stride(OSObject *),native_legacy_surface_allocation(OSObject *);\n'
         'extern "C" uint64_t native_legacy_surface_plane_stride(OSObject *, uint32_t);'),
        ('static inline bool nativeBgra(uint32_t format,uint32_t planes) {\n'
         '    return (format==0x42475241 && !planes) || (format==0x26424741 && planes<=1);\n'
         '}',
         'static inline bool nativeBgra(uint32_t format,uint32_t planes) {\n'
         '    return (format==0x42475241 && !planes) || (format==0x26424741 && planes<=1);\n'
         '}\n'
         'static inline uint64_t padSurfaceStride(OSObject *surface) {\n'
         '    if (!surface) return 0;\n'
         '    if (native_legacy_surface_format(surface)==0x26424741u && native_legacy_surface_planes(surface)==1u) {\n'
         '        const uint64_t pb=native_legacy_surface_plane_stride(surface,0);\n'
         '        if (pb) return pb;\n'
         '    }\n'
         '    return native_legacy_surface_stride(surface);\n'
         '}'),
        ('uint64_t sourceStride=native_legacy_surface_stride(surface);',
         'uint64_t sourceStride=padSurfaceStride(surface);'),
    ):
        if display_source.count(previous) != 1:
            raise SystemExit(f"Review the upstream GOP display declaration: {previous}")
        display_source = display_source.replace(previous, selected)
    for marker, fragment in (
        ("    IOReturn setPowerState(unsigned long ordinal,IOService *device) override {", board_power),
        ("    IOReturn setDigitalOutMode(uint32_t colorID,uint32_t timingID) override {", board_mode),
    ):
        if display_source.count(marker) != 1:
            raise SystemExit(f"Review the updated GOP entry point for {fragment.name}")
        display_source = display_source.replace(marker, fragment.read_text() + "\n" + marker)
    if os.environ.get("UNIXNU_PAD_DIRECT_UFS") == "1":
        flip = (DEVICE / "package/PadDpuScanout.inc").read_text()
        surface_copy = """        if (directCandidate) {
            const int slot = directSlot(surface, memory);
            if (slot >= 0) {
                const uint64_t began = nowUs();
                padCleanDirectScanout(request, slot, directSlots[slot].physical, source->getVirtualAddress(), static_cast<unsigned>(sourceStride * height));
                opd2404_source_views[3] = static_cast<uint32_t>(nowUs() - began);
                OSSafeReleaseNULL(padNextView);
                padNextView = source;
                countFormat(5);
                padSubmit(request, slot, uint32_t(sourceStride));
                return;
            }
            OSSafeReleaseNULL(source);
            source = padMapSource(memory, false);
            if (!source || !source->getVirtualAddress() || source->getLength() < allocation) {
                OSSafeReleaseNULL(source);native_legacy_transfer_observed(kIOReturnNoMemory,request,0);return;
            }
        }
        const uint64_t cpuFlushStart = nowUs();
        flush_dcache64((addr64_t)source->getVirtualAddress(), (unsigned)source->getLength(), false);
        opd2404_source_views[3] = static_cast<uint32_t>(nowUs() - cpuFlushStart);
        if (dpuReady) {
            uint64_t begin, end;
            __asm__ volatile("isb\\n\\tmrs %0, cntpct_el0" : "=r"(begin) :: "memory");
            const bool copied = padDraw(reinterpret_cast<const uint8_t *>(source->getVirtualAddress()),
                                        sourceStride, source->getLength(), half);
            __asm__ volatile("dsb sy\\n\\tisb\\n\\tmrs %0, cntpct_el0" : "=r"(end) :: "memory");
            OSSafeReleaseNULL(source);
            if (!copied) { native_legacy_transfer_observed(kIOReturnBadArgument,request,0); return; }
            native_legacy_copy_timing_observed(end-begin, padTailShown ? length : 3ull*padWidth*padHeight);
            countFormat(half ? 9 : 8);
            padSubmit(request);
            return;
        }"""
        blank_copy = """            if (padInitialize()) {
                padDraw(nullptr, 0, 0, false);
                native_legacy_frame_observed(1,0,0,0,0,0);
                stat(8); note(8,-1,request);
                padSubmit(request);
                return;
            }"""
        for anchor, replacement in (
            ("        if(!native_legacy_ring) {", "        if (!native_legacy_ring && padSwapHistoryRequested()) {"),
            ("        uint32_t submitted=0,retired=0;uint32_t outstanding=0;",
             """        if (!native_legacy_ring_cap) {
            __atomic_fetch_add(&opd2404_swap_history_skipped, 1, __ATOMIC_RELAXED);
            return;
        }
        uint32_t submitted=0,retired=0;uint32_t outstanding=0;"""),
            ("        if(!native_legacy_ring_cap)return;\n        const uint32_t n=native_legacy_ring_count;",
             "        const uint32_t n=native_legacy_ring_count;"),
            ("class NativeLegacyDisplay : public IOMobileFramebufferLegacy {",
             (DEVICE / "package/PadDpuVblank.inc").read_text() + "\n" +
             (DEVICE / "package/PadDpuTimedPresent.inc").read_text() +
             "\nclass NativeLegacyDisplay : public IOMobileFramebufferLegacy {"),
            ("        if(!vsyncTimer || vsyncArmed || !vsyncWanted())return;",
             "        padArmVblank();\n        if(!vsyncTimer || vsyncArmed || !vsyncWanted())return;"),
            ("        native_legacy_vsync_notify(this,now,mach_continuous_time(),vsyncInterval);\n"
             "        native_legacy_vsync_observed(1,vsyncHz);",
             """        const uint64_t effPeriod = padEffectivePeriod();
        if (!padLastHwNotify || now - padLastHwNotify >= 2 * effPeriod) {
            padLastNotify = now;
            native_legacy_vsync_notify(this,now,mach_continuous_time(),effPeriod);
            native_legacy_vsync_observed(1,padActivePanelHz ? padActivePanelHz : vsyncHz);
            ++opd2404_vblank_stats[5];
        }"""),
            ("static constexpr unsigned kDirectSlots=4;",
             "static constexpr unsigned kDirectSlots=8;"),
            ("if(int(k)==shownSlot || int(k)==pendingSlot)continue;",
             "if(int(k)==shownSlot || int(k)==pendingSlot || int(k)==padShownSlot1 || int(k)==padPendingSlot1 || int(k)==padAllocSlot0)continue;"),
            ("        ++directClock;\n        int pick=-1;",
             "        __atomic_fetch_add(&opd2404_dpu_detach_stats[48],1u,__ATOMIC_RELAXED);\n        ++directClock;\n        int pick=-1;"),
            ("if(pick<0)return -1;",
             "if(pick<0){opd2404_dpu_detach_stats[49]=1;return -1;}"),
            ("if(memory->getLength()>8192ull*4096 || memory->prepare()!=kIOReturnSuccess){native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}",
             "if(memory->getLength()>8192ull*4096 || memory->prepare()!=kIOReturnSuccess){opd2404_dpu_detach_stats[49]=3;opd2404_dpu_detach_stats[50]=uint32_t(memory->getLength());native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}"),
            ("if(!iova){memory->complete();native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}",
             "if(!iova){opd2404_dpu_detach_stats[49]=ok?6u:5u;opd2404_dpu_detach_stats[50]=(count<<8)|uint32_t(pick&0xff);memory->complete();native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}"),
            ("slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);",
             "if (!native_ufs_dpu_map(unsigned(pick),nullptr,0)) { opd2404_dpu_detach_stats[49]=2; return -1; }\n            "
             "padSlotUncached[pick] = false;\n            "
             "slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);"),
            ("slot={surface,memory,iova,directClock,directPages[0]};",
             "slot={surface,memory,iova,directClock,directPages[0]};\n        "
             "padSlotUncached[pick] = &opd2404_pages_uncached && opd2404_pages_uncached(directPages, count);"),
            ("if(!pa || (pa&0xfff) || !length){ok=false;break;}",
             "if(!pa || (pa&0xfff) || !length || (length < memory->getLength()-offset && (length&0xfff))){ok=false;break;}"),
            ("    void startDirect() {", flip + "\n    void startDirect() {"),
            ("        if(!request || !isValidated(request)){stat(4);return;}",
             """        if(!request){stat(4);padUpdateLiveDiag(4u);return;}
        if(!isValidated(request) && !padAdoptUnvalidatedSwap(request)){
            stat(4); padUpdateLiveDiag(5u);
            finishTransfer(request, true);
            return;
        }
        // A timer retry owns the same validated queue head and captured fence.
        // Wait before fetching surface geometry or acquiring scanout again.
        const bool retryFence = padReady && fenceFor == request && fenceSince;
        if (!retryFence && padPresentNotDue(request)) { padUpdateLiveDiag(6u); return; }
        if (retryFence && !gpuWrote(request)) { transferred = true; padUpdateLiveDiag(7u); return; }"""),
            ("        if(!gpuBypass) {\n            if(!native_legacy_prepare_scanout())",
             "        if (!retryFence && padInitialize() && !gpuWrote(request)) { transferred = true; padUpdateLiveDiag(12u); return; }\n"
             "        if(!gpuBypass) {\n            if(!native_legacy_prepare_scanout())"),
            ("        fenceTimer->setTimeoutUS(200);",
             "        if (known && padUseSlots && opd2404_panel_mode[1] == 120 && ns >= 1000000 && ns < 17000000)\n"
             "            opd2404_display_fence_wait();\n"
             "        padWaitForGpu(request, fenceCaptured, fenceTarget);"),
            ("    void fenceTick() {transferred=false;kickSwapQueue();}",
             """    void fenceTick() {
        if (padPending) return;
        if (!fenceFor || !fenceSince || !isValidated(fenceFor) || pendingSwapRequest() != fenceFor) {
            padEndGpuWait();
            fenceFor = nullptr; fenceSince = 0; fenceCaptured = false; fenceSlow = false;
            if (!gpuRequest && !latchRequest) {
                transferred = false;
                padUpdateLiveDiag(15u);
                kickSwapQueue();
            }
            return;
        }
        transferred=false;
        padUpdateLiveDiag(14u);
        kickSwapQueue();
    }"""),
            ("        const bool known=&native_adreno_fences_detail?native_adreno_fences_detail(&submitted,&retired,detail):\n"
             "            (&native_adreno_fences && native_adreno_fences(&submitted,&retired));",
             "        const int hardware = padQuerySwapFences(request,&submitted,&retired);\n"
             "        if (hardware < 0) { padForgetSwapFence(request); return true; }\n"
             "        const bool known = hardware == 1;"),
            ("        if(known && int32_t(retired-fenceTarget)>=0) {",
             "        if(known && int32_t(retired-fenceTarget)>=0) {\n            padMarkReadyFence(request);\n            if (fenceSince) padEndGpuWait();"),
            ("const OriginalLegacySwapRequest *validated[8]={};",
             "const OriginalLegacySwapRequest *validated[32];"),
            ("    bool isValidated(const OriginalLegacySwapRequest *request) const {\n"
             "        if(!request)return false;\n"
             "        for(auto entry: validated)if(entry==request)return true;\n"
             "        return false;\n"
             "    }",
             "    bool isValidated(const OriginalLegacySwapRequest *request) const {\n"
             "        if(!request)return false;\n"
             "        bool found=false;\n"
             "        const IOInterruptState st=padValLock();\n"
             "        for(unsigned i=0;i<32;++i)if(validated[i]==request){found=true;break;}\n"
             "        padValUnlock(st);\n"
             "        return found;\n"
             "    }"),
            ("void removeValidated(const OriginalLegacySwapRequest *request) {for(unsigned i=0;i<8;++i)if(validated[i]==request){validated[i]=nullptr;validatedAt[i]=0;traceRequestIds[i]=0;}}",
             "void removeValidated(const OriginalLegacySwapRequest *request) {const IOInterruptState st=padValLock();padForgetValidatedPlan(request);for(unsigned i=0;i<32;++i)if(validated[i]==request){validated[i]=nullptr;validatedAt[i]=0;traceRequestIds[i]=0;}padValUnlock(st);padForgetSwapFence(request);}"),
            ("uint64_t traceRequestIds[8];",
             "uint64_t traceRequestIds[32];"),
            ("uint64_t traceId(const OriginalLegacySwapRequest *r) {for(unsigned i=0;i<8;++i)if(validated[i]==r){if(!traceRequestIds[i])traceRequestIds[i]=++traceNextRequest;return traceRequestIds[i];}return 0;}",
             "uint64_t traceId(const OriginalLegacySwapRequest *r) {uint64_t id=0;const IOInterruptState st=padValLock();for(unsigned i=0;i<32;++i)if(validated[i]==r){if(!traceRequestIds[i])traceRequestIds[i]=++traceNextRequest;id=traceRequestIds[i];break;}padValUnlock(st);return id;}"),
            ("uint64_t validatedAt[8];",
             "uint64_t validatedAt[32];"),
            ("for(unsigned i=0;i<8;++i)if(validated[i]==request && validatedAt[i])return nowUs()-validatedAt[i];",
             "uint64_t age=0;const IOInterruptState st=padValLock();for(unsigned i=0;i<32;++i)if(validated[i]==request && validatedAt[i]){age=nowUs()-validatedAt[i];break;}padValUnlock(st);if(age)return age;"),
            ("    void addValidated(const OriginalLegacySwapRequest *request) {\n"
             "        if(isValidated(request))return;\n"
             "        for(unsigned i=0;i<8;++i)if(!validated[i]){validated[i]=request;validatedAt[i]=nowUs();return;}\n"
             "        validated[0]=request;validatedAt[0]=nowUs();\n"
             "    }",
             "    void addValidated(const OriginalLegacySwapRequest *request) {\n"
             "        const OriginalLegacySwapRequest *evicted=nullptr;\n"
             "        const IOInterruptState st=padValLock();\n"
             "        for(unsigned i=0;i<32;++i)if(validated[i]==request){validatedAt[i]=nowUs();padValUnlock(st);return;}\n"
             "        for(unsigned i=0;i<32;++i)if(!validated[i]){validated[i]=request;validatedAt[i]=nowUs();traceRequestIds[i]=0;padValUnlock(st);return;}\n"
             "        const unsigned ev=padPickValidatedEvictSlotLocked();\n"
             "        evicted=validated[ev];padForgetValidatedPlan(evicted);\n"
             "        validated[ev]=request;validatedAt[ev]=nowUs();traceRequestIds[ev]=0;\n"
             "        padValUnlock(st);\n"
             "        if(evicted)padForgetSwapFence(evicted);\n"
             "    }"),
            ("        if(fenceFor!=request) {\n            fenceFor=request;",
             "        if(fenceFor!=request) {\n            padForgetSwapFence(fenceFor);\n            fenceFor=request;"),
            ("        if(transferred){stat(2);return;}",
             """        if(transferred && !padPending && !gpuRequest && !latchRequest && !fenceSince) {
            ++padDpuDiag.staleTransRescued;
            transferred = false;
        }
        if(transferred || padPending){stat(2);padUpdateLiveDiag(padPending ? 3u : 2u);return;}"""),
            ("        if(!activateOnlyPendingSwap(request))return false;",
             """        if (padActiveRequest == request) {
            if (padFamilyCurrent() != request) return false;
            padActiveRequest = nullptr;
        } else if (!activateOnlyPendingSwap(request)) return false;"""),
            ("        if(!retireSwap(request,force))return;",
             """        if(!retireSwap(request,force)) {
            ++padDpuDiag.retireFailCount;
            padUpdateLiveDiag(16u);
            if (!padPending && !gpuRequest && !latchRequest && !fenceSince) {
                transferred = false;
                kickSwapQueue();
            }
            return;
        }
        if (validatedCount() > 8u) padPruneStaleValidated();"""),
            ("    void clear_up_swap_queue_gated() override {",
             "    void clear_up_swap_queue_gated() override {\n        padRecordClearSnap();\n        padCancelTimedPresent();\n        padEndGpuWait();\n        padClearValidatedPlans();\n        padSyncValidatedState();\n        if (padPending) padCanceled = true;\n        padActiveRequest = nullptr;"),
            ("        memcpy(&info.words[0],self+kLegacySwapInfoTime,8);",
             "        const uint64_t padSwapTs = padSwapCompletionTime();\n        memcpy(&info.words[0],self+kLegacySwapInfoTime,8);"),
            ("    IOReturn supportedFrameInfo(uint32_t,uint32_t *count,char *key,uint32_t *mask) override {\n"
             "        if(!count || !key || !mask)return kIOReturnBadArgument;\n"
             "        *count=0;*mask=0;bzero(key,64);return kIOReturnUnsupported;\n"
             "    }",
             """    IOReturn supportedFrameInfo(uint32_t index,uint32_t *count,char *key,uint32_t *mask) override {
        static const char *const kPadFrameInfoKeys[5]={
            "Presentation_time",
            "Presentation_delta",
            "Requested_presentation",
            "Flags",
            "CA_mode",
        };
        if(!count || !key || !mask)return kIOReturnBadArgument;
        *count=5;
        if(index>=5){*mask=0;bzero(key,64);return kIOReturnBadArgument;}
        *mask=0;
        bzero(key,64);
        strlcpy(key,kPadFrameInfoKeys[index],64);
        return kIOReturnSuccess;
    }
    bool finfoSupportIOSharedQueue() override {
        return false;
    }"""),
            ("        if(held){swapInfoWrite=(swapInfoWrite+1)%kSwapInfoRing;return kIOReturnSuccess;}",
             "        padNotifyRelbuf(swapID, padSwapTs);\n        if(held){swapInfoWrite=(swapInfoWrite+1)%kSwapInfoRing;return kIOReturnSuccess;}"),
            ("        IOService::registerService(options);native_legacy_registration_observed(this);",
             "        setProperty(\"SupportRelbufInfoCb\", 1ULL, 32);\n        IOService::registerService(options);native_legacy_registration_observed(this);"),
            ("    void publishOneLayer() {\n"
             "        OSDictionary *layers=OSDictionary::withCapacity(1);\n"
             "        OSNumber *count=OSNumber::withNumber(1ULL,32);\n"
             "        if(layers && count && layers->setObject(\"MaxNumLayers\",count))setProperty(\"IOMFBNumLayers\",layers);\n"
             "        OSSafeReleaseNULL(count);OSSafeReleaseNULL(layers);\n"
             "    }",
             "    void publishOneLayer() {\n"
             "        const bool detach = padDetachEnabled();\n"
             "        OSDictionary *layers=OSDictionary::withCapacity(1);\n"
             "        OSNumber *count=OSNumber::withNumber(detach ? 2ULL : 1ULL,32);\n"
             "        if(layers && count && layers->setObject(\"MaxNumLayers\",count))setProperty(\"IOMFBNumLayers\",layers);\n"
             "        if(detach) setProperty(\"IOMFBDisableFlip\",kOSBooleanTrue);\n"
             "        setProperty(\"SupportRelbufInfoCb\", 1ULL, 32);\n"
             "        OSSafeReleaseNULL(count);OSSafeReleaseNULL(layers);\n"
             "    }"),
            ("        OSObject *surface=nullptr;\n"
             "        memcpy(&surface,reinterpret_cast<const unsigned char *>(request)+kRequestSurfaces,sizeof(surface));",
             "        OSObject *surface=nullptr;\n"
             "        PadSwapPlan storedPlan{};\n"
             "        if(padCopyValidatedPlan(request, &storedPlan)) {\n"
             "            const PadSwapPlan execPlan = padResolvePlanForKick(storedPlan);\n"
             "            if(!execPlan.blank && !execPlan.singleFull) {\n"
             "                if(!retryFence && padInitialize() && !gpuWrote(request)) { transferred=true; padUpdateLiveDiag(8u); return; }\n"
             "                padTryMultiLayerSwap(request, execPlan);\n"
             "                padUpdateLiveDiag(9u);\n"
             "                return;\n"
             "            }\n"
             "            surface = execPlan.blank ? nullptr : execPlan.layers[0].surface;\n"
             "        } else {\n"
             "            __atomic_fetch_add(&opd2404_dpu_detach_stats[46],1u,__ATOMIC_RELAXED);\n"
             "            uint32_t u=0; memcpy(&u,reinterpret_cast<const unsigned char *>(request)+kRequestMasks,4);\n"
             "            opd2404_dpu_detach_stats[47]=u;\n"
             "            memcpy(&surface,reinterpret_cast<const unsigned char *>(request)+kRequestSurfaces,sizeof(surface));\n"
             "        }"),
            ("        OSObject *surface=nullptr;unsigned reason=1;bool accepted=false;",
             "        OSObject *surface=nullptr;unsigned reason=1;bool accepted=false;PadSwapPlan padAcceptedPlan{};bool padHaveAcceptedPlan=false;"),
            ("            addValidated(request);stat(0);note(1,-1,request);",
             "            addValidated(request);if(padHaveAcceptedPlan)padStoreValidatedPlan(request,padAcceptedPlan);stat(0);note(1,-1,request);"),
            ("        if(enabled==1 && logicalPM && primary && bootMapping && request) {\n"
             "            reason=2;OSObject *surfaces[4]={};memcpy(surfaces,bytes+kRequestSurfaces,sizeof(surfaces));surface=surfaces[0];\n"
             "            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);\n"
             "            if(surface && surface->metaCast(\"IOSurface\") && !surfaces[1] && !surfaces[2] && !surfaces[3] &&\n"
             "               native_legacy_single_layer_state(word(kRequestMasks),word(kRequestMasks+4),word(kRequestMasks+8))) {\n"
             "                reason=3;bool rectangles=true;\n"
             "                const unsigned rectOffsets[]={kRequestRect0,kRequestRect1};\n"
             "                for(unsigned offset: rectOffsets) {\n"
             "                    uint32_t rect[4]={};memcpy(rect,bytes+offset,sizeof(rect));\n"
             "                    rectangles=rectangles && rect[0]==0 && rect[1]==0 && rect[2]==width && rect[3]==height;\n"
             "                }\n"
             "                bool options=true;for(unsigned offset=kRequestOptions;offset<=kRequestOptions+8;offset+=4)options=options && word(offset)==0;\n"
             "                if(width && height && rectangles && options && word(kRequestDims)==width && word(kRequestDims+4)==height) {\n"
             "                    reason=4;\n"
             "                    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);\n"
             "                    // A surface larger than the display (rows or lines padded to the GPU's alignment) is accepted: only the visible rectangle,\n"
             "                    // which the request's rectangles already name as the whole display, is copied.\n"
             "                    const uint32_t format=native_legacy_surface_format(surface),planes=native_legacy_surface_planes(surface);\n"
             "                    if(native_legacy_surface_width(surface)>=width && native_legacy_surface_height(surface)>=height &&\n"
             "                       nativeScanoutFormat(format,planes) &&\n"
             "                       memory && memory->metaCast(\"IOMemoryDescriptor\") &&\n"
             "                       native_legacy_surface_bounds(width,height,native_legacy_surface_stride(surface),\n"
             "                           native_legacy_surface_allocation(surface),memory->getLength())) {\n"
             "                        reason=0;accepted=true;\n"
             "                        countFormat(nativeHalf(format,planes)?2:format==0x26424741?1:0);\n"
             "                    } else {\n"
             "                        if(!nativeScanoutFormat(format,planes)) {countFormat(3);native_legacy_formats[4]=format;}\n"
             "                        native_legacy_surface_rejected(native_legacy_surface_width(surface),native_legacy_surface_height(surface),\n"
             "                            native_legacy_surface_format(surface),native_legacy_surface_planes(surface),native_legacy_surface_stride(surface),\n"
             "                            native_legacy_surface_allocation(surface),memory?memory->getLength():0);\n"
             "                    }\n"
             "                }\n"
             "            }\n"
             "        }",
             "        if(enabled==1 && logicalPM && primary && bootMapping && request) {\n"
             "            reason=2;\n"
             "            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);\n"
             "            PadSwapPlan plan{};\n"
             "            if(padExtractSwap(request,width,height,padValActive,padValScaled,&plan,&reason)) {\n"
             "                if(plan.blank) {\n"
             "                    reason=5;accepted=true;padAcceptedPlan=plan;padHaveAcceptedPlan=true;\n"
             "                    padValActive[0]=padValActive[1]=false;\n"
             "                    padValScaled[0]=padValScaled[1]=false;\n"
             "                } else {\n"
             "                    reason=4;bool layersOk=true;\n"
             "                    for(unsigned l=0;l<2 && layersOk;++l) {\n"
             "                        if(!plan.layers[l].active || !plan.layers[l].updated) continue;\n"
             "                        OSObject *ls=plan.layers[l].surface;\n"
             "                        if(!surface) surface=ls;\n"
             "                        IOMemoryDescriptor *memory=native_legacy_surface_descriptor(ls);\n"
             "                        const uint32_t format=native_legacy_surface_format(ls),planes=native_legacy_surface_planes(ls);\n"
             "                        const uint64_t surfW=native_legacy_surface_width(ls),surfH=native_legacy_surface_height(ls);\n"
             "                        const uint64_t stride=padSurfaceStride(ls),alloc=native_legacy_surface_allocation(ls);\n"
             "                        const PadScanGeom &g=plan.layers[l].geom;\n"
             "                        const uint32_t reqW=plan.singleFull?width:(g.sx+g.sw);\n"
             "                        const uint32_t reqH=plan.singleFull?height:(g.sy+g.sh);\n"
             "                        const bool fmtOk=plan.singleFull?nativeScanoutFormat(format,planes):\n"
             "                            (nativeBgra(format,planes) && stride<=0xffff && !(stride&3) && stride*reqH<=UINT32_MAX && memory && memory->getLength()<=8192ull*4096);\n"
             "                        if(surfW>=reqW && surfH>=reqH && fmtOk &&\n"
             "                           memory && memory->metaCast(\"IOMemoryDescriptor\") &&\n"
             "                           native_legacy_surface_bounds(reqW,reqH,stride,alloc,memory->getLength())) {\n"
             "                            if(l==0) countFormat(nativeHalf(format,planes)?2:format==0x26424741?1:0);\n"
             "                        } else {\n"
             "                            layersOk=false;\n"
             "                            if(!nativeScanoutFormat(format,planes)) {countFormat(3);native_legacy_formats[4]=format;}\n"
             "                            native_legacy_surface_rejected(surfW,surfH,format,planes,stride,alloc,memory?memory->getLength():0);\n"
             "                        }\n"
             "                    }\n"
             "                    if(layersOk) {\n"
             "                        reason=0;accepted=true;padAcceptedPlan=plan;padHaveAcceptedPlan=true;\n"
             "                        for(unsigned l=0;l<2;++l) {\n"
             "                            padValActive[l]=plan.layers[l].active;\n"
             "                            padValScaled[l]=plan.layers[l].active && plan.layers[l].scaled;\n"
             "                        }\n"
             "                        if(plan.singleFull) __atomic_fetch_add(&opd2404_dpu_detach_stats[0],1u,__ATOMIC_RELAXED);\n"
             "                        else if(plan.activeMask==3u) __atomic_fetch_add(&opd2404_dpu_detach_stats[32],1u,__ATOMIC_RELAXED);\n"
             "                        else __atomic_fetch_add(&opd2404_dpu_detach_stats[1],1u,__ATOMIC_RELAXED);\n"
             "                        if(!plan.singleFull) {\n"
             "                            if(plan.layers[0].active && plan.layers[0].updated) {\n"
             "                                OSObject *s0=plan.layers[0].surface;\n"
             "                                const PadScanGeom &g0=plan.layers[0].geom;\n"
             "                                opd2404_dpu_detach_stats[12]=g0.sx;opd2404_dpu_detach_stats[13]=g0.sy;\n"
             "                                opd2404_dpu_detach_stats[14]=g0.sw;opd2404_dpu_detach_stats[15]=g0.sh;\n"
             "                                opd2404_dpu_detach_stats[16]=g0.dx;opd2404_dpu_detach_stats[17]=g0.dy;\n"
             "                                opd2404_dpu_detach_stats[18]=g0.dw;opd2404_dpu_detach_stats[19]=g0.dh;\n"
             "                                opd2404_dpu_detach_stats[20]=static_cast<uint32_t>(native_legacy_surface_width(s0));\n"
             "                                opd2404_dpu_detach_stats[21]=static_cast<uint32_t>(native_legacy_surface_height(s0));\n"
             "                                opd2404_dpu_detach_stats[22]=native_legacy_surface_format(s0);\n"
             "                                opd2404_dpu_detach_stats[23]=static_cast<uint32_t>(padSurfaceStride(s0));\n"
             "                            }\n"
             "                            if(plan.layers[1].active && plan.layers[1].updated) {\n"
             "                                OSObject *s1=plan.layers[1].surface;\n"
             "                                const PadScanGeom &g1=plan.layers[1].geom;\n"
             "                                opd2404_dpu_detach_stats[34]=static_cast<uint32_t>(native_legacy_surface_width(s1));\n"
             "                                opd2404_dpu_detach_stats[35]=static_cast<uint32_t>(native_legacy_surface_height(s1));\n"
             "                                opd2404_dpu_detach_stats[36]=g1.sx;opd2404_dpu_detach_stats[37]=g1.sy;\n"
             "                                opd2404_dpu_detach_stats[38]=g1.sw;opd2404_dpu_detach_stats[39]=g1.sh;\n"
             "                                opd2404_dpu_detach_stats[40]=g1.dx;opd2404_dpu_detach_stats[41]=g1.dy;\n"
             "                                opd2404_dpu_detach_stats[42]=g1.dw;opd2404_dpu_detach_stats[43]=g1.dh;\n"
             "                            }\n"
             "                        }\n"
             "                    }\n"
             "                }\n"
             "            }\n"
             "        }"),
            ("        else removeValidated(request);\n"
             "        native_legacy_swap_validation_observed(accepted,reason,request,surface);return accepted;",
             "        else { removeValidated(request); padRecordRejectedSwap(request, reason); }\n"
             "        native_legacy_swap_validation_observed(accepted,reason,request,surface);return accepted;"),
            ("IOMemoryMap *source=memory->map(kIOMapAnywhere|kIOMapReadOnly|kIOMapCopybackCache);",
             "const bool dpuReady = padInitialize();\n"
             "        const bool directCandidate = dpuReady && padUseSlots &&\n"
             "            nativeBgra(native_legacy_surface_format(surface), native_legacy_surface_planes(surface)) &&\n"
             "            !padBlanked && sourceStride <= 0xffff && !(sourceStride & 3) &&\n"
             "            sourceStride * height <= UINT32_MAX;\n"
             "        opd2404_dpu_detach_stats[51] = (dpuReady?1u:0u) | (padUseSlots?2u:0u) | (directCandidate?4u:0u) | ((&native_ufs_dpu_state ? native_ufs_dpu_state : 0u) & 0xffff0000u) | ((uint32_t)(&native_ufs_dpu_state ? (native_ufs_dpu_state & 0xffu) : 0u) << 8);\n"
             "        const uint64_t mappingStart = nowUs();\n"
             "        IOMemoryMap *source=padMapSource(memory, directCandidate);"),
            ("        flush_dcache64((addr64_t)source->getVirtualAddress(),(unsigned)source->getLength(),false);",
             "        opd2404_source_views[2] = static_cast<uint32_t>(nowUs() - mappingStart);"),
            ("                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);",
             "                padSelectRefresh();\n                padReserveTail();\n                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);"),
            ("            directToBoot();\n            if(!native_legacy_fill_pixels",
             blank_copy + "\n            directToBoot();\n            if(!native_legacy_fill_pixels"),
            ("        if(half) {\n            if(!native_legacy_prepare_scanout())",
             surface_copy + "\n        if(half) {\n            if(!native_legacy_prepare_scanout())"),
            ("void free() override {stopVsync();", "void free() override {padStop();stopVsync();"),
            ("void stop(IOService *provider) override {\n", "void stop(IOService *provider) override {\n        padStop();\n"),
        ):
            if display_source.count(anchor) != 1:
                raise SystemExit(f"Review the upstream scanout entry point {anchor}")
            display_source = display_source.replace(anchor, replacement)
        display_source = ('#define OPD2404_DIRECT_GOP 1\n#include <stdint.h>\n#include <kern/thread_call.h>\n'
                          '#include <libkern/c++/OSSerialize.h>\n'
                          f'#define PAD_DPU_COMMIT_ACTIVE {int(os.environ.get("UNIXNU_PAD_DPU_COMMIT_ACTIVE") == "1")}\n'
                          f'#define PAD_BACKLIGHT_PM {int(os.environ.get("UNIXNU_PAD_BACKLIGHT_PM") == "1")}\n'
                          'extern "C" bool opd2404_backlight_power(bool);\n'
                          f'#define PAD_DPU_FENCE_GATE {int(os.environ.get("UNIXNU_PAD_DPU_FENCE_GATE") == "1")}\n'
                          'extern "C" uint32_t opd2404_flip_stats[5], opd2404_pack_workers[2], opd2404_panel_mode[4];\n'
                          'extern "C" int opd2404_frame_fences(uint32_t *, uint32_t *);\n'
                          'extern "C" uint32_t opd2404_source_views[4];\n'
                          'extern "C" void opd2404_clean_scanout(uintptr_t, unsigned);\n'
                          'extern "C" int opd2404_dpu_shared_clean, opd2404_dpu_skip_gpu_clean;\n'
                          'extern "C" bool opd2404_consume_gpu_cleaned_import(uint64_t, size_t) __attribute__((weak_import));\n'
                          'extern "C" bool opd2404_pages_uncached(const uint64_t *, unsigned) __attribute__((weak_import));\n'
                          'extern "C" uint64_t opd2404_clean_frames[2], opd2404_clean_ns[2], opd2404_clean_worker_chunks, opd2404_clean_total_chunks, opd2404_clean_skipped_gpu, opd2404_clean_skipped_uncached, opd2404_direct_page_attr;\n'
                          'extern "C" uint32_t opd2404_scanout_clean_frames[3];\n'
                          'extern "C" uint32_t opd2404_direct_latches, opd2404_display_cadence[11];\n'
                          'extern "C" uint64_t opd2404_present_us[2];\n'
                          'extern "C" uint32_t opd2404_dpu_interrupts[5];\n'
                          'extern "C" uint32_t opd2404_dpu_detach_stats[52];\n'
                          'extern "C" void opd2404_display_fence_wait();\n'
                          'extern "C" void opd2404_scanout_latched(const uintptr_t *, unsigned, uintptr_t);\n' + display_source)
        # Publish the measured hardware mode through the refresh callback, timing
        # table and EDID. The 60 Hz handoff remains active until both counters pass.
        refresh = 'unsigned hz=0;PE_parse_boot_argn("vsync",&hz,sizeof(hz));return hz;'
        timing_hz = 'unsigned hz=60;PE_parse_boot_argn("vsync",&hz,sizeof(hz));if(!hz || hz>240)hz=60;'
        if display_source.count(refresh) != 1 or display_source.count(timing_hz) != 2:
            raise SystemExit("Review the upstream display refresh entry points")
        display_source = display_source.replace(refresh,
            'unsigned requested=0; if (PE_get_default("opd2404-panel-120hz",&requested,sizeof(requested)) && requested==1) '
            'return __atomic_load_n(&opd2404_panel_mode[1], __ATOMIC_ACQUIRE);\n    ' + refresh)
        display_source = display_source.replace(timing_hz,
            'unsigned hz=native_legacy_refresh_hz();if(!hz || hz>240)hz=60;')
        fixed = 'if(fixed || locked==1){words[2]=interval;words[3]=machTime;}'
        if display_source.count(fixed) != 1:
            raise SystemExit("Review the upstream maximum refresh interval")
        # Neither DSI link varies its vertical period after the switch.
        display_source = display_source.replace(fixed,
            'if(fixed || locked==1 || __atomic_load_n(&opd2404_panel_mode[1], __ATOMIC_ACQUIRE)==120)'
            '{words[2]=interval;words[3]=machTime;}')
        base_clock = "uint64_t clock=(uint64_t)(width+hBlank)*(height+vBlank)*hz/10000;if(clock>0xffff)clock=0xffff;"
        checksum = "unsigned sum=0;for(unsigned i=1;i<24;++i)sum+=x[i];x[24]=(uint8_t)(0x100-(sum&0xff));"
        if display_source.count(base_clock) != 1 or display_source.count(checksum) != 1:
            raise SystemExit("Review the upstream EDID timing and DisplayID section")
        display_source = display_source.replace(base_clock, """
        const uint64_t totalPixels=uint64_t(width+hBlank)*(height+vBlank);
        const bool extendedTiming=totalPixels*hz/10000>0xffff;
        const uint64_t clock=totalPixels*(extendedTiming ? 60 : hz)/10000;""")
        display_source = display_source.replace(checksum, """
        if (extendedTiming) {
            // DisplayID 2.0 Type VII has a 24-bit clock in kHz. Append it
            // alongside the existing container ID. The base DTD carries 60 Hz.
            uint8_t *timing=x+24;
            timing[0]=0x22; timing[1]=0; timing[2]=20;
            const uint32_t khz=(totalPixels*hz+500)/1000-1;
            timing[3]=khz; timing[4]=khz>>8; timing[5]=khz>>16; timing[6]=0x80;
            const unsigned fields[]={width-1,hBlank-1,hFront-1,hSync-1,
                                     height-1,vBlank-1,(vFront-1)|0x8000,vSync-1};
            for (unsigned i=0; i<8; ++i) {
                timing[7+i*2]=fields[i]; timing[8+i*2]=fields[i]>>8;
            }
            x[2]+=23;
        }
        unsigned sum=0, end=5+x[2];
        for(unsigned i=1;i<end;++i)sum+=x[i];
        x[end]=(uint8_t)(0x100-(sum&0xff));""")
        mapping = "provider->mapDeviceMemoryWithIndex(0,kIOMapInhibitCache)"
        if display_source.count(mapping) != 1:
            raise SystemExit("Review the updated GOP scanout mapping")
        display_source = display_source.replace(mapping, mapping.replace("Inhibit", "WriteCombine"))
    timing = 'setProperty("TimingElements",timings) && '
    if display_source.count(timing) != 1:
        raise SystemExit("Review the updated publication of the single GOP timing")
    # Firmware is already scanning this mode. The macOS client may query the
    # current mode without calling the mode setter during handoff.
    display_source = display_source.replace(timing, timing +
        'setProperty("PreferredTimingElements",timings) && '
        'setDigitalOutMode(kDisplayColorID,kDisplayTimingID)==kIOReturnSuccess && ')
    display_out = TREE / "build/native-legacy-display"
    display_out.mkdir(parents=True, exist_ok=True)
    display_view = display_out / "NativeLegacyDisplay.cpp"
    display_view.write_text('extern "C" unsigned opd2404_display_queue_events[3];\n'
                            'extern "C" void opd2404_note_gop_power_on(void *);\n'
                            'extern "C" void opd2404_note_gop_power_request(unsigned long);\n'
                            'extern "C" void opd2404_gop_set_asleep(bool);\n' + display_source)

    compile_recipe = TREE / "scripts/build-arm-driver.py"
    compile_source = compile_recipe.read_text()
    source_line = "source = ROOT / 'drivers' / directory / filename"
    if compile_source.count(source_line) != 1:
        raise SystemExit("Review the updated display compiler source selection")
    board_compile = TREE / "scripts/build-pad-legacy-display-component.py"
    board_compile.write_text(compile_source.replace(source_line, f"source = Path({str(display_view)!r})"))
    compile_call = "ROOT / 'scripts/build-arm-driver.py', 'NativeLegacyDisplay'"
    if source.count(compile_call) != 1:
        raise SystemExit("Review the updated display archive recipe")
    source = source.replace(compile_call, f"ROOT / 'scripts/{board_compile.name}', 'NativeLegacyDisplay'")
    original = "llvm = Path(run(['brew', '--prefix', 'llvm'], text=True).strip()) / 'bin'"
    if source.count(original) != 1:
        raise SystemExit("Review the changed upstream display object recipe")
    source = source.replace(original, "llvm = Path('/usr/lib/llvm-21/bin')")
    # The component's optional trace interface contains no GPU implementation.
    trace_headers = DEVICE / "sources/UniXNU/drivers/Adreno740"
    previous = os.environ.get("CPLUS_INCLUDE_PATH")
    include_paths = [str(driver_dir), str(trace_headers)]
    if previous:
        include_paths.append(previous)
    os.environ["CPLUS_INCLUDE_PATH"] = os.pathsep.join(include_paths)
    namespace = dict(__file__=str(TREE / "scripts/build_pad_display.py"), __name__="pad_display_recipe")
    provider_objects = []
    try:
        exec(compile(source, str(reference), "exec"), namespace)
        if os.environ.get("UNIXNU_PAD_DIRECT_UFS") == "1":
            power_button = namespace["OUT"] / "PadPowerButton.o"
            namespace["compile_cpp"](DEVICE / "package/PadPowerButton.cpp", power_button,
                                     ("-I", str(reference.parent.parent / "package")))
            provider_objects.append(power_button)
            shared_power = reference.parent.parent / "package"
            clock = json.loads((DEVICE / "evidence/opd2404-clock-calibration.json").read_text())
            binding = json.loads((DEVICE / "device.json").read_text())
            if clock["serial"] != binding["adb_serial"] or clock["model"] != binding["label"]:
                raise ValueError("PMIC clock calibration belongs to a different tablet")
            counter, offset = clock["reference_counter"], clock["epoch_offset"]
            if not (0 < counter < 0xffffffff and 0 < offset < 0xffffffff and
                    counter + offset == clock["reference_unix_time"] <= 0xffffffff):
                raise ValueError("Invalid PMIC clock calibration")
            clock_obj = namespace["OUT"] / "PadBoardClock.o"
            namespace["compile_cpp"](DEVICE / "package/PadBoardClock.cpp", clock_obj, (
                "-I", str(shared_power), f"-DPAD_RTC_REFERENCE={counter}u", f"-DPAD_RTC_OFFSET={offset}u"))
            provider_objects.append(clock_obj)
            cpufreq_obj = namespace["OUT"] / "PadCpuFreq.o"
            namespace["compile_cpp"](DEVICE / "package/PadCpuFreq.cpp", cpufreq_obj, ("-I", str(shared_power)))
            provider_objects.append(cpufreq_obj)
            thermal_obj = namespace["OUT"] / "PadThermal.o"
            namespace["compile_cpp"](DEVICE / "package/PadThermal.cpp", thermal_obj)
            thermal_lvl = namespace["OUT"] / "PadThermalLevel.o"
            thermal_lvl_late = namespace["OUT"] / "PadThermalLevel.late.o"
            namespace["compile_cpp"](DEVICE / "package/PadThermalLevel.cpp", thermal_lvl)
            subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                            "--globalize-symbol=__GLOBAL__sub_I_PadThermalLevel.cpp",
                            thermal_lvl, thermal_lvl_late], check=True)
            provider_objects.extend([thermal_obj, thermal_lvl_late])
            geni_i2c = namespace["OUT"] / "GeniI2c.o"
            namespace["compile_c"](shared_power / "GeniI2c.c", geni_i2c)
            provider_objects.append(geni_i2c)
            audio_ar = namespace["OUT"] / "PadAudioReach.o"
            namespace["compile_c"](DEVICE / "package/PadAudioReach.c", audio_ar)
            audio_aw = namespace["OUT"] / "PadAw882xx.o"
            namespace["compile_c"](DEVICE / "package/PadAw882xx.c", audio_aw)
            audio_svc = namespace["OUT"] / "PadAudioService.o"
            audio_svc_late = namespace["OUT"] / "PadAudioService.late.o"
            namespace["compile_cpp"](DEVICE / "package/PadAudioService.cpp", audio_svc, ("-I", str(shared_power)))
            subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                            "--globalize-symbol=__GLOBAL__sub_I_PadAudioService.cpp", audio_svc, audio_svc_late], check=True)
            audio_drv = namespace["OUT"] / "PadAudio.o"
            namespace["compile_cpp"](DEVICE / "package/PadAudio.cpp", audio_drv, ("-I", str(shared_power)))
            camera_drv = namespace["OUT"] / "PadCamera.o"
            namespace["compile_cpp"](DEVICE / "package/PadCamera.cpp", camera_drv, ("-I", str(shared_power)))
            provider_objects.extend([audio_ar, audio_aw, audio_svc_late, audio_drv, camera_drv])
            if os.environ.get("UNIXNU_PAD_BACKLIGHT_PM") == "1":
                backlight = namespace["OUT"] / "PadBacklight.o"
                namespace["compile_cpp"](DEVICE / "package/PadBacklight.cpp", backlight, ("-I", str(shared_power)))
                provider_objects.append(backlight)
            if os.environ.get("UNIXNU_PAD_BLUETOOTH") == "1":
                sys.path.insert(0, str(DEVICE / "scripts"))
                from build_pad_bluetooth import board_objects
                provider_objects.extend(board_objects(TREE, namespace))
            if os.environ.get("UNIXNU_PAD_IRIS33") == "1":
                sys.path.insert(0, str(DEVICE / "scripts"))
                from build_pad_iris_video import board_objects as iris_video_objects
                provider_objects.extend(iris_video_objects(TREE, namespace))
            charger = namespace["OUT"] / "PadChargerLink.o"
            namespace["compile_cpp"](DEVICE / "package/PadChargerLink.cpp", charger, ("-I", str(shared_power)))
            provider_objects.append(charger)
            pmic = namespace["OUT"] / "PadPmicGlink.o"
            namespace["compile_cpp"](DEVICE / "package/PadPmicGlink.cpp", pmic, ("-I", str(shared_power)))
            sc8547 = namespace["OUT"] / "PadSc8547.o"
            namespace["compile_cpp"](DEVICE / "package/PadSc8547.cpp", sc8547, ("-I", str(DEVICE / "package"), "-I", str(shared_power)))
            battery = namespace["OUT"] / "PadBattery.o"
            namespace["compile_cpp"](DEVICE / "package/PadBattery.cpp", battery)
            late_battery = namespace["OUT"] / "PadBattery.late.o"
            subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                            "--globalize-symbol=__GLOBAL__sub_I_PadBattery.cpp", battery, late_battery], check=True)
            provider_objects.extend([pmic, sc8547, late_battery])
            smc = namespace["OUT"] / "PadSmc.o"
            late_smc = namespace["OUT"] / "PadSmcLate.o"
            namespace["compile_cpp"](DEVICE / "package/PadSmc.cpp", smc)
            subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                            "--globalize-symbol=__GLOBAL__sub_I_PadSmc.cpp", smc, late_smc], check=True)
            provider_objects.append(late_smc)
            for stem in ("QcomSmem", "QcomSmp2p", "QcomGlink", "ShengGpr"):
                obj = namespace["OUT"] / (stem + ".o")
                namespace["compile_c"](shared_power / (stem + ".c"), obj)
                provider_objects.append(obj)
            # Restore AppleKeyStoreState with OPD2404 output-descriptor, config-31, and per-user handle patches.
            keystore_probe = namespace["OUT"] / "KeyStoreProbe.o"
            namespace["compile_cpp"](shared_power / "KeyStoreProbe.cpp", keystore_probe)
            ks_dir = TREE / "build/apple-key-store-state"
            ks_dir.mkdir(parents=True, exist_ok=True)
            ks_src = (DEVICE / "sources/UniXNU/drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp").read_text()
            ks_out_old = (
                "    if (args->structureOutputDescriptor) {\n"
                "        if (n > args->structureOutputDescriptor->getLength()) return kIOReturnNoSpace;\n"
                "        args->structureOutputDescriptor->writeBytes(0, data, n);\n"
                "        args->structureOutputDescriptorSize = (uint32_t)n;\n"
                "        return kIOReturnSuccess;\n"
                "    }"
            )
            ks_cfg_anchor = "        case kSelDeviceState:"
            ks_dev_anchor = "            if (args->scalarInputCount > 1 || args->scalarOutputCount != 0) { rc = kIOReturnBadArgument; break; }"
            ks_noop_old = "        case 0: case 4: case 5: case 9: case 12: case 13: case 26: case 27: case 55: case 101: case 102: case kSelCacheFlow:"
            ks_gen_old = (
                "        case kSelGeneration:\n"
                "            if (args->scalarInputCount != 2 || !args->scalarOutput || args->scalarOutputCount != 1) { rc = kIOReturnBadArgument; break; }\n"
                "            args->scalarOutput[0] = 0;\n"
                "            rc = kIOReturnSuccess;\n"
                "            break;"
            )
            ks_call_old = "        native_aks_call(selector, (int32_t)rc);"
            if (ks_src.count(ks_out_old) != 1 or ks_src.count(ks_cfg_anchor) != 1 or
                    ks_src.count(ks_dev_anchor) != 1 or ks_src.count(ks_noop_old) != 1 or
                    ks_src.count(ks_gen_old) != 1 or ks_src.count(ks_call_old) != 1):
                raise SystemExit("Review the upstream AppleKeyStoreState patch anchors")
            ks_src = '#include <stdint.h>\nextern "C" uint64_t opd2404_aks_stats[6];\n' + ks_src
            ks_src = ks_src.replace(ks_out_old, (DEVICE / "package/PadKeyStoreOutput.inc").read_text().rstrip())
            ks_src = ks_src.replace(
                ks_noop_old,
                "        case 0: case 4: case 5: case 9: case 12: case 13: case 26: case 27: case 55: case 101: case kSelCacheFlow:",
            )
            ks_src = ks_src.replace(ks_cfg_anchor, (DEVICE / "package/PadKeyStoreConfiguration.inc").read_text() + "\n" + ks_cfg_anchor)
            ks_src = ks_src.replace(ks_dev_anchor, ks_dev_anchor + "\n" + (DEVICE / "package/PadKeyStoreDeviceState.inc").read_text().rstrip())
            ks_src = ks_src.replace(
                ks_gen_old,
                "        case kSelGeneration:\n"
                "            if (args->scalarOutputCount >= 1) {\n"
                "                if (!args->scalarOutput) { rc = kIOReturnBadArgument; break; }\n"
                "                args->scalarOutput[0] = 0;\n"
                "                args->scalarOutputCount = 1;\n"
                "            }\n"
                "            if (args->scalarInputCount != 2) __atomic_fetch_add(&opd2404_aks_stats[1], 1ULL, __ATOMIC_RELAXED);\n"
                "            rc = kIOReturnSuccess;\n"
                "            break;",
            )
            ks_src = ks_src.replace(
                ks_call_old,
                "        __atomic_fetch_add(&opd2404_aks_stats[0], 1ULL, __ATOMIC_RELAXED);\n"
                "        if (rc == kAksUnsupported) {\n"
                "            __atomic_fetch_add(&opd2404_aks_stats[2], 1ULL, __ATOMIC_RELAXED);\n"
                "            __atomic_store_n(&opd2404_aks_stats[3], static_cast<uint64_t>(selector), __ATOMIC_RELAXED);\n"
                "        }\n"
                "        native_aks_call(selector, (int32_t)rc);",
            )
            ks_view = ks_dir / "NativeKeyStoreEvents.cpp"
            ks_view.write_text(ks_src)
            ks_compile = TREE / "scripts/build-pad-keystore-component.py"
            ks_compile.write_text(compile_source.replace(source_line, f"source = Path({str(ks_view)!r})"))
            subprocess.run([sys.executable, ks_compile, "NativeKeyStoreEvents"], check=True)
            ks_late = ks_dir / "NativeKeyStoreEvents.late.o"
            subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                            "--globalize-symbol=__GLOBAL__sub_I_NativeKeyStoreEvents.cpp",
                            ks_dir / "NativeKeyStoreEvents.o", ks_late], check=True)
            provider_objects.extend([keystore_probe, ks_late])
            # Reuse the matching macOS SoftwareAES ABI with board-specific NativeAES.cpp (FairPlay UID0 + AES-ECB).
            object_readers = reference_source.index("def object_symbols(")
            object_end = reference_source.index("# The keyboard cover's HID device", object_readers)
            exec(compile(reference_source[object_readers:object_end], str(reference), "exec"), namespace)
            sys.path.insert(0, str(DEVICE / "scripts"))
            from pad_touch_hid_build import build_touch_hid
            provider_objects.extend(build_touch_hid(DEVICE, TREE, reference, namespace, root, pointers))
            from pad_uvc_build import build_virtual_uvc
            provider_objects.extend(build_virtual_uvc(DEVICE, TREE, namespace, root, pointers))
            from pad_usb_build import build_pad_usb
            provider_objects.extend(build_pad_usb(DEVICE, TREE, namespace, root, pointers))
            aes_start = reference_source.index("# macOS: the software AES-CBC provider")
            aes_end = reference_source.index("print(f'Board drivers:", aes_start)
            aes_source = reference_source[aes_start:aes_end]
            aes_source = aes_source.replace(
                "Path(__file__).resolve().with_name(f'software-aes-{BUILD}.json')", "aes_fixture")
            aes_source = aes_source.replace(
                "ROOT / 'drivers/SoftwareAES/NativeAES.cpp'", "aes_native")
            aes_source = aes_source.replace(
                "('-DNATIVE_AES_DARWIN26=1',)", "('-DNATIVE_AES_DARWIN26=1', '-I', str(ROOT / 'drivers/SoftwareAES'))")
            aes_source = aes_source.replace("KITS / 'SoftwareAesProbe.cpp'", "aes_probe")
            namespace.update(board_dir=TREE / "build/opd2404-drivers", input_objects=provider_objects,
                             aes_fixture=reference.with_name("software-aes-26C5035r.json"),
                             aes_native=DEVICE / "package/aes/NativeAES.cpp",
                             aes_probe=reference.parent.parent / "package/SoftwareAesProbe.cpp")
            exec(compile(aes_source, str(reference), "exec"), namespace)
            ethernet_start = reference_source.index("# macOS: the board's Ethernet controller")
            ethernet_source = reference_source[ethernet_start:aes_start]
            ethernet_source = ethernet_source.replace(
                "Path(__file__).resolve().with_name(f'net-ether-{BUILD}.json')", "ethernet_fixture")
            ethernet_source = ethernet_source.replace("ROOT / '.cache/IONetworkingFamily-188'", "ethernet_headers")
            clone_start = ethernet_source.index("    if not (ionet / 'IONetworkController.h').is_file():")
            clone_end = ethernet_source.index("    ionet_include =", clone_start)
            ethernet_source = ethernet_source[:clone_start] + ethernet_source[clone_end:]
            ethernet_source = ethernet_source.replace("KITS / 'ShengEthernet.cpp'", "ethernet_probe")
            # PadTimeSyncEthernet attaches the system IOEthernetInterface. Only
            # the controller has a board-owned vtable to qualify on this target.
            interface_check = "    interface_vt = family_vtable('ShengWifiInterface', 'IOEthernetInterface', interface_slots)"
            wifi_stack = os.environ.get("UNIXNU_PAD_WIFI_STACK") == "1"
            ethernet_probe = TREE / "kits/opd2404/PadTimeSyncEthernet.cpp"
            if wifi_stack:
                ethernet_probe = TREE / "build/opd2404-drivers/ShengEthernet.cpp"
                sys.path.insert(0, str(DEVICE / "scripts"))
                from compose_pad_wifi import network_source
                net = network_source(DEVICE, "ShengEthernet.cpp")
                # In 26C5035r a country-code GET carries three bytes in the
                # envelope and has a three-byte output. A scalar GET carries
                # zero input bytes and uses a four-byte value slot.
                old_get = "else if (room > 4) length = room < kDataMax ? room : static_cast<uint32_t>(kDataMax);"
                if net.count(old_get) != 1:
                    raise SystemExit("Review the Wi-Fi user client's GET length handling")
                net = net.replace(old_get, "else if (sent && sent == room && room < 4) length = sent;\n"
                                  "                " + old_get)
                for original, replacement in (
                    ('"ethernet", &enabled', '"opd2404-desktop-window", &enabled'),
                    ("sheng_ethernet_probe(void)", "opd2404_timesync_interface_probe(void)"),
                    ("sheng_ethernet_state", "opd2404_timesync_interface_state"),
                ):
                    if original not in net:
                        raise SystemExit(f"Review the Wi-Fi network controller entry {original}")
                    net = net.replace(original, replacement)
                ethernet_probe.write_text(net)
            else:
                if interface_check in ethernet_source:
                    ethernet_source = ethernet_source.replace(interface_check, "")
                    ethernet_source = ethernet_source[:ethernet_source.index("    print(f'Ethernet:")]
                ethernet_source = ethernet_source.replace("13ShengEthernet", "19PadTimeSyncEthernet")
                ethernet_source = ethernet_source.replace("ShengEthernet", "PadTimeSyncEthernet")
            ethernet_headers = DEVICE / ".cache/IONetworkingFamily-188"
            if not (ethernet_headers / "IONetworkController.h").is_file():
                subprocess.run(["git", "clone", "--quiet", "--depth", "1", "--branch", "IONetworkingFamily-188",
                                "https://github.com/apple-oss-distributions/IONetworkingFamily.git",
                                ethernet_headers], check=True)
            header_revision = subprocess.check_output(["git", "-C", ethernet_headers, "rev-parse", "HEAD"],
                                                       text=True).strip()
            if header_revision != "bb910e2b458939f6b1f53c0fa6907f258b431ea4":
                raise SystemExit("Original IONetworkingFamily headers differ from the pinned revision")
            namespace.update(ethernet_fixture=reference.with_name("net-ether-26C5035r.json"),
                             ethernet_headers=ethernet_headers,
                             ethernet_probe=ethernet_probe)
            exec(compile(ethernet_source, str(reference), "exec"), namespace)
    finally:
        if previous is None:
            os.environ.pop("CPLUS_INCLUDE_PATH", None)
        else:
            os.environ["CPLUS_INCLUDE_PATH"] = previous
    out = namespace["OUT"]
    subprocess.run([sys.executable, TREE / "scripts/build-arm-driver.py", "NativeGOPPresenter"], check=True)
    gop = TREE / "build/native-gop-presenter"
    subprocess.run(["llvm-objcopy", "--remove-section=__DATA,__mod_init_func",
                    "--globalize-symbol=__GLOBAL__sub_I_NativeGOPPresenter.cpp", gop / "NativeGOPPresenter.o",
                    gop / "NativeGOPPresenter.late.o"], check=True)
    enabled = os.environ.get("XNU_NATIVE_LEGACY_DISPLAY") == "1"
    archive = (out / "libNativeLegacyDisplay.late.a" if enabled else
               TREE / "build/gop-framebuffer/libGopFramebuffer.late.a")
    archive.parent.mkdir(parents=True, exist_ok=True)
    archive.unlink(missing_ok=True)
    objects = [out / name for name in ("NativeLegacyDisplay.late.o", "original-bindings.o", "original-addresses.o",
                                      "LegacyDisplayProbe.o", "LegacyDisplaySupport27.o")]
    objects.append(gop / "NativeGOPPresenter.late.o")
    objects.extend(provider_objects)
    # An absent GPU reports not-ready, never a completed fence. Weak ordinary
    # definitions remain valid authenticated function targets in a static KC;
    # absolute zero symbols cannot be encoded in its authenticated offset chains.
    optional = out / "OptionalGpu.cpp"
    optional.write_text('''#include <stdint.h>
extern "C" {
__attribute__((weak,visibility("hidden"))) bool native_adreno_fences(uint32_t *submitted,uint32_t *retired) {
    if(submitted)*submitted=0;if(retired)*retired=0;return false;
}
__attribute__((weak,visibility("hidden"))) bool native_adreno_fences_detail(uint32_t *submitted,uint32_t *retired,uint32_t *flags) {
    if(submitted)*submitted=0;if(retired)*retired=0;if(flags)*flags=0;return false;
}
__attribute__((weak,visibility("hidden"))) int native_gpu_trace_enabled(void) {return 0;}
__attribute__((weak,visibility("hidden"))) void native_gpu_trace_record(uint32_t,uint32_t,const uint64_t *,uint32_t) {}
}
''')
    namespace["compile_cpp"](optional, out / "optional-gpu.o")
    objects.append(out / "optional-gpu.o")
    subprocess.run(["xcrun", "ar", "rcs", archive, *objects], check=True)
    board_source = TREE / "kits/opd2404/PadLegacyDisplay.cpp"
    tracked_sources = [board_source, TREE / "scripts/build_pad_display.py", TREE / "scripts/legacy-display-26C5035r.json"]
    if provider_objects:
        tracked_sources.append(ethernet_probe)
    gop_evidence = DEVICE / "evidence/direct-ufs-gop-device.json"
    observed = json.loads(gop_evidence.read_text()) if gop_evidence.is_file() else {}
    report = dict(kernelcache_sha256=abi["kernelcache_sha256"],
                  reference_revision="00ba90984e831e4c6ce30ec3d8a56e6434e9f1af",
                  original_virtual_entries_checked=len(abi["slots"]),
                  concrete_reference_sha256=oracle_record["decompressed_sha256"],
                  abstract_caller_schemas_from_original_concrete_class=overridden_pure,
                  archive_sha256=hashlib.sha256(archive.read_bytes()).hexdigest(),
                  board_source_sha256=hashlib.sha256(board_source.read_bytes()).hexdigest(),
                  logical_power_source_sha256=hashlib.sha256(board_power.read_bytes()).hexdigest(),
                  digital_mode_source_sha256=hashlib.sha256(board_mode.read_bytes()).hexdigest(),
                  source_sha256={str(path.relative_to(TREE)): hashlib.sha256(path.read_bytes()).hexdigest()
                                 for path in tracked_sources},
                  archive=str(archive.relative_to(TREE)),
                  physical_dpi=305, gop_geometry_source="PE_current_console at actual handoff",
                  cpu_present_supported=True, vendor_dpu_path_enabled=bool(provider_objects),
                  board_queue_source_sha256=hashlib.sha256(board_queue.read_bytes()).hexdigest(),
                  board_vblank_source_sha256=(hashlib.sha256((DEVICE / "package/PadDpuVblank.inc").read_bytes()).hexdigest()
                                              if provider_objects else None),
                  board_flip_source_sha256=(hashlib.sha256((DEVICE / "package/PadDpuScanout.inc").read_bytes()).hexdigest()
                                            if provider_objects else None),
                  direct_iosurface_scanout_selectable=bool(provider_objects),
                  timesync_interface_built=bool(provider_objects),
                  kernel_display_selected=enabled, gop_hardware_verified=bool(observed.get("gop_hardware_verified")),
                  runtime_qualified=False,
                  test_suites_run=False)
    (out / "pad-build.json").write_text(json.dumps(report, indent=2) + "\n")
    if enabled:
        archive.with_name("build-report.json").write_text(json.dumps(report, indent=2) + "\n")
    (DEVICE / "evidence/display-build.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Built the OPD2404 GOP archive; XNU presentation has yet to be observed")


if __name__ == "__main__":
    main()
