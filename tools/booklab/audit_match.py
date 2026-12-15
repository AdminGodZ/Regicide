#!/usr/bin/env python3
"""Check claimed results against the complete played histories of an ordered ACF156 match."""
import argparse
from collections import Counter
import csv
import gzip
import json
from pathlib import Path
import shutil
import subprocess
import sys

from export_match import checked_match


def goals(result):
    # The colour is the actual winner, including on a resignation and in Regicide losses.
    if result == "1/2-1/2":
        return [("B", True), ("W", True)]
    return [({"1-0": "B", "0-1": "W"}[result], False)]


def certify(args, stem, fen, moves, side, hold):
    db = args.db
    flags = (["--hold"] if hold else []) + (["--to-six"] if args.to_six else [])
    visits = args.hold_visits if hold else args.win_visits
    proof = args.out / f"{stem}-{side}.tsv"
    with proof.open("xb") as output:
        run = subprocess.run([args.bin / "booklab_prove", db, side, fen, str(args.quiet), str(visits),
                              str(args.cache_bits), *flags], stdout=output, stderr=subprocess.PIPE, text=True)
    info = dict(side=side, goal="hold" if hold else "win", search=run.stderr.strip())
    if run.returncode == 1 and "unresolved " in run.stderr and proof.stat().st_size == 0:
        proof.unlink()
        return dict(info, status="unresolved")
    run.check_returncode()
    check = subprocess.run([args.bin / "booklab_verify", db, side, "startpos", proof, moves, *flags],
                           capture_output=True, text=True)
    if check.returncode not in (0, 1):
        check.check_returncode()
    archive = proof.with_suffix(".tsv.gz")
    with proof.open("rb") as src, gzip.open(archive, "xb", compresslevel=1) as dst:
        shutil.copyfileobj(src, dst)
    proof.unlink()
    return dict(info, status="verified" if check.returncode == 0 else "rejected", proof=archive.name,
                verifier=(check.stdout + check.stderr).strip())


def audit(args):
    match, games = checked_match(args.directory, args.bin / "booklab_replay")
    if args.game and not set(args.game) <= set(range(1, len(games) + 1)):
        raise ValueError("a requested game is outside this deck")
    args.out.mkdir(parents=True, exist_ok=False)
    (args.out / "match.json").write_text(json.dumps(match, indent=2) + "\n")
    plan = dict(scope=args.game or ("decisive" if args.decisive else "all"), to_six=args.to_six, quiet=args.quiet,
                win_visits=args.win_visits, hold_visits=args.hold_visits, cache_bits=args.cache_bits,
                source=match["sha256"])
    (args.out / "plan.json").write_text(json.dumps(plan, indent=2) + "\n")
    totals = Counter()
    with (args.out / "checks.jsonl").open("x") as log:
        for row, history, fen in games:
            game, reason = int(row["game"]), row["termination"]
            if args.game and game not in args.game:
                continue
            if args.decisive and row["result"] == "1/2-1/2":
                continue
            item = dict(game=game, result=row["result"], termination=reason, fen=fen, status="rule")
            # The replay has already established repetitions, the 40-move rule and immobilisations.
            if reason.endswith(" claim"):
                stem = f"{game:03d}"
                moves = args.out / f"{stem}.txt"
                moves.write_text(" ".join(history) + "\n")
                checks = [certify(args, stem, fen, moves, side, hold) for side, hold in goals(row["result"])]
                item.update(checks=checks, status="verified")
                for failure in ("unresolved", "rejected"):
                    if any(c["status"] == failure for c in checks):
                        item["status"] = failure
            totals[item["status"]] += 1
            print(json.dumps(item), file=log, flush=True)
            print(game, reason, item["status"], flush=True)
    summary = dict(plan, games=sum(totals.values()), counts=totals)
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary))
    return int(bool(totals["unresolved"] or totals["rejected"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--bin", type=Path, required=True, help="directory containing the three booklab binaries")
    parser.add_argument("--db", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True, help="new directory for proofs, histories and reports")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--game", type=int, action="append", help="check only this game number, repeatable")
    group.add_argument("--decisive", action="store_true", help="check all wins and losses")
    parser.add_argument("--to-six", action="store_true")
    parser.add_argument("--quiet", type=int, default=40)
    parser.add_argument("--win-visits", type=int, default=100_000_000)
    parser.add_argument("--hold-visits", type=int, default=1_000_000)
    parser.add_argument("--cache-bits", type=int, default=21)
    args = parser.parse_args()
    if not (0 <= args.cache_bits <= 26 and 0 <= args.quiet <= 78 and min(args.win_visits, args.hold_visits) > 0):
        parser.error("invalid cache, quiet depth or visit budget")
    try:
        args.bin = args.bin.resolve(strict=True)
        sys.exit(audit(args))
    except (KeyError, ValueError, OSError, subprocess.CalledProcessError, csv.Error) as exc:
        print(f"audit failed: {exc}", file=sys.stderr)
        sys.exit(2)
