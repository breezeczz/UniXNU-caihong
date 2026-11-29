#!/usr/bin/python3
"""Offer a temporary LE peripheral on the local host for one OPD2404 desktop capture."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import signal
import subprocess
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

ROOT = Path(__file__).resolve().parents[1]
ADV = "org.bluez.LEAdvertisement1"
PROPS = "org.freedesktop.DBus.Properties"
DEVICE = "org.bluez.Device1"
PATH = "/org/unixnu/caihong/advertisement"


class Advertisement(dbus.service.Object):
    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        if interface != ADV:
            raise dbus.exceptions.DBusException("Unknown interface", name="org.freedesktop.DBus.Error.InvalidArgs")
        return {"Type": dbus.String("peripheral")}

    @dbus.service.method(ADV)
    def Release(self):
        pass


def observe(folder, resident_adapter=None):
    build = json.loads((folder / "payload-build.json").read_bytes())
    profile = build["charger_profile"]
    boot_uuid = None
    if resident_adapter is None:
        if profile["resident"]:
            raise ValueError("A resident capture requires its local Bluetooth adapter")
        adapter = profile["temporary_host_bluetooth_adapter"]
    else:
        if not profile["resident"]:
            raise ValueError("Expected a resident desktop")
        adapter = resident_adapter
        boot_uuid = json.loads((folder / "live-gpu-counters.json").read_bytes())["state"]["boot_uuid"]
        current = subprocess.check_output(["ssh", "-F", str(ROOT / "private/opd2404-ssh.conf"),
                                           "-o", "BatchMode=yes", "caihong",
                                           "sysctl -n kern.bootsessionuuid"], text=True, timeout=8)
        if current.strip() != boot_uuid:
            raise ValueError("The tablet started a different desktop")
    if not re.fullmatch(r"hci[0-9]+", adapter):
        raise ValueError("Expected a named local Bluetooth adapter")
    address = (ROOT / "private/opd2404-bluetooth-address.bin").read_bytes()
    board = json.loads((ROOT / "evidence/opd2404-bluetooth-inputs.json").read_bytes())
    if len(address) != 6 or hashlib.sha256(address).hexdigest() != board["android"]["public_address"]["sha256"]:
        raise ValueError("The tablet identity differs from its bound capture")
    base = "/org/bluez/" + adapter
    target = base + "/dev_" + address.hex("_").upper()
    record = dict(token=build["boot_trace"]["token"], adapter=adapter, registered=False,
                  connected=False, disconnected=False, events=[])
    if boot_uuid:
        record["boot_uuid"] = boot_uuid
    result = folder / "host-bluetooth.json"

    def save():
        temp = result.with_suffix(".tmp")
        temp.write_text(json.dumps(record, indent=2) + "\n")
        temp.replace(result)

    DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    loop = GLib.MainLoop()
    ad = Advertisement(bus, PATH)
    manager = dbus.Interface(bus.get_object("org.bluez", base), "org.bluez.LEAdvertisingManager1")
    if result.exists():
        raise FileExistsError(result)
    start = time.monotonic()

    def changed(interface, values, invalidated, path=None):
        if path != target or interface != DEVICE or "Connected" not in values:
            return
        connected = bool(values["Connected"])
        if not connected and not record["connected"]:
            return
        record["events"].append(dict(connected=connected, elapsed_s=round(time.monotonic()-start, 3)))
        record["connected" if connected else "disconnected"] = True
        save()
        if not connected:
            loop.quit()

    def added(path, interfaces):
        if DEVICE in interfaces:
            changed(DEVICE, interfaces[DEVICE], [], path=path)

    bus.add_signal_receiver(changed, "PropertiesChanged", PROPS, bus_name="org.bluez", path_keyword="path")
    bus.add_signal_receiver(added, "InterfacesAdded", "org.freedesktop.DBus.ObjectManager", bus_name="org.bluez")

    def registered():
        record["registered"] = True
        save()
        print("Local LE peripheral is advertising", flush=True)

    def failed(error):
        record["error"] = error.get_dbus_name()
        save()
        loop.quit()

    manager.RegisterAdvertisement(dbus.ObjectPath(PATH), dbus.Dictionary(signature="sv"),
                                  reply_handler=registered, error_handler=failed)
    signal.signal(signal.SIGTERM, lambda *_: loop.quit())
    GLib.timeout_add_seconds(420, lambda: loop.quit())
    try:
        loop.run()
    finally:
        if record["registered"]:
            manager.UnregisterAdvertisement(dbus.ObjectPath(PATH))
        ad.remove_from_connection()
        record["finished"] = True
        save()
    return record["connected"] and record["disconnected"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--resident-adapter", help="Offer this host adapter to the running resident desktop")
    args = parser.parse_args()
    raise SystemExit(0 if observe(args.folder, args.resident_adapter) else 1)
