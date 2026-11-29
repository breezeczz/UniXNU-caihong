# unixnuPad macOS port

Target: OnePlus OPD2404 / SM8650, UniXNU `macos-27.3-26C5035r`, native
16 KiB CPU pages, built with the Linux toolchain. Root access and the stock
hardware capture are complete. The isolated compiler now builds the native
arm64e kernel and a strict macOS fileset with no missing or stubbed bindings.
The running V6 installation uses UFS LUN 0 with 100 GiB split into 1 GiB
boot, 17 GiB verified system storage and 82 GiB writable APFS Data. The
firmware carrier and the UFS payload have no RAM disk. The payload describes
all eight CPUs and uses the captured high and low memory banks with firmware
reservations excluded. [UFS plan](evidence/ufs-100g-plan.json),
[payload build](evidence/direct-ufs-payload-build.json).

### Current macOS runtime status (Upstream GPU + m2v Sync + Track 2 CPU DVFS + Track 3 6-Speaker Audio + Track 4 Thermal/Controls verified)

The installed OPD2404 macOS desktop (`out/power-caihong/track5-gpu-m2v-sync-v3`,
boot UUID `87FD4A88-8761-436D-BD59-4F4975423341`, kernel `adc54c5a...`, Boot FAT
`c9a386ee...`) runs on native 16 KiB CPU pages with all eight cores online
(6P + 2E), synced `2026-11-25` upstream GPU/Turnip/Metal/`metal2vulkan` stack,
full restored `NativeAES` (UID0), `FairPlayIOKit`, `AppleKeyStore`,
`AppleCredentialManager`, `Iris33` video, WCN7850 Wi-Fi, Novatek touch, Pogo
keyboard/trackpad, SM8650 4-domain CPU EPSS + L3 DVFS, 6-speaker CoreAudio
playback, SM8650 TSENS thermal pressure (`AppleSMCSensorDispatcher`), physical
volume/power buttons, and real-time dual-KTZ8866 brightness control.

- **Upstream GPU + `metal2vulkan` Sync (2026-11-25)** (`scripts/build_pad_upstream_gpu_sync.py`,
  `out/gpu-a750-inputs/linux-metal-upstream-20261126/plugin-build.json`,
  `evidence/opd2404-upstream-sync.json`):
  - Synced `Adreno740` (`2962e289`, PR #30 retained submit/recovery diagnostics +
    null-VM map panic fix), `AdrenoMetal` (`0b7094bf`, PR #72 zero-copy in-place
    linear host-import textures, attachment feedback loop, sub-page host buffer
    imports, atomic `globalTraceObjectID`, eager pipeline finish),
    `UniXNU/metal2vulkan` (`87a869f7`, zero carried patches, arm64e PAC bridge
    `blraaz=4597 braaz=349 retab=7485` with zero `blr`/`xpaci`), and Mesa Turnip
    (`85fda3b364` + all 26 upstream UniXNU patches including
    `turnip-darwin-runtime-capabilities.patch` and
    `turnip-darwin-timeline-wait-many.patch`) while retaining OPD2404's
    tile-scissor, `opd2404-queue-finish-barrier.patch`,
    `opd2404-ro-host-import.patch` (read-only IO-coherent `WindowServer`
    IOSurface imports), `opd2404-video-surface-lifetime.patch` (preventing 4K
    `x420` `WallpaperAerialsExtension` wired-memory Jetsam kills),
    `opd2404-command-buffer-wait.patch`, YCbCr `IOSurfaceGetSeed`-skip disable
    for `Iris33`/`VtHost` recycled surfaces, 16-byte CoreImage IOSurface
    alignment, and lock-free `familyForCaller` PC cache fixes.
  - Live `WindowServer` loaded `NativeAdrenoMetal` (`CDHash 0b1a1e3f...`,
    11.81 MB) and `libvulkan_freedreno.dylib` (`CDHash db8b78fe...`, 17.53 MB);
    `SnoopedImports` rose to 57 (`200 MB`), per-job CPU cache maintenance fell
    99% (`MaintNS` `31.36s -> 0.89s` = `0.068 ms/job`), `JobsOver8MS` fell from
    `20.5%` to `0.32%` (`42/13025`, `DeadlineExpiries=0`), wired memory dropped
    to `3.16 GiB`, `WallpaperAerialsExtension` stayed steady at `223 MB`, and
    `AGXAccelerator` retired 13,025 CP-stamped jobs with `ResetEpoch=0` and zero
    GPU/Metal crashes or regressions.

- **Track 4 Thermal, Controls & Trackpad Fix** (`package/PadThermal.cpp`,
  `package/PadThermalLevel.cpp`, `package/PadPowerButton.cpp`,
  `package/PadTouchPointer.inc`, `package/PadBacklight.cpp`,
  `package/PadPogoHid.inc`, `package/PadPogoTrackpad.inc`):
  - Maps all 3 SM8650 TSENS v2 TM windows (`0x0c228000/0x0c229000/0x0c22a000`,
    44/44 sensors valid: `valid=7fff,ffff,1fff`) and publishes macOS
    `AppleSMCSensorDispatcher` (`mTPL`), actively polled by live
    `thermalmonitord` (`pid139=142`, `open=1/0/0`, real `nominal`/`heavy`
    transitions `high=2 chg=26`).
  - Extends SPMI hardware buttons (`pon_apid=0x215` Power + Volume Up RESIN,
    `vd_apid=0x22f` PM8550 GPIO6 Volume Down, `errors=0`) with dedicated
    `PadVolumeKeys` HID Consumer Control (`0xE9`/`0xEA`, matched by EventSystem).
  - Adds thread-safe real-time 11-bit dual-KTZ8866 brightness control
    (`hw.opd2404_brightness`, verified `1433 -> 1283 -> 1433` readback on both
    SE6 and SE2 with 0 failures) and wires Pogo keyboard brightness keys
    (`0x006f`/`0x0070`).
  - Restores HID Mouse + 2D Scroll (`Report 2`, AC Pan) on `PadPogoKeyboard` so
    the OnePlus Pad Pro Keyboard trackpad moves the macOS cursor, clicks, taps,
    and 2-finger scrolls natively through `AppleUserHIDEventDriver`.
- **Track 3 Audio** (`package/PadAudio.cpp`, `package/PadAudioReach.c`,
  `package/PadAw882xx.c`, `package/PadAudioService.cpp`,
  `scripts/build_pad_audio_hal.py`): brings up ADSP `adsp_apps` GPR + SM8650
  AudioReach Secondary TDM (`MODULE_ID_TDM_SINK`, 8-slot 32-bit 48 kHz over
  GPIO121–124) with a low `<4 GiB` DMA buffer (`0xB7000000`) on dedicated Apps
  SMMU bypass bank `0x45`, drives all 6 AW88261 (`PID 0x2113`) smart PAs over
  QUP I2C Hub 4/7 using stock OPD2404 ACF `Music` tables, and bundles
  `/Library/Audio/Plug-Ins/HAL/OPD2404Audio.driver` (`CDHash` `209a462b...`) in
  `addon.bin` + `owner-trust.bundle`. Live macOS verification enumerated
  `Speaker` in `system_profiler SPAudioDataType`, locked all 6 amplifiers
  (`amps=0x3f lock=0x3f sysst=0311`), and delivered PCM periods cleanly across
  `afplay`/`say` with 0 errors and 5 s idle power-down (microphone capture via
  WCD939x SoundWire TX remains pending).
- **Track 2 CPU EPSS + L3 DVFS** (`package/PadCpuFreq.cpp`,
  `patches/xnu/opd2404-cpu-idle.patch`): enables SM8650 4-domain CPU EPSS (`d0`
  2×A520 `364..2265 MHz`, `d1` 2×A720-low `499..2956 MHz`, `d2` 1×X4
  `480..3302 MHz`, `d3` 3×A720-high `499..3148 MHz`, fixing the `499 MHz`
  boot-default bottleneck on `d3`) and L3 EPSS DVFS (`364..2035 MHz`).
  Single-core Perl 20M loop time improved from `1.32s` (V6) to `0.55s` (`2.40×`
  faster), and 6-core parallel execution completed in `0.62s` wall time (`3.45s`
  user).

See [thermal, controls and trackpad record](evidence/opd2404-thermal-controls.json),
[audio hardware inventory](evidence/opd2404-audio-inventory.json),
[CPU EPSS + L3 DVFS record](evidence/opd2404-cpufreq-dvfs.json) and
[desktop and HID records](evidence/opd2404-standard-hid.json).

### USB startup and image installation

Connect the bound OPD2404 to the Linux host with a USB data cable while Android
is running. The updater checks the board identity and partition layout, writes
the macOS Boot partition (`sda15`) and verifies its SHA-256 readback, then loads
the verified UEFI carrier (`out/power-caihong/late-pil.img`) into RAM over
temporary Fastboot.
Use `--boot-build BUILD_DIRECTORY` for a complete update and temporary boot.
Use `--boot-build BUILD_DIRECTORY --update-only` to stage the image and stay in
Android. A subsequent `--usb-resident` boots the image already on `sda15`.
Before rebooting into Fastboot, the updater checks both GPT copies and hashes the
installed Boot partition.

For a read-only stock Android capture on the bound tablet, use
`python3 scripts/pad_porting_survey.py --direct --output out/porting-survey-04`.
The capture includes Android's framework features, ALSA cards and PCM devices.
The optional `--root-read-only` adds the fixed privileged board inputs.

For an earlier wireless recovery launch that is still armed, return to Android and run
`python3 scripts/pad_remote_boot.py --restore` over bound USB. The recovery operation
uses the original stock backup and journal. Its history is in the
[legacy restoration record](evidence/remote-boot-opd2404.json).
For the verified Android wireless debugging (`192.168.2.5`), macOS SSH (`192.168.2.10`),
mDNS discovery pitfalls, and wireless reboot/recovery runbook, see
[docs/wireless-debugging.md](docs/wireless-debugging.md).

The unlocked macOS desktop runs on all eight CPU cores with 14.33 GiB
available to XNU. The WCN7850 uses the tablet's kiwi firmware and the sheng
ath12k driver and supplicant. It joined a WPA2 access point, obtained an IPv4
lease and returned ICMP echo replies. Both display links scan at 120 Hz.
The A750 uses the 3,096 KiB GPU system-cache slice across all four banks.
The shared Adreno driver verified a GPU page-table switch by reading back
the hardware context bank. It then performed 4,193 switches on the command
processor and four on the CPU during one boot.
On the native 3000 × 2120 desktop, a Core Animation window requesting
120 fps presented 5,151 new frames in 75.41 seconds (68.31 fps).
The fastest 30.48-second interval averaged 73.12 fps. Each counted frame
completed a display flush and advanced the counters on both panel links.
The next kernel selected the stock 903 MHz GPU level and presented 5,320
frames in 75.42 seconds (70.54 fps) during the same animation. Its fastest
32.09-second interval averaged 72.77 fps. CoreWLAN reported an active,
powered en0 and started a scan. The diagnostic process exited before it
reported a result count. The previous resident Boot payload was restored.
On the connected desktop, a guarded driver presented 3,695 frames in 75.874
seconds (48.70 fps). A sheng driver with a board patch retaining inline Metal
argument bytes separately from command records presented 5,240 frames in
75.882 seconds (69.05 fps). Both boots completed the same unlocked desktop
animation, retained Wi-Fi association and received en0 gateway replies before
and after the animation. Neither recorded a WindowServer exit. The fastest
31.61 seconds on the repaired driver averaged 70.86 fps.
The next A750 kernel observed all 64 dirty lines in its cacheable read-only
GPU import and none in the non-cacheable control. During the connected
animation it presented 5,285 frames in 75.879 seconds (69.65 fps). Nine
real mappings used the qualified cache policy. The matching daily image
passed Boot readback on the tablet.
[Wi-Fi and desktop measurements](evidence/opd2404-wifi-display-performance.json).

The OPD2404 boots into XNU with live 16 KiB translation and VM pages. The
single-CPU diagnostic boot mounted Macintosh HD, SystemOS, Data and App
Cryptex after the board initialized the restricted DTrace policy. The GOP
driver reached publication and the original `/sbin/launchd` executed. With
the revised user address geometry and the read-only Lockdown Mode state ABI,
the original userspace starts `loginwindow` and `WindowServer`. The board's
Gunyah adapter satisfies the original `IOWatchdog` lookup, and the SoftwareAES
integration clears the AppleImage4 matching timeout. The board excludes the
original global DockChannel serial match because OPD2404 has no provider for
that transport. The next real boot passed the `IOUserResources` timeout,
started `clocksyncd`, and recorded zero GOP copies before watchdog recovery
to Android. The original TimeSync now uses the board's carrier-down Ethernet
interface to identify the local clock. Before the accelerator was available,
WindowServer reached HID initialization and aborted on Metal discovery.
The tablet's Adreno750v2 now completes stock GMU and HFI startup. Its separate
GPU SMMU uses the stock three-level 39-bit address space with 4 KiB GPU pages
backed by native 16 KiB CPU allocations. The GPU retired its first command
after the original signed ZAP authenticated. A subsequent boot mapped a
GPU buffer, read back an actual GPU write after fence completion and released
the backing after unmap. The existing AdrenoMetal bundle and Turnip library
cross-built on Linux for arm64e and install through the original Data-volume
GPU bundle path. The live GPU wrote through a process-private address space
and restored the kernel page table. IOGPU clients opened the accelerator
and retired hardware fences. A read-only file mapping in the Metal plugin
allows QuartzCore to load the original library. The GOP logical wake lets
WindowServer submit swaps. Earlier boots selected linear BGRA with an in-memory
QuartzCore instruction override. The board copied and retired those swaps and
captured the framebuffer. With the firmware GOP's active timing and 8-bit
sRGB attributes, WindowServer imported 102 Metal textures. It still selected
an Apple-compressed `&BGA` surface for display. Reporting zero compression
support in `IOMFBMaxSrcPixels` let QuartzCore select plain BGRA. The board
copied and retired 224 frames, and both DSI outputs changed while the scanout
showed the macOS sign-in screen. That boot subsequently panicked in libkern
dictionary serialization. The later captures linked above show the unlocked desktop.
[Display negotiation, scanout and boot records](evidence/opd2404-metal-surface-imports.json).
The original login
service now authorizes the local console session, unlocks its keychain and
keybag, and initializes its per-user launchd domain. Reporting the firmware's
active controller and panel state returned the first frame wait to normal.
WindowServer remained active and the framebuffer capture showed the original
account-update dialog. The longer boot let the original UserAccountUpdater
finish and launch Finder and Dock. The current direct UFS profile brings all
eight CPUs online and delivers a timer interrupt and an IPI to every core.
The aligned DarwinBoot window recovers its first 16 MiB prefix and XNU adopts
all 32,490 eligible low DDR pages. macOS reports 15,386,443,776 bytes
(14.33 GiB) with the firmware's reservations excluded. The framebuffer
capture contains the logged-in desktop. The bounded boot completed 225 samples
without a panic and returned to Android after capture. The user reported a
black built-in display during the subsequent resident macOS boot. The firmware now holds the stock display
supplies across clock initialization. Both DSI links and the mixer changed
checksums while the native macOS Lock Screen was visible in the framebuffer.
All 552 A750 fences retired during this boot. The original loginwindow then
requested display idle for the locked session.
[Panel, GPU and session evidence](evidence/opd2404-stay-in-macos.json).
[Eight-core desktop and RAM evidence](evidence/opd2404-full-cpu-ram.json).
[Bring-up record](evidence/caihong-bringup-resume.json).

The PID 1 exception points into `libobjc` while it reads the NSObject
metaclass. Its ISA mask uses 47 address bits. The baseline XNU build gives
TTBR0 39 bits, so bits above that address range survive the mask. The
OPD2404 kernel gives TTBR0 a full 16 KiB L1 and keeps TTBR1 at 39 bits.
The single-CPU boot recorded both 16 KiB granules and the revised live
address ranges, then passed the earlier Objective-C fault.
[Architecture record](evidence/caihong-bringup-resume.json).

The no-RAM-disk firmware reaches the original `UFSDxe`, recognizes UFS as
the boot medium, maps the controller and ICE regions, and gets a successful
return from the HAL IOMMU setup and the controller's low-level initializer.
The stock driver receives `NOT READY 04/02` from `TEST UNIT READY` on UFS
device logical unit `0xD0` before it reaches its existing ACTIVE command.
An OPD2404 firmware candidate calls the original ACTIVE function when this
exact response occurs. On this tablet, ACTIVE, the subsequent `TEST UNIT
READY` and the first stock device descriptor query returned success. A boot
that continued past the readiness check hit an external abort while the stock
charger initialization read SPMI write-channel status. The UFS board profile
defers the pre-OS charger and USB role services. The early block publication
checkpoint read and verified the original UFS LUN 0 GPT header and entries.
The later ReadyToBoot checkpoint reported a valid 3000 × 2120 BGRX GOP mode
in the board's reserved splash region. Later checkpoints confirmed DarwinBoot
handoff, the runtime page size and startup messages from all eight CPUs.
[Device record](evidence/firmware-probe-device.json), [GOP observation](evidence/direct-ufs-gop-device.json).

The regular OPD2404 UFS desktop carrier now starts the tablet's signed
`FULL_ADSP` through the stock PIL service after mounting the firmware FAT.
This handoff brings up the OnePlus PM8550 battery and USB service in macOS.
The board driver publishes an `IOPMPowerSource` and samples USB input and
signed battery current separately. On the connected computer port the desktop
received about 2.2 W and the battery charge counter fell during animation.
`--charger-adsp` selects this handoff explicitly in
`scripts/build_pad_firmware_probe.py`. For a daily payload,
`scripts/stage_pad_charger.py --resident OUTPUT` retains the everyday desktop
and its signed add-on. The new carrier and matching kernel are used together.
The boot trace stores power readings on the tablet while its USB port is
connected to a wall charger. After reconnecting the computer, the trace
reader reports each observed supply separately under
`charging.desktop_intervals`, including the input power range, signed cell
current and change in the charge counter. These measurements also work while
the logged-in session is locked.
[OPD2404 charging measurements](evidence/charger-opd2404.json).

`scripts/inspect_pad_ufs_userdata.py` reads the bound Android mapper, checks
both F2FS superblocks and reports the shrink size in the stock tool's logical
sectors. The captured 4096-byte sector size yields a target of 93,802,516
sectors. Both superblocks were read and agree. The existing filesystem spans
the original larger extent. The read-only inspection also reports the section
layout, checkpoint mount option and kernel resize symbols used to qualify the
project's online shrink path. The board used the stock kernel with the pinned
OrangeFox R12.0 recovery, which decrypted F2FS and exposed the resize ioctl.
The project helper accepted only a difference in the older recovery fsck's
explicit four-byte version timestamp. The resized filesystem occupies
93,802,255 blocks. After normally unmounting the remaining OrangeFox `/sdcard`
bind, the recovery wrote and read back both GPT copies. A fresh recovery boot
then verified F2FS and all three new partition ranges. `scripts/install_pad_ufs.py`
streams images into these partitions. All three images passed their SHA-256
readbacks. The original `recovery_a` was restored and checked against the stock
hash, and Android booted with the resized encrypted `/data` mounted read-write.
[Storage plan](evidence/ufs-100g-plan.json), [installation record](out/ufs-100g/install.json).

The installed ESP loaded the UniXNU configuration and reached DarwinBoot at
EL1. DarwinBoot rejected the original fileset because LLVM's Mach-O writer
omitted the kernel PAC ABI marker from the `com.apple.kernel` member. The
board prelinker now emits the marker from the pinned collection after it checks
the kernel compile options. The rebuilt fileset differs by one header byte and
passes the original DarwinBoot parser. `--update-boot` updated only the ESP,
which passed SHA-256 readback. A guarded entry checkpoint executed on the
tablet and reset it to Android. The running firmware placed both kernel bases
at matching offsets within a 32 MiB block.
[Bootstrap alignment audit](evidence/direct-ufs-bootstrap-l2.json),
[entry checkpoint](out/first-device-boot/ufs-watchdog-protected-kernel-entry/result.json).

The linked kernel revealed that the C compiler received the 16 KiB board
selector while the assembler still built 4 KiB entry tables. The board patch
now passes the selector to both. Direct UFS packaging verifies TG0, TG1 and the
32 MiB mapping instructions in the linked entry code. The protected
`--ufs-page-check` firmware requests the XNU runtime reset only after the
live translation and VM page checks agree. The board checkpoint at the
return from `arm_vm_init` verified live TG0=2, TG1=1 and SCTLR_EL1.M=1 plus
`page_shift=14` and `page_size=16384`. The tablet returned to Android via
the checkpoint's PSCI reset. [Runtime page evidence](evidence/direct-ufs-bootstrap-l2.json).
[Loader log](out/first-device-boot/installed-ufs-loader/opd2404-uefi.log),
[fileset correction](evidence/direct-ufs-kernel-abi.json),
[current ESP build](evidence/direct-ufs-payload-build.json).

The isolated UniXNU checkout carries the recovery integration in
`patches/host/opd2404-dual-sys.patch`. Apply that patch when reproducing the
OPD2404 recovery bundle from a clean pinned checkout. Compile the project's
`scripts/dual_sys/f2fs-shrink.c` for AArch64 with `-static` and
`-DF2FS_ALLOW_FSCK_VERSION_TIMESTAMP` into `out/ufs-100g/recovery/f2fs-shrink`
for the pinned OrangeFox image.
After USB disconnected during the first bootloader transition, switching to a
known working cable restored Fastboot on host port `1-4`. The device reported
`e04f9d16`, product `pineapple` and an unlocked bootloader. Fastboot accepted
the temporary firmware-only image. It produced a black screen and the tablet
entered Qualcomm crash-dump mode. The bound Sahara reset brought Android back.
The diagnostic build adds a 90-second DXE reset deadline and a GOP report.
The first firmware-only and menu attempts reached crash-dump mode at about
25 seconds. PSCI reset checkpoints verified BootShim relocation, SEC memory
setup, firmware volume decompression and DXE driver dispatch. The firmware
import now keeps `ScmDxeCompat` and `TzDxeLA` in separate binary files.
With the updated register map, the tablet reached the `PmicDxeLa` selection.
Images with markers before Disk I/O or later returned to Android about eight
seconds later, consistent with the diagnostic exception handler running during
or immediately after PMIC driver startup. The desktop and runtime page size
remain unverified.
The firmware memory map now includes the stock UFS PHY, host, ICE, MCQ and
GCC windows as device memory. Rebuilt firmware, XNU entry and storage images
are listed in the device record.
See [firmware bring-up evidence](evidence/firmware-probe-device.json).
See [native build evidence](evidence/linux-arm64e-native-build.json),
[firmware evidence](evidence/firmware-build.json) and [porting record](porting.toml).
Implementation is limited to board adaptation and existing project facilities,
with no out-of-project userspace changes. The independent upstream checkout is
`sources/UniXNU`; its initial revision is recorded in
`evidence/porting-baseline.json`. The installed Linux tools are under
`/opt/unixnu-linux`; this port uses its own compiler under
`.cache/pad-toolchain`. Reproduction is described in [toolchain/README.md](toolchain/README.md).

The original OS, SystemOS and App images match the profile's plaintext
SHA-256 pins. Their root policies have signature and block verification.
The direct UFS build links the board's writable Data provider and preserves
the project's existing APFS Data and cryptex mount configuration. BSD inode
flag preservation and Apple APFS mounting remain unqualified. The full
desktop still needs qualified display/input and graphics operation, and hardware
boot/mount observations. The matching guarded macOS PMGR provider and GOP code
are linked into the direct UFS kernel and selected in the payload configuration.
XNU console registration and presentation remain unverified.
`scripts/build_pad_entry.py` builds a separate first-entry image
without root images or Data. It is only for the kernel-entry checkpoint.
With `--page-reset`, that recipe writes a separate auto-entry image. XNU
requests PSCI reset after eight seconds when the live TCR, MMU and VM page
values match 16 KiB. A boot-time reset provides a headless checkpoint. The
printed runtime values remain the primary page-size record.
Historical `--ramdisk-only` diagnostics built a board firmware variant with the stock splash, shared
Disk I/O and FAT drivers, and UniXNU's RAM-disk loader. It omits vendor peripheral
initialization. The firmware exception reset uses a two-second delay in this
variant. It is separate from the eight-second XNU page checkpoint.
The OPD2404 initrd driver checks for the packed FAT within the ABL-provided
initrd interval and passes its validated bounds to the shared driver. The
prefix limit comes from this tablet's `vendor_boot_a` header. Its source and
hash are in [stock boot inputs](evidence/stock-boot-inputs.json).
The RAM disk variant maps the captured 8 GiB high bank and connects its
controllers at BDS. Its v3 boot image reached ReadyToBoot and exposed a FAT
filesystem in the timed on-device report. The otherwise-identical v4 image
exposed a block device without the FAT filesystem. See the [firmware bring-up
evidence](evidence/firmware-probe-device.json).
`--report-firmware` reports the Block I/O, FAT, GOP and ReadyToBoot state at the
diagnostic deadline. The `initrd`, `bds` and `storage` modes report the FDT
handoff, required architecture protocols, and first-sector/FAT path respectively.
These diagnostics use timed PSCI reset and stop at ExitBootServices if reached.

Historical Linux input preparation for the image-window layout:

```sh
python3 toolchain/prepare_image_tools.py
python3 scripts/prepare_pad_images.py OS SystemOS App
python3 scripts/make_pad_root_policies.py
python3 scripts/prepare_pad_display_reference.py
python3 scripts/prepare_pad_touch_inputs.py
python3 scripts/make_pad_data_linux.py --raw-apfs --gib 82 out/ufs-100g/unixnu-data.apfs
python3 toolchain/prepare_macos_boot_tools.py
python3 scripts/build_pad_userdata.py
export UNIXNU_TOOLCHAIN="$PWD/.cache/pad-toolchain"
export UNIXNU_DEVICE="$PWD"
export UNIXNU_UEFI="$PWD/sources/uefi-caihong"
python3 scripts/build_pad_storage_kernel.py --direct-ufs --gop-display
python3 scripts/build_pad_storage_runtime.py --direct-ufs
python3 scripts/build_pad_storage_payload.py --direct-ufs
python3 scripts/build_pad_firmware_probe.py --ufs-boot --ufs-ready-fix --ufs-read-check \
  --ufs-fat-check --handoff-watchdog boot --keep-firmware-display \
  --output out/ufs-100g/diagnostics/caihong-macos-panel-watched/boot.img
```

The Data command refuses an existing installation seed. Keep that seed and its
UUID for subsequent builds. The original root images remain read-only and
unchanged. Desktop provisioning is an explicit `--desktop-data-source`
operation using the existing UniXNU local account and setup policy.
Touch preparation requires the unchanged `sources/ShengNovatekTouch` checkout
at `3b44b1b7603eaadae942ea44ddc51bdcc48ad060`. It extracts this tablet's
249856-byte embedded firmware, compares the live and selected stock trees,
and parses the file with the existing project protocol. Its board pin and
coordinate inputs are recorded in [touch inputs](evidence/touch-inputs.json).
This preparation does not enable touch: the stock report format, sensor
calibration, SM8650 resource ownership and macOS HID path still need adaptation.
The Linux runtime builder compiles the existing project boot utility unchanged,
signs its real arm64e executable with 16 KiB code pages, verifies all signature
slots, then uses the existing addon and owner trust formats. The host's no-op
kernel `codesign` shim is never used for that executable.

`unixnu-root.img` contains the three unchanged root windows and their verified
block tables. The 16.39 GiB image fits the planned 17 GiB root partition.
The UFS FAT and 82 GiB APFS Data files are in `out/ufs-100g` with the root
image and firmware carrier. Desktop activation still requires runtime display
qualification.

The original macOS PMGR nub is bound to a genuine typed provider with all 544
original authentication schemas preserved. Its unsupported AON accessors retain
their original code; other power operations stop explicitly. The display code
uses the 483-slot macOS ABI, with the four abstract slots qualified against the
same-release original concrete display class. The tablet is not declared to be
a VM. DarwinBoot sources framebuffer memory and stride from the firmware GOP mode.

Follow [Porting steps](https://unixnu.com/zh/porting/steps),
[macOS configuration](https://unixnu.com/zh/porting/macos),
[arm64e requirements](https://unixnu.com/zh/porting/arm64e),
[SoC support](https://unixnu.com/zh/porting/soc-support),
[device repositories](https://unixnu.com/zh/porting/device-repository), and
[porting records](https://unixnu.com/zh/porting/records).

The selected upstream arm64e profile currently declares 4096-byte pages and
uses the BCM2837 build with native-4K patches. A real 16 KiB adaptation must
verify the compiled machine configuration, selected patches, `ARM_PGSHIFT`,
`TCR_EL1` TG0/TG1 and runtime page sizes. CPU support alone does not validate
that adaptation.

## Current direct device access

The user explicitly requested direct device access. Magisk 31.1 grants root
to Shell/com.android.shell (UID 2000). Use only the bound serial:

```sh
adb -s e04f9d16 shell -T "su -c id"
```

The original FDT, memory map and partition reads are under
`out/root-diagnosis/`; their hashes and the successful root identity are in
`evidence/root-access.json`. `evidence/hardware.json` records the stock RAM
banks, reservations, MPIDRs, timer and converted partition geometry. Device
writes, flashing and reboot were not part of the original read-only grant.
The user's later full task authorization covers required bring-up operations;
the device binding, board scope and request to stop test suites still apply.

Use `scripts/build_pad_firmware_probe.py --header-version 3` in the firmware
build environment to produce the separate diagnostic image with the reset
menu. `scripts/pad_sahara_recover.py` uses PyUSB and requires the observed USB
route with this tablet's serial in a `05c6:900e` product descriptor. By default
it sends Sahara reset after identifying the crash-mode greeting. With
`--crash-uefi-log`, the direct-access runner requests the single 64 KiB
UEFI log region advertised by the tablet before recovery.
The stage-specific images from `scripts/build_pad_sec_probe.py` issue PSCI
`SYSTEM_RESET` at the selected firmware checkpoint. The direct-access
`scripts/run_pad_firmware_probe.py` records USB transitions and confirms a
new Android boot ID, including Sahara recovery when a crash occurs.
If observation times out, pass `--resume-from` with that run's `result.json`,
the same firmware image and a new output directory. The resumed observer can
recover the same tablet on a different USB route without starting a new boot.
Add `--hardware-watchdog` to an early checkpoint build for a 28-second Gunyah
bark and 32-second bite. The `--handoff-watchdog boot` and
`--ufs-page-check --handoff-watchdog protect` build paths now arm the watchdog
in the board DXE driver before UFS initialization, refresh it at ReadyToBoot
and at handoff, and leave it active after ExitBootServices. The tablet's `boot` run verified the
early arm and subsequent recovery. After watchdog expiration, the connected
host runner automatically sends the serial-bound Sahara reset and verifies
Android returns. The runner checks PyUSB and libusb before it reboots the tablet.
The host's udev rule and `unixnupad-watchdog-recovery@.service` also recover
the tablet if a probe runner exits. When the bound serial appears in crash
mode, systemd waits 26 seconds for the probe to collect its log. If the device
is still in crash mode, the service sends Sahara RESET and records the response
in `/var/log/unixnupad-watchdog/`. It runs independently of the Codex session.
[Device receipts](evidence/ufs-gunyah-watchdog.json).

For a regular macOS boot with the built-in panel, build the board's UFS
carrier with `--handoff-watchdog boot --keep-firmware-display`. Before
ClockDxe starts, the board requests the stock FDT's boot corner (0x180) on
both display supplies, `/vcs/vdd_mxa` and `/vcs/vdd_mm`. It retains the
three clock references acquired during camera CESTA initialization. The
four hardware mixers and both DSI interfaces followed two different
3000×2120 framebuffer patterns at handoff. A clock-only handoff had
continued counting frames while both interfaces sent the underflow color.
The board's Apple device tree sets `/defaults/sleep-disabled` because the
OPD2404 kernel has no system suspend/resume implementation. XNU reads this
property when system boot completes.
The optional `--display-handoff-report` reads live display registers for
diagnosis. A read of the MDP version stalled one boot before XNU.
[Display handoff evidence](evidence/opd2404-stay-in-macos.json).

The direct UFS payload option `--boot-trace` reserves the last 1 MiB of
the Boot partition for bounded XNU message samples. The diagnostic kernel
checks the live GPT, FAT extent and image token before opening the window.
It records live TCR_EL1 and ArmCpu timer and IPI counters with the kernel messages. If panic
diagnostics run after the window opens and the controller has a spare command
slot, the last sector holds the formatted panic message. The option
`--graphics-console-trace` uses the same trace with `vc-text` off. Use
`--graphics-console` with a named direct UFS checkpoint for the same console mode.
`--ufs-poll` selects polled UFS completions for isolating interrupt delivery.
On OPD2404, those runtime polls use a short, preemptible pause to avoid
queuing an XNU timer wait on every poll.
The direct UFS payload defaults to all eight captured cores and the verified
SPI IPI route. `--single-cpu` selects the primary CPU for recovery.
`--desktop-window` enables bounded watchdog refreshes for 90 seconds
after the trace starts. A separate worker refreshes the watchdog while the
trace writer waits on UFS or the display workloop. An explicit duration, such as `--desktop-window 180`,
lets the compositor run longer while preserving watchdog recovery. Use it
with the Gunyah-watchdog firmware carrier to observe later WindowServer
activity and GOP frame counters. Use `--stay-in-macos` with
`--graphics-console-trace` to keep the hardware watchdog serviced after
WindowServer, loginwindow, Finder and Dock are present and a new frame is
captured. This mode uses a 120-second startup window by default. The profile also
starts the board's carrier-down TimeSync interface and samples the waiting
display and clock processes while the GOP copy count is zero. The resident
OPD2404 profile traces disabled preemption intervals over 25 ms and panics on
interrupt masking over 35.5 ms before and after BSD initialization. Its final trace sector
for status samples is refreshed every 30 seconds while the desktop watchdog is
active. The earlier framebuffer captures keep their original timestamps.
The resident profile reads the built-in power key on PMIC bus 0 and requests
display activity from IOKit after a debounced press. Use `--power-button-wake`
to select the same input during a bounded boot. The trace records the
number of reads, bus errors, presses and wake requests.
[Physical input evidence](evidence/opd2404-power-button.json).
`--observe-a750-clocks` adds a read-only startup sample of the GPU-related
GCC branches. It reads GPUCC only after the configuration AHB gate is enabled.
`--a750-native-bo` records actual fenced GPU buffer use after ZAP loads.
`--a750-client-vm` selects the per-process GPU VM in both the storage kernel
and payload. `--a750-graphics` selects that VM and the native accelerator.
Its payload takes the matching Linux build record through `--a750-metal-runtime`.
With a desktop window, `--scanout-capture` records the most recent physical
GOP image in `scanout.ppm`. It also saves a populated frame with Finder, Dock and WindowServer running in
`desktop_scanout.ppm`. A later sample with at least twice as many lit pixels
replaces the earlier one. Both
captures carry the boot token and compositor frame number. An idle or locked
session can send a blank frame later.
The optional `--touch-transport` flag selects the QUP1 S4 clock and
controller readout. XNU saw the stock SPI firmware and the hardware
FIFO-disable bit. The stock driver selects the GPI DMA path in this state.
[Touch controller readback](evidence/opd2404-touch-transport.json).

After Android returns, `scripts/read_pad_boot_trace.py --output DIR` reads
the samples from that same installed image. Pass `--checkpoint
graphics-console-trace` when reading the graphics-console image. Use
`--manifest` with the saved payload build record if another image has since
been built.

`--exception-reset` adds an eight-second PSCI reset fallback for otherwise
unhandled DXE CPU exceptions. The fallback is diagnostic and its operation
on the tablet is pending.

`scripts/build_pad_firmware_probe.py --usb-log` builds a separate fixed-time
DXE log export image using the stock USB device protocol and the UniXNU
Advanced Logger. The direct-access runner saves `firmware-usb.log` and its
hash after matching the physical USB port, diagnostic product and tablet
serial from the boot manifest. The shared [private development USB ID](https://pid.codes/1209/0001/)
is reserved for this diagnostic image. The firmware requests PSCI reset
after the transfer or timeout. Live USB export awaits the tablet.

## Previous device lease workflow

The following service workflow is retained for reference; the current user
instruction supersedes it.


Copied from `/root/UniXNU-xigua/scripts/xigua_device_lease.py`, its battery
module and its Codex App Server bridge. The original xigua files are unchanged.
The tablet workspace has no kernel or boot runner yet; its initial registered
runner supports USB identity discovery and serial-bound ADB/fastboot commands.

| Resource | Tablet value |
| --- | --- |
| Observed tablet | OnePlus OPD2404 / OP5D77L1 / SM8650 |
| Bound ADB serial | `e04f9d16` |
| Fastboot serial | `e04f9d16` |
| Device configuration | `/root/unixnuPad/device.json` |
| Physical device lock | `/root/unixnuPad/private/device-session.lock` |
| Inherited descriptor | `UNIXNUPAD_DEVICE_LOCK_FD` |
| Queue | `$XDG_RUNTIME_DIR/unixnupad-device-lease/` |
| Transient services | `unixnupad-device-lease-<request UUID>.service` |
| Reserved future CDC serial | `UNIXNUPADDBG001` |

`adb_serial` and `fastboot_serial` are populated only when observed in that
transport. Initial discovery excludes xigua (`ea5d37f8`, `XIGUADBG001`), accepts
one local USB candidate, and refuses ambiguous selection. Once bound, it
refuses to select another device. The reserved CDC serial is a configuration
for future tablet firmware; this setup does not change a device USB descriptor.

The initial read-only discovery completed under lease
`87ac6b54-e3ce-4b4e-ac3d-1b5e29193799`. The tablet reported its ADB serial as
`ro.boot.serialno` as well; its battery was 94%. The identity summary is in
`evidence/device-identity.json`; the original capture is in
`out/identify-01/identity.json`.

Run these from the Codex chat on this host:

```sh
cd /root/unixnuPad
python3 scripts/pad_device_lease.py request device -- identify --output /root/unixnuPad/out/identify-01
```

End the turn after submission. Run the exact `claim` command in the service's
wake message. Inspect the request using its UUID:

```sh
python3 /root/unixnuPad/scripts/pad_device_lease.py status REQUEST_UUID
```

The request directory contains `runner.log`. `cancel REQUEST_UUID` withdraws
a request before it is claimed. Submit commands through the same service:

```sh
python3 scripts/pad_device_lease.py request device -- adb shell getprop ro.product.model
# Only after the fastboot serial has been observed and bound:
python3 scripts/pad_device_lease.py request device -- fastboot getvar product
```

Each command selects the configured transport serial explicitly. Discovery
does not reboot the tablet to identify its fastboot serial. Add a board-specific
runner to `RUNNERS` when that device's boot/recovery procedure is ready, and
keep the inherited lock descriptor through its complete recovery/readback.

Collect initial board inputs through the registered read-only survey runner:

```sh
python3 scripts/pad_device_lease.py request survey -- --output /root/unixnuPad/out/porting-survey-01
```

End the turn and claim only when the service wakes this chat, as above. The
runner checks OPD2404 / SM8650 identity, selects the bound ADB serial on every
command and inherits the lease descriptor. It records device tree access,
CPU identification registers, Android page size, kernel configuration, memory,
display, input and partition information. Permission failures are recorded as
missing inputs; this runner does not request root or change the device.

The user has authorized a follow-up read-only root capture of the fixed inputs
listed in `scripts/pad_porting_survey.py` (`ROOT_READS`). Submit it through the
same lease workflow with `--root-read-only` and a new output directory:

```sh
python3 scripts/pad_device_lease.py request survey -- --output /root/unixnuPad/out/porting-survey-02 --root-read-only
```

Inspect `result` and `reason` in each query record. A zero ADB exit code can
still mean the FDT was denied or that a directory pull returned no files.

Battery policy matches the source: suspend below 15%, resume submissions after
a fresh Android reading reaches 80%. Checks run under the tablet lock before
the grant, after claim, and after runner exit. Before identity is bound, no
battery command is issued. The optional 15-second monitor timer is supplied
in `systemd/`; it only samples when the tablet lock is free.

After identity discovery, enable the installed user timer with
`systemctl --user enable --now unixnupad-lease-battery.timer`.

Dependencies: Python 3, adb, fastboot, `systemd --user`, Node.js with `ws`, and
the local Codex App Server control socket. Queue records are scoped to the
current login runtime. Device identity and lock paths persist across reboots.

Host validation (no hardware access):

```sh
python3 -m unittest discover -s tests -v
node --check scripts/pad_codex_lease.cjs
```
