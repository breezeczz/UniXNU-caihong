#!/usr/bin/env python3
"""Write and verify the three OPD2404 macOS images in the reviewed UFS layout."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess
import uuid

from prepare_pad_ufs_gpt import ROOT, PadRecoveryADB, identity, recovery_version, require, snapshot


def read_json(path):
    return json.loads(path.read_text())


def native_boot_digest():
    record = read_json(ROOT / 'evidence/opd2404-native-apfs.json')
    digest = record['standard_install']['boot_sha256']
    require(isinstance(digest, str) and re.fullmatch(r'[0-9a-f]{64}', digest),
            'No OPD2404 Boot image is paired with a personalized, sealed native System.')
    return digest


def verify_device(adb, folder):
    plan = read_json(folder / 'plan.json')
    saved = plan['identity']
    info = identity(adb, recovery_version)
    require(info['hardware_serial'] == adb.serial and
            all(info[key] == saved[key] for key in ('hardware_serial', 'raw', 'disk', 'sector', 'total_bytes', 'kernel')),
            'recovery device or kernel differs from the prepared plan')
    current = snapshot(adb, info)
    require(current.primary == (folder / 'gpt-primary.after').read_bytes() and
            current.backup == (folder / 'gpt-backup.after').read_bytes(), 'live GPT bodies differ from the completed split')
    layout = plan['layout']
    user = dict(index=14, name='userdata', start=layout['userdata_start'], end=layout['userdata_end'])
    partitions = [user, *layout['partitions']]
    require([(p['index'], p['name']) for p in partitions] ==
            [(14, 'userdata'), (15, 'unixnu-boot'), (16, 'unixnu-root'), (17, 'unixnu-data')],
            'unexpected OPD2404 partition layout')
    sizes = {}
    for part in partitions:
        name = part['name']
        node = f"sda{part['index']}"
        path = '/dev/block/' + node
        sysfs = '/sys/class/block/' + node
        size = (part['end'] - part['start'] + 1) * info['sector']
        require(adb.shell(f'readlink -f /dev/block/by-name/{name}') == path
                and int(adb.shell(f'cat {sysfs}/start')) * 512 == part['start'] * info['sector']
                and int(adb.shell(f'blockdev --getsize64 {path}')) == size,
                f'kernel partition view differs from GPT for {name}')
        if part['index'] != 14:
            require(not adb.shell(f'ls -1 {sysfs}/holders; grep -F "{path} " /proc/mounts || :'),
                    f'{name} is in use by recovery')
            sizes[name] = path, size
    helper = '/tmp/pad-f2fs-verify-' + uuid.uuid4().hex
    adb.push(folder / 'f2fs-shrink', helper)
    adb.shell(f'chmod 700 {helper}')
    f2fs = json.loads(adb.shell(f'{helper} probe {info["raw"]}'))
    require(f2fs['partition_bytes'] == layout['new_userdata_bytes'] and
            f2fs['blocks'] == plan['expected_blocks'] and f2fs['blocks'] <= plan['limit_blocks'],
            'mounted Android F2FS does not match the reviewed resized geometry')
    print(f"Verified both GPT copies, all partition ranges and Android F2FS ({f2fs['blocks']} blocks).", flush=True)
    return sizes, f2fs


def write_image(adb, image, target, size):
    command = (f'set -e; set -o pipefail; '
               f'[ "$(getprop ro.serialno)" = {shlex.quote(adb.serial)} ]; '
               f'[ "$(blockdev --getsize64 {target})" = {size} ]; '
               f'zstd -dc | dd of={target} bs=4M conv=notrunc,fsync')
    with subprocess.Popen(['zstd', '-1', '-T4', '-qc', str(image)], stdout=subprocess.PIPE) as encoder:
        try:
            adb.run('shell', '-T', command, stdin=encoder.stdout)
        finally:
            encoder.stdout.close()
        require(encoder.wait() == 0, f'compressing {image.name} failed')


def root_command(command):
    return 'PATH="$PATH:/debug_ramdisk" su -c ' + shlex.quote('set -e; ' + command)


def verify_boot_gpt(adb, folder):
    reviewed = read_json(folder / 'gpt-layout.json')

    for region, skip in (('primary', 0), ('backup', reviewed['backup_lba'])):
        expected = (folder / f'gpt-{region}.after').read_bytes()
        count = reviewed[f'{region}_blocks']
        command = f'dd if=/dev/block/sda bs=4096 skip={skip} count={count} status=none'
        actual = adb.run('exec-out', root_command(command), capture_output=True).stdout
        require(actual == expected, f'live {region} GPT differs from the installed layout')


def verified_boot_image(checkpoint, boot_build):
    manifest = f'direct-ufs-{checkpoint or "payload"}-build.json'
    if boot_build:
        payload = read_json(boot_build / 'payload-build.json')
        kext_fileset = read_json(boot_build / 'kernel-build.json')
        image = boot_build / 'boot.fat'
    else:
        payload = read_json(ROOT / 'evidence' / manifest)
        kext_fileset = read_json(ROOT / 'evidence/direct-ufs-kernel-build.json')
        image = Path(payload['boot'])
    recorded_checkpoint = payload.get('checkpoint', 'early-mmu' if payload.get('early_mmu_check') else None)
    require(kext_fileset['mode'] == 'direct-ufs'
            and kext_fileset['mapping_complete'] and not kext_fileset['allow_missing']
            and not kext_fileset['missing'] and not kext_fileset['stubbed']
            and kext_fileset['selected_page_size'] == 16384
            and payload['payload']['payload_kernel_sha256'] == kext_fileset['kernel_sha256'],
            'Boot requires the linked direct-UFS 16 KiB kernel')
    bootstrap = payload.get('bootstrap', {})
    require((bootstrap.get('tg0'), bootstrap.get('tg1'), bootstrap.get('l2_block_bytes')) == (2, 1, 32 << 20),
            'Boot image lacks the linked OPD2404 16 KiB bootstrap record')
    require(payload.get('base_kernel_sha256', payload['payload']['kernel_sha256']) == kext_fileset['kernel_sha256']
            and (recorded_checkpoint == checkpoint or (boot_build and checkpoint is None and recorded_checkpoint == 'graphics-console-trace'))
            and (checkpoint or payload['payload']['payload_kernel_sha256'] == kext_fileset['kernel_sha256'])
            and not payload['android_ramdisk_included'] and not payload['data_ramdisk_included'], 'invalid Boot payload')
    with image.open('rb') as source:
        digest = hashlib.file_digest(source, 'sha256').hexdigest()
    size = 1 << 30
    require(image.stat().st_size == size and digest == payload['payload']['payload_sha256'],
            'Boot image differs from its manifest')
    return image, digest, payload


def update_boot(adb, folder, checkpoint=None, boot_build=None):
    """Update the installed Boot partition from the bound Android session."""
    require(adb.run('get-state', capture_output=True, text=True).stdout.strip() == 'device'
            and adb.shell('getprop ro.product.model') == 'OPD2404'
            and adb.shell('getprop ro.serialno') == adb.serial
            and adb.shell('getprop sys.boot_completed') == '1', 'bound Android is not ready')
    artifact_dir = ROOT / 'out/ufs-100g'
    installed = read_json(artifact_dir / 'install.json')
    require(installed['complete'] and installed['serial'] == adb.serial, 'the UFS installation is incomplete')
    verify_boot_gpt(adb, folder)
    image, digest, payload = verified_boot_image(checkpoint, boot_build)
    size = 1 << 30
    target = '/dev/block/sda15'
    checks = (f'[ "$(getprop ro.serialno)" = {shlex.quote(adb.serial)} ]; '
              f'[ "$(readlink -f /dev/block/by-name/unixnu-boot)" = {target} ]; '
              f'[ "$(blockdev --getsize64 {target})" = {size} ]; '
              '[ "$(cat /sys/class/block/sda15/start)" = 361142272 ]; '
              '[ -z "$(ls /sys/class/block/sda15/holders)" ]; '
              'dev=$(cat /sys/class/block/sda15/dev); '
              '[ -z "$(awk -v dev="$dev" \'$3 == dev { print }\' /proc/self/mountinfo)" ]; ')
    print(f'Updating {target} for the verified OPD2404 Boot payload.', flush=True)
    command = root_command(checks + f'set -o pipefail; gzip -dc | dd of={target} bs=4M conv=notrunc,fsync')
    with subprocess.Popen(['gzip', '-1c', str(image)], stdout=subprocess.PIPE) as encoder:
        try:
            adb.run('shell', '-T', command, stdin=encoder.stdout)
        finally:
            encoder.stdout.close()
        require(encoder.wait() == 0, 'compressing the Boot image failed')
    actual = adb.shell(root_command(checks + f'sha256sum {target}')).split()[0]
    require(actual == digest, 'updated Boot partition readback differs from the source image')
    progress = dict(serial=adb.serial, target=target, bytes=size, readback_verified=True,
                    sha256=digest, kernel_sha256=payload['payload']['payload_kernel_sha256'], checkpoint=checkpoint)
    (artifact_dir / 'boot-update.json').write_text(json.dumps(progress, indent=2) + '\n')
    print('Updated Boot partition passed SHA-256 readback.', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('plan_directory', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--verify-only', action='store_true', help='Check recovery and the completed split without writing images')
    mode.add_argument('--update-boot', action='store_true', help='Update Boot from rooted Android and preserve Root and Data')
    parser.add_argument('--boot-build', type=Path,
                        help='Use boot.fat and its two matching desktop build records from one archived build')
    probe = parser.add_mutually_exclusive_group()
    probe.add_argument('--checkpoint', choices=('cold-entry', 'after-vm', 'after-console', 'after-timebase',
                                                'before-vm-memory', 'after-vm-pages', 'after-kmem', 'after-kmem-startups',
                                                'after-vm-fault', 'after-vm-memory', 'after-iokit', 'before-interrupts',
                                                'after-screen', 'after-trust-cache', 'after-machine-lockdown',
                                                'before-iokit-matching', 'after-iokit-matching', 'before-kperf', 'before-bsd',
                                                'after-bsd-bufferinit', 'after-bsd-pmgr', 'after-bsd-iokit-time',
                                                'after-bsd-rtc-wait', 'bsd-pmgr-panic',
                                                'after-pmgr-original-load', 'before-pmgr-nub-create', 'after-pmgr-nub-create',
                                                'before-ufs-attach', 'after-ufs-attach', 'before-ufs-source-create',
                                                'after-ufs-source-create', 'before-ufs-host-bringup', 'after-ufs-host-bringup',
                                                'before-ufs-smmu', 'after-ufs-smmu', 'ufs-smmu-panic', 'ufs-smmu-conflict',
                                                'before-ufs-nop', 'after-ufs-nop', 'after-ufs-power-query',
                                                'after-ufs-wake', 'after-ufs-tur', 'after-ufs-poll-arg',
                                                'ufs-host-guard', 'ufs-host-return',
                                                'before-ufs-data-start', 'after-mobile-graphics-load',
                                                'before-ufs-gpt-read',
                                                'after-display-metaclasses', 'before-display-simd',
                                                'before-display-console-call', 'before-display-console', 'after-display-console',
                                                'display-synchronous-fault', 'display-startup-panic', 'boot-trace',
                                                'graphics-console-trace',
                                                'panic-format', 'panic-fault', 'panic-pc',
                                                'before-display-allocation',
                                                'after-display-allocation', 'after-early-display',
                                                'display-vtable', 'after-display-class-size', 'after-display-first-metacast',
                                                'before-display-init', 'after-display-init',
                                                'before-late-display', 'after-late-display',
                                                'before-root-selection',
                                                'before-root-mount', 'after-root-mount',
                                                'platform-configure',
                                                'platform-registered', 'platform-entry',
                                                'platform-uuid-crypto-state', 'platform-match-worker',
                                                'platform-probe-candidates', 'platform-start-candidate',
                                                'platform-selected-driver', 'platform-pm-entry',
                                                'platform-power-domain-start', 'after-platform-mapper',
                                                'after-platform-ranges', 'before-platform-install',
                                                'after-platform-install', 'before-platform-notify-init',
                                                'after-platform-notify-init', 'before-platform-notify-create',
                                                'after-platform-notify-create'),
                       help='Install the selected checkpoint payload on Boot')
    probe.add_argument('--early-mmu-check', action='store_const', const='early-mmu', dest='checkpoint',
                       help='Install the MMU checkpoint payload on Boot')
    probe.add_argument('--pre-mmu-check', action='store_const', const='pre-mmu', dest='checkpoint',
                       help='Install the checkpoint immediately before enabling the MMU')
    probe.add_argument('--bootstrap-tables-check', action='store_const', const='bootstrap-tables', dest='checkpoint',
                       help='Install the checkpoint after constructing the bootstrap tables')
    probe.add_argument('--before-table-clear-check', action='store_const', const='before-table-clear', dest='checkpoint',
                       help='Install the checkpoint before the first write to the table pool')
    probe.add_argument('--kernel-entry-check', action='store_const', const='kernel-entry', dest='checkpoint',
                       help='Install the kernel entry checkpoint payload on Boot')
    args = parser.parse_args()
    if args.checkpoint and not args.update_boot:
        parser.error('The entry-checkpoint payload requires --update-boot')
    if args.boot_build and (not args.update_boot or args.checkpoint):
        parser.error('--boot-build requires --update-boot with the unmodified kernel')
    adb = PadRecoveryADB()
    if args.update_boot:
        update_boot(adb, args.plan_directory, args.checkpoint, args.boot_build)
        return
    sizes, f2fs = verify_device(adb, args.plan_directory)
    if args.verify_only:
        return

    artifact_dir = ROOT / 'out/ufs-100g'
    receipt = artifact_dir / 'install.json'
    payload = read_json(ROOT / 'evidence/direct-ufs-payload-build.json')
    kernel = read_json(ROOT / 'evidence/direct-ufs-kernel-build.json')
    root = read_json(ROOT / 'evidence/userdata-image-build.json')
    data = read_json(artifact_dir / 'unixnu-data.apfs.json')
    require(not receipt.exists(), 'an installation has already started; inspect its recorded progress')
    require(kernel['gop_display_enabled'] and kernel['selected_page_size'] == 16384 and
            payload['payload']['payload_kernel_sha256'] == kernel['kernel_sha256'] and payload['cpu_count'] == 8 and
            not payload['android_ramdisk_included'] and not payload['data_ramdisk_included'] and
            data['direct_ufs_partition'] and data['volume_uuid'] == kernel['data_volume_uuid'],
            'payload evidence differs from the selected OPD2404 macOS build')
    jobs = [('unixnu-root', Path(payload['root']), root['image_sha256']),
            ('unixnu-data', Path(payload['data']), None),
            ('unixnu-boot', Path(payload['boot']), payload['payload']['payload_sha256'])]
    progress = dict(serial=adb.serial, android_f2fs=f2fs, images={}, complete=False)

    def save():
        temporary = receipt.with_suffix('.tmp')
        temporary.write_text(json.dumps(progress, indent=2) + '\n')
        temporary.replace(receipt)

    for name, image, expected_sha256 in jobs:
        target, size = sizes[name]
        length = image.stat().st_size
        expected_size = root['image_bytes'] if name == 'unixnu-root' else size
        require(length == expected_size and length % 4096 == 0 and 0 < length <= size,
                f'{image.name} has an unexpected size')
        print(f'Hashing {image.name} ({length / (1 << 30):.2f} GiB).', flush=True)
        with image.open('rb') as source:
            digest = hashlib.file_digest(source, 'sha256').hexdigest()
        require(expected_sha256 in (None, digest), f'{image.name} does not match its recorded digest')
        image_record = dict(target=target, bytes=length, sha256=digest, readback_verified=False)
        progress['images'][name] = image_record
        save()
        print(f'Writing {image.name} to {target}.', flush=True)
        write_image(adb, image, target, size)
        print(f'Verifying the {name} readback.', flush=True)
        actual = adb.shell(f'set -o pipefail; dd if={target} bs=4M iflag=count_bytes '
                           f'count={length} status=none | sha256sum').split()[0]
        require(actual == digest, f'{name} readback differs from the source image')
        image_record['readback_verified'] = True
        save()
    progress['complete'] = True
    save()
    print('The three OPD2404 UFS images match their on-device readbacks.', flush=True)


if __name__ == '__main__':
    main()
