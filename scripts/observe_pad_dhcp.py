#!/usr/bin/env python3
"""Record DHCP lifecycle for the bound tablet during the connected desktop trial and its resident boot."""
from contextlib import ExitStack
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / 'out/first-device-boot/opd2404-wifi-display-performance'
CONTROL = BASE / 'wifi-connected-window'
sys.path.insert(0, str(BASE / 'gpu-fence-corewlan-join'))
import local_ap as ap

SERIAL = 'e04f9d16'


def read(path):
    return json.loads(path.read_bytes())


def adb_present():
    state = subprocess.run(['adb', '-s', SERIAL, 'get-state'], timeout=4, capture_output=True)
    return state.stdout.strip() == b'device'


def receipt_matches(folder, receipt):
    record = read(receipt)
    return (record['serial'] == SERIAL and record['target'] == '/dev/block/sda15' and record['readback_verified']
            and record['sha256'] == read(folder / 'payload-build.json')['payload']['payload_sha256'])


def parse(data, mac):
    if len(data) < 42 or data[12:14] != b'\x08\x00' or data[23] != 17:
        return
    ip = data[14:]
    header = (ip[0] & 15) * 4
    if header < 20 or len(ip) < header + 8:
        return
    udp = ip[header:]
    src, dst, size, _ = struct.unpack_from('>HHHH', udp)
    if (src, dst) not in {(67, 68), (68, 67)} or not 248 <= size <= len(udp):
        return
    body = udp[8:size]
    if body[1:3] != bytes([1, 6]) or body[28:34] != mac or body[236:240] != b'\x63\x82\x53\x63':
        return
    options = {}
    i = 240
    while i < len(body):
        tag = body[i]
        i += 1
        if tag == 255:
            break
        if tag == 0:
            continue
        if i == len(body) or i + 1 + body[i] > len(body):
            return
        length = body[i]
        options[tag] = body[i+1:i+1+length]
        i += 1 + length
    kind = {1:'discover', 2:'offer', 3:'request', 4:'decline', 5:'ack', 6:'nak', 7:'release', 8:'inform'}.get(
        int.from_bytes(options.get(53, b''), 'big'))
    if kind:
        fields = dict(type=kind, client_already_has_address=any(body[12:16]), broadcast=ip[16:20] == b'\xff'*4)
        for tag, key in ((51, 'lease_s'), (58, 'renew_s'), (59, 'rebind_s')):
            if len(options.get(tag, b'')) == 4:
                fields[key] = int.from_bytes(options[tag], 'big')
        return body[4:8], fields


def summarize_lease(data):
    requests = {}
    initial = None
    renewed = None
    attempts = []
    renewal_naks = []
    for message in data.get('messages', []):
        exchange = message['exchange']
        if message['type'] == 'request':
            requests[exchange] = message
            if message['client_already_has_address']:
                attempts.append(dict(exchange=exchange, seconds=message['seconds'], broadcast=message['broadcast']))
        elif message['type'] == 'nak':
            request = requests.pop(exchange, None)
            if request and request['client_already_has_address']:
                renewal_naks.append(dict(exchange=exchange, seconds=message['seconds']))
        elif message['type'] == 'ack' and message.get('lease_s', 0) > 0:
            request = requests.pop(exchange, None)
            if request is None:
                continue
            if not request['client_already_has_address'] and initial is None:
                initial = message
            elif request['client_already_has_address'] and renewed is None:
                renewed = dict(exchange=exchange, request_s=request['seconds'], ack_s=message['seconds'],
                               broadcast_request=request['broadcast'], lease_s=message['lease_s'])
    expiry = initial['seconds'] + initial['lease_s'] if initial else None
    samples = data.get('samples', [])
    after = [s for s in samples if expiry is not None and s['seconds'] > expiry]
    return dict(initial_ack_s=initial['seconds'] if initial else None, original_expiry_s=expiry,
                server_t1_s=initial.get('renew_s') if initial else None,
                server_t2_s=initial.get('rebind_s') if initial else None,
                in_place_requests=attempts, in_place_naks=renewal_naks,
                in_place_request_ack=renewed, sampled_after_expiry=bool(after),
                authorized_echo_after_expiry=any(s.get('authorized') and s.get('echo') for s in after) if after else None)


def observe(folder, receipt, output, poller, profile, resident):
    mac = ap.radio_address(folder)
    hw = bytes.fromhex(mac.replace(':', ''))
    if output.exists() or not receipt_matches(folder, receipt):
        raise ValueError('Existing observation or incorrect tablet image')
    data = dict(serial=SERIAL, boot_sha256=read(receipt)['sha256'], resident=resident, started_utc=datetime.now(timezone.utc).isoformat(),
                messages=[], samples=[], capture_finished=False)
    start = time.monotonic()
    def save():
        tmp = output.with_suffix('.pending')
        tmp.write_text(json.dumps(data, indent=2)+'\n')
        tmp.replace(output)
    with ExitStack() as stack:
        if resident:
            ap.start_ap(stack, profile)
            ap.start_dhcp(stack, mac)
        # BOOTP chaddr limits both requests and broadcast replies to the tablet on this AP.
        predicate = ('ip and udp and ((src port 67 and dst port 68) or (src port 68 and dst port 67))'
                     f' and udp[36:4] = 0x{hw[:4].hex()} and udp[40:2] = 0x{hw[4:].hex()}')
        proc = subprocess.Popen(['tcpdump', '-i', ap.IFACE, '-p', '-n', '-U', '-s', '1600', '-w', '-', predicate],
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        ids = {}
        def collect():
            stream = proc.stdout
            hdr = stream.read(24)
            endian = {b'\xd4\xc3\xb2\xa1':'<', b'\xa1\xb2\xc3\xd4':'>'}.get(hdr[:4])
            if len(hdr) != 24 or not endian or struct.unpack_from(endian+'I', hdr, 20)[0] != 1:
                data['capture_error'] = 'No Ethernet capture header'
                return
            while len(hdr := stream.read(16)) == 16:
                size = struct.unpack_from(endian+'I', hdr, 8)[0]
                if size > 1600:
                    return
                packet = stream.read(size)
                msg = parse(packet, hw)
                if msg:
                    xid, fields = msg
                    fields.update(seconds=round(time.monotonic()-start, 3), exchange=ids.setdefault(xid, len(ids)+1))
                    data['messages'].append(fields)
        monitor = threading.Thread(target=collect)
        monitor.start()
        def close():
            if proc.poll() is None:
                proc.terminate()
            try:
                proc.wait(4)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            monitor.join()
            proc.stdout.close()
        stack.callback(close)
        deadline_s = 420 if resident else 260
        while time.monotonic() - start < deadline_s and not poller.poll(0):
            if resident and adb_present():
                break
            active = subprocess.run(['nmcli','-g','GENERAL.CON-UUID','device','show',ap.IFACE],capture_output=True,text=True)
            if active.stdout.strip() != profile['uuid']:
                break
            row = subprocess.run(['iw','dev',ap.IFACE,'station','get',mac], capture_output=True,text=True).stdout
            authorized = bool(re.search(r'^\s*authorized:\s+yes\s*$', row, re.M))
            sample = dict(seconds=round(time.monotonic()-start, 3), authorized=authorized)
            if authorized:
                ping = subprocess.run(['ping','-4','-n','-q','-I',ap.IFACE,'-c','1','-W','1',ap.TABLET],capture_output=True)
                sample['echo'] = ping.returncode == 0
                for name, key in [('inactive time','idle_ms'),('rx packets','received_packets'),('tx packets','sent_packets')]:
                    m = re.search(r'^\s*'+name+r':\s*(\d+)',row,re.M)
                    if m:
                        sample[key] = int(m[1])
            data['samples'].append(sample)
            if resident:
                # A late auto-join still gets a full lease on this five-minute AP.
                # Only the first lease sets the window, so renewals cannot extend it again.
                expiry = summarize_lease(data)['original_expiry_s']
                if expiry is not None:
                    deadline_s = max(420, expiry + 30)
            save()
            if proc.poll() is not None:
                break
            poller.poll(3000)
    data.update(capture_finished=True, finished_utc=datetime.now(timezone.utc).isoformat(), lease=summarize_lease(data))
    save()
