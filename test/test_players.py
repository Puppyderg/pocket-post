"""Mods, saves and files in the window, against the 3DS app's real server code on a pretend SD card.
usage: python test_players.py <host.exe>"""
import io, json, os, shutil, struct, sys, time, unittest, zipfile
from pathlib import Path
from urllib.parse import quote

os.environ.setdefault("POCKETPOST_PORT", "4961")
os.environ["POCKETPOST_QUIET"] = "1"       # opens no folders
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_office as office  # noqa: E402

base, pp, BOX, DEV, cia, GAME = office.base, office.pp, office.BOX, office.DEV, office.cia, office.GAME
import players  # noqa: E402
SD, ON = DEV / "sd", DEV / "sd/luma/titles"


class Players(office.Office):
    @classmethod
    def setUpClass(cls):
        os.environ["POCKETPOST_DOWNLOADS"] = str(BOX / "home"); pp.DOWNLOADS = BOX / "home"
        for d in ("sd/luma", "sd/Nintendo 3DS/abc"): (DEV / d).mkdir(parents=True)
        (SD / "luma/config.ini").write_text("[boot]\nenable_game_patching = 0\n")
        super().setUpClass()
        for n in range(3): cls.install(n)

    @staticmethod
    def tid(n): return f"{GAME + 0xB00 + n * 256:016x}"

    @classmethod
    def install(cls, n): (DEV / "titles" / cls.tid(n)).touch()

    def save(self, n, **files):
        d = DEV / "saves" / self.tid(n); shutil.rmtree(d, ignore_errors=True); d.mkdir()
        for k, v in files.items(): (d / k).write_text(v)
        return d

    def good(self, path, body=None, **kw):
        s, d = self.ask(path, body if body is not None else {}, **kw); self.assertEqual(s, 200, d); return d

    def bad(self, words, path, body=None):
        s, d = self.ask(path, body if body is not None else {}); self.assertEqual(s, 409, d); self.assertRegex(d["error"], words)

    def send(self, files):
        i = self.good("/api/mod-begin")["id"]
        for n, d in files.items(): self.good(f"/api/mod-file?id={i}&name={quote(n)}", d)
        return self.good("/api/mod-look", {"id": i})

    @staticmethod
    def zip(files, name="snowy garden.zip"):
        b = io.BytesIO()
        with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
            for n, d in files.items(): z.writestr(n, d)
        return {name: b.getvalue()}

    def add(self, files, n, pick=0, on=True, name="My mod"):
        l = self.send(files); self.good("/api/mod-add", {"id": l["id"], "pick": pick, "title": self.tid(n), "name": name, "on": on}); self.job(l["id"], "done"); self.good("/api/job", {"id": l["id"], "do": "clear"}); return l["id"]

    @staticmethod
    def tree(at): return {p.relative_to(at).as_posix(): p.read_bytes() for p in at.rglob("*") if p.is_file()} if at.exists() else {}

    def switch(self, i, do): return self.good("/api/mod", {"id": i, "do": do})
    def mod(self, i): return next(m for m in self.good("/api/mods")["mods"] if m["id"] == i)

    def test_layouts(self):
        t, L = self.tid(0), lambda *names: self.send(self.zip({n: b"x" for n in names}))
        p = L("Mod/luma/titles/" + t.upper() + "/romfs/a/b.bin", "Mod/luma/titles/" + t.upper() + "/code.ips", "Mod/readme.txt")["picks"]; self.assertEqual([(x["title"], x["files"], x["kinds"], x["loose"]) for x in p], [(t, 2, ["code.ips", "romfs"], False)])
        p = L("romfs/a.bin")["picks"]; self.assertEqual([(x["root"], x["title"], x["files"]) for x in p], [("", "", 1)])
        p = L("Red/romfs/a", "Blue/romfs/a", "preview.png")["picks"]; self.assertEqual([x["root"] for x in p], ["Blue", "Red"])              # two answers, so it asks
        p = L(t + "/romfs/romfs/a")["picks"]; self.assertEqual([x["root"] for x in p], [t])
        p = L("Stuff/Model/a.bin", "Stuff/Sound/b.bin")["picks"]; self.assertEqual([(x["root"], x["loose"], x["files"]) for x in p], [("Stuff", True, 2)])
        l = self.send({"Cool mod/romfs/a": b"1", "Cool mod/romfs/b/c": b"2"}); self.assertEqual((l["name"], l["picks"][0]["files"]), ("Cool mod", 2)); self.assertEqual(len(l["games"]), 3)
        i = self.good("/api/mod-begin")["id"]
        for n in "../x", "a/../../x", "/x", "c:x", "a\\b": self.bad("name", f"/api/mod-file?id={i}&name={quote(n)}", b"x")
        self.bad("isn't here", "/api/mod-file?id=../../x&name=a", b"x")
        for n in "../out.bin", "romfs/../../out.bin", "C:/out.bin":
            i = self.good("/api/mod-begin")["id"]; self.good(f"/api/mod-file?id={i}&name=m.zip", self.zip({n: b"x"})["snowy garden.zip"]); self.bad("isn't safe", "/api/mod-look", {"id": i})
        i = self.good("/api/mod-begin")["id"]; self.good(f"/api/mod-file?id={i}&name=m.zip", b"not a zip"); self.bad("can't be opened", "/api/mod-look", {"id": i})
        l = self.send(self.zip({"romfs/A.bin": b"1", "romfs/a.bin": b"2"})); self.bad("capitals", "/api/mod-add", {"id": l["id"], "pick": 0, "title": t, "name": "x"})
        l = self.send(self.zip({"romfs/long~1.bin": b"1"})); self.bad("can't use", "/api/mod-add", {"id": l["id"], "pick": 0, "title": t, "name": "x"})
        self.good("/api/mod-drop", {"id": l["id"]}); self.assertFalse((BOX / "office/mods coming in" / l["id"]).exists())

    def test_a_mod_switches(self):
        t = self.tid(0).upper(); live, want = ON / t, {"code.ips": b"patch", "romfs/a/one.bin": b"1" * 300_000, "romfs/a/two.bin": b"", "romfs/b/three.bin": b"3"}
        i = self.add(self.zip({"Snow/" + k: v for k, v in want.items()} | {"Snow/readme.txt": b"hi"}), 0, name="Snowy garden")
        self.assertEqual(self.tree(live), want); m = self.mod(i); self.assertEqual((m["state"], m["count"], m["name"]), ("on", 4, "Snowy garden")); self.assertFalse(self.good("/api/mods")["patching"])
        for _ in range(3):
            self.switch(i, "off"); self.assertEqual(self.tree(ON), {}); self.assertEqual(self.mod(i)["state"], "off"); self.switch(i, "on"); self.assertEqual(self.tree(live), want)
        # a second mod for the same game, sharing a folder but not a file; each comes and goes alone
        other = self.add({"B/romfs/a/four.bin": b"4", "B/locale.txt": b"USA EN"}, 0, name="Second"); both = {**want, "romfs/a/four.bin": b"4", "locale.txt": b"USA EN"}; self.assertEqual(self.tree(live), both)
        self.switch(i, "off"); self.assertEqual(self.tree(live), {"romfs/a/four.bin": b"4", "locale.txt": b"USA EN"}); self.switch(i, "on"); self.assertEqual(self.tree(live), both)
        # one that wants the same file has to wait, and nothing moves
        third = self.add({"C/romfs/A/ONE.bin": b"other", "C/romfs/new.bin": b"n"}, 0, on=False, name="Third"); self.bad("Snowy garden changes the same files", "/api/mod", {"id": third, "do": "on"}); self.assertEqual(self.tree(live), both)
        clash = self.add({"D/romfs/a/one.bin": b"d"}, 0, name="Fourth"); self.assertEqual(self.mod(clash)["state"], "off"); self.assertEqual(self.tree(live), both); self.switch(clash, "remove")
        # files that nobody here put there are never replaced, and stay when a mod goes
        self.switch(i, "off"); (live / "romfs/b").mkdir(exist_ok=True); (live / "romfs/b/three.bin").write_bytes(b"hand made"); self.bad("from somewhere else", "/api/mod", {"id": i, "do": "on"})
        self.assertEqual((live / "romfs/b/three.bin").read_bytes(), b"hand made"); (live / "romfs/b/three.bin").unlink(); (live / "romfs/b/mine.txt").write_bytes(b"m")
        self.switch(i, "on"); self.switch(i, "off"); self.assertEqual((live / "romfs/b/mine.txt").read_bytes(), b"m")
        # cut off halfway: asking again finishes it, either way
        self.switch(i, "on"); l = json.loads((SD / "3ds/PocketPost-mods/mods.json").read_text()); next(m for m in l if m["id"] == i)["state"] = "moving"; (SD / "3ds/PocketPost-mods/mods.json").write_text(json.dumps(l))
        store = SD / f"3ds/PocketPost-mods/{self.tid(0)}/{i}/files"; (store / "romfs/a").mkdir(parents=True, exist_ok=True); os.replace(live / "romfs/a/one.bin", store / "romfs/a/one.bin"); self.assertEqual(self.mod(i)["state"], "moving")
        self.switch(i, "on"); self.assertEqual({k: v for k, v in self.tree(live).items() if k in want}, want); self.switch(i, "off"); self.assertEqual(self.tree(store), want)
        for x in i, other, third: self.switch(x, "remove")
        self.assertEqual(self.tree(ON), {t + "/romfs/b/mine.txt": b"m"}); self.assertEqual(set(self.tree(SD / "3ds/PocketPost-mods")), {"mods.json"})
        # files that were there before can be taken on
        o = self.good("/api/mods")["others"]; self.assertEqual([x["title"] for x in o], [self.tid(0)]); self.good("/api/mod", {"id": self.tid(0), "do": "adopt"}); a = self.good("/api/mods")["mods"][0]["id"]
        self.switch(a, "off"); self.assertEqual(self.tree(ON), {}); self.switch(a, "on"); self.assertEqual(self.tree(ON), {t + "/romfs/b/mine.txt": b"m"}); self.switch(a, "remove")

    def test_system_titles_are_left_alone(self):
        s = "0004013000001602"; (ON / s / "romfs").mkdir(parents=True); (ON / s / "romfs/x").write_bytes(b"x")
        self.assertNotIn(s, [o["title"] for o in self.good("/api/mods")["others"]]); self.bad("system title", "/api/mod", {"id": s, "do": "adopt"})
        l = self.send({"M/romfs/a": b"1"}); self.bad("system title", "/api/mod-add", {"id": l["id"], "pick": 0, "title": s, "name": "x"}); self.assertEqual(self.tree(ON / s), {"romfs/x": b"x"}); shutil.rmtree(ON / s)

    def test_a_list_that_lies(self):
        f = SD / "3ds/PocketPost-mods/mods.json"; f.parent.mkdir(parents=True, exist_ok=True); was = f.read_bytes() if f.exists() else b"[]"
        one = {"id": "a" * 12, "title": self.tid(1), "name": "x", "files": ["romfs/a"], "size": 1, "state": "off"}
        for k, v in ("id", "../../x"), ("title", "../luma"), ("title", "0004013000001602"), ("files", ["../../../boot.firm"]), ("files", []), ("files", ["/x"]), ("state", "odd"), ("name", 5), ("size", "1"):
            f.write_text(json.dumps([{**one, k: v}])); self.assertEqual(self.good("/api/mods")["mods"], [], (k, v))
        f.write_text("{nonsense"); self.bad("damaged", "/api/mods"); self.assertEqual(f.read_text(), "{nonsense"); f.write_bytes(was)

    def editing(self, n): return next((e for e in self.state()["editing"] if e["id"] == self.tid(n)), None)

    def test_a_save_comes_back(self):
        d = self.save(1, main="level 1", other="o"); t = self.tid(1); sp = lambda **k: self.ask("/api/save", {"id": t, **k})
        self.assertEqual(self.good("/api/save", {"id": t, "do": "edit"}), {}); work = Path(self.editing(1)["work"]); self.assertEqual((work / "main").read_text(), "level 1"); self.assertFalse(self.editing(1)["changed"])
        self.bad("already open", "/api/save", {"id": t, "do": "edit"}); self.assertEqual((d / "main").read_text(), "level 1")
        (work / "main").write_text("level 9"); (work / "main.bak").write_text("junk"); self.until(lambda s: self.editing(1)["changed"])
        said = self.good("/api/save", {"id": t, "do": "put"})["said"]; self.assertIn("matches", said); self.assertIn("1 extra", said)
        self.assertEqual({p.name: p.read_text() for p in d.iterdir()}, {"main": "level 9", "other": "o"}); self.assertIsNone(self.editing(1))
        g = next(g for g in self.good("/api/saves")["games"] if g["id"] == t); self.assertGreaterEqual(len(g["backups"]), 2)
        self.good("/api/save", {"id": t, "do": "older", "which": g["backups"][-1]}); self.assertEqual((d / "main").read_text(), "level 1")      # and the old one is still there to go back to
        self.bad("isn't on this PC", "/api/save", {"id": t, "do": "older", "which": "../../x"})

    def test_the_chosen_editor_opens_the_save(self):        # Python stands in for the editor, and the save is a tiny script
        ran, work, t = BOX / "ran.txt", BOX / "a save [x]", self.tid(1); work.mkdir(); (work / "main").write_text(f"open({str(ran)!r}, 'w').write(__file__)"); (work / "other").write_text("o")
        v = players.Saves(BOX / "editor try"); v.choose_editor(t, sys.executable); v = players.Saves(BOX / "editor try"); v.d["open"][t] = {"work": str(work)}; v.show(t)
        for _ in range(100):
            if ran.exists() and ran.read_text(): break
            time.sleep(.05)
        self.assertEqual(Path(ran.read_text()), work / "main"); self.assertRaises(pp.Problem, v.choose_editor, t, "x.bat")

    def test_saves_that_should_stop_it(self):
        t = self.tid(2); d = self.save(2, main="abc"); self.good("/api/save", {"id": t, "do": "edit"}); work = Path(self.editing(2)["work"])
        (work / "main").write_text("abcd"); self.assertIn("different size", self.good("/api/save", {"id": t, "do": "put"})["ask"]); (work / "main").write_text("xyz")
        time.sleep(1.1); self.save(2, main="played"); a = self.good("/api/save", {"id": t, "do": "put"}); self.assertTrue(a["played"]); self.assertEqual((d / "main").read_text(), "played")
        (work / "main").unlink(); self.bad("is missing", "/api/save", {"id": t, "do": "put", "sure": "played"}); (work / "main").write_text("xyz")
        time.sleep(1.1); self.good("/api/save", {"id": t, "do": "put", "sure": "played"}); self.assertEqual((d / "main").read_text(), "xyz")
        kept = [(p / "main").read_text() for p in sorted((BOX / "home/saves").glob(f"*{t}]/2*"))]; self.assertEqual(kept, ["abc", "played", "xyz"])
        # finishing without putting back keeps an edited copy, and throws away an untouched one
        self.good("/api/save", {"id": t, "do": "edit"}); self.good("/api/save", {"id": t, "do": "finish"}); left = lambda: [p for p in (BOX / "home/save being edited").iterdir() if t in p.name]; self.assertEqual(left(), [])
        self.good("/api/save", {"id": t, "do": "edit"}); (Path(self.editing(2)["work"]) / "main").write_text("no!"); self.good("/api/save", {"id": t, "do": "finish"}); self.assertEqual(len(left()), 1); self.assertEqual((d / "main").read_text(), "xyz")
        self.bad("no save yet", "/api/save", {"id": self.tid(0), "do": "edit"}); self.bad("isn't installed", "/api/save", {"id": f"{GAME:016x}", "do": "edit"})
        self.save(1, main="all"); self.good("/api/save", {"do": "all"}); s = self.until(lambda s: any(j["name"] == "Back up every save" and j["state"] == "done" for j in s["jobs"])); self.assertIn("backed up", next(j for j in s["jobs"] if j["name"] == "Back up every save")["text"])

    def test_files(self):
        go = lambda do, path, **k: self.good("/api/file", {"do": do, "path": path, **k}); ls = lambda p: {i["name"]: i for i in self.good("/api/files", {"path": p})["items"]}
        top = ls("/"); self.assertTrue(top["Nintendo 3DS"]["locked"] and top["luma"]["locked"]); self.assertFalse(top["cias"]["locked"]); (SD / "luma/titles").mkdir(exist_ok=True); self.assertEqual([self.good("/api/files", {"path": p})["locked"] for p in ("/", "/luma", "/luma/titles", "/Nintendo 3DS")], [False, True, False, True])
        go("folder", "/", name="My things"); self.assertEqual(self.good("/api/put?path=/My%20things&name=a.txt", b"hello"), {}); self.assertEqual((SD / "My things/a.txt").read_bytes(), b"hello")
        self.assertEqual(self.good("/api/put?path=/My%20things&name=a.txt", b"bye"), {"exists": "a.txt"}); self.assertEqual((SD / "My things/a.txt").read_bytes(), b"hello"); self.good("/api/put?path=/My%20things&name=a.txt&over=1", b"bye")
        self.assertIn("Copied to", go("copy", "/My things/a.txt")["said"]); self.assertEqual((BOX / "home/a.txt").read_bytes(), b"bye"); go("copy", "/My things", folder=True); self.assertEqual((BOX / "home/My things/a.txt").read_bytes(), b"bye")
        go("rename", "/My things/a.txt", name="b.txt"); self.assertEqual(list(ls("/My things")), ["b.txt"]); self.assertEqual(go("delete", "/My things"), {"full": 1}); self.assertTrue((SD / "My things/b.txt").exists()); go("delete", "/My things", contents=True); self.assertFalse((SD / "My things").exists())
        for p in "/luma/config.ini", "/Nintendo 3DS", "/": self.bad("protected|place", "/api/file", {"do": "delete", "path": p, "contents": True})
        self.bad("encrypted", "/api/file", {"do": "copy", "path": "/Nintendo 3DS", "folder": True}); self.bad("isn't a place", "/api/files", {"path": "/a/../b"}); self.bad("can't use", "/api/file", {"do": "folder", "path": "/", "name": "a/b"}); self.bad("protected", "/api/put?path=/&name=boot.firm", b"x")
        self.assertEqual(list((BOX / "office").glob("*.part")), [])

    def test_switches_in_the_window(self):
        self.bad("sure", "/api/switch", {"what": "boot", "on": True}); self.bad("switched off", "/api/clock"); self.assertTrue(self.good("/api/files", {"path": "/luma"})["locked"])
        self.assertIn("unlocked", self.good("/api/switch", {"what": "boot", "on": True, "sure": True})["said"])
        s = self.ask("/api/state")[1]["console"]; self.assertEqual(s["switches"], {"boot": True, "clock": False}); self.assertIn("clock", s)
        self.assertFalse(self.good("/api/files", {"path": "/luma"})["locked"]); self.assertTrue(self.good("/api/files", {"path": "/Nintendo 3DS"})["locked"])
        self.good("/api/put?path=/luma&name=sw.txt", b"hi"); self.assertEqual((SD / "luma/sw.txt").read_bytes(), b"hi"); self.good("/api/file", {"do": "delete", "path": "/luma/sw.txt"})
        self.good("/api/switch", {"what": "boot", "on": False}); self.assertTrue(self.good("/api/files", {"path": "/luma"})["locked"]); self.bad("protected", "/api/put?path=/luma&name=sw.txt", b"hi")
        self.good("/api/switch", {"what": "clock", "on": True, "sure": True}); self.assertIn("went from", self.good("/api/clock")["said"]); self.good("/api/switch", {"what": "clock", "on": False})
        self.assertEqual(self.ask("/api/state")[1]["console"]["switches"], {"boot": False, "clock": False})

    def test_locks_agree(self):         # the window's idea of what is locked, against the 3DS's own
        for p in "/luma", "/luma/titles", "/luma/titles/x", "/luma/payloads/a", "/LUMA/Titles/x", "/luma/plugins/a/b", "/gm9/x", "/boot.firm", "/Boot.3dsx", "/3ds", "/3ds/PocketPost/x", "/3ds/PocketPost-mods/x", "/3ds/other", "/cias", "/Nintendo 3DS/a", "/lumas", "/a/long~1", "/a~b":
            try: pp.delete_file(p + ("" if (SD / p[1:]).exists() else "")); said = "gone"
            except pp.Problem as e: said = str(e)
            self.assertEqual(players.locked(p), "protected" in said, (p, said))
            (SD / "cias").mkdir(exist_ok=True)


for n in [n for n in dir(office.Office) if n.startswith("test_")]:
    setattr(Players, n, None)

if __name__ == "__main__":
    unittest.main()
