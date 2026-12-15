"""Score complete matched blocks, using the original starting board as the observation unit."""
import argparse
from collections import Counter
import csv
import io
import json
import math
from pathlib import Path
import re
import statistics
import subprocess
import sys

from freeze import BANDS, CELLS, OPPONENTS, digest, lines, parse, plan, require

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "booklab"))
from theory import family, parse_pdn  # noqa: E402


def verify_panel(directory, expected):
    raw = (directory / "positions.tsv").read_bytes()
    require(digest(raw) == expected, "wrong frozen positions hash")
    starts = parse(raw.decode("ascii"))
    size = len(CELLS)
    require(starts and len(starts) % size == 0, "incomplete panel")
    require((directory / "all.fen").read_bytes() == lines(s.fen for s in starts), "changed combined FEN list")
    groups = {}
    schedule = ["block\tregicide_first\topponents\tfen_sha256"]
    for i in range(len(starts) // size):
        subset = starts[i * size:(i + 1) * size]
        require({s.cell for s in subset} == set(CELLS), f"unbalanced block {i+1}")
        first, order = plan(i)
        data = lines(s.fen for s in subset)
        require((directory / f"{i+1:03}.txt").read_bytes() == data, f"changed match input {i+1}")
        schedule.append(f"{i+1:03}\t{first}\t{','.join(order)}\t{digest(data)}")
        groups[i+1] = subset
    require((directory / "schedule.tsv").read_bytes() == lines(schedule), "changed match order")
    return groups


def replayed(exe, db, games):
    data = "".join(f"{i}\t{fen}\t{' '.join(moves)}\n" for i, (fen, moves, _) in enumerate(games))
    replay = subprocess.run([exe, "--match", "--adjudicate-egdb", db], input=data, text=True, capture_output=True)
    require(replay.returncode == 0, f"replay failed: {replay.stderr}")
    events = replay.stdout.splitlines()
    require(len(events) == len(games), "illegal, ambiguous or incomplete replay")
    for i, (line, (_, moves, ending)) in enumerate(zip(events, games)):
        fields = line.split("\t")
        require(len(fields) == 5 and fields[:3] == ["Z", str(i), str(len(moves))] and fields[-1] == ending,
                f"game {i+1}: expected {ending}, got {line}")


def score_block(directory, number, starts, rival, replay, db):
    raw = {f: (directory / f).read_bytes() for f in ("results.csv", "games.pdn")}
    records = list(csv.DictReader(io.StringIO(raw["results.csv"].decode("utf-8-sig"))))
    text = raw["games.pdn"].decode("utf-8-sig")
    pdns = list(parse_pdn(text))
    chunks = re.split(r'(?m)^\[Event "', text)
    require(len(records) == len(pdns) == 2 * len(starts) == len(chunks) - 1 and not chunks[0].strip(),
            f"expected {2*len(starts)} games in block {number}")
    reg_a = plan(number - 1)[0] == "B"
    reg, other = records[0]["black"], records[0]["white"]
    if not reg_a:
        reg, other = other, reg
    require(reg.lower().startswith("regicide ") and family(other) == rival, f"wrong engines: {reg} vs {other}")
    pairs, endings, games = [], Counter(), []
    for i, (row, (tags, plies)) in enumerate(zip(records, pdns)):
        start = starts[i // 2]
        black = reg_a == (i % 2 == 0)
        side = "B" if black else "W"
        names = (reg, other) if black else (other, reg)
        game = f"block {number} game {i+1}"
        require((row["black"], row["white"]) == (tags["Black"], tags["White"]) == names, f"{game}: colours")
        require(row["game"] == str(i+1) and row["pair"] == str(i//2+1) and
                tags["Round"] == f"{i//2+1}.{i%2+1}", f"{game}: wrong order")
        require(tags["Worker"] == "0" and tags["EngineGamesA"] == tags["EngineGamesB"] == str(i),
                f"{game}: wrong worker or restart")
        require(tags["GameType"] == "21" and tags["SetUp"] == "1" and tags["FEN"] == start.fen and
                tags["Opening"] == row["opening"], f"{game}: wrong start")
        require(tags["TimeControl"] == "0.5s/move (CheckerBoard match rules)" and
                tags["Adjudication"] == "WLD8 draws, fresh MTC6 wins", f"{game}: clock or table profile")
        moves = [m for m, _ in plies]
        require(moves and len(moves) == int(row["engine_plies"]), f"{game}: ply count")
        require(row["first_claim"] == tags["FirstClaim"], f"{game}: claim mismatch")
        result, reason = row["result"], row["termination"]
        require(result in {"1-0", "0-1", "1/2-1/2"} and result == tags["Result"] == chunks[i+1].split()[-1],
                f"{game}: incorrect or unfinished result")
        stm_black = (start.fen[0] == "B") == (len(moves) % 2 == 0)
        if reason == "no legal moves":
            require(result == ("0-1" if stm_black else "1-0"), f"{game}: wrong winner")
            terminal = ("black" if stm_black else "white") + " has no legal moves"
        elif reason == "egdb":
            terminal = "endgame database adjudication"
        else:
            require(reason in ("repetition", "no progress") and result == "1/2-1/2", f"{game}: {reason}")
            terminal = "threefold repetition" if reason == "repetition" else "40-move rule (no capture or man move)"
        require(tags["Termination"] == terminal, f"{game}: termination mismatch")
        games.append((start.fen, moves, "egdb " + result if reason == "egdb" else reason))
        endings[reason] += 1
        points = .5 if result == "1/2-1/2" else int(black == (result == "1-0"))
        require(float(row["score_a"]) == (points if reg_a else 1 - points), f"{game}: incorrect points")
        if i % 2 == 0:
            band, turn, favoured = start.cell
            pairs.append(dict(block=number, pair=i//2+1, index=start.index, fen=start.fen, judge=start.score,
                              band=band, turn=turn, favoured=favoured))
        pairs[-1][side] = points
    replayed(replay, db, games)
    return (reg, other), pairs, endings, {k: digest(v) for k, v in raw.items()}


def interval(values):
    # A sample with no variation does not justify a zero-width confidence interval.
    if len(set(values)) < 2:
        return None
    mean = statistics.mean(values)
    margin = 1.96 * statistics.stdev(values) / math.sqrt(len(values))
    return [max(0, mean - margin), min(1, mean + margin)]


def rating(score):
    return 400 * math.log10(score / (1 - score)) if 0 < score < 1 else None


def stats(pairs):
    scores, penta = [], [0] * 5
    groups = {}
    split = 0
    for p in pairs:
        b, w = p["B"], p["W"]
        split += abs(b - w) == 1
        penta[int((b + w) * 2)] += 1
        scores.append((b + w) / 2)
        groups.setdefault(p["block"], []).append(scores[-1])
    def wdl(values):
        counts = Counter(values)
        return [counts[1], counts[.5], counts[0]]
    paired = interval(scores)
    score = statistics.mean(scores)
    return dict(pairs=len(scores), wdl=wdl(x[k] for x in pairs for k in "BW"), score=score,
                penta=penta, pairs_ahead=sum(penta[3:]), pairs_behind=sum(penta[:2]),
                split_wins=split, double_draws=penta[2] - split, paired_95=paired,
                block_95=interval([statistics.mean(g) for g in groups.values()]), elo=rating(score),
                paired_elo_95=[rating(p) for p in paired] if paired else None,
                black=wdl(x["B"] for x in pairs), white=wdl(x["W"] for x in pairs),
                favoured=wdl(x[x["favoured"]] for x in pairs),
                defending=wdl(x["W" if x["favoured"] == "B" else "B"] for x in pairs))


def score(args):
    blocks = verify_panel(args.panel, args.sha256)
    selected = args.block or list(blocks)
    require(len(selected) == len(set(selected)) and set(selected) <= blocks.keys(), "unknown or duplicate block")
    pairs, ends, files, names = [], Counter(), {}, None
    for n in sorted(selected):
        label = f"{n:03}"
        engines, rows, reasons, files[label] = score_block(args.directory / label, n, blocks[n], args.rival,
                                                          args.replay, args.db)
        require(names is None or engines == names, "engine identities changed between blocks")
        names = engines
        pairs.extend(rows)
        ends.update(reasons)
    summary = dict(engines=names, positions_sha256=args.sha256, complete=len(selected) == len(blocks),
                   blocks=sorted(selected), terminations=ends, total=stats(pairs),
                   bands={f"{a}-{b}": stats([p for p in pairs if p["band"] == i]) for i, (a, b) in enumerate(BANDS)})
    args.out.mkdir(parents=True, exist_ok=False)
    with (args.out / "pairs.csv").open("w", newline="", encoding="ascii") as output:
        writer = csv.DictWriter(output, fieldnames=list(pairs[0]))
        writer.writeheader()
        writer.writerows(pairs)
    for name, obj in (("sources.json", files), ("summary.json", summary)):
        (args.out / name).write_text(json.dumps(obj, indent=2, allow_nan=False) + "\n", encoding="ascii")
    print(json.dumps(summary["total"], allow_nan=False))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("panel", type=Path, help="frozen primary or reserve directory")
    parser.add_argument("sha256", help="previously recorded SHA-256 of positions.tsv")
    parser.add_argument("rival", choices=OPPONENTS)
    parser.add_argument("directory", type=Path, help="one rival's results, one subdirectory per block")
    parser.add_argument("--replay", required=True, type=Path)
    parser.add_argument("--db", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--block", type=int, action="append", help="only a complete block, repeatable")
    try:
        score(parser.parse_args())
    except (OSError, ValueError, IndexError, KeyError, csv.Error) as exc:
        sys.exit(f"cannot score match: {exc}")
