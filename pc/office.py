"""Pocket Post Office: a window for the 3DS, and one command for build scripts. Works without Claude.

  pocketpost                                open the window
  pocketpost send game.cia                  install it, over an older version if there is one
  pocketpost send game.cia --start          then start it
  pocketpost send game.cia --start --close  first close this same game if a test build of it is running (anything unsaved is lost)
  pocketpost try game.cia                   run it in Azahar on this PC, without the 3DS
  pocketpost status | queue | pause | resume | stop

send waits in the same line as Claude's chats. More options: --keep (don't replace an installed version), --wait MINUTES
(longest wait in line, 60 if left out) and --name "My mod" (what the line shows).
It answers 0 when done, 1 when something went wrong, 2 for a mistyped command and 3 when --keep found it already installed.
"""
import argparse
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pocket_post as pp  # noqa: E402
import bench  # noqa: E402
import players  # noqa: E402
import tools  # noqa: E402
import updates  # noqa: E402

HERE = Path(__file__).resolve().parent
OFFICE = Path(os.environ.get("POCKETPOST_OFFICE", pp.CONFIG.with_name(".pocketpost-office")))
JOBS, OUTBOX, OPEN = OFFICE / "jobs", OFFICE / "outbox", OFFICE / "window.json"
MODS = OFFICE / "mods coming in"
NEWS, RELEASES = OFFICE / "updates.json", OFFICE / "updates"
DAY = 86400
ACTIVE = ("waiting", "sending")
STALE = 45              # seconds without a sign of life before a job counts as cut off
HIDDEN = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {"start_new_session": True}


# ------------------------------------------------------------------ jobs
# Each install from the window is a command of its own, with a small file that says how it is going. So it has its own
# place in the line, and carries on when the window closes.

def job_file(i):
    if not re.fullmatch(r"[0-9a-f]{12}", i or ""):
        raise pp.Problem("There is no such job.")
    return JOBS / f"{i}.json"


def read_job(i):
    try:
        return json.loads(pp.patiently(lambda: job_file(i).read_text("utf-8")))
    except (OSError, ValueError):
        raise pp.Problem("There is no such job.")


def write_job(i, d):
    JOBS.mkdir(parents=True, exist_ok=True)
    tmp = JOBS / f"{i}.{secrets.token_hex(3)}.tmp"
    tmp.write_text(json.dumps(d), "utf-8")
    pp.patiently(lambda: os.replace(tmp, job_file(i)))


def jobs():
    out = []
    for f in JOBS.glob("*.json"):
        try:
            j = read_job(f.stem)
        except pp.Problem:
            continue
        if j["state"] in ACTIVE and time.time() - j["at"] > STALE:
            j.update(state="failed", text="It was cut off before it finished.")
        out.append(j)
    return sorted(out, key=lambda j: j["made"])


class Job:
    """Tells the window how this command is going. Without a window it does nothing."""
    def __init__(self, i=None):
        self.i, self.lock = i, threading.Lock()
        self.d = read_job(i) if i else {}
        if i:
            threading.Thread(target=self.beat, daemon=True).start()

    def say(self, **kw):
        if self.i:
            with self.lock:
                self.d.update(kw, at=time.time())
                write_job(self.i, self.d)

    def beat(self):
        while True:
            time.sleep(5)
            if self.d.get("state") in ACTIVE:
                try:
                    self.say()
                except OSError:
                    pass


# ------------------------------------------------------------------ the one-line command

class Gone(pp.Problem):
    """The person took it out of the line."""


def stand_in_line(task, minutes, patience, say):
    end, told = time.monotonic() + patience * 60, None
    have, place, first = pp.line_up(task, minutes, True)
    with pp.queue() as q:
        n = pp.mine(q)["n"]
    pp.tell_console()
    while not have:
        if (place, first["n"]) != told:
            told = place, first["n"]
            say(n, place, pp.about(first))
        if time.monotonic() > end:
            raise pp.Problem(f"It waited {patience} minutes and it still wasn't its turn. {pp.about(first)}.")
        time.sleep(.5)
        with pp.queue() as q:
            if not pp.mine(q):
                raise Gone("It was taken out of the line, so nothing was sent.")
        have, place, first = pp.line_up(task, minutes, True)
    return n


def show_progress(stop):
    last = 0
    while not stop.wait(4):
        try:
            t = pp.transfer()
        except pp.Problem:
            continue
        part = 100 * t["got"] // t["total"] if t and t["total"] else 0
        if t and t["state"] != "running":
            if last != t["state"]:
                print("Paused." if t["state"] == "paused" else "The connection dropped. Looking for the 3DS...", flush=True)
            last = t["state"]
        elif t and (isinstance(last, str) or part >= last + 10):
            print(f"{part}%  ({pp.human(t['got'])} of {pp.human(t['total'])})", flush=True)
            last = part


def send(a):
    job, stop, done = Job(a.job), threading.Event(), ""
    pp.STAYS.append(True)               # so the line lets go of us soon after we are closed
    threading.Thread(target=pp.beating, daemon=True).start()
    pp.ME["name"] = pp.CHAT or " ".join(a.name.split())[:60] or "A build script"
    with pp.queue() as q:
        had = pp.mine(q)                # a script inside a chat's own turn
    try:
        p = pp.local_file(a.file)
        with open(p, "rb") as f:
            info = pp.cia_info(f.read(1 << 16))
            if not info:
                raise pp.Problem(f"{p.name} isn't a CIA, so there is nothing to install.")
        if not (had and had["since"]):
            def say(n, place, who):
                job.say(state="waiting", turn=n)
                print(f"Number {place} in line. {who}.", flush=True)
            n = stand_in_line(f"{'install and start' if a.start else 'install'} {p.name}"[:120], pp.guess({"local_path": str(p)}) + a.start, a.wait, say)
            job.say(turn=n)
        job.say(state="sending", text="")
        addr = pp.load().get("address", "127.0.0.1")
        if a.close and pp.is_pocketpost(addr, pp.GAME):
            game = bench.running(addr)
            if game["title"] != info[0]:        # it may be a game someone is playing
                raise pp.Problem(f"{game['name'] or 'Another game'} is running on the 3DS, and it isn't this one, so it was left alone. Close it, then send again.")
            print(pp.run("close_game", {}), flush=True)
        if not a.job:
            print(f"Sending {p.name} ({pp.human(p.stat().st_size)})", flush=True)
            threading.Thread(target=show_progress, args=(stop,), daemon=True).start()
        done = pp.run("install_cia", {"local_path": str(p), "replace": not a.keep})
        stop.set()
        print(done, flush=True)
        if a.start:
            print(pp.run("launch_title", {"title": re.search(r"title ([0-9a-f]{16})", done).group(1)}), flush=True)
        job.say(state="done", text="Installed and started." if a.start else "Installed.")
        return 0
    except pp.Problem as e:
        stop.set()
        exists = "already installed" in str(e)
        state = "exists" if exists else "gone" if isinstance(e, Gone) or "Stopped on the 3DS" in str(e) else "held" if isinstance(e, pp.Waiting) else "failed"
        text = ("It was installed, but didn't start. " if done else "") + str(e)
        job.say(state=state, text=text)
        print(text, file=sys.stderr)
        return 3 if exists else 1
    except Exception as e:              # the window should never show a job that stopped without a word
        job.say(state="failed", text=f"Something unexpected went wrong ({type(e).__name__}: {e}).")
        raise
    finally:
        stop.set()
        if not had:
            try:
                pp.finish_turn()
            except (pp.Problem, OSError):
                pass


def resume(a):
    job = Job(a.job)
    threading.Thread(target=pp.beating, daemon=True).start()
    pp.ME["name"] = pp.CHAT or "Pocket Post Office"
    job.say(state="sending", text="")
    try:
        text = pp.run("resume_transfer", {})
        job.say(state="done", text="Installed.")
        print(text)
        return 0
    except pp.Problem as e:
        job.say(state="held" if isinstance(e, pp.Waiting) else "failed", text=str(e))
        print(e, file=sys.stderr)
        return 1


def update_3ds(a):
    """Gives the 3DS the newest signed version, in its turn."""
    job = Job(a.job)
    pp.STAYS.append(True)
    threading.Thread(target=pp.beating, daemon=True).start()
    pp.ME["name"] = "Pocket Post Office"
    try:
        job.say(turn=stand_in_line("update Pocket Post", 3, 720, lambda n, place, who: job.say(state="waiting", turn=n)))
        job.say(state="sending", text="")
        st = pp.call("GET", "/status")
        if pp.number(st["version"]) >= pp.number(a.version):
            job.say(state="done", text=f"The 3DS already has {st['version']}.")
            return 0
        if 0 <= st["battery"] < 30 and not st["charging"]:
            raise pp.Problem("The 3DS's battery is under 30%. Plug it in, then try again.")
        print(pp.run("update_pocket_post", {"local_path": str(updates.get(a.version, "cia", RELEASES))}))
        job.say(state="done", text=f"Your 3DS now has Pocket Post {a.version}.")
        return 0
    except pp.Problem as e:
        job.say(state="gone" if isinstance(e, Gone) else "failed", text=str(e))
        print(e, file=sys.stderr)
        return 1
    except Exception as e:
        job.say(state="failed", text=f"Something unexpected went wrong ({type(e).__name__}: {e}).")
        raise
    finally:
        try:
            pp.finish_turn()
        except (pp.Problem, OSError):
            pass


def in_line(a, task, minutes, work):
    """A longer job for the window, in its turn. work does it and returns what to say."""
    job = Job(a.job)
    pp.STAYS.append(True)
    threading.Thread(target=pp.beating, daemon=True).start()
    pp.ME["name"] = "Pocket Post Office"
    try:
        job.say(turn=stand_in_line(task, minutes, 720, lambda n, place, who: job.say(state="waiting", turn=n)))
        job.say(state="sending", text="")
        with pp.my_turn(task, False, minutes):
            text = work(job)
        job.say(state="done", text=text)
        return 0
    except pp.Problem as e:
        job.say(state="gone" if isinstance(e, Gone) else "failed", text=str(e))
        return 1
    except Exception as e:
        job.say(state="failed", text=f"Something unexpected went wrong ({type(e).__name__}: {e}).")
        raise
    finally:
        try:
            pp.finish_turn()
        except (pp.Problem, OSError):
            pass


def add_mod(a):
    d = read_job(a.job)

    def work(job):
        room = OFFICE / "mod files" / a.job
        room.mkdir(parents=True, exist_ok=True)
        try:
            players.add_mod(job, d["mod"], room)
        finally:
            shutil.rmtree(room, ignore_errors=True)
        shutil.rmtree(MODS / a.job, ignore_errors=True)         # only ever the copy made when it was dropped here
        if not d["mod"]["on"]:
            return "Added, and off for now. Turn it on in the Mods tab."
        job.say(text="Turning it on")
        try:
            return "Added. " + players.switch(d["mod"]["id"], "on")
        except (pp.Dropped, pp.NoAnswer):
            raise
        except pp.Problem as e:
            return f"Added, but it's off. {e}"
    return in_line(a, f"add the mod {d['name'][:40]}", 2 + d["size"] // 30_000_000 + d["mod"]["pick"]["files"] // 200, work)


def back_up_saves(a):
    def work(job):
        job.say(text="Copying saves to this PC")
        new = 0
        while True:                     # it pauses every few minutes, and carries on where it was
            said = pp.save_backups_to_pc()
            new += int(re.search(r"(\d+) new or changed", said)[1])
            bad = re.search(r"(\d+) didn't work", said)
            if "Paused with" not in said:
                return f"Every save is backed up. {new} were new or changed." if not bad else f"{new} were new or changed, and {bad[1]} didn't work: " + " ".join(x.strip() for x in said.splitlines() if x.startswith("  ") and not x.startswith("  saved"))
    return in_line(a, "back up every save", 5, work)


# ------------------------------------------------------------------ the window
# A page shown by the browser engine that comes with Windows. Only this PC can reach it, and every request needs a secret
# that was made when the window opened.

class Desk:
    def __init__(self):
        self.key, self.seen, self.console = secrets.token_urlsafe(24), time.time(), {"state": "looking"}
        self.wake, self.picking, self.jobs = threading.Event(), threading.Lock(), jobs
        self.bench, self.tools = bench.Bench(OFFICE / "desk", self), tools.Tools(OFFICE / "tools", self)
        self.saves, self.coming = players.Saves(OFFICE / "saves"), {}
        self.restart, self.updating, self.checking = False, threading.Lock(), ""
        try:
            self.news = dict(json.loads(NEWS.read_text("utf-8")))
        except (OSError, ValueError, TypeError):
            self.news = {}

    def watch(self):
        """What the 3DS is doing, asked only while somebody is looking."""
        while True:
            if time.time() - self.seen < 90:
                before, self.console = self.console["state"], self.ask()
                players.BOOT_OPEN = bool(self.console.get("switches", {}).get("boot"))
                if self.console["state"] == "here" and before != "here" and not self.console.get("transfer"):
                    self.bench.came_back()
                try:
                    self.match_3ds()
                except (pp.Problem, OSError):
                    pass
            self.wake.wait(2 if self.console["state"] == "here" else 4)
            self.wake.clear()

    # ---- newer versions
    def remember(self, **kw):
        self.news.update(kw)
        tmp = NEWS.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.news), "utf-8")
        pp.patiently(lambda: os.replace(tmp, NEWS))

    def look_for_news(self):
        """Once a day, while the window is open."""
        while True:
            if time.time() - self.news.get("at", 0) > DAY or self.news.get("at", 0) > time.time():
                try:
                    self.check()
                except (pp.Problem, OSError):
                    time.sleep(1800)    # no internet, most likely
            time.sleep(60)

    def check(self):
        try:
            self.remember(newest=updates.newest(), at=time.time())
            self.checking = ""
        except pp.Problem as e:
            self.checking = str(e)
            raise

    def shown_news(self):
        n, c = self.news.get("newest"), self.console
        has = c.get("version") if c["state"] == "here" else None
        late = lambda v: bool(n and v and pp.number(v) < pp.number(n))
        return {"newest": n, "at": self.news.get("at"), "error": self.checking, "skipped": bool(n and self.news.get("skip") == n), "pc": late(pp.VERSION), "why": updates.own_files(),
                "console": has, "late": late(has), "then": bool(n and self.news.get("then") == n)}

    def update(self, do):
        n = self.news.get("newest")
        if do == "check":
            return self.check()
        if not n:
            raise pp.Problem("Check for a new version first.")
        if do == "skip":
            return self.remember(skip=n, then="")
        if do == "3ds":
            return self.update_console(n)
        if do != "pc":
            raise pp.Problem("That isn't something an update can do.")
        if any(j["state"] in ACTIVE for j in jobs()):
            raise pp.Problem("Something is still on its way to the 3DS. Update when it's done.")
        if any(p.shown()["on"] for p in self.bench.projects.values()):
            raise pp.Problem("Turn your projects off first, so the update can't land in the middle of a build.")
        if not self.updating.acquire(blocking=False):
            raise pp.Problem("The update is already on its way.")
        try:
            updates.put(n, RELEASES)
            self.remember(then=n)       # the yes was for both, so the 3DS follows as soon as it's there
            self.restart = True
        finally:
            self.updating.release()

    def match_3ds(self):
        n, c = self.news.get("then"), self.console
        if not n or self.restart or c["state"] != "here" or c.get("transfer"):
            return
        if pp.number(pp.VERSION) >= pp.number(n):       # only once this PC has it
            self.remember(then="")
            if pp.number(c["version"]) < pp.number(n):
                self.update_console(n)

    def update_console(self, n):
        for j in jobs():
            if "update" in j:
                if j["state"] in ACTIVE:
                    raise pp.Problem("That update is already on its way.")
                self.clear(j["id"])
        i = secrets.token_hex(6)
        write_job(i, {"id": i, "file": "", "name": f"Pocket Post {n}", "size": 0, "start": False, "copy": False, "update": n,
                      "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time()})
        self.go(i)

    def ask(self):
        try:
            cfg = pp.load()
            at = pp.locate(cfg)
            if at and "key" not in cfg:
                return {"state": "unpaired"}
            if at:
                return {"state": "here", **pp.call("GET", "/status")}
            if "key" in cfg and cfg.get("address") and pp.is_pocketpost(cfg["address"], pp.GAME):
                return {"state": "game", **bench.running(cfg["address"])}
            return {"state": "away", "paired": "key" in cfg}
        except pp.Problem as e:
            return {"state": "unpaired"} if "recognise" in str(e) else {"state": "away", "paired": True}
        except Exception as e:
            return {"state": "away", "paired": True, "why": f"{type(e).__name__}: {e}"}

    def state(self):
        self.seen, now = time.time(), time.time()
        with pp.queue() as q:
            turns = [{"n": e["n"], "name": e["name"], "task": e["task"], "minutes": e["minutes"], "has": bool(e["since"]), "busy": e["busy"],
                      "left": max(0, round(((e["busy"] and e.get("ready") or e["until"]) - now) / 60)) if e["since"] else 0} for e in q["turns"]]
        return {"console": self.console, "turns": turns, "jobs": [{k: v for k, v in j.items() if k != "file"} for j in jobs()],
                "projects": [p.shown() for p in list(self.bench.projects.values())], "crash": self.bench.crash_new, "tools": self.tools.shown(), "news": self.shown_news(), "editing": self.saves.shown(),
                "command": str(HERE.parent / "pocketpost.bat"), "version": pp.VERSION}

    # ---- what the buttons do
    def take_in(self, name, size, read, start):
        """A game that came in as bytes: dropped here, or from another program. The copy goes when its row is cleared."""
        OUTBOX.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(OUTBOX).free < size + 500e6:
            raise pp.Problem("This PC's drive is too full to copy that here. Use Choose files instead, which needs no copy.")
        part = OUTBOX / f"{secrets.token_hex(6)}.part"
        try:
            with open(part, "wb") as f:
                left = size
                while left:
                    d = read(min(1 << 20, left))
                    if not d:
                        raise pp.Problem("The file didn't arrive whole.")
                    f.write(d)
                    left -= len(d)
            i = secrets.token_hex(6)
            (OUTBOX / i).mkdir()
            os.replace(part, OUTBOX / i / name)
        finally:
            part.unlink(missing_ok=True)
        write_job(i, {"id": i, "file": str(OUTBOX / i / name), "name": name, "size": size, "start": bool(start), "copy": True,
                      "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time()})
        self.go(i)
        return i

    # ---- mods and saves
    def mod_folder(self, i):
        if i not in self.coming:
            raise pp.Problem("That mod isn't here any more. Add it again.")
        return MODS / i

    def mod_begin(self):
        i = secrets.token_hex(6)
        self.coming[i] = None
        (MODS / i).mkdir(parents=True)
        return {"id": i}

    def mod_file(self, i, name, size, read):
        """One file of a mod that was dropped here."""
        to = self.mod_folder(i) / "in"
        parts = name.split("/")
        if not all(players.good_name(p) for p in parts):
            raise pp.Problem(f"{name} has a name that can't be used.")
        to = to.joinpath(*parts)
        if shutil.disk_usage(MODS).free < size + 500e6:
            raise pp.Problem("This PC's drive is too full to copy that here.")
        to.parent.mkdir(parents=True, exist_ok=True)
        with open(to, "xb") as f:
            while size:
                d = read(min(1 << 20, size))
                if not d:
                    raise pp.Problem("The file didn't arrive whole.")
                f.write(d)
                size -= len(d)

    def mod_look(self, i, src=None):
        """What is in it, and which games it could be for."""
        if src is None:
            got = list((self.mod_folder(i) / "in").iterdir())
            src = got[0] if len(got) == 1 else self.mod_folder(i) / "in"
        name = src.stem if src.is_file() else src.name if src.name != "in" else "My mod"
        picks = players.choices(players.files_in(src))
        with bench.HANDS, players.look():
            have = sorted(players.games().values(), key=lambda g: g["name"].lower())
        self.coming[i] = {"src": str(src), "picks": picks}
        return {"id": i, "name": name[:60], "picks": picks, "games": have}

    def mod_add(self, d):
        i = d["id"]
        self.mod_folder(i)
        c = self.coming[i]
        pick = c["picks"][int(d["pick"])]
        players.wanted(players.files_in(c["src"]), pick)      # says now, not halfway, if something in it can't be used
        if not re.fullmatch(players.GAMES, pp.title_id(d["title"])):
            raise pp.Problem("That is a system title. Pocket Post never touches those.")
        name = str(d["name"]).strip()[:60] or "My mod"
        write_job(i, {"id": i, "file": "", "name": name, "size": pick["size"], "start": False, "copy": True, "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time(),
                      "mod": {"id": i, "src": c["src"], "pick": pick, "title": pp.title_id(d["title"]), "name": name, "on": bool(d.get("on"))}})
        del self.coming[i]
        self.go(i)

    def mod_drop(self, i):
        if self.coming.pop(i, 0) != 0:
            shutil.rmtree(MODS / i, ignore_errors=True)

    def all_saves(self):
        for j in jobs():
            if "saves" in j:
                if j["state"] in ACTIVE:
                    raise pp.Problem("That's already on its way.")
                self.clear(j["id"])
        i = secrets.token_hex(6)
        write_job(i, {"id": i, "file": "", "name": "Back up every save", "size": 0, "start": False, "copy": False, "saves": True, "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time()})
        self.go(i)

    def add(self, path, start=False, copy=False):
        i = secrets.token_hex(6)
        write_job(i, {"id": i, "file": str(path), "name": Path(path).name, "size": os.path.getsize(path), "start": bool(start), "copy": copy,
                      "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time()})
        self.go(i)
        return i

    def send_build(self, project, name, cia):
        """A watched project's newest build. It goes over the last one, and only that same game is closed for it."""
        for j in jobs():
            if j.get("project") == project and j["state"] not in ACTIVE:
                self.clear(j["id"])
        i = secrets.token_hex(6)
        write_job(i, {"id": i, "file": str(cia), "name": f"{name} ({cia.name})", "size": os.path.getsize(cia), "start": True, "copy": False, "project": project,
                      "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time()})
        self.go(i, True)
        return i

    def go(self, i, replace=False):
        j = read_job(i)
        if j["state"] in ACTIVE and time.time() - j["at"] < STALE and j["turn"]:
            raise pp.Problem("That one is already on its way.")
        j.update(state="waiting", text="", turn=0, at=time.time())
        write_job(i, j)
        if "update" in j:
            return self.spawn("update3ds", j["update"], "--job", i)
        if "mod" in j or "saves" in j:
            return self.spawn("addmod" if "mod" in j else "saves", "--job", i)
        replace = replace or "project" in j
        self.spawn("send", j["file"], "--job", i, "--name", "Pocket Post Office", "--wait", "720", *(["--close"] if "project" in j else []), *(["--start"] if j["start"] else []), *([] if replace else ["--keep"]))

    def spawn(self, *args):
        env = {k: v for k, v in os.environ.items() if k != "POCKETPOST_CHAT"}
        subprocess.Popen([sys.executable, str(Path(__file__).resolve()), *args], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True, **HIDDEN)

    def clear(self, i):
        j = next((j for j in jobs() if j["id"] == i), None)
        if not j:
            return
        if j["state"] in ACTIVE:
            raise pp.Problem("That one is still on its way.")
        if j["copy"]:                   # only ever the copy made when it was dropped here
            shutil.rmtree((MODS if "mod" in j else OUTBOX) / i, ignore_errors=True)
        job_file(i).unlink(missing_ok=True)

    def transfer(self, do):
        if do in ("pause", "stop"):
            (pp.pause_transfer if do == "pause" else pp.stop_transfer)()
        elif do == "go":
            t = pp.transfer()
            if t and t["state"] == "paused":
                pp.control("go")
            else:
                held = next((j for j in jobs() if j["state"] in ("held", "failed") and t and j["name"][:50] == t["name"]), None)
                self.spawn("resume", *(["--job", held["id"]] if held else []))
        else:
            raise pp.Problem("That isn't something a transfer can do.")
        self.wake.set()

    def pick(self, start):
        return [self.add(Path(p), start) for p in self.choose("cias")]

    def choose(self, what):
        """Windows' own chooser, so big files needn't be copied first."""
        ask = {"cias": "list(f.askopenfilenames(parent=r, title='Choose games to send', filetypes=[('3DS installers', '*.cia')]))",
               "cia": "[f.askopenfilename(parent=r, title='Choose the .cia the build makes', filetypes=[('3DS installers', '*.cia')])]",
               "elf": "[f.askopenfilename(parent=r, title='Choose the .elf from the build', filetypes=[('Programs with names', '*.elf')])]",
               "azahar": "[f.askopenfilename(parent=r, title='Choose azahar.exe', filetypes=[('Azahar', 'azahar*.exe')])]",
               "folder": "[f.askdirectory(parent=r, title='Choose the folder to watch')]",
               "mod folder": "[f.askdirectory(parent=r, title='Choose the mod\\'s folder')]",
               "mod zip": "[f.askopenfilename(parent=r, title='Choose the mod', filetypes=[('Zip files', '*.zip')])]",
               "editor": "[f.askopenfilename(parent=r, title='Choose your save editor', filetypes=[('Programs', '*.exe')])]",
               "files": "list(f.askopenfilenames(parent=r, title='Choose files to copy to the SD card'))"}[what]
        if not self.picking.acquire(blocking=False):
            raise pp.Problem("The file chooser is already open. It may be behind this window.")
        try:
            code = ("import tkinter as t, json; from tkinter import filedialog as f; r = t.Tk(); r.withdraw(); r.attributes('-topmost', True);"
                    f"print(json.dumps({ask}))")
            out = subprocess.run([sys.executable.replace("pythonw", "python"), "-c", code], capture_output=True, text=True, encoding="ascii", **HIDDEN).stdout
            return [os.path.normpath(p) for p in json.loads(out or "[]") if p]
        finally:
            self.picking.release()


class Web(BaseHTTPRequestHandler):
    desk = None
    protocol_version = "HTTP/1.1"
    timeout = 60

    def log_message(self, *a):
        pass

    def answer(self, status, data, kind="application/json", keep=True):
        if not isinstance(data, bytes):
            data = json.dumps(data).encode()
        self.send_response(status)
        for k, v in (("Content-Type", kind), ("Content-Length", str(len(data))), ("Cache-Control", "no-store"), ("X-Content-Type-Options", "nosniff"), ("X-Frame-Options", "DENY"),
                     ("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; style-src 'unsafe-inline'; script-src 'unsafe-inline'; frame-ancestors 'none'")):
            self.send_header(k, v)
        if not keep:
            self.close_connection = True
            self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def allowed(self):
        host = f"127.0.0.1:{self.server.server_port}"
        return self.headers.get("Host") == host and self.headers.get("Origin", f"http://{host}") == f"http://{host}"

    def has_key(self):
        return secrets.compare_digest(self.headers.get("X-Key", "").encode(), self.desk.key.encode())

    def do_GET(self):
        if not self.allowed():
            return self.answer(403, {"error": "No."}, keep=False)
        path = urlsplit(self.path).path
        art = re.fullmatch(r"/art/([a-z]+(?:_?\d)?)\.png", path)
        if path == "/":
            return self.answer(200, (HERE / "office.html").read_bytes(), "text/html; charset=utf-8")
        if art and (HERE.parent / "art/raw" / f"{art[1]}.png").is_file():
            return self.answer(200, (HERE.parent / "art/raw" / f"{art[1]}.png").read_bytes(), "image/png")
        if path == "/api/state" and self.has_key():
            return self.answer(200, self.desk.state())
        self.answer(404, {"error": "Nothing here."})

    def do_POST(self):
        size = int(self.headers.get("Content-Length") or 0)
        if not self.allowed() or not self.has_key() or size < 0:
            return self.answer(403, {"error": "No."}, keep=False)
        try:
            u = urlsplit(self.path)
            if u.path in ("/api/drop", "/api/mod-file", "/api/put"):
                return self.answer(200, self.take(u.path, parse_qs(u.query), size) or {})
            if size > 10000:
                return self.answer(413, {"error": "Too long."}, keep=False)
            self.answer(200, self.act(u.path, json.loads(self.rfile.read(size) or b"{}")) or {})
        except pp.Problem as e:
            self.answer(409, {"error": str(e)}, keep=u.path not in ("/api/drop", "/api/mod-file", "/api/put"))
        except (OSError, ValueError, KeyError, TypeError) as e:
            self.answer(400, {"error": f"That didn't work ({type(e).__name__}: {e})."}, keep=False)

    def act(self, path, d):
        desk = self.desk
        if path == "/api/pick":
            return {"added": len(desk.pick(d.get("start")))}
        if path == "/api/transfer":
            return desk.transfer(d["do"])
        if path == "/api/turn":
            pp.change_queue(int(d["n"]), d["to"])
        elif path == "/api/job":
            desk.clear(d["id"]) if d["do"] == "clear" else desk.go(d["id"], d["do"] == "replace")
        elif path == "/api/choose":
            return {"path": (desk.choose(d["what"]) or [""])[0]}
        elif path == "/api/project":
            return desk.bench.add(d) if d.get("do") == "add" else desk.bench.change(d["id"], d["do"])
        elif path == "/api/crashes":
            return desk.bench.crashes()
        elif path == "/api/program":
            p = desk.choose("elf")
            if p:
                desk.bench.choose_program(p[0])
            return desk.bench.crashes()
        elif path == "/api/speed":
            return desk.bench.speed()
        elif path == "/api/log":
            return desk.bench.log(bool(d.get("live")))
        elif path == "/api/picture":
            return desk.bench.picture(bool(d.get("keep")))
        elif path == "/api/games":
            return desk.bench.games()
        elif path == "/api/allow":
            return desk.bench.allow(d["id"], d["on"])
        elif path == "/api/update":
            desk.update(d["do"])
        elif path == "/api/switch":
            if d["on"] and not d.get("sure"):
                raise pp.Problem("Say you're sure first.")
            said = pp.set_switch(d["what"], bool(d["on"]))
            desk.console = desk.ask()
            players.BOOT_OPEN = bool(desk.console.get("switches", {}).get("boot"))
            return {"said": said}
        elif path == "/api/3d":
            return {"said": pp.game_3d(depth=d.get("depth"), off=bool(d.get("off")))}
        elif path == "/api/clock":
            said = pp.set_clock()
            desk.console = desk.ask()
            return {"said": said}
        elif path == "/api/senders":
            desk.tools.listen(d["on"])
        elif path == "/api/azahar":
            p = desk.choose("azahar" if d["do"] == "find" else "cia")
            if not p:
                return {}
            return desk.tools.choose_azahar(p[0]) if d["do"] == "find" else {"said": desk.tools.azahar.run(p[0])}
        elif path == "/api/mods":
            return players.mods()
        elif path == "/api/mod":
            if d["do"] == "adopt":
                return players.adopt(d["id"])
            return {"said": players.switch(d["id"], d["do"])}
        elif path == "/api/mod-begin":
            return desk.mod_begin()
        elif path == "/api/mod-look":
            return desk.mod_look(d["id"])
        elif path == "/api/mod-choose":
            p = desk.choose("mod zip" if d.get("zip") else "mod folder")
            return desk.mod_look(desk.mod_begin()["id"], Path(p[0])) if p else {}
        elif path == "/api/mod-add":
            desk.mod_add(d)
        elif path == "/api/mod-drop":
            desk.mod_drop(d["id"])
        elif path == "/api/saves":
            return desk.saves.listed()
        elif path == "/api/save":
            s, do = desk.saves, d["do"]
            if do == "all":
                return desk.all_saves()
            if do == "older":
                return s.older(d["id"], d["which"])
            if do == "put":
                return s.put_back(d["id"], d.get("sure") or False)
            if do == "editor":
                p = desk.choose("editor")
                return s.choose_editor(d["id"], p[0]) if p else {}
            {"edit": s.edit, "show": s.show, "finish": s.finish}[do](d["id"])
        elif path == "/api/saves-folder":
            desk.saves.base.mkdir(parents=True, exist_ok=True)
            os.startfile(desk.saves.base) if os.name == "nt" else subprocess.Popen(["xdg-open", str(desk.saves.base)])
        elif path == "/api/files":
            return players.folder(d["path"])
        elif path == "/api/file":
            return players.file_action(d)
        elif path == "/api/files-choose":
            return {"exists": [x["exists"] for x in (players.put_file(p, d["path"], Path(p).name, False) for p in desk.choose("files")) if x]}
        elif path == "/api/pictures-folder":
            where = pp.DOWNLOADS / "game pictures"
            where.mkdir(parents=True, exist_ok=True)
            os.startfile(where) if os.name == "nt" else subprocess.Popen(["xdg-open", str(where)])
        elif path == "/api/pair":
            if not re.fullmatch(r"\s*\d{3}\s?\d{3}\s*", str(d["code"])):
                raise pp.Problem("The code is the six digits on the 3DS's bottom screen.")
            pp.pair_3ds(d["code"])
            pp.SESSIONS.clear()
            desk.wake.set()
        else:
            raise pp.Problem("Nothing here.")

    def take(self, path, query, size):
        if path == "/api/drop":
            return self.drop(query, size)
        if path == "/api/mod-file":
            return self.desk.mod_file(query["id"][0], query["name"][0], size, self.rfile.read)
        i = secrets.token_hex(6)        # a file for the SD card: copied here, sent, and removed again
        part = OFFICE / f"{i}.part"
        try:
            if shutil.disk_usage(OFFICE).free < size + 500e6:
                raise pp.Problem("This PC's drive is too full to copy that here.")
            with open(part, "wb") as f:
                left = size
                while left:
                    d = self.rfile.read(min(1 << 20, left))
                    if not d:
                        raise pp.Problem("The file didn't arrive whole.")
                    f.write(d)
                    left -= len(d)
            return players.put_file(part, query["path"][0], query["name"][0], query.get("over") == ["1"])
        finally:
            part.unlink(missing_ok=True)

    def drop(self, query, size):
        """A file dropped on the window. The page can't say where it is, so it is copied here and removed afterwards."""
        name = pp.safe_name(query["name"][0])
        if not name.lower().endswith(".cia"):
            raise pp.Problem(f"{name} isn't a .cia file.")
        return {"id": self.desk.take_in(name, size, self.rfile.read, query.get("start") == ["1"])}


def already_open():
    """The address of a window that is running now."""
    import http.client
    try:
        w = json.loads(OPEN.read_text("utf-8"))
        c = http.client.HTTPConnection("127.0.0.1", w["port"], timeout=3)
        c.request("GET", "/api/state", headers={"X-Key": w["key"]})
        return f"http://127.0.0.1:{w['port']}/#{w['key']}" if c.getresponse().status == 200 else None
    except (OSError, ValueError, KeyError, http.client.HTTPException):
        return None


def browser():
    for base in ("ProgramFiles(x86)", "ProgramFiles", "LocalAppData"):
        for name in (r"Microsoft\Edge\Application\msedge.exe", r"Google\Chrome\Application\chrome.exe"):
            p = Path(os.environ.get(base, "")) / name
            if os.environ.get(base) and p.is_file():
                return str(p)
    return shutil.which("msedge") or shutil.which("google-chrome") or shutil.which("chromium")


def show(url):
    b = browser()
    if not b:
        import webbrowser
        webbrowser.open(url)
        return None
    return subprocess.Popen([b, f"--app={url}", f"--user-data-dir={OFFICE / 'browser'}", "--window-size=780,860", "--no-first-run", "--no-default-browser-check",
                             "--disable-sync", "--disable-background-timer-throttling"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def window(a):
    OFFICE.mkdir(parents=True, exist_ok=True)
    url = already_open()
    if url:
        if not a.quiet:
            show(url)
        return 0
    kept = {j["id"] for j in jobs()}
    for d in OUTBOX.glob("*") if OUTBOX.exists() else ():       # copies whose job is gone
        if d.is_dir() and d.name not in kept and re.fullmatch(r"[0-9a-f]{12}", d.name):
            shutil.rmtree(d, ignore_errors=True)
    for d in MODS.glob("*") if MODS.exists() else ():           # mods nobody finished adding
        if d.is_dir() and d.name not in kept and re.fullmatch(r"[0-9a-f]{12}", d.name):
            shutil.rmtree(d, ignore_errors=True)
    desk = Web.desk = Desk()
    desk.key = os.environ.pop("POCKETPOST_WINDOW_KEY", "") or desk.key
    server = ThreadingHTTPServer(("127.0.0.1", a.port), Web)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    threading.Thread(target=desk.watch, daemon=True).start()
    threading.Thread(target=desk.look_for_news, daemon=True).start()
    fd = os.open(OPEN, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump({"port": server.server_port, "key": desk.key}, f)
    url = f"http://127.0.0.1:{server.server_port}/#{desk.key}"
    try:
        shown = None if a.quiet or a.stay else show(url)
        if a.quiet:
            print(url, flush=True)
        while True:                     # until the window is closed
            time.sleep(1)
            if desk.restart:
                return 0
            quiet = time.time() - desk.seen
            if not a.quiet and (shown and shown.poll() is not None and quiet > 8 or not shown and quiet > 180):
                return 0
    except KeyboardInterrupt:
        return 0
    finally:
        for p in list(desk.bench.projects.values()):
            p.end()
        desk.tools.senders.stop()
        OPEN.unlink(missing_ok=True)
        if desk.restart:                # the new version takes over this page
            server.shutdown()
            server.server_close()
            subprocess.Popen([sys.executable, str(Path(__file__).resolve()), "window", "--stay", "--port", str(server.server_port)], env={**os.environ, "POCKETPOST_WINDOW_KEY": desk.key},
                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True, **HIDDEN)


def main(argv):
    if sys.stdout:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(prog="pocketpost", usage="pocketpost [send FILE | try FILE | status | queue | pause | resume | stop]", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter, add_help=False)
    ap.add_argument("-h", "--help", action="store_true")
    sub = ap.add_subparsers(dest="do")
    s = sub.add_parser("send", usage="pocketpost send FILE [--start] [--close] [--keep] [--wait MINUTES] [--name NAME]")
    s.add_argument("file")
    for o in ("--start", "--close", "--keep"):
        s.add_argument(o, action="store_true")
    s.add_argument("--wait", type=int, default=60)
    s.add_argument("--name", default="A build script")
    r = sub.add_parser("resume")
    sub.add_parser("try").add_argument("file")
    u = sub.add_parser("update3ds")
    u.add_argument("version")
    sub.add_parser("addmod").add_argument("--job", required=True)
    sub.add_parser("saves").add_argument("--job", required=True)
    for x in (s, r, u):
        x.add_argument("--job", help=argparse.SUPPRESS)
    w = sub.add_parser("window")
    w.add_argument("--quiet", action="store_true", help=argparse.SUPPRESS)         # for the tests: no browser
    w.add_argument("--stay", action="store_true", help=argparse.SUPPRESS)          # after an update: the page is already open
    w.add_argument("--port", type=int, default=0, help=argparse.SUPPRESS)
    for n in ("status", "queue", "pause", "stop"):
        sub.add_parser(n)
    a = ap.parse_args(argv or ["window"])
    if a.help or not a.do:
        print(__doc__)
        return 0
    if a.do in ("send", "resume", "window", "update3ds", "addmod", "saves"):
        return {"send": send, "resume": resume, "window": window, "update3ds": update_3ds, "addmod": add_mod, "saves": back_up_saves}[a.do](a)
    try:
        if a.do == "try":
            print(tools.Tools(OFFICE / "tools").azahar.run(a.file))
            return 0
        print(pp.run({"status": "status", "queue": "show_queue", "pause": "pause_transfer", "stop": "stop_transfer"}[a.do], {}))
        return 0
    except pp.Problem as e:
        print(e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
