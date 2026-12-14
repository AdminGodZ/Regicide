"""Audit a complete selfplay --log-pairs run on the frozen, scored FEN panel."""

import argparse
import collections
import hashlib
import json
import math
import pathlib
import re


def require(condition, message):
    if not condition:
        raise ValueError(message)


def schedule(raw):
    rows = [line.split() for line in raw.decode("ascii").splitlines()]
    cells = collections.Counter((fen[0], int(score) > 0) for fen, score in rows)
    require(len(cells) == 4 and set(cells.values()) == {400}, f"unexpected cell counts: {cells}")
    require(all(45 <= abs(int(score)) <= 120 for _, score in rows), "score out of range")
    boards = [fen for fen, _ in rows]
    require(len(set(boards)) == 1600, "duplicate starting board")
    # Match the fixed Fisher-Yates shuffle, including uint64 wraparound.
    state = 0x9E3779B97F4A7C15
    for n in range(len(boards), 1, -1):
        state = (state * 6364136223846793005 + 1442695040888963407) % (1 << 64)
        j = (state >> 33) % n
        boards[j], boards[n - 1] = boards[n - 1], boards[j]
    return boards


def elo(score):
    s = max(1e-6, min(1 - 1e-6, score))
    return 400 * math.log10(s / (1 - s))


def check(raw, log):
    boards = schedule(raw)
    rows = {}
    totals = []
    half_points = {"0.0": 0, "0.5": 1, "1.0": 2}
    for line in log.splitlines():
        if line.startswith("PAIR"):
            _, index, fen, black, white = line.split()
            i = int(index)
            require(0 <= i < len(boards) and i not in rows, f"bad or duplicate pair {i}")
            require(boards[i] == fen, f"wrong board for pair {i}")
            rows[i] = half_points[black], half_points[white]
        elif line.startswith("final"):
            totals.append(line)
    require(len(rows) == len(boards), f"incomplete run: {len(rows)} of {len(boards)} pairs")
    require(len(totals) == 1, "expected one final summary")
    games = collections.Counter(g for pair in rows.values() for g in pair)
    wdl = [games[2], games[1], games[0]]
    pairs = collections.Counter(map(sum, rows.values()))
    penta = [pairs[i] for i in range(5)]
    summary = re.fullmatch(r"final games (\d+)  A: \+(\d+) =(\d+) -(\d+)  .*  penta \[([0-9 ]+)\]", totals[0])
    require(summary is not None, "bad final summary")
    require([int(x) for x in summary.groups()[:4]] == [2 * len(rows), *wdl], "game totals differ")
    require(list(map(int, summary[5].split())) == penta, "pair totals differ")
    # Each pair supplies one percentage of available points. Use the selfplay variance convention.
    mean = sum(map(sum, rows.values())) / (4 * len(rows))
    se = math.sqrt(sum((sum(r) / 4 - mean) ** 2 for r in rows.values())) / len(rows)
    return {
        "panel_sha256": hashlib.sha256(raw).hexdigest(),
        "pairs": len(rows),
        "wdl": wdl,
        "pentanomial": penta,
        "score": mean,
        "elo": elo(mean),
        "paired_95": [elo(mean - 1.96 * se), elo(mean + 1.96 * se)],
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("panel", type=pathlib.Path)
    parser.add_argument("log", type=pathlib.Path)
    args = parser.parse_args()
    print(json.dumps(check(args.panel.read_bytes(), args.log.read_text()), indent=2))
