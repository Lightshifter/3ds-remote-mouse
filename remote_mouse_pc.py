#!/usr/bin/env python3
"""Remote Mouse 3DS companion receiver. Python 3 standard library only."""

import argparse
import ctypes
import ipaddress
import os
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import time

PORT = 49335
DISCOVER = b"3DSMOUSE_DISCOVER"
HELLO = b"3DSMOUSE_HELLO:"
# magic, version, type, payload length, client session, sequence, receiver instance
HEADER = struct.Struct("<4sBBHIII")
INPUT = struct.Struct("<hhh")
STATE = struct.Struct("<BB")
ACK = struct.Struct("<4sIIII")
VERSION = 1

MOVE, STATE_CHANGE, CLICK, KEY, TEXT, HEARTBEAT, BYE = range(1, 8)
RELIABLE = {STATE_CHANGE, CLICK, KEY, TEXT, BYE}
BUTTONS = ("left", "right", "middle")
KEYS = ("up", "down", "left", "right", "enter")
MAX_TEXT = 512


class ProtocolError(ValueError):
    pass


def encode(kind, session, seq, payload=b"", instance=0):
    return HEADER.pack(b"3DRM", VERSION, kind, len(payload), session, seq, instance) + payload


def parse_packet(data):
    """Parse and strictly validate one UDP datagram."""
    if data == DISCOVER:
        return {"type": "discover"}
    if len(data) < HEADER.size:
        raise ProtocolError("packet too short")
    magic, version, kind, length, session, seq, instance = HEADER.unpack_from(data)
    if magic != b"3DRM" or version != VERSION:
        raise ProtocolError("unknown protocol")
    payload = data[HEADER.size:]
    if length != len(payload):
        raise ProtocolError("invalid length")
    if session == 0:
        raise ProtocolError("invalid session")
    p = {"type": kind, "session": session, "seq": seq, "instance": instance}
    if kind == MOVE:
        if len(payload) != INPUT.size:
            raise ProtocolError("invalid movement")
        p["dx"], p["dy"], p["wheel"] = INPUT.unpack(payload)
    elif kind == STATE_CHANGE:
        if len(payload) != STATE.size:
            raise ProtocolError("invalid state")
        buttons, keys = STATE.unpack(payload)
        if buttons & ~7 or keys & ~31:
            raise ProtocolError("invalid state bits")
        p["buttons"], p["keys"] = buttons, keys
    elif kind == CLICK:
        if len(payload) != 1 or payload[0] >= len(BUTTONS):
            raise ProtocolError("invalid button")
        p["button"] = payload[0]
    elif kind == KEY:
        if len(payload) != 1 or payload[0] >= len(KEYS):
            raise ProtocolError("invalid key")
        p["key"] = payload[0]
    elif kind == TEXT:
        if not 0 < len(payload) <= MAX_TEXT:
            raise ProtocolError("invalid text length")
        try:
            text = payload.decode("utf-8", errors="strict")
        except UnicodeDecodeError as exc:
            raise ProtocolError("invalid UTF-8") from exc
        if any((ord(c) < 32 and c not in "\n\r\t") or ord(c) == 127 for c in text):
            raise ProtocolError("invalid control character")
        p["text"] = text
    elif kind in (HEARTBEAT, BYE):
        if payload:
            raise ProtocolError("unexpected payload")
    else:
        raise ProtocolError("unknown packet type")
    if kind in RELIABLE and seq == 0:
        raise ProtocolError("invalid reliable sequence")
    return p


# Fixed-width Windows types also allow layout checks on non-Windows hosts.
LONG = ctypes.c_int32
DWORD = ctypes.c_uint32
WORD = ctypes.c_uint16
ULONG_PTR = ctypes.c_size_t


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", LONG), ("dy", LONG), ("mouseData", DWORD),
                ("dwFlags", DWORD), ("time", DWORD), ("dwExtraInfo", ULONG_PTR)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", WORD), ("wScan", WORD), ("dwFlags", DWORD),
                ("time", DWORD), ("dwExtraInfo", ULONG_PTR)]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [("uMsg", DWORD), ("wParamL", WORD), ("wParamH", WORD)]


class INPUTUNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("hi", HARDWAREINPUT)]


class WININPUT(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [("type", DWORD), ("u", INPUTUNION)]


WIN_KEYS = {"up": 0x26, "down": 0x28, "left": 0x25, "right": 0x27,
            "enter": 0x0D, "tab": 0x09, "backspace": 0x08}
WIN_BUTTONS = ((0x0002, 0x0004), (0x0008, 0x0010), (0x0020, 0x0040))


class WindowsBackend:
    name = "Windows SendInput"

    def __init__(self, send_input=None):
        if send_input is None:
            user32 = ctypes.WinDLL("user32", use_last_error=True)
            send_input = user32.SendInput
            send_input.argtypes = [ctypes.c_uint32, ctypes.POINTER(WININPUT), ctypes.c_int]
            send_input.restype = ctypes.c_uint32
        self.send_input = send_input
        self.last_warning = -10.0

    def send(self, events):
        if not events:
            return
        arr = (WININPUT * len(events))(*events)
        sent = self.send_input(len(events), arr, ctypes.sizeof(WININPUT))
        if sent != len(events):
            now = time.monotonic()
            if now - self.last_warning > 5:
                print("Windows blocked some input. If the target app runs as administrator, "
                      "run this receiver with the same privileges.", flush=True)
                self.last_warning = now

    @staticmethod
    def mouse(flags, dx=0, dy=0, data=0):
        e = WININPUT(type=0)
        e.mi = MOUSEINPUT(dx, dy, data & 0xFFFFFFFF, flags, 0, 0)
        return e

    @staticmethod
    def keyboard(vk=0, scan=0, flags=0):
        e = WININPUT(type=1)
        e.ki = KEYBDINPUT(vk, scan, flags, 0, 0)
        return e

    def move(self, dx, dy):
        self.send([self.mouse(0x0001, dx, dy)])

    def button(self, index, down):
        self.send([self.mouse(WIN_BUTTONS[index][0 if down else 1])])

    def scroll(self, amount):
        self.send([self.mouse(0x0800, data=amount)])

    def key_events(self, key, down):
        flags = 0x0001 if key in ("up", "down", "left", "right") else 0
        if not down:
            flags |= 0x0002
        return self.keyboard(vk=WIN_KEYS[key], flags=flags)

    def key(self, key, down):
        self.send([self.key_events(key, down)])

    def text(self, text):
        events = []
        text = text.replace("\r\n", "\n").replace("\r", "\n")
        for ch in text:
            if ch in ("\n", "\t"):
                key = "enter" if ch == "\n" else "tab"
                events.extend([self.key_events(key, True), self.key_events(key, False)])
            else:
                raw = ch.encode("utf-16-le")
                for i in range(0, len(raw), 2):
                    unit = int.from_bytes(raw[i:i + 2], "little")
                    events.append(self.keyboard(scan=unit, flags=0x0004))
                    events.append(self.keyboard(scan=unit, flags=0x0004 | 0x0002))
        self.send(events)

    def close(self):
        pass


class LinuxBackend:
    name = "Linux xdotool (X11)"

    def __init__(self):
        self.exe = shutil.which("xdotool")
        if not self.exe:
            raise RuntimeError("Linux requires xdotool. Install xdotool and use an X11 session.")
        if os.environ.get("XDG_SESSION_TYPE", "").lower() == "wayland":
            print("Note: Wayland limits xdotool. For full control, use an X11 session.", flush=True)
        self.wheel = 0
        self.proc = None
        self.keys = {"up": "Up", "down": "Down", "left": "Left", "right": "Right",
                     "enter": "Return", "tab": "Tab", "backspace": "BackSpace"}
        self.start()

    def start(self):
        self.proc = subprocess.Popen([self.exe, "-"], stdin=subprocess.PIPE,
                                     stdout=subprocess.DEVNULL, text=True, encoding="utf-8")

    def command(self, *args):
        if self.proc is None or self.proc.poll() is not None:
            raise RuntimeError("xdotool stopped. Check that an X11 display is available.")
        self.proc.stdin.write(" ".join(str(a) for a in args) + "\n")
        self.proc.stdin.flush()

    def move(self, dx, dy):
        self.command("mousemove_relative", "--", dx, dy)

    def button(self, index, down):
        self.command("mousedown" if down else "mouseup", (1, 3, 2)[index])

    def scroll(self, amount):
        self.wheel += amount
        steps = int(self.wheel / 120)
        if steps:
            self.wheel -= steps * 120
            self.command("click", "--repeat", abs(steps), "--delay", 0, 4 if steps > 0 else 5)

    def key(self, key, down):
        self.command("keydown" if down else "keyup", self.keys[key])

    def text(self, text):
        # Finish queued commands first, then pass text through stdin so that
        # spaces, quotes and newlines are preserved exactly.
        self.close()
        try:
            subprocess.run([self.exe, "type", "--delay", "1", "--file", "-"],
                           input=text, text=True, encoding="utf-8", check=True, timeout=10)
        finally:
            self.start()

    def close(self):
        if self.proc and self.proc.poll() is None:
            try:
                self.proc.stdin.close()
                self.proc.wait(timeout=2)
            except (OSError, subprocess.TimeoutExpired):
                self.proc.kill()
                self.proc.wait()
        self.proc = None


class CGPoint(ctypes.Structure):
    _fields_ = [("x", ctypes.c_double), ("y", ctypes.c_double)]


class MacBackend:
    """Use macOS CoreGraphics directly through ctypes."""
    name = "macOS Quartz"

    def __init__(self):
        try:
            self.cg = ctypes.CDLL("/System/Library/Frameworks/ApplicationServices.framework/ApplicationServices")
        except OSError as exc:
            raise RuntimeError("macOS Quartz is unavailable.") from exc
        vp = ctypes.c_void_p
        signatures = {
            "CGEventCreate": ([vp], vp),
            "CGEventGetLocation": ([vp], CGPoint),
            "CGEventCreateMouseEvent": ([vp, ctypes.c_uint32, CGPoint, ctypes.c_uint32], vp),
            "CGEventCreateScrollWheelEvent": ([vp, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_int32], vp),
            "CGEventCreateKeyboardEvent": ([vp, ctypes.c_uint16, ctypes.c_bool], vp),
            "CGEventKeyboardSetUnicodeString": ([vp, ctypes.c_ulong, ctypes.POINTER(ctypes.c_uint16)], None),
            "CGEventSetIntegerValueField": ([vp, ctypes.c_uint32, ctypes.c_int64], None),
            "CGEventPost": ([ctypes.c_uint32, vp], None),
            "CFRelease": ([vp], None),
        }
        for name, (args, result) in signatures.items():
            fn = getattr(self.cg, name)
            fn.argtypes = args
            fn.restype = result
        self.held = 0
        self.wheel = 0

    def post(self, event):
        if not event:
            raise RuntimeError("Could not create a macOS input event.")
        self.cg.CGEventPost(0, event)
        self.cg.CFRelease(event)

    def position(self):
        event = self.cg.CGEventCreate(None)
        if not event:
            raise RuntimeError("Could not read the macOS cursor position.")
        pos = self.cg.CGEventGetLocation(event)
        self.cg.CFRelease(event)
        return pos

    def move(self, dx, dy):
        pos = self.position()
        pos = CGPoint(pos.x + dx, pos.y + dy)
        kind, button = 5, 0
        for i, (drag, b) in enumerate(((6, 0), (7, 1), (27, 2))):
            if self.held & (1 << i):
                kind, button = drag, b
                break
        event = self.cg.CGEventCreateMouseEvent(None, kind, pos, button)
        if event:
            self.cg.CGEventSetIntegerValueField(event, 4, dx)
            self.cg.CGEventSetIntegerValueField(event, 5, dy)
        self.post(event)

    def button(self, index, down):
        kinds = ((1, 2, 0), (3, 4, 1), (25, 26, 2))[index]
        self.post(self.cg.CGEventCreateMouseEvent(None, kinds[0 if down else 1],
                                                  self.position(), kinds[2]))
        if down:
            self.held |= 1 << index
        else:
            self.held &= ~(1 << index)

    def scroll(self, amount):
        self.wheel += amount
        pixels = int(self.wheel / 4)
        if pixels:
            self.wheel -= pixels * 4
            self.post(self.cg.CGEventCreateScrollWheelEvent(None, 0, 1, pixels))

    def key(self, key, down):
        codes = {"up": 126, "down": 125, "left": 123, "right": 124,
                 "enter": 36, "tab": 48, "backspace": 51}
        self.post(self.cg.CGEventCreateKeyboardEvent(None, codes[key], bool(down)))

    def text(self, text):
        for ch in text.replace("\r\n", "\n").replace("\r", "\n"):
            if ch in ("\n", "\t"):
                key = "enter" if ch == "\n" else "tab"
                self.key(key, True)
                self.key(key, False)
                continue
            raw = ch.encode("utf-16-le")
            count = len(raw) // 2
            units = (ctypes.c_uint16 * count)(
                *[int.from_bytes(raw[i:i + 2], "little") for i in range(0, len(raw), 2)])
            for down in (True, False):
                event = self.cg.CGEventCreateKeyboardEvent(None, 0, down)
                if event:
                    self.cg.CGEventKeyboardSetUnicodeString(event, count, units)
                self.post(event)

    def close(self):
        pass


class DryRunBackend:
    name = "dry run (no input injected)"

    def __init__(self, verbose=False):
        self.events = []
        self.verbose = verbose

    def record(self, *event):
        self.events.append(event)
        if len(self.events) > 1000:
            del self.events[:500]
        if self.verbose:
            print("Input:", event, flush=True)

    def move(self, dx, dy):
        self.record("move", dx, dy)

    def button(self, index, down):
        self.record("button", BUTTONS[index], down)

    def scroll(self, amount):
        self.record("scroll", amount)

    def key(self, key, down):
        self.record("key", key, down)

    def text(self, text):
        self.record("text", text)

    def close(self):
        pass


def create_backend(dry_run=False):
    if dry_run:
        return DryRunBackend(verbose=True)
    if sys.platform == "win32":
        return WindowsBackend()
    if sys.platform == "darwin":
        return MacBackend()
    if sys.platform.startswith("linux"):
        return LinuxBackend()
    raise RuntimeError("Unsupported operating system: " + sys.platform)


def newer(a, b):
    return 0 < ((a - b) & 0xFFFFFFFF) < 0x80000000


class Receiver:
    TIMEOUT = 4.0

    def __init__(self, backend, hostname=None, allow_ip=None):
        self.backend = backend
        self.hostname = hostname or socket.gethostname()
        self.allow_ip = allow_ip
        self.instance = secrets.randbelow(0xFFFFFFFF) + 1
        self.peer = None
        self.session = 0
        self.ack = 0
        self.last_move = None
        self.last_seen = 0.0
        self.buttons = 0
        self.keys = 0
        self.repeats = {}
        self.closed_sessions = []

    def hello(self):
        name = self.hostname.encode("utf-8")[:120].decode("utf-8", errors="ignore")
        return HELLO + name.encode("utf-8")

    def acknowledgement(self, session=None, status=0):
        return ACK.pack(b"3DAK", self.session if session is None else session,
                        self.ack if status == 0 else 0, self.instance, status)

    def set_state(self, buttons, keys, now):
        for i in range(3):
            bit = 1 << i
            if (self.buttons ^ buttons) & bit:
                self.backend.button(i, bool(buttons & bit))
                self.buttons ^= bit
        for i, key in enumerate(KEYS):
            bit = 1 << i
            if (self.keys ^ keys) & bit:
                self.backend.key(key, bool(keys & bit))
                self.keys ^= bit
                if keys & bit:
                    self.repeats[i] = now + 0.45
                else:
                    self.repeats.pop(i, None)

    def release(self):
        errors = []
        for i in range(3):
            if self.buttons & (1 << i):
                try:
                    self.backend.button(i, False)
                    self.buttons &= ~(1 << i)
                except Exception as exc:
                    errors.append(exc)
        for i, key in enumerate(KEYS):
            if self.keys & (1 << i):
                try:
                    self.backend.key(key, False)
                    self.keys &= ~(1 << i)
                except Exception as exc:
                    errors.append(exc)
        self.repeats.clear()
        if errors:
            raise errors[0]

    def disconnect(self):
        try:
            self.release()
        finally:
            if self.peer:
                self.closed_sessions.append((self.peer, self.session))
                self.closed_sessions = self.closed_sessions[-16:]
                print("Disconnected: %s" % self.peer[0], flush=True)
            self.peer = None
            self.session = 0
            self.ack = 0
            self.last_move = None

    def permitted(self, addr):
        try:
            ip = ipaddress.ip_address(addr[0])
        except ValueError:
            return False
        if self.allow_ip:
            return str(ip) == self.allow_ip
        return ip.is_private or ip.is_loopback or ip.is_link_local

    def handle(self, data, addr, now=None):
        """Handle a datagram and return a list of replies."""
        if now is None:
            now = time.monotonic()
        if not self.permitted(addr):
            return []
        try:
            p = parse_packet(data)
        except ProtocolError:
            return []
        self.tick(now)
        kind = p["type"]
        if kind == "discover":
            return [self.hello()]

        session, seq = p["session"], p["seq"]
        if p["instance"] not in (0, self.instance):
            return [self.acknowledgement(session, 2)]
        if (addr, session) in self.closed_sessions:
            if kind == BYE:
                return [ACK.pack(b"3DAK", session, seq, self.instance, 0)]
            return [self.acknowledgement(session, 2)]

        if self.peer != addr or self.session != session:
            if kind == BYE:
                return [ACK.pack(b"3DAK", session, seq, self.instance, 0)]
            # Only a handshake heartbeat can establish a new session.
            if kind != HEARTBEAT:
                return [self.acknowledgement(session, 2)] if kind in RELIABLE else []
            if self.peer is not None:
                if self.peer == addr:
                    self.disconnect()
                else:
                    return [self.acknowledgement(session, 1)]
            self.peer = addr
            self.session = session
            self.ack = 0
            self.last_move = None
            print("Connected to 3DS at %s" % addr[0], flush=True)

        self.last_seen = now
        if kind == MOVE:
            if self.last_move is None or newer(seq, self.last_move):
                self.last_move = seq
                if p["dx"] or p["dy"]:
                    self.backend.move(p["dx"], p["dy"])
                if p["wheel"]:
                    self.backend.scroll(p["wheel"])
            return []
        if kind == HEARTBEAT:
            return [self.acknowledgement()]

        if seq == self.ack + 1:
            if kind == STATE_CHANGE:
                self.set_state(p["buttons"], p["keys"], now)
            elif kind == CLICK:
                i = p["button"]
                if not self.buttons & (1 << i):
                    self.backend.button(i, True)
                    self.backend.button(i, False)
            elif kind == KEY:
                key = KEYS[p["key"]]
                if not self.keys & (1 << p["key"]):
                    self.backend.key(key, True)
                    self.backend.key(key, False)
            elif kind == TEXT:
                self.backend.text(p["text"])
            elif kind == BYE:
                self.ack = seq
                reply = self.acknowledgement()
                self.disconnect()
                return [reply]
            self.ack = seq
        return [self.acknowledgement()]

    def tick(self, now=None):
        if now is None:
            now = time.monotonic()
        if self.peer is not None and now - self.last_seen >= self.TIMEOUT:
            self.disconnect()
            return
        for i, deadline in list(self.repeats.items()):
            if now >= deadline:
                key = KEYS[i]
                if key == "enter":
                    self.repeats.pop(i, None)
                else:
                    self.backend.key(key, True)
                    self.repeats[i] = now + 0.06


def local_addresses():
    addresses = []

    def add(ip):
        try:
            parsed = ipaddress.ip_address(ip)
        except ValueError:
            return
        if parsed.version == 4 and not parsed.is_loopback and not parsed.is_unspecified and ip not in addresses:
            addresses.append(ip)

    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            # UDP connect selects the default route; no packet is sent.
            s.connect(("192.0.2.1", 9))
            add(s.getsockname()[0])
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            add(info[4][0])
    except OSError:
        pass
    return addresses


def serve(args, backend):
    receiver = Receiver(backend, allow_ip=args.allow_ip)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        if sys.platform == "win32" and hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        sock.bind((args.bind, args.port))
        sock.settimeout(0.05)
        print("Remote Mouse 3DS receiver - %s" % backend.name, flush=True)
        print("PC name: %s" % receiver.hostname, flush=True)
        ips = local_addresses()
        print("PC local IP: %s" % (", ".join(ips) if ips else "not found (check your network)"), flush=True)
        print("Listening on UDP port %d. Open Remote Mouse 3DS on the same network." % args.port, flush=True)
        print("Use only on a trusted local network. Press Ctrl+C to stop.", flush=True)
        while True:
            try:
                data, addr = sock.recvfrom(2048)
            except socket.timeout:
                receiver.tick()
                continue
            except ConnectionResetError:
                # Windows reports ICMP port-unreachable errors on UDP sockets.
                receiver.tick()
                continue
            except OSError as exc:
                if getattr(exc, "winerror", None) in (10054, 10040):
                    receiver.tick()
                    continue
                raise
            try:
                replies = receiver.handle(data, addr)
            except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
                print("Input error: %s" % exc, file=sys.stderr, flush=True)
                receiver.disconnect()
                replies = []
            for reply in replies:
                try:
                    sock.sendto(reply, addr)
                except OSError as exc:
                    print("Could not send reply: %s" % exc, file=sys.stderr, flush=True)
    except KeyboardInterrupt:
        print("\nStopping.", flush=True)
    finally:
        try:
            receiver.release()
        finally:
            sock.close()
            backend.close()


def ipv4(value):
    try:
        return str(ipaddress.IPv4Address(value))
    except ipaddress.AddressValueError as exc:
        raise argparse.ArgumentTypeError("expected an IPv4 address") from exc


def main():
    parser = argparse.ArgumentParser(description="Receive mouse and keyboard input from Remote Mouse 3DS.")
    parser.add_argument("--port", type=int, default=PORT, help="UDP port (default: 49335)")
    parser.add_argument("--bind", type=ipv4, default="0.0.0.0", help="local IPv4 address to listen on")
    parser.add_argument("--allow-ip", type=ipv4, help="accept input only from this 3DS IPv4 address")
    parser.add_argument("--dry-run", action="store_true", help="print received input without controlling the PC")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("port must be between 1 and 65535")
    try:
        backend = create_backend(args.dry_run)
    except (RuntimeError, OSError) as exc:
        print("Cannot start input control: %s" % exc, file=sys.stderr)
        return 1
    try:
        serve(args, backend)
    except OSError as exc:
        print("Cannot listen on UDP port %d: %s" % (args.port, exc), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
