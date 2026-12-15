"""Tests for fixed board selection, colour reversal and pair-level arithmetic."""
from collections import Counter
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/paired"))
import freeze  # noqa: E402
import score  # noqa: E402

GEN = sys.argv.pop(1)
FEN = "B:W17,18,19,21,23,25,27,28,29,31:B1,2,3,4,8,9,10,11,12,14"
LINE = "9-13 21-17 6-9 25-21 11-15 24-19 15x24 28x19 9-14 30-25 5-9 32-28 7-11 22-18 13x22 26x17"


class Pairs(unittest.TestCase):
    def test_exclude(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            earlier, candidates, records = [root / name for name in ("earlier", "candidates", "training")]
            earlier.write_text("B:W21-32:B1-12\n")
            row = f"3\t{FEN}\t45\t{LINE}\n"
            candidates.write_text(row.replace("3\t", "4\t", 1) + row)
            args = [GEN, "filter", earlier, candidates, records]
            records.write_bytes(bytes(16))
            self.assertEqual(subprocess.check_output(args, text=True), row)

            def bits(squares):
                return sum(1 << ((int(n) - 1) ^ 28) for n in squares[1:].split(","))

            _, w, b = FEN.split(":")
            bw, ww = bits(b), bits(w)
            def flip(v):
                return int(f"{v:032b}"[::-1], 2)

            for black, white, turn in ((bw, ww, 0), (flip(ww), flip(bw), 1)):
                records.write_bytes(struct.pack("<IIIhBb", black, white, 0, 900, 192 | turn, -1))
                self.assertEqual(subprocess.check_output(args, text=True), "")
            records.write_bytes(bytes(15))
            self.assertNotEqual(subprocess.run(args).returncode, 0)
            records.write_bytes(bytes(16))
            candidates.write_text(row.replace("26x17", "1-32"))
            self.assertNotEqual(subprocess.run(args).returncode, 0)

    def test_frozen(self):
        # Synthetic rows exercise stratification. Replay of real walks is covered by filter.
        rows = []
        for _ in range(2):
            for band, turn, favoured in freeze.CELLS:
                i = len(rows)
                fen = f"{turn}:W18,19,22,24,25,30,31:B1,2,3,4,5,K{6+i%10},K{26+i//10}"
                value = freeze.BANDS[band][0] * (1 if turn == favoured else -1)
                rows.append(freeze.Start(i, fen, value, LINE).line())
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            source = root / "eligible"
            source.write_bytes(freeze.lines(rows[::-1]))
            a = freeze.freeze(source, root / "a", 1, 1)
            source.write_bytes(freeze.lines(rows))
            b = freeze.freeze(source, root / "b", 1, 1)
            self.assertEqual(a["primary"], b["primary"])
            self.assertNotEqual(a["primary"], a["reserve"])
            path = root / "a/primary"
            sha = a["primary"]["positions_sha256"]
            self.assertEqual(len(score.verify_panel(path, sha)[1]), 16)
            full = path / "all.fen"
            self.assertEqual(freeze.digest(full.read_bytes()), a["primary"]["fens_sha256"])
            full.write_text("truncated")
            with self.assertRaisesRegex(ValueError, "changed combined"):
                score.verify_panel(path, sha)
            full.write_bytes((path / "001.txt").read_bytes())
            (path / "001.txt").write_text("truncated")
            with self.assertRaisesRegex(ValueError, "changed match input"):
                score.verify_panel(path, sha)
            with self.assertRaisesRegex(ValueError, "insufficient"):
                freeze.freeze(source, root / "short", 2, 1)
        self.assertEqual(freeze.board_class("B:W21,23,24,26,27,28:B1,2,3,K9,10"),
                         freeze.board_class("W:W23,K24,30,31,32:B5,6,7,9,10,12"))
        with self.assertRaisesRegex(ValueError, "duplicate"):
            freeze.parse("\n".join([rows[0], rows[0]]))

    def test_schedule(self):
        firsts = Counter()
        for j in range(0, 100, 4):
            slots, edges = Counter(), Counter()
            for i in range(j, j + 4):
                first, order = freeze.plan(i)
                firsts[first] += 1
                slots.update(enumerate(order))
                edges.update(zip(order, order[1:]))
            self.assertEqual(len(slots), 16)
            self.assertEqual(len(edges), 12)
        self.assertEqual(firsts, dict(B=50, W=50))

    def test_pair_scores(self):
        outcomes = [(0, 0), (0, .5), (0, 1), (.5, .5), (1, .5), (1, 1)]
        pairs = [dict(B=b, W=w, block=i//2, favoured="B") for i, (b, w) in enumerate(outcomes)]
        result = score.stats(pairs)
        self.assertEqual(result["penta"], [1, 1, 2, 1, 1])
        self.assertEqual(result["wdl"], [4, 4, 4])
        self.assertEqual(result["elo"], 0)
        self.assertEqual(result["double_draws"], 1)
        self.assertEqual(result["split_wins"], 1)
        self.assertIsNone(score.stats(pairs[2:4])["paired_95"])

    def test_legs(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            start = freeze.Start(99, FEN, 45, LINE)
            for block in (1, 2):
                names = ("Regicide 1.0.0", "Cake 1.89k")
                csv = "game,pair,opening,black,white,result,score_a,termination,engine_plies,first_claim\n"
                pdn = ""
                for leg in (0, 1):
                    b, w = names if (leg == 0) == (block == 1) else names[::-1]
                    csv += f"{leg+1},1,file:1,{b},{w},1-0,{1-leg},egdb,1,none\n"
                    tags = dict(Event="pair", Round=f"1.{leg+1}", Black=b, White=w, Result="1-0", GameType=21,
                                SetUp=1, FEN=FEN, Opening="file:1", Worker=0, EngineGamesA=leg, EngineGamesB=leg,
                                FirstClaim="none", TimeControl="0.5s/move (CheckerBoard match rules)",
                                Adjudication="WLD8 draws, fresh MTC6 wins", Termination="endgame database adjudication")
                    pdn += "".join(f'[{k} "{v}"]\n' for k, v in tags.items()) + "\n1. 11-15 1-0\n\n"
                (root / "results.csv").write_text(csv)
                (root / "games.pdn").write_text(pdn)
                with patch.object(score, "replayed") as replay:
                    _, pairs, _, _ = score.score_block(root, block, [start], "cake", None, None)
                    self.assertEqual((pairs[0]["B"], pairs[0]["W"]), (1, 0))
                    replay.assert_called_once()
                for before, after in (("1-0", "0-1"), ("11-15", ""), ("file:1", "file:2"), ("0.5s", "0.1s"),
                                      (FEN, FEN.replace("17", "16")), ('EngineGamesB "1"', 'EngineGamesB "0"')):
                    (root / "games.pdn").write_text(pdn.replace(before, after))
                    with self.assertRaises(ValueError):
                        score.score_block(root, block, [start], "cake", None, None)


if __name__ == "__main__":
    unittest.main()
