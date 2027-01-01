"""Checks GitHub for a newer Pocket Post, and puts it in place once someone says yes.
Nothing is used unless it is signed with WillowToy's key, which GitHub doesn't have."""
import hashlib
import json
import os
import re
import shutil
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

import pocket_post as pp

API = "https://api.github.com/repos/Puppyderg/pocket-post/releases?per_page=1"      # GitHub's "latest" leaves betas out
FILES = "https://github.com/Puppyderg/pocket-post/releases/download"
KEY = "04a2c6ff8d61e89f14401697a52ef372bc962fa8d9caccd5f513b86ad371c532e4edc6d7700fc46fc263e227ad8d6f708a89f7543d70f589a4c31068e8ab2e0c24"
HOME = Path(__file__).resolve().parent.parent
BIGGEST = 64 << 20
LABEL = re.compile(r"Pocket Post update 1\nversion (\d{1,5}\.\d{1,5}\.\d{1,5})\ncia ([0-9a-f]{64}) (\d{1,9})\npc ([0-9a-f]{64}) (\d{1,9})\n")

# ---- P-256, only the half that checks (FIPS 186-4). Nothing here is secret, so it needn't hide how long it takes.
P = 2**256 - 2**224 + 2**192 + 2**96 - 1
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296, 0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)


def add(a, b):
    if a is None or b is None:
        return a or b
    if a[0] == b[0]:
        if (a[1] + b[1]) % P == 0:
            return None
        m = (3 * a[0] * a[0] - 3) * pow(2 * a[1], -1, P) % P
    else:
        m = (b[1] - a[1]) * pow(b[0] - a[0], -1, P) % P
    x = (m * m - a[0] - b[0]) % P
    return x, (m * (a[0] - x) - a[1]) % P


def times(k, a):
    out = None
    while k:
        if k & 1:
            out = add(out, a)
        a, k = add(a, a), k >> 1
    return out


def signed_by(key, data, sig):
    """Is sig (r and s, 64 bytes) the key's signature of data?"""
    key = bytes.fromhex(key)
    if len(key) != 65 or key[0] != 4 or len(sig) != 64:
        return False
    q = int.from_bytes(key[1:33], "big"), int.from_bytes(key[33:], "big")
    r, s = int.from_bytes(sig[:32], "big"), int.from_bytes(sig[32:], "big")
    if max(q) >= P or (q[1] ** 2 - q[0] ** 3 + 3 * q[0] - B) % P or not 0 < r < N or not 0 < s < N:
        return False
    w = pow(s, -1, N)
    at = add(times(int.from_bytes(hashlib.sha256(data).digest(), "big") * w % N, G), times(r * w % N, q))
    return at is not None and at[0] % N == r


def read_label(text, key=None):
    """What a release's files must be, or a Problem if WillowToy didn't sign it."""
    body, mark, sig = text.partition("signature ")
    m = LABEL.fullmatch(body)
    if not m or not re.fullmatch(r"[0-9a-f]{128}\n", sig) or not signed_by(key or KEY, body.encode("ascii"), bytes.fromhex(sig.strip())):
        raise pp.Problem("That release isn't signed by WillowToy, so nothing was installed.")
    return {"version": m[1], "cia": (m[2], int(m[3])), "pc": (m[4], int(m[5]))}


# ---- asking GitHub

def fetch(url, most, to=None):
    """Small answers come back as bytes. With to, they go in that file."""
    ask = urllib.request.Request(url, headers={"User-Agent": "PocketPost"})     # says nothing about the PC or its owner
    try:
        with urllib.request.urlopen(ask, timeout=30) as r:
            if to is None:
                d = r.read(most + 1)
                if len(d) > most:
                    raise pp.Problem("GitHub's answer was far too long.")
                return d
            got = 0
            with open(to, "wb") as f:
                while True:
                    d = r.read(1 << 18)
                    if not d:
                        return None
                    got += len(d)
                    if got > most:
                        raise pp.Problem("That download is bigger than its signature says, so it was thrown away.")
                    f.write(d)
    except urllib.error.HTTPError as e:
        raise pp.Problem("That version has no signature, so it can't be installed from here." if e.code == 404 else f"GitHub said no for now (error {e.code}). Try again later.")
    except (OSError, ValueError) as e:
        raise pp.Problem(f"GitHub couldn't be reached ({e}).")


def newest():
    try:
        tag = json.loads(fetch(API, 4 << 20))[0]["tag_name"]
    except (ValueError, LookupError, TypeError):
        raise pp.Problem("GitHub's answer made no sense.")
    m = re.fullmatch(r"v?(\d{1,5}\.\d{1,5}\.\d{1,5})", str(tag))
    if not m:
        raise pp.Problem("GitHub's answer made no sense.")
    return m[1]


def label(version):
    d = fetch(f"{FILES}/v{version}/update.txt", 1024)
    found = read_label(d.decode("ascii", "replace"))
    if found["version"] != version:
        raise pp.Problem(f"That release calls itself {version}, but its signature is for {found['version']}. Nothing was installed.")
    return found


def whole(path, want):
    return path.is_file() and path.stat().st_size == want[1] and hashlib.sha256(path.read_bytes()).hexdigest() == want[0]


def get(version, what, room):
    """The signed file, on this PC. what is "cia" or "pc"."""
    want = label(version)[what]
    if want[1] > BIGGEST:
        raise pp.Problem("That release is too big to be Pocket Post.")
    name = "PocketPost.cia" if what == "cia" else "PocketPost-PC.zip"
    room = Path(room) / version
    room.mkdir(parents=True, exist_ok=True)
    to, part = room / name, room / (name + ".part")
    if whole(to, want):
        return to
    try:
        fetch(f"{FILES}/v{version}/{name}", want[1], part)
        if not whole(part, want):
            raise pp.Problem(f"{name} isn't the file that was signed, so it was thrown away.")
        os.replace(part, to)
    finally:
        part.unlink(missing_ok=True)
    return to


# ---- putting the PC's part in place

def own_files(home=None):
    """Why this copy can't be replaced, or nothing."""
    if (Path(home or HOME) / ".git").exists():
        return "This copy is a Git folder, so its files are left alone. Update it with git pull."
    return ""


def safe_part(p):
    """One folder or file name that means the same thing everywhere, and stays where it is put."""
    return bool(re.fullmatch(r"[\w .()+,-]*[\w()+,-]", p)) and p.lower() != ".git" and not p.startswith(" ") and not re.fullmatch(r"(?i)(con|prn|aux|nul|com\d|lpt\d)(\..*)?", p)


def unpack(box, version, room):
    """Everything in the zip, after checking that it all stays inside."""
    new = Path(room) / version / "new"
    shutil.rmtree(new, ignore_errors=True)
    with zipfile.ZipFile(box) as z:
        names = [i for i in z.infolist() if not i.is_dir()]
        if sum(i.file_size for i in names) > 4 * BIGGEST or len(names) > 5000:
            raise pp.Problem("That update is too big to be Pocket Post.")
        for i in names:
            parts = i.filename.split("/")
            if not all(safe_part(p) for p in parts):
                raise pp.Problem("That update has a file name that isn't safe.")
            to = new.joinpath(*parts)
            to.parent.mkdir(parents=True, exist_ok=True)
            to.write_bytes(z.read(i))
    code = new / "pc/pocket_post.py"
    if not code.is_file() or f'VERSION = "{version}"' not in code.read_text("utf-8"):
        raise pp.Problem("That update isn't the version it says it is.")
    return new


def put(version, room, home=None):
    """Replaces this program's files. The old ones are kept, and come back if anything goes wrong."""
    home = Path(home or HOME)
    if own_files(home):
        raise pp.Problem(own_files(home))
    if pp.number(version) <= pp.number(pp.VERSION):
        raise pp.Problem("This PC already has that version, or a newer one.")
    new = unpack(get(version, "pc", room), version, room)
    old, done = Path(room) / f"before-{version}", []
    shutil.rmtree(old, ignore_errors=True)
    try:
        for f in sorted(p for p in new.rglob("*") if p.is_file()):
            at = f.relative_to(new)
            to, kept = home / at, old / at
            had = to.is_file()
            if had:
                kept.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(to, kept)
            to.parent.mkdir(parents=True, exist_ok=True)
            tmp = to.with_name(to.name + ".new")
            shutil.copyfile(f, tmp)
            done.append((to, kept if had else None))
            pp.patiently(lambda: os.replace(tmp, to))
        listed = home / "installed.txt"         # so removing Pocket Post later also removes what this update added
        if listed.is_file():
            names = listed.read_text("utf-8").splitlines()
            have = {n.lower() for n in names}
            names += [n for n in (t.relative_to(home).as_posix() for t, _ in done) if n.lower() not in have]
            tmp = listed.with_name("installed.txt.new")
            tmp.write_text("\n".join(names) + "\n", "utf-8")
            pp.patiently(lambda: os.replace(tmp, listed))
    except OSError as e:
        for to, kept in reversed(done):
            to.with_name(to.name + ".new").unlink(missing_ok=True)
            if kept:
                shutil.copy2(kept, to)
            else:
                to.unlink(missing_ok=True)
        raise pp.Problem(f"The update couldn't be put in place, so the old version is back ({e}).")
    shutil.rmtree(new, ignore_errors=True)
