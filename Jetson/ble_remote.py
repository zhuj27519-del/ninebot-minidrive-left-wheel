"""Nordic UART Service for the Bluefruit Connect iOS Control Pad."""
import logging
import secrets
import threading
import time
from pathlib import Path

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

import carctl

BLUEZ = "org.bluez"
PROPS = "org.freedesktop.DBus.Properties"
MANAGER = "org.freedesktop.DBus.ObjectManager"
SERVICE = BLUEZ + ".GattService1"
CHAR = BLUEZ + ".GattCharacteristic1"
ADV = BLUEZ + ".LEAdvertisement1"
ROOT = "/org/ninebot"
BASE = ROOT + "/uart"
RX = BASE + "/rx"
TX = BASE + "/tx"
AD = "/org/ninebot_ad"
ADAPTER = "/org/bluez/hci0"
OWNER_FILE = Path("/etc/ninebot-ble-owner")


def uuid(n):
    return f"6e40000{n}-b5a3-f393-e0a9-e50e24dcca9e"


def strings(values):
    return dbus.Array(values, signature="s")


class Node(dbus.service.Object):
    def __init__(self, bus, path, interface, props):
        super().__init__(bus, path)
        self.path = path
        self.interface = interface
        self.props = props

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        return self.props if interface == self.interface else {}

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass


class Advertisement(Node):
    @dbus.service.method(ADV)
    def Release(self):
        pass


class Tx(Node):
    @dbus.service.method(CHAR)
    def StartNotify(self):
        self.props["Notifying"] = dbus.Boolean(True)
        self.PropertiesChanged(CHAR, {"Notifying": self.props["Notifying"]}, [])

    @dbus.service.method(CHAR)
    def StopNotify(self):
        self.props["Notifying"] = dbus.Boolean(False)
        self.on_unsubscribe()
        self.PropertiesChanged(CHAR, {"Notifying": self.props["Notifying"]}, [])

    def report(self, message):
        if self.props["Notifying"]:
            self.PropertiesChanged(CHAR, {"Value": dbus.ByteArray((message + "\n").encode())}, [])
        return False


def status():
    with carctl.serial_port(carctl.ch340_port()) as fd:
        return carctl.query(fd, "Q", secrets.randbelow(256))


def message(result):
    if result.get("fault"):
        return f"fault {result['fault']}"
    return result["state"]


class HoldInput:
    """At most one UART keepalive per fresh phone response. Never revive an expired hold."""
    def __init__(self):
        self.lock = threading.Lock()
        self.until = time.monotonic() + 0.22
        self.pending = False

    def renew(self):
        with self.lock:
            now = time.monotonic()
            if now >= self.until:
                return False
            self.until = now + 0.22
            self.pending = True
            return True

    def take_pulse(self):
        with self.lock:
            fresh = self.pending and time.monotonic() < self.until
            self.pending = False
            return fresh

    def set(self):
        with self.lock:
            self.until = 0

    def is_set(self):
        with self.lock:
            return time.monotonic() >= self.until


class Rx(Node):
    def __init__(self, bus, tx, owner):
        flags = ["write", "write-without-response"]
        if owner:
            flags.append("encrypt-write")
        super().__init__(bus, RX, CHAR, {"UUID": uuid(2), "Service": dbus.ObjectPath(BASE),
                                        "Flags": strings(flags)})
        self.bus = bus
        self.tx = tx
        self.owner = owner
        self.active = None
        self.held = None
        self.peer = None
        self.challenge = None
        self.ready_until = 0

    def authorized(self, path):
        if not self.owner or not path:
            return False
        device = self.bus.get_object(BLUEZ, path)
        props = dbus.Interface(device, PROPS).GetAll(BLUEZ + ".Device1")
        return (props.get("Paired") and props.get("Connected")
                and str(props.get("Address")).upper() == self.owner)

    def finish(self, event, reply):
        if self.active is event:
            self.active = None
            if isinstance(event, HoldInput):
                self.release()
        return self.tx.report(reply)

    def drive(self, direction, path, continuous=False):
        if self.active or self.held:
            return
        event = HoldInput() if continuous else threading.Event()
        self.active = event
        self.held = direction
        self.peer = path

        def worker():
            try:
                result = carctl.move(carctl.ch340_port(), direction,
                                     None if continuous else 0.5, cancelled=event,
                                     hold=event if continuous else None)
                reply = message(result)
            except Exception:
                logging.exception("Drive request failed")
                reply = "drive failed"
            GLib.idle_add(self.finish, event, reply)

        threading.Thread(target=worker, daemon=True).start()

    def release(self):
        if self.active:
            self.active.set()
        self.held = None
        self.peer = None
        self.challenge = None

    def issue(self, prefix):
        self.challenge = secrets.token_hex(6).encode()
        self.tx.report(prefix + self.challenge.decode())

    def hold_packet(self, packet, path):
        if not self.authorized(path):
            self.tx.report("owner required")
            return
        if packet == b"STOP":
            self.release()
            self.tx.report(message(carctl.stop(carctl.ch340_port())))
        elif packet == b"READY" and not self.active and not self.held and self.tx.props["Notifying"]:
            state = status()
            if state["state"] != "idle":
                self.tx.report(message(state))
                return
            self.peer = path
            self.ready_until = time.monotonic() + 0.35
            self.issue("R")
        elif self.peer == path and self.challenge and packet[1:] == self.challenge:
            if packet[:1] == b"H" and not self.active and time.monotonic() < self.ready_until:
                self.drive("forward", path, continuous=True)
                self.issue("N")
            elif packet[:1] == b"K" and isinstance(self.active, HoldInput) and self.active.renew():
                self.issue("N")

    @dbus.service.method(CHAR, in_signature="aya{sv}", sender_keyword="sender")
    def WriteValue(self, value, options, sender=None):
        if sender != self.bus.get_name_owner(BLUEZ) or options.get("offset", 0):
            return
        packet = bytes(value)
        path = str(options.get("device", ""))
        try:
            if packet.strip().upper() in (b"?", b"STATUS"):
                self.tx.report(self.held if self.active and self.held else message(status()))
                return
            if packet in (b"READY", b"STOP") or (len(packet) == 13 and packet[:1] in (b"H", b"K")):
                self.hold_packet(packet, path)
                return
            if (len(packet) != 5 or packet[:2] != b"!B" or sum(packet) % 256 != 255
                    or packet[3] not in b"01"):
                return
            button, pressed = chr(packet[2]), packet[3] == ord("1")
            if button == "2" and pressed:
                self.tx.report(message(status()))
                return
            if button not in "156":
                return
            if not self.authorized(path):
                if pressed:
                    self.tx.report("owner required")
                return
            direction = {"5": "forward", "6": "reverse"}.get(button)
            if button == "1" and pressed:
                self.release()
                self.tx.report(message(carctl.stop(carctl.ch340_port())))
            elif direction and pressed:
                self.drive(direction, path)
            elif direction and self.held == direction:
                self.release()
        except Exception:
            logging.exception("Control request failed")
            self.tx.report("unavailable")


class App(dbus.service.Object):
    def __init__(self, bus, nodes):
        super().__init__(bus, ROOT)
        self.nodes = nodes

    @dbus.service.method(MANAGER, out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        return {node.path: {node.interface: node.props} for node in self.nodes}


def main():
    DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    owner = OWNER_FILE.read_text().strip().upper() if OWNER_FILE.exists() else ""
    service = Node(bus, BASE, SERVICE, {"UUID": uuid(1), "Primary": dbus.Boolean(True)})
    tx = Tx(bus, TX, CHAR, {"UUID": uuid(3), "Service": dbus.ObjectPath(BASE),
                            "Flags": strings(["notify"]), "Notifying": dbus.Boolean(False)})
    rx = Rx(bus, tx, owner)
    tx.on_unsubscribe = rx.release
    app = App(bus, [service, rx, tx])
    ad = Advertisement(bus, AD, ADV, {"Type": "peripheral", "LocalName": "Ninebot-Car",
                                      "Discoverable": dbus.Boolean(True),
                                      "ServiceUUIDs": strings([uuid(1)])})
    def device_changed(interface, changed, invalidated, path):
        if (interface == BLUEZ + ".Device1" and changed.get("Connected") == False
                and str(path) == rx.peer):
            rx.release()

    bus.add_signal_receiver(device_changed, signal_name="PropertiesChanged",
                            dbus_interface=PROPS, bus_name=BLUEZ, path_keyword="path")
    adapter = bus.get_object(BLUEZ, ADAPTER)
    loop = GLib.MainLoop()
    errors = []

    def failed(err):
        errors.append(err)
        loop.quit()

    def advertise():
        manager = dbus.Interface(adapter, BLUEZ + ".LEAdvertisingManager1")
        manager.RegisterAdvertisement(AD, {}, reply_handler=ready, error_handler=failed)

    def ready():
        print("Ninebot-Car BLE ready; owner enrolled:", bool(owner), flush=True)

    manager = dbus.Interface(adapter, BLUEZ + ".GattManager1")
    manager.RegisterApplication(ROOT, {}, reply_handler=advertise, error_handler=failed)
    loop.run()
    if errors:
        raise RuntimeError(str(errors[0]))


if __name__ == "__main__":
    main()
