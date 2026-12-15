"""Run in the training environment with python tools/nnue/test_train.py."""
import contextlib
import io
from pathlib import Path
import tempfile
import unittest

import numpy as np
import torch

import nnue
import train


class TrainingTests(unittest.TestCase):
    def test_export_round_trip(self):
        torch.manual_seed(73)
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            inputs = [Path(__file__).resolve().parents[2] / "src/weights/net.bin"]
            for arch in (nnue.Arch(1, 128, 16, 32, 1), nnue.Arch(2, 256, 64, 16, 4)):
                model = nnue.Net(arch, 500)
                model.clip_()
                source = root / f"v{arch.version}.nnue"
                nnue.write_rgnn(source, nnue.quantise(model))
                inputs.append(source)
            for source in inputs:
                with self.subTest(source=source):
                    model = nnue.from_rgnn(nnue.read_rgnn(source))
                    copy = root / "copy.nnue"
                    nnue.write_rgnn(copy, nnue.quantise(model))
                    self.assertEqual(source.read_bytes(), copy.read_bytes())

    def test_external_ranges(self):
        model = nnue.Net(nnue.Arch(1, 128, 16, 16, 1))
        weights = nnue.quantise(model)
        weights["l1_weight"][0, 0] = -128
        with self.assertRaisesRegex(ValueError, "l1_weight"):
            nnue.from_rgnn(weights)

    def test_whole_games(self):
        rec = np.zeros(100, dtype=nnue.RECORD)
        rec["black"] = 0xfff
        rec["white"] = 0xfff00000
        # An unmarked file keeps the historical record split.
        self.assertEqual(nnue.valid_start(rec, .25), 75)
        rec["stm"][[0, 20, 70, 80]] = nnue.GAME_START | nnue.PROVEN
        self.assertEqual(nnue.valid_start(rec, .25), 80)
        self.assertEqual(nnue.valid_start(rec, .20), 80)
        self.assertEqual(nnue.valid_start(rec, .19), 100)
        self.assertEqual(nnue.valid_start(rec, 0), 100)
        with tempfile.TemporaryDirectory() as d:
            source = Path(d) / "games.bin"
            rec.tofile(source)
            for minimum in (0, 9):
                data = nnue.Data([source, source], .25, minimum)
                self.assertEqual(data.train_sizes, [80, 80])
                self.assertEqual(data.n_valid, 40)
            with self.assertRaisesRegex(SystemExit, "no validation records"):
                train.main(["--data", str(source), "--out", d, "--device", "cpu", "--valid-frac", ".19"])

    def test_new_run(self):
        arch = nnue.Arch(1, 128, 16, 16, 1)
        with tempfile.TemporaryDirectory() as d:
            path = Path(d)
            net = path / "original.nnue"
            nnue.write_rgnn(net, nnue.quantise(nnue.Net(arch)))
            before = net.read_bytes()
            rec = np.zeros(32, dtype=nnue.RECORD)
            rec["black"] = 0xfff
            rec["white"] = 0xfff00000
            rec["stm"][::8] = nnue.GAME_START
            rec["result"] = 1
            rec.tofile(path / "games.bin")
            args = ["--data", str(path / "games.bin"), "--out", d, "--device", "cpu",
                    "--init-net", str(net), "--valid-frac", ".25", "--k", "100", "--loader-threads", "1",
                    "--batch", "8", "--epoch-size", "16", "--epochs", "1", "--qat-epochs", "1", "--warmup", "0",
                    "--ft", "128", "--l1", "16", "--l2", "16", "--buckets", "1"]
            with self.assertRaisesRegex(SystemExit, "architecture and output scale"):
                train.main(args + ["--out-scale", "125"])
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                train.parse_args(args + ["--resume", "unused.pt"])
            train.main(args)
            ck = torch.load(path / "last.pt", map_location="cpu", weights_only=True)
            self.assertEqual((ck["step"], ck["epoch"], ck["K"]), (2, 1, 100))
            self.assertEqual(net.read_bytes(), before)
            self.assertNotEqual((path / "net_e001.nnue").read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
