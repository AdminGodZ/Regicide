"""Use only actually reached opening replies. All scores below refer to completed searches."""
import argparse
from collections import Counter, defaultdict
import csv
from pathlib import Path


def require(test, message):
    if not test:
        raise ValueError(message)


def requests(path):
    data = {}
    for line in path.read_text(encoding="ascii").splitlines():
        fields = line.split()
        require(len(fields) >= 4 and fields[0] not in data, "bad request " + line)
        data[fields[0]] = fields[1:]
    require(data, "no requests")
    return data


def rows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        yield from csv.DictReader(stream, delimiter="\t")


def write(path, lines):
    with path.open("x", encoding="ascii", newline="\n") as out:
        for values in lines:
            print(*values, sep="\t", file=out)


def reached(args):
    """Check each preceding move by the engine. Keep deviations and early claims in the ledger."""
    originals = requests(args.requests)
    histories = defaultdict(list)
    for row in rows(args.replies):
        require(row["id"] in originals, "unexpected id")
        histories[row["id"]].append(row)
    output, ledger, skipped = [], [], Counter()
    for tag, prefix in originals.items():
        n = len(prefix)
        actions = histories[tag]
        expected = list(range(4 if n % 2 else 5, n + 2, 2))
        require(actions and len(actions) <= len(expected), "missing or extra action for " + tag)
        bank = 0
        for i, row in enumerate(actions):
            ply = int(row["ply"])
            require(expected[i] == ply, f"{tag}: wrong turn")
            bank += .5
            require(abs(float(row["bank"]) - bank) < (i + 2) * 1e-6, f"{tag}: incorrect clock")
            bank -= float(row["charged"])
            last = i + 1 == len(actions)
            require((row["status"] != "prefix") == last, f"{tag}: wrong end")
            if last and row["status"] == "reply":
                require(ply == n + 1 and row["expected"] == "-", f"{tag}: wrong target")
            else:
                require(ply <= n and row["expected"] == prefix[ply-1], f"{tag}: wrong expected move")
                if not last:
                    require(row["move"] == row["expected"] and row["claim"] == "unknown", f"{tag}: deviation")
        last = actions[-1]
        result = last["status"]
        if last["claim"] != "unknown":
            result = "claim"
        if result == "reply" and last["after"].count(",") + 2 <= 8:
            result = "table"
        ledger.append((tag, result, last["ply"], last["fen"], last["move"], last["after"]))
        if result == "reply":
            output.append((tag, " ".join(prefix + [last["move"]])))
        else:
            skipped[result] += 1
    args.out.mkdir(parents=True, exist_ok=False)
    write(args.out / "ledger.tsv", [("id", "status", "ply", "fen", "move", "after"), *ledger])
    write(args.out / "reached.txt", output)
    write(args.out / "post.in", ((key, args.nodes, "-", line) for key, line in output))
    write(args.out / "next.in", ((key, 1, "?", line) for key, line in output))
    print(len(output), "reached, skipped", dict(skipped))


def checks(args):
    """Check a high score from both sides of the opponent's decision and at the previous move."""
    games = requests(args.games)
    found = {}
    for r in rows(args.scores):
        tag = r["id"]
        require(tag in games and tag not in found and r["choice"] == "-", "wrong score set")
        found[tag] = int(r["score"])
    require(games.keys() == found.keys(), "missing scores")
    output = []
    for tag in sorted(found, key=lambda k: (-found[k], k)):
        p = games[tag]
        if found[tag] < args.minimum or len(p) < 5:
            continue
        for suffix, line, choice in (("after", p, "-"), ("before", p[:-1], "-"),
                                     ("played", p[:-1], p[-1]), ("our", p[:-2], p[-2]), ("free", p[:-2], "-")):
            output.append((f"{tag}.{suffix}", args.nodes, choice, " ".join(line)))
    write(args.out, output)
    print(len(output) // 5, "leads for deeper checks")


def branches(args):
    """Offer a second real decision to the opponent after its actual first response."""
    games = requests(args.games)
    counts, lines, seen = Counter(), [], set()
    legal_counts = {}
    for r in sorted(rows(args.legal), key=lambda item: (item["id"], item["move"])):
        tag = r["id"]
        require(r["choice"] == "?" and tag in games, "bad move list")
        counts[tag] += 1
        legal_counts[tag] = int(r["legal"])
        if int(r["replies"]) < 2 or r["avoided"] == "1" or r["after"].count(",") + 2 < 11:
            continue
        if len(games[tag]) > 33 or r["after"] in seen:
            continue
        seen.add(r["after"])
        lines.append((f"{tag}.{len(lines)}", " ".join(games[tag] + [r["move"]])))
    require(counts.keys() == games.keys() and counts == legal_counts, "missing positions or legal alternatives")
    args.out.mkdir(parents=True, exist_ok=False)
    write(args.out / "choices.txt", lines)
    write(args.out / "short.in", ((tag, args.nodes, "-", line) for tag, line in lines))
    print(len(lines), "distinct replies to examine")


def deepen(args):
    games = requests(args.choices)
    found = set()
    lines = []
    for r in rows(args.scores):
        tag = r["id"]
        require(tag in games and tag not in found and r["choice"] == "-", "wrong score set")
        found.add(tag)
        # Opponent to move. Reject a line that already looks bad for us.
        if int(r["score"]) <= 20:
            lines.append((tag, args.nodes, "-", " ".join(games[tag])))
    require(games.keys() == found, "missing short scores")
    write(args.out, sorted(lines))
    print(len(lines), "retained lines")


def shortlist(args):
    games = requests(args.choices)
    short = {r["id"]: r for r in rows(args.short)}
    candidates = []
    for r in rows(args.deep):
        tag = r["id"]
        a = short[tag]
        require(a["fen"] == r["fen"] and r["choice"] == a["choice"] == "-", "inconsistent searches")
        if int(r["score"]) > 10:
            continue
        # Rank by the cost of playing a move the engine actually preferred at a shallower depth.
        # Recheck those moves separately before using their scores.
        switches = [(int(t.split("/")[1]), t.split("/")[3]) for t in r["trace"].split()
                    if t.split("/")[3] != r["move"]]
        if a["move"] != r["move"]:
            switches.append((int(a["completed_nodes"]), a["move"]))
        miss = max(switches, default=(0, None))
        if miss[1] is not None:
            candidates.append((tag, args.nodes, miss[1], " ".join(games[tag])))
    write(args.out, sorted(candidates))
    print(len(candidates), "apparently difficult defences")


def rank(args):
    games = requests(args.choices)
    deep = {r["id"]: r for r in rows(args.deep)}
    shortlist = []
    for r in rows(args.checked):
        tag = r["id"]
        a = deep[tag]
        require(a["fen"] == r["fen"] and r["choice"] == r["move"], "wrong recheck")
        last = max((int(t.split("/")[1]) for t in a["trace"].split() if t.split("/")[3] == r["move"]),
                   default=0)
        cost = int(a["score"]) - int(r["score"])
        if int(a["score"]) <= 10 and cost >= args.minimum:
            shortlist.append((tag, last, cost, a["move"], r["move"], a["fen"]))
    shortlist.sort(key=lambda row: (-row[1], -row[2], row[0]))
    args.out.mkdir(parents=True, exist_ok=False)
    write(args.out / "ranked.tsv", [("id", "last_nodes", "estimated_cost", "best", "other", "fen"), *shortlist])
    write(args.out / "probe.txt", ((key, " ".join(games[key])) for key, *_ in shortlist))
    print(len(shortlist), "follow-up probes")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    commands = p.add_subparsers(required=True)
    for func, files, budget in ((reached, "requests replies", 2200000), (checks, "games scores", 10000000),
                                (branches, "games legal", 50000), (deepen, "choices scores", 1200000),
                                (shortlist, "choices short deep", 2200000), (rank, "choices deep checked", None)):
        command = commands.add_parser(func.__name__)
        for file in files.split():
            command.add_argument(file, type=Path)
        command.add_argument("out", type=Path)
        if budget:
            command.add_argument("--nodes", type=int, default=budget)
        if func in (checks, rank):
            command.add_argument("--minimum", type=int, default=35 if func == checks else 70)
        command.set_defaults(func=func)
    args = p.parse_args()
    args.func(args)
