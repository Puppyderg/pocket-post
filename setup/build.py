"""Makes PocketPost-Setup.exe: this program, and a small copy of the Python that runs this script, so a PC needs nothing else.
usage: python setup/build.py <out.exe> [PocketPost-PC.zip]      Without the zip it packs what Git has now.
       python setup/build.py --portable <PocketPostOffice.exe> [PocketPost-PC.zip]      The same, as one program that needs no installing.
Needs 64-bit Python from python.org, ImageMagick for the icon, and the C# compiler that comes with Windows."""
import io
import os
import py_compile
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
CSC = Path(os.environ["SystemRoot"]) / r"Microsoft.NET\Framework64\v4.0.30319\csc.exe"
# What the program never uses. Everything else of the standard library comes along.
LEFT_OUT = {"test", "idlelib", "ensurepip", "turtledemo", "venv", "pydoc_data", "site-packages", "__pycache__", "__phello__", "curses", "sqlite3", "lib2to3"}
PARTS = ("_asyncio _bz2 _ctypes _decimal _elementtree _hashlib _lzma _multiprocessing _overlapped _queue _socket _ssl _tkinter _uuid _wmi _zoneinfo _zstd pyexpat select unicodedata winsound").split()


def runtime(z, work):
    """Python itself, as python.org built and signed it. Its library goes in one zip, already compiled."""
    home, v = Path(sys.base_prefix), f"{sys.version_info[0]}{sys.version_info[1]}"
    for n in ("python.exe", "pythonw.exe", "python3.dll", f"python{v}.dll", "vcruntime140.dll", "vcruntime140_1.dll", "LICENSE.txt"):
        z.write(home / n, f"python/{n}")
    for f in sorted((home / "DLLs").iterdir()):
        if f.stem in PARTS or f.suffix == ".dll" and f.stem != "sqlite3":
            z.write(f, f"python/DLLs/{f.name}")
    lib = io.BytesIO()
    with zipfile.ZipFile(lib, "w", zipfile.ZIP_DEFLATED) as y:
        for f in sorted((home / "Lib").rglob("*")):
            at = f.relative_to(home / "Lib")
            if not f.is_file() or LEFT_OUT & set(at.parts):
                continue
            if f.suffix == ".py":
                c = py_compile.compile(str(f), str(work / "c.pyc"), dfile=at.as_posix(), doraise=True, invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
                y.write(c, at.with_suffix(".pyc").as_posix())
            else:
                y.write(f, at.as_posix())
    z.writestr(f"python/python{v}.zip", lib.getvalue())
    # With this file it never looks at another Python on the PC, or at the PATH or registry.
    z.writestr(f"python/python{v}._pth", f"python{v}.zip\nDLLs\n..\\pc\n")


def compile_it(out, work, *more, source="Setup.cs"):
    r = subprocess.run([str(CSC), "/nologo", "/target:winexe", "/optimize", "/platform:anycpu", f"/out:{out}", f"/win32icon:{work / 'icon.ico'}", f"/win32manifest:{HERE / 'setup.manifest'}",
                        "/r:System.IO.Compression.dll", "/r:Microsoft.CSharp.dll", "/r:System.Core.dll", f"/resource:{work / 'top.png'},top.png", *more, str(work / "version.cs"), str(HERE / source)], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)


def version_of(pc):
    """The version inside the zip, which is what the program's Properties window will say."""
    with zipfile.ZipFile(io.BytesIO(pc)) as z:
        return re.search(r'^VERSION = "(\d+\.\d+\.\d+)"', z.read("pc/pocket_post.py").decode(), re.M).group(1)


def build(out, pc, portable=False):
    if sys.maxsize < 2**32 or not (Path(sys.base_prefix) / "DLLs").is_dir():
        raise SystemExit("Run this with 64-bit Python for Windows from python.org.")
    with tempfile.TemporaryDirectory() as t:
        work, v = Path(t), version_of(pc)
        (work / "version.cs").write_text(f'[assembly: System.Reflection.AssemblyVersion("{v}.0")]\n[assembly: System.Reflection.AssemblyFileVersion("{v}.0")]\n'
                                         f'[assembly: System.Reflection.AssemblyInformationalVersion("{v}")]\n[assembly: System.Reflection.AssemblyCopyright("WillowToy. MIT licence.")]\n')
        (work / "version.txt").write_text(v)
        subprocess.run(["magick", str(ROOT / "art/icon.png"), "-filter", "point", "-define", "icon:auto-resize=256,48,32,16", str(work / "icon.ico")], check=True)
        subprocess.run(["magick", str(ROOT / "art/raw/bg1.png"), "-filter", "point", "-resize", "960x", "-gravity", "south", "-crop", "960x280+0+60", "+repage",
                        "(", str(ROOT / "art/raw/sit.png"), "-trim", "-filter", "point", "-resize", "x170", ")", "-gravity", "south", "-geometry", "+0+14", "-composite", str(work / "top.png")], check=True)
        if not portable:
            compile_it(work / "Uninstall.exe", work)
        with zipfile.ZipFile(work / "payload.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            with zipfile.ZipFile(io.BytesIO(pc)) as src:
                for i in src.infolist():
                    if not i.is_dir():
                        z.writestr(i.filename, src.read(i))
            if not portable:
                z.write(work / "Uninstall.exe", "Uninstall.exe")
            runtime(z, work)
        if portable:
            compile_it(out, work, f"/resource:{work / 'payload.zip'},payload.zip", f"/resource:{work / 'version.txt'},version.txt", source="Office.cs")
        else:
            compile_it(out, work, f"/resource:{work / 'payload.zip'},payload.zip")


if __name__ == "__main__":
    portable = "--portable" in sys.argv
    sys.argv = [a for a in sys.argv if a != "--portable"]
    pc = Path(sys.argv[2]).read_bytes() if len(sys.argv) > 2 else subprocess.run(["git", "archive", "--format=zip", "HEAD"], cwd=ROOT, capture_output=True, check=True).stdout
    build(Path(sys.argv[1]).resolve(), pc, portable)
    print(f"{Path(sys.argv[1]).stat().st_size / 1e6:.1f} MB  {sys.argv[1]}")
