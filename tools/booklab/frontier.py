"""Find low-cost changes to real book exits, without assuming an opponent will play a particular move."""

import argparse
from collections import defaultdict
import hashlib
from pathlib import Path
import re

from reply_screen import require, requests, rows, write
from theory import acf_name, family, parse_pdn


def anchors(args):
    roots = []
    legs = set()
    for i, file in enumerate(args.games):
        for number, (tags, plies) in enumerate(parse_pdn(file.read_text(encoding="utf-8-sig")), 1):
            moves = [m for m, _ in plies]
            ballot = acf_name(" ".join(moves[:3]))
            found = re.match(r"ACF #(\d+)\b", ballot)
            black = tags["Black"].lower().startswith("regicide ")
            opponent = tags["White" if black else "Black"]
            require(found and "FEN" not in tags and family(opponent) == args.opponent and
                    tags["Black" if black else "White"].lower().startswith("regicide "), f"wrong game {number}")
            key = (int(found[1]), "B" if black else "W")
            if (key, tuple(moves)) in legs:
                continue
            legs.add((key, tuple(moves)))
            group = f"{args.opponent[0]}{key[0]:03}{key[1]}-{i}-{number}"
            for ply in range(5 if black else 4, min(len(moves), args.plies) + 1, 2):
                line = moves[:ply-1]
                if sum(m.count("x") for m in line) > 13:
                    break
                roots.append((group + f"-{ply}", group, ply, moves[ply-1], " ".join(line)))
    require(roots, "no roots")
    args.out.mkdir(parents=True, exist_ok=False)
    write(args.out / "roots.tsv", [("id", "group", "ply", "actual", "prefix"), *roots])
    write(args.out / "list.in", ((tag, 1, "?", line) for tag, _, _, _, line in roots))
    print(len(legs), "different legs,", len(roots), "recorded decisions")


def expand(args):
    branches = defaultdict(list)
    for row in rows(args.legal):
        require(row["choice"] == "?", "need move lists")
        branches[row["id"]].append(row)
    roots = list(rows(args.anchors / "roots.tsv"))
    require(set(branches) == {r["id"] for r in roots}, "incomplete move lists")
    prior = defaultdict(list)
    candidates = []
    for root in roots:
        group = root["group"]
        choices = branches[root["id"]]
        options = {r["move"]: r for r in choices}
        ref = choices[0]
        require(len(choices) == len(options) == int(ref["legal"]) and root["actual"] in options, root["id"])
        require(all((r["fen"], r["book"]) == (ref["fen"], ref["book"]) for r in choices), "mixed root")
        earlier = prior[group]
        # Reject routes that need Regicide to reproduce an earlier discretionary
        # non-book choice. A single book edit must suffice to reach the offer.
        if not earlier and len(choices) > 1 and ref["reversible"] == "0":
            for m, r in sorted(options.items()):
                if m in (root["actual"], r["book"]) or int(r["avoided"]):
                    continue
                target = r["target"]
                if target[0] == r["fen"][0] or int(r["target_legal"]) < 2 or target.count(",") + 2 < 11:
                    continue
                suffix = [m] + r["extra"].split()
                line = root["prefix"] + " " + " ".join(suffix)
                tag = root["id"] + "-" + m
                candidates.append((tag, group[:5], int(root["ply"]), r["fen"], m, r["book"], target, line))
        if len(options) > 1 and (ref["book"] != root["actual"] or ref["reversible"] != "0"):
            earlier.append(root["id"])
    # Never make two copies of the same target count as independent opportunities.
    candidates.sort(key=lambda r: (len(r[-1].split()), r[0]))
    unique = {}
    for row in candidates:
        unique.setdefault(row[6], row)
    args.out.mkdir(parents=True, exist_ok=False)
    write(args.out / "routes.tsv", [("id", "leg", "ply", "fen", "move", "book", "target", "prefix"), *candidates])
    write(args.out / "choices.txt", ((r[0], r[-1]) for r in unique.values()))
    write(args.out / "short.in", ((r[0], args.nodes, "-", r[-1]) for r in unique.values()))
    print(len(candidates), "legal alternatives,", len(unique), "distinct targets")


def select(args):
    """Combine apparent opportunities with late defensive switches, spreading probes across ballots."""
    games = requests(args.expanded / "choices.txt")
    routes = {r["id"]: r for r in rows(args.expanded / "routes.tsv")}
    checked = {r["id"]: r for r in rows(args.ranked)}
    offers = defaultdict(list)
    visited = set()
    for r in rows(args.deep):
        k = r["id"]
        require(k in games and k not in visited and r["fen"] == routes[k]["target"], f"wrong root {k}")
        visited.add(k)
        score = int(r["score"])
        if score > args.max_cost:
            continue
        last = int(checked[k]["last_nodes"]) if k in checked else 0
        cost = int(checked[k]["estimated_cost"]) if k in checked else 0
        # A negative score for the responding player favours us. Break ties
        # reproducibly, without relying on worker or filesystem iteration order.
        rank = (score > -40, not cost, -last, -cost, score, hashlib.sha256(r["fen"].encode()).hexdigest())
        offers[routes[k]["leg"]].append((rank, k))
    ordered = sorted((j, rank, k) for group in offers.values() for j, (rank, k) in enumerate(sorted(group)))
    keep = ordered[:args.limit]
    require(keep and args.limit > 0, "no usable choices")
    write(args.out, ((k, " ".join(games[k])) for _, _, k in keep))
    print(len(keep), "probes across", len({routes[k]["leg"] for _, _, k in keep}), "ballot-colour combinations")


def confirm(args):
    """Deep-check the *original* Regicide offer, even after several forced recaptures."""
    live = requests(args.live)
    routes = {r["id"]: r for r in rows(args.routes)}
    scores = {r["id"]: r for r in rows(args.post)}
    require(scores.keys() == live.keys(), "missing replies")
    checks = []
    for k, moves in live.items():
        route = routes[k]
        require(moves[:-1] == route["prefix"].split() and scores[k]["choice"] == "-", "route mismatch")
        if int(scores[k]["score"]) < args.minimum:
            continue
        origin = moves[:int(route["ply"])-1]
        for name, line, restriction in (("after", moves, "-"), ("before", moves[:-1], "-"),
                                        ("played", moves[:-1], moves[-1]), ("free", origin, "-"),
                                        ("our", origin, route["move"])):
            checks.append((k + "." + name, args.nodes, restriction, " ".join(line)))
        if route["book"] != "-":
            checks.append((k + ".old", args.nodes, route["book"], " ".join(origin)))
    write(args.out, checks)
    print(len(checks), "confirmation searches")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(required=True)
    for func, names in ((anchors, ""), (expand, "anchors legal"), (select, "expanded deep ranked"),
                        (confirm, "routes live post")):
        p = actions.add_parser(func.__name__)
        for name in names.split():
            p.add_argument(name, type=Path)
        p.add_argument("out", type=Path)
        if func == anchors:
            p.add_argument("opponent", choices=("cake", "kingsrow"))
            p.add_argument("games", type=Path, nargs="+")
            p.add_argument("--plies", type=int, default=28)
        if func == expand:
            p.add_argument("--nodes", type=int, default=50000)
        if func == select:
            p.add_argument("--limit", type=int, default=1200)
            p.add_argument("--max-cost", type=int, default=10)
        if func == confirm:
            p.add_argument("--nodes", type=int, default=10000000)
            p.add_argument("--minimum", type=int, default=35)
        p.set_defaults(func=func)
    args = parser.parse_args()
    args.func(args)
