"""Runs the PC connector against the 3DS app's real server code (host.exe) on a pretend SD card.
usage: python test_all.py <host.exe> [T or Library]     (uses port 4950 on this PC only, or POCKETPOST_PORT)"""
import io, atexit
import json
import os
import random
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

HOST = os.path.abspath(sys.argv.pop(1))
BOX = Path(tempfile.mkdtemp(prefix="pocketpost-test-"))
os.environ.update(POCKETPOST_CONFIG=str(BOX / "pair.json"), POCKETPOST_DOWNLOADS=str(BOX / "got"))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "pc"))
import pocket_post as pp  # noqa: E402

DEV = BOX / "console"
ELF = Path(__file__).resolve().parent.parent / "3ds/build/PocketPost.elf"
SD = DEV / "sd"
GAME = 0x000400000F700100


def cia(tid=GAME, content=300_000, other=None, cut=0):
    up = lambda b: b + b"\0" * (-len(b) % 64)
    tik = bytearray(0x350); tmd = bytearray(0xB64)
    struct.pack_into(">I", tik, 0, 0x10004); struct.pack_into(">Q", tik, 0x140 + 0x9C, tid)
    struct.pack_into(">I", tmd, 0, 0x10004); struct.pack_into(">Q", tmd, 0x140 + 0x4C, other or tid)
    head = bytearray(0x2020)
    struct.pack_into("<IHHIIIIQ", head, 0, 0x2020, 0, 0, 0xA00, len(tik), len(tmd), 0, content)
    d = up(bytes(head)) + up(b"c" * 0xA00) + up(bytes(tik)) + up(bytes(tmd)) + random.Random(1).randbytes(content)
    return d[:len(d) - cut]


def start():
    p = subprocess.Popen([HOST, "serve", str(DEV)], cwd=BOX)
    atexit.register(p.kill)             # never leave it running, even if a test breaks
    for _ in range(100):
        if pp.is_pocketpost("127.0.0.1"):
            return p
        time.sleep(.05)
    raise SystemExit("the test server did not start")


def mark(name, on=True):
    (DEV / name).write_text("x") if on else (DEV / name).unlink(missing_ok=True)


class T(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for d in ("sd/cias", "sd/luma/dumps/arm11", "sd/luma/screenshots", "sd/Nintendo 3DS/x", "titles", "saves"):
            (DEV / d).mkdir(parents=True)
        (SD / "boot.firm").write_bytes(b"firm")
        (SD / "luma/config.ini").write_text("keep")
        cls.p = start()
        pp.locate = lambda cfg=None, app=pp.POST: "127.0.0.1" if app == pp.POST else None
        cls.pair()

    @classmethod
    def pair(cls):
        time.sleep(.1)
        pp.pair_3ds((DEV / "code.txt").read_text(), "127.0.0.1")

    @classmethod
    def tearDownClass(cls):
        mark("quit"); cls.p.wait(10); shutil.rmtree(BOX)

    def tearDown(self):
        for n in ("refuse", "no-overwrite", "no-threads", "full", "saves-broken", "press-b", "press-x", "say-no", "card", "card-ds"):
            mark(n, False)

    def no(self, words, fn, *a, **k):
        with self.assertRaises(pp.Problem) as e:
            fn(*a, **k)
        self.assertIn(words, str(e.exception))

    def file(self, name, data=b"hello"):
        p = BOX / name; p.write_bytes(data); return str(p)

    # ---- pairing and signatures
    def test_pairing_wrong_code_and_no(self):
        code = (DEV / "code.txt").read_text(); wrong = "000000" if code != "000000" else "111111"
        for _ in range(5):
            self.no("isn't the code", pp.pair_3ds, wrong, "127.0.0.1")
        time.sleep(.1); self.assertNotEqual((DEV / "code.txt").read_text(), code)
        mark("say-no"); self.no("not accepted", pp.pair_3ds, (DEV / "code.txt").read_text(), "127.0.0.1")
        pp.status()

    def test_pairing_maths_matches(self):
        out = subprocess.run([HOST, "unit"], capture_output=True, text=True).stdout
        points = [l.split()[1:] for l in out.splitlines() if l.startswith("point ")]
        self.assertEqual(len(points), 200); self.assertIn("unit checks passed", out)
        for code, p in points: self.assertEqual(pp.code_point(code).hex(), p)

    def test_pairing_never_sends_the_key(self):
        old = pp.load(); seen = []; send, make = socket.socket.sendall, socket.socket.makefile
        class Tap:
            def __init__(s, f): s.f = f
            def readline(s, *a): b = s.f.readline(*a); seen.append(b); return b
            def read(s, *a): b = s.f.read(*a); seen.append(b); return b
            def __getattr__(s, n): return getattr(s.f, n)
        def spy(s, d, *a): seen.append(bytes(d)); return send(s, d, *a)
        socket.socket.sendall, socket.socket.makefile = spy, lambda s, *a, **k: Tap(make(s, *a, **k))
        code = (DEV / "code.txt").read_text()
        try: pp.pair_3ds(code, "127.0.0.1")
        finally: socket.socket.sendall, socket.socket.makefile = send, make
        heard = b"".join(seen); self.assertIn(b"proof", heard); self.assertIn(pp.load()["id"].encode(), heard)
        self.assertNotIn(pp.load()["key"].encode(), heard); self.assertNotIn(b"code=", heard); self.assertNotEqual(old["key"], pp.load()["key"])
        pp.status()

    def test_pairing_abuse(self):
        ask = lambda **q: pp.request("127.0.0.1", "POST", "/pair", q)
        self.no("start again", ask, proof="00" * 32, name="x")
        self.no("not valid", ask, y="00" * 32)
        self.no("older than", ask, code="123456", name="x")
        ask(y=pp.x25519(b"k" * 32, pp.code_point("1")).hex())
        self.no("isn't the code", ask, proof="00" * 32, name="x"); self.no("start again", ask, proof="00" * 32, name="x")
        cfg = pp.load(); real = pp.request
        def fake(a, m, path, q=None, **k):
            r = real(a, m, path, q, **k)
            return dict(r, proof="00" * 32) if "proof" in r else r
        pp.request = fake
        try: time.sleep(.1); self.no("Something other", pp.pair_3ds, (DEV / "code.txt").read_text(), "127.0.0.1")
        finally: pp.request = real
        self.assertEqual({k: cfg[k] for k in ("id", "key")}, {k: pp.load()[k] for k in ("id", "key")}); pp.status()

    def raw(self, text):
        with socket.create_connection(("127.0.0.1", pp.PORT), 5) as s:
            s.settimeout(8); s.sendall(text); out = b""
            while True:
                try: b = s.recv(4096)
                except OSError: break
                if not b: break
                out += b
            return out

    def test_unsigned_forged_and_replayed(self):
        self.assertIn(b" 401 ", self.raw(b"POST /delete?path=/cias HTTP/1.1\r\n\r\n"))
        self.assertTrue((SD / "cias").exists())
        sent = []; real = socket.socket.sendall
        def spy(s, d, *a): sent.append(bytes(d)); return real(s, d, *a)
        socket.socket.sendall = spy
        try: pp.make_folder("/once")
        finally: socket.socket.sendall = real
        req = next(d for d in sent if b"/mkdir" in d)
        (SD / "once").rmdir()
        self.assertIn(b" 401 ", self.raw(req)); self.assertFalse((SD / "once").exists())
        cfg = pp.load(); cfg["_count"] = 1 << 60
        bad = dict(cfg, key="00" * 32)
        self.no("doesn't recognise", pp.request, "127.0.0.1", "GET", "/status", pairing=bad)

    def test_replay_after_restart(self):
        sent = []; real = socket.socket.sendall
        def spy(s, d, *a): sent.append(bytes(d)); return real(s, d, *a)
        socket.socket.sendall = spy
        try: pp.make_folder("/restart")
        finally: socket.socket.sendall = real
        req = next(d for d in sent if b"/mkdir" in d); (SD / "restart").rmdir()
        mark("quit"); type(self).p.wait(10); mark("quit", False); type(self).p = start()
        self.assertIn(b" 401 ", self.raw(req)); self.assertFalse((SD / "restart").exists())
        self.assertIn("Battery 84%", pp.status())       # the pairing itself survives

    def test_panda_stays_awake(self):
        for kind, ms in (("race", "900"), ("idle", "900")):
            self.assertIn("Ready for the next delivery", subprocess.run([HOST, "ui", kind, ms], capture_output=True, text=True, cwd=BOX).stdout)

    def test_patient_when_it_misses_a_knock(self):
        real, missed = socket.create_connection, []
        def flaky(*a, **k):
            if len(missed) < 2: missed.append(1); raise OSError("no")
            return real(*a, **k)
        socket.create_connection = flaky
        try: self.assertIn("Battery", pp.status())
        finally: socket.create_connection = real
        self.assertEqual(len(missed), 2)

    def test_dropped_line_repeats_reads_only(self):
        real, asked = pp.Reply, []
        class Cut(real):
            def __init__(self, s):
                asked.append(1)
                if len(asked) == 1: raise ConnectionResetError("cut")
                super().__init__(s)
        pp.Reply = Cut
        try:
            pp.status(); self.assertGreater(len(asked), 1)
            asked.clear(); self.no("dropped", pp.make_folder, "/cut-test"); self.assertEqual(len(asked), 1)
        finally: pp.Reply = real

    def test_answer_cut_short_is_read_again(self):
        real, cut = pp.Reply.json, []
        def flaky(r):
            if not cut: cut.append(1); raise ConnectionResetError("cut")
            return real(r)
        pp.Reply.json = flaky
        try: self.assertIn("Battery", pp.status()); self.assertTrue(cut)
        finally: pp.Reply.json = real

    def test_download_starts_again_after_a_drop(self):
        real, cut = pp.call, []
        def flaky(m, path, params=None, sink=None, **k):
            if sink and not cut: cut.append(1); sink.write(b"half"); raise pp.Dropped("cut")
            return real(m, path, params, sink=sink, **k)
        (SD / "cias/again.bin").write_bytes(b"whole file"); pp.call = flaky
        try: self.assertEqual(pp.fetch("/cias/again.bin", BOX / "again.bin").read_bytes(), b"whole file"); self.assertTrue(cut)
        finally: pp.call = real; (SD / "cias/again.bin").unlink()

    def test_rubbish_requests(self):
        for t in (b"\r\n\r\n", b"GET\r\n\r\n", b"GET " + b"a" * 5000, b"GET /files?path=%zz HTTP/1.1\r\nContent-Length: -4\r\n\r\n", b"\0" * 100 + b"\r\n\r\n"):
            self.raw(t)
        pp.status()

    # ---- files
    def test_files_round_trip(self):
        data = random.Random(2).randbytes(3_000_001)
        pp.upload_file(self.file("a.bin", data), "/cias/été & co.bin")
        self.assertIn("été & co.bin  (3.0 MB)", pp.list_files("/cias"))
        got = pp.download_file("/cias/été & co.bin").removeprefix("Saved to ")
        self.assertEqual(Path(got).read_bytes(), data)
        self.no("already exists on the PC", pp.download_file, "/cias/été & co.bin", got)
        self.assertIn("(2)", pp.download_file("/cias/été & co.bin"))
        self.no("already exists", pp.upload_file, self.file("b.bin", b"new"), "/cias/été & co.bin")
        self.assertEqual((SD / "cias" / "été & co.bin".encode().decode("mbcs")).stat().st_size, len(data))
        pp.upload_file(self.file("b.bin", b"new"), "/cias/été & co.bin", True)
        self.assertEqual((SD / "cias" / "été & co.bin".encode().decode("mbcs")).read_bytes(), b"new")
        pp.move_file("/cias/été & co.bin", "/cias/moved.bin"); self.assertIn("/cias/moved.bin", pp.search_files("MOVED"))
        self.no("folder", pp.upload_file, self.file("b.bin"), "/nowhere/x")
        self.assertFalse((SD / "3ds/PocketPost/incoming.part").exists())
        pp.upload_file(self.file("empty", b""), "/cias/empty"); pp.delete_file("/cias/empty")

    def test_many_files_page(self):
        d = SD / "many"; d.mkdir()
        for i in range(451): (d / f"f{i}").touch()
        self.assertIn("451 items", pp.list_files("/many")); self.assertEqual(len(set(pp.list_files("/many").splitlines())), 452)
        self.no("451 files", pp.delete_file, "/many"); self.assertTrue((d / "f450").exists())
        self.assertIn("451 files", pp.delete_file("/many", True)); self.assertFalse(d.exists())

    def test_protected(self):
        for p in ("/boot.firm", "/BOOT.FIRM", "/luma", "/luma/config.ini", "/Nintendo 3DS", "/NINTEN~1", "/", "/3ds", "/3ds/PocketPost/pairs.txt"):
            self.no("protected", pp.delete_file, p, True)
            self.no("protected", pp.upload_file, self.file("x"), p, True)
            if p != "/": self.no("protected", pp.move_file, p, "/gone")
        self.no("full SD card path", pp.delete_file, "/cias/../boot.firm")

    def test_switches(self):            # the two powerful switches: only a press on the 3DS turns one on
        x = self.file("sw.bin", b"new"); (SD / "luma").mkdir(exist_ok=True); (SD / "gm9").mkdir(exist_ok=True); f = SD / "boot.firm"; was = f.read_bytes() if f.exists() else None; f.write_bytes(b"old")
        self.assertIn("Start-up files: off", pp.show_switches()); self.assertIn("Set the clock: off", pp.show_switches()); self.assertNotIn("UNLOCKED", pp.status())
        self.no("Start-up files switch", pp.upload_file, x, "/luma/sw-test.ini", True); self.no("never changes", pp.upload_file, x, "/Nintendo 3DS/a", True); self.no("switched off", pp.set_clock)
        self.no("switched off", pp.call, "POST", "/clock", {"ms": pp.pc_clock()}); self.no("no switch", pp.call, "POST", "/allow", {"what": "titles", "on": 1}); self.no("boot and clock", pp.set_switch, "titles", True)
        mark("say-no"); self.no("wasn't allowed", pp.set_switch, "boot", True); mark("say-no", False); self.assertIn("Start-up files: off", pp.show_switches())
        self.assertIn("unlocked", pp.set_switch("boot", True)); self.assertIn("UNLOCKED on the 3DS right now: start-up files.", pp.status()); self.assertIn("Start-up files: ON", pp.show_switches())
        pp.upload_file(x, "/luma/sw-test.ini", True); pp.make_folder("/gm9/scripts"); pp.upload_file(x, "/gm9/scripts/a.gm9"); pp.upload_file(x, "/boot.firm", True); pp.move_file("/gm9/scripts/a.gm9", "/gm9/scripts/b.gm9")
        self.assertEqual((SD / "boot.firm").read_bytes(), b"new"); self.assertEqual((SD / "luma/sw-test.ini").read_bytes(), b"new")
        self.no("only ever replaces", pp.delete_file, "/boot.firm"); self.no("only ever replaces", pp.delete_file, "/BOOT.FIRM"); self.no("only ever replaces", pp.move_file, "/boot.firm", "/old.firm"); self.no("only ever replaces", pp.delete_file, "/luma", True)
        for p in ("/Nintendo 3DS", "/Nintendo 3DS/a", "/", "/3ds", "/3ds/PocketPost/pairs.txt"):     # these stay shut whatever the switch says
            self.no("never changes", pp.delete_file, p, True); self.no("never changes", pp.upload_file, x, p, True)
        self.no("switched off", pp.set_clock)           # one switch doesn't open the other
        pp.delete_file("/luma/sw-test.ini"); pp.delete_file("/gm9/scripts", True)
        self.assertIn("locked again", pp.set_switch("boot", False)); self.no("Start-up files switch", pp.upload_file, x, "/luma/sw-test.ini", True); self.no("protected", pp.delete_file, "/gm9", True)
        self.assertIn("unlocked", pp.set_switch("clock", True)); self.no("Start-up files switch", pp.upload_file, x, "/luma/sw-test.ini", True)
        self.no("2020 and 2099", pp.call, "POST", "/clock", {"ms": 5}); self.no("2020 and 2099", pp.call, "POST", "/clock", {"ms": 3155760000000}); self.no("2020 and 2099", pp.call, "POST", "/clock", {"ms": "soon"})
        mark("clock-stuck"); self.no("C8804478", pp.set_clock); mark("clock-stuck", False)
        before = pp.call("GET", "/clock")["now"]; self.assertIn("went from", pp.set_clock()); self.assertLess(abs(pp.call("GET", "/clock")["now"] - pp.pc_clock()), 5000); self.assertIn("matches this PC", pp.show_switches())
        pp.call("POST", "/clock", {"ms": before}); pp.set_switch("clock", False); self.no("switched off", pp.set_clock)
        mark("switch-boot")             # flipped on the 3DS's own Switches screen
        for _ in range(100):
            if pp.call("GET", "/status")["switches"]["boot"]: break
            time.sleep(.05)
        self.assertTrue(pp.call("GET", "/status")["switches"]["boot"]); pp.set_switch("boot", False); self.assertEqual(pp.call("GET", "/status")["switches"], {"boot": False, "clock": False})
        f.write_bytes(was) if was is not None else f.unlink()
        self.no("never sent", pp.download_file, "/3ds/PocketPost/pairs.txt")
        self.assertEqual((SD / "boot.firm").read_bytes(), b"firm"); self.assertTrue((SD / "luma/config.ini").exists())

    def test_full_card(self):
        mark("full"); self.no("free space", pp.upload_file, self.file("x"), "/cias/full"); self.no("free space", pp.install_cia, self.file("g.cia", cia()))

    # ---- titles
    def tid(self, n): return f"{GAME + n * 256:016x}"
    def have(self, n): return (DEV / "titles" / self.tid(n)).exists()
    def save(self, n, **files):
        d = DEV / "saves" / self.tid(n); d.mkdir(exist_ok=True)
        for k, v in files.items(): (d / k).write_text(v)
        return d

    def test_install(self):
        f = self.file("g.cia", cia(GAME + 256))
        self.assertIn(self.tid(1), pp.install_cia(f)); self.assertTrue(self.have(1))
        self.assertEqual((DEV / "titles" / self.tid(1)).read_bytes(), Path(f).read_bytes())
        self.no("already installed", pp.install_cia, f); self.assertIn("over the old", pp.install_cia(f, True))
        shutil.copy(f, SD / "cias/sd.cia"); self.assertIn("over the old", pp.install_from_sd("/cias/sd.cia", True))
        self.assertIn('Café "Test"', pp.list_titles(self.tid(1)))
        pp.install_and_launch(f); time.sleep(.2); self.assertEqual((DEV / "launched.txt").read_text(), self.tid(1))

    def test_replace_when_overwriting_is_refused(self):
        f = self.file("r.cia", cia(GAME + 7 * 256, 900_000)); pp.install_cia(f); self.save(7, main="mine")
        mark("no-overwrite"); said = pp.install_cia(f, True); self.assertTrue(self.have(7)); self.assertIn("removed first", said)
        self.assertEqual((SD / said.split(" in ")[-1][1:].rstrip(".") / "main").read_text(), "mine")
        self.assertEqual((DEV / "titles" / self.tid(7)).read_bytes(), Path(f).read_bytes())
        mark("saves-broken"); self.no("nothing was changed", pp.install_cia, f, True); self.assertTrue(self.have(7))
        mark("saves-broken", False); mark("no-overwrite", False); mark("refuse")
        self.no("while writing", pp.install_cia, f, True); self.assertTrue(self.have(7))     # overwriting keeps the old one

    def test_empty_save_is_not_a_backup(self):
        pp.install_cia(self.file("e.cia", cia(GAME + 9 * 256, 900_000))); self.save(9, x="1")
        for f in (DEV / "saves" / self.tid(9)).iterdir(): f.unlink()
        self.assertIn("nothing was backed up", pp.backup_save(self.tid(9)))
        self.assertIn("no backups", pp.list_save_backups(self.tid(9)))
        self.no("not uninstalled", pp.uninstall_title, self.tid(9)); self.assertTrue(self.have(9))
        pp.uninstall_title(self.tid(9), True); self.assertFalse(self.have(9))

    def test_without_helper_thread(self):
        mark("no-threads"); f = self.file("t.cia", cia(GAME + 8 * 256, 1_000_003)); pp.install_cia(f)
        self.assertEqual((DEV / "titles" / self.tid(8)).read_bytes(), Path(f).read_bytes())

    def test_install_refusals(self):
        self.no("system title", pp.install_cia, self.file("s.cia", cia(0x0004013000001502)))
        self.no("system title", pp.install_cia, self.file("s.cia", cia(0x0004001000021000)))
        self.no("different titles", pp.install_cia, self.file("s.cia", cia(GAME, other=0x0004013000001502)))
        self.no("replace itself", pp.install_cia, self.file("s.cia", cia(0x000400000F3C3000)))
        self.no("complete CIA", pp.install_cia, self.file("s.cia", cia(GAME + 512, cut=1000)))
        self.no("complete CIA", pp.install_cia, self.file("s.cia", b"x" * 900_000))
        mark("refuse"); self.no("0xD8E083FC", pp.install_cia, self.file("s.cia", cia(GAME + 512, 5_000_000))); mark("refuse", False)
        mark("press-b"); self.no("Stopped on the 3DS", pp.install_cia, self.file("s.cia", cia(GAME + 512, 60_000_000)))
        self.assertFalse(self.have(2)); self.assertFalse((DEV / "cia.tmp").exists())

    def test_dropped_install(self):
        cfg = pp.load(); d = cia(GAME + 768, 4_000_000)
        class Short:
            n = 0
            def read(self, k):
                Short.n += 1
                if Short.n > 3: raise KeyboardInterrupt
                return d[:k]
        with self.assertRaises(KeyboardInterrupt):
            pp.request("127.0.0.1", "POST", "/install", {"name": "x"}, pairing=cfg, body=Short(), size=len(d))
        pp.store(cfg); time.sleep(.5); pp.status()
        self.assertFalse(self.have(3)); self.assertFalse((DEV / "cia.tmp").exists())

    def slow(self, name, tid, size=60_000_000):
        """An install running in the background, and where its answer will be."""
        d, out = cia(tid, size), []
        p = self.file(name, d)

        def go():
            try: out.append(pp.install_cia(str(p)))
            except Exception as e: out.append(e)
        t = threading.Thread(target=go, daemon=True)
        return d, out, t

    def until(self, state):
        for _ in range(300):
            t = pp.transfer()
            if t and t["state"] == state: return t
            time.sleep(.03)
        self.fail(f"never {state}")

    def whole(self, tid, d): self.assertEqual((DEV / "titles" / f"{tid:016x}").read_bytes(), d)

    def test_pause_and_carry_on(self):
        d, out, t = self.slow("p.cia", GAME + 0x91000)
        mark("press-x"); t.start(); at = self.until("paused")
        self.assertTrue(0 < at["got"] < at["total"] == len(d), at)
        self.no("in the middle of receiving p.cia", pp.list_files, "/"); self.assertIn("Battery", pp.status())
        time.sleep(1.5); self.assertEqual(pp.transfer()["got"], at["got"]); self.assertFalse(out)
        self.assertRegex(pp.resume_transfer(), "Carrying on|finished"); t.join(30)
        self.assertIn("Installed p.cia", str(out)); self.whole(GAME + 0x91000, d); self.assertFalse(pp.UNFINISHED.exists()); self.assertIsNone(pp.transfer())

    def test_stop_while_paused(self):
        d, out, t = self.slow("q.cia", GAME + 0x91100)
        mark("press-x"); t.start(); self.until("paused"); pp.stop_transfer(); t.join(30)
        self.assertIn("Stopped on the 3DS", str(out)); self.assertFalse((DEV / "titles" / f"{GAME + 0x91100:016x}").exists()); self.assertFalse((DEV / "cia.tmp").exists())
        self.no("Nothing is waiting", pp.resume_transfer); self.no("Nothing that can be paused", pp.pause_transfer); self.assertIn("cias", pp.list_files("/"))

    def cutting(self, after):
        real, cut = socket.create_connection, []

        class Weak(socket.socket):
            sent = 0
            def sendall(self, b, *a):
                self.sent += len(b)
                if self.sent > after and len(cut) < 3:
                    cut.append(1); self.shutdown(socket.SHUT_RDWR); raise ConnectionResetError("cut")
                return super().sendall(b, *a)

        def connect(*a, **k):
            s = real(*a, **k); w = Weak(s.family, s.type, s.proto, fileno=s.detach()); return w
        return real, connect, cut

    def test_dropped_line_carries_on_by_itself(self):
        d = cia(GAME + 0x91200, 40_000_000); p = self.file("w.cia", d); real, connect, cut = self.cutting(9_000_000)
        socket.create_connection = connect
        try: self.assertIn("Installed w.cia", pp.install_cia(str(p)))
        finally: socket.create_connection = real
        self.assertEqual(len(cut), 3); self.whole(GAME + 0x91200, d)
        big = self.file("w.bin", random.Random(5).randbytes(30_000_000)); real, connect, cut = self.cutting(7_000_000)
        socket.create_connection = connect
        try: pp.upload_file(str(big), "/cias/w.bin")
        finally: socket.create_connection = real
        self.assertEqual(len(cut), 3); self.assertEqual((SD / "cias/w.bin").read_bytes(), Path(big).read_bytes())

    def test_another_chat_finishes_it(self):
        d = cia(GAME + 0x91300, 60_000_000); p = self.file("x.cia", d); mark("press-x")
        c = subprocess.Popen([sys.executable, pp.__file__, "install_cia", f"local_path={p}"], stdout=subprocess.DEVNULL)
        self.until("paused"); c.kill(); c.wait()
        before = pp.QUIET; pp.QUIET = 1
        try: self.assertIn("Finished x.cia", pp.resume_transfer())
        finally: pp.QUIET = before
        self.whole(GAME + 0x91300, d)
        p2 = self.file("y.cia", cia(GAME + 0x91400, 60_000_000)); mark("press-x")
        c = subprocess.Popen([sys.executable, pp.__file__, "install_cia", f"local_path={p2}"], stdout=subprocess.DEVNULL)
        self.until("paused"); c.kill(); c.wait(); Path(p2).write_bytes(b"different")
        self.no("has changed since", pp.resume_transfer); pp.stop_transfer(); time.sleep(.5); self.assertIsNone(pp.transfer())

    def test_lost_answer_is_asked_for_again(self):
        d = cia(GAME + 0x91500, 3_000_000); p = self.file("z.cia", d); real, cut = pp.Reply.json, []

        def weak(r):
            a = real(r)
            if "id" in a and not cut: cut.append(1); raise ConnectionResetError("cut")
            return a
        pp.Reply.json = weak
        try: self.assertIn("Installed z.cia", pp.install_cia(str(p))); self.assertTrue(cut)
        finally: pp.Reply.json = real

    def test_queue_shows_on_the_console(self):
        now = time.time(); e = {"id": "a", "task": "x", "minutes": 5, "until": now + 300, "used": now, "beat": now, "live": False, "asked": True}
        pp.QUEUE.write_text(json.dumps({"turns": [{**e, "n": 1, "name": "Racing", "since": now, "busy": "installing"}, {**e, "n": 2, "id": "b", "name": "Garden", "task": "back up", "since": 0, "busy": ""}], "notes": [], "next": 3}))
        pp.tell_console(); time.sleep(.1); self.assertEqual((DEV / "queue.txt").read_text().split("\n"), ["Racing: installing", "Garden: back up, 5 min", ""])
        pp.QUEUE.unlink(); pp.QUEUE.write_text(json.dumps({"turns": [], "notes": [], "next": 3, "shown": "old"})); pp.tell_console(); time.sleep(.1); self.assertEqual((DEV / "queue.txt").read_text(), ""); pp.QUEUE.unlink()

    def test_names_are_kept(self):
        (DEV / "titles" / self.tid(40)).touch(); (DEV / "titles" / self.tid(41)).touch(); name = lambda n: next(t["name"] for t in pp.titles()[0] if t["id"] == self.tid(n)); kept = SD / "3ds/PocketPost/names.bin"
        try:
            was = name(40); self.assertTrue(kept.exists()); mark("new-names"); self.assertEqual(name(40), was)                 # remembered, so the title wasn't opened again
            pp.install_cia(self.file("n.cia", cia(int(self.tid(40), 16))), True); self.assertEqual((name(40), name(41)), ("Renamed", was))       # an install from here is read again, and only that one
            mark("newer-titles"); self.assertEqual(name(41), "Renamed"); self.no("protected", pp.delete_file, "/3ds/PocketPost/names.bin")
        finally:
            mark("new-names", False); mark("newer-titles", False)

    def test_saves(self):
        (DEV / "titles" / self.tid(4)).touch(); d = self.save(4, main="one"); (d / "sub").mkdir(); (d / "sub/x").write_text("deep")
        pp.backup_save(self.tid(4)); first = pp.list_save_backups(self.tid(4)).splitlines()[0]
        self.assertEqual((SD / first[1:] / "sub/x").read_text(), "deep")
        self.save(4, main="two", extra="junk")
        said = pp.restore_save(self.tid(4), first)
        self.assertEqual((d / "main").read_text(), "one"); self.assertFalse((d / "extra").exists())
        self.assertEqual((SD / said.split(" in ")[-1][1:] / "main").read_text(), "two")
        self.no("no backup folder", pp.restore_save, self.tid(4), "/3ds/PocketPost-saves/none")
        (SD / "hollow").mkdir(); self.no("no save files", pp.restore_save, self.tid(4), "/hollow"); self.assertEqual((d / "main").read_text(), "one")

    def test_uninstall(self):
        (DEV / "titles" / self.tid(5)).touch(); self.save(5, main="precious")
        mark("saves-broken"); self.no("not uninstalled", pp.uninstall_title, self.tid(5)); self.assertTrue(self.have(5)); mark("saves-broken", False)
        said = pp.uninstall_title(self.tid(5)); self.assertFalse(self.have(5))
        self.assertEqual((SD / said.split(" in ")[-1][1:] / "main").read_text(), "precious")
        (DEV / "titles" / self.tid(6)).touch(); self.assertIn("no save", pp.uninstall_title(self.tid(6)))
        (DEV / "titles/0004013000001502").touch(); self.no("system title", pp.uninstall_title, "0004013000001502")
        (DEV / "titles/000400000f3c3000").touch(); self.no("uninstall itself", pp.uninstall_title, "000400000f3c3000")
        self.no("not installed", pp.uninstall_title, self.tid(60))

    # ---- extras
    def test_patches(self):
        src = BOX / "patch"; (src / "romfs/a").mkdir(parents=True); (src / "code.ips").write_bytes(b"PATCH"); (src / "romfs/a/b.bin").write_bytes(b"b")
        pp.add_patch(self.tid(1), str(src)); self.assertEqual((SD / "luma/titles" / self.tid(1).upper() / "romfs/a/b.bin").read_bytes(), b"b")
        self.no("already exists", pp.add_patch, self.tid(1), str(src)); pp.add_patch(self.tid(1), str(src), True)
        self.assertEqual(pp.list_patches(), self.tid(1).upper()); pp.remove_patch(self.tid(1)); self.assertEqual(pp.list_patches(), "There are no game patches.")

    def test_see_and_play(self):
        t, d = self.tid(2), SD / "luma/plugins"; (DEV / "titles" / t).write_text("x"); f = d / t.upper() / "PocketPost.3gx"
        self.assertIn("None yet", pp.seen_games()); self.assertIn("Turned on", pp.see_and_play(t, True)); self.assertEqual(f.stat().st_size, 5000); self.assertIn(t, pp.seen_games())
        pp.see_and_play(t, True); mark("no-loader"); self.assertIn("loader is off", pp.see_and_play(t, "on")); self.assertIn("loader is off", pp.seen_games()); mark("no-loader", False)
        keep = f.parent / "notes.txt"; keep.write_text("mine"); pp.see_and_play(t, False); self.assertFalse(f.exists()); self.assertTrue(keep.exists()); keep.unlink()
        pp.see_and_play(t, True); pp.see_and_play(t, False); self.assertFalse(f.parent.exists()); pp.see_and_play(t, False)
        f.parent.mkdir(); other = f.parent / "Cheats.3GX"; other.write_text("theirs"); self.no("someone else's", pp.see_and_play, t, True); self.assertIn("another plugin", pp.seen_games())
        pp.see_and_play(t, False); self.assertEqual(other.read_text(), "theirs"); shutil.rmtree(f.parent)
        self.no("not an installed", pp.see_and_play, self.tid(77), True); self.no("only goes in games", pp.see_and_play, "000400000f3c3000", True); self.no("only goes in games", pp.see_and_play, "0004000e00030800", True)
        self.no("true or false", pp.see_and_play, t, "maybe"); (DEV / "titles" / t).unlink()

    def test_plugins_are_updated(self):
        t = self.tid(2).upper(); d = SD / "luma/plugins" / t; d.mkdir(parents=True); old = d / "PocketPost.3gx"; old.write_bytes(b"old"); (d.parent / "readme").mkdir(); stamp = d / "x.txt"; stamp.write_text("same")
        mark("quit"); type(self).p.wait(10); mark("quit", False); type(self).p = start(); pp.SESSIONS.clear()
        self.assertEqual(old.stat().st_size, 5000); self.assertEqual(stamp.read_text(), "same"); self.assertFalse(list((d.parent / "readme").iterdir())); shutil.rmtree(d); (d.parent / "readme").rmdir()

    def test_screenshots(self):
        w, h = 5, 2; row = bytes(range(15)) + b"\0"
        bmp = b"BM" + struct.pack("<IHHI", 54 + 32, 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, 32, 0, 0, 0, 0) + row * 2
        (SD / "luma/screenshots/shot_9.bmp").write_bytes(bmp); (SD / "luma/screenshots/shot_10.bmp").write_bytes(bmp)
        r = pp.screenshots(1); self.assertIn("shot_10", r[0]); self.assertTrue(r[1]["png"].startswith(b"\x89PNG")); self.assertEqual(len(pp.content(r)), 2)

    def test_crash(self):
        self.assertIn("no crash dumps", pp.latest_crash())
        regs = struct.pack("<20I", *range(0x100000, 0x100014)); extra = b"wander\0\0" + struct.pack("<Q", GAME)
        d = struct.pack("<2I", 0xDEADC0DE, 0xDEADCAFE) + struct.pack("<HHHHI", 2, 1, 11, 1, 3) + struct.pack("<5I", 40 + 80 + 8 + 16, 80, 8, 0, 16) + regs + b"\0" * 8 + extra
        (SD / "luma/dumps/arm11/crash_dump_00000002.dmp").write_bytes(d)
        t = pp.latest_crash(); self.assertIn("data abort", t); self.assertIn("wander", t); self.assertIn(f"{GAME:016x}", t); self.assertIn("core 1", t)
        self.assertIsNone(pp.read_crash(d[:60]))

    @unittest.skipUnless(ELF.is_file() and pp.find_tool("arm-none-eabi-addr2line"), "needs the console build")
    def test_crash_lines(self):
        p = pp.Program(str(ELF)); base, code = p.parts[0]
        call = next(base + i + 4 for i in range(0x4000, len(code), 4) if code[i + 3] == 0xEB and p.after_call(base + i + 4))
        def dump(pc, seen, far=0x10):
            r = [0] * 13 + [0x08000000, call, pc, 0x10, 0, 0, far]
            stack = struct.pack("<3I", 5, call, 0x12345678)
            return struct.pack("<2I", 0xDEADC0DE, 0xDEADCAFE) + struct.pack("<HHHHI", 2, 1, 11, 0, 3) + struct.pack("<5I", 40 + 80 + len(seen) + 12, 80, len(seen), 12, 0) + struct.pack("<20I", *r) + seen + stack
        pc = base + 0x4000
        t = pp.explain_crash(dump(pc, p.code(pc + 4 - 48, 48)), str(ELF))
        self.assertIn("matches this .elf", t); self.assertIn("Stopped in", t); self.assertIn("empty pointer", t); self.assertIn("called from", t)
        self.no("isn't the build", pp.explain_crash, dump(pc, b"\1" * 48), str(ELF))
        self.no("probably isn't the build", pp.explain_crash, dump(0x03000000, b"\1" * 48), str(ELF))
        self.assertIn("outside the program", pp.explain_crash(dump(0x20, b""), str(ELF)))
        self.no("names in", pp.Program, self.file("x.elf", b"nope"))
        server = subprocess.run([pp.find_tool("arm-none-eabi-nm"), str(ELF)], capture_output=True, text=True).stdout
        at = next(int(l.split()[0], 16) for l in server.splitlines() if l.endswith(" server_run"))
        self.assertRegex(p.places([at])[0], r"^server_run at server\.c:\d+$")

    def test_saves_to_pc(self):
        for n, name in ((20, "one"), (21, "two")):
            pp.install_cia(self.file(f"{name}.cia", cia(GAME + n * 256, 100_000)))
        self.save(20, main="first"); (DEV / "saves" / self.tid(20) / "deep").mkdir(); (DEV / "saves" / self.tid(20) / "deep/x").write_text("in")
        t = pp.save_backups_to_pc(self.tid(20)); self.assertIn("1 new or changed", t)
        mine = next((BOX / "got/saves").glob(f"*{self.tid(20)}*")); one = sorted(mine.iterdir())
        self.assertEqual([(one[0] / "main").read_text(), (one[0] / "deep/x").read_text()], ["first", "in"])
        self.assertIn("no backups", pp.list_save_backups(self.tid(20)))         # only the PC keeps it
        self.assertIn("0 new or changed, 0 unchanged", pp.save_backups_to_pc(self.tid(20)))
        self.assertIn("1 unchanged", pp.save_backups_to_pc(self.tid(20), again=True)); self.assertEqual(sorted(mine.iterdir()), one)
        self.save(20, main="second"); time.sleep(1.1)
        self.assertIn("1 new or changed", pp.save_backups_to_pc(self.tid(20), True, True)); self.assertEqual(len(list(mine.iterdir())), 2)
        self.assertNotIn("no backups", pp.list_save_backups(self.tid(20)))
        self.assertIn("1 with no save", pp.save_backups_to_pc(self.tid(21)))
        self.no("different game", pp.restore_save_from_pc, self.tid(21), str(one[0]))
        pp.restore_save_from_pc(self.tid(20), str(one[0])); self.assertEqual((DEV / "saves" / self.tid(20) / "main").read_text(), "first")
        was, pp.BUDGET = pp.BUDGET, -1
        try: self.assertIn("Paused with 1", pp.save_backups_to_pc(self.tid(20), again=True))
        finally: pp.BUDGET = was

    def test_storage_report(self):
        c = cia(GAME + 22 * 256, 1_200_000); pp.install_cia(self.file("s.cia", c))
        (SD / "cias/spare.cia").write_bytes(c); (SD / "cias/new.cia").write_bytes(cia(GAME + 23 * 256, 50_000)); (SD / "cias/copy.bin").write_bytes(c)
        t = pp.storage_report(); spare, other = t.split("Other installers")
        self.assertIn("/cias/spare.cia", spare.split("already installed")[1]); self.assertIn("/cias/new.cia  (not installed)", other); self.assertRegex(other, r"probably copies[^:]*:\n.*(spare|copy)")
        self.assertTrue((SD / "cias/spare.cia").exists()); self.assertNotIn("Nintendo 3DS/", t)
        for n in ("spare.cia", "new.cia", "copy.bin"): (SD / "cias" / n).unlink()

    def test_only_the_start_of_a_file(self):
        (SD / "cias/part.bin").write_bytes(bytes(range(256)) * 40)
        whole = io.BytesIO(); self.assertEqual(pp.call("GET", "/file", {"path": "/cias/part.bin", "length": 300}, sink=whole)["bytes"], 300)
        self.assertEqual(whole.getvalue(), (bytes(range(256)) * 2)[:300])
        self.assertEqual(pp.call("GET", "/file", {"path": "/cias/part.bin", "length": 99999999}, sink=io.BytesIO())["bytes"], 10240)
        (SD / "cias/part.bin").unlink()

    def test_memory_in_report(self):
        t = pp.storage_report(); self.assertIn("main part: 400.0 MB free of 900.0 MB", t); self.assertIn("9 of them DS ones", t)

    def test_storage_report_on_older_consoles(self):
        (SD / "cias/old.cia").write_bytes(cia(GAME + 25 * 256, 50_000))
        real, pp.brief_reads = pp.brief_reads, lambda st: False
        peek, pp.peek = pp.peek, None
        try: t = pp.storage_report()
        finally: pp.brief_reads, pp.peek = real, peek; (SD / "cias/old.cia").unlink()
        self.assertIn("/cias/old.cia  (not checked)", t); self.assertIn("0.2.2 or newer", t)
        self.assertEqual([real({"version": v}) for v in ("0.2.1", "0.2.2", "0.3.0", "")], [False, True, True, False])

    def test_same_size_roms_are_not_copies(self):
        (SD / "roms/more").mkdir(parents=True, exist_ok=True)
        for n, b in (("a.gba", 1), ("b.gba", 2), ("more/a.gba", 1)): (SD / "roms" / n).write_bytes(bytes([b]) * (1 << 20))
        t = pp.storage_report().split("probably copies")[1]
        self.assertIn("/roms/more/a.gba", t); self.assertNotIn("b.gba", t)
        for n in ("a.gba", "b.gba", "more/a.gba"): (SD / "roms" / n).unlink()

    def test_storage_report_out_of_time(self):
        (SD / "deep/er").mkdir(parents=True, exist_ok=True); (SD / "deep/er/far.cia").write_bytes(cia(GAME + 24 * 256, 50_000))
        was, pp.LOOK = pp.LOOK, 0
        try: t = pp.storage_report()
        finally: pp.LOOK = was; (SD / "deep/er/far.cia").unlink()
        self.assertIn("incomplete", t); self.assertIn("not checked", t); self.assertNotIn("unopened", pp.storage_report())

    def test_sync_screenshots(self):
        row = bytes(range(15)) + b"\0"; bmp = b"BM" + struct.pack("<IHHI", 86, 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, 5, 2, 1, 24, 0, 32, 0, 0, 0, 0) + row * 2
        (SD / "luma/screenshots/sync_1.bmp").write_bytes(bmp); (SD / "luma/screenshots/sync_bad.bmp").write_bytes(b"BMxx" * 20)
        t = pp.sync_screenshots(); self.assertIn("skipped sync_bad", t); out = BOX / "got/screenshots"
        self.assertTrue((out / "sync_1.png").read_bytes().startswith(b"\x89PNG")); self.assertIn("Copied 0 new", pp.sync_screenshots())
        self.assertEqual([p.name for p in out.iterdir() if p.suffix != ".png"], [])
        (SD / "luma/screenshots/sync_bad.bmp").unlink()

    # ---- 0.3.0
    def test_extra_data(self):
        t = f"{GAME:016x}"; (DEV / "titles" / t).touch(); d = DEV / "extra" / t; (d / "user").mkdir(parents=True); (d / "user/ghosts.bin").write_bytes(b"one")
        out = pp.backup_save(t, "extra"); self.assertIn("-extra", out); where = out.split(" to ")[1]
        (d / "user/ghosts.bin").write_bytes(b"later, longer"); self.no("other kind", pp.restore_save, t, where)
        self.assertIn("Restored 1", pp.restore_save(t, where, "extra")); self.assertEqual((d / "user/ghosts.bin").read_bytes(), b"one")
        shutil.rmtree(d); self.no("outside its save", pp.backup_save, t, "extra"); self.no("kind is", pp.backup_save, t, "junk")

    def test_card(self):
        self.no("no game card", pp.backup_save, kind="card"); self.assertIn("no game card", pp.game_card())
        mark("card-ds"); self.assertIn("DS game", pp.game_card()); self.no("DS game", pp.backup_save, kind="card"); mark("card-ds", False)
        mark("card"); self.assertIn("Card Game", pp.game_card()); d = DEV / "cards/0004000000ca4d00"; d.mkdir(parents=True); (d / "main").write_bytes(b"cart")
        where = pp.backup_save(kind="card").split(" to ")[1]; (d / "main").write_bytes(b"changed")
        self.no("isn't that title", pp.restore_save, f"{GAME:016x}", where, "card")
        pp.restore_save("0004000000ca4d00", where, "card"); self.assertEqual((d / "main").read_bytes(), b"cart")

    def test_gba_save(self):
        t = "000400000f7ff900"; (DEV / "titles" / t).touch(); mark("saves-broken"); self.no("C8804478", pp.backup_save, t)
        (DEV / "gba").mkdir(exist_ok=True); (DEV / "gba" / t).touch(); out = pp.backup_save(t); self.assertIn("raw", out); where = out.split(" to ")[1].split(". This")[0]
        self.assertEqual((SD / where[1:] / "gba-save.bin").stat().st_size, 512); self.no("not put back", pp.restore_save, t, where)
        self.no("can't put Game Boy", pp.uninstall_title, t); self.assertTrue((DEV / "titles" / t).exists())
        self.assertEqual(len(list((SD / "3ds/PocketPost-saves" / t).iterdir())), 3)

    def test_update_refusals(self):
        self.no("not Pocket Post", pp.update_pocket_post, self.file("no.cia", cia())); mark("refuse")
        self.no("unchanged", pp.update_pocket_post, self.file("up.cia", cia(0x000400000F3C3000)))
        self.assertFalse((SD / "3ds/PocketPost/update.cia").exists()); self.no("protected", pp.upload_file, self.file("x", b"x"), "/3ds/PocketPost/update.cia")

    def test_older_console_is_not_misled(self):
        was = pp.call; pp.call = lambda m, p, *a, **k: {"version": "0.2.3"} if p == "/status" else self.fail("asked anyway")
        try:
            self.no("0.3.0", pp.backup_save, f"{GAME:016x}", "extra"); self.no("FBI", pp.update_pocket_post, self.file("o.cia", b"x")); self.no("0.3.0", pp.game_card)
        finally: pp.call = was

    def test_speed(self):
        self.assertIn("MB/s", pp.wifi_speed())

    def test_sd_backup(self):
        d = SD / "bk"; (d / "in").mkdir(parents=True); (d / "a.txt").write_bytes(b"1"); (d / "in/con.txt").write_bytes(b"22"); (d / "empty").write_bytes(b"")
        self.assertIn("Copied 3", pp.backup_sd_card(folder="/bk")); out = BOX / "got/SD card/bk"
        self.assertEqual((out / "in/_con.txt").read_bytes(), b"22"); self.assertIn("Copied 0", pp.backup_sd_card(folder="/bk"))
        (d / "a.txt").write_bytes(b"new"); self.assertIn("Copied 1", pp.backup_sd_card(folder="/bk")); self.assertEqual((out / "a.txt").read_bytes(), b"new")
        self.assertEqual([p.read_bytes() for p in (BOX / "got/SD card older versions").rglob("a.txt")], [b"1"])
        whole = pp.backup_sd_card(); self.assertIn("up to date", whole); self.assertFalse((BOX / "got/SD card/3ds/PocketPost").exists()); self.assertFalse((BOX / "got/SD card/Nintendo 3DS").exists())
        shutil.rmtree(d)

    def test_steps_and_debug_script(self):
        self.assertEqual(pp.read_step("A")[0][:2], (4, 1)); self.assertEqual(pp.read_step("hold L+right 9")[0][:2], (9, 528)); self.assertEqual(pp.read_step("circle -150 20 5"), [(5, 0, -150, 20, 0, 0)]); self.assertEqual(pp.read_step("cstick -90 7 5"), [(5, 0, 0, 0, 0, 0, -90, 7)])
        for bad in ("jump", "hold A", "touch 400 1", "wait 0", "circle 999 0 5", "cstick 0 999 5", "wait x", "hold Q 5"): self.no("don't understand", pp.read_step, bad)
        s = pp.debug_script("C:\\a b\\g.elf", ["main", "game.c:12"], ["p->x[2]"], "1.2.3.4"); self.assertIn('file "C:/a b/g.elf"', s); self.assertIn("break game.c:12", s)
        for bad in ("$_shell(1)", "system(x)", "a\nshell dir", "(*f)(1)", "a;b", "a[0](1)"): self.no("plain variables", pp.debug_script, "g", [], [bad], "h")
        for bad in ("main\nshell x", "a b", "-x"): self.no("isn't a function", pp.debug_script, "g", [bad], [], "h")

    def test_message(self):
        pp.send_message("Hi! 100% cute & cosy"); self.no("1 to 160", pp.send_message, "é" * 100)

    def test_mcp(self):
        msgs = [{"id": 1, "method": "initialize", "params": {}}, {"method": "notifications/initialized"}, {"id": 2, "method": "tools/list"},
                {"id": 3, "method": "tools/call", "params": {"name": "delete_file", "arguments": {"path": "/boot.firm", "contents": "yes"}}},
                {"id": 4, "method": "nope"}, {"id": 5, "method": "tools/call", "params": {"name": "delete_file", "arguments": {}}}]
        p = subprocess.run([sys.executable, pp.__file__], input="junk\n" + "\n".join(map(json.dumps, msgs)) + "\n", capture_output=True, text=True, encoding="utf-8", timeout=20)
        r = {m["id"]: m for m in map(json.loads, p.stdout.splitlines())}
        self.assertEqual(set(r), {1, 2, 3, 4, 5}); self.assertEqual(len(r[2]["result"]["tools"]), len(pp.TOOLS))
        self.assertTrue(r[3]["result"]["isError"]); self.assertIn("true or false", r[3]["result"]["content"][0]["text"]); self.assertIn("error", r[4]); self.assertTrue(r[5]["result"]["isError"])

    def test_discovery(self):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(3); s.sendto(b"POCKETPOST?", ("127.0.0.1", pp.PORT))
        self.assertEqual(s.recvfrom(64)[0], b"POCKETPOST!"); s.close()


class Library(unittest.TestCase):
    """The helper library's real code in a pretend game, taking turns with the pretend console as on a real 3DS."""
    TID = "000400000f3c3200"

    @classmethod
    def setUpClass(cls):
        global DEV
        cls.box = Path(tempfile.mkdtemp(prefix="pocketpost-lib-")); cls.dev = cls.box / "c"; cls.on = True; cls.ran = []
        for d in ("sd/luma/dumps/arm11", "titles", "saves"): (cls.dev / d).mkdir(parents=True)
        (cls.dev / "swap").touch(); (cls.dev / "titles" / cls.TID).touch(); pp.SESSIONS.clear(); pp.CONFIG = cls.box / "pair.json"; pp.DOWNLOADS = cls.box / "got"
        pp.locate = lambda cfg=None, app=pp.POST: "127.0.0.1" if pp.is_pocketpost("127.0.0.1", app) else None
        cls.t = threading.Thread(target=cls.console, daemon=True); cls.t.start()
        assert pp.wait_for(pp.POST, 10); time.sleep(.1); pp.pair_3ds((cls.dev / "code.txt").read_text(), "127.0.0.1")

    @classmethod
    def console(cls):
        while cls.on:
            (cls.dev / "launched.txt").unlink(missing_ok=True)
            cls.p = subprocess.Popen([HOST, "serve", str(cls.dev)], cwd=cls.box); atexit.register(cls.p.kill); cls.p.wait()
            if not cls.on: return
            what = (cls.dev / "launched.txt").read_text() if (cls.dev / "launched.txt").exists() else ""; cls.ran.append(what)
            if what == cls.TID: subprocess.run([str(Path(HOST).with_name("host_game.exe")), what], cwd=cls.dev, timeout=100)
            elif what == "000400000f3c3100": (cls.dev / "titles" / what).unlink(); cls.new = (cls.dev / "sd/3ds/PocketPost/update.cia").read_bytes(); (cls.dev / "sd/3ds/PocketPost/update.cia").unlink()

    @classmethod
    def tearDownClass(cls):
        cls.on = False; (cls.dev / "quit").touch(); cls.t.join(15); shutil.rmtree(cls.box, ignore_errors=True)

    def no(self, words, fn, *a, **k):
        with self.assertRaises(pp.Problem) as e: fn(*a, **k)
        self.assertIn(words, str(e.exception))

    def test_a_whole_test_run(self):
        f = self.box / "g.cia"; f.write_bytes(cia(int(self.TID, 16))); steps = ["wait 5", "A", "picture first", "hold RIGHT 30", "touch 100 120", "expect touched 100 120", "cstick -90 7 5", "expect stick -90 7", "picture moved"]
        t = pp.test_game("walk", steps, local_path=str(f)); self.assertIn("PASSED", t); self.assertEqual(t.count("SAVED"), 4); self.assertIn("frames a second", t); self.assertIn("colour 1", t); self.assertIn("speed = 2", t)
        t = pp.test_game("walk", steps, title=self.TID); self.assertIn("PASSED", t); self.assertEqual(t.count("0.00%"), 4)
        t = pp.test_game("walk", steps[:3] + ["hold LEFT 60"] + steps[8:] + ["expect nonsense"], title=self.TID); self.assertIn("FAILED", t); self.assertIn("FAIL  moved-top", t); self.assertIn("FAIL  the log says 'nonsense'", t)
        self.assertTrue((self.box / "got/tests/walk/moved-top.changes.png").exists()); self.assertIn("The last run's log", pp.game_log()); self.assertIn("colour 1", pp.game_log(title=self.TID))

    def test_by_hand(self):
        self.no("No test build", pp.game_performance); pp.launch_title(self.TID); pp.SESSIONS.clear(); self.assertTrue(pp.wait_for(pp.GAME, 10))
        w, h, rows = pp.picture("top"); self.assertEqual((w, h, len(rows), len(rows[0])), (400, 240, 240, 1200)); self.assertEqual(rows[100][200*3:200*3+3], bytes((200, 40, 10))); self.assertEqual(rows[0][:3], bytes((1, 2, 3)))
        w, h, rows = pp.picture("bottom"); self.assertEqual((w, h), (320, 240)); self.assertEqual(rows[5][30:33], bytes((255, 0, 0))); self.assertEqual(rows[200][30:33], bytes((0, 0, 255)))
        pp.game_press("hold X 3"); self.assertIn("frames a second", pp.game_performance(1)); p = pp.measure(1); self.assertTrue(20 < p["avg"] * 2 and p["measured"] > 20, p)
        self.no("isn't paired" if False else "is running", self.quick, pp.status); self.assertIn("recognise", self.unsigned()); pp.game_screenshot("bottom")
        self.assertIn("open again", pp.close_game()); self.assertIn("Battery", pp.status()); self.no("don't understand", pp.test_game, "x", ["hop"], title=self.TID)

    def test_depth(self):
        """A paired PC can set the 3D depth a game sees, and the real slider always gets it back."""
        slider, live = self.dev / "slider.txt", lambda: pp.in_game("GET", "/perf")["slider"]
        def start(): pp.launch_title(self.TID); pp.SESSIONS.clear(); self.assertTrue(pp.wait_for(pp.GAME, 10)); time.sleep(.3)
        slider.write_text("0.2"); start()
        self.assertIn("3D depth: 20%, from the 3D slider.", pp.game_performance(1)); self.assertNotIn("ended", pp.game_performance(1))
        self.no("0 to 100", pp.game_3d, depth=150); self.no("0 to 100", pp.game_3d); self.no("1 to 300", pp.game_3d, depth=50, seconds=900); self.assertFalse(live()["set"])
        t = pp.game_3d(depth=75); self.assertIn("75%, SET BY THE PC for 30 more seconds", t); self.assertIn("real slider is at 20%", t); time.sleep(.3)
        self.assertIn("depth 0.75", pp.live_log()); self.assertIn("SET BY THE PC", pp.game_performance(1))
        slider.write_text("0.23"); time.sleep(.3); self.assertTrue(live()["set"], "a wobble of the slider doesn't count as moving it")
        slider.write_text("0.5"); time.sleep(.3); s = live(); self.assertEqual((s["set"], s["ended"], s["used"]), (False, "moved", 0.5)); self.assertIn("depth 0.50", pp.live_log())
        self.assertIn("The real slider was moved", pp.game_performance(1))
        pp.game_3d(depth=10, seconds=1); time.sleep(.3); self.assertIn("depth 0.10", pp.live_log()); time.sleep(1.2); s = live(); self.assertEqual((s["set"], s["ended"]), (False, "time"))
        pp.game_3d(depth=0); self.assertEqual(live()["used"], 0); self.assertIn("The PC handed it back", pp.game_3d(off=True)); self.assertEqual(live()["used"], 0.5)
        pp.game_3d(depth=100, seconds=300); pp.close_game(); slider.write_text("0"); start(); self.assertFalse(live()["set"], "a fresh start always reads the real slider"); pp.close_game()
        (self.dev / "no-3d").touch(); start(); self.no("hasn't read the 3D slider", pp.game_3d, depth=50); self.assertNotIn("3D depth", pp.game_performance(1)); pp.close_game(); (self.dev / "no-3d").unlink()
        self.no("3d 50", pp.test_game, "d", ["3d lots"], title=self.TID)
        t = pp.test_game("d", ["wait 5", "3d 50", "wait 10", "expect depth 0.50", "3d off", "wait 10", "expect depth 0.00"], title=self.TID); self.assertIn("PASSED", t); self.assertIn("3D    depth set to 50%", t)

    def quick(self, fn):
        was, pp.PATIENCE = pp.PATIENCE, 1; pp.SESSIONS.clear()
        try: return fn()
        finally: pp.PATIENCE = was

    def unsigned(self):
        try: pp.request("127.0.0.1", "GET", "/log", pairing={"id": "0" * 16, "key": "00" * 32})
        except pp.Problem as e: return str(e)

    def test_stuck_game(self):
        pp.launch_title(self.TID); pp.SESSIONS.clear(); self.assertTrue(pp.wait_for(pp.GAME, 10)); self.no("stuck", pp.play, ["hold Y 5", "wait 10"])
        self.assertEqual(pp.picture("top")[0], 400); self.assertIn("frozen", pp.game_log()); self.dev.joinpath("unstick").touch(); self.assertIn("open again", pp.close_game()); self.dev.joinpath("unstick").unlink()

    def test_update(self):
        f = self.box / "up.cia"; f.write_bytes(cia(0x000400000F3C3000, 700_000)); was, pp.HANDOVER = pp.HANDOVER, 3
        try: self.assertIn("Pocket Post is back", pp.update_pocket_post(str(f)))
        finally: pp.HANDOVER = was
        self.assertEqual(self.new, f.read_bytes()); self.assertIn("Battery", pp.status())


if __name__ == "__main__":
    unittest.main(verbosity=1)
