"""The window and the one-line command, against the 3DS app's real server code on a pretend SD card.
usage: python test_office.py <host.exe>     (uses port 4953 on this PC only, or POCKETPOST_PORT)"""
import atexit
import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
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
        pp.pair_3ds((DEV / "code.txt").read_text(), "127.0.0.1")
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


if __name__ == "__main__":
    unittest.main(argv=sys.argv + ["Office"] * (len(sys.argv) < 2))           # test_all took the host out
