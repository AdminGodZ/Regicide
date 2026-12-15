# Paired strength test

This test measures conversion and defence under a time limit. The same board is played
twice against each opponent with colours reversed. A win each gives the two engines a point
apiece, just like two draws. Winning with the advantage and holding the other side scores
1½ points. Keep the standard three-move tournament results separate.

## Freeze the boards before play

For the four-opponent comparison the judge is the earlier n6c network. It is related to
Regicide, so these starts reflect one evaluator's view of difficulty. Neither of the current
networks nor opponent match outcomes enter selection. An evaluation is an estimate, and the
position may still have a forced win. Only the starting boards can be screened for training
contact, and only for training files available to us.

1. Generate walks starting at index 80,000, beyond the range used in the n9a experiment.
   Take 14–31 plies, random for the first four moves, then random with probability ¼ and
   a 3,000-node judge search otherwise. Keep at least 11 pieces, at least three legal moves,
   no compulsory capture and a fresh clock. Require an absolute 50,000-node evaluation of
   10–180 and a 600,000-node follow-up on the same hash of 25–99, in centi-men.
2. Supply prior panels as FENs in the first column of `earlier.txt`. Include the 1,600 UHO
   starts, the n9a comparison panel and earlier held-out openings. Supply all training
   and validation input files, including the tails. The filter replays each candidate and
   removes contacts and duplicates in both orientations, exchanging colours and turn.
3. Cross four absolute score bands (25–44, 45–59, 60–79 and 80–99) with side to move and
   favoured colour. In each of the 16 cells, take the first 100 eligible starts by walk index.
   Reserve the next 100 for new-engine confirmation. Extend the walk range consecutively if
   any cell is short. Keep all thresholds fixed.

```sh
git show fcf6acb:src/weights/net.bin > n6c.nnue
build/panelgen generate "$DB" n6c.nnue 80000 160000 8 > candidates.tsv
build/panelgen filter earlier.txt candidates.tsv "${training_files[@]}" > eligible.tsv
python3 tools/paired/freeze.py eligible.tsv frozen
```

The generator starts the same indexed walk on any worker. When appending more candidates,
keep disjoint ranges. The filter sorts by walk index. Record the hashes of all inputs,
the executable, and `frozen/manifest.json` before play. Retain the move witnesses for replay.
Do not send the evaluations or the moves leading up to a board to either engine.
Use `reserve/all.fen` for an independent `selfplay --positions` confirmation after selecting
the candidate on older boards. Exclude both sets from any new training inputs.

## Run one block

The primary panel has 100 blocks of 16 boards. Each block has one board from every cell.
Use the 16 FENs in `primary/NNN.txt` in the supplied order. The first leg of every pair
puts engine A on Black. Follow `schedule.tsv` to put Regicide in slot A or B and to set the
opponent order. The four permutations balance both order and adjacent opponents within
every four consecutive blocks starting at 001, 005 and so on.

Use one host pair per block and opponent. Retain it for all 32 games. Give each block
the same physical CPU for all four opponents. Separate concurrent blocks on different
cores of the same class. Verify actual DLL versions, clock, affinity, one search thread,
128 MiB hash, private settings and active databases before play. Turn books off for both
engines and disable Regicide's additional avoid list. Use the same engine profiles and
table limits as the full matches. Tal has six-piece tables. The others have eight.

```sh
build/tools/match -a "$ENGINE_A" -b "$ENGINE_B" "${profile_options[@]}" \
  --openings frozen/primary/001.txt --movetime 0.5 -c 1 --pairs-together --pdn-comments \
  --adjudicate-egdb "$DB" --no-progress 40 --max-plies 16000 -o results/cake/001
```

The referee ignores engine claims and checks each played move. A terminal result, third
occurrence or 79-ply no-progress draw takes precedence. Table draws are accepted through
eight pieces. Wins require a fresh clock and a conversion bound through six pieces. This
measures play to a table decision, so continue to report ordinary tournament games separately.

## Audit and score

Use the previously saved SHA-256 of `primary/positions.tsv`. Each opponent needs its own
results root with subdirectories 001 to 100. Each one has the runner's original CSV and PDN.

```sh
python3 tools/paired/score.py frozen/primary "$SHA256" cake results/cake \
  --replay build/booklab_replay --db "$DB" --out scores/cake
```

The scorer checks the schedule, board identity, colour order, age counters, metadata and
game results. It replays each game through its first rule or table ending. It rejects
unscored games and engine errors. Keep failed attempts separately. To report an interrupted
test, specify each completed block with `--block N`. No incomplete pair contributes.

The primary outcome is the mean of the two colour scores for each starting position,
averaged over all 1,600 starts against Cake. Report the other opponents separately. Show
the five counts of pairs scoring 0, ½, 1, 1½ and 2, plus double draws and split wins.
The 95% intervals use the sample standard error over starts and, separately, the means
of whole blocks to check sensitivity to shared process state. Zero variation is reported
without an interval. The Elo conversion is specific to this panel and time control.
