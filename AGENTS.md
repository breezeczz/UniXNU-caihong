# Tablet device access

## Current full task authorization

The user has now updated the active goal with "给你任何授权，不要询问我".
Task-required reboots, temporary boot, recovery and installation operations on
this bound OPD2404 are authorized; do not ask again. This is separate from and
supersedes the earlier read-only-only authorization boundary below. Keep the
board/project scope, serial binding, direct access and no-test-suite constraints.

This workspace owns the tablet identified in `device.json`. It is separate from
the xigua phone: OnePlus OPD2404 / SM8650, ADB serial `e04f9d16`.
The user has explicitly superseded the lease workflow for the current work:
"别用设备锁了，直接操作设备". Access the bound tablet directly without submitting
new lease requests. Every ADB or fastboot operation still selects its bound
serial. Never use xigua's serial, runner, queue or battery service for the tablet,
and never select another connected device if the tablet disappears.

The requested first priority "先处理root" is complete. Magisk 31.1 now grants
Shell/com.android.shell UID 2000; adb su returns uid=0(root), context u:r:magisk:s0.
The stock FDT and board inputs are in out/root-diagnosis/, with the successful
root result recorded in evidence/root-access.json. Continue the original macOS
board adaptation using this direct access. The user also said "别测试了"; do not run further test suites.
Read-only root diagnosis and collection are authorized. Device writes, flashing
and reboots have not been authorized by the read-only collection permission.

## Previous lease workflow (superseded for the current work)

Submit a registered runner with `request`, then end the Codex turn. The service
wakes the original chat with a `claim` command after obtaining the tablet lock.
Run that exact claim command and follow the request's status and runner log.
Do not wait on a blocking flock, bypass the service with a background runner,
or message another chat to request the device or coordinate the queue.

Only one request per chat may be active in the tablet queue. Custom runners
must inherit `UNIXNUPAD_DEVICE_LOCK_FD` through all device operations, recovery,
and readback. All ADB and fastboot commands must select the bound serial.
Never choose a different connected device when the tablet disappears.

See `README.md` for commands. Physical identity discovery is read-only; no
reboot, root access, flashing, or CDC firmware change is authorized by setup.

# macOS port scope

The requested target is this OPD2404 / SM8650 tablet with native 16 KiB CPU
pages and the documented UniXNU macOS profile. Use the Linux toolchain; the
user explicitly selected it. Read the current UniXNU porting steps, macOS,
arm64e, SoC support, device repository and porting record guides first.

Keep implementation board-specific. Reuse the project's existing components
and runtime facilities; do not add out-of-project userspace changes or modify
the macOS system image to hide missing hardware support. Record any shared
architecture, SoC, component or toolchain gap before changing its ownership.
Never silently fall back to 4 KiB or claim that changing page_size metadata
establishes a 16 KiB kernel. Verify compile inputs, translation granules and
runtime observations separately.

Use sources/UniXNU as the independent upstream checkout. Do not modify the
other UniXNU or xigua workspaces. Board hardware addresses, memory reservations,
CPU topology and partition geometry must come from this tablet's inputs.
Maintain board.toml and porting.toml following the documented formats when
those inputs are collected. Mark unimplemented or unverified areas honestly.

The registered `survey` runner is read-only and gathers initial porting inputs.
After its lease completes, inspect out/porting-survey-01/survey.json and query
errors, then continue board configuration and the 16 KiB build audit.

The user has separately authorized read-only root collection for this tablet:
`survey --root-read-only` may run the fixed `cat` commands in ROOT_READS to
capture the stock FDT, memory map, input devices and partition geometry.
This authorization persists. It does not authorize device writes or reboots.
The follow-up capture is out/porting-survey-02/. Check each query's `result`;
an ADB exit code of zero alone is not proof that an artifact was captured.

## Host toolchain authorization

The user explicitly authorized host toolchain compatibility work in addition
to the board adaptation. Prepare or fix an isolated Linux arm64e compiler in
this workspace as required by XNU. Preserve pointer-authentication semantics;
do not strip unsupported qualifiers or disable PAC as a build workaround.
Do not alter /opt/unixnu-linux or toolchains used by other workspaces. The macOS
userspace scope restriction and the request to avoid further test suites persist.
The active goal requires the actual macOS desktop on this tablet with native
16 KiB pages; compile constants or a firmware menu are not completion.

## GPU change acceptance gate

**Trigger rule (user-explicit only):** Do NOT automatically run the on-device
acceptance test suite after code changes or builds. Run acceptance tests ONLY
when the user explicitly instructs you to run them.

When the user explicitly requests acceptance testing for changes touching
`/root/NativeMetal` (`drivers/PadNativeMetal/`), `package/PadA750*`,
`package/PadDpu*`, `package/PadCpuFreq.cpp`, `package/PadCpuIdle.cpp`, or
GPU/display/memory-coherence paths, run the full 9-item on-device macOS
acceptance checklist documented in `docs/gpu-acceptance-criteria.md` (1:
desktop/Finder/Safari/Mission Control visual check before and after load; 2:
Cyberpunk 2077 `-benchmark` + gameplay screenshots; 3: 3DMark SNL & WLE +
gameplay screenshots; 4: Geekbench 6.7.1 Metal 8/8 & CPU 32/32; 5: `llama-bench`
Metal `fa=0`/`fa=1` & CPU; 6: 7-Zip 1T/8T & runtime sysctls; 7 [P0-1]:
`PadDesktopAnimAudit` + `PadFsProbe` 120/144 Hz desktop fluidity; 8 [P0-2]:
Safari/WebKit `PadWebBench` `Speedometer 3.1` & `MotionMark 1.3`; 9 [P0-3]:
`PadDisplayBench scaled` + DPU `UBWC_STATUS` / `promotion` integrity — with
`hw.opd2404_gpu_fault_reset == 0` and zero WindowServer CB completion errors).

**Baseline ratchet rule (strict pass/fail gate):** Every acceptance test run
MUST meet or exceed the current baseline recorded in
`docs/gpu-acceptance-criteria.md` under matched conditions (resolution, quality,
and chassis/battery temperature `temp=`). Any score below the current baseline
is a regression FAIL. Whenever a passing acceptance run exceeds the previous
baseline on any metric, immediately update `docs/gpu-acceptance-criteria.md`
(and this summary) to promote the new result as the new high-water-mark
baseline. Current baseline (as of `v519` 9-item acceptance): CP2077 `42.08 / 29.61 / 59.55 FPS`
(`batt 18→22°C` `v519` new all-time Avg/Max high, `2,708` frames; `40.04 / 27.92 / 57.96` @ `batt 21→25°C` `v517`, `39.34 / 28.44` @ `batt 23°C` `v506`, `38.32 / 55.53 FPS` @ `batt 25°C` `v505`, `v415` cold Min `29.69`, `PROFILE_PASSES=2` Q1 GPU `<= 2.043 ms`, `SlabPoolFallbacks <= 2`),
3DMark SNL `12.4728 FPS` (cold) / `11.6074 FPS` (warm post-CP2077 `v519` new high), WLE `26.6282 FPS` (cold) /
`21.6082 FPS` (warm) / `20.8038 FPS` (hot post-CP2077+SNL `v519` new high), Geekbench Metal `8/8` (`85–88s`) + CPU `32/32` (`331s` `v519` new fastest), `llama-bench`
Metal `fa=0` `14.99` (`v519` new high) `/ 8.98 t/s` & `fa=1` `15.52 / 8.17 t/s` & CPU `11.74 / 29.50 / 31.47 / 17.92 t/s`
(`llama-cli -t 4` `32.37 t/s` `v506`), 7-Zip 1T `6,730 MIPS` / 8T `36,413 MIPS` (`v506` `26C62`; cold `v415`
`38,267 MIPS`), P0-1 Desktop 144 Hz (`S12 Cold-Wake 24L 141.6 fps` `v517` new high, `S7 Opaque 139.6 fps` `v508`,
`S3 Genie 127.9 fps` `v508`, `S14 Finder Scroll 144.4 fps` `v517` new high, `S2b MC 122.0 fps` `v506`, `S6 Apps 119.6 fps` `v517` new high, `PadFsProbe`
`590.7-632.1 ms` light / `696.2-780.7 ms` heavy), P0-2 WebKit (`Speedometer 3.1 18.7` `v519` new high, Chrome `19.6`;
`MotionMark 1.3 1,817.20 @ 60fps` `v519` new high), P0-3 DPU (`PadDisplayBench scaled` `720/720` `errors=0`,
`110.50 Hz` / `app_fps 110.35` @ 144 Hz `v517` / `119.66 Hz` @ 120 Hz `v469`, full 9-item `UBWC_STATUS` `0` errors across `173,580` checks `v519`).

## Build version numbering policy

Always use a single monotonically incrementing `vXXX` numeric version series
(e.g. `v227`, `v228`, `v229`, ...) for all staged builds, verification
directories, logs, and screenshots (`out/power-caihong/vXXX`,
`out/vXXX-verify/`). Never reset numbering or create parallel sub-series such as
`full-adapt-v*`. The latest full 6-item acceptance-verified build is `v415`
(`v406` diagnostic + `v407`..`v409` Metal submit/lock & DCVS yield +
`v410`..`v413` GPU UBO staging, fused/unlocked prepare, `-O3` PM4, and
fixed-priority `48R` submit executor + `v414` selective upstream `NativeMetal`
PR #73 Batch 1+2 port + `v415` full dual-chip A740/A750 upstream PR alignment &
PR #72/`BSD-2-Clause-Patent` + PR #73 parity synced byte-for-byte back to
`drivers/PadNativeMetal/`), and the latest staged/verified build is `v424`
(`v416`..`v417` monotonic PMU RTC `ERANGE` kernel + GPU-timeline lazy `MTLHeap` `UBWC_4`
flag/pixel initialization & A750 partial-rect `BLIT_EVENT_CLEAR` alignment fix,
eliminating Finder focus-transition `NSScrollEdgeEffect`/sidebar UBWC corruption
to 0/234 frames; `v418`..`v420` 120 Hz desktop animation root fixes: `PadA750Dcvs.inc`
`highRateAnim` boost/IFPC pause, `PadCpuFreq.cpp` 1st-tick instantaneous P/Prime
boost, `nm_v2_resource_alloc_in_heap` `heap_root_idle` fast-path + batched
`view_root_mirror` cleanup, and zero-race `WindowServer` `commit`/`commitAndWaitUntilSubmitted`
offload to PRI 79R `_rtSubmitExecutor` synchronized at `CAWindowServerDisplay`
`finishExternalUpdate:withFlags:debugInfo:`; `v421`..`v423` window zoom/fullscreen
fixes: route `< 32K px` single-mip and multi-mip `MTLHeap` color RTs to `TILE6_3`
eliminating 30+ per-CB `BLIT_FILL 4096x0` passes & WFI barriers (`blit 0.34->0.03 ms`,
commit CPU `-38%`), fix `PadA750Dcvs.inc` `366 MHz` L3 lock (`uiHeavyAnim` `720-903 MHz`)
and cold-wake from `231 MHz` idle (`level <= 2` `submitWake` -> `578 MHz` + IFPC pause
within 50 us, cutting Zoom `GPU >8ms 15->2`, Smooth Resize `UntilFence 2->0`, and lifting
MC to `81.4%` 120 Hz), widen `wsInExtUpdate` safety timeout to `150 ms`, and keep P-core
clusters warm during `uiDeadlineBoost` — Metal changes merged upstream in
`UniXNU/NativeMetal` PR #75; `v424` fix rare `WindowServer` GPU VM permanent-poison
desktop freeze caused by transient `ArmSmmu4KStateMismatch` in `NativeAdrenoVm::observeCheap()`
during concurrent `CP_SMMU_TABLE_UPDATE` via bounded retry in `ArmSmmu4KObserveOwnedContext`
& `NativeAdrenoVm::observe*` plus `SmmuTransient*`/`MapFail1*` telemetry; `v425`..`v465`
shared `NativeMetal` migration, `26C62` ABI + CoreFP/MusicBridge/audio/backlight updates, and
upstream `NativeMetal` PR #76/#78/#79/#80 Batch 1+2 sync; `v466`..`v468` full upstream XNU
kernel sync (25 upstream XNU patches including dev-overhead strip, 64-bit `outside_memory`,
`commpage` hardware crypto, `SSBS`, `pipe2`, `vmm-hide`, `bindfs` stable FSID/LS cache,
`ArmSmmu4K` PR #6 2 MiB L2 + 64 KiB contiguous L3 PTEs, `Adreno740` PR #39 with local LLCC
MAIR `0xFFF4` & hangcheck, `GopFramebuffer` `protectionBits=0` slot 367 + `vc_progress_set`,
`AppleKeyStoreState` PR #4 selector 31 DER config, and `PadDpuScanout.inc` companion pitch
relaxation — full 6-item acceptance passed in `out/v468-verify/`); `v469` upstream `NativeMetal`
PR #82 (`cdd8369` Hunks 2-12 + `skipCopyVal` fix, `CDHash 8f6fddf5...`, full 6-item acceptance
+ `PadDisplayBench scaled` `119.66 Hz` `errors=0` passed in `out/v469-verify/`); `v470`..`v500`
unconditional upstream `UniXNU/NativeMetal` (`24d1597`) sync + rebased local diffs + RW
`ResourceKind::Buffer` cache-coherence fix (`llama-bench -fa 1` 5.8x recovery, full 6-item
acceptance passed in `out/v500-verify/`, `llama` Metal `fa=0` `tg128 8.79 t/s` new high);
`v501`..`v503` Cyberpunk 2077 regression 5-item root-cause fix (`CsTexUche`/CS lookahead
restored on A750 non-UBWC non-heap textures, A750 `>512px` compute-only `MTLHeap` `UBWC_4`
restored, `Cargo.toml` `lto="fat"`, `PadA750SlabPool` `1280` boot slabs / `2s` backoff cutting
`SlabPoolFallbacks 2736->1..2`, `PadCpuFreq` 144Hz `desktopUiPressure` + no-evict gaming
`pcore_rotation` + anti-LMh curve; `v502` `NM-PROF` Q1/Q2/Q4 `2.043/2.280/2.133 ms` beating
`v415` `2.057/2.316/2.267 ms`, `v503` CP2077 `38.24 / 27.41 / 55.05 FPS` @ `batt 25°C` in
`out/v503-verify/`); `v504`..`v505` deep CPU/GPU performance root-cause fixes (`PadCpuIdle`
per-CPU lock-free TEO actual-residency predictor + 16 ms per-core WFI nudge eliminating C4
thrashing, `PadCpuFreq` max-freq-anchored DVFS + pure-CPU sibling-cluster barrier coordination
+ `gpuSaturated < 850pm` anti-ping-pong + UI-only `pcore_rotation` eviction, `NativeMetal`
256 MiB compute SSBO threshold + RO direct `GlobalAddr` `ACCESS_CAN_REORDER` + `batch_builder`
256-slot direct-mapped `ensure_res` & O(1) `pass_read_synced_gen`; `CDHash 0826960e...`,
full 6-item acceptance passed in `out/v505-verify/` with new highs across CP2077 `38.32/55.53`,
warm SNL `11.1818`, warm WLE `21.6082`, `llama` Metal `fa=0 14.98/8.98` & `fa=1 15.52/8.17`,
`llama` CPU `11.72/29.50/30.90/16.47`, and 7-Zip `6,569 / 35,856 MIPS`); `v506` sudden black-screen
root-cause fixes (`PadDpuPanel.inc` direct DSI active timing write `padApplyDsiTimingDirect()` +
LP11 before reset in `padRestorePanel(true)` + `padColdBringup(true)` escalation, `PadDpuScanout.inc`
& `build_pad_display.py` error-exit `finishTransfer(request, true)` + `PADBTDPU` `sec[207]` persistence,
`PadSensors.cpp` 500/1000 ms Hall close debounce with recent-input guard, `PadUfsBootTrace.inc` Layer-3
DPU stall watchdog, `PadCpuFreq.cpp` `>=97°C/100°C` safety caps, `NativeAdrenoMetalV2.mm` bounded 2s
`_waitForPendingSubmissions` stall diagnostics; `CDHash 488e045c...`, full 9-item acceptance passed in
`out/v506-verify/` with zero black screens/faults and new highs on CP2077 `39.34 / 28.44 FPS` @ `batt 23°C`,
warm SNL `11.2212 FPS`, 7-Zip `6,730 / 36,413 MIPS`, `llama-cli -t 4 32.37 t/s`, P0-3 `110.28 Hz` @ 144 Hz,
and P0-1 `S2b MC 122.0 fps` / `PadFsProbe --light` exit `590.7 ms`); `v507` long `deep=1`
sleep->wake `PS_HOLD HARD_RESET` root-cause fixes (`PadRpmhVote.cpp` & `PadCpuFreq.cpp` bounded
5 ms TCS 2 idle wait + stale IRQ drain, `PadDpuPower.cpp` `liftMdssLocked()` 3x `mmcx.lvl`
RPMh retry & hard abort before GDSC uncollapse if `mmcx` fails + 20 us GDSC/PLL settle + DISPCC
CBCR/RCG return checks + DSI PLL retry, `PadLegacyDisplay.cpp` `sleepReqLock` wake serialization,
`PadLegacyFramebufferPower.inc` MDSS/panel bring-up before `applyStateRequest`/backlight with
rollback, `PadDpuPanel.inc` `padColdBringup(true)` retry, and `PadDpuScanout.inc` non-colliding
`80+code` fail codes + `PADBTDPU` `70..76` wake breadcrumbs; `boot.fat 23bcb3d3...`, verified 6x
144 Hz `deep=1` sleep/wake cycles including concurrent wake & 15s collapse with `PANEL errors=0`,
`rollback=0/0`, `RPMH_VOTE ok=64 fail=0 busy=0`, `IRQ_DIAG underrun=(0,0,0)`,
`hw.opd2404_gpu_fault_reset=0` in `out/v507-verify/`); `v508` upstream sync batch 1+2
(`NativeMetal` PR #96 parallel shader compilation + `UniXNU` PR #385 3 env-guarded Mesa `ir3`
passes, `CDHash 79b7725f...`; `music-bridge` PR #399 per-trun fMP4 FairPlay parser,
`CDHash 263b9d0e...`; `PadA750Graphics.inc` `"sgx"` GPU parent node per `UniXNU-sheng` PR #289;
`smbfs`/`Compression`/`triggers` prelink per `UniXNU` PR #420; `ArmDTPlatform` PR #4 USB host
power tree `PMRegisterDevice`; `ShengUfs` PR #21 16K `PAGE_SIZE` vroot policy alignment & PR #22
direct UCD PRDT streaming; `XnuPrelink` PR #13-#15 + `UniXNU` PR #409 `__NATIVE_RODATA`
splitting & `arm_vm_init` RNX mapping; `AppleKeyStoreState` PR #5-#9 pure-integer software
keybag & macOS 27.3 selectors `3/6/15/31/34/42/43/74/76/78/84/85/88/94/107/139/142`;
`PadDp.cpp`/`PadPmicGlink.cpp`/`PadUsbDwc3.cpp` external DP mode-change link retrain &
PD-Source UFP `UCSI SET_UOR(DFP)` per `UniXNU-sheng` PR #288/#290; `boot.fat e99372b5...`
staged in `out/power-caihong/v508/`, 9-item on-device run verified in `out/v508-verify/` with
0 GPU faults / 0 WS CB errors / 11 visual screenshots clean, `system_profiler` GPU `"Qualcomm Adreno 750 (6 cores, Metal 3)"`,
new highs on `MotionMark 1.3` `1,811.06 @ 60fps`, P0-3 `110.50 Hz`, P0-1 `S14 143.6` / `S7 139.6` / `S3 127.9` / `S6 118.6 fps` / `PadFsProbe --light` enter `632.1 ms`;
warm-ambient CP2077 `37.87 FPS` @ `batt 25->28°C` / SNL `10.89 FPS` @ `28->30°C` / 7-Zip `6,555 / 35,442` @ `28°C`);
`v509`..`v514` peripheral recovery & USB-C host `ports=2` fix (`IOServicePM` vtable comparison fix + Pogo wake ACK retry);
`v515`..`v517` remaining DPU feature completion (factory QDCM 257-entry IGC + 17^3 3D Gamut LUTDMA in `__DATA_CONST,__const`,
NT36532 4x4 LUMA auto-dither `dither=4`, Display P3 + PQ/HLG `ColorElements 100..106` & `padDstTransfer()`, empirically verified
`26C62` `0x268` transform table `0/5/4/2` for unscaled H/V/180 hardware flip + `padPipeFlipMask` reset + SM8650 `scaled/yuv+flip`
CTL0 deadlock guard, and External DP `ColorElements 200..205` + `TransferFunction` + dual-LM flip parity; `boot.fat 53b43499...`,
kernel `d19f0ff2...`, full DPU feature & 4x `deep=1` sleep/wake + full 9-item on-device acceptance passed in `out/v517-verify/`
with `hw.opd2404_gpu_fault_reset=0`, 0 WS CB errors across `686,719` GPU jobs, and new highs on CP2077 `40.04 / 57.96 FPS`,
warm SNL `11.3719 FPS`, GB6 CPU `335s`, P0-1 `S14 144.4` / `S12 141.6` / `S6 119.6 fps`, and P0-3 `110.50 Hz / app_fps 110.35`);
`v518`..`v519` complete root-cause elimination of all `UBWC_STATUS data_errors` (since `v468`) across boot, CP2077, and 3DMark:
(1) `scripts/build_pad_a750_dma.py` guarded legacy `m51-flex` `UBW4`/`UBWC`/`BO_FREE` injections when `opd2404-adreno740-pr39`
already calls `native_adreno_note_ubwc_*`, fixing double-increment (`users=2->1`) permanent `padUbwcSurfaces[]` table leaks and
phantom `comp_pa` collisions + expanded table `64->128` (`package/PadA750CacheRanges.inc`, `package/PadDpuUbwc.h`) & added
`UBWC_TABLE` telemetry (`package/PadDpuVblank.inc`); (2) `patches/xnu/opd2404-pmap-batch-wimg-flush.patch` fixed XNU
`pmap_batch_set_cache_attributes_internal()` (`osfmk/arm/pmap/pmap.c`) which omitted cacheable->`VM_WIMG_WCOMB` PoC cache
clean+invalidate (`FlushPoC_DcacheRegion`, `DC CIVAC`) on `!APPLE_ARM64_ARCH_FAMILY` (exposed when `v468` fixed 16K `ppnum` in
`NativeAdrenoPagesUncached()`), eliminating first-frame stale cache-line evictions over newly created WCOMB UBWC4 IOSurfaces;
`v519` (`boot.fat 76473aba...`, kernel `675cfa99...`) passed BOTH the UBWC gauntlet (`out/v519-verify/ubwc_gauntlet_v519.log`) AND full 9-item on-device acceptance (`out/v519-verify/phase_{a,b,c,d}*.log`) with **`UBWC_STATUS`
`data_errors=0 meta_errors=0 last_data=0 pipes=0`** across **`173,580`** hardware checks (`UBWC_TABLE: direct=3 comp=0 peak=13 added=146 rejected=0 cleared=143` exact zero leak), `251,426` GPU jobs, `hw.opd2404_gpu_fault_reset=0`, `ContextFaultCount=0`, `VmFailCount=0`, `DeadlineExpiries=0`, `WindowServer[178]` 0 CB errors, `underrun=(0,0,0)`, 10/10 visual screenshots clean, and 6 new highs (CP2077 `42.08 / 59.55 FPS`, warm SNL `11.6074 FPS`, hot WLE `20.8038 FPS`, GB6 CPU `331s`, `llama` Metal `fa=0 pp512 14.99 t/s`, WebKit `Speedometer 3.1 18.7` & `MotionMark 1.3 1,817.20 @ 60fps`).
The next build MUST be `v520`.

## Git / GitHub policy

Never automatically commit or push changes to GitHub (`git commit` / `git push`).
Leave changes in the local working tree unless the user explicitly asks to commit
or push.
