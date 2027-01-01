"""Tries the update check against honest and dishonest servers, all inside this PC. Needs openssl on the PATH.
usage: python test_updates.py <host.exe>"""
import json, os, shutil, socket, ssl, subprocess, sys, tempfile, threading, time, unittest

HOST = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 and sys.argv[1].endswith(".exe") else None
GOOD = json.dumps([{"url": "https://api.test/x", "tag_name": "v1.2.3", "body": 'a "tag_name":"v9.9.9" in the notes'}]).encode()


def reply(body, code="200 OK"):
    return f"HTTP/1.1 {code}\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\n\r\n".encode() + body


class Updates(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        def run(*a):
            subprocess.run(["openssl", *a], cwd=cls.dir, check=True, capture_output=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
        for n in "ca", "evil":
            run("req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-keyout", n + ".key", "-out", n + ".pem", "-days", "900", "-subj", "/CN=" + n)
        for n, ca, key in ("good", "ca", ["ec", "-pkeyopt", "ec_paramgen_curve:P-256"]), ("rsa", "ca", ["rsa:2048"]), ("fake", "evil", ["rsa:2048"]):
            with open(f"{cls.dir}/{n}.ext", "w") as f: f.write("subjectAltName=DNS:api.test\n")
            run("req", "-newkey", *key, "-nodes", "-keyout", n + ".key", "-out", n + ".csr", "-subj", "/CN=api.test")
            run("x509", "-req", "-in", n + ".csr", "-CA", ca + ".pem", "-CAkey", ca + ".key", "-CAcreateserial", "-days", "90", "-extfile", n + ".ext", "-out", n + ".pem")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def ask(self, answer, cert="good", name="api.test", days=0, pieces=0, plain=False, versions=None, hang=False):
        """One question to one server. Returns what the check made of it, what the server was asked, and how long it took."""
        s = socket.create_server(("127.0.0.1", 0)); s.settimeout(30); asked = []
        def serve():
            try:
                c, _ = s.accept(); c.settimeout(25)
                if plain: c.recv(4096); c.sendall(answer); c.close(); return
                if hang: time.sleep(22); c.close(); return
                x = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); x.load_cert_chain(f"{self.dir}/{cert}.pem", f"{self.dir}/{cert}.key")
                if versions: x.minimum_version = x.maximum_version = versions
                c = x.wrap_socket(c, server_side=True); asked.append(c.recv(4096))
                for i in range(0, len(answer), pieces or len(answer) or 1): c.sendall(answer[i:i + (pieces or len(answer))])
                c.close()
            except OSError: pass
        t = threading.Thread(target=serve, daemon=True); t.start(); began = time.time()
        r = subprocess.run([HOST, "ask", name, "127.0.0.1", str(s.getsockname()[1]), f"{self.dir}/ca.pem", str(days)], capture_output=True, text=True, timeout=60)
        took = time.time() - began; s.close(); self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip(), asked[0] if asked else b"", took

    def test_honest(self):
        said, asked, _ = self.ask(reply(GOOD)); self.assertEqual(said, "ok 1.2.3")
        self.assertIn(b"Host: api.test\r\n", asked); self.assertIn(b"User-Agent: PocketPost\r\n", asked)
        self.assertNotRegex(asked.lower(), rb"cookie|authorization|3ds|nintendo")       # says nothing about the console or its owner
        self.assertEqual(self.ask(reply(GOOD), cert="rsa")[0], "ok 1.2.3")
        self.assertEqual(self.ask(reply(GOOD), pieces=7)[0], "ok 1.2.3")

    def test_wrong_certificate(self):
        for more, want in ({"cert": "fake"}, "stranger"), ({"name": "other.test"}, "stranger"), ({"days": 200}, "clock"), ({"days": -5}, "clock"), ({"cert": "fake", "days": 200}, "stranger"):
            said, asked, _ = self.ask(reply(GOOD), **more); self.assertEqual((said, asked), (want, b""), more)      # and it never got to ask

    def test_odd_answers(self):
        for a, want in ((reply(b"[]"), "odd"), (reply(b""), "odd"), (b"", "odd"), (b"\x00" * 500, "odd"), (reply(GOOD, "404 Not Found"), "odd"), (reply(GOOD, "302 Found"), "odd"),
                        (reply(b"{}", "403 Forbidden"), "busy"), (reply(b"{}", "429 Too Many Requests"), "busy"), (reply(b'[{"tag_name":"v1.2'), "odd"), (reply(b'[{"tag_name":null}]'), "odd"),
                        (reply(b'[{"tag_name":"' + b"9" * 400 + b'"}]'), "odd"), (reply(b'[{"tag_name":"v1.2.3\\n"}]'), "odd"), (reply(b'[{"tag_name":"%s%n"}]'), "odd"), (b"A" * 100000, "odd"), (reply(b"x" * 90000), "odd")):
            self.assertEqual(self.ask(a)[0], want, a[:90])

    def test_not_secure(self):
        self.assertEqual(self.ask(reply(GOOD), plain=True)[0], "offline")       # a plain answer is no answer
        self.assertEqual(self.ask(b"", plain=True)[0], "offline")
        self.assertEqual(self.ask(reply(GOOD), versions=ssl.TLSVersion.TLSv1_3)[0], "offline")     # can't talk, so it doesn't

    def test_silence(self):
        said, _, took = self.ask(b"", hang=True); self.assertEqual(said, "offline"); self.assertLess(took, 23); self.assertGreater(took, 18)

    def test_words(self):
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "pc")); import pocket_post as pp
        self.assertIn("1.2.3 is out", pp.update_note({"update_check": "ok", "newest": "1.2.3", "newer": True}))
        self.assertIn("up to date", pp.update_note({"update_check": "ok", "newest": "1.2.3", "newer": False}))
        self.assertIn("date and time", pp.update_note({"update_check": "clock"}))
        self.assertEqual(pp.update_note({}), ""); self.assertEqual(pp.update_note({"update_check": "waiting"}), "")      # older versions, and too early to say


if __name__ == "__main__":
    unittest.main()
