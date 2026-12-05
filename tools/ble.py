#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = ["bleak>=3.1.0,<4"]
# ///
"""Talk to our speaker firmware over Bluetooth LE (plan analysis/bt/13-app-link-plan.md
D7), so the app link can be tested without the phone.

    ble.py scan [--time 5]
    ble.py pair [--addr AA:BB:CC:DD:EE:FF]
    ble.py cmd [--addr ADDR] [--wait 3] [--time-sync] [-v] "LINE" ["LINE" ...]
    ble.py shell [--addr ADDR] [-v]

Each line is the serial command text without the "@@TBX " prefix
(`PING`, `TIME 2026-11-14 18:00:00`, `ALARM SET 1 07:00 31 8 15`, `STATUS`). One
line is one write to the command characteristic. The unit answers with `@@...`
lines as notifications on the reply characteristic; pieces are joined until the
newline.

Service 9464d100-3fef-428c-ba6d-bc2a21fc4aeb, command ...d101 (write; link must
be encrypted), reply ...d102 (notify; the CCCD write must be encrypted).

Without --addr the tool uses the first device that advertises our service, or
else the first one named MyTimeBox or MyTimeBox-XXXX (TimeBox-Dev on builds before 2026-11-20; see below).
Exit code: 0 all went well, 1 a radio or reply problem (for `cmd`: some line got
no reply), 2 bad arguments.

First use (the speaker must be in pairing mode: clock key held 6 s, or
`tbx.py bt pair`):

    ble.py scan                       # find the address
    ble.py pair --addr <address>      # bond once over LE (Just Works)
    ble.py cmd PING                   # then commands work, also after a reboot

In the divoom-fw container the host's system bus is at
/run/host/run/dbus/system_bus_socket; the tool uses it when the usual socket is
missing and DBUS_SYSTEM_BUS_ADDRESS is not set.

How BlueZ behaves (5.87 on the PC, checked with btmon 2026-11-14):
  * The MTU cannot be requested by the client: BlueZ does the ATT MTU exchange
    itself when it connects (it offers up to 517). The tool reports what
    `client.mtu_size` says (23 if BlueZ did not tell).
  * `pair` pairs by enabling the reply notifications: the speaker answers
    "insufficient encryption", BlueZ raises the link's security and the kernel
    pairs (Just Works). The kernel then asks bluetoothd to confirm, and with no
    agent bluetoothd refuses ("No agent available"), so `pair` registers its own
    agent for the run: it accepts only a Just Works confirmation from the speaker
    being paired and refuses codes, PINs and service requests. bleak's own
    `pair()` is not used: it does nothing when BlueZ already marks the device as
    paired, which a classic bond (update.py --bt) does.
  * After a failed pairing BlueZ treats an untrusted device it has no bond for on
    that bearer as new: it deletes it 30 s later, a classic bond included
    (src/device.c device_bonding_complete, run when the link goes down). So every
    command marks the speaker trusted for the run: a pairing that fails (the
    speaker outside pairing mode, or the unit forgot this PC) then keeps the
    device and its classic bond.
  * A trusted device stays on BlueZ's auto-connect list (the classic audio
    profiles put it there; Device1.Disconnect takes it off only for an untrusted
    device), so BlueZ would reconnect over LE whenever the speaker advertises and
    hold its single LE link, locking the phone app out. At the end the tool
    therefore disconnects (still trusted), waits until the link is down, restores
    the trust setting and calls Disconnect once more, which ends the auto-connect.
  * `pair` makes the adapter pairable for the run (a non-pairable adapter pairs
    without bonding, so no key would be kept) and restores the setting.
  * With only a classic bond, BlueZ connects over classic first and falls back to
    LE only when that page fails, as when a phone holds the speaker's single
    classic link. If BlueZ connects over classic, the tool finds no app service
    and says so. Once the LE bond exists, BlueZ picks LE after the scan.
  * BlueZ hides the advertised app service of a device it knows from a classic
    bond, so without --addr the tool also takes a device named MyTimeBox or MyTimeBox-XXXX (or the older TimeBox-Dev names).
  * BlueZ only connects to devices it has seen in a scan, so the tool scans
    first, also when given --addr.
"""
import argparse
import asyncio
import os
import sys
import time
import warnings

SERVICE_UUID = "9464d100-3fef-428c-ba6d-bc2a21fc4aeb"
COMMAND_UUID = "9464d101-3fef-428c-ba6d-bc2a21fc4aeb"
REPLY_UUID = "9464d102-3fef-428c-ba6d-bc2a21fc4aeb"

UNIT_NAME = "MyTimeBox"  # our firmware's name; since plan 14 D3 with "-XXXX" (bt/bt_host.c bt_name)
UNIT_NAMES = (UNIT_NAME, "TimeBox-Dev")  # and the name of builds before 2026-11-20

MAX_LINE = 280  # bytes the firmware takes in one line (BT_LE_LINE; plan 24: a SETTINGS LOAD is 254)
SETTLE_S = 0.3  # after the first reply to a line, wait for more reply lines
CONNECT_S = 30.0  # connect and service discovery (a classic page first may take 5 s)
NOTIFY_S = 40.0  # enabling the notifications, a pairing included

HOST_BUS = "/run/host/run/dbus/system_bus_socket"  # the host's system bus inside distrobox
AGENT_PATH = "/local/timebox/ble_py_agent"
DEVICE_IF = "org.bluez.Device1"
ADAPTER_IF = "org.bluez.Adapter1"


# ---- pure helpers (no radio, tested by firmware/test/check_ble_tool.py) ----

class LineJoiner:
    """Joins notification pieces into reply lines (each ends with a newline)."""

    def __init__(self):
        self.buf = b""

    def feed(self, piece: bytes) -> list:
        self.buf += bytes(piece)
        lines = []
        while True:
            i = self.buf.find(b"\n")
            if i < 0:
                break
            raw, self.buf = self.buf[:i], self.buf[i + 1:]
            text = raw.decode("utf-8", "replace").rstrip("\r")
            if text:
                lines.append(text)
        return lines


def time_sync_target(now: float) -> int:
    """The whole second the TIME line should land on (as tbx.py time-sync)."""
    return int(now) + (2 if now % 1 > 0.8 else 1)


def time_sync_line(target: int) -> str:
    return "TIME " + time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(target))


def check_line(line: str) -> str:
    """Strip a stray prefix and newline; refuse empty or too long lines."""
    line = line.strip()
    if line.startswith("@@TBX "):
        line = line[6:].strip()
    if not line:
        raise ValueError("empty line")
    if len(line.encode("utf-8")) > MAX_LINE:
        raise ValueError(f"line longer than {MAX_LINE} bytes: {line[:20]}...")
    return line


def unit_match(name, uuids) -> str:
    """How a scanned device is ours: "service" (advertises it, or BlueZ lists it),
    "name" (MyTimeBox or MyTimeBox-XXXX, or the older TimeBox-Dev or TimeBox-Dev-XXXX only: BlueZ
    hides the advertised service of a device it knows from a classic bond), or "" (not ours). Not
    other Timebox names: the stock unit is never to be touched."""
    if SERVICE_UUID in [str(u).lower() for u in (uuids or [])]:
        return "service"
    for n in UNIT_NAMES:
        if name == n or (isinstance(name, str) and len(name) == len(n) + 5 and name.startswith(n + "-")
                         and all(c in "0123456789ABCDEF" for c in name[-4:])):
            return "name"
    return ""


def pick_units(found: list) -> list:
    """[(device, rssi, how)] from [(device, name, uuids, rssi)]: ours only, those
    seen by their service first, then the strongest."""
    out = []
    for dev, name, uuids, rssi in found:
        how = unit_match(name, uuids)
        if how:
            out.append((dev, rssi, how))
    out.sort(key=lambda p: (p[2] != "service", -(p[1] if p[1] is not None else -999)))
    return out


def agent_answer(method: str, device: str, want: str) -> bool:
    """The pairing agent's answer: only a Just Works confirmation (BlueZ calls
    RequestAuthorization for it) from the speaker being paired is accepted."""
    return method == "RequestAuthorization" and device == want


def system_bus_default(env: dict, exists) -> str:
    """The DBUS_SYSTEM_BUS_ADDRESS to set, or "": inside distrobox the host's bus."""
    if env.get("DBUS_SYSTEM_BUS_ADDRESS") or exists("/run/dbus/system_bus_socket"):
        return ""
    return f"unix:path={HOST_BUS}" if exists(HOST_BUS) else ""


def exc_text(e: BaseException) -> str:
    """An exception as text; the type when it has no message (a timeout)."""
    text = str(e).strip()
    return text if text else type(e).__name__


def is_encryption_error(exc: Exception) -> bool:
    text = str(exc).lower()
    return any(w in text for w in (
        "encrypt", "authentic", "not permitted", "notpermitted", "not paired",
        "0x0f", "0x05", "insufficient", "security"))


# ---- radio part (bleak is imported only here) ----

class BleError(Exception):
    pass


def ts() -> str:
    t = time.time()
    return time.strftime("%H:%M:%S", time.localtime(t)) + f".{int(t % 1 * 1000):03d}"


def import_bleak():
    try:
        import bleak
    except ImportError:
        raise BleError("the bleak library is missing: run the tool with `uv run tools/ble.py`")
    return bleak


class Bluez:
    """A small client of bluetoothd on the system bus (dbus-fast, which bleak uses)."""

    def __init__(self):
        self.bus = None

    async def open(self):
        from dbus_fast import BusType
        from dbus_fast.aio import MessageBus
        try:
            self.bus = await MessageBus(bus_type=BusType.SYSTEM).connect()
        except Exception as e:
            raise BleError(f"cannot reach the system bus (bluetoothd): {exc_text(e)}")
        return self

    async def call(self, path: str, iface: str, member: str, sig: str = "", body=None):
        from dbus_fast import Message, MessageType
        reply = await self.bus.call(Message(destination="org.bluez", path=path, interface=iface,
                                            member=member, signature=sig, body=body or []))
        if reply.message_type == MessageType.ERROR:
            raise BleError(f"{iface}.{member}: {reply.error_name} {reply.body}")
        return reply.body

    async def get(self, path: str, iface: str, name: str):
        body = await self.call(path, "org.freedesktop.DBus.Properties", "Get", "ss", [iface, name])
        return body[0].value

    async def set(self, path: str, iface: str, name: str, sig: str, value):
        from dbus_fast import Variant
        await self.call(path, "org.freedesktop.DBus.Properties", "Set", "ssv",
                        [iface, name, Variant(sig, value)])

    def close(self):
        if self.bus is not None:
            self.bus.disconnect()
            self.bus = None


def make_agent(want: str):
    """An org.bluez.Agent1 that accepts only a Just Works confirmation from the
    device at D-Bus path `want` (agent_answer) and refuses everything else."""
    from dbus_fast.errors import DBusError
    from dbus_fast.service import ServiceInterface, method

    def refuse(what: str):
        raise DBusError("org.bluez.Error.Rejected", f"ble.py agent: {what} refused")

    class Agent(ServiceInterface):
        def __init__(self):
            super().__init__("org.bluez.Agent1")
            self.accepted = 0

        @method()
        def Release(self):
            pass

        @method()
        def RequestAuthorization(self, device: "o"):
            if not agent_answer("RequestAuthorization", device, want):
                refuse(f"Just Works from {device}")
            self.accepted += 1
            print("agent: Just Works pairing confirmed")

        @method()
        def RequestConfirmation(self, device: "o", passkey: "u"):
            refuse("a numeric comparison")

        @method()
        def RequestPinCode(self, device: "o") -> "s":
            refuse("a PIN")

        @method()
        def RequestPasskey(self, device: "o") -> "u":
            refuse("a passkey")

        @method()
        def DisplayPinCode(self, device: "o", pincode: "s"):
            refuse("a PIN")

        @method()
        def DisplayPasskey(self, device: "o", passkey: "u", entered: "q"):
            pass

        @method()
        def AuthorizeService(self, device: "o", uuid: "s"):
            refuse("a service request")

        @method()
        def Cancel(self):
            pass

    return Agent()


async def scan_units(seconds: float) -> list:
    """[(device, rssi, how)] of our speakers, see pick_units."""
    bleak = import_bleak()
    found = await bleak.BleakScanner.discover(timeout=seconds, return_adv=True)
    return pick_units([(dev, dev.name or adv.local_name, adv.service_uuids, adv.rssi)
                       for dev, adv in found.values()])


async def find_device(addr, seconds: float = 8.0):
    bleak = import_bleak()
    if addr:
        dev = await bleak.BleakScanner.find_device_by_address(addr, timeout=seconds)
        if dev is None:
            raise BleError(f"no device {addr} found in {seconds:.0f} s: is the speaker on, "
                           "not connected to another LE client, and in range? "
                           "(`ble.py scan` lists our speakers)")
        return dev
    devs = await scan_units(seconds)
    if not devs:
        raise BleError(f"no device advertising our service or named {UNIT_NAME} found in "
                       f"{seconds:.0f} s: is the speaker on and not connected to another LE client?")
    return devs[0][0]


def device_path(dev) -> str:
    details = dev.details if isinstance(dev.details, dict) else {}
    path = details.get("path")
    if not path:
        raise BleError("this tool needs BlueZ (no D-Bus path for the device)")
    return path


class RunTrust:
    """The speaker trusted in BlueZ for the run, untrusted again after it with
    BlueZ's auto-connect ended (see the module notes)."""

    def __init__(self, dev, bz=None):
        self.path = device_path(dev)
        self.bz = bz
        self.own = bz is None
        self.was = True

    async def __aenter__(self):
        if self.own:
            self.bz = await Bluez().open()
        self.was = bool(await self.bz.get(self.path, DEVICE_IF, "Trusted"))
        if not self.was:
            await self.bz.set(self.path, DEVICE_IF, "Trusted", "b", True)
        return self

    async def wait_down(self, seconds: float) -> bool:
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                if not await self.bz.get(self.path, DEVICE_IF, "Connected"):
                    return True
            except BleError:
                return True  # the device is gone from BlueZ: nothing is connected
            await asyncio.sleep(0.2)
        return False

    async def disconnect(self):
        try:
            await asyncio.wait_for(self.bz.call(self.path, DEVICE_IF, "Disconnect"), 10)
        except (BleError, asyncio.TimeoutError):
            pass  # not connected, or already going

    async def __aexit__(self, *_):
        try:
            if not self.was:
                await self.disconnect()  # still trusted: a failed pairing finishes here
                await self.wait_down(6)
                await self.bz.set(self.path, DEVICE_IF, "Trusted", "b", False)
                await self.disconnect()  # untrusted now: this also ends the auto-connect
                if not await self.wait_down(6):
                    print("ble.py: BlueZ still holds the LE link: `bluetoothctl disconnect "
                          f"{self.path[-17:].replace('_', ':')}`", file=sys.stderr)
        except BleError as e:
            print(f"ble.py: could not restore the trust setting ({e}): "
                  "`bluetoothctl untrust <address>`", file=sys.stderr)
        finally:
            if self.own:
                self.bz.close()


class Session:
    def __init__(self, dev, verbose: bool):
        self.dev = dev
        self.verbose = verbose
        self.client = None
        self.joiner = LineJoiner()
        self.queue = None
        self.mtu = 23

    def on_notify(self, _char, data: bytearray):
        if self.verbose:
            print(f"[{ts()}] notify {len(data)} bytes: {bytes(data)!r}", file=sys.stderr)
        for line in self.joiner.feed(data):
            self.queue.put_nowait(line)

    async def __aenter__(self):
        bleak = import_bleak()
        self.queue = asyncio.Queue()
        dev = self.dev
        print(f"device {dev.name or '?'} {dev.address}")
        self.client = bleak.BleakClient(dev, timeout=CONNECT_S)
        try:
            await self.client.connect()
        except Exception as e:
            raise BleError(f"connect failed: {exc_text(e)}")
        if self.client.services.get_characteristic(REPLY_UUID) is None:
            await self.client.disconnect()
            raise BleError("connected, but the app service is missing: BlueZ probably connected "
                           "over classic Bluetooth (with only a classic bond it tries that "
                           "first). Retry while the phone holds the speaker's classic link, so "
                           "BlueZ falls back to LE")
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")  # bleak on BlueZ often does not know the MTU
            self.mtu = getattr(self.client, "mtu_size", 23)
        print(f"connected, MTU {self.mtu} as bleak knows it (BlueZ exchanges up to 517 itself; "
              "replies come in pieces, joined here)")
        try:
            await asyncio.wait_for(self.client.start_notify(REPLY_UUID, self.on_notify), NOTIFY_S)
        except Exception as e:
            try:
                await self.client.disconnect()
            except Exception:
                pass
            if is_encryption_error(e) or isinstance(e, asyncio.TimeoutError):
                raise BleError("reply notifications not enabled: the link needs encryption "
                               "and this host has no LE bond with the speaker. Put the speaker "
                               f"in pairing mode and run `ble.py pair --addr {dev.address}` "
                               f"({exc_text(e)})")
            raise BleError(f"reply notifications not enabled: {exc_text(e)}")
        return self

    async def __aexit__(self, *_):
        if self.client is not None and self.client.is_connected:
            try:
                await self.client.disconnect()
            except Exception:
                pass

    async def send(self, line: str):
        data = line.encode("utf-8")
        if self.verbose:
            print(f"[{ts()}] write {len(data)} bytes: {data!r}", file=sys.stderr)
        try:
            await self.client.write_gatt_char(COMMAND_UUID, data, response=True)
        except Exception as e:
            if is_encryption_error(e):
                raise BleError("write refused, encryption required: this host is not bonded. "
                               "Put the speaker in pairing mode (clock key held 6 s, or "
                               "`tbx.py bt pair`) and run `ble.py pair` "
                               f"({exc_text(e)})")
            raise BleError(f"write failed: {exc_text(e)}")

    async def collect(self, wait: float) -> list:
        """Reply lines until one has come and then things went quiet, or `wait` ran out."""
        got = []
        try:
            got.append(await asyncio.wait_for(self.queue.get(), wait))
        except asyncio.TimeoutError:
            return got
        while True:
            try:
                got.append(await asyncio.wait_for(self.queue.get(), SETTLE_S))
            except asyncio.TimeoutError:
                return got

    async def drain(self, seconds: float) -> list:
        got = []
        end = time.monotonic() + seconds
        while (left := end - time.monotonic()) > 0:
            try:
                got.append(await asyncio.wait_for(self.queue.get(), left))
            except asyncio.TimeoutError:
                break
        return got

    async def run_line(self, line: str, wait: float) -> bool:
        await self.send(line)
        replies = await self.collect(wait)
        for r in replies:
            print(f"  {r}")
        if not replies:
            print(f"  (no reply within {wait:g} s)")
        return bool(replies)

    async def time_sync(self, wait: float) -> bool:
        target = time_sync_target(time.time())
        line = time_sync_line(target)
        # the write reaches the unit about one connection interval later
        await asyncio.sleep(max(0.0, target - 0.03 - time.time()))
        print(f"> {line}")
        return await self.run_line(line, wait)


# ---- commands ----

async def do_scan(args) -> int:
    devs = await scan_units(args.time)
    if not devs:
        print(f"no device advertising {SERVICE_UUID} or named {UNIT_NAME} in {args.time:g} s")
        return 1
    for dev, rssi, how in devs:
        note = "" if how == "service" else "  (by name: BlueZ shows no app service for it)"
        print(f"{dev.address}  {rssi if rssi is not None else '?':>4} dBm  "
              f"{dev.name or '(no name)'}{note}")
    return 0


async def do_pair(args) -> int:
    bz = await Bluez().open()
    restore_pairable = None
    agent = None
    registered = False
    try:
        dev = await find_device(args.addr)
        path = device_path(dev)
        adapter = path.rsplit("/", 1)[0]
        print(f"pairing with {dev.name or '?'} {dev.address} over LE "
              "(the speaker must be in pairing mode)")
        if not await bz.get(adapter, ADAPTER_IF, "Pairable"):
            await bz.set(adapter, ADAPTER_IF, "Pairable", "b", True)
            restore_pairable = False
            print("adapter pairable for this run (else BlueZ pairs without keeping a key)")
        agent = make_agent(path)
        bz.bus.export(AGENT_PATH, agent)
        await bz.call("/org/bluez", "org.bluez.AgentManager1", "RegisterAgent", "os",
                      [AGENT_PATH, "NoInputNoOutput"])
        registered = True
        await bz.call("/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", "o",
                      [AGENT_PATH])
        async with RunTrust(dev, bz):
            async with Session(dev, args.verbose) as s:
                print("> PING")
                ok = await s.run_line("PING", 3.0)
        if not ok:
            print("the link is encrypted but PING got no reply")
            return 1
        print("bonded over LE: a new pairing (Just Works)" if agent.accepted else
              "bonded over LE: the link was encrypted with the LE key BlueZ already had")
        return 0
    finally:
        if registered:
            try:
                await bz.call("/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent", "o",
                              [AGENT_PATH])
            except BleError:
                pass
        if restore_pairable is not None:
            await restore_adapter_pairable(bz, adapter, restore_pairable)
        bz.close()


async def restore_adapter_pairable(bz: Bluez, adapter: str, value: bool):
    """BlueZ answers Busy while it is still finishing the bond: try for a few seconds."""
    for _ in range(10):
        try:
            await bz.set(adapter, ADAPTER_IF, "Pairable", "b", value)
            return
        except BleError as e:
            last = e
            await asyncio.sleep(0.5)
    print(f"ble.py: could not make the adapter non-pairable again ({last}): "
          "`bluetoothctl pairable off`", file=sys.stderr)


async def do_cmd(args) -> int:
    dev = await find_device(args.addr)
    async with RunTrust(dev), Session(dev, args.verbose) as s:
        good = True
        if args.time_sync:
            good = await s.time_sync(args.wait) and good
        for line in args.lines:
            print(f"> {line}")
            good = await s.run_line(line, args.wait) and good
        if args.time_sync:
            print("> GETTIME")
            good = await s.run_line("GETTIME", args.wait) and good
        for r in await s.drain(0.1):
            print(f"  {r}")
    return 0 if good else 1


async def do_shell(args) -> int:
    loop = asyncio.get_running_loop()
    dev = await find_device(args.addr)
    async with RunTrust(dev), Session(dev, args.verbose) as s:
        print("type a command line, empty line or Ctrl-D to quit")
        while True:
            try:
                text = await loop.run_in_executor(None, sys.stdin.readline)
            except KeyboardInterrupt:
                break
            if not text or not text.strip():
                break
            try:
                line = check_line(text)
            except ValueError as e:
                print(f"  {e}")
                continue
            try:
                await s.run_line(line, args.wait)
            except BleError as e:
                print(f"  {e}")
                if not s.client.is_connected:
                    return 1
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="ble.py", description="Talk to the speaker firmware over Bluetooth LE.",
        epilog="Run `ble.py COMMAND --help` for each command.")
    sub = p.add_subparsers(dest="command", required=True, metavar="COMMAND")

    def common(sp, wait=True):
        sp.add_argument("--addr", metavar="AA:BB:CC:DD:EE:FF",
                        help="device address (default: the first device advertising our "
                             f"service, else the first named {UNIT_NAME})")
        sp.add_argument("-v", "--verbose", action="store_true",
                        help="print the raw notifications and writes with timestamps (stderr)")
        if wait:
            sp.add_argument("--wait", type=float, default=3.0, metavar="S",
                            help="seconds to wait for a reply to each line (default 3)")

    sp = sub.add_parser("scan", help=f"list devices advertising our service or named {UNIT_NAME}")
    sp.add_argument("--time", type=float, default=5.0, metavar="S", help="scan seconds (default 5)")
    sp.set_defaults(run=do_scan)

    sp = sub.add_parser(
        "pair", help="bond with the speaker over LE (BlueZ, Just Works)",
        description="Pair and bond with the speaker over LE using BlueZ. The speaker must be "
                    "in pairing mode for a new bond (clock key held 6 s, or `tbx.py bt "
                    "pair`). Just Works: there is no code to confirm; for the run the tool "
                    "registers an agent that accepts only that, and makes the adapter "
                    "pairable. The speaker is trusted in BlueZ for the run (so a failed "
                    "pairing cannot delete the device and a classic bond); the link is "
                    "checked with PING. Needed once; the bond is kept by BlueZ.")
    common(sp, wait=False)
    sp.set_defaults(run=do_pair)

    sp = sub.add_parser(
        "cmd", help="send command lines and print the replies",
        description="Connect, enable the reply notifications, send each line as one write and "
                    "print the reply lines. Exit 0 if every line got a reply, 1 otherwise.")
    common(sp)
    sp.add_argument("--time-sync", action="store_true",
                    help="first send TIME <local time> on a whole second, and GETTIME at the end")
    sp.add_argument("lines", nargs="*", metavar="LINE",
                    help='command text without "@@TBX ", e.g. PING')
    sp.set_defaults(run=do_cmd)

    sp = sub.add_parser("shell", help="interactive: stdin lines are sent, replies printed")
    common(sp)
    sp.set_defaults(run=do_shell)
    return p


def main(argv=None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    bus = system_bus_default(os.environ, os.path.exists)
    if bus:
        os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = bus
    if args.command == "cmd":
        if not args.lines and not args.time_sync:
            parser.error("cmd needs at least one LINE or --time-sync")
        try:
            args.lines = [check_line(x) for x in args.lines]
        except ValueError as e:
            parser.error(str(e))
    try:
        return asyncio.run(args.run(args))
    except BleError as e:
        print(f"ble.py: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 1


if __name__ == "__main__":
    sys.exit(main())
