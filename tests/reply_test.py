"""Exercise the actual probe transport with a deterministic protocol peer."""
import csv
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


def fake(mode):
    print("id name scripted\nready", flush=True)
    prefix = None
    choices = {0: "9-13", 3: "25-21", 4: "11-15", 5: "24-19", 6: "15x24"}
    for line in sys.stdin:
        words = line.split()
        if words[0] == "cmd":
            print("reply 1" if line.strip() == "cmd set book 3" else "reply 0 rejected", flush=True)
        elif words[0] == "newgame":
            prefix = None
            print("ok", flush=True)
        elif words[0] == "position":
            assert words[1] == "startpos"
            prefix = words[3:]
            print("ok", flush=True)
        elif words[0] == "go":
            n = len(prefix)
            move = "1-32" if n and mode == "illegal" else choices[n]
            claim = "draw" if n and mode == "claim" else "unknown"
            print("info", " ".join(prefix), "|", line.strip())
            print(f"bestmove {move} result {claim} time 0", flush=True)
        elif words[0] == "quit":
            break


if sys.argv[1] == "--fake":
    fake(sys.argv[2])
    sys.exit()

PROBE = sys.argv.pop(1)
OPENING = "9-13 21-17 6-9"


class ProbeTests(unittest.TestCase):
    def probe(self, data, mode="normal", option="set book 3", error=None):
        with tempfile.TemporaryDirectory() as d:
            args = [PROBE, "--log", str(Path(d) / "child log.txt"), "--option", option, "--",
                    sys.executable, "-B", __file__, "--fake", mode]
            run = subprocess.run(args, text=True, input=data, capture_output=True, timeout=30)
            if error:
                self.assertNotEqual(run.returncode, 0)
                self.assertIn(error, run.stderr)
                return
            self.assertEqual(run.returncode, 0, run.stderr)
            return list(csv.DictReader(io.StringIO(run.stdout), delimiter="\t", quoting=csv.QUOTE_NONE))

    def test_both_colours(self):
        rows = self.probe(f"w\t{OPENING} 25-21 11-15\nb\t{OPENING} 25-21 11-15 24-19\n")
        self.assertEqual([(r["id"], r["ply"], r["status"], r["move"]) for r in rows],
                         [("w", "4", "prefix", "25-21"), ("w", "6", "reply", "24-19"),
                          ("b", "5", "prefix", "11-15"), ("b", "7", "reply", "15x24")])
        for first, second in (rows[:2], rows[2:]):
            self.assertEqual(float(first["bank"]), .5)
            self.assertEqual(float(second["bank"]), 1)
            self.assertTrue(first["info"].endswith("| go maxtime 0.5000 reset"))
            self.assertTrue(second["info"].endswith("| go maxtime 0.7000"))
        self.assertTrue(rows[-1]["info"].startswith(OPENING + " 25-21 11-15 24-19 "))
        self.assertEqual(rows[1]["after"], rows[3]["fen"])

    def test_exit_before_target(self):
        rows = self.probe(f"d {OPENING} 23-18 11-15")
        self.assertEqual([(r["status"], r["expected"], r["move"]) for r in rows], [("deviation", "23-18", "25-21")])
        rows = self.probe(f"c {OPENING} 25-21 11-15", mode="claim")
        self.assertEqual([r["status"] for r in rows], ["claim"])

    def test_rejected(self):
        self.probe("a 9-13 21-17", error="incomplete ballot")
        self.probe(f"a {OPENING} 1-32", error="illegal move")
        self.probe(f"a {OPENING}", mode="illegal", error="illegal reply")
        self.probe(f"a {OPENING}", option="set book 100", error="rejected")
        self.probe(f"a {OPENING}\na {OPENING}", error="duplicate id")


if __name__ == "__main__":
    unittest.main()
