"""Synthetic pair for the record format, using the real replay binary."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/booklab"))
import export_match as exporter  # noqa: E402

REPLAY = Path(sys.argv.pop(1))


class MatchTests(unittest.TestCase):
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
                            Termination=f"loss conceded by {white}")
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
            csv.write_text(rows.splitlines()[0] + "\n")
            with self.assertRaisesRegex(ValueError, "expected 2 games"):
                exporter.load(folder, REPLAY)


if __name__ == "__main__":
    unittest.main()
