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

All future changes touching `drivers/PadNativeMetal/`, `package/PadA750*`,
`package/PadDpu*`, or GPU/display/memory-coherence paths MUST pass the full
on-device macOS acceptance checklist documented in
`docs/gpu-acceptance-criteria.md` (desktop/Finder/Safari/Mission Control
visual check before and after compute load, Cyberpunk 2077 `-benchmark` +
gameplay screenshots, Geekbench 6.7.1 Metal 8/8 & CPU 16/16, `llama-bench`
Metal `fa=0`/`fa=1` & CPU, 7-Zip 1T/8T & kernel runtime sysctls, with
`hw.opd2404_gpu_fault_reset == 0` and zero WindowServer CB completion errors).

## Git / GitHub policy

Never automatically commit or push changes to GitHub (`git commit` / `git push`).
Leave changes in the local working tree unless the user explicitly asks to commit
or push.
