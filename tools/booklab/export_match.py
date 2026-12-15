#!/usr/bin/env python3
"""Export one complete, ordered Regicide ACF156 match for the results board and win replays."""
import argparse
import csv
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys

from theory import NAMES, TOP, family, parse_pdn


def deck():
    src = Path(__file__).resolve().parents[1] / "match" / "openings.cpp"
    ballots = [(int(n), moves) for n, moves in re.findall(r"""\{(\d+), "([^"]+)", '[XM]',""", src.read_text())]
    if len(ballots) != 156 or len(set(ballots)) != 156:
        raise ValueError("cannot identify the 156 ACF ballots")
    return [b for b in ballots for _ in range(2)]


def replay_games(exe, games, records):
    data = "".join(f"{i}\t\t{' '.join(moves)}\n" for i, moves in enumerate(games, 1))
    result = subprocess.run([exe, "--match"], input=data, text=True, capture_output=True, check=True)
    ends = []
    for line in result.stdout.splitlines():
        event, *fields = line.split("\t")
        if event in ("A", "E"):
            raise ValueError(f"ambiguous or illegal move in game {fields[0]} at index {fields[1]}: {fields[2]}")
        if event == "Z":
            i = len(ends) + 1
            if len(fields) != 4 or i > len(games) or fields[:2] != [str(i), str(len(games[i - 1]))]:
                raise ValueError(f"incomplete replay at game {i}")
            reason = records[i - 1]["termination"]
            expected = "live" if reason.endswith(" claim") else reason
            if fields[3] != expected:
                raise ValueError(f"game {i}: {reason} contradicts replay ({fields[3]})")
            ends.append(fields[2])
    if len(ends) != len(games):
        raise ValueError("missing end positions")
    return ends


def beyond_limit(row):
    # Finding an immobile side costs an extra attempt unless the winning
    # move carried a win claim. The referee checks this before the draw rules.
    attempts = int(row["engine_plies"])
    if row["termination"] == "no legal moves" and not row["first_claim"].endswith(" win"):
        attempts += 1
    return attempts > 200


def checked_match(directory, replay):
    """Return the public result and the full histories needed for independent claim checks."""
    files = {f: (directory / f).read_bytes() for f in ("results.csv", "games.pdn")}
    records = list(csv.DictReader(io.StringIO(files["results.csv"].decode("utf-8-sig"))))
    text = files["games.pdn"].decode("utf-8-sig")
    pdn = list(parse_pdn(text))
    # A runner game has one Event tag and ends with an explicit movetext result.
    sections = re.split(r'(?m)^\[Event "', text)
    if sections[0].strip() or len(sections) != len(pdn) + 1:
        raise ValueError("missing or extra game header")
    ballots = deck()
    if len(records) != len(ballots) or len(pdn) != len(ballots):
        raise ValueError(f"expected {len(ballots)} games, got {len(records)} CSV rows and {len(pdn)} PDNs")
    engine, rival = records[0]["black"], records[0]["white"]
    opponent = family(rival)
    version = re.search(r"\b\d+\.\d+[a-z]?\b", rival)
    if not engine.lower().startswith("regicide ") or opponent not in TOP or not version:
        raise ValueError(f"unexpected or unversioned engines {engine} and {rival}")
    name = NAMES[opponent]
    wins, losses, decisive, games = [], [], [], []
    for i, (row, (tags, plies), (ballot, opening)) in enumerate(zip(records, pdn, ballots), 1):
        def check(ok, why):
            if not ok:
                raise ValueError(f"game {i}: {why}")

        pair, leg = (i + 1) // 2, (i - 1) % 2 + 1
        black, white = (engine, rival) if leg == 1 else (rival, engine)
        check(row["game"] == str(i) and row["pair"] == str(pair) and tags["Round"] == f"{pair}.{leg}",
              "out of order or wrong pair")
        check(row["black"] == tags["Black"] == black and row["white"] == tags["White"] == white,
              "changed engines or colours")
        check(tags["GameType"] == "21" and "FEN" not in tags and "SetUp" not in tags, "wrong starting position")
        check(tags["TimeControl"] == "0.5s/move (CheckerBoard match rules)", "unexpected clock")
        check(tags["Worker"] == "0" and tags["EngineGamesA"] == tags["EngineGamesB"] == str(i - 1),
              "multiple workers or engine restart")
        moves = [m for m, _ in plies]
        check(tags["Opening"] == row["opening"] + ": " + opening and moves[:3] == opening.split(),
              f"wrong opening, expected ACF #{ballot}")
        if row["opening"].startswith("ACF #"):
            check(row["opening"].split(maxsplit=2)[:2] == ["ACF", f"#{ballot}"], "wrong ballot number")
        check(len(moves) > 3 and len(moves) == int(row["engine_plies"]) + 3, "wrong move count")
        check(row["first_claim"] == tags["FirstClaim"], "inconsistent claim")
        games.append(moves)
        res, reason = row["result"], row["termination"]
        check(res == tags["Result"] and res in ("1-0", "0-1", "1/2-1/2"), "incorrect or unfinished result")
        check(sections[i].split()[-1] == res, "contradictory movetext result")
        side = "B" if len(moves) % 2 else "W"
        first = tags["FirstClaim"]
        kinds = ("win", "loss", "draw")
        claim = next((k for k in kinds if first == f"ply {len(moves)} {side} {k}"), None)
        check(first == "none" or claim, "claim before final ply")
        if reason in ("win claim", "loss claim", "draw claim"):
            check(reason == f"{claim} claim", "wrong final claim")
        mover = black if len(moves) % 2 else white
        for tag, player in (("ClaimsA", engine), ("ClaimsB", rival)):
            counts = " ".join(f"{k[0]}{int(mover == player and claim == k)}" for k in kinds)
            check(tags[tag] == counts, "inconsistent claim counts")
        if res == "1/2-1/2":
            check(reason in ("repetition", "no progress", "draw claim") and float(row["score_a"]) == .5,
                  "inconsistent draw")
            if reason == "draw claim":
                check(tags["Termination"] == f"draw claimed by {mover}", "draw claimant mismatch")
            elif reason == "repetition":
                check(tags["Termination"] == "threefold repetition", "wrong repetition tag")
            else:
                check(tags["Termination"] == "40-move rule (no capture or man move)", "wrong no-progress tag")
            continue
        winner = black if res == "1-0" else white
        won = winner == engine
        check(float(row["score_a"]) == int(won), "inconsistent winner")
        check(reason in ("win claim", "loss claim", "no legal moves"), f"non-playing result ({reason})")
        check((mover == winner) == (reason != "loss claim"), "termination contradicts result")
        if reason == "no legal moves":
            immobile = "white" if side == "B" else "black"
            check(tags["Termination"] == f"{immobile} has no legal moves", "wrong immobile side")
        else:
            verb = "win claimed" if reason == "win claim" else "loss conceded"
            check(tags["Termination"] == f"{verb} by {mover}", "claimant mismatch")
        (wins if won else losses).append(i)
        victor, loser = ("Regicide", name) if won else (name, "Regicide")
        caption = {"loss claim": f"{loser} resigned", "win claim": f"{victor} claimed the win",
                   "no legal moves": f"{loser} had no legal move"}[reason]
        decisive.append(dict(opponent=name, game=i, ballot=ballot, regicide="b" if leg == 1 else "w",
                             result=caption, moves=" ".join(moves)))

    ends = replay_games(replay, games, records)
    public = dict(engine=engine, opponent=dict(name=name, version=version[0], wins=wins, losses=losses),
                  games=len(games), draws=len(games) - len(decisive),
                  beyond200=[int(row["game"]) for row in records if beyond_limit(row)],
                  wins=[g for g in decisive if g["game"] in wins], losses=[g for g in decisive if g["game"] in losses],
                  endpoints={g["game"]: ends[g["game"] - 1] for g in decisive},
                  sha256={k: hashlib.sha256(v).hexdigest() for k, v in files.items()})
    return public, list(zip(records, games, ends))


def load(directory, replay):
    return checked_match(directory, replay)[0]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--replay", required=True, type=Path, help="path to booklab_replay")
    args = parser.parse_args()
    try:
        payload = load(args.directory, args.replay.resolve(strict=True))
    except (KeyError, ValueError, OSError, subprocess.CalledProcessError, csv.Error) as exc:
        sys.exit(f"cannot export {args.directory}: {exc}")
    print(json.dumps(payload, indent=2))
