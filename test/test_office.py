"""The window and the one-line command, against the 3DS app's real server code on a pretend SD card.
usage: python test_office.py <host.exe> [Office, Bench or Tools]     (one at a time; uses port 4953 on this PC only, or POCKETPOST_PORT)"""
import atexit
import http.client
import json
import os
import shutil
import subprocess
import sys
import struct
import tempfile
import threading
import time
import unittest
from pathlib import Path

os.environ.setdefault("POCKETPOST_PORT", "4953")
HERE = Path(__file__).resolve().parent
HOST = sys.argv[1]
sys.argv[1:2] = [HOST]
sys.path.insert(0, str(HERE))
import test_all as base  # noqa: E402   (it reads the host from the arguments, and makes the box)

pp, BOX, DEV, cia, GAME = base.pp, base.BOX, base.DEV, base.cia, base.GAME
OFFICE = HERE.parent / "pc/office.py"
os.environ["POCKETPOST_OFFICE"] = str(BOX / "office")
os.environ.pop("POCKETPOST_CHAT", None)


def command(*a, exe=sys.executable, **env):
    return subprocess.Popen([exe, str(OFFICE), *map(str, a)], env=dict(os.environ, **env), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")


def finish(p, seconds=60):
    out, err = p.communicate(timeout=seconds)
    return p.returncode, out, err


class Office(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for d in ("sd/cias", "titles", "saves"):
            (DEV / d).mkdir(parents=True)
        cls.p = base.start()
        cls.window()

    @classmethod
    def window(cls):
        pp.pair_3ds((DEV / "code.txt").read_text(), "127.0.0.1")
        (BOX / "office").mkdir(exist_ok=True); (BOX / "office/updates.json").write_text(json.dumps({"at": time.time()}))      # so tests never ask GitHub
        quiet = Path(sys.executable).with_name("pythonw.exe")         # what the launcher uses, and so what its installs run in
        cls.w = command("window", "--quiet", exe=str(quiet) if quiet.exists() else sys.executable)
        atexit.register(cls.w.kill)
        url = cls.w.stdout.readline().strip()
        cls.port, cls.key = int(url.split(":")[2].split("/")[0]), url.split("#")[1]

    @classmethod
    def tearDownClass(cls):
        cls.w.kill(); cls.w.communicate(); base.mark("quit"); cls.p.wait(10)
        time.sleep(.5); shutil.rmtree(BOX, ignore_errors=True)

    def file(self, name, tid, size=200_000):
        p = BOX / name; p.write_bytes(cia(tid, size)); return p

    def ask(self, path, body=None, headers=None, method=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        data = body if isinstance(body, bytes) or body is None else json.dumps(body).encode()
        c.request(method or ("GET" if body is None else "POST"), path, data, {"X-Key": self.key, **(headers or {})})
        r = c.getresponse(); d = r.read(); c.close()
        return r.status, json.loads(d) if r.getheader("Content-Type") == "application/json" else d

    def state(self):
        return self.ask("/api/state")[1]

    def until(self, good, seconds=30):
        end = time.time() + seconds
        while time.time() < end:
            s = self.state()
            if good(s):
                return s
            time.sleep(.15)
        self.fail(f"never happened: {json.dumps(s)[:1500]}")

    def moving(self):
        """Asked straight from the console, because the window only looks every two seconds and this one is quick."""
        for _ in range(600):
            t = pp.transfer()
            if t and t["state"] == "running" and t["got"]:
                return
            time.sleep(.02)
        self.fail("it never started")

    def job(self, i, state):
        return self.until(lambda s: any(j["id"] == i and j["state"] == state for j in s["jobs"]))

    def drop(self, name, tid, size=200_000, start=0):
        s, d = self.ask(f"/api/drop?start={start}&name={name}", cia(tid, size)); self.assertEqual(s, 200, d); return d["id"]

    # ---- the command
    def test_send_start_and_exit_codes(self):
        f = self.file("build.cia", GAME + 0x100)
        code, out, err = finish(command("send", f, "--start")); self.assertEqual((code, err), (0, "")); self.assertIn("Starting it now", out)
        for _ in range(100):
            if (DEV / "launched.txt").exists(): break
            time.sleep(.05)
        self.assertEqual((DEV / "launched.txt").read_text(), f"{GAME + 0x100:016x}")
        self.assertEqual(finish(command("send", f))[0], 0)                      # a newer build goes over the old one
        self.assertEqual(finish(command("send", f, "--keep"))[0], 3)
        (BOX / "bad.cia").write_bytes(b"nope" * 9999)
        self.assertEqual(finish(command("send", BOX / "bad.cia"))[0], 1); self.assertEqual(finish(command("send", BOX / "none.cia"))[0], 1)
        self.assertEqual(finish(command("send"))[0], 2)
        self.assertEqual(self.state()["turns"], [])

    def test_folder_with_spaces_through_the_launcher(self):
        (BOX / "my builds").mkdir(); f = BOX / "my builds/a b.cia"; f.write_bytes(cia(GAME + 0x200))
        r = subprocess.run(f'cmd.exe /s /c ""{HERE.parent / "pocketpost.bat"}" send "{f}""', capture_output=True, text=True, cwd=BOX)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(subprocess.run([str(HERE.parent / "pocketpost.bat"), "send", "none.cia"], capture_output=True, cwd=BOX).returncode, 1)

    def test_a_claude_job_waits_behind_a_build_script(self):
        script = command("send", self.file("slow.cia", GAME + 0x300, 60_000_000), "--name", "Mod build")
        self.until(lambda s: s["turns"] and s["turns"][0]["busy"])
        claude = subprocess.Popen([sys.executable, str(HERE.parent / "pc/pocket_post.py"), "make_folder", "path=/made"], env=dict(os.environ), stdout=subprocess.PIPE, text=True)
        s = self.until(lambda s: len(s["turns"]) == 2)
        self.assertEqual([t["name"] for t in s["turns"]], ["Mod build", "A chat"]); self.assertFalse((DEV / "sd/made").exists())
        self.assertEqual(finish(script)[0], 0); claude.communicate(timeout=30)
        self.assertEqual(claude.returncode, 0); self.assertTrue((DEV / "sd/made").exists())

    def test_script_inside_a_chats_own_turn_keeps_it(self):
        env = {"POCKETPOST_CHAT": "Mine"}
        pc = [sys.executable, str(HERE.parent / "pc/pocket_post.py")]
        subprocess.run([*pc, "take_turn", "chat=x", "task=testing"], env=dict(os.environ, **env), capture_output=True)
        self.assertEqual(finish(command("send", self.file("own.cia", GAME + 0x400), **env))[0], 0)
        self.assertEqual([t["name"] for t in self.state()["turns"]], ["Mine"])
        subprocess.run([*pc, "finish_turn"], env=dict(os.environ, **env), capture_output=True)

    # ---- the window
    def test_drop_then_replace_then_clear(self):
        i = self.drop("game.cia", GAME + 0x500); self.job(i, "done"); self.assertTrue((BOX / "office/outbox" / i).exists())
        self.assertEqual(self.ask("/api/job", {"id": i, "do": "clear"})[0], 200)
        self.assertFalse((BOX / "office/outbox" / i).exists()); self.assertEqual(self.state()["jobs"], [])
        i = self.drop("game.cia", GAME + 0x500); self.job(i, "exists")
        self.ask("/api/job", {"id": i, "do": "replace"}); self.job(i, "done"); self.ask("/api/job", {"id": i, "do": "clear"})
        self.assertEqual(self.ask("/api/drop?name=mod.zip", b"x")[0], 409)

    def test_pause_go_stop(self):
        i = self.drop("big.cia", GAME + 0x600, 60_000_000)
        self.moving()
        self.assertEqual(self.ask("/api/transfer", {"do": "pause"})[0], 200)
        at = self.until(lambda s: (s["console"].get("transfer") or {}).get("state") == "paused")["console"]["transfer"]["got"]
        time.sleep(1); self.assertEqual(self.ask("/api/job", {"id": i, "do": "clear"})[0], 409)
        self.assertLess(at, 60_000_000); self.assertEqual(self.ask("/api/transfer", {"do": "go"})[0], 200); self.job(i, "done")
        self.ask("/api/job", {"id": i, "do": "clear"})
        i = self.drop("big2.cia", GAME + 0x700, 60_000_000); self.moving()
        self.ask("/api/transfer", {"do": "stop"}); self.job(i, "gone"); self.ask("/api/job", {"id": i, "do": "clear"})
        self.assertFalse((DEV / f"titles/{GAME + 0x700:016x}").exists())

    def test_order_and_taking_out(self):
        a = self.drop("one.cia", GAME + 0x800, 60_000_000); self.until(lambda s: s["turns"] and s["turns"][0]["busy"])
        self.ask("/api/transfer", {"do": "pause"})
        b = self.drop("two.cia", GAME + 0x810); self.until(lambda s: len(s["turns"]) == 2)
        c = self.drop("three.cia", GAME + 0x820); s = self.until(lambda s: len(s["turns"]) == 3)
        self.ask("/api/turn", {"n": s["turns"][2]["n"], "to": "first"}); s = self.state()
        self.assertEqual([t["task"] for t in s["turns"]][1:], ["install three.cia", "install two.cia"])
        self.ask("/api/turn", {"n": s["turns"][2]["n"], "to": "remove"}); self.job(b, "gone")
        self.assertEqual(self.ask("/api/turn", {"n": s["turns"][0]["n"], "to": "remove"})[0], 409)
        self.ask("/api/transfer", {"do": "go"}); self.job(a, "done"); self.job(c, "done")
        for i in (a, b, c):
            self.ask("/api/job", {"id": i, "do": "clear"})

    def test_only_this_window_gets_in(self):
        self.assertEqual(self.ask("/api/state", headers={"X-Key": "wrong"})[0], 404)
        self.assertEqual(self.ask("/api/pick", {}, {"X-Key": "wrong"})[0], 403)
        self.assertEqual(self.ask("/", headers={"Host": "evil.example"})[0], 403)
        self.assertEqual(self.ask("/api/turn", {"n": 1, "to": "remove"}, {"Origin": "http://evil.example"})[0], 403)
        for p in ("/art/../../pc/office.py", "/art/..%2foffice.png", "/office.py", "/art/bg9.png"):
            self.assertEqual(self.ask(p)[0], 404)
        self.assertEqual(self.ask("/api/job", {"id": "../../pair", "do": "clear"})[0], 200)      # finds nothing, touches nothing
        self.assertTrue((BOX / "pair.json").exists()); self.assertEqual(self.ask("/api/job", {"id": "../../pair", "do": "again"})[0], 409)
        s, d = self.ask("/api/drop?name=..%5C..%5Cx.cia", cia(GAME + 0x900)); self.assertEqual(s, 200)
        self.assertFalse((BOX / "x.cia").exists()); self.job(d["id"], "done"); self.ask("/api/job", {"id": d["id"], "do": "clear"})
        self.assertNotIn("file", json.dumps([list(j) for j in self.state()["jobs"]]))


class Bench(Office):
    """The developer desk, with a pretend game that takes turns with Pocket Post as on a real 3DS."""
    TID = "000400000f3c3200"

    @classmethod
    def setUpClass(cls):
        for d in ("sd/luma/dumps/arm11", "titles", "saves"):
            (DEV / d).mkdir(parents=True)
        base.mark("swap"); cls.on, cls.ran = True, []
        cls.t = threading.Thread(target=cls.console, daemon=True); cls.t.start()
        for _ in range(200):
            if pp.is_pocketpost("127.0.0.1"): break
            time.sleep(.05)
        time.sleep(.1); cls.window()

    @classmethod
    def console(cls):
        game = str(Path(HOST).resolve().with_name("host_game.exe"))
        while cls.on:
            base.mark("launched.txt", False)
            cls.p = subprocess.Popen([os.path.abspath(HOST), "serve", str(DEV)], cwd=BOX); atexit.register(cls.p.kill); cls.p.wait()
            what = (DEV / "launched.txt").read_text() if cls.on and (DEV / "launched.txt").exists() else ""
            if what:
                cls.ran.append(what); cls.g = subprocess.Popen([game, what], cwd=DEV); atexit.register(cls.g.kill); cls.g.wait()

    @classmethod
    def tearDownClass(cls):
        cls.w.kill(); cls.w.communicate(); cls.on = False; base.mark("quit")
        if getattr(cls, "g", None): cls.g.kill()
        cls.t.join(15); time.sleep(.5); shutil.rmtree(BOX, ignore_errors=True)

    def post(self, path, **d):
        s, r = self.ask(path, d); self.assertEqual(s, 200, r); return r

    def project(self, i, *states, seconds=40, text=""):
        return next(p for p in self.until(lambda s: any(p["id"] == i and p["state"] in states and text in p["text"] for p in s["projects"]), seconds)["projects"] if p["id"] == i)

    def started(self, want):        # the console writes it down a moment after it says so
        for _ in range(100):
            if len(self.ran) >= len(want): break
            time.sleep(.05)
        self.assertEqual(self.ran, want)

    def crash(self, n, pc, seen, title):
        words = [0] * 23; words[13], words[14], words[15], words[18] = 0x08000000, 0, pc, 0
        regs, extra = struct.pack("<23I", *words), b"testgame" + struct.pack("<Q", int(title, 16)); stack = b"\0" * 64
        d = struct.pack("<10I", 0xDEADC0DE, 0xDEADCAFE, 0x00010002, 11, 3, 0, len(regs), len(seen), len(stack), len(extra)) + regs + seen + stack + extra
        (DEV / f"sd/luma/dumps/arm11/crash_dump_{n:08d}.dmp").write_bytes(d)

    def test_save_build_run_and_all_that_follows(self):
        src = BOX / "my game"; (src / "source").mkdir(parents=True); code = src / "source/main.c"; code.write_text("one")
        (src / "make.py").write_text("import sys,pathlib,random\nsys.path.insert(0,%r)\nt=pathlib.Path('source/main.c').read_text()\n"
            "print('compiling '+t)\nif 'bad' in t: print('main.c:3: error: bad'); sys.exit(1)\n"
            "pathlib.Path('stamp.h').write_text(str(random.random()))\nb=bytearray(pathlib.Path(%r).read_bytes()); b[-5:]=t.encode().ljust(5)[:5]\npathlib.Path('game.cia').write_bytes(b)\n"
            % (str(HERE), str(self.file("base.cia", int(self.TID, 16)))))
        self.assertEqual(self.ask("/api/project", {"do": "add", "kind": "build", "folder": "nowhere", "cia": "x.cia"})[0], 409)
        i = self.post("/api/project", do="add", kind="build", name="My game", folder=str(src), command=f'"{sys.executable}" make.py', cia="game.cia", elf=str(base.ELF))["id"]
        time.sleep(1); self.assertEqual(self.project(i, "off")["text"], ""); self.post("/api/project", id=i, do="on"); time.sleep(1.5)
        self.assertEqual(self.ran, [])                                          # turning it on sends nothing by itself
        code.write_text("two"); self.project(i, "watching", text="installed and started"); self.started([self.TID])
        c = self.until(lambda s: s["console"]["state"] == "game")["console"]; self.assertEqual((c["title"], c["name"]), (self.TID, 'Pretend "Game"'.replace('"', c["name"][8:9]) if c["name"] else c["name"]))
        # the running game
        a = self.post("/api/speed"); time.sleep(1); b = self.post("/api/speed"); self.assertGreater(b["frames"], a["frames"]); self.assertEqual(b["values"], {"speed": 2})
        self.assertFalse(b["slider"]["set"]); self.assertIn("60%, SET BY THE PC", self.post("/api/3d", depth=60)["said"]); self.assertTrue(self.post("/api/speed")["slider"]["set"])
        self.assertIn("handed it back", self.post("/api/3d", off=True)["said"]); self.assertFalse(self.post("/api/speed")["slider"]["set"])
        self.assertEqual(len(__import__("base64").b64decode(self.post("/api/picture", keep=False)["top"])[:8]), 8); self.assertFalse((BOX / "got/game pictures").exists())
        self.post("/api/picture", keep=True); self.assertEqual(len(list((BOX / "got/game pictures").iterdir())), 2); self.post("/api/log", live=True)
        # a broken save leaves the running game alone, and the next good one replaces it
        code.write_text("bad"); p = self.project(i, "failed"); self.assertIn("main.c:3: error: bad", p["tail"]); self.assertEqual(len(self.ran), 1)
        code.write_text("three"); self.project(i, "watching", text="installed and started", seconds=60); self.started([self.TID] * 2)
        end = time.time() + 20                                                  # its own stamp.h settles instead of building for ever
        while time.time() < end and self.project(i, "watching", "building", "sending", "failed")["state"] != "watching": time.sleep(.2)
        n = len(self.ran); time.sleep(5); self.assertEqual(len(self.ran), n)
        # a game somebody is playing isn't closed for it
        pp.SESSIONS.clear(); pp.close_game(); pp.run("install_cia", {"local_path": str(self.file("other.cia", GAME + 0xA00))}); pp.launch_title(f"{GAME + 0xA00:016x}"); pp.SESSIONS.clear(); self.assertTrue(pp.wait_for(pp.GAME, 10)); pp.finish_turn()
        code.write_text("four"); self.assertIn("left alone", self.project(i, "failed", seconds=60)["text"]); self.assertEqual(self.ran[-1], f"{GAME + 0xA00:016x}")
        # a crash is read with the very build that made it
        self.post("/api/project", id=i, do="off"); pp.SESSIONS.clear(); pp.close_game(); pp.finish_turn(); self.assertEqual(self.post("/api/crashes")["crashes"], [])
        if base.ELF.is_file():
            self.crash_lines()
        self.post("/api/project", id=i, do="forget"); self.assertEqual(self.state()["projects"], []); self.assertTrue(code.exists())

    def crash_lines(self):                                                     # needs the console build
        elf = pp.Program(str(base.ELF)); pc = next(a + 0x400 for a, d in elf.parts)
        self.crash(1, pc, elf.code(pc + 4 - 48, 48), self.TID); self.crash(2, pc, b"\1" * 48, self.TID)
        bad, good = self.post("/api/crashes")["crashes"]; self.assertFalse(bad["known"]); self.assertTrue(good["known"]); self.assertIn("Stopped in", good["lines"][1]); self.assertEqual(good["title"], self.TID)
        self.assertEqual(len(list((DEV / "sd/luma/dumps/arm11").iterdir())), 2)

    def test_copying_only_what_changed(self):
        src = BOX / "mod"; (src / "a/b").mkdir(parents=True); (src / "a/b/x.bin").write_text("x1"); (src / "y.bin").write_text("y1")
        for to in ("", "/", "luma", "/luma/../boot"):
            self.assertEqual(self.ask("/api/project", {"do": "add", "kind": "copy", "folder": str(src), "to": to})[0], 409)
        i = self.post("/api/project", do="add", kind="copy", folder=str(src), to="/luma/titles/1/romfs")["id"]; self.post("/api/project", id=i, do="on"); time.sleep(1.2)
        there = DEV / "sd/luma/titles/1/romfs"; (src / "a/b/x.bin").write_text("x2"); self.project(i, "watching", text="Copied 1 file")
        self.assertEqual((there / "a/b/x.bin").read_text(), "x2"); self.assertFalse((there / "y.bin").exists())
        (src / "a/b/x.bin").unlink(); self.project(i, "watching", text="keeps its copies"); self.assertTrue((there / "a/b/x.bin").exists())
        self.post("/api/project", id=i, do="off"); (src / "y.bin").write_text("y2"); time.sleep(2); self.assertFalse((there / "y.bin").exists()); self.post("/api/project", id=i, do="forget")

    def test_many_questions_at_once(self):
        bad = []
        def look():
            for _ in range(25):
                try: pp.call("GET", "/status")
                except Exception as e: bad.append(str(e))
        t = [threading.Thread(target=look) for _ in range(6)]
        for x in t: x.start()
        for x in t: x.join()
        self.assertEqual(bad, [])

    def test_choosing_games(self):
        g = self.post("/api/games"); self.assertIn("loader", g)
        self.assertEqual(self.ask("/api/allow", {"id": "nope", "on": True})[0], 409)


for name in [n for n in dir(Office) if n.startswith("test_")]:
    setattr(Bench, name, None)          # those have run already


class Tools(Office):
    """The window of a copy of the program that trusts a pretend GitHub, so it can really replace its own files."""
    OLD, NEW = pp.VERSION, "9.9.9"

    @classmethod
    def setUpClass(cls):
        sys.path.insert(0, str(HERE.parent)); BOX.mkdir(exist_ok=True)
        import test_signed
        cls.hub, cls.signed = test_signed.GitHub(), test_signed
        for d in ("sd/cias", "titles", "saves"):
            (DEV / d).mkdir(parents=True)
        cls.app = BOX / "my app"
        cls.files = cls.copy_of(cls.OLD)
        for n, d in cls.files.items():
            (cls.app / n).parent.mkdir(parents=True, exist_ok=True); (cls.app / n).write_bytes(d)
        global OFFICE
        OFFICE = cls.app / "pc/office.py"
        (BOX / "azahar.bat").write_text(f'@echo off\r\necho %1>"{BOX}\\ran.txt"\r\nping -n 30 127.0.0.1 >nul\r\n')
        cls.p = base.start(); cls.window()

    @classmethod
    def copy_of(cls, version):
        out, root = {}, HERE.parent
        for p in [*(root / "pc").glob("*.*"), *(root / "art/raw").glob("*.png"), *root.glob("*.bat"), root / ".gitignore"]:
            out[p.relative_to(root).as_posix()] = p.read_bytes()
        def swap(name, a, b):
            assert out[name].count(a) == 1, (name, a); out[name] = out[name].replace(a, b)
        at = f"http://127.0.0.1:{cls.hub.plain.server_port}".encode(); real = cls.signed.updates
        for a, b in ((b'KEY = "04', b'KEY = "' + cls.signed.PUBLIC.encode() + b'"  # "04'), (b'API = "https', b'API = "' + at + b'/repos/x"  # "https'), (b'FILES = "https', b'FILES = "' + at + b'/dl"  # "https')):
            swap("pc/updates.py", a, b)
        swap("pc/tools.py", b"FBI_PORT = 5000", b"FBI_PORT = 5077")
        swap("pc/tools.py", b'("ProgramFiles", "LocalAppData", "ProgramFiles(x86)")', b"()")      # a PC that has the real Azahar mustn't open it
        if version != cls.OLD:
            swap("pc/pocket_post.py", b'VERSION = "' + cls.OLD.encode(), b'VERSION = "' + version.encode())
        return out

    @classmethod
    def tearDownClass(cls):
        w = json.loads((BOX / "office/window.json").read_text())        # the window that took over has to be stopped by its own number
        out = subprocess.run(["netstat", "-ano", "-p", "tcp"], capture_output=True, text=True).stdout
        pid = next((l.split()[-1] for l in out.splitlines() if f"127.0.0.1:{w['port']} " in l and "LISTENING" in l), None)
        if pid: subprocess.run(["taskkill", "/F", "/PID", pid], capture_output=True)
        super().tearDownClass()

    def game(self, flags=4, kind=0, program=2):
        d = bytearray(cia(GAME + 0x900, 5000)); up = lambda v: (v + 63) & ~63
        at = up(up(0x2020 + 32) + 0xA00) + up(0x350); body = at + up(0xB64)
        struct.pack_into(">IHHQ", d, at + 0xB04, 0, 0, kind, 5000); d[body + 0x100:body + 0x104] = b"NCCH"; d[body + 0x18F] = flags; d[body + 0x18D] = program
        return bytes(d), bytes(d[body:body + 5000])

    def sender(self, files, host="127.0.0.1", raw=None):
        """What servefiles.py does, step by step."""
        import functools, http.server, socket
        where = BOX / "serve"; where.mkdir(exist_ok=True)
        for n, d in files.items(): (where / n).write_bytes(d)
        class H(http.server.SimpleHTTPRequestHandler):
            def log_message(s, *a): pass
        web = http.server.HTTPServer(("127.0.0.1", 0), functools.partial(H, directory=str(where))); threading.Thread(target=web.serve_forever, daemon=True).start()
        say = raw if raw is not None else "".join(f"{host}:{web.server_port}/{n.replace(' ', '%20')}\n" for n in files).encode()
        with socket.create_connection(("127.0.0.1", 5077), 10) as s:
            s.settimeout(30); s.sendall(struct.pack("!L", len(say)) + say if raw is None else raw); 
            try: got = s.recv(1)
            except ConnectionResetError: got = b"\0"       # it hung up on nonsense without reading the rest
        web.shutdown(); web.server_close(); return got

    def test_azahar(self):
        good, inside = self.game(); f = BOX / "try me.cia"; f.write_bytes(good)
        code, _, err = finish(command("try", f)); self.assertEqual(code, 1); self.assertIn("can't find Azahar", err)
        (BOX / "office/tools/tools.json").write_text(json.dumps({"azahar": str(BOX / "azahar.bat")}))
        code, out, err = finish(command("try", f)); self.assertEqual((code, err), (0, "")); self.assertIn("starting in Azahar", out)
        for _ in range(100):
            if (BOX / "ran.txt").exists() and (BOX / "ran.txt").read_text().strip(): break
            time.sleep(.05)
        ran = Path((BOX / "ran.txt").read_text().strip().strip('"')); self.assertEqual(ran.suffix, ".cxi"); self.assertEqual(ran.read_bytes(), inside)
        for more, words in ({"flags": 0}, "encrypted"), ({"kind": 1}, "encrypted"), ({"program": 1}, "no program"):
            f.write_bytes(self.game(**more)[0]); code, _, err = finish(command("try", f)); self.assertEqual(code, 1); self.assertIn(words, err)
        f.write_bytes(good[:0x3000]); self.assertEqual(finish(command("try", f))[0], 1)
        self.assertEqual(self.state()["turns"], [])

    def test_senders(self):
        import socket
        with self.assertRaises(OSError): socket.create_connection(("127.0.0.1", 5077), 2)         # off until someone turns it on
        self.assertEqual(self.ask("/api/senders", {"on": True})[0], 200); self.assertTrue(self.state()["tools"]["senders"])
        self.assertEqual(self.sender({"my game.cia": cia(GAME + 0x910), "second.cia": cia(GAME + 0x911), "key.tik": b"x"}), b"\0")
        s = self.until(lambda s: sum(j["state"] == "done" for j in s["jobs"]) == 2); self.assertEqual({j["name"] for j in s["jobs"]}, {"my game.cia", "second.cia"})
        self.assertIn("Added my game.cia, second.cia", s["tools"]["said"]); self.assertIn("key.tik was left out", s["tools"]["said"])
        for raw in b"POST / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", b"\0\0\0\0", b"\0\0\0\5a.cia", b"\xff" * 20:
            self.assertEqual(self.sender({}, raw=raw), b"\0", raw)
        for link in "http://192.0.2.1/x.cia", "http://example.com/x.cia", "ftp://127.0.0.1/x.cia", "file:///c:/x.cia", "http://0.0.0.0/x.cia", "http://127.0.0.1:1/x.cia", "http://[::1", "http://127.0.0.1:99999/x.cia":
            self.assertEqual(self.sender({}, raw=struct.pack("!L", len(link)) + link.encode()), b"\0")
        self.assertEqual(len(self.state()["jobs"]), 2)
        self.ask("/api/senders", {"on": False}); time.sleep(.3)
        with self.assertRaises(OSError): socket.create_connection(("127.0.0.1", 5077), 2)
        for j in self.state()["jobs"]: self.ask("/api/job", {"id": j["id"], "do": "clear"})
        self.assertEqual(list((BOX / "office/outbox").iterdir()), [])

    def test_z_update_everything(self):     # last, because nothing is the same afterwards
        import io, zipfile
        new, b = {**self.copy_of(self.NEW), "pc/added.py": b"1"}, io.BytesIO()
        with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
            for n, d in new.items(): z.writestr(n, d)
        self.hub.release(self.NEW, cia=cia(self.signed.POST, 900_000), pc=b.getvalue(), signer="other.pem")
        self.until(lambda s: s["console"]["state"] == "here")
        self.assertEqual(self.ask("/api/update", {"do": "check"})[0], 200); n = self.state()["news"]; self.assertEqual((n["newest"], n["pc"], n["late"], n["why"]), (self.NEW, True, True, ""))
        self.assertEqual(self.ask("/api/update", {"do": "pc"})[0], 409)                          # not signed by us, so nothing may change
        self.assertTrue(all((self.app / k).read_bytes() == d for k, d in self.files.items()))
        self.hub.files["update.txt"] = self.signed.release.make_label(self.NEW, self.hub.files["PocketPost.cia"], b.getvalue(), BOX / "sign.pem").encode()
        base.mark("swap"); self.assertEqual(self.ask("/api/update", {"do": "pc"})[0], 200)
        for _ in range(200):            # the same page, now answered by the new version
            try:
                if self.state()["version"] == self.NEW: break
            except OSError: pass
            time.sleep(.1)
        self.assertEqual(self.state()["version"], self.NEW); self.assertTrue(all((self.app / k).read_bytes() == d for k, d in new.items()))
        type(self).p.wait(40); self.assertEqual((DEV / "launched.txt").read_text(), "000400000f3c3100")    # and the 3DS follows by itself
        self.assertEqual((DEV / "sd/3ds/PocketPost/update.cia").read_bytes(), self.hub.files["PocketPost.cia"])
        base.mark("swap", False); type(self).p = base.start()
        s = self.until(lambda s: any(j.get("update") and j["state"] == "done" for j in s["jobs"])); self.assertFalse(s["news"]["then"]); self.assertEqual(s["turns"], [])


for n in [n for n in dir(Office) if n.startswith("test_")]:     # Tools borrows Office's helpers, not its tests
    setattr(Tools, n, None)


if __name__ == "__main__":
    unittest.main(argv=sys.argv + ["Office"] * (len(sys.argv) < 2))           # test_all took the host out
