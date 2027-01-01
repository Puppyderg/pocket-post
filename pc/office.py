"""Pocket Post Office: a window for the 3DS, and one command for build scripts. Works without Claude.

  pocketpost                                open the window
  pocketpost send game.cia                  install it, over an older version if there is one
  pocketpost send game.cia --start          then start it
  pocketpost send game.cia --start --close  first close this same game if a test build of it is running (anything unsaved is lost)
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

HERE = Path(__file__).resolve().parent
OFFICE = Path(os.environ.get("POCKETPOST_OFFICE", pp.CONFIG.with_name(".pocketpost-office")))
JOBS, OUTBOX, OPEN = OFFICE / "jobs", OFFICE / "outbox", OFFICE / "window.json"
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


# ------------------------------------------------------------------ the window
# A page shown by the browser engine that comes with Windows. Only this PC can reach it, and every request needs a secret
# that was made when the window opened.

class Desk:
    def __init__(self):
        self.key, self.seen, self.console = secrets.token_urlsafe(24), time.time(), {"state": "looking"}
        self.wake, self.picking, self.jobs = threading.Event(), threading.Lock(), jobs
        self.bench = bench.Bench(OFFICE / "desk", self)

    def watch(self):
        """What the 3DS is doing, asked only while somebody is looking."""
        while True:
            if time.time() - self.seen < 90:
                before, self.console = self.console["state"], self.ask()
                if self.console["state"] == "here" and before != "here" and not self.console.get("transfer"):
                    self.bench.came_back()
            self.wake.wait(2 if self.console["state"] == "here" else 4)
            self.wake.clear()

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
                "projects": [p.shown() for p in list(self.bench.projects.values())], "crash": self.bench.crash_new,
                "command": str(HERE.parent / "pocketpost.bat"), "version": pp.VERSION}

    # ---- what the buttons do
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
            shutil.rmtree(OUTBOX / i, ignore_errors=True)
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
               "folder": "[f.askdirectory(parent=r, title='Choose the folder to watch')]"}[what]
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
            if u.path == "/api/drop":
                return self.answer(200, self.drop(parse_qs(u.query), size))
            if size > 10000:
                return self.answer(413, {"error": "Too long."}, keep=False)
            self.answer(200, self.act(u.path, json.loads(self.rfile.read(size) or b"{}")) or {})
        except pp.Problem as e:
            self.answer(409, {"error": str(e)}, keep=u.path != "/api/drop")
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

    def drop(self, query, size):
        """A file dropped on the window. The page can't say where it is, so it is copied here and removed afterwards."""
        name = pp.safe_name(query["name"][0])
        if not name.lower().endswith(".cia"):
            raise pp.Problem(f"{name} isn't a .cia file. Mods and saves come in a later version.")
        OUTBOX.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(OUTBOX).free < size + 500e6:
            raise pp.Problem("This PC's drive is too full to copy that here. Use Choose files instead, which needs no copy.")
        part = OUTBOX / f"{secrets.token_hex(6)}.part"
        try:
            with open(part, "wb") as f:
                left = size
                while left:
                    d = self.rfile.read(min(1 << 20, left))
                    if not d:
                        raise pp.Problem("The file didn't arrive whole.")
                    f.write(d)
                    left -= len(d)
            i = secrets.token_hex(6)
            (OUTBOX / i).mkdir()
            os.replace(part, OUTBOX / i / name)
        finally:
            part.unlink(missing_ok=True)
        write_job(i, {"id": i, "file": str(OUTBOX / i / name), "name": name, "size": size, "start": query.get("start") == ["1"], "copy": True,
                      "state": "waiting", "text": "", "turn": 0, "made": time.time(), "at": time.time()})
        self.desk.go(i)
        return {"id": i}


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
    desk = Web.desk = Desk()
    server = ThreadingHTTPServer(("127.0.0.1", a.port), Web)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    threading.Thread(target=desk.watch, daemon=True).start()
    fd = os.open(OPEN, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump({"port": server.server_port, "key": desk.key}, f)
    url = f"http://127.0.0.1:{server.server_port}/#{desk.key}"
    try:
        shown = None if a.quiet else show(url)
        if a.quiet:
            print(url, flush=True)
        while True:                     # until the window is closed
            time.sleep(1)
            quiet = time.time() - desk.seen
            if not a.quiet and (shown and shown.poll() is not None and quiet > 8 or not shown and quiet > 180):
                return 0
    except KeyboardInterrupt:
        return 0
    finally:
        for p in list(desk.bench.projects.values()):
            p.end()
        OPEN.unlink(missing_ok=True)


def main(argv):
    if sys.stdout:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(prog="pocketpost", usage="pocketpost [send FILE | status | queue | pause | resume | stop]", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter, add_help=False)
    ap.add_argument("-h", "--help", action="store_true")
    sub = ap.add_subparsers(dest="do")
    s = sub.add_parser("send", usage="pocketpost send FILE [--start] [--close] [--keep] [--wait MINUTES] [--name NAME]")
    s.add_argument("file")
    for o in ("--start", "--close", "--keep"):
        s.add_argument(o, action="store_true")
    s.add_argument("--wait", type=int, default=60)
    s.add_argument("--name", default="A build script")
    r = sub.add_parser("resume")
    for x in (s, r):
        x.add_argument("--job", help=argparse.SUPPRESS)
    w = sub.add_parser("window")
    w.add_argument("--quiet", action="store_true", help=argparse.SUPPRESS)         # for the tests: no browser
    w.add_argument("--port", type=int, default=0, help=argparse.SUPPRESS)
    for n in ("status", "queue", "pause", "stop"):
        sub.add_parser(n)
    a = ap.parse_args(argv or ["window"])
    if a.help or not a.do:
        print(__doc__)
        return 0
    if a.do in ("send", "resume", "window"):
        return {"send": send, "resume": resume, "window": window}[a.do](a)
    try:
        print(pp.run({"status": "status", "queue": "show_queue", "pause": "pause_transfer", "stop": "stop_transfer"}[a.do], {}))
        return 0
    except pp.Problem as e:
        print(e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
