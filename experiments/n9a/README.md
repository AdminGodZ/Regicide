# Comparing n9a with n8q

On 15 December 2026, n9a scored **1,263 wins, 746 draws and 1,191 losses** against n8q
at 500,000 nodes per move. It did better on 134 opening pairs, worse on 62 and equally
well on 1,404. The paired estimate is **+7.82 Elo** with a 95% interval of **+4.86 to
+10.78** on this panel. Each pair counts once. Claims about timed matches with other
engines require separate evidence.

| A = n9a | Games | Wins | Draws | Losses | Score |
|---|---:|---:|---:|---:|---:|
| Black | 1,600 | 623 | 361 | 616 | 50.22% |
| White | 1,600 | 640 | 385 | 575 | 52.03% |
| Both | 3,200 | 1,263 | 746 | 1,191 | 51.125% |

## What was tested

Both networks use the same 1,024 × 32 × 32 architecture, input features, quantisation and
eight output buckets. [n9a's training configuration](https://github.com/AdminGodZ/Regicide/blob/6c5acd3854389480e302c847cac0c20dadf8d56d/experiments/truth-data/config_n9a.json)
uses corrected endgame results and adds deduplicated generation-six games to the training
mix. The comparison measures the networks as a whole. It cannot attribute the difference
to one training change.

The [selection and scoring protocol](https://github.com/AdminGodZ/Regicide/blob/fd830e04639b5c7f443221763056f7cba20abc00/experiments/cake-189k-20261214/PANEL.md)
predates generation. The [generator](https://github.com/AdminGodZ/Regicide/blob/c8450012680912de65356f4712417dcd4cec8016/experiments/cake-189k-20261214/panel.cpp)
used an older evaluator, n6c, to judge 80,000 walks. It retained 4,448 candidates.
For each combination of side to move and favoured colour, we selected the first 400
eligible starts in walk order. Of 2,759 eligible candidates, all required quotas filled
by walk 48,946. The panel was frozen before starting the comparison.

An independent scan of 598,226,740 records from the 24 training and validation files found
no selected start in either pool, including colour-reversed rotations. The earlier UHO
panel, historical controls and duplicate positions were also excluded. Later positions in
these games may still overlap. These starts are deliberately unbalanced, with evaluation
magnitudes of 45 to 120 centi-men. They are more informative for this comparison than a
set consisting mostly of easy draws, and differ from ordinary tournament openings.

## Reproduction

The [frozen positions](starts.txt) contain a FEN and the judge's score. The [game log](clean500k.log)
contains n9a's score as Black and White for each shuffled pair. Check the SHA-256, schedule,
all 80 cumulative result counts and paired statistics from the repository root with

```sh
python3 experiments/n9a/check.py experiments/n9a/starts.txt experiments/n9a/clean500k.log
```

To repeat the matches, use the selfplay executable built from
[`295933b`](https://github.com/AdminGodZ/Regicide/tree/295933be741f78a838fb355ecfc34a440645fbd6).
The Windows PC ran the Linux Release build in Ubuntu 24.04 under WSL. Both sides used WLD
through eight pieces, distances through six, no opening book, no avoid list, 16 MiB hash and
one search thread. Seven workers played separate pairs. The runner scores table positions
directly. It also adjudicates after eight consecutive plies at the 600 threshold, with
a 79-ply no-progress limit and a 400-ply game limit.

```sh
git show 6c5acd3854389480e302c847cac0c20dadf8d56d:experiments/truth-data/n9a.nnue > n9a.nnue
git show 295933be741f78a838fb355ecfc34a440645fbd6:src/weights/net.bin > n8q.nnue
"$SELFPLAY" --positions experiments/n9a/starts.txt --evala n9a.nnue --evalb n8q.nnue \
  --egdb "$DB" --nodes 500000 --threads 7 --tha 1 --thb 1 --hash 16 \
  --adjudicate 600 --draw-plies 79 --log-pairs > repeat.log
python3 experiments/n9a/check.py experiments/n9a/starts.txt repeat.log
```

Workers can finish in a different order. Compare pairs by ID and starting FEN.

| Input | SHA-256 |
|---|---|
| n9a | `297a1eddca7106b93969c942705e6c2c53e9ae9f7e8812fc07f213d10e088b01` |
| n8q | `681549690f165eed94edafd958b06f2f76cf44ab5fba6654c82eab183efe9a24` |
| Starts | `68a7ec388af7ddfbab4057996231c22a0a9eaba76249547d8bb3af42f9d7f007` |
| Primary game log | `f92afe14690a4d438561383a5c28df3cb98ef6bf1aafc053c08743b99174430a` |

## Other panels

The original 1,600 UHO pairs at the same budget finished at 1,347/562/1,291 from n9a's
perspective, +6.08 Elo with a paired 95% interval of +2.92 to +9.24. We finished the
73 missing pairs and joined them to the first 1,527 by board and colour. Among 638
starts absent from both complete pools the result was 561/175/540. The H4 comparison
at 800,000 nodes per move was inconclusive at 49/216/47 over 156 pairs. These panels
are separate from the primary result.
