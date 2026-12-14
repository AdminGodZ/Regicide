# Fresh comparison of n9a and n8q

This protocol was fixed after observing the 100k UHO and 800k H4 scores and before selecting the new
positions. Of the 1,600 UHO starts, 957 occurred in at least one of the two training pools. The new test
asks whether a difference persists on fresh starting boards. It does not exclude earlier or later boards
in the same games, and an advantage on deliberately unbalanced starts may be smaller in normal openings.

## Selection

Use [panel.cpp](panel.cpp) with the engine at `295933b`, the n6c weights from `fcf6acb` and the eight-piece
database on the Windows machine. Neither competing network selects positions.

1. Generate independent indexed walks from the starting position. Each lasts 14–31 plies. Play the first
   four moves at random and each subsequent move at random with probability 1/4. Otherwise use a 3,000-node
   search with n6c. Discard terminal games and third occurrences.
2. Require at least 11 pieces, at least three legal moves, no capture for the side to move and a fresh
   reversible-move count. A 50,000-node search must put the absolute score in 15–180. The 600,000-node
   follow-up on the same hash must put it in **45–120**. Use the last completed iteration of each.
3. Replay every retained walk. Remove duplicates, positions in the original UHO set and positions in the
   complete data files from the n8q and n9a training configurations. Include validation tails as well.
   All comparisons include the 180-degree rotation with colours and turn reversed. Match both bitboards,
   kings and side to move, ignoring scores and record flags.
4. In ascending walk-index order take the first **400** eligible results for each combination of side to
   move and favoured colour, a total of **1,600**. If more are needed, extend the same range of indices.
   Keep the thresholds fixed. Save the panel and checksum before playing any comparison games.

## Reproduction

Build the helper in the same Release environment as the two static libraries. The following commands
assume the Ubuntu-24.04 environment on the Windows PC with Clang and ThinLTO. `TRAINING_FILES` is a
shell array of the unique paths from the `data` arrays of the pinned n8q and n9a configurations.

```sh
git show fcf6acb:src/weights/net.bin > n6c.nnue
git show b391caa:experiments/search-lab/books/uho1600.txt > uho1600.txt
git show 6c5acd3:experiments/truth-data/config_n8q.json > config_n8q.json
git show 6c5acd3:experiments/truth-data/config_n9a.json > config_n9a.json
mapfile -t TRAINING_FILES < <(python3 -c 'import json, sys
for name in sorted({p for f in sys.argv[1:] for p in json.load(open(f))["data"]}):
    print(name)' config_n8q.json config_n9a.json)
clang++ -std=c++26 -O3 -march=x86-64-v3 -flto=thin -fuse-ld=lld -pthread -Isrc \
    experiments/cake-189k-20261214/panel.cpp build/libregicide_core.a build/libregicide_egdb.a -o panel
./panel generate "$DB" n6c.nnue 0 40000 4 > candidates.tsv
./panel select 400 uho1600.txt candidates.tsv "${TRAINING_FILES[@]}" > starts.txt
sha256sum starts.txt
```

## Scoring

The primary comparison is a single **500,000-node** pass with both colours at every start. A is n9a.
Require all 1,600 distinct pairs and verify every row against the panel and the final aggregate. Use
the opening pair as the unit for the 95% interval. A positive lower endpoint would support a gain on
this set. Report any shorter screens separately. No control games against Cake are added to self-play.

```sh
build/selfplay --positions starts.txt --evala n9a.nnue --evalb n8q.nnue \
    --egdb "$DB" --nodes 500000 --threads 4 --tha 1 --thb 1 --hash 16 \
    --adjudicate 600 --draw-plies 79 --log-pairs > clean500k.log
python3 experiments/cake-189k-20261214/check_panel.py starts.txt clean500k.log
```
