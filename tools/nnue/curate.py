"""Select complete, distinct marked games and exclude all records matching a held-out start."""

import argparse
from collections import Counter
import hashlib
from pathlib import Path
import re
import struct


RECORD = struct.Struct("<IIIhBb")  # src/datafile.hpp
START = 0x40
PROVEN = 0x80
REVERSE = bytes(int(f"{i:08b}"[::-1], 2) for i in range(256))


def reverse(mask):
    return int.from_bytes(mask.to_bytes(4, "little").translate(REVERSE), "big")


def key(black, white, kings, turn):
    if not black or not white or black & white or kings & ~(black | white):
        raise ValueError("empty side, overlapping boards or unoccupied king square")
    if black.bit_count() > 12 or white.bit_count() > 12 or black & ~kings & 15 or white & ~kings & 0xf0000000:
        raise ValueError("excess pieces or uncrowned man on the last row")
    if turn:
        return reverse(white), reverse(black), reverse(kings)
    return black, white, kings


def fen_key(fen):
    turn, white, black = fen.split(":")
    if turn not in ("B", "W") or not white.startswith("W") or not black.startswith("B"):
        raise ValueError(f"invalid FEN {fen}")
    masks = [0, 0, 0]
    for side, group in enumerate((black, white)):
        for item in group[1:].split(","):
            match = re.fullmatch(r"(K?)([1-9][0-9]?)(?:-([1-9][0-9]?))?", item)
            if not match:
                raise ValueError(f"invalid piece {item}")
            first = int(match[2])
            last = int(match[3] or first)
            if not first <= last <= 32:
                raise ValueError(f"invalid range {item}")
            for square in range(first, last + 1):
                bit = 1 << ((square - 1) ^ 28)
                if bit & masks[side]:
                    raise ValueError(f"repeated piece {item}")
                masks[side] |= bit
                if match[1]:
                    masks[2] |= bit
    return key(*masks, turn == "W")


def protected_boards(panels):
    protected = set()
    for path in panels:
        count = 0
        for line in path.read_text(encoding="ascii").splitlines():
            fields = line.partition("#")[0].split()
            if fields:
                # Plain FENs, scored FENs and the indexed positions.tsv of the paired benchmark.
                protected.add(fen_key(fields[1] if fields[0].isdigit() and len(fields) > 1 else fields[0]))
                count += 1
        if not count:
            raise ValueError(f"empty exclusion list {path}")
    return protected


def games(data):
    if len(data) % RECORD.size or not data:
        raise ValueError("empty input or partial record")
    start = result = None
    boards = []
    for i, (black, white, kings, score, flags, outcome) in enumerate(RECORD.iter_unpack(data)):
        if flags & START:
            if boards:
                yield boards, data[start:i * RECORD.size]
            start, result, boards = i * RECORD.size, outcome, []
        if result is None or outcome not in (-1, 0, 1) or result != outcome:
            raise ValueError(f"missing game marker or inconsistent result at {i}")
        if flags & ~(PROVEN | START | 1) or (flags & PROVEN and abs(score) != 3000):
            raise ValueError(f"unexpected flags or proven score at {i}")
        boards.append(key(black, white, kings, flags & 1))
    yield boards, data[start:]


def curate(inputs, protected, out):
    # The data generator writes each game together but workers finish out of order.
    # Selecting and ordering by digest makes the final split independent of the worker count.
    counts = Counter()
    selected = {}
    for path in inputs:
        for boards, game in games(path.read_bytes()):
            counts["input_games"] += 1
            if not protected.isdisjoint(boards):
                counts["excluded_games"] += 1
                continue
            candidate = hashlib.sha256(game).digest(), game
            first = boards[0]
            if first in selected:
                counts["repeated_starts"] += 1
                candidate = min(candidate, selected[first])
            selected[first] = candidate
    if not selected:
        raise ValueError("no eligible games")
    digest = hashlib.sha256()
    with out.open("xb") as output:
        for _, game in sorted(selected.values()):
            counts["records"] += len(game) // RECORD.size
            output.write(game)
            digest.update(game)
    counts["games"] = len(selected)
    return dict(counts, sha256=digest.hexdigest())


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("input", nargs="+", type=Path)
    p.add_argument("--exclude", action="append", required=True, type=Path, help="one held-out FEN per line")
    p.add_argument("--out", type=Path, required=True, help="new training file")
    args = p.parse_args()
    print(curate(args.input, protected_boards(args.exclude), args.out))
