"""The developer desk of Pocket Post Office: watched projects, crashes, the live log, speed and pictures."""
import base64
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import threading
import time
from pathlib import Path

import pocket_post as pp

SKIP_FOLDERS = {"build", "obj", "bin", "out", "node_modules", "__pycache__"}        # and any that start with a dot
MADE = {".o", ".d", ".elf", ".cia", ".3dsx", ".smdh", ".map", ".lst", ".bnr", ".log", ".tmp", ".swp", ".pyc", ".exe"}
MANY = 20000
KEEP = 5                # programs kept for each game, to read its crashes with
HANDS = threading.Lock()                # this window does one thing to the 3DS at a time


def look_through(folder, everything=False):
    """Every file worth watching, with its size and time."""
    out = {}
    for at, folders, files in os.walk(folder):
        folders[:] = [f for f in folders if not f.startswith(".") and (everything or f.lower() not in SKIP_FOLDERS)]
        for f in files:
            if f.endswith("~") or f.startswith(".") or os.path.splitext(f)[1].lower() in ({".tmp", ".swp"} if everything else MADE):
                continue
            p = os.path.join(at, f)
            try:
                st = os.stat(p)
            except OSError:
                continue                # an editor was just replacing it
            out[p] = (st.st_size, st.st_mtime_ns)
            if len(out) > MANY:
                raise pp.Problem(f"That folder has more than {MANY} files. Choose the project's own folder.")
    return out


def changed(old, new):
    return {p for p in new if old.get(p) != new[p]} | (old.keys() - new.keys())


class Project:
    """A folder that is built and run, or copied to the SD card, each time something in it is saved."""
    def __init__(self, bench, d):
        self.bench, self.d = bench, d
        self.state, self.text, self.tail, self.at, self.job = "off", "", "", 0, None
        self.stop, self.thread, self.building = threading.Event(), None, None

    def shown(self):
        return {**self.d, "state": self.state, "on": bool(self.thread and self.thread.is_alive() and not self.stop.is_set()), "text": self.text, "tail": self.tail, "at": self.at}

    def say(self, state, text="", tail=None):
        self.state, self.text, self.at = state, text, time.time()
        if tail is not None:
            self.tail = tail

    def path(self, k):
        return Path(self.d["folder"]) / self.d[k] if self.d.get(k) else None        # a full path stays as it is

    def start(self):
        if self.thread and self.thread.is_alive():
            if not self.stop.is_set():
                return
            self.thread.join(5)             # just turned off, and still putting its things down
            if self.thread.is_alive():
                raise pp.Problem("It is still stopping. Try again in a moment.")
        if not Path(self.d["folder"]).is_dir():
            raise pp.Problem("That project's folder isn't there any more.")
        self.stop.clear()
        self.say("watching", "Save a file to begin.", "")
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def end(self):
        self.stop.set()
        p = self.building
        if p and p.poll() is None:
            if os.name == "nt":         # the command may have started others
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
            else:
                p.kill()
        self.say("off")

    def see(self):
        if self.d["kind"] == "copy":
            return look_through(self.d["folder"], True)
        if self.d["command"]:
            return look_through(self.d["folder"])
        try:
            st = os.stat(self.path("cia"))
            return {str(self.path("cia")): (st.st_size, st.st_mtime_ns)}
        except OSError:
            return {}

    def settled(self, new):
        """Wait until nothing is being written any more."""
        pause = .6 if self.d["command"] or self.d["kind"] == "copy" else 1.5
        while not self.stop.wait(pause):
            again = self.see()
            if again == new:
                return again
            new = again

    def run(self):
        try:
            self.known, self.pending, last, hand, made = {}, set(), set(), set(), set()
            seen = self.see()
            while not self.stop.wait(.7):
                new = self.see()
                if not changed(seen, new):
                    continue
                new = self.settled(new)
                if new is None:
                    return
                what, seen = self.edited(changed(seen, new), new), new
                if self.d["kind"] == "copy":
                    if what:
                        self.copy(what, new)
                    continue
                if not what:
                    continue
                hand |= what - last
                self.after = None
                self.build_and_send()
                if self.after is not None:
                    # A build may write into the folder it is built from. A file it made, or one that changed
                    # in two builds running, isn't an edit. Anything else saved meanwhile is, and builds again.
                    touched = changed(new, self.after)
                    for p in touched:
                        if p in self.after and (p not in new or p in (last | made) - hand):
                            made.add(p)
                            seen[p] = self.after[p]
                            self.edited({p}, self.after)
                    last = touched
        except Exception as e:
            if not self.stop.is_set():
                self.say("failed", str(e) if isinstance(e, pp.Problem) else f"Watching stopped ({type(e).__name__}: {e}).")
                self.stop.set()

    def edited(self, what, new):
        """Only what really reads differently: a build often writes the same file again."""
        out = set()
        for p in what:
            try:
                h = hashlib.sha256(Path(p).read_bytes()).digest() if p in new else None
            except OSError:
                h = b""
            if p not in self.known or self.known[p] != h:
                out.add(p)
            self.known[p] = h
        return out

    # ---- build and run
    def build(self):
        self.say("building", "Building", "")
        log = self.bench.home / f"build-{self.d['id']}.txt"
        with open(log, "wb") as f:
            env = {k: v for k, v in os.environ.items() if k.upper() != "NODEFAULTCURRENTDIRECTORYINEXEPATH"}      # so "build.bat" is found in its own folder
            self.building = p = subprocess.Popen(self.d["command"], shell=True, cwd=self.d["folder"], env=env, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                                                 **({"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}))
            while p.poll() is None and not self.stop.wait(.2):
                pass
        with open(log, "rb") as f:
            f.seek(max(0, os.path.getsize(log) - 6000))
            self.tail = "\n".join(f.read().decode("utf-8", "replace").replace("\r", "").splitlines()[-40:])
        return p.poll()

    def build_and_send(self):
        cia, elf = self.path("cia"), self.path("elf")
        mark = lambda: pp.fingerprint(cia) if cia.is_file() else None
        if self.d["command"]:
            old, code = mark(), self.build()
            if self.stop.is_set():
                return False
            self.after = self.see()
            if code:
                self.say("failed", "The build failed, so nothing was sent.")
                return False
            if not cia.is_file():
                self.say("failed", f"The build finished, but {cia.name} isn't where this project says.")
                return False
            if mark() == old:
                self.say("watching", f"The build finished, but {cia.name} didn't change, so nothing was sent.")
                return False
        if self.d.get("azahar"):
            self.say("watching", self.bench.desk.tools.azahar.run(cia))
            return True
        was = self.after
        program = elf.read_bytes() if elf and elf.is_file() else None       # this very build's, before the next one replaces it
        self.say("sending", "In line for the 3DS")
        self.job = self.bench.send(self.d["id"], self.d["name"], cia)
        while not self.stop.wait(.5):
            j = self.bench.job(self.job)
            if not j or j["state"] not in ("waiting", "sending"):
                break
            self.text = "Sending to the 3DS" if j["state"] == "sending" else "In line for the 3DS"
            if was is not None and j["state"] == "waiting" and j["turn"] and changed(was, look_through(self.d["folder"])):
                self.bench.take_out(j["turn"])          # a newer save makes this build old, so don't wait for it
        else:
            return False
        if j and j["state"] == "done":
            if program:
                self.bench.keep_program(cia, program)
            self.say("watching", "The newest build was installed and started.")
            return True
        self.say("watching" if j and j["state"] == "gone" else "failed", "Replaced by a newer save." if j and j["state"] == "gone" else j["text"] if j else "It was cleared from the line.")
        return False

    # ---- copy what changed
    def copy(self, what, new):
        root, sent = Path(self.d["folder"]), 0
        self.pending |= what
        self.say("sending", "Copying what changed")
        for p in sorted(self.pending):
            if p not in new:            # deleted here: the card keeps its copy
                self.pending.discard(p)
                continue
            there = self.d["to"].rstrip("/") + "/" + Path(p).relative_to(root).as_posix()
            try:
                with HANDS:
                    self.bench.folders(there.rpartition("/")[0])
                    pp.run("upload_file", {"local_path": p, "path": there, "overwrite": True})
            except pp.Problem as e:
                pp.finish_turn()
                self.say("failed", f"{Path(p).name}: {e} It tries again with your next save.")
                return
            self.pending.discard(p)
            sent += 1
            if self.stop.is_set():
                return
        self.say("watching", f"Copied {sent} file{'s' * (sent != 1)} to {self.d['to']}." if sent else "Files were removed here. The 3DS keeps its copies.")


class Bench:
    def __init__(self, home, desk):
        self.home, self.desk, self.made, self.seen_crash, self.crash_new = home, desk, set(), None, False
        home.mkdir(parents=True, exist_ok=True)
        try:
            kept = json.loads((home / "projects.json").read_text("utf-8"))
        except (OSError, ValueError):
            kept = []
        self.projects = {d["id"]: Project(self, d) for d in kept}       # all off until someone turns them on

    def save(self):
        tmp = self.home / "projects.tmp"
        tmp.write_text(json.dumps([p.d for p in self.projects.values()]), "utf-8")
        pp.patiently(lambda: os.replace(tmp, self.home / "projects.json"))

    # ---- projects
    def add(self, d):
        kind = d.get("kind")
        out = {k: " ".join(str(d.get(k) or "").split()) if k == "name" else str(d.get(k) or "").strip().strip('"') if k != "command" else str(d.get(k) or "").strip()
               for k in ("name", "folder", "command", "cia", "elf", "to")}
        folder = Path(out["folder"])
        if kind not in ("build", "copy") or not out["folder"] or not folder.is_absolute() or not folder.is_dir():
            raise pp.Problem("Choose the folder to watch first.")
        if kind == "build" and not out["cia"].lower().endswith(".cia"):
            raise pp.Problem("Say which .cia the build makes.")
        if kind == "copy" and (not out["to"].startswith("/") or not out["to"].strip("/") or ".." in out["to"].split("/")):
            raise pp.Problem("Say which folder on the SD card to copy to, like /luma/titles/0004000000000000/romfs.")
        i = secrets.token_hex(6)
        self.projects[i] = Project(self, {**out, "id": i, "kind": kind, "azahar": kind == "build" and bool(d.get("azahar")), "name": (out["name"] or folder.name)[:60]})
        self.save()
        return {"id": i}

    def project(self, i):
        if i not in self.projects:
            raise pp.Problem("There is no such project.")
        return self.projects[i]

    def change(self, i, do):
        p = self.project(i)
        if do == "on":
            p.start()
        elif do in ("off", "forget"):
            p.end()
            if do == "forget":          # only our note about it; the folder stays
                del self.projects[i]
                self.save()
        else:
            raise pp.Problem("Nothing here.")

    def send(self, project, name, cia):
        return self.desk.send_build(project, name, cia)

    def job(self, i):
        return next((j for j in self.desk.jobs() if j["id"] == i), None)

    def take_out(self, turn):
        try:
            pp.change_queue(turn, "remove")
        except pp.Problem:
            pass                        # its turn came in the meantime

    def folders(self, path):
        """Make a folder on the card, with the ones above it."""
        at = ""
        for part in path.strip("/").split("/"):
            at += "/" + part
            if at not in self.made:
                try:
                    pp.run("make_folder", {"path": at})
                except (pp.Dropped, pp.NoAnswer):
                    raise
                except pp.Problem:
                    pass                # most often it is there already; if not, the upload says so
                self.made.add(at)

    # ---- crashes
    def keep_program(self, cia, program):
        with open(cia, "rb") as f:
            info = pp.cia_info(f.read(1 << 16))
        if info:
            where = self.home / "programs"
            where.mkdir(exist_ok=True)
            (where / f"{info[0]}-{time.time_ns()}.elf").write_bytes(program)
            for old in sorted(where.glob(f"{info[0]}-*.elf"))[:-KEEP]:
                old.unlink(missing_ok=True)

    def choose_program(self, path):
        pp.Program(path)                # says so if it isn't one
        where = self.home / "programs"
        where.mkdir(exist_ok=True)
        shutil.copyfile(path, where / f"chosen-{time.time_ns()}.elf")
        for old in sorted(where.glob("chosen-*.elf"))[:-KEEP]:
            old.unlink(missing_ok=True)

    def programs(self, title):
        kept = list((self.home / "programs").glob("*.elf"))
        kept.sort(key=lambda p: (p.name.startswith(title + "-"), p.stat().st_mtime_ns), reverse=True)
        return [p for p in kept if p.name.startswith((title + "-", "chosen-"))] + [p.path("elf") for p in list(self.projects.values()) if p.d.get("elf") and p.path("elf").is_file()]

    def crashes(self, count=6):
        out = []
        found = pp.crash_dumps()
        for i in found[:count]:
            name = i["path"].rsplit("/", 1)[-1]
            kept = self.home / "dumps" / pp.safe_name(f"{i.get('modified', 0)}-{i.get('size', 0)}-{name}")
            if not kept.exists():
                kept.parent.mkdir(exist_ok=True)
                part = kept.with_suffix(".part")
                part.unlink(missing_ok=True)
                pp.fetch(i["path"], part)
                os.replace(part, kept)
            d = kept.read_bytes()
            r = pp.read_crash(d)
            out.append({"name": name, "when": i.get("modified", 0), "process": (r or {}).get("process", ""), "title": (r or {}).get("title_id", ""), "type": (r or {}).get("type", "unknown"),
                        "readable": bool(r), **self.explain(d, (r or {}).get("title_id", ""))})
        self.seen_crash, self.crash_new = found[0]["path"] if found else "", False
        return {"crashes": out, "more": max(0, len(found) - count)}

    def explain(self, d, title):
        """Only a program that matches the crash may name its lines."""
        for p in self.programs(title):
            try:
                text = pp.explain_crash(d, p)
            except (pp.Problem, OSError):
                continue
            if "matches this .elf" in text or "outside the program" in text and p.name.startswith(title + "-"):
                return {"lines": text.split("\n"), "known": True}
        return {"lines": [], "known": False}

    def came_back(self):
        """Pocket Post is open again, so see whether the game left a crash behind."""
        try:
            found = pp.crash_dumps()
        except pp.Problem:
            return
        top = found[0]["path"] if found else ""
        self.crash_new = self.crash_new or self.seen_crash is not None and bool(top) and top != self.seen_crash
        self.seen_crash = top

    # ---- the running game
    def speed(self):
        """Never resets the game's own counters, because a chat may be measuring too."""
        p = pp.in_game("GET", "/perf")
        return {k: p.get(k) for k in ("frames", "since_frame_ms", "cpu_ms", "gpu_ms", "p95", "worst", "heap_used", "heap_size", "linear_free", "values", "slider")} | {"at": time.time()}

    def log(self, live):
        text = pp.live_log() if live else pp.game_log(400)
        where, lines = ("", text.splitlines()) if live else (text.partition("\n")[0], text.splitlines()[1:])
        return {"where": where, "lines": lines[-400:]}

    def picture(self, keep):
        with HANDS, pp.my_turn("look", True):
            if keep:
                got = [x for x in pp.game_screenshot("both")]
                shots = [x["png"] for x in got if isinstance(x, dict)]
            else:
                shots = [pp.png(*pp.picture(w)) for w in ("top", "bottom")]
        return {"top": base64.b64encode(shots[0]).decode(), "bottom": base64.b64encode(shots[1]).decode(), "kept": str(pp.DOWNLOADS / "game pictures") if keep else ""}

    def games(self):
        pp.need("0.4.0")
        plugins = pp.call("GET", "/plugins")
        have = {g["id"]: g["ours"] for g in plugins["games"]}
        return {"loader": plugins["loader"], "games": sorted(({"id": t["id"], "name": t["name"] or t["id"], "on": have.get(t["id"]) is True, "other": have.get(t["id"]) is False}
                                                             for t in pp.titles()[0] if t["kind"] == "app"), key=lambda g: (not g["on"], g["name"].lower()))}

    def allow(self, title, on):
        with HANDS:
            return {"text": pp.run("see_and_play", {"title": title, "on": bool(on)})}


def running(addr):
    """The name and title id of the game that answers there."""
    h = pp.request(addr, "GET", "/hello", timeout=3)
    return {"name": str(h.get("name", "")), "title": str(h.get("title", "")) if re.fullmatch(r"[0-9a-f]{16}", str(h.get("title", ""))) else ""}
