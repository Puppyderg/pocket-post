"""Signed updates: the 3DS's half against a pretend GitHub with real certificates, and the PC's half in a pretend program folder.
usage: python test_signed.py <host.exe> [Console or Computer]      Needs openssl on the PATH. All inside this PC."""
import http.server, io, json, os, shutil, ssl, subprocess, sys, threading, time, unittest, zipfile
from pathlib import Path

os.environ.setdefault("POCKETPOST_PORT", "4955")
sys.argv[1] = os.path.abspath(sys.argv[1])
ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(Path(__file__).resolve().parent), str(ROOT)]
import test_all as base  # noqa: E402
import release, updates  # noqa: E402

pp, BOX, DEV, HOST = base.pp, base.BOX, base.DEV, base.HOST
POST = 0x000400000F3C3000
BOX.mkdir(exist_ok=True)


def openssl(*a):
    return subprocess.run(["openssl", *a], cwd=BOX, check=True, capture_output=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"}).stdout


def key(name):
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256", "-out", name)
    return openssl("pkey", "-in", name, "-pubout", "-outform", "DER")[-65:].hex()


PUBLIC, OTHER = key("sign.pem"), key("other.pem")


def program(version, **more):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        for n, d in {"pc/pocket_post.py": f'VERSION = "{version}"\n', "pc/new.py": "new", "README.md": "new guide", **more}.items():
            z.writestr(n, d)
    return b.getvalue()


class GitHub:
    """Serves one release. Anything in odd replaces an answer: path ending -> (code, headers, body)."""
    def __init__(self):
        me = self
        self.files, self.odd, self.asked, self.slow = {}, {}, [], 0

        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"
            def log_message(s, *a): pass
            def do_GET(s):
                host, name = s.headers["Host"].split(":")[0], s.path.rpartition("/")[2].partition("?")[0]
                me.asked.append((host, s.path))
                code, head, d = 404, {}, b"no"
                if name in me.odd: code, head, d = me.odd[name]
                elif s.path.startswith("/repos/"): code, d = 200, json.dumps([{"tag_name": me.tag}]).encode()
                elif host == "github.com" and name in me.files: code, head, d = 302, {"Location": f"https://release-assets.githubusercontent.com/x/{name}?sig=" + "a" * 700}, b""
                elif name in me.files: code, d = 200, me.files[name]
                s.send_response(code)
                for k, v in {"Content-Length": str(len(d)), "Connection": "close", **head}.items(): s.send_header(k, v)
                s.end_headers(); s.close_connection = True
                try:
                    for i in range(0, len(d), 65536):
                        s.wfile.write(d[i:i + 65536]); time.sleep(me.slow)
                except OSError: pass
        openssl("req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-days", "90", "-subj", "/CN=ca")
        (BOX / "ext").write_text("subjectAltName=DNS:github.com,DNS:*.githubusercontent.com,DNS:evil.test\n")
        openssl("req", "-newkey", "rsa:2048", "-nodes", "-keyout", "web.key", "-out", "web.csr", "-subj", "/CN=github.com")
        openssl("x509", "-req", "-in", "web.csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-days", "60", "-extfile", "ext", "-out", "web.pem")
        self.safe, self.plain = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H), http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        x = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); x.load_cert_chain(BOX / "web.pem", BOX / "web.key")
        self.safe.socket = x.wrap_socket(self.safe.socket, server_side=True)
        for s in self.safe, self.plain: threading.Thread(target=s.serve_forever, daemon=True).start()
        self.port = self.safe.server_port

    def release(self, version, cia=None, pc=None, tag=None, signer="sign.pem"):
        cia, pc = cia or base.cia(POST, 300_000), pc or program(version)
        self.tag, self.odd, self.asked, self.slow = f"v{tag or version}", {}, [], 0
        self.files = {"PocketPost.cia": cia, "PocketPost-PC.zip": pc, "update.txt": release.make_label(version, cia, pc, BOX / signer).encode()}


class Console(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.hub = GitHub()

    def get(self, version="9.9.9", key=PUBLIC):
        to = BOX / "got.cia"; to.unlink(missing_ok=True)
        r = subprocess.run([HOST, "get", version, "127.0.0.1", str(self.hub.port), str(BOX / "ca.pem"), key, str(to)], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.replace("\n", " ").strip(), to.read_bytes() if to.exists() else None

    def test_honest(self):
        self.hub.release("9.9.9"); said, d = self.get()
        self.assertEqual(said, f"label ok file ok {len(d)}"); self.assertEqual(d, self.hub.files["PocketPost.cia"])
        self.assertEqual([h for h, _ in self.hub.asked], ["github.com", "release-assets.githubusercontent.com"] * 2)

    def test_dishonest(self):
        h = self.hub; good = lambda: h.release("9.9.9")
        h.release("9.9.9", signer="other.pem"); self.assertEqual(self.get()[0], "label forged")
        h.release("1.0.0", tag="9.9.9"); self.assertEqual(self.get()[0], "label forged")            # an old release under a new number
        good(); self.assertEqual(self.get(key="-")[0], "label forged")                               # the real key never signed this
        good(); d = bytearray(h.files["PocketPost.cia"]); d[-5] ^= 1; h.files["PocketPost.cia"] = bytes(d); self.assertEqual(self.get(), ("label ok file forged " + str(len(d)), None))
        good(); h.files["PocketPost.cia"] += b"x"; self.assertEqual(self.get(), ("label ok file odd 0", None))
        good(); h.files["PocketPost.cia"] = h.files["PocketPost.cia"][:-1]; said, d = self.get(); self.assertIn("file forged", said); self.assertIsNone(d)
        label = h.files["update.txt"]
        for bad in (b"", label[:-1], label + b"x", label.replace(b"9.9.9", b"9.9.8"), label.replace(b"\n", b"\r\n"), b"\0" + label[1:], label[:-129] + b"0" * 128 + b"\n", b"%s%n" * 90, label.replace(b"cia", b"pc"), b"a" * 1000):
            good(); h.files["update.txt"] = bad; self.assertIn(self.get()[0], ("label forged", "label odd", "label broken"), bad[:60])

    def test_led_astray(self):
        h = self.hub
        for to in ("https://evil.test/x/update.txt", "http://github.com/update.txt", "https://evilgithubusercontent.com/update.txt", "https://github.com@evil.test/update.txt", "https://github.com.evil.test/update.txt",
                   "https://GITHUB.com:1/update.txt", "https://github.com", "//github.com/update.txt", "", "https://" + "a" * 5000 + "/x"):
            h.release("9.9.9"); h.odd["update.txt"] = 302, {"Location": to}, b""; self.assertIn(self.get()[0], ("label stranger", "label odd"), to[:60]); self.assertEqual(len(h.asked), 1, to[:60])
        h.release("9.9.9"); h.odd["update.txt"] = 302, {"Location": "https://github.com/update.txt"}, b""; self.assertEqual(self.get()[0], "label odd"); self.assertEqual(len(h.asked), 4)     # round and round
        h.release("9.9.9"); del h.files["update.txt"]; self.assertEqual(self.get()[0], "label missing")
        h.release("9.9.9"); h.odd["update.txt"] = 503, {}, b"x"; self.assertEqual(self.get()[0], "label busy")
        for head in {"Content-Length": "99999999999999999999"}, {"Content-Length": "-5"}, {"Transfer-Encoding": "chunked"}, {"X": "a" * 20000}:
            h.release("9.9.9"); h.odd["update.txt"] = 200, head, b"x"; self.assertIn(self.get()[0], ("label odd", "label offline"), str(head)[:60])

    def test_z_buttons(self):       # last, because it leaves a console running
        for d in "sd/cias", "titles", "saves": (DEV / d).mkdir(parents=True, exist_ok=True)
        (DEV / "github").write_text(f"127.0.0.1 {self.hub.port} {(BOX / 'ca.pem').as_posix()} {PUBLIC}"); base.mark("newer")
        gone = lambda n: [time.sleep(.05) for _ in range(300) if (DEV / n).exists()]
        self.hub.release("9.9.9", signer="other.pem"); p = base.start(); base.mark("press-a"); gone("press-a"); time.sleep(1.5)
        self.assertFalse((DEV / "launched.txt").exists()); self.assertFalse((DEV / "sd/3ds/PocketPost/update.cia").exists())
        self.hub.release("9.9.9"); base.mark("press-a"); gone("press-a")
        for _ in range(200):
            if (DEV / "launched.txt").exists(): break
            time.sleep(.05)
        self.assertEqual((DEV / "launched.txt").read_text(), "000400000f3c3100"); self.assertEqual((DEV / "sd/3ds/PocketPost/update.cia").read_bytes(), self.hub.files["PocketPost.cia"])
        base.mark("press-skip"); gone("press-skip"); time.sleep(.6); self.assertEqual((DEV / "sd/3ds/PocketPost/skip.txt").read_text(), "9.9.9")
        base.mark("press-a"); time.sleep(.8); self.assertTrue((DEV / "press-a").exists())      # turned down, so there is no offer to press
        base.mark("quit"); p.wait(10)


class Computer(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.hub = GitHub(); at = f"http://127.0.0.1:{cls.hub.plain.server_port}"
        updates.KEY, updates.API, updates.FILES = PUBLIC, at + "/repos/x", at + "/dl"
        cls.hub_host = None

    def setUp(self):
        self.home, self.room = BOX / "home", BOX / "room"
        for d in self.home, self.room: shutil.rmtree(d, ignore_errors=True)
        (self.home / "pc").mkdir(parents=True); (self.home / "pc/pocket_post.py").write_text("old"); (self.home / "mine.txt").write_text("keep"); (self.home / "README.md").write_text("old guide")

    def look(self):
        return {p.relative_to(self.home).as_posix(): p.read_text() for p in self.home.rglob("*") if p.is_file()}

    def refused(self, words, version="9.9.9"):
        was = self.look()
        with self.assertRaisesRegex(pp.Problem, words): updates.put(version, self.room, self.home)
        self.assertEqual(self.look(), was)

    def test_honest(self):
        self.hub.release("9.9.9"); self.assertEqual(updates.newest(), "9.9.9"); updates.put("9.9.9", self.room, self.home)
        self.assertEqual(self.look(), {"pc/pocket_post.py": 'VERSION = "9.9.9"\n', "pc/new.py": "new", "README.md": "new guide", "mine.txt": "keep"})
        self.assertEqual((self.room / "before-9.9.9/README.md").read_text(), "old guide")
        self.assertEqual(updates.get("9.9.9", "cia", self.room).read_bytes(), self.hub.files["PocketPost.cia"])

    def test_list_for_removing(self):
        self.hub.release("9.9.9"); (self.home / "installed.txt").write_text("PC/pocket_post.py\npython/python.exe\n"); updates.put("9.9.9", self.room, self.home)
        self.assertEqual((self.home / "installed.txt").read_text().split(), ["PC/pocket_post.py", "python/python.exe", "pc/new.py", "README.md"])

    def test_dishonest(self):
        h = self.hub
        h.release("9.9.9", signer="other.pem"); self.refused("isn't signed")
        h.release("9.9.8", tag="9.9.9"); self.refused("signature is for 9.9.8")
        h.release("0.1.0"); self.refused("already has", "0.1.0")
        h.release("9.9.9"); h.files["PocketPost-PC.zip"] = program("9.9.9", evil="x"); self.refused("bigger than|isn't the file")
        h.release("9.9.9"); del h.files["update.txt"]; self.refused("no signature")
        h.release("9.9.9", pc=program("9.9.7")); self.refused("isn't the version")
        for n in "../out.py", "/abs.py", "pc/../../x", "C:/x.py", ".git/config", "pc/con:x", "a//b", "pc/.. /x", "nul.txt", "a\\..\\x", "pc/...", ".GIT/x", "x.":
            h.release("9.9.9", pc=program("9.9.9", **{n: "x"})); self.refused("isn't safe")
        self.assertFalse((BOX / "out.py").exists())
        h.release("9.9.9"); (self.home / ".git").mkdir(); self.refused("Git folder")

    def test_every_name_we_ship(self):
        names = subprocess.run(["git", "ls-files"], cwd=ROOT, capture_output=True, text=True).stdout.split("\n") if (ROOT / ".git").exists() else [p.relative_to(ROOT).as_posix() for p in ROOT.rglob("*") if p.is_file()]
        self.assertGreater(len(names), 100); self.assertEqual([n for n in names if n and not all(map(updates.safe_part, n.split("/")))], [])

    def test_breaks_halfway(self):
        self.hub.release("9.9.9"); real, n = os.replace, []
        def flaky(a, b):
            if str(b).startswith(str(self.home)):
                n.append(b)
                if len(n) == 3: raise OSError("the drive is full")
            return real(a, b)
        os.replace = flaky
        try: self.refused("old version is back")
        finally: os.replace = real

    def test_numbers(self):        # both halves agree with openssl, and with each other, on lots of signatures
        for i in range(25):
            d = os.urandom(50 + i); s = bytes.fromhex(release.sign(d, BOX / "sign.pem")); self.assertTrue(updates.signed_by(PUBLIC, d, s)); self.assertFalse(updates.signed_by(OTHER, d, s)); self.assertFalse(updates.signed_by(PUBLIC, d + b"x", s))
        n = updates.N
        for r, t in (0, 1), (1, 0), (n, 1), (1, n), (0, 0), (1, 1), (2**256 - 1, 5): self.assertFalse(updates.signed_by(PUBLIC, b"x", r.to_bytes(32, "big") + t.to_bytes(32, "big")))
        self.assertFalse(updates.signed_by("04" + "11" * 64, b"x", s)); self.assertFalse(updates.signed_by("04" + "00" * 64, b"x", s))


if __name__ == "__main__":
    try: unittest.main(exit=False)
    finally: time.sleep(.3); shutil.rmtree(BOX, ignore_errors=True)
