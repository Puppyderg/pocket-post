"""The setup program, as on a PC that has neither Python nor Claude: an empty user folder, and only Windows' own folders on the PATH.
usage: python test_setup.py <host.exe> <PocketPost-Setup.exe>      It touches no shortcuts and no registry."""
import json, os, shutil, subprocess, sys, time, unittest
from pathlib import Path

os.environ.setdefault("POCKETPOST_PORT", "4960")
SETUP = Path(sys.argv.pop(2)).resolve()
sys.argv[1] = os.path.abspath(sys.argv[1])
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_office as office  # noqa: E402

base, pp, BOX, DEV, cia, GAME = office.base, office.pp, office.BOX, office.DEV, office.cia, office.GAME
TO, USER = BOX / "Päckchen & co (1)", BOX / "user"
WIN = os.environ["SystemRoot"]
BARE = {"SystemRoot": WIN, "SystemDrive": WIN[:2], "ComSpec": WIN + r"\System32\cmd.exe", "PATHEXT": ".COM;.EXE;.BAT;.CMD", "PATH": rf"{WIN}\System32;{WIN}", "USERPROFILE": str(USER), "APPDATA": str(USER / "AppData/Roaming"),
        "LOCALAPPDATA": str(USER / "AppData/Local"), "TEMP": str(BOX / "tmp"), "TMP": str(BOX / "tmp"), "ProgramFiles": os.environ["ProgramFiles"], "POCKETPOST_PORT": os.environ["POCKETPOST_PORT"]}


def run(*a, **kw):
    return subprocess.run([str(x) for x in a], env=BARE, cwd=BOX, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90, **kw)


def files(at):
    return {p.relative_to(at).as_posix() for p in at.rglob("*") if p.is_file()}


class Setup(office.Office):
    @classmethod
    def setUpClass(cls):
        for d in (DEV / "sd/cias", DEV / "titles", DEV / "saves", BOX / "tmp", USER): d.mkdir(parents=True)
        (USER / ".pocketpost.json").write_text(json.dumps({"address": "127.0.0.1"}))      # a real one is found on the Wi-Fi; a pretend one can't be
        (USER / ".pocketpost-office").mkdir(); (USER / ".pocketpost-office/updates.json").write_text(json.dumps({"at": time.time()}))
        cls.p = base.start()

    @classmethod
    def tearDownClass(cls):
        base.mark("quit"); cls.p.wait(10); time.sleep(.3); shutil.rmtree(BOX, ignore_errors=True)

    def bat(self, *a):
        return subprocess.run(f'cmd.exe /s /c ""{TO / "pocketpost.bat"}" {" ".join(a)}"', env=BARE, cwd=BOX, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)

    def test_one_file_program(self):        # PocketPostOffice.exe: no installing, it unpacks itself once
        exe, at = SETUP.with_name("PocketPostOffice.exe"), BOX / "One file (2)"
        if not exe.exists(): self.skipTest("no PocketPostOffice.exe next to the setup program")
        go = lambda *a, to=at: subprocess.run([str(exe), *a], env={**BARE, "POCKETPOST_PORTABLE": str(to)}, cwd=BOX, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90)
        r = go("queue"); self.assertEqual(r.returncode, 0, r.stderr); self.assertIn("Nobody is using", r.stdout); names = (at / "portable.txt").read_text(encoding="utf-8").splitlines()
        self.assertTrue((at / "python/pythonw.exe").is_file() and "pc/office.py" in names and "Uninstall.exe" not in names); self.assertEqual(go("nonsense").returncode, 2)
        code = at / "pc/pocket_post.py"; now = code.read_text(encoding="utf-8"); v = pp.VERSION
        code.write_text(now.replace(f'VERSION = "{v}"', 'VERSION = "0.0.1"'), encoding="utf-8"); (at / "pc/left.py").write_text("x"); (at / "portable.txt").write_text("\n".join(names + ["pc/left.py"]))
        self.assertEqual(go("queue").returncode, 0); self.assertEqual(code.read_text(encoding="utf-8"), now); self.assertFalse((at / "pc/left.py").exists())        # an older copy is replaced
        code.write_text(now.replace(f'VERSION = "{v}"', 'VERSION = "99.0.0"'), encoding="utf-8"); self.assertEqual(go("queue").returncode, 0); self.assertIn("99.0.0", code.read_text(encoding="utf-8"))   # one that updated itself is kept
        (at / "portable.txt").replace(at / "portable.part"); (at / "portable.part").write_text("\n".join(names + ["pc/left.py"])); (at / "pc/left.py").write_text("x"); self.assertEqual(go("queue").returncode, 0); self.assertEqual(code.read_text(encoding="utf-8"), now); self.assertEqual({f for f in files(at) if "__pycache__" not in f} - set(names), {"portable.txt"})       # a half-finished unpacking is done again
        other = BOX / "Someone else's"; other.mkdir(); (other / "notes.txt").write_text("mine"); self.assertEqual(go("queue", to=other).returncode, 3); self.assertEqual(files(other), {"notes.txt"})

    def test_shortcuts_and_path(self):
        import winreg as w
        to, links, top, env = BOX / "With links", BOX / "links", r"Software\PocketPostSetupTest", r"Software\PocketPostSetupTest\Environment"
        for d in links, BOX / "links-desktop": d.mkdir()
        def wipe():
            for k in env, top + r"\App", top:
                try: w.DeleteKey(w.HKEY_CURRENT_USER, k)
                except OSError: pass
        self.addCleanup(wipe); wipe()
        for was, kind in (r"%USERPROFILE%\bin;C:\x y\;;C:\z;", w.REG_EXPAND_SZ), (r"C:\only", w.REG_SZ), (None, None):
            wipe(); k = w.CreateKey(w.HKEY_CURRENT_USER, env)
            if was: w.SetValueEx(k, "Path", 0, kind, was)
            for again in range(2):          # installing twice adds it once
                self.assertEqual(run(SETUP, "/S", f"/pretend={links}", "/desktop", "/path", f"/D={to}").returncode, 0)
            now, k2 = w.QueryValueEx(k, "Path"); self.assertEqual(now, ((was.rstrip(";") + ";") if was else "") + str(to)); self.assertEqual(k2, kind or w.REG_EXPAND_SZ)
            self.assertTrue(all((d / "Pocket Post Office.lnk").is_file() for d in (links, BOX / "links-desktop")))
            app = w.OpenKey(w.HKEY_CURRENT_USER, top + r"\App"); self.assertEqual(w.QueryValueEx(app, "UninstallString")[0], f'"{to / "Uninstall.exe"}"'); app.Close()
            self.assertEqual(run(to / "Uninstall.exe", "/S", f"/pretend={links}").returncode, 0)
            self.assertEqual(w.QueryValueEx(k, "Path")[0], (was or "").rstrip(";") if was and not was.endswith(";") else (was or "").rstrip(";")); k.Close()
            self.assertEqual([*links.iterdir(), *(BOX / "links-desktop").iterdir()], []); self.assertRaises(OSError, w.OpenKey, w.HKEY_CURRENT_USER, top + r"\App")
            for _ in range(100):
                if not to.exists(): break
                time.sleep(.1)
            self.assertFalse(to.exists())

    def test_it_all(self):
        self.assertNotEqual(run("cmd", "/c", "where python").returncode, 0)            # the pretend PC really has none
        # a folder that isn't ours is left alone
        TO.mkdir(); (TO / "diary.txt").write_text("mine"); r = run(SETUP, "/S", "/noshortcuts", f"/D={TO}"); self.assertEqual(r.returncode, 1); self.assertEqual(files(TO), {"diary.txt"}); shutil.rmtree(TO)
        self.assertEqual(run(SETUP, "/S", "/what").returncode, 2)
        r = run(SETUP, "/S", "/noshortcuts", f"/D={TO}"); self.assertEqual(r.returncode, 0, r.stderr)
        listed = set((TO / "installed.txt").read_text("utf-8").splitlines()); self.assertEqual(files(TO), listed | {"installed.txt"})

        # its Python is its own: nothing comes from anywhere else, and the parts the program needs are all there
        code = "import sys,ssl,tkinter,ctypes,sqlite3" ; self.assertNotEqual(run(TO / "python/python.exe", "-c", code).returncode, 0)     # left out on purpose, so this proves which one runs
        code = "import sys,os,json,ssl,tkinter,ctypes,zipfile,http.server,pocket_post;tkinter.Tk().destroy();print(json.dumps([sys.version.split()[0],sys.path,[m.__file__ for m in list(sys.modules.values()) if getattr(m,'__file__',None)],str(pocket_post.DOWNLOADS),len(ssl.create_default_context().get_ca_certs())]))"
        r = run(TO / "python/python.exe", "-c", code); self.assertEqual(r.returncode, 0, r.stderr); version, path, used, downloads, roots = json.loads(r.stdout)
        self.assertEqual([x for x in path + used if not Path(x).is_absolute() or not Path(x).resolve().is_relative_to(TO.resolve())], [m for m in used if not Path(m).is_absolute()])
        self.assertEqual(Path(downloads), USER / "Pocket Post"); self.assertGreater(roots, 0); print("Python", version, "with", roots, "certificates")

        # the window: pair, drop a game, and send one with the command
        w = subprocess.Popen([str(TO / "python/pythonw.exe"), str(TO / "pc/office.py"), "window", "--quiet"], env=BARE, cwd=BOX, stdout=subprocess.PIPE, text=True)
        try:
            url = w.stdout.readline().strip(); cls = type(self); cls.port, cls.key = int(url.split(":")[2].split("/")[0]), url.split("#")[1]
            s = self.state(); self.assertFalse(s["console"].get("paired")); self.assertIn(str(TO / "python" / "python.exe"), s["tools"]["claude"]["code"]); self.assertNotIn("pythonw", json.dumps(s["tools"]["claude"]))
            self.assertEqual(self.ask("/api/pair", {"code": (DEV / "code.txt").read_text()})[0], 200); self.until(lambda s: s["console"]["state"] == "here")
            self.job(self.drop("first.cia", GAME + 0xA00), "done")
            (BOX / "my game.cia").write_bytes(cia(GAME + 0xA01)); r = self.bat("send", f'"{BOX / "my game.cia"}"'); self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(self.bat("send", "none.cia").returncode, 1); self.assertEqual(self.bat("status").returncode, 0)
            # Claude's side of it, started the way the copied line says
            hi = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}}}) + "\n" + json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list"}) + "\n"
            conf = json.loads(s["tools"]["claude"]["desktop"])["mcpServers"]["pocket-post"]; r = run(conf["command"], *conf["args"], input=hi); self.assertGreater(len(json.loads(r.stdout.splitlines()[1])["result"]["tools"]), 40)
            # while it's open, neither installing nor removing may pull files from under it
            before = files(TO); self.assertEqual(run(SETUP, "/S", "/noshortcuts", f"/D={TO}").returncode, 1); self.assertEqual(run(TO / "Uninstall.exe", "/S").returncode, 1); self.assertEqual(files(TO), before)
        finally:
            w.kill(); w.wait(); time.sleep(.5)

        # installing again repairs it and clears out what an older version had
        (TO / "pc/office.py").write_text("broken"); (TO / "pc/old.py").write_text("x"); (TO / "installed.txt").write_text("\n".join(sorted(listed)) + "\npc/old.py\n", "utf-8"); (TO / "my notes.txt").write_text("mine")
        self.assertEqual(run(SETUP, "/S", "/noshortcuts", f"/D={TO}").returncode, 0); self.assertFalse((TO / "pc/old.py").exists()); self.assertNotEqual((TO / "pc/office.py").read_text("utf-8"), "broken")

        # a list that was tampered with removes nothing
        good = (TO / "installed.txt").read_bytes(); (BOX / "precious.txt").write_text("x")
        for bad in "../precious.txt", str(BOX / "precious.txt"), "..\\precious.txt", "/Windows/x":
            (TO / "installed.txt").write_bytes(good + bad.encode("utf-8") + b"\n"); n = len(files(TO)); self.assertEqual(run(TO / "Uninstall.exe", "/S").returncode, 1, bad); self.assertEqual(len(files(TO)), n)
        self.assertTrue((BOX / "precious.txt").exists()); (TO / "installed.txt").write_bytes(good)

        # removing takes everything we put there, and nothing else
        self.assertEqual(run(TO / "Uninstall.exe", "/S").returncode, 0)
        for _ in range(100):
            if files(TO) == {"my notes.txt"}: break
            time.sleep(.1)
        self.assertEqual(files(TO), {"my notes.txt"}); self.assertEqual([p.name for p in TO.iterdir()], ["my notes.txt"]); self.assertTrue((USER / ".pocketpost.json").exists())


for n in [n for n in dir(office.Office) if n.startswith("test_")]:
    setattr(Setup, n, None)

if __name__ == "__main__":
    unittest.main()
