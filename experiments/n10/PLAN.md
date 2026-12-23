# Next network and search trials

The single search screens below were not run. `experiments/search-tune/PLAN.md` replaces them.

This is a working branch for the Windows experiments. None of the search switches are
on by default. It starts with the same playing weights and book as e8084b4.

## New data

Generate 24,000 attempted games from the current engine at 75,000 nodes per move.
Use the full WLD8/MTC6 data, an indexed seed stream and the rule-aware referee.
Use consecutive index ranges with separate files to permit recovery. Keep only files
that completed. Never use a played benchmark game or an opponent evaluation as a label.

```sh
build/datagen --indexed-from 0 --games 24000 --seed 700 --random-min 9 --random-max 19 \
  --nodes 75000 --threads 12 --adjudicate-egdb "$DB" --out fresh.bin
python3 tools/nnue/curate.py fresh.bin --out training.bin --exclude experiments/n9a/starts.txt \
  --exclude frozen/primary/positions.tsv --exclude frozen/reserve/positions.tsv
```

Keep the original n9a input files and their multiplicities. Add one copy of the
fresh set per twelve times that many existing records, rounded to the nearest
integer and capped at 64 copies. The extra data is all above eight pieces.
Record the complete manifest, including multiplicities and checksums.
Keep the 1:9 ratio between 2–8 and 9–24 pieces. Keep the original representation,
score scale, result weight, AdamW, batch size and two percent validation tail.

Run both recipes using the existing training environment. n10a starts from n9a
with a fresh optimizer for eight 60M-position epochs. n10b trains from random
initial parameters for forty 100M-position epochs. Predetermine the final
epoch for both. No selection by validation curve or intermediate game scores.

```sh
python experiments/n10/recipe.py n10a --truth "$TRUTH" --fresh training.bin --engine build/regicide --out n10a
python experiments/n10/recipe.py n10b --truth "$TRUTH" --fresh training.bin --engine build/regicide --out n10b
```

## Independent game comparisons

First screen the two exported nets and each of the seven settings in `compare.py`
separately against unmodified n9a on the earlier 1,600 starts. Fixed 100,000
nodes per move, both colours, single search thread, private 16 MiB hash per
player, book and avoid list off. Use the same referee as for the new training
games. Keep all results, including unfavorable ones.

The five new switches change rewards from quiet transposition cutoffs, two-ply
continuation history, ordering of mandatory captures, rounding of late move
reductions and expected cutoff alternation in null-window searches. The other
two revisit previously promising reduction values on the current evaluator.

If both the top network and top search setting beat the control in the screen,
also screen their combination. Use score over both colours, then list order to
break ties (n10a, n10b, search settings in source order, combination last).
Choose **one** highest positive contrast for the blind confirmation. No additional
selection using that confirmation set. If none is positive, keep the control.

Confirm the selection on all 1,600 held-out starts at 500,000 nodes. A positive
lower endpoint of the paired 95% interval is needed for evidence of a gain.
Check real speed, move legality and normal timed play before considering adoption.
Record split wins as tied pairs. Repeated screens on the old starts are exploratory.

```sh
python3 experiments/n10/compare.py --selfplay build/selfplay --db "$DB" --threads 12 \
  --net n10a/net_e008.nnue --out screen/n10a
python3 experiments/n10/compare.py --selfplay build/selfplay --db "$DB" --threads 12 \
  --param follow_hist=50 --out screen/follow
# Add --confirm frozen/reserve/all.fen --sha256 "$RESERVE_FEN_SHA" for the single confirmation.
```

The separate external competition uses the frozen primary boards only, 0.5 seconds
with CheckerBoard banking, and the original RC967 playing DLL throughout. Keep its
scores separate from both the fixed-node comparisons and the ACF156 tournament.
