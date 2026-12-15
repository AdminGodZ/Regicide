"""Network-free checks for the Windows opponent setup and PDN analysis."""

from argparse import Namespace
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile
import zlib

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path[:0] = [str(TOOLS / "opponents"), str(TOOLS / "booklab")]
import tal  # noqa: E402
import theory  # noqa: E402


class TalTests(unittest.TestCase):
    def test_stage_local_release(self):
        with tempfile.TemporaryDirectory() as temp:
            archive = Path(temp) / "local.zip"
            folder = Path(temp) / "private engine"
            with zipfile.ZipFile(archive, "w") as f:
                for path in (*tal.FILES, "NOTICE"):
                    f.writestr("release\\" + path.replace("/", "\\"), b"fixture")
            args = Namespace(directory=folder, archive=archive, six=None)
            with self.assertRaisesRegex(ValueError, "checksum"):
                tal.prepare(args)
            self.assertFalse(folder.exists())
            with patch.object(tal, "ARCHIVE_SHA256", tal.digest(archive)):
                tal.prepare(args)
                self.assertTrue((folder / "NOTICE").is_file())
                manifest = (folder / "SHA256SUMS").read_text()
                for path in tal.FILES:
                    self.assertIn(f"{tal.digest(folder / path)}  {path}\n", manifest)
                with self.assertRaisesRegex(ValueError, "already exists"):
                    tal.prepare(args)

    def test_refuse_bad_six_piece_file(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "egdb6d.bin"
            path.write_bytes(b"RCEG")
            with self.assertRaisesRegex(ValueError, "complete six-piece"):
                tal.check_six(path)

    def test_reject_same_size_stale_cache(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "egdb6d.bin"
            cache = path.with_suffix(".bin.raw")
            compressor = zlib.compressobj(wbits=-15)
            data = compressor.compress(b"test") + compressor.flush()
            path.write_bytes(b"header" + data)
            offsets = (0, len(data))
            tal.check_blocks(path, offsets, {0: 4})  # before rcheck creates its cache
            with self.assertRaisesRegex(ValueError, "invalid Tal table block"):
                tal.check_blocks(path, offsets, {0: 5})
            cache.write_bytes(b"test".ljust(4096, b"\0"))
            tal.check_blocks(path, offsets, {0: 4})
            cache.write_bytes(b"oops".ljust(4096, b"\0"))
            with self.assertRaisesRegex(ValueError, "decoded table mismatch"):
                tal.check_blocks(path, offsets, {0: 4})

    def test_readback_must_match(self):
        transcript = "id name Checkers System Tal 1.0\nready\nreply 1 threads 1\nreply 1 1\n"
        result = subprocess.CompletedProcess([], 0, transcript, "")
        with tempfile.TemporaryDirectory() as temp, patch.object(tal.subprocess, "run", return_value=result):
            log = Path(temp) / "log"
            tal.preflight("host", "tal", ["set threads 1"], {"get threads": "1"}, log)
            self.assertIn("cmd get threads", log.read_text())
            with self.assertRaisesRegex(ValueError, "expected 2"):
                tal.preflight("host", "tal", ["set threads 2"], {"get threads": "2"}, log)

    def test_native_book_path(self):
        path = r"C:\match data\new book.bin"
        result = subprocess.CompletedProcess([], 0, "ready\nreply 1 C:\\\\match data\\\\new book.bin\n", "")
        with tempfile.TemporaryDirectory() as temp, patch.object(tal.subprocess, "run", return_value=result):
            log = Path(temp) / "log"
            tal.preflight("host", "regicide", [], {"get bookfile": path}, log)
            with self.assertRaisesRegex(ValueError, "expected"):
                tal.preflight("host", "regicide", [], {"get bookfile": path + "x"}, log)

    def test_book_and_search_comments(self):
        pdn = ('[Black "Checkers System Tal 1.0"]\n[White "Regicide 1.0.0"]\n\n'
               '1. 9-13 {0.00s CST  9-13  book  value 7} 21-17 '
               '2. 6-9 {0.51s CST  6-9  depth 20\nvalue -18  time 0.51s  nodes 734182} *')
        (tags, moves), = theory.parse_pdn(pdn)
        self.assertEqual(theory.family(tags["Black"]), "tal")
        self.assertIn("tal", theory.TOP)
        self.assertEqual(theory.family(tags["White"]), "regicide")
        self.assertEqual(theory.family("cstal64.dll"), "tal")
        self.assertEqual(theory.is_book("tal", moves[0][1]), 1)
        self.assertEqual(theory.score_of(moves[0][1]), 7)
        self.assertEqual(theory.is_book("tal", moves[2][1]), 0)
        self.assertEqual(theory.score_of(moves[2][1]), -18)


if __name__ == "__main__":
    unittest.main()
