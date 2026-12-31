#!/usr/bin/env python3
"""Integration tests against a mock server using the published Remote Mouse protocol."""
import hashlib
import os
import socket
import subprocess
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent
TOUCH = 1 << 20
L, R, A, B = 1 << 9, 1 << 8, 1 << 0, 1 << 1
ZL, ZR = 1 << 14, 1 << 15
UP, Y = 1 << 6, 1 << 11


def frame(kind, payload):
    return ("%s%3d%s" % (kind, len(payload), payload)).encode("ascii")


def md5(s):
    return hashlib.md5(s.encode()).hexdigest()


class MockServer:
    def __init__(self, port):
        self.port = port
        self.password = None
        self.banner = None
        self.events = []
        self.errors = []
        self.connections = 0
        self.heartbeats = 0
        self.reply_heartbeat = True
        self.lock = threading.Lock()
        self.running = True
        self.clients = []
        self.tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.tcp.bind(("127.0.0.1", port))
        self.tcp.listen(8)
        self.tcp.settimeout(.1)
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(("127.0.0.1", port))
        self.udp.settimeout(.1)
        self.threads = [
            threading.Thread(target=self.accept, daemon=True),
            threading.Thread(target=self.receive, daemon=True),
        ]
        for t in self.threads:
            t.start()

    def accept(self):
        while self.running:
            try:
                c, _ = self.tcp.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with self.lock:
                self.clients.append(c)
                self.connections += 1
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        try:
            auth = "pwd pwd" if self.password is not None else "nop nop"
            banner = self.banner or frame("SIN", "win " + auth + " 300")
            # Fragment the banner to verify stream parsing.
            c.sendall(banner[:4])
            time.sleep(.02)
            c.sendall(banner[4:])
            c.settimeout(.2)
            buf = b""
            while self.running:
                try:
                    data = c.recv(1024)
                except socket.timeout:
                    continue
                if not data:
                    break
                buf += data
                while buf:
                    if buf.startswith(b"hb1"):
                        self.heartbeats += 1
                        buf = buf[3:]
                        if self.reply_heartbeat:
                            c.sendall(b"hb1")
                    elif buf.startswith(b"cin"):
                        if len(buf) < 6:
                            break
                        n = int(buf[3:6])
                        if len(buf) < 6 + n:
                            break
                        payload = buf[6:6+n].decode()
                        buf = buf[6+n:]
                        expected = md5(md5(self.password or "")[::-1]) + " 240"
                        c.sendall(frame("cin", "success" if payload == expected else "fail"))
                    else:
                        self.errors.append("Unexpected TCP data: %r" % buf)
                        return
        except OSError:
            pass
        finally:
            c.close()

    def receive(self):
        while self.running:
            try:
                data, _ = self.udp.recvfrom(2048)
            except socket.timeout:
                continue
            except OSError:
                break
            try:
                text = data.decode("utf-8")
                if self.password is not None:
                    prefix = md5(self.password)
                    if not text.startswith(prefix):
                        raise ValueError("missing or incorrect password prefix")
                    text = text[32:]
                kind = text[:3]
                length = int(text[3:6])
                payload = text[6:]
                if kind not in ("mos", "key") or len(payload) != length:
                    raise ValueError("invalid frame")
                with self.lock:
                    self.events.append(kind + ":" + payload)
            except (ValueError, UnicodeDecodeError) as exc:
                self.errors.append("%s: %r" % (exc, data))

    def snapshot(self):
        with self.lock:
            return list(self.events)

    def clear(self):
        with self.lock:
            self.events.clear()

    def drop(self):
        with self.lock:
            clients, self.clients = self.clients, []
        for c in clients:
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            c.close()

    def close(self):
        self.running = False
        self.drop()
        self.tcp.close()
        self.udp.close()
        for t in self.threads:
            t.join(timeout=1)


class OfficialTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.config = str(Path(cls.tmp.name) / "config.txt")
        sockets = []
        # Reserve distinct ephemeral ports for the test build.
        for _ in range(3):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind(("127.0.0.1", 0))
            sockets.append(s)
        cls.port, cls.d1, cls.d2 = [s.getsockname()[1] for s in sockets]
        for s in sockets:
            s.close()
        cls.binary = str(Path(cls.tmp.name) / "client")
        subprocess.run([
            "gcc", "-std=gnu11", "-O0", "-Wall", "-Wextra", "-Werror",
            "-Wno-unused-function", "-I", "source",
            "-DRM_OFFICIAL_PORT=%d" % cls.port,
            "-DRM_DISCOVERY_PORT_1=%d" % cls.d1,
            "-DRM_DISCOVERY_PORT_2=%d" % cls.d2,
            '-DCONFIG_PATH="%s"' % cls.config,
            "checks_official_client.c", "-lm", "-o", cls.binary
        ], cwd=ROOT, check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        Path(self.config).unlink(missing_ok=True)
        self.server = MockServer(self.port)
        self.proc = subprocess.Popen([self.binary], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                     text=True, bufsize=1)

    def tearDown(self):
        try:
            if self.proc.poll() is None:
                self.proc.stdin.write("quit\n")
                self.proc.stdin.flush()
                self.proc.wait(timeout=3)
        finally:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait()
            err = self.proc.stderr.read()
            for f in (self.proc.stdin, self.proc.stdout, self.proc.stderr):
                f.close()
            self.server.close()
        self.assertEqual(err, "")
        self.assertEqual(self.server.errors, [])

    def cmd(self, command):
        self.proc.stdin.write(command + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            self.fail("Client exited while running: " + command)
        return line.strip()

    def inp(self, held=0, x=0, y=0, cx=0, cy=0, sy=0):
        self.cmd("input %d %d %d %d %d %d" % (held, x, y, cx, cy, sy))

    def manual(self):
        self.cmd("manual 127.0.0.1")
        self.assertEqual(self.cmd("wait 2"), "2")
        self.inp()

    def events(self):
        time.sleep(.04)
        return self.server.snapshot()

    def announce(self, port, data):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.sendto(data, ("127.0.0.1", port))

    def discover(self, port=None):
        deadline = time.monotonic() + 4
        name = "MY-PC"
        while time.monotonic() < deadline:
            self.announce(port or self.d1, ("BC%3d%s" % (len(name), name)).encode())
            self.cmd("pump 40")
            if self.cmd("state").startswith("2 "):
                self.inp()
                return
        self.fail("Discovery did not connect")

    def test_discovery_and_saved_manual_ip(self):
        self.announce(self.d1, b"invalid")
        self.announce(self.d1, b"BC 99short")
        self.cmd("pump 80")
        self.assertTrue(self.cmd("state").startswith("0 "))
        self.discover(self.d1)
        self.assertTrue(self.cmd("state").endswith("MY-PC"))
        self.cmd("disconnect")
        self.discover(self.d2)
        self.manual()
        self.assertTrue(self.cmd("load").startswith("127.0.0.1"))
        self.assertIn("ip=127.0.0.1", Path(self.config).read_text())
        self.cmd("manual auto")
        self.assertIn("ip=\n", Path(self.config).read_text())

    def test_mouse_drag_scroll_and_keyboard(self):
        self.manual()
        self.inp(TOUCH, 80, 80)
        self.inp(TOUCH, 100, 90)
        self.inp()
        self.assertEqual(self.events(), ["mos:m 31 15"])

        self.server.clear()
        self.inp(0, cx=120, cy=-120)
        self.inp()
        ev = self.events()
        self.assertEqual(len(ev), 1)
        self.assertTrue(ev[0].startswith("mos:m "))
        dx, dy = map(int, ev[0][6:].split())
        self.assertGreater(dx, 0)
        self.assertGreater(dy, 0)

        self.server.clear()
        self.inp(TOUCH, 100, 100)
        self.inp()
        self.inp(R); self.inp()
        self.inp(TOUCH, 150, 8); self.inp()
        self.assertEqual(self.events(), [
            "mos:R l d", "mos:R l u",
            "mos:R r d", "mos:R r u",
            "mos:R m d", "mos:R m u"])

        self.server.clear()
        self.inp(L)
        self.inp(L | TOUCH, 80, 80)
        self.inp(L | TOUCH, 90, 80)
        self.inp()
        self.assertEqual(self.events(), ["mos:R l d", "mos:m 15 0", "mos:R l u"])

        self.server.clear()
        self.inp(ZL); self.inp()
        self.cmd("pump 270")
        self.inp(ZR); self.inp()
        self.cmd("pump 270")
        self.inp(0, sy=120); self.inp()
        self.cmd("pump 270")
        self.cmd("circle")
        self.inp(0, cy=-120); self.inp()
        self.assertEqual(self.events(), ["key:UP", "key:DOWN", "key:UP", "key:DOWN"])

        self.server.clear()
        self.inp(UP); self.inp()
        self.inp(Y); self.inp()
        self.cmd("text Hi!")
        self.cmd("pump 180")
        self.assertEqual(self.events(), [
            "key:UP", "key:RTN",
            "key:[ras]%d" % (ord("H") ^ 53),
            "key:[ras]%d" % (ord("i") ^ 53),
            "key:[ras]%d" % (ord("!") ^ 53)])

    def test_disconnect_reconnect_and_heartbeat(self):
        self.manual()
        self.inp(A)
        self.cmd("disconnect")
        self.assertEqual(self.events(), ["mos:R l d", "mos:R l u"])
        self.assertEqual(self.cmd("wait 2"), "2")
        self.inp()

        before = self.server.connections
        self.server.drop()
        self.assertEqual(self.cmd("wait 0"), "0")
        self.assertEqual(self.cmd("wait 2"), "2")
        self.assertGreater(self.server.connections, before)

        self.cmd("pump 2200")
        self.assertGreaterEqual(self.server.heartbeats, 1)
        self.assertTrue(self.cmd("state").startswith("2 "))

        self.server.reply_heartbeat = False
        self.cmd("pump 7300")
        self.server.reply_heartbeat = True
        self.assertEqual(self.cmd("wait 2"), "2")
        self.assertGreaterEqual(self.server.connections, before + 2)

    def test_password_authentication(self):
        self.server.password = "PAssword"
        self.cmd("manual 127.0.0.1")
        self.cmd("pump 200")
        state = self.cmd("state").split()
        self.assertEqual(state[:3], ["0", "1", "1"])
        self.assertEqual(self.events(), [])

        self.cmd("password wrong")
        self.cmd("pump 200")
        self.assertEqual(self.cmd("state").split()[:3], ["0", "1", "1"])
        self.assertEqual(self.events(), [])

        self.cmd("password PAssword")
        self.assertEqual(self.cmd("wait 2"), "2")
        self.inp()
        self.inp(L); self.inp()
        self.assertEqual(self.events(), ["mos:R l d", "mos:R l u"])
        saved = Path(self.config).read_text()
        self.assertIn("password_md5=" + md5("PAssword"), saved)
        self.assertNotIn("PAssword", saved)

    def test_incompatible_server(self):
        self.server.banner = b"HTTP/1.1 400 Bad Request"
        self.cmd("manual 127.0.0.1")
        self.cmd("pump 200")
        self.assertTrue(self.cmd("state").startswith("0 "))
        self.assertEqual(self.events(), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
