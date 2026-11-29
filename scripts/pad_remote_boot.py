#!/usr/bin/env python3
"""Install the OPD2404 desktop over ADB and start it with temporary USB Fastboot."""

import argparse
import hashlib
import ipaddress
import re
from pathlib import Path
import shlex
import subprocess
import sys
import uuid

from install_pad_ufs import ROOT, read_json, require, root_command, verified_boot_image, verify_boot_gpt
from prepare_pad_ufs_gpt import PadRecoveryADB
from run_pad_firmware_probe import FASTBOOT_DISCOVERY_SECONDS, USB, USB_ROUTE, usb_state

DEVICE = read_json(ROOT / 'device.json')
SERIAL = DEVICE['adb_serial']
GUID = 'adb-e04f9d16-hvxyF5'
BASE = '/data/adb/caihong-remote-boot'


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def bound_usb_route():
    adb = ['adb', '-s', SERIAL]
    require(DEVICE['fastboot_serial'] == SERIAL, 'ADB and Fastboot board bindings differ')
    identity = subprocess.check_output(adb + ['shell', 'getprop ro.product.model; getprop ro.boot.serialno; '
                                              'getprop sys.boot_completed'], text=True, timeout=8)
    require(identity.split() == [DEVICE['label'], SERIAL, '1'], 'bound Android has not completed boot')
    route = subprocess.check_output(adb + ['get-devpath'], text=True, timeout=8).strip().removeprefix('usb:')
    require(USB_ROUTE.fullmatch(route) and usb_state(USB / route).get('serial') == SERIAL,
            'the bound OPD2404 is unavailable on a USB data port')
    return route


def temporary_usb_boot(expected=None):
    record = read_json(ROOT / 'evidence/charger-opd2404.json')['installed_desktop']
    carrier = ROOT / record['firmware']
    require(sha(carrier) == record['firmware_sha256'], 'UEFI carrier differs from its board record')
    route = bound_usb_route()
    tablet = PadRecoveryADB()
    verify_boot_gpt(tablet, ROOT / 'out/ufs-100g/split/reviewed')
    if expected:
        with Path(__file__).with_suffix('.sh').open('rb') as helper:
            tablet.run('shell', '-T', bound(f'sh -s -- boot-ready {expected}'), stdin=helper)
    adb = ['adb', '-s', SERIAL]
    subprocess.run(adb + ['reboot', 'bootloader'], check=True, timeout=10)
    fastboot = ['fastboot', '-s', SERIAL]
    for key, value in [('serialno', SERIAL), ('product', 'pineapple'), ('unlocked', 'yes')]:
        reply = subprocess.check_output(fastboot + ['getvar', key], text=True, stderr=subprocess.STDOUT,
                                        timeout=FASTBOOT_DISCOVERY_SECONDS if key == 'serialno' else 10)
        require(re.search(rf'(?m)^(?:\(bootloader\)\s*)?{key}:\s*{re.escape(value)}\s*$', reply),
                f'bound Fastboot {key} differs from the board record')
    require(usb_state(USB / route).get('serial') == SERIAL, 'Fastboot USB route changed')
    result = subprocess.run(fastboot + ['boot', str(carrier)], timeout=60)
    if result.returncode and usb_state(USB / route).get('serial') == SERIAL:
        subprocess.run(fastboot + ['reboot'], check=True, timeout=10)
    result.check_returncode()


def bound(command):
    return root_command(f'[ "$(getprop ro.serialno):$(getprop ro.product.model)" = "{SERIAL}:{DEVICE["label"]}" ]; ' + command)


def connect(host, port):
    ip = ipaddress.IPv4Address(host)
    if not port:
        service = GUID + '._adb-tls-connect._tcp.local.'
        reply = subprocess.check_output(['dig', '@' + str(ip), '-p', '5353', service, 'SRV',
                                         '+short', '+noedns', '+norecurse', '+tries=2', '+time=2'], text=True)
        fields = reply.strip().split()
        require(len(fields) == 4 and fields[2].isdecimal(), 'wireless debugging service unavailable; check Android Wi-Fi or specify --port')
        port = int(fields[2])
    require(1 <= port <= 65535, 'invalid ADB port')
    adb = PadRecoveryADB()
    endpoint = f'{ip}:{port}'
    adb.run('connect', endpoint, capture_output=True, timeout=15)
    adb.serial = endpoint
    identity = adb.shell('getprop ro.serialno; getprop ro.product.model').splitlines()
    require(identity == [SERIAL, DEVICE['label']], 'wireless endpoint is not the bound tablet')
    state = adb.shell(bound('getprop persist.adb.wifi.guid; getprop service.adb.tls.port; id -u')).splitlines()
    require(state == [GUID, str(port), '0'], 'expected the paired OPD2404 TLS transport with root')
    print(f'Connected to {SERIAL} over Android wireless debugging ({endpoint}).', flush=True)
    return adb


def upload(adb, name, source):
    adb.run('shell', '-T', bound(f'umask 077; cat > {shlex.quote(name)}'), stdin=source)


def setup_wireless():
    bound_usb_route()
    adb = PadRecoveryADB()
    adb.shell('settings put global adb_wifi_enabled 1')
    require(adb.shell('settings get global adb_wifi_enabled') == '1',
            'enable Wireless debugging in Android Developer options on the tablet')
    print('Android wireless debugging requested for the current boot.')


def run_update(adb, boot_build, launch=False):
    verify_boot_gpt(adb, ROOT / 'out/ufs-100g/split/reviewed')
    payload, expected, _ = verified_boot_image(None, boot_build)
    stage_name = 'upload-' + uuid.uuid4().hex
    stage = BASE + '/' + stage_name
    helper = Path(__file__).with_suffix('.sh')
    launcher_img = ROOT / 'out/remote-boot/launcher-v2.img'
    launcher_sha = ''
    if launch:
        require(launcher_img.is_file() and launcher_img.stat().st_size == 104857600,
                f'missing 100 MiB recovery launcher image: {launcher_img}')
        launcher_sha = sha(launcher_img)
    adb.shell(bound(f'umask 077; mkdir -p {BASE}; mkdir {stage}'))
    try:
        with helper.open('rb') as src:
            upload(adb, stage + '/launcher.sh', src)
        print('Uploading the macOS Boot image over ADB.', flush=True)
        with subprocess.Popen(['gzip', '-1c', str(payload)], stdout=subprocess.PIPE) as gz:
            try:
                upload(adb, stage + '/boot.gz', gz.stdout)
            finally:
                gz.stdout.close()
            require(gz.wait() == 0, 'compressing the Boot image failed')
        if launch:
            with subprocess.Popen(['gzip', '-1c', str(launcher_img)], stdout=subprocess.PIPE) as gz:
                try:
                    adb.run('shell', '-T', bound(f'umask 077; gzip -dc > {shlex.quote(stage + "/launcher.img")}'), stdin=gz.stdout)
                finally:
                    gz.stdout.close()
                require(gz.wait() == 0, 'compressing the recovery launcher failed')
        adb.shell(bound(f'cd {stage}; echo "{sha(helper)}  launcher.sh" | sha256sum -c -'))
        verb = 'launch' if launch else 'update'
        extra = f' {launcher_sha}' if launch else ''
        adb.run('shell', bound(f'sh {stage}/launcher.sh {verb} {stage} {expected}{extra}'))
    finally:
        failure = sys.exc_info()[0] is not None
        try:
            adb.run('shell', bound(f'rm -rf {stage}'), timeout=10)
        except (subprocess.SubprocessError, OSError):
            if not failure:
                raise
    return expected, stage_name


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', help='paired Android wireless debugging IPv4 for upload or restore')
    parser.add_argument('--port', type=int, help='wireless debugging port (default: discover on the bound host)')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--boot-build', type=Path, help='install the archived build and start it over USB')
    mode.add_argument('--setup-wireless', action='store_true', help='enable Android wireless debugging for the current boot over bound USB')
    mode.add_argument('--usb-resident', '--resident', action='store_true',
                      help='start the installed desktop with temporary Fastboot boot over bound USB')
    mode.add_argument('--restore', action='store_true', help='restore stock recovery from a previously armed legacy launch')
    parser.add_argument('--update-only', action='store_true', help='install and verify --boot-build, then stay in Android')
    args = parser.parse_args()
    if args.update_only and not args.boot_build:
        parser.error('--update-only requires --boot-build')
    if args.port is not None and not args.host:
        parser.error('--port requires --host')
    if args.usb_resident:
        temporary_usb_boot()
        return
    if args.setup_wireless:
        setup_wireless()
        return
    if not args.host:
        bound_usb_route()
    adb = connect(args.host, args.port) if args.host else PadRecoveryADB()
    if args.restore:
        # Restore with the reviewed local helper. The old journal and stock image
        # stay on the device until their partition readback has succeeded.
        with Path(__file__).with_suffix('.sh').open('rb') as helper:
            adb.run('shell', '-T', bound('sh -s -- restore'), stdin=helper)
        return
    require(adb.shell('getprop sys.boot_completed') == '1', 'wait for Android to finish booting')
    wireless_launch = bool(args.host and not args.update_only)
    expected, stage_name = run_update(adb, args.boot_build, launch=wireless_launch)
    if wireless_launch:
        print('Requesting macOS from Android over Wi-Fi.', flush=True)
        adb.run('shell', bound(f'sh {BASE}/launcher.sh reboot {stage_name}'))
    elif not args.update_only:
        temporary_usb_boot(expected)


if __name__ == '__main__':
    main()
