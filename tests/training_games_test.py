"""Check result rules, reproducible game selection and complete-game exclusions."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/nnue"))
import curate  # noqa: E402

GEN, DATAGEN, SELFPLAY = sys.argv[1:4]
del sys.argv[1:4]


class Games(unittest.TestCase):
    def test_records(self):
        record = curate.RECORD.pack(0xfff00000, 0xfff, 0, 3, curate.START, 0)
        # After 11-15. The same position with colours exchanged is a contact too.
        second = curate.RECORD.pack(0xffb40000, 0xfff, 0, -4, 1, 0)
        start = curate.fen_key("B:W21-32:B1-12")
        self.assertEqual(list(curate.games(record))[0][0], [start])
        other = curate.fen_key("W:W21-32:B1-10,12,15")
        self.assertEqual(other, curate.fen_key("B:W18,21,23-32:B1-12"))
        for invalid in (b"", record[:-1], second, record + second[:-1] + b"\x01"):
            with self.assertRaises(ValueError):
                list(curate.games(invalid))
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            raw = root / "marked.bin"
            raw.write_bytes(record + second)
            with self.assertRaisesRegex(ValueError, "no eligible"):
                curate.curate([raw], {other}, root / "excluded")
            raw.write_bytes(record + second + record + record)
            report = curate.curate([raw], {other}, root / "clean")
            self.assertEqual((report["games"], report["excluded_games"], report["repeated_starts"]), (1, 1, 1))
            self.assertEqual((root / "clean").read_bytes(), record)
            with self.assertRaises(FileExistsError):
                curate.curate([raw], set(), root / "clean")

    def test_indexed(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            db = root / "db"
            subprocess.run([GEN, "build", "--max", "3", "--mtc", "3", "--dir", db, "--threads", "1"],
                           check=True, stdout=subprocess.DEVNULL)
            args = [DATAGEN, "--nodes", "2048", "--adjudicate-egdb", db, "--seed", "11"]

            def generate(path, start, count, workers):
                cmd = args + ["--out", path, "--indexed-from", str(start), "--games", str(count),
                              "--threads", str(workers)]
                msg = subprocess.check_output(cmd, text=True)
                self.assertIn("WLD3 draws, fresh MTC3 wins, 79 reversible plies", msg)
                self.assertIn("done: games", msg)
                self.assertNotEqual(subprocess.run(cmd, capture_output=True).returncode, 0)
                return path

            full = generate(root / "full", 101, 16, 2)
            one = generate(root / "one", 101, 8, 1)
            two = generate(root / "two", 109, 8, 1)

            def unpack(path):
                return [raw for _, raw in curate.games(path.read_bytes())]

            self.assertCountEqual(unpack(full), unpack(one) + unpack(two))
            a = curate.curate([full], set(), root / "a")
            b = curate.curate([two, one], set(), root / "b")
            self.assertEqual(a, b)
            self.assertEqual((root / "a").read_bytes(), (root / "b").read_bytes())
            for invalid in (["--indexed-from", "-1"], ["--egdb", db], ["--threads", "0"]):
                res = subprocess.run([*args, "--out", root / "bad", *invalid], capture_output=True)
                self.assertEqual(res.returncode, 2)
                self.assertFalse((root / "bad").exists())

            opening = root / "examples"
            opening.write_text("B:W10,K12:BK3,K6\nW:WK27,K30:BK21,23\nB:W14,K32:BK9\n")
            play = [SELFPLAY, "--nodes", "2048", "--adjudicate-egdb", db, "--positions", opening,
                    "--threads", "1", "--log-pairs"]
            report = subprocess.check_output(play, text=True)
            self.assertIn("WLD3 draws, fresh MTC3 wins, 79 reversible plies", report)
            self.assertIn("B:W10,K12:BK3,K6 1.0 0.0", report)
            self.assertIn("W:WK27,K30:BK21,23 0.0 1.0", report)
            self.assertIn("B:W14,K32:BK9 0.5 0.5", report)
            tune, state = root / "tune", root / "state"
            tune.write_text("lmr_base 60 0 200 20 0.05\ncorr_hist 0 0 200 25 0.05\n")
            spsa = play[:-1] + ["--spsa", tune, "--spsa-out", state, "--pairs", "6"]
            report = subprocess.check_output(spsa, text=True)
            self.assertRegex(report, r"SPSA 6 lmr_base=[\d.]+ corr_hist=[\d.]+\nfinal lmr_base=\d+,corr_hist=\d+\n$")
            self.assertRegex(state.read_text(), r"^# after pair 6\nlmr_base [\d.e+-]+ 0 200 20 0.05\ncorr_hist ")
            spsa[spsa.index(tune)] = state
            self.assertIn("SPSA 8 ", subprocess.check_output(spsa[:-1] + ["8", "--spsa-first", "6"], text=True))
            for extra in (["--b", "lmr_base=80"], ["--spsa-first", "6"], ["--spsa", opening], ["--log-pairs"]):
                self.assertEqual(subprocess.run(spsa + extra, capture_output=True).returncode, 2)
            for invalid in (["--adjudicate", "600"], ["--egdb", db], ["--draw-plies", "78"]):
                self.assertEqual(subprocess.run(play + invalid, capture_output=True).returncode, 2)


if __name__ == "__main__":
    unittest.main()
