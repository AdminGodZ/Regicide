"""Synthetic match records, using the real replay binary."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/booklab"))
import export_match as exporter  # noqa: E402
import audit_match  # noqa: E402

REPLAY = Path(sys.argv.pop(1))


class MatchTests(unittest.TestCase):
    def test_audit_requires_both_sides(self):
        # The runner result picks the side to prove even on concessions. A
        # draw needs two proofs. An exhausted second search is inconclusive.
        source = [("0-1", "win claim"), ("1-0", "loss claim"), ("1/2-1/2", "draw claim"), ("1/2-1/2", "repetition")]
        games = [(dict(game=str(i), result=r, termination=t), ["9-13", "21-17", "6-9"], "fen")
                 for i, (r, t) in enumerate(source, 1)]
        calls = []

        def certify(args, stem, fen, moves, side, hold):
            self.assertEqual(moves.read_text(), "9-13 21-17 6-9\n")
            calls.append((side, hold))
            return dict(status="unresolved" if hold and side == "W" else "verified")

        with tempfile.TemporaryDirectory() as temp, patch.object(audit_match, "certify", certify), \
                patch.object(audit_match, "checked_match", return_value=({"sha256": {}}, games)):
            args = SimpleNamespace(bin=Path(temp), directory=temp, out=Path(temp) / "audit", game=None,
                                   decisive=False, to_six=False, quiet=12, win_visits=100, hold_visits=10, cache_bits=1)
            self.assertEqual(audit_match.audit(args), 1)
            self.assertEqual(calls, [("W", False), ("B", False), ("B", True), ("W", True)])
            summary = json.loads((args.out / "summary.json").read_text())
            self.assertEqual(summary["counts"], dict(verified=2, unresolved=1, rule=1))
            with self.assertRaises(FileExistsError):
                audit_match.audit(args)
            args.out = Path(temp) / "decisive"
            args.decisive = True
            self.assertEqual(audit_match.audit(args), 0)
            self.assertEqual(calls[4:], [("W", False), ("B", False)])

    def test_rule_endings(self):
        loop = "1-5 32-28 5-1 28-32"
        # Position after the 75 reversible moves from the DLL boundary test.
        prefix = ("16-11 2-6 11-8 5-9 8-3 9-5 3-7 5-1 7-2 6-10 2-6 10-7 6-9 1-5 9-6 7-2 6-1 5-9 1-6 9-13 "
                  "6-1 2-7 1-6 7-11 6-1 11-15 1-6 13-17 6-9 15-18 9-5 18-23 5-9 17-22 9-5 22-26 5-1 26-31 "
                  "1-6 23-19 6-9 19-15 9-14 31-26 14-17 26-23 17-14 15-11 14-17 11-8 17-21 23-27 21-25 8-11 "
                  "25-22 27-24 22-18 11-8 18-23 8-12 23-18 24-20 18-15 20-16 15-10 16-19 10-7 19-23 7-11 "
                  "23-19 11-16 19-23 16-11 23-19 11-16 ")
        cases = [("B:WK32:BK1", loop, "live"),
                 ("B:WK32:BK1", f"{loop} {loop}", "repetition"),
                 ("B:W14:B9", "9x18", "no legal moves"),
                 ("W:WK16:BK2,K5", prefix + "19-24 16-20 24-19", "live"),
                 ("W:WK16:BK2,K5", prefix + "19-24 16-20 24-19 20-24", "no progress"),
                 ("W:WK16:BK2,K5", prefix + "19-24 16-20 24-19 20-16", "repetition")]
        games = "".join(f"{i}\t{fen}\t{moves}\n" for i, (fen, moves, _) in enumerate(cases))
        out = subprocess.check_output([REPLAY, "--match"], input=games, text=True)
        self.assertEqual([row.split("\t")[-1] for row in out.splitlines()], [case[-1] for case in cases])
        extra = f"1\tB:WK32:BK1\t{loop} {loop} 1-5\n"
        self.assertIn("move after repetition", subprocess.check_output([REPLAY, "--match"], input=extra, text=True))
        # Theory analysis must still allow a longer variation and keep its original columns.
        theory = subprocess.check_output([REPLAY], input=extra, text=True)
        self.assertIn("Z\t1\t9\tW:WK32:BK5\n", theory)

    def test_search_attempt_limit(self):
        def exceeds(n, reason, claim="none"):
            return exporter.beyond_limit(dict(engine_plies=n, termination=reason, first_claim=claim))
        self.assertFalse(exceeds(200, "repetition"))
        self.assertTrue(exceeds(201, "repetition"))
        self.assertFalse(exceeds(200, "no legal moves", "ply 203 B win"))
        self.assertTrue(exceeds(200, "no legal moves"))

    def test_deck(self):
        deck = exporter.deck()
        self.assertEqual(len(deck), 312)
        self.assertEqual(deck[2:4], [(2, "9-13 21-17 6-9")] * 2)
        self.assertEqual(deck[278][0], 155)

    def test_export(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(exporter, "deck", return_value=exporter.deck()[2:4]):
            folder = Path(temp)
            csv, pdn = folder / "results.csv", folder / "games.pdn"
            rows = "game,pair,opening,black,white,result,score_a,termination,engine_plies,first_claim\n"
            text = ""
            a, b = "Regicide 1.0.0", "Checkers System Tal 1.0"
            for i, (black, white) in enumerate(((a, b), (b, a)), 1):
                rows += f"{i},1,ACF #2,{black},{white},1-0,{2-i},loss claim,1,ply 4 W loss\n"
                tags = dict(Event="test match", Round=f"1.{i}", Black=black, White=white, GameType=21, Result="1-0", Worker=0,
                            EngineGamesA=i-1, EngineGamesB=i-1, Opening="ACF #2: 9-13 21-17 6-9",
                            TimeControl="0.5s/move (CheckerBoard match rules)", FirstClaim="ply 4 W loss",
                            ClaimsA=f"w0 l{i-1} d0", ClaimsB=f"w0 l{2-i} d0", Termination=f"loss conceded by {white}")
                text += "".join(f'[{k} "{v}"]\n' for k, v in tags.items())
                text += "\n1. 9-13 21-17 2. 6-9 25-21 {0.01s claim=loss} 1-0\n\n"
            csv.write_text(rows)
            pdn.write_text(text)
            data = exporter.load(folder, REPLAY)
            self.assertEqual(data["opponent"], dict(name="Checkers System Tal", version="1.0", wins=[1], losses=[2]))
            self.assertEqual(data["wins"][0]["moves"], "9-13 21-17 6-9 25-21")
            self.assertEqual(data["losses"][0]["regicide"], "w")
            self.assertEqual(data["beyond200"], [])
            for old, new, why in [
                ('[EngineGamesB "1"]', '[EngineGamesB "0"]', "restart"),
                ("w0 l1 d0", "w0 l2 d0", "inconsistent claim counts"),
                ("25-21", "26-9", "illegal move"),
                ("9-13", "10-14", "wrong opening"),
                ('[Result "1-0"]', '[Result "0-1"]', "unfinished result"),
                ("} 1-0", "} 0-1", "contradictory movetext result"),
            ]:
                pdn.write_text(text.replace(old, new))
                with self.assertRaisesRegex(ValueError, why):
                    exporter.load(folder, REPLAY)
            pdn.write_text(text)
            csv.write_text(rows.replace("loss claim", "timeout"))
            with self.assertRaisesRegex(ValueError, "non-playing result"):
                exporter.load(folder, REPLAY)
            # Legal last moves, matching PDN/CSV and a terminal tag cannot
            # justify an immobility win while the other side can still play.
            csv.write_text(rows.replace("loss claim", "no legal moves").replace("ply 4 W loss", "none")
                            .replace("1-0,1,", "0-1,0,").replace("1-0,0,", "0-1,1,"))
            pdn.write_text(text.replace("1-0", "0-1").replace("ply 4 W loss", "none").replace("w0 l1 d0", "w0 l0 d0")
                           .replace(" claim=loss", "").replace(f"loss conceded by {a}", "black has no legal moves")
                           .replace(f"loss conceded by {b}", "black has no legal moves"))
            with self.assertRaisesRegex(ValueError, r"no legal moves contradicts replay \(live\)"):
                exporter.load(folder, REPLAY)
            pdn.write_text(text)
            csv.write_text(rows.splitlines()[0] + "\n")
            with self.assertRaisesRegex(ValueError, "expected 2 games"):
                exporter.load(folder, REPLAY)


if __name__ == "__main__":
    unittest.main()
