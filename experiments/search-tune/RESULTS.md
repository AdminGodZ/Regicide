# Search tuning results

Runs of the plan in `PLAN.md`, played on Win11-AdminGod from 23 December 2026. Every run is listed, including failed
and stopped ones. Job folders: `C:\regicide-match\jobs\search-tune-20261223` (native runs, logs, boards) and
`~/regicide-jobs/search-tune-20261223` in WSL (builds and short checks).

All games: native x86-64-v3 Release build (LLVM-MinGW 23.1.5), 16 threads on the efficiency cores 2-9 and 14-21, one
search thread per engine, 16 MiB hash each, built-in network, no book, table referee with WLD8 and MTC6. Elo is
from the point of view of the changed side, with a 95% interval over pairs. Pentanomial counts are pairs that scored
0, 1/2, 1, 1 1/2 and 2 points.

## 1. Build and checks

The code at 1da5c6b compiled without errors or warnings on both systems and gave 6,613,867 nodes. Reading it
turned up five faults, none on the default path, fixed in dd0e104:

- With `rfp_better` above `rfp_margin * depth`, reverse futility returned a score below beta as if it had failed high.
- `rfp_better` was also taken off when there was no earlier eval to compare with.
- The singular verification could run at depth 0 (for example `se_reduction` 45 at depth 3), where the static eval
  stands in for the alternatives. It now searches at least one ply.
- The pruning of losing offers first assumed a loss of one piece, so it spared offers that lose two or more.
- `hist_max` 12000 with `hist_malus` 200 makes a history step of 24000, beyond the bound of 16384 the tables rely on.

| Check | WSL, Clang 22.1.8 | Windows |
|---|---|---|
| CTest at 1da5c6b | 70 of 70 | 51 of 51 |
| CTest at dd0e104 | 71 of 71 | 52 of 52 |
| `regicide bench` | 6,613,867 | 6,613,867 |

The 19 tests missing on Windows are not built there. `search_terms` is new: every setting at both limits, all
switches and 40 random mixes must give a legal move, and a used engine must repeat a fresh one. It is clean under the
address and undefined-behaviour sanitizers. 64 pairs with all settings at their lower against their upper limits
give the same games in a normal build and in builds that fill unset stack and heap memory with two different
patterns, so nothing is read before it is set.

Speed with all new terms off, dd0e104 against f9944f7 (`origin/master`): 2.8% slower. Median of 24 alternating bench
runs on four efficiency cores, range 1.4% to 8.9%, with other work on the machine.

## 2. Switches

100,000 nodes per move, 3,200 pairs each, binary dd0e104, against the default settings. Fixed-node games repeat
exactly, so the 1,600 boards of `experiments/n9a/starts.txt` give only 1,600 distinct pairs. The other 1,600 are
leftover boards that belong to tuning (`screen.fen`, SHA-256 32404a7a...).

| Run | Pairs | W/D/L | Pentanomial | Elo [95%] | Double draws, split wins | Hours |
|---|---:|---|---|---|---|---:|
| native-control | 200 | 116/168/116 | [0, 0, 200, 0, 0] | -0.0 [-0.0, -0.0] | 84, 116 | 0.00 |
| native-extreme | 200 | 38/140/222 | [44, 99, 55, 1, 1] | -172.8 [-196.2, -150.7] | 20, 35 | 0.00 |
| screen-lmr_fine | 3200 | 1967/2488/1945 | [0, 333, 2512, 355, 0] | +1.2 [-1.6, +4.0] | 900, 1612 | 0.29 |
| screen-tt_hist | 3200 | 1968/2466/1966 | [1, 353, 2490, 355, 1] | +0.1 [-2.7, +3.0] | 879, 1611 | 0.34 |
| screen-capture_hist | 3200 | 1951/2496/1953 | [0, 349, 2504, 347, 0] | -0.1 [-2.9, +2.7] | 900, 1604 | 0.32 |
| screen-tt_eval | 3200 | 1916/2480/2004 | [0, 402, 2484, 314, 0] | -4.8 [-7.6, -1.9] | 882, 1602 | 0.31 |
| screen-alternate_cut | 3200 | 1974/2484/1942 | [0, 296, 2576, 328, 0] | +1.7 [-0.9, +4.4] | 930, 1646 | 0.30 |
| screen-se_neg | 3200 | 1949/2501/1950 | [0, 327, 2547, 326, 0] | -0.1 [-2.8, +2.7] | 924, 1623 | 0.30 |

The first two rows are short checks of the runner at 5,000 nodes: a setting at its default value, and all settings at
their lower limits against their upper limits.

A switch needed +2 Elo to join the shared settings. None reached it, so tuning uses `lmr_fine=1` alone.

## 3. Boards

The panel job froze its primary and reserve panels from walks 80,000 to 239,999. 5,702 boards were eligible, and 2,502
of them are in neither panel. New walks 1,000,000 to 1,299,999 came from the same generator and judge, built
natively. It gives the same output as the panel job for walks 239,000 to 239,999. The same filter removed earlier
boards, both panels, the leftovers and training contacts, in both orientations, and left 10,415.

- `test.fen`: 6,400 boards drawn at random from the new walks, never used in tuning (SHA-256 bff9eab2...).
- `tune.fen`: the other 4,015 new boards and the 2,502 leftovers, 6,517 in all (SHA-256 7aca4d88...).

No board is shared between the two, with either panel or with `experiments/n9a/starts.txt`, also after exchanging
the colours.

## 4. Tuning, paused at 14,500 of 60,000 pairs

Shared setting `lmr_fine=1`, 100,000 nodes per move, seed 1, binary dd0e104 (`selfplay.exe` SHA-256 14eb5e6c...).
Started 23 December 14:13:30 UTC and paused on request at 15:57:35 UTC, by ending the process. The last saved state is
from 15:55:17 after pair 14,500; the roughly 330 pairs played after it are discarded and will be played again. That is
8,500 pairs an hour, so the whole run takes about 7 hours and the rest about 5.4. The values are not a result yet.

- State: `runs\tune\state.txt` in the Windows job folder, SHA-256 bf14395f..., copied here as `state-14500.txt`.
- Curve so far: `runs\tune\log-0.txt`.
- Boards, SHA-256: `tune.fen` 7aca4d888b21a1541b9eaac18fb0fcf5303e2f011de700838466a9d805d62764, `test.fen`
  bff9eab28d6d542b30391854b218972e8a129f699c0037bf679bb4950298a516.

To continue, run this command until it exits with 0. Each call reads the state file and its pair count, runs for up to
112 minutes and stops at a saved state (exit code 75). A file `STOP` in the job folder stops it earlier.

    powershell -NoProfile -ExecutionPolicy Bypass -File C:\regicide-match\jobs\search-tune-20261223\scripts\spsa.ps1
