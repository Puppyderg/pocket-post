"""The window's parts for players: mods that switch on and off, saves that open in an editor, and the SD card as folders."""
import json
import os
import re
import secrets
import shutil
import subprocess
import tempfile
import time
import zipfile
from pathlib import Path

import pocket_post as pp
from bench import HANDS

STORE = "/3ds/PocketPost-mods"          # every mod's own files, while it is off. Luma never looks here
PATCHES = "/luma/titles"                # where Luma looks, in a folder named after the game
LUMA = {"code.bin", "code.ips", "code.bps", "exheader.bin", "locale.txt"}       # besides the romfs folder, all that Luma reads there
GAMES = r"0004(0000|0002|000e|008c)[0-9a-f]{8}"        # games, demos, updates and add-ons. Files for system titles are never touched
MOST_FILES, MOST_BYTES = 5000, 4_000_000_000
REGIONS = {"E": "USA", "P": "Europe", "J": "Japan", "K": "Korea", "W": "China", "T": "Taiwan", "A": "all regions", "X": "Europe", "Y": "Europe", "Z": "Europe", "D": "Germany", "F": "France", "S": "Spain", "I": "Italy", "U": "Australia"}


def busy(name, minutes=2):
    return pp.my_turn(name, False, minutes)


def look():
    return pp.my_turn("look", True)


def write(path, d):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(f"{path.name}.{secrets.token_hex(3)}.tmp")
    tmp.write_text(json.dumps(d), "utf-8")
    pp.patiently(lambda: os.replace(tmp, path))


def card_path(p):
    """A full SD card path the 3DS would take, or a Problem."""
    p = str(p)
    if not p.startswith("/") or p != "/" and any(not good_name(x) for x in p[1:].split("/")):
        raise pp.Problem("That isn't a place on the SD card.")
    return p


def good_name(n):
    return bool(n) and n[-1] not in ". " and not re.search(r'[\x00-\x1f\\:*?"<>|/]', n)


BOOT_OPEN = False       # the Start-up files switch, as the 3DS last reported it


def locked(p):
    """The same rule as path_protected on the 3DS, which has the last word. This only saves offering a button that can't work."""
    p = p.lower().rstrip("/")
    within = lambda a, b: a == b or a.startswith(b + "/")
    if not p or re.search(r"~\d", p):
        return True
    if any(p.startswith(x + "/") for x in (PATCHES, "/luma/dumps", "/luma/screenshots", "/luma/plugins")):
        return False
    return any(within(p, k) or within(k, p) for k in ("/nintendo 3ds", "/3ds/pocketpost")) or (not BOOT_OPEN and any(within(p, k) for k in ("/luma", "/gm9", "/boot.firm", "/boot.3dsx")))


def names(path):
    """What is in a folder on the card: lower-case name -> (real name, is a folder). None when there is no such folder."""
    try:
        return {i["name"].lower(): (i["name"], bool(i.get("folder"))) for i in pp.listing(path)[0]}
    except pp.Problem as e:
        if "no folder" in str(e):
            return None
        raise


def make(path, made=None):
    """A folder on the card, with the ones above it."""
    at = ""
    for part in path.strip("/").split("/"):
        at += "/" + part
        if made is not None and at in made:
            continue
        try:
            pp.call("POST", "/mkdir", {"path": at})
        except (pp.Dropped, pp.NoAnswer):
            raise
        except pp.Problem as e:
            if "already exists" not in str(e) and "protected" not in str(e):
                raise
        if made is not None:
            made.add(at)


def games():
    """Installed games, by id, with the region their product code says."""
    out = {}
    for t in pp.titles()[0]:
        if t["kind"] == "app":
            code = str(t.get("product_code") or "")
            out[t["id"]] = {"id": t["id"], "name": t["name"] or t["id"], "region": REGIONS.get(code[9:10], "") if re.fullmatch(r"(CTR|KTR)-.-....", code) else ""}
    return out


# ------------------------------------------------------------------ mods: reading what someone dropped

def files_in(src):
    """Every file of a folder or zip, as path -> size, after checking that the names are safe."""
    src = Path(src)
    if src.is_dir():
        out = {}
        for p in src.rglob("*"):
            if p.is_symlink():
                continue
            if p.is_file():
                out[p.relative_to(src).as_posix()] = p.stat().st_size
                if len(out) > MOST_FILES * 4:
                    break
    else:
        try:
            with zipfile.ZipFile(src) as z:
                inside = [i for i in z.infolist() if not i.is_dir()]
                if any(i.flag_bits & 1 for i in inside):
                    raise pp.Problem("That zip has a password. Unpack it yourself, then drop the folder.")
                out = {i.filename.replace("\\", "/"): i.file_size for i in inside}
        except (zipfile.BadZipFile, NotImplementedError, OSError):
            raise pp.Problem("That zip can't be opened. Unpack it yourself, then drop the folder.")
    out = {n: s for n, s in out.items() if not n.startswith("__MACOSX/") and n.rpartition("/")[2] not in (".DS_Store", "Thumbs.db", "desktop.ini")}
    if not out:
        raise pp.Problem("There are no files in that.")
    if any(p in ("", ".", "..") or ":" in p for n in out for p in n.split("/")):
        raise pp.Problem("That has a file name that isn't safe, so it was left alone.")
    return out


def choices(files):
    """The mods that could be in there. It never guesses: more than one answer means the person picks."""
    roots = {}
    for n in files:
        parts = n.split("/")
        for i, p in enumerate(parts):
            if p.lower() == "romfs" and i < len(parts) - 1 or i == len(parts) - 1 and p.lower() in LUMA:
                roots.setdefault("/".join(parts[:i]), 0)
                break
    out = []
    for root in sorted(roots):
        top = root + "/" if root else ""
        use = {n[len(top):]: s for n, s in files.items() if n.startswith(top) and (n[len(top):].lower() in LUMA or n[len(top):].lower().startswith("romfs/"))}
        tid = re.fullmatch(r"(?i)[0-9a-f]{16}", root.rpartition("/")[2])
        out.append({"root": root, "title": tid[0].lower() if tid else "", "loose": False, "files": len(use), "size": sum(use.values()), "kinds": sorted({n.split("/")[0].lower() for n in use})})
    if not out:                         # maybe a game's own files, without the folder Luma wants around them
        root = ""
        while True:                     # step into folders that hold nothing but one folder
            top = {n[len(root):].split("/")[0] for n in files}
            if len(top) != 1 or any(n[len(root):] in top for n in files):
                break
            root += top.pop() + "/"
        out.append({"root": root.rstrip("/"), "title": "", "loose": True, "files": len(files), "size": sum(files.values()), "kinds": []})
    return out


def wanted(files, pick):
    """Path in the source -> path in the game's patch folder."""
    top = pick["root"] + "/" if pick["root"] else ""
    if pick["loose"]:
        use = {n: "romfs/" + n[len(top):] for n in files if n.startswith(top)}
    else:
        use = {n: n[len(top):] for n in files if n.startswith(top) and (n[len(top):].lower() in LUMA or n[len(top):].lower().startswith("romfs/"))}
    for a in use.values():
        if any(not good_name(p) or re.search(r"~\d", p) for p in a.split("/")):
            raise pp.Problem(f"The 3DS can't use the file name {a}, so nothing was added.")
    if len({a.lower() for a in use.values()}) != len(use):
        raise pp.Problem("That has two files whose names differ only in capitals, so nothing was added.")
    if len(use) > MOST_FILES or sum(files[n] for n in use) > MOST_BYTES:
        raise pp.Problem("That mod is too big to add from here.")
    return use


# ------------------------------------------------------------------ mods: on the card

def good_mod(m):
    """The list lives on the SD card, where anything could have changed it, so nothing in it is believed unseen."""
    try:
        return bool(re.fullmatch(r"[0-9a-f]{12}", m["id"]) and re.fullmatch(GAMES, m["title"]) and m["state"] in ("on", "off", "moving", "adding") and isinstance(m["name"], str)
                    and isinstance(m["size"], int) and 0 < len(m["files"]) <= MOST_FILES and all(all(good_name(p) for p in f.split("/")) for f in m["files"]))
    except (KeyError, TypeError, AttributeError):
        return False


def read_list():
    with tempfile.TemporaryDirectory() as t:
        try:
            d = json.loads(pp.fetch(f"{STORE}/mods.json", Path(t) / "mods.json").read_text("utf-8"))
            assert isinstance(d, list)
        except (ValueError, AssertionError):
            raise pp.Problem(f"The list of mods on the SD card is damaged ({STORE}/mods.json). Nothing was changed.")
        except (pp.Dropped, pp.NoAnswer):
            raise
        except pp.Problem as e:
            if "There is no" in str(e):
                return []
            raise
    return [m for m in d if good_mod(m)]


def write_list(mods):
    with tempfile.TemporaryDirectory() as t:
        f = Path(t) / "mods.json"
        f.write_text(json.dumps(mods), "utf-8")
        make(STORE)
        pp.send(f, f"{STORE}/mods.json", True)


def remember(mods, m, state):
    m["state"] = state
    write_list(mods)


def home(m):
    return f"{STORE}/{m['title']}/{m['id']}"


def as_tree(files):
    out = {}
    for f in files:
        at = out
        *up, last = f.split("/")
        for p in up:
            at = at.setdefault(p.lower(), (p, {}))[1]
        at[last.lower()] = (last, None)
    return out


def only(tree, path):
    """Is everything in this folder on the card part of the tree?"""
    have = names(path) or {}
    return all(n in tree and (tree[n][1] is not None) == folder and (not folder or only(tree[n][1], f"{path}/{real}")) for n, (real, folder) in have.items())


def clashes(tree, src, dst):
    """Files that are waiting in src while something else has their place in dst."""
    a, b = names(src), names(dst)
    out = []
    for n, (real, below) in tree.items() if a and b else ():
        if n in a and n in b:
            if below is None or not b[n][1]:
                out.append(f"{dst}/{real}")
            else:
                out += clashes(below, f"{src}/{real}", f"{dst}/{real}")
    return out


def move(tree, src, dst):
    """Moves the tree's files from one folder to another: whole folders where nothing else is in the way, else one by one.
    Anything already moved is passed over, so a move that was cut off is finished by asking again. Returns how many weren't in either."""
    a, b = names(src), names(dst)
    if a is None:
        return 0
    if b is None and only(tree, src):
        make(dst.rpartition("/")[0])
        pp.call("POST", "/rename", {"from": src, "to": dst})
        return 0
    if b is None:
        make(dst)
        b = {}
    lost = 0
    for n, (real, below) in tree.items():
        if below is not None:
            if n in a:
                lost += move(below, f"{src}/{a[n][0]}", f"{dst}/{real}")
        elif n in a and n not in b:
            pp.call("POST", "/rename", {"from": f"{src}/{a[n][0]}", "to": f"{dst}/{real}"})
        elif n not in b:
            lost += 1
    if not names(src):
        try:
            pp.call("POST", "/delete", {"path": src})
        except pp.Problem:
            pass                        # an empty folder left behind does no harm
    return lost


def patching():
    """Whether Luma is set to use these files at all. None when its settings can't be read."""
    with tempfile.TemporaryDirectory() as t:
        try:
            m = re.search(r"(?m)^\s*enable_game_patching\s*=\s*(\d)", pp.fetch("/luma/config.ini", Path(t) / "c").read_text("utf-8", "replace"))
            return m[1] != "0" if m else None
        except pp.Problem:
            return None


def mods():
    with HANDS, look():
        have, found, folders = games(), read_list(), names(PATCHES) or {}
        on = {m["title"] for m in found if m["state"] in ("on", "moving")}
        other = [n for n, (_, folder) in folders.items() if folder and re.fullmatch(GAMES, n) and n not in on and names(f"{PATCHES}/{n}")]
        called = lambda t: have[t]["name"] if t in have else f"{have['00040000' + t[8:]]['name']}, its update" if "00040000" + t[8:] in have else "A game that isn't installed"
        return {"patching": patching(), "mods": sorted(({"id": m["id"], "name": m["name"], "game": called(m["title"]), "title": m["title"], "count": len(m["files"]), "size": m["size"], "state": m["state"]} for m in found),
                                                       key=lambda m: (m["game"].lower(), m["name"].lower())),
                "others": [{"title": t, "game": called(t)} for t in other]}


def switch(i, do):
    with HANDS, busy("switch a mod"):
        found = read_list()
        m = next((m for m in found if m["id"] == i), None)
        if not m:
            raise pp.Problem("That mod isn't on this SD card any more.")
        tree, store, live = as_tree(m["files"]), f"{home(m)}/files", f"{PATCHES}/{m['title'].upper()}"
        if m["state"] == "adding" and do != "remove":
            raise pp.Problem("That mod hasn't arrived whole. Try adding it again, or remove it.")
        if do == "on":
            taken = clashes(tree, store, live)
            if taken:
                mine = {f.lower() for f in m["files"]}
                who = [x["name"] for x in found if x is not m and x["title"] == m["title"] and x["state"] in ("on", "moving") and mine & {f.lower() for f in x["files"]}]
                raise pp.Problem(f"{' and '.join(who)} changes the same files. Turn that off first." if who else f"{len(taken)} of its files are already on the card from somewhere else, like {taken[0]}. Nothing was changed.")
            remember(found, m, "moving")
            lost = move(tree, store, live)
            remember(found, m, "on")
            return f"{m['name']} is on. It shows the next time the game starts." + (f" {lost} of its files weren't on the card any more." if lost else "")
        if do not in ("off", "remove"):
            raise pp.Problem("Nothing here.")
        if m["state"] in ("on", "moving"):
            remember(found, m, "moving")
            move(tree, live, store)
            remember(found, m, "off")
        if do == "off":
            return f"{m['name']} is off. Its files are kept on the SD card."
        if names(home(m)) is not None:
            pp.call("POST", "/delete", {"path": home(m), "contents": "1"}, timeout=600)
        write_list([x for x in found if x is not m])
        return f"{m['name']} was removed."


def adopt(title):
    """Files someone else put there become a mod that can be switched."""
    title = pp.title_id(title)
    if not re.fullmatch(GAMES, title):
        raise pp.Problem("Those files belong to a system title, so they are left alone.")
    with HANDS, busy("look at a mod"):
        found = read_list()
        if any(m["title"] == title and m["state"] in ("on", "moving") for m in found):
            raise pp.Problem("A mod for that game is on. Turn it off first.")
        files, size = [], 0

        def walk(path, rel):
            nonlocal size
            for i in pp.listing(path)[0]:
                if i.get("folder"):
                    walk(f"{path}/{i['name']}", f"{rel}{i['name']}/")
                else:
                    files.append(rel + i["name"])
                    size += i["size"]
                if len(files) > MOST_FILES:
                    raise pp.Problem("That folder has too many files to switch from here.")
        walk(f"{PATCHES}/{title.upper()}", "")
        m = {"id": secrets.token_hex(6), "title": title, "name": "Files that were already there", "files": files, "size": size, "state": "on"}
        if not good_mod(m):
            raise pp.Problem("That folder has no files that can be switched from here.")
        write_list(found + [m])


def add_mod(job, d, room):
    """Runs as a command of its own: copies a mod to the card, then turns it on."""
    src, i = Path(d["src"]), d["id"]
    files = files_in(src)
    use = wanted(files, d["pick"])
    size = sum(files[n] for n in use)
    if pp.call("GET", "/status")["free"] < size + 20_000_000:
        raise pp.Problem("The SD card is too full for that mod.")
    found = [m for m in read_list() if m["id"] != i]
    m = {"id": i, "title": pp.title_id(d["title"]), "name": d["name"], "files": sorted(use.values()), "size": size, "state": "adding"}
    found.append(m)
    write_list(found)
    if names(home(m)) is not None:      # what an earlier try left
        pp.call("POST", "/delete", {"path": home(m), "contents": "1"}, timeout=600)
    made, zipped = set(), None if src.is_dir() else zipfile.ZipFile(src)
    try:
        for k, (n, to) in enumerate(sorted(use.items())):
            job.say(text=f"File {k + 1} of {len(use)}")
            at = f"{home(m)}/files/{to}"
            make(at.rpartition("/")[0], made)
            if zipped:
                one = room / "one.part"
                with one.open("wb") as f, zipped.open(next(x for x in zipped.infolist() if x.filename.replace("\\", "/") == n)) as z:
                    shutil.copyfileobj(z, f, 1 << 20)       # zipfile checks each file's own checksum
                pp.send(one, at)
                one.unlink()
            else:
                pp.send(src / n, at)
    finally:
        if zipped:
            zipped.close()
    remember(found, m, "off")
    return i


# ------------------------------------------------------------------ saves

def same_save(a, b):
    return pp.tree(a) == pp.tree(b)


class Saves:
    def __init__(self, room):
        self.room, self.file, self.d, self.seen = room, room / "editing.json", {"open": {}, "editors": {}}, {}
        try:
            self.d.update(json.loads(self.file.read_text("utf-8")))
        except (OSError, ValueError, TypeError):
            pass

    @property
    def base(self):
        return pp.DOWNLOADS / "saves"

    def kept(self, tid):
        """This game's backups on the PC, oldest first."""
        mine = [p for p in self.base.glob(f"*[[]{tid}]") if p.is_dir()] if self.base.is_dir() else []
        return sorted((p for m in mine for p in m.iterdir() if p.is_dir() and re.match(r"\d{8}-\d{6}", p.name) and not p.name.endswith((".part", "-extra"))), key=lambda p: p.name)

    def listed(self):
        with HANDS, look():
            return {"games": sorted(({**g, "backups": [p.name for p in reversed(self.kept(g["id"]))][:20]} for g in games().values()), key=lambda g: g["name"].lower()), "folder": str(self.base)}

    def back_up(self, tid):
        """A fresh backup on this PC. Returns its folder."""
        said = pp.save_backups_to_pc(text=tid, again=True)
        if " 1 with no save" in said:
            raise pp.Problem("That game has no save yet. Start it once and save first.")
        if "didn't work" in said:
            raise pp.Problem(said.splitlines()[-2].strip())
        return self.kept(tid)[-1]

    def shown(self):
        """Saves that are open in an editor, and whether they were changed."""
        out = []
        for tid, e in list(self.d["open"].items()):
            work = Path(e["work"])
            mark = [(p.name, p.stat().st_mtime_ns, p.stat().st_size) for p in sorted(work.rglob("*")) if p.is_file()] if work.is_dir() else None
            was = self.seen.get(tid)
            if not was or was[0] != mark:       # still being written, perhaps, so look again next time
                self.seen[tid] = (mark, None)
            elif was[1] is None:
                try:
                    self.seen[tid] = (mark, mark is not None and pp.tree(work) != e["tree"])
                except OSError:
                    pass
            out.append({"id": tid, "name": e["name"], "changed": bool(self.seen[tid][1]), "gone": mark is None, "work": str(work)})
        return out

    def edit(self, tid, editor=None):
        tid = pp.title_id(tid)
        if tid in self.d["open"]:
            raise pp.Problem("That save is already open. Finish that one first.")
        with HANDS, busy("back up a save"):
            game = games().get(tid)
            if not game:
                raise pp.Problem("That game isn't installed any more.")
            kept = self.back_up(tid)
        if (kept / "gba-save.bin").is_file():
            raise pp.Problem("Game Boy Advance saves can be backed up, but not put back yet. So this one was backed up and not opened.")
        work = pp.DOWNLOADS / "save being edited" / f"{pp.safe_name(game['name'])} [{tid}]"
        if work.exists():               # left from an edit that was never finished: kept, never thrown away
            work.rename(work.with_name(f"{work.name} {time.strftime('%Y%m%d-%H%M%S')}"))
        shutil.copytree(kept, work)
        self.d["open"][tid] = {"name": game["name"], "work": str(work), "kept": str(kept), "tree": pp.tree(work)}
        write(self.file, self.d)
        self.show(tid)

    def show(self, tid):
        """Opens it in the game's own editor, or shows the folder when none was chosen."""
        e = self.d["open"][tid]
        work, editor = Path(e["work"]), self.d["editors"].get(tid)
        files = [p for p in work.rglob("*") if p.is_file()]
        if editor and Path(editor).is_file():
            subprocess.Popen([editor, str(work / "main" if (work / "main").is_file() else files[0] if len(files) == 1 else work)], cwd=str(Path(editor).parent), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        elif os.name == "nt" and not os.environ.get("POCKETPOST_QUIET"):
            os.startfile(work)

    def choose_editor(self, tid, exe):
        if not exe.lower().endswith(".exe"):
            raise pp.Problem("Choose the save editor's .exe.")
        self.d["editors"][pp.title_id(tid)] = exe
        write(self.file, self.d)

    def finish(self, tid):
        """Done with it. The edited copy stays on the PC, out of the way, in case it's wanted after all."""
        e = self.d["open"].pop(tid, None)
        if not e:
            return
        write(self.file, self.d)
        work = Path(e["work"])
        if work.is_dir():
            if pp.tree(work) == e["tree"]:
                shutil.rmtree(work)     # nothing in it that the backup doesn't have
            else:
                work.rename(work.with_name(f"{work.name} {time.strftime('%Y%m%d-%H%M%S')}"))

    def staged(self, tid, src, name, only_these=None):
        """A clean copy to send, under a name that says which game it belongs to."""
        to = self.room / "putting back" / f"{pp.safe_name(name)} [{tid}]" / "save"
        shutil.rmtree(to.parent, ignore_errors=True)
        for p in src.rglob("*"):
            at = p.relative_to(src)
            if p.is_file() and (only_these is None or at.as_posix() in only_these):
                (to / at).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(p, to / at)
        return to

    def put(self, tid, name, staged):
        """Puts it back, then reads the save again to be sure."""
        try:
            pp.restore_save_from_pc(tid, str(staged))
            if not same_save(self.back_up(tid), staged):
                raise pp.Problem("The save was put back, but reading it again gave something different. The one from before is on the SD card and in your backups, so put that back before you play.")
        finally:
            shutil.rmtree(staged.parent, ignore_errors=True)

    def put_back(self, tid, sure=False):
        e = self.d["open"].get(tid)
        if not e:
            raise pp.Problem("That save isn't open.")
        work = Path(e["work"])
        now = pp.tree(work) if work.is_dir() else {}
        if set(e["tree"]) - set(now):
            raise pp.Problem(f"{sorted(set(e['tree']) - set(now))[0]} is missing from the edited save, so nothing was changed on the 3DS.")
        odd = [n for n in e["tree"] if (work / n).stat().st_size != (Path(e["kept"]) / n).stat().st_size] if Path(e["kept"]).is_dir() else []
        if odd and not sure:
            return {"ask": f"{odd[0]} is a different size than before. Most games don't like that, and your editor may have saved another format. Put it back anyway?"}
        with HANDS, busy("put a save back"):
            if not same_save(self.back_up(tid), Path(e["kept"])) and sure != "played":
                return {"ask": "The save on the 3DS changed since you opened this one, so you probably played. Putting this back undoes that. The newer save was backed up just now. Put it back anyway?", "played": True}
            self.put(tid, e["name"], self.staged(tid, work, e["name"], set(e["tree"])))
        extra = len(set(now) - set(e["tree"]))
        if self.seen.get(tid):
            self.seen.pop(tid)
        e["tree"], e["kept"] = {n: now[n] for n in e["tree"]}, str(self.kept(tid)[-1])
        if not extra:
            self.d["open"][tid] = e
            self.finish(tid)
        else:                           # the editor's own extra files stay with the edited copy
            e["tree"] = {}
            self.finish(tid)
        return {"said": f"{e['name']} has its edited save. It was read back and matches. The one from before is in your backups." + (f" {extra} extra files from the editor stayed on this PC." if extra else "")}

    def older(self, tid, which):
        tid = pp.title_id(tid)
        src = next((p for p in self.kept(tid) if p.name == which), None)
        if not src:
            raise pp.Problem("That backup isn't on this PC any more.")
        if tid in self.d["open"]:
            raise pp.Problem("That save is open in your editor. Finish that first.")
        name = src.parent.name.rpartition(" [")[0]
        with HANDS, busy("put a save back"):
            self.back_up(tid)
            self.put(tid, name, self.staged(tid, src, name))
        return {"said": f"{name} has its save from {which[:4]}-{which[4:6]}-{which[6:8]} again. The one from before is in your backups."}


# ------------------------------------------------------------------ files

def folder(path):
    path = card_path(path)
    with HANDS, look():
        items, free = pp.listing(path)
    base = "" if path == "/" else path
    return {"path": path, "free": free, "locked": locked(f"{base}/x"), "items": sorted(({"name": i["name"], "folder": bool(i.get("folder")), "size": i.get("size", 0), "locked": locked(f"{base}/{i['name']}")} for i in items),
                                                                         key=lambda i: (not i["folder"], i["name"].lower()))}


def file_action(d):
    path = card_path(d["path"])
    base = "" if path == "/" else path
    new = lambda: d["name"].strip() if good_name(d["name"].strip()) else oops("The 3DS can't use that name. Leave out \\ / : * ? \" < > | and a dot at the end.")
    if d["do"] == "copy":
        with HANDS, look():
            if not d.get("folder"):
                return {"said": f"Copied to {pp.fetch_new(path)}"}
            if re.match(r"(?i)/(nintendo 3ds)(/|$)", path) or path == "/":
                raise pp.Problem("That folder is encrypted and very big, so it can't be copied from here.")
            name = pp.safe_name(path.rpartition("/")[2])
            to, k = pp.DOWNLOADS / name, 2
            while to.exists():
                to, k = pp.DOWNLOADS / f"{name} ({k})", k + 1
            to.mkdir(parents=True)
            n, size = pp.fetch_folder(path, to)
            return {"said": f"Copied {n} files ({pp.human(size)}) to {to}"}
    with HANDS, busy("change files"):
        if d["do"] == "folder":
            pp.make_folder(f"{base}/{new()}")
        elif d["do"] == "rename":
            pp.move_file(path, f"{path.rpartition('/')[0]}/{new()}")
        elif d["do"] == "delete":
            try:
                pp.delete_file(path, contents=bool(d.get("contents")))
            except pp.Problem as e:
                m = re.search(r"is a folder with (\d+) files", str(e))
                if not m:
                    raise
                return {"full": int(m[1])}
        else:
            raise pp.Problem("Nothing here.")
    return {}


def oops(text):
    raise pp.Problem(text)


def put_file(local, path, name, over):
    path = card_path(path)
    to = f"{'' if path == '/' else path}/{name}"
    if not good_name(name):
        raise pp.Problem(f"The 3DS can't use the name {name}.")
    with HANDS, busy(f"send {name[:40]}", 1 + round(os.path.getsize(local) / 60e6)):
        try:
            pp.send(local, to, over)
        except pp.Problem as e:
            if "already exists" in str(e) and not over:
                return {"exists": name}
            raise
    return {}
