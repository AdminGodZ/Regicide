"""Exercise the optional table adjudicator and replay with real generated tables."""
import csv
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


# The last case would be a win with a fresh clock. A quiet king step must leave it live.
CASES = {
    "B:W10,K12:BK3,K6": ("6x15", "1-0", "egdb"),
    "W:WK27,K30:BK21,23": ("27x18", "0-1", "egdb"),
    "B:W14,K32:BK9": ("9x18", "1/2-1/2", "egdb"),
    "B:WK32:BK1": ("1-5", "1/2-1/2", "egdb"),
    "B:W14:B9": ("9x18", "1-0", "no legal moves"),
    "B:WK12:BK3,K10": ("10-15", "1/2-1/2", "max plies"),
}


def peer():
    print("id name table fixture\nready", flush=True)
    for line in sys.stdin:
        fields = line.split()
        if fields[0] == "newgame":
            print("ok", flush=True)
        elif fields[0] == "position":
            move = "11-15" if fields[1] == "startpos" else CASES[fields[2]][0]
            print("ok", flush=True)
        elif fields[0] == "go":
            # A deliberately unreliable claimant. Only the referee may score.
            print(f"bestmove {move} result draw time 0", flush=True)
        elif fields[0] == "quit":
            break


if sys.argv[1] == "--peer":
    peer()
    sys.exit()

GEN, MATCH, REPLAY = sys.argv[1:4]
del sys.argv[1:4]


class TableTests(unittest.TestCase):
    def test_adjudication(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            db = path / "tiny tables"
            subprocess.run([GEN, "build", "--max", "3", "--mtc", "3", "--dir", db, "--threads", "1"],
                           check=True, stdout=subprocess.DEVNULL)
            starts = path / "starts.txt"
            starts.write_text("\n".join(CASES) + "\n")
            engine = f'exec:"{Path(sys.executable).as_posix()}" -B "{Path(__file__).as_posix()}" --peer'
            command = [MATCH, "-a", engine, "-b", engine, "--openings", starts, "--pairs-together",
                       "-c", "1", "--max-plies", "1", "-o", path / "out"]
            for extra in (["--cb-claims"], ["--accept-draw-claims"], ["--no-progress", "0"]):
                bad = subprocess.run(command + ["--adjudicate-egdb", db, *extra], capture_output=True, text=True)
                self.assertEqual(bad.returncode, 2)
                self.assertIn("requires", bad.stderr)
            bad = subprocess.run(command + ["--adjudicate-egdb", path / "absent"], capture_output=True, text=True)
            self.assertEqual(bad.returncode, 2)
            self.assertFalse((path / "out").exists())
            subprocess.run(command + ["--adjudicate-egdb", db], check=True, timeout=45)
            rows = list(csv.DictReader(io.StringIO((path / "out" / "results.csv").read_text())))
            self.assertEqual(len(rows), 2 * len(CASES))
            for i, (_, result, reason) in enumerate(CASES.values()):
                for leg in range(2):
                    row = rows[2 * i + leg]
                    self.assertEqual((row["result"], row["termination"]), (result, reason))
                    self.assertTrue(row["first_claim"].endswith(" draw"))
                    points = .5 if result == "1/2-1/2" else int((result == "1-0") == (leg == 0))
                    self.assertEqual(float(row["score_a"]), points)
            games = "".join(f"{i}\t{fen}\t{move}\n" for i, (fen, (move, _, _)) in enumerate(CASES.items()))
            check = subprocess.check_output([REPLAY, "--match", "--adjudicate-egdb", db], input=games, text=True)
            expected = ["egdb " + res if reason == "egdb" else "live" if reason == "max plies" else reason
                        for _, res, reason in CASES.values()]
            self.assertEqual([line.split("\t")[-1] for line in check.splitlines()], expected)
            original = subprocess.check_output([REPLAY, "--match"], input=games, text=True)
            self.assertNotIn("egdb", original)


if __name__ == "__main__":
    unittest.main()
