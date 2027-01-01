"""Other programs: trying a build in Azahar on this PC, and taking games from programs that send to FBI."""
import http.client
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
from pathlib import Path
from urllib.parse import unquote, urlsplit

import pocket_post as pp

FBI_PORT = 5000         # where FBI listens on a 3DS
LONGEST = 1 << 16       # of a list of addresses
BIGGEST = 4_300_000_000


# ------------------------------------------------------------------ Azahar

def program_inside(f):
    """Where the game itself is in a CIA: its place, size and title. Azahar runs that part, so nothing has to be installed in it."""
    head = f.read(1 << 16)
    info = pp.cia_info(head)
    if not info:
        raise pp.Problem("That isn't a CIA.")
    up = lambda v: (v + 63) & ~63
    h, _, _, cert, tik, tmd = struct.unpack_from("<IHHIII", head)
    at = up(up(up(h) + cert) + tik)
    parts = at + 0x140 + 0xC4 + 0x900       # the list of what the CIA holds; the game is always the first
    f.seek(parts)
    first = f.read(16)
    if len(first) < 16:
        raise pp.Problem("That CIA is cut short.")
    _, index, kind, size = struct.unpack(">IHHQ", first)
    start = up(at + tmd)
    f.seek(start)
    ncch = f.read(0x200)
    if index or kind & 1 or ncch[0x100:0x104] != b"NCCH" or not ncch[0x18F] & 4:
        raise pp.Problem("That CIA is encrypted, and Azahar only runs ones that aren't. Builds you make yourself normally work.")
    if not ncch[0x18D] & 2:
        raise pp.Problem("That CIA has no program in it. It may be an update or add-on.")
    return start, size, info[0]


class Azahar:
    def __init__(self, room, settings):
        self.room, self.settings, self.ours = room, settings, {}

    def path(self):
        mine = self.settings.get("azahar")
        if mine and Path(mine).is_file():
            return mine
        for base in ("ProgramFiles", "LocalAppData", "ProgramFiles(x86)"):
            for at in ("Azahar/azahar.exe", "Programs/Azahar/azahar.exe", "Azahar Emulator/azahar.exe"):
                if os.environ.get(base) and (Path(os.environ[base]) / at).is_file():
                    return str(Path(os.environ[base]) / at)
        return shutil.which("azahar") or ""

    def run(self, cia):
        exe, cia = self.path(), pp.local_file(cia)
        if not exe:
            raise pp.Problem("I can't find Azahar on this PC. Choose its azahar.exe in the Tools tab.")
        self.room.mkdir(parents=True, exist_ok=True)
        with open(cia, "rb") as f:
            at, size, title = program_inside(f)
            last = self.ours.pop(title, None)
            if last and last.poll() is None:            # only ever one that was started from here
                last.kill()
                last.wait(10)
            to = self.room / f"{title}.cxi"
            f.seek(at)
            try:
                with open(to, "wb") as out:
                    while size:
                        d = f.read(min(size, 1 << 20))
                        if not d:
                            raise pp.Problem("That CIA is cut short.")
                        out.write(d)
                        size -= len(d)
            except PermissionError:
                raise pp.Problem("Azahar still has the last build open. Close it, then try again.")
        self.ours[title] = subprocess.Popen([exe, str(to)], cwd=str(Path(exe).parent), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return f"{cia.name} is starting in Azahar."


# ------------------------------------------------------------------ programs that send to FBI
# They connect to port 5000 and send a list of web addresses, and FBI fetches each one. Here the same happens on this PC,
# and the games join the line. Only programs on this PC can connect, and only addresses on this PC are fetched.

def this_pc(host):
    if host == "localhost":
        return True
    try:
        socket.inet_aton(host)
        if host.count(".") != 3 or host.startswith("0."):
            return False
        with socket.socket() as s:
            s.bind((host, 0))           # Windows only allows this for its own addresses
        return not host.startswith("0.")
    except OSError:
        return False


class Senders:
    def __init__(self, take_in):
        self.take_in, self.door, self.text = take_in, None, ""

    def start(self):
        if self.door:
            return
        try:
            s = socket.socket()
            if os.name == "nt":
                s.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            s.bind(("127.0.0.1", FBI_PORT))
            s.listen(4)
        except OSError:
            s.close()
            raise pp.Problem(f"Another program on this PC is using port {FBI_PORT}, so this can't be turned on.")
        self.door, self.text = s, "Waiting for a program to send something."
        threading.Thread(target=self.serve, args=(s,), daemon=True).start()

    def stop(self):
        s, self.door, self.text = self.door, None, ""
        if s:
            s.close()

    def serve(self, door):
        while self.door is door:
            try:
                c, _ = door.accept()
            except OSError:
                return
            with c:
                try:
                    c.settimeout(20)
                    self.text = self.receive(c)
                except pp.Problem as e:
                    self.text = str(e)
                except (OSError, ValueError, http.client.HTTPException) as e:
                    self.text = f"A program connected, but sending didn't work ({type(e).__name__})."
                try:
                    c.sendall(b"\0")    # they wait for this, even when it went wrong
                except OSError:
                    pass

    def receive(self, c):
        def exactly(n):
            d = b""
            while len(d) < n:
                more = c.recv(n - len(d))
                if not more:
                    raise pp.Problem("A program connected, but hung up early.")
                d += more
            return d
        n = struct.unpack(">I", exactly(4))[0]
        if not 0 < n <= LONGEST:        # a web page trying its luck ends here too
            raise pp.Problem("A program connected, but it doesn't send the way FBI expects.")
        links = [x.strip() for x in exactly(n).decode("utf-8", "replace").split("\n") if x.strip()]
        taken, left = [], []
        for link in links[:100]:
            try:
                taken.append(self.fetch(link))
            except pp.Problem as e:
                left.append(str(e))
        return " ".join(([f"Added {', '.join(taken)} to the line."] if taken else []) + left) or "A program connected, but sent nothing."

    def fetch(self, link):
        u = urlsplit(link if re.match(r"(?i)[a-z]+://", link) else "http://" + link)
        name = pp.safe_name(unquote(u.path.rpartition("/")[2]))
        if not name.lower().endswith(".cia"):
            raise pp.Problem(f"{name} was left out, because only .cia files work here.")
        if u.scheme != "http" or not this_pc(u.hostname or ""):
            raise pp.Problem(f"{name} was left out, because it isn't on this PC.")
        self.text = f"Taking {name}"
        c = http.client.HTTPConnection(u.hostname, u.port or 80, timeout=20)
        try:
            c.request("GET", u.path + (f"?{u.query}" if u.query else ""))
            r = c.getresponse()
            size = int(r.getheader("Content-Length") or 0)
            if r.status != 200 or not 0 < size <= BIGGEST:
                raise pp.Problem(f"{name} couldn't be fetched from that program.")
            self.take_in(name, size, r.read, False)
        except (OSError, ValueError, http.client.HTTPException):
            raise pp.Problem(f"{name} couldn't be fetched from that program.")
        finally:
            c.close()
        return name


# ------------------------------------------------------------------ the Tools tab

def for_claude():
    """What to give Claude Code and Claude Desktop, with this copy's own places in it."""
    python, script = sys.executable.replace("pythonw.exe", "python.exe"), str(Path(__file__).with_name("pocket_post.py").resolve())
    return {"code": f'claude mcp add --scope user pocket-post -- "{python}" "{script}"',
            "desktop": json.dumps({"mcpServers": {"pocket-post": {"command": python, "args": [script]}}}, indent=2)}


class Tools:
    def __init__(self, home, desk=None):        # without a window, only Azahar
        self.home, self.file, self.settings = home, home / "tools.json", {}
        home.mkdir(parents=True, exist_ok=True)
        try:
            self.settings = dict(json.loads(self.file.read_text("utf-8")))
        except (OSError, ValueError, TypeError):
            pass
        self.azahar, self.senders = Azahar(home / "azahar", self.settings), Senders(desk.take_in if desk else None)
        if desk and self.settings.get("senders"):
            try:
                self.senders.start()
            except pp.Problem as e:
                self.senders.text = str(e)

    def set(self, **kw):
        self.settings.update(kw)
        tmp = self.file.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.settings), "utf-8")
        pp.patiently(lambda: os.replace(tmp, self.file))

    def choose_azahar(self, path):
        if not re.fullmatch(r"(?i)azahar.*\.exe", Path(path).name):
            raise pp.Problem("That isn't Azahar. Choose azahar.exe in the folder where you put it.")
        self.set(azahar=path)

    def listen(self, on):
        self.senders.start() if on else self.senders.stop()
        self.set(senders=bool(on))

    def shown(self):
        return {"azahar": self.azahar.path(), "senders": bool(self.senders.door), "said": self.senders.text, "port": FBI_PORT, "claude": for_claude()}
