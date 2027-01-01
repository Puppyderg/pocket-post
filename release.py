"""Makes a signed release in dist/: PocketPost-Setup.exe, PocketPost.cia, PocketPost-PC.zip and update.txt. It uploads nothing.
usage: python release.py [folder for the files]
Needs what setup/build.py needs, a clean Git folder, a fresh 3ds/build/PocketPost.cia, openssl, and the signing key in ~/.pocketpost-signing/key.pem.
The key never goes in this folder or on GitHub. Without it, no installed copy will take another update, so keep a copy somewhere safe."""
import hashlib
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "pc"))
import updates  # noqa: E402
sys.path.insert(0, str(HERE / "setup"))
import build as setup  # noqa: E402

KEY = Path(os.environ.get("POCKETPOST_SIGNING_KEY", Path.home() / ".pocketpost-signing/key.pem"))


def openssl(*a, data=None):
    exe = shutil.which("openssl") or r"C:\Program Files\Git\usr\bin\openssl.exe"
    return subprocess.run([exe, *a], input=data, capture_output=True, check=True).stdout


def sign(data, key=KEY):
    der = openssl("dgst", "-sha256", "-sign", str(key), data=data)
    at, out = 2, b""                    # two numbers, each with its length in front
    for _ in range(2):
        n = der[at + 1]
        out += int.from_bytes(der[at + 2:at + 2 + n], "big").to_bytes(32, "big")
        at += 2 + n
    return out.hex()


def make_label(version, cia, pc, key=KEY):
    body = f"Pocket Post update 1\nversion {version}\n" + "".join(f"{n} {hashlib.sha256(d).hexdigest()} {len(d)}\n" for n, d in (("cia", cia), ("pc", pc)))
    return f"{body}signature {sign(body.encode('ascii'), key)}\n"


def main(out):
    git = lambda *a: subprocess.run(["git", *a], cwd=HERE, capture_output=True, check=True).stdout
    if git("status", "--porcelain").strip():
        raise SystemExit("Commit everything first, so the release is exactly what Git has.")
    version = re.search(r'#define APP_VERSION "([\d.]+)"', (HERE / "3ds/source/app.h").read_text("utf-8"))[1]
    if version != updates.pp.VERSION:
        raise SystemExit(f"The 3DS says {version} and the PC says {updates.pp.VERSION}. They have to match.")
    built, elf = HERE / "3ds/build/PocketPost.cia", HERE / "3ds/build/PocketPost.elf"        # the code inside the .cia is packed, so read the version here
    newest = max(p.stat().st_mtime for d in ("3ds/source", "3ds/updater", "plugin") for p in (HERE / d).glob("*.[ch]"))
    if f'"version":"{version}"'.encode() not in elf.read_bytes() or built.stat().st_mtime < max(newest, elf.stat().st_mtime):
        raise SystemExit("3ds/build/PocketPost.cia is older than the code. Build it again.")
    cia = built.read_bytes()
    out.mkdir(parents=True, exist_ok=True)
    pc = git("archive", "--format=zip", "HEAD")
    label = make_label(version, cia, pc)
    updates.read_label(label)           # with the key every copy has
    for name, d in (("PocketPost.cia", cia), ("PocketPost-PC.zip", pc), ("update.txt", label.encode("ascii"))):
        (out / name).write_bytes(d)
        print(f"{len(d):>9}  {name}")
    exe = out / "PocketPost-Setup.exe"      # for new people. Updates only ever use the signed zip, so this isn't on the label
    setup.build(exe, pc)
    print(f"{exe.stat().st_size:>9}  {exe.name}\nIts SHA-256, for the release page: {hashlib.sha256(exe.read_bytes()).hexdigest()}")
    exe = out / "PocketPostOffice.exe"      # the same thing as one program that needs no installing
    setup.build(exe, pc, portable=True)
    print(f"{exe.stat().st_size:>9}  {exe.name}\nIts SHA-256, for the release page: {hashlib.sha256(exe.read_bytes()).hexdigest()}")
    print(f"Signed {version}. The release's tag has to be v{version}.")


if __name__ == "__main__":
    main(Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "dist")
