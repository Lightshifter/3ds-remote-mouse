#!/usr/bin/env python3
import ctypes
import socket
import struct
import subprocess
import sys
import time
import unittest
from pathlib import Path

import remote_mouse_pc as rm


class ProtocolTests(unittest.TestCase):
    def setUp(self):
        self.backend = rm.DryRunBackend()
        self.r = rm.Receiver(self.backend, hostname="TEST-PC")
        self.addr = ("192.168.1.50", 50000)
        self.session = 123
        self.seq = 0

    def send(self, kind, payload=b"", seq=None, now=10.0, addr=None):
        if seq is None:
            if kind in rm.RELIABLE:
                self.seq += 1
                seq = self.seq
            else:
                seq = 1
        data = rm.encode(kind, self.session, seq, payload, self.r.instance)
        return self.r.handle(data, addr or self.addr, now)

    def connect(self):
        self.send(rm.HEARTBEAT)

    def test_discovery_and_parsing(self):
        self.assertEqual(self.r.handle(b"3DSMOUSE_DISCOVER", self.addr, 10),
                         [b"3DSMOUSE_HELLO:TEST-PC"])
        p = rm.parse_packet(rm.encode(rm.MOVE, 1, 1, struct.pack("<hhh", -12, 34, -120)))
        self.assertEqual((p["dx"], p["dy"], p["wheel"]), (-12, 34, -120))
        self.assertEqual(rm.parse_packet(rm.encode(rm.TEXT, 1, 1, "Kia ora 😀".encode()))["text"],
                         "Kia ora 😀")

    def test_invalid_packets(self):
        bad = [
            b"", b"hello", b"3DSMOUSE_DISCOVER\n",
            rm.encode(rm.MOVE, 1, 1, b"\0"),
            rm.encode(rm.MOVE, 0, 1, struct.pack("<hhh", 1, 1, 1)),
            rm.encode(rm.CLICK, 1, 1, b"\x03"),
            rm.encode(rm.KEY, 1, 1, b"\xff"),
            rm.encode(rm.STATE_CHANGE, 1, 1, b"\x08\x00"),
            rm.encode(rm.TEXT, 1, 1, b"\xff"),
            rm.encode(rm.TEXT, 1, 1, b"\x00"),
            rm.encode(rm.TEXT, 1, 1, b"a" * 513),
            rm.encode(99, 1, 1),
            rm.encode(rm.CLICK, 1, 0, b"\0"),
            rm.encode(rm.HEARTBEAT, 1, 1) + b"x",
        ]
        for data in bad:
            with self.subTest(data=data):
                with self.assertRaises(rm.ProtocolError):
                    rm.parse_packet(data)
                self.assertEqual(self.r.handle(data, self.addr, 10), [])
        self.assertEqual(self.backend.events, [])

    def test_drag_duplicates_and_order(self):
        self.connect()
        self.send(rm.STATE_CHANGE, bytes([1, 0]))
        self.send(rm.MOVE, struct.pack("<hhh", 5, -3, 0), seq=2)
        self.send(rm.MOVE, struct.pack("<hhh", 99, 99, 0), seq=1)
        self.send(rm.STATE_CHANGE, bytes([0, 0]))
        self.send(rm.CLICK, b"\0")
        self.send(rm.CLICK, b"\0", seq=self.seq)
        self.assertEqual(self.backend.events, [
            ("button", "left", True), ("move", 5, -3),
            ("button", "left", False), ("button", "left", True),
            ("button", "left", False)])

        # Out-of-order reliable events wait for retransmission.
        self.send(rm.TEXT, b"second", seq=self.seq + 2)
        self.assertNotIn(("text", "second"), self.backend.events)
        self.send(rm.TEXT, b"first")
        self.send(rm.TEXT, b"second")
        self.assertEqual(self.backend.events[-2:], [("text", "first"), ("text", "second")])

    def test_scroll_keys_and_timeout(self):
        self.connect()
        self.send(rm.MOVE, struct.pack("<hhh", 0, 0, 60))
        self.send(rm.STATE_CHANGE, bytes([2, 1]))
        self.send(rm.KEY, bytes([4]))
        self.send(rm.CLICK, bytes([2]))
        self.r.tick(10.5)
        self.assertIn(("key", "up", True), self.backend.events)
        self.r.tick(14.1)
        self.assertIsNone(self.r.peer)
        self.assertEqual(self.r.buttons, 0)
        self.assertEqual(self.r.keys, 0)
        self.assertIn(("scroll", 60), self.backend.events)
        self.assertIn(("button", "right", False), self.backend.events)
        self.assertIn(("key", "up", False), self.backend.events)
        # A timed-out session cannot resume and press stale buttons.
        reply = self.send(rm.STATE_CHANGE, bytes([1, 0]))
        self.assertEqual(rm.ACK.unpack(reply[0])[-1], 2)

    def test_client_lock_and_restart(self):
        self.connect()
        reply = self.send(rm.HEARTBEAT, addr=("192.168.1.51", 50000))
        self.assertEqual(rm.ACK.unpack(reply[0])[-1], 1)
        self.send(rm.STATE_CHANGE, bytes([1, 0]))
        self.send(rm.BYE)
        self.assertEqual(self.r.buttons, 0)
        self.assertIsNone(self.r.peer)
        old = rm.encode(rm.HEARTBEAT, 999, 1, instance=self.r.instance ^ 1)
        self.assertEqual(rm.ACK.unpack(self.r.handle(old, self.addr, 10)[0])[-1], 2)
        self.assertEqual(self.r.handle(rm.DISCOVER, ("8.8.8.8", 1234), 10), [])

    def test_windows_input(self):
        captured = []

        def fake(count, array, size):
            self.assertEqual(size, 40 if ctypes.sizeof(ctypes.c_void_p) == 8 else 28)
            for i in range(count):
                e = array[i]
                if e.type == 0:
                    captured.append(("m", e.mi.dx, e.mi.dy, e.mi.mouseData, e.mi.dwFlags))
                else:
                    captured.append(("k", e.ki.wVk, e.ki.wScan, e.ki.dwFlags))
            return count

        w = rm.WindowsBackend(send_input=fake)
        w.move(-4, 7)
        for i in range(3):
            w.button(i, True)
            w.button(i, False)
        w.scroll(-120)
        for key in rm.KEYS:
            w.key(key, True)
            w.key(key, False)
        w.text("A😀\n")
        self.assertEqual(captured[0], ("m", -4, 7, 0, 1))
        self.assertEqual([e[-1] for e in captured[1:7]], [2, 4, 8, 16, 32, 64])
        self.assertEqual(captured[7], ("m", 0, 0, (-120) & 0xFFFFFFFF, 0x800))
        self.assertEqual([e[1] for e in captured[8:18:2]], [0x26, 0x28, 0x25, 0x27, 0x0D])
        self.assertEqual(captured[18:24], [
            ("k", 0, ord("A"), 4), ("k", 0, ord("A"), 6),
            ("k", 0, 0xD83D, 4), ("k", 0, 0xD83D, 6),
            ("k", 0, 0xDE00, 4), ("k", 0, 0xDE00, 6)])
        self.assertEqual(captured[24], ("k", 0x0D, 0, 0))


class UdpTests(unittest.TestCase):
    def test_live_receiver(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        script = Path(__file__).with_name("remote_mouse_pc.py")
        proc = subprocess.Popen(
            [sys.executable, str(script), "--dry-run", "--bind", "127.0.0.1", "--port", str(port)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            startup = []
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                line = proc.stdout.readline()
                startup.append(line)
                if "Listening on UDP" in line or not line:
                    break
            self.assertTrue(any("Listening on UDP" in line for line in startup), startup)
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.settimeout(2)
                dest = ("127.0.0.1", port)
                s.sendto(rm.DISCOVER, dest)
                self.assertEqual(s.recvfrom(2048)[0],
                                 rm.HELLO + socket.gethostname().encode())
                s.sendto(rm.encode(rm.HEARTBEAT, 42, 1), dest)
                ack = rm.ACK.unpack(s.recvfrom(2048)[0])
                instance = ack[3]
                s.sendto(rm.encode(rm.MOVE, 42, 2, struct.pack("<hhh", 3, 4, 0), instance), dest)
                text = rm.encode(rm.TEXT, 42, 1, "Hello from 3DS".encode(), instance)
                s.sendto(text, dest)
                self.assertEqual(rm.ACK.unpack(s.recvfrom(2048)[0])[2], 1)
                s.sendto(text, dest)
                self.assertEqual(rm.ACK.unpack(s.recvfrom(2048)[0])[2], 1)
                s.sendto(rm.encode(rm.BYE, 42, 2, instance=instance), dest)
                self.assertEqual(rm.ACK.unpack(s.recvfrom(2048)[0])[2], 2)
        finally:
            proc.terminate()
            output, _ = proc.communicate(timeout=5)
        self.assertEqual(output.count("Hello from 3DS"), 1, output)
        self.assertIn("('move', 3, 4)", output)


if __name__ == "__main__":
    unittest.main(verbosity=2)
