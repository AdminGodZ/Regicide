"""Freeze matched starting boards and private, FEN-only inputs for the match runner."""
import argparse
import hashlib
import itertools
import json
from pathlib import Path
import re
import sys
from typing import NamedTuple


BANDS = ((25, 44), (45, 59), (60, 79), (80, 99))
CELLS = tuple(itertools.product(range(len(BANDS)), "BW", "BW"))
OPPONENTS = ("cake", "kingsrow", "guinn", "tal")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def lines(rows):
    return "".join(row + "\n" for row in rows).encode("ascii")


def board_class(fen):
    """Normalize the turn to Black, exchanging sides and rotating the board if needed."""
    turn, white, black = fen.split(":")
    require(turn in ("B", "W"), "invalid turn")
    occupied = set()

    def pieces(field, colour):
        require(field.startswith(colour), "invalid piece colour")
        group = []
        last = 0
        for item in field[1:].split(","):
            require(re.fullmatch(r"K?[1-9][0-9]?", item), f"invalid piece {item}")
            king = item.startswith("K")
            sq = int(item[1:] if king else item)
            require(last < sq <= 32 and sq not in occupied, f"noncanonical or overlapping squares in {fen}")
            require(king or (sq > 4 if colour == "W" else sq <= 28), "uncrowned man on the last row")
            occupied.add(sq)
            last = sq
            group.append((sq if turn == "B" else 33 - sq, king))
        require(len(group) <= 12, "too many pieces")
        return tuple(sorted(group))

    w, b = pieces(white, "W"), pieces(black, "B")
    require(len(occupied) >= 11, "start too close to the tables")
    return (b, w) if turn == "B" else (w, b)


class Start(NamedTuple):
    index: int
    fen: str
    score: int
    moves: str

    @property
    def cell(self):
        band = next((i for i, (a, b) in enumerate(BANDS) if a <= abs(self.score) <= b), None)
        require(band is not None, f"out of range judge score {self.score}")
        turn = self.fen[0]
        return band, turn, turn if self.score > 0 else ("W" if turn == "B" else "B")

    def line(self):
        return "\t".join(map(str, self))


def parse(text):
    result = []
    indices, classes = set(), set()
    for n, line in enumerate(text.splitlines(), 1):
        index, fen, score, moves = line.split("\t")
        start = Start(int(index), fen, int(score), moves)
        key = board_class(fen)
        require(start.index >= 0 and start.index not in indices, f"bad or duplicate index on line {n}")
        require(key not in classes, f"duplicate or reflected board on line {n}")
        require(14 <= len(moves.split()) <= 31 and re.fullmatch(r"[0-9x -]+", moves), f"bad witness on line {n}")
        require(start.line() == line and start.cell in CELLS, f"noncanonical row {n}")
        indices.add(start.index)
        classes.add(key)
        result.append(start)
    return result


def blocks(starts, count):
    by_cell = {cell: [] for cell in CELLS}
    for start in sorted(starts, key=lambda s: s.index):
        by_cell[start.cell].append(start)
    short = {cell: len(rows) for cell, rows in by_cell.items() if len(rows) < count}
    require(not short, f"need {count} starts per cell, insufficient counts {short}")
    # The same input rows give the same blocks regardless of generator thread order.
    for i in range(count):
        rows = [by_cell[cell][i] for cell in CELLS]
        yield sorted(rows, key=lambda s: digest(s.fen.encode("ascii")))


def plan(index):
    # Four orders balance each slot and each ordered pair of adjacent opponents.
    # Rotate once more every four blocks to vary the order on a fixed CPU lane.
    shift = (index + index // 4) % 4
    order = [OPPONENTS[(shift + i) % 4] for i in (0, 1, 3, 2)]
    return "B" if index % 2 == 0 else "W", order


def freeze(eligible, out, primary, reserve):
    require(primary > 0 and reserve > 0, "both sets need at least one block")
    raw = eligible.read_bytes()
    grouped = list(blocks(parse(raw.decode("ascii")), primary + reserve))
    out.mkdir(parents=True, exist_ok=False)
    meta = {"eligible_sha256": digest(raw), "bands": BANDS, "boards_per_block": len(CELLS)}
    for name, selected in (("primary", grouped[:primary]), ("reserve", grouped[primary:])):
        directory = out / name
        directory.mkdir()
        manifest = lines(row.line() for block in selected for row in block)
        (directory / "positions.tsv").write_bytes(manifest)
        fens = lines(row.fen for block in selected for row in block)
        (directory / "all.fen").write_bytes(fens)
        schedule = ["block\tregicide_first\topponents\tfen_sha256"]
        for i, block in enumerate(selected):
            first, order = plan(i)
            data = lines(s.fen for s in block)
            (directory / f"{i+1:03}.txt").write_bytes(data)
            schedule.append(f"{i+1:03}\t{first}\t{','.join(order)}\t{digest(data)}")
        jobs = lines(schedule)
        (directory / "schedule.tsv").write_bytes(jobs)
        meta[name] = dict(blocks=len(selected), positions_sha256=digest(manifest), schedule_sha256=digest(jobs),
                          fens_sha256=digest(fens))
    (out / "manifest.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="ascii")
    return meta


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("eligible", type=Path)
    parser.add_argument("out", type=Path, help="new directory")
    parser.add_argument("--primary", type=int, default=100, help="blocks of 16 starts")
    parser.add_argument("--reserve", type=int, default=100)
    args = parser.parse_args()
    try:
        print(json.dumps(freeze(args.eligible, args.out, args.primary, args.reserve), indent=2))
    except (OSError, ValueError) as exc:
        sys.exit(f"cannot freeze panel: {exc}")
