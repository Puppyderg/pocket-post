"""Several chats sharing one 3DS: real processes, a pretend console.      usage: python test_turns.py"""
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parent.parent / "pc"))

if len(sys.argv) > 1 and sys.argv[1] == "chat":         # one chat: the real connector, with two pretend tools
    import pocket_post as pp
    LOG = Path(os.environ["TURNS_LOG"])

    def write(what):
        with open(LOG, "a") as f:
            f.write(what + "\n")

    @pp.tool("change", {"who": pp.S(""), "seconds": pp.S("")}, changes=True)
    def change(who="", seconds="0.1"):
        write(f"start {who}")
        time.sleep(float(seconds))
        write(f"end {who}")
        return "changed"

    @pp.tool("look")
    def look():
        write("look")
        return "seen"

    pp.LOOK_WAIT = float(os.environ.get("TURNS_WAIT", 20))
    pp.QUIET, pp.OFFER, pp.GRACE = 12, 2, 1
    pp.serve()
    sys.exit()


class Chat:
    def __init__(self, box, wait=20):
        env = dict(os.environ, POCKETPOST_CONFIG=str(box / "pair.json"), TURNS_LOG=str(box / "log"), TURNS_WAIT=str(wait))
        env.pop("POCKETPOST_CHAT", None), env.pop("POCKETPOST_QUEUE", None)
        self.p = subprocess.Popen([sys.executable, str(HERE), "chat"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8", env=env)

    def ask(self, tool, **args):
        self.p.stdin.write(json.dumps({"id": 1, "method": "tools/call", "params": {"name": tool, "arguments": args}}) + "\n")
        self.p.stdin.flush()

    def hear(self):
        r = json.loads(self.p.stdout.readline())["result"]
        return r["content"][0]["text"], r.get("isError", False)

    def do(self, tool, **args):
        self.ask(tool, **args)
        return self.hear()

    def close(self):
        self.p.kill()
        self.p.wait()
        self.p.stdin.close(), self.p.stdout.close()


class Turns(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.box, self.chats = Path(self.tmp.name), []

    def tearDown(self):
        for c in self.chats:
            c.close()
        self.tmp.cleanup()

    def chat(self, **kw):
        self.chats.append(Chat(self.box, **kw))
        return self.chats[-1]

    def log(self):
        return (self.box / "log").read_text().split("\n")[:-1] if (self.box / "log").exists() else []

    def test_many_at_once_never_overlap(self):
        chats = [self.chat() for _ in range(5)]
        for _ in range(4):
            for i, c in enumerate(chats):
                c.ask("change", who=str(i), seconds="0.05")
            for c in chats:
                self.assertEqual(c.hear(), ("changed", False))
        log = self.log()
        self.assertEqual(len(log), 40)
        for a, b in zip(log[::2], log[1::2]):
            self.assertEqual((a.split()[0], b.split()[0], a.split()[1]), ("start", "end", b.split()[1]))
        self.assertIn("Nobody", chats[0].do("show_queue")[0])

    def test_reserved_turn_keeps_others_out_but_lets_them_look(self):
        a, b = self.chat(), self.chat(wait=1)
        self.assertIn("It's this chat's turn", a.do("take_turn", chat="Racing", task="try a build", minutes=5)[0])
        text, bad = b.do("change", who="b")
        self.assertTrue(bad and "Nothing was done" in text and "Racing has the 3DS, for: try a build" in text and "number 1" in text, text)
        self.assertEqual(b.do("look"), ("seen", False))
        self.assertEqual(a.do("change", who="a"), ("changed", False))
        self.assertIn("Next: A chat", a.do("finish_turn")[0])
        self.assertEqual(b.do("change", who="b"), ("changed", False))
        self.assertEqual(self.log(), ["look", "start a", "end a", "start b", "end b"])

    def test_a_look_waits_for_a_running_command(self):
        a, b = self.chat(), self.chat()
        a.ask("change", who="a", seconds="1.5")
        while not self.log():
            time.sleep(.02)
        self.assertEqual(b.do("look"), ("seen", False))
        self.assertEqual(self.log(), ["start a", "end a", "look"])

    def test_closed_chat_loses_its_turn(self):
        a, b = self.chat(), self.chat(wait=25)
        a.do("take_turn", chat="Gone", task="x", minutes=60)
        a.close()
        self.chats.remove(a)
        self.assertEqual(b.do("change", who="b"), ("changed", False))

    def test_silent_chat_past_its_time_makes_way_and_running_one_does_not(self):
        a, b = self.chat(), self.chat(wait=10)
        a.do("take_turn", chat="Slow", task="x", minutes=1)
        q = self.box / ".pocketpost-queue.json"
        d = json.loads(q.read_text())
        d["turns"][0]["until"] = d["turns"][0]["used"] = time.time() - 100
        q.write_text(json.dumps(d))
        a.ask("change", who="a", seconds="3")           # late, but at work: never interrupted
        while not self.log():
            time.sleep(.02)
        self.assertEqual(b.do("change", who="b"), ("changed", False))
        self.assertEqual(a.hear(), ("changed", False))
        self.assertEqual(self.log(), ["start a", "end a", "start b", "end b"])
        self.assertIn("gone quiet", b.do("show_queue")[0])

    def test_unclaimed_place_is_passed_over(self):
        a, b, c = self.chat(), self.chat(wait=0), self.chat(wait=10)
        a.do("take_turn", chat="A", task="x")
        b.do("take_turn", chat="B", task="y", wait_seconds=0)
        c.ask("change", who="c")
        time.sleep(.7)
        a.do("finish_turn")
        self.assertEqual(c.hear(), ("changed", False))

    def test_notes_and_a_better_order(self):
        a, b, c = self.chat(), self.chat(), self.chat()
        a.do("take_turn", chat="A", task="test", minutes=5)
        b.do("take_turn", chat="B", task="big install", minutes=20, wait_seconds=0)
        text = c.do("take_turn", chat="C", task="one picture", minutes=1, wait_seconds=0)[0]
        self.assertIn("Turn 3 is much shorter than turn 2", text)
        self.assertIn("B", c.do("leave_note", chat="C", text="May I go before your install?")[0])
        self.assertIn("New note from C", b.do("show_queue")[0])
        self.assertNotIn("New note", b.do("show_queue")[0])
        text = b.do("change_queue", turn=3, to="first")[0]
        self.assertLess(text.index("one picture"), text.index("big install"))
        a.do("finish_turn")
        self.assertIn("It's this chat's turn", c.do("take_turn", chat="C", task="one picture", minutes=1)[0])
        self.assertTrue(b.do("change_queue", turn=99, to="last")[1])

    def test_big_files_get_an_honest_estimate(self):
        import pocket_post as pp
        big = self.box / "big.cia"
        with open(big, "wb") as f:
            f.truncate(520_000_000)
        self.assertEqual(pp.guess({"local_path": str(big)}), 10)
        self.assertEqual(pp.guess({"title": "x"}), 2)

    def test_chats_saving_the_pairing_at_once(self):
        with tempfile.TemporaryDirectory() as d:
            env = dict(os.environ, POCKETPOST_CONFIG=str(Path(d) / "pair.json"))
            code = f"import sys; sys.path.insert(0, {str(HERE.parent.parent / 'pc')!r}); import pocket_post as pp\nfor i in range(150): pp.store({{'n': i}}); assert 'n' in pp.load()"
            for p in [subprocess.Popen([sys.executable, "-c", code], env=env, stderr=subprocess.PIPE, text=True) for _ in range(4)]:
                self.assertEqual(p.communicate(timeout=40)[1], "")

    def test_damaged_file_starts_over(self):
        (self.box / ".pocketpost-queue.json").write_text("{oops")
        self.assertEqual(self.chat().do("change", who="a"), ("changed", False))

    def test_scripts_can_share_a_named_turn(self):
        env = dict(os.environ, POCKETPOST_CONFIG=str(self.box / "pair.json"))
        env.pop("POCKETPOST_QUEUE", None), env.pop("POCKETPOST_CHAT", None)

        def hand(*a, **more):
            p = subprocess.run([sys.executable, str(HERE.parent.parent / "pc/pocket_post.py"), *a], env=dict(env, **more), capture_output=True, text=True, timeout=30)
            return p.returncode, p.stdout
        self.assertEqual(hand("take_turn", "chat=x", "task=y")[0], 2)
        self.assertEqual(hand("take_turn", "chat=x", "task=y", POCKETPOST_CHAT="Mine")[0], 0)
        self.assertIn("this chat", hand("show_queue", POCKETPOST_CHAT="Mine")[1])
        self.assertIn("Mine has the 3DS", self.chat(wait=0).do("change", who="b")[0])
        self.assertEqual(hand("finish_turn", POCKETPOST_CHAT="Mine")[0], 0)


if __name__ == "__main__":
    unittest.main()
