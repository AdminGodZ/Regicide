"""Audit a complete selfplay --log-pairs run on the frozen, scored FEN panel."""

import argparse
import collections
import hashlib
import json
import math
import pathlib

PANEL_SHA256 = "68a7ec388af7ddfbab4057996231c22a0a9eaba76249547d8bb3af42f9d7f007"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def schedule(raw):
    require(hashlib.sha256(raw).hexdigest() == PANEL_SHA256, "wrong frozen panel")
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
    return -400 * math.log10(1 / s - 1)


def check(raw, log):
    boards = schedule(raw)
    rows = {}
    games = collections.Counter()
    pairs = collections.Counter()
    half_points = {"0.0": 0, "0.5": 1, "1.0": 2}
    lines = iter(log.splitlines())
    require(next(lines, "") == 'openings 1600, pairs 1600, A="" B=""', "unexpected match header")
    for done in range(1, len(boards) + 1):
        row = next(lines, "").split()
        require(len(row) == 5 and row[0] == "PAIR" and row[1].isdecimal(), f"invalid pair row {done}")
        _, index, fen, black, white = row
        i = int(index)
        require(0 <= i < len(boards) and i not in rows, f"bad or duplicate pair {i}")
        require(boards[i] == fen, f"wrong board for pair {i}")
        require(black in half_points and white in half_points, f"bad score for pair {i}")
        rows[i] = half_points[black], half_points[white]
        games.update(rows[i])
        pairs[sum(rows[i])] += 1
        if done % 20:
            continue
        wdl = [games[2], games[1], games[0]]
        penta = [pairs[k] for k in range(5)]
        prefix = "final " if done == len(boards) else ""
        # Recreate even the rounded, displayed values. Use the same population
        # variance of the opening pairs as the selfplay executable.
        w, d, l = wdl
        mean = (w + d / 2) / (2 * done)
        variance = sum(count * (k / 4 - mean) ** 2 for k, count in enumerate(penta)) / done
        se = math.sqrt(variance / done)
        low, high = elo(mean - 1.96 * se), elo(mean + 1.96 * se)
        expected = (f"{prefix}games {2 * done}  A: +{w} ={d} -{l}  score {mean:.4f}  "
                    f"draws {100 * d / (2 * done):.1f}%  elo {elo(mean):+.1f} [{low:+.1f}, {high:+.1f}]  "
                    f"penta [{' '.join(map(str, penta))}]")
        require(next(lines, "").strip() == expected, f"wrong checkpoint at pair {done}, expected {expected}")
    require(next(lines, None) is None, "trailing output")
    return {
        "panel_sha256": hashlib.sha256(raw).hexdigest(),
        "pairs": len(rows),
        "wdl": wdl,
        "pentanomial": penta,
        "score": mean,
        "elo": elo(mean),
        "paired_95": [low, high],
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("panel", type=pathlib.Path)
    parser.add_argument("log", type=pathlib.Path)
    args = parser.parse_args()
    print(json.dumps(check(args.panel.read_bytes(), args.log.read_text()), indent=2))
