# Joint search tuning, 23 December 2026

Earlier work tested search ideas one at a time over 1,600 games. The 95% interval of such a test is about ±6 Elo, so
gains of 2 to 4 Elo could not be seen, and none of the seven ideas in `t3/search-lab` was kept. Here all settings move
together (SPSA) at a fixed number of nodes, where a game costs about a tenth of a 300 ms game, and only the result
is tested against the current engine.

This replaces the seven single screens in `experiments/n10/PLAN.md`, which were never run. The two networks planned
there are unaffected. The reserve panel stays untouched until one final candidate exists.

**What is new in the search.** All of it is off by default and the benchmark count stays 6,613,867.

- An exchange check for quiet moves that offer the opponent a capture: ordering, extra reduction and shallow pruning
  for offers that lose material (`exch_*`, `lmr_loss`, `lmr_offer`). In middlegames more than half of the quiet moves
  offer a capture. Earlier work only tried to exempt such moves from pruning.
- Reductions in hundredths of a ply with terms for a falling eval, threats and offers (`lmr_*`), and a deeper or
  shallower re-search depending on the reduced score.
- Margins that depend on whether the eval rose since our last turn (`rfp_better`, `lmp_worse`), history pruning,
  correction history, double extensions, and fading the eval as the no-progress count rises.
- `contempt`: self-play cannot measure it, so it is only tested against the opponents.

**Steps**

1. Build, run every test, and confirm the benchmark count. Check that `--a lmr_fine=1` with the default terms plays
   close to the baseline.
2. Screen the on/off switches singly over 3,200 pairs each at 100,000 nodes: `tt_hist`, `capture_hist`, `tt_eval`,
   `alternate_cut`, `se_neg`. One that scores at least +2 Elo joins the shared settings of step 3.
3. Tune `all.txt` over 60,000 pairs at 100,000 nodes. Starting boards: eligible positions left over from the panel
   selection, which are disjoint from the primary and reserve panels.
4. Compare the result with the baseline on other boards: 6,400 pairs at 100,000 nodes, then 1,600 pairs at 1,000,000
   nodes, close to what the engine reaches in a match. Then 1,600 pairs at a fixed time to include the speed cost.
5. Turn the settings into constants, remove what did not help, and confirm once on the reserve panel.

A candidate needs a lower 95% bound above zero at 1,000,000 nodes and at the fixed time. Every run is recorded here,
including the ones that fail.

    selfplay --spsa experiments/search-tune/all.txt --spsa-out state.txt --a lmr_fine=1 --pairs 60000 \
      --nodes 100000 --hash 16 --threads 16 --positions tune.fen --adjudicate-egdb "$DB"
