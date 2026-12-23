"""One fixed-node contrast against built-in n9a with independent pair and checkpoint checks."""

import argparse
from collections import Counter
import csv
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/paired"))
from freeze import board_class, require  # noqa: E402

SCREEN = ROOT / "experiments/n9a/starts.txt"
SCREEN_SHA = "68a7ec388af7ddfbab4057996231c22a0a9eaba76249547d8bb3af42f9d7f007"
SEARCH = ["lmr_base=120", "lmr_base=80", "follow_hist=50", "capture_hist=1", "tt_hist=1",
          "lmr_fine=1", "alternate_cut=1"]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def shuffle(panel):
    fens = [line.split()[0] for line in panel.read_text(encoding="ascii").splitlines()]
    require(len(fens) == len(set(map(board_class, fens))) == 1600, "expected 1600 distinct starts")
    state = 0x9E3779B97F4A7C15
    for n in range(len(fens), 1, -1):
        state = (state * 6364136223846793005 + 1442695040888963407) % (1 << 64)
        j = (state >> 33) % n
        fens[j], fens[n-1] = fens[n-1], fens[j]
    return fens


def elo(p):
    return -400 * math.log10(1 / max(.000001, min(.999999, p)) - 1)


def check(log, fens, param):
    lines = iter(log.read_text(encoding="ascii").splitlines())
    require(next(lines, "") == "referee: WLD8 draws, fresh MTC6 wins, 79 reversible plies", "wrong referee")
    require(next(lines, "") == f'openings 1600, pairs 1600, A="{param}" B=""', "unexpected match header")
    games, penta, records = Counter(), [0] * 5, {}
    for count in range(1, 1601):
        fields = next(lines, "").split()
        require(len(fields) == 5 and fields[0] == "PAIR" and fields[1].isdigit(), f"bad pair line {count}")
        i = int(fields[1])
        require(0 <= i < 1600 and i not in records and fields[2] == fens[i], f"bad or duplicated pair {i}")
        require(all(v in ("0.0", "0.5", "1.0") for v in fields[3:]), "bad score")
        b, w = map(float, fields[3:])
        records[i] = b, w
        games.update((b, w))
        penta[int((b + w) * 2)] += 1
        if count % 20 == 0:
            win, draw, loss = games[1], games[.5], games[0]
            mean = (win + draw / 2) / (2 * count)
            var = sum(n * (k / 4 - mean)**2 for k, n in enumerate(penta)) / count
            margin = 1.96 * math.sqrt(var / count)
            expected = (("final " if count == 1600 else "") +
                        f"games {2*count}  A: +{win} ={draw} -{loss}  score {mean:.4f}  "
                        f"draws {100*draw/(2*count):.1f}%  elo {elo(mean):+.1f} "
                        f"[{elo(mean-margin):+.1f}, {elo(mean+margin):+.1f}]  penta [{' '.join(map(str,penta))}]")
            actual = next(lines, "").strip()
            require(actual == expected, f"bad checkpoint {count}\n{actual}\nexpected {expected}")
    require(next(lines, None) is None, "trailing data")
    interval = [mean - margin, mean + margin] if var else None
    summary = dict(wdl=[win, draw, loss], penta=penta, pairs_ahead=penta[3]+penta[4], pairs_behind=sum(penta[:2]),
                   score=mean, paired_95=interval, elo=elo(mean),
                   elo_95=[elo(v) for v in interval] if interval else None,
                   split_wins=sum(abs(b-w) == 1 for b, w in records.values()),
                   double_draws=sum(b == w == .5 for b, w in records.values()))
    return records, summary


def run(args):
    require(bool(args.confirm) == bool(args.sha256), "supply both --confirm and --sha256 for confirmation")
    panel = args.confirm or SCREEN
    expected = args.sha256 or SCREEN_SHA
    require(digest(panel) == expected and (not args.confirm or expected != SCREEN_SHA), "wrong panel")
    fens = shuffle(panel)
    require(1 <= args.threads <= 24, "invalid worker count")
    if args.net:
        require((args.net.parent / "verified.sha256").read_text().split() == [digest(args.net), args.net.name],
                "need the verified final export")
    if not args.control:
        require(args.net or args.param, "select a network or a parameter")
    nodes = 500000 if args.confirm else 100000
    cmd = [args.selfplay, "--positions", panel, "--nodes", nodes, "--threads", args.threads, "--tha", 1,
           "--thb", 1, "--hash", 16, "--adjudicate-egdb", args.db, "--log-pairs"]
    if args.net:
        cmd.extend(["--evala", args.net])
    if args.param:
        cmd.extend(["--a", args.param])
    cmd = list(map(str, cmd))
    root = args.out
    root.mkdir(parents=True, exist_ok=False)
    meta = dict(command=cmd, executable=digest(args.selfplay), network=digest(args.net or ROOT / "src/weights/net.bin"),
                starts=expected, nodes=nodes, param=args.param or "")
    (root / "inputs.json").write_text(json.dumps(meta, indent=2) + "\n")
    log = root / "match.log"
    with log.open("xb") as out, (root / "errors.log").open("xb") as errors:
        subprocess.run(cmd, stdout=out, stderr=errors, check=True)
    records, summary = check(log, fens, meta["param"])
    if args.control:
        require(summary["penta"] == [0, 0, 1600, 0, 0], "nonzero control")
    require(digest(panel) == expected, "panel changed during play")
    with (root / "pairs.csv").open("x", newline="") as out:
        writer = csv.writer(out)
        writer.writerow(["id", "fen", "candidate_black", "candidate_white"])
        for i, fen in enumerate(fens):
            writer.writerow([i, fen, *records[i]])
    summary["log_sha256"] = digest(log)
    (root / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--selfplay", type=Path, required=True)
    p.add_argument("--db", type=Path, required=True)
    p.add_argument("--threads", type=int, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--net", type=Path)
    p.add_argument("--param", choices=SEARCH)
    p.add_argument("--control", action="store_true")
    p.add_argument("--confirm", type=Path)
    p.add_argument("--sha256")
    run(p.parse_args())
