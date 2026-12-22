# Opening discovery with a real clock

## Build prospective lines from recorded games

Run separately for `cake` and `kingsrow`. Supply the archived original ACF tournaments
in date order, including both colours. Only lines starting with the original ballot and
played through existing book entries or compulsory Regicide moves are eligible. The
listed alternatives change one position. Continue through compulsory captures and
our own book entries until the other side has an actual choice. A different early
move by the opponent will count as a missed exposure.

```sh
P=build/booklab_pressure
F=tools/booklab/frontier.py
S=tools/booklab/reply_screen.py
python3 "$F" anchors roots kingsrow "$KR_PDN"
"$P" "$DB" builtin "$J" 16 < roots/list.in > legal.tsv
python3 "$F" expand roots legal.tsv branch
"$P" "$DB" builtin "$J" 16 < branch/short.in > short.tsv
python3 "$S" deepen branch/choices.txt short.tsv deep.in
"$P" "$DB" builtin "$J" 16 < deep.in > deep.tsv
python3 "$S" shortlist branch/choices.txt short.tsv deep.tsv recheck.in
"$P" "$DB" builtin "$J" 16 < recheck.in > recheck.tsv
python3 "$S" rank branch/choices.txt deep.tsv recheck.tsv ranked
python3 "$F" select branch deep.tsv ranked/ranked.tsv targets.txt --limit 1200
```

Keep all unselected routes and independent settings. The ranking cycles through
opening-colour combinations to avoid concentrating on a single family. Within
each, an apparently winning position comes first, then positions with a large
cost for an earlier best response. Compare the scores after the actual clocked
replies as described below. Use this command in place of `checks` for the
one-edit analysis, including the previous book move where available.

```sh
python3 "$F" confirm branch/routes.tsv live/reached.txt post.tsv checks.in
```

## Measure clocked decisions

Keep the input (`targets.txt`) and the output of `booklab_reply` (`replies.tsv`).
Each input starts with a unique id followed by exact PDN moves beginning with a three-move
ballot. The next player must have played all their turns from ply four or five under the
normal 0.5 second bank. Save and report every earlier deviation, claim and failed search.
This is a research tool. No part of a played match is a training example.

Separate the clocked session from the offline fixed-node searches. Here `$P` is the
`booklab_pressure` executable, `$DB` the verified WLD8 and MTC6 directory and `$J`
the number of available workers. Use 16 or 32 MiB hash per worker for discovery and
128 MiB per worker for deep confirmation. Keep the hash size in the report.

```sh
S=tools/booklab/reply_screen.py
python3 "$S" reached targets.txt replies.tsv live
"$P" "$DB" builtin "$J" 16 < live/post.in > post.tsv
python3 "$S" checks live/reached.txt post.tsv checks.in
"$P" "$DB" builtin "$J" 64 < checks.in > n9a.tsv
"$P" "$DB" "$N8Q" "$J" 64 < checks.in > n8q.tsv
```

The primary screen searches the actual child from the moving side's perspective.
The five confirmation rows per lead contain the score after the reply, the opponent's
free and restricted results before it, and our restricted and free results at the
preceding move. Negate scores for the opponent to report everything from our side.
Correctness requires the printed FEN and actual move to match the ledger. All searches
start with a fresh hash. Scores and PVs come from the final completed iteration.
The trace fields are depth, cumulative nodes, score and best move. The separate raw
move and raw score can come from an incomplete iteration.

## A second decision after the observed response

If the immediate opportunities are poor, look at the next legal decision. Find lines
where even our own search misses a defence until a later iteration. Recheck that exact
alternative in isolation. Rank by how late the mistake persisted and how much it cost.

```sh
"$P" "$DB" builtin "$J" 16 < live/next.in > legal.tsv
python3 "$S" branches live/reached.txt legal.tsv stage2
"$P" "$DB" builtin "$J" 16 < stage2/short.in > short.tsv
python3 "$S" deepen stage2/choices.txt short.tsv deep.in
"$P" "$DB" builtin "$J" 16 < deep.in > deep.tsv
python3 "$S" shortlist stage2/choices.txt short.tsv deep.tsv check2.in
"$P" "$DB" builtin "$J" 16 < check2.in > check2.tsv
python3 "$S" rank stage2/choices.txt deep.tsv check2.tsv stage3
```

Only the new probe list is needed for another clocked discovery session. Keep the original
three opening moves and all intervening moves. Do not give any continuation to a real
match. Start actual tournament tests from the three ballot moves with only Regicide's
position-keyed book changed. Record both colours and all committed repetitions. Verify
every candidate book key and every critical defence independently before adoption.
A high search score, one favourable legal response or a win on a selected position
cannot establish that the engine wins a complete deck.
