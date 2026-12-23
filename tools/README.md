# Benchmarking tools

Use the Windows CheckerBoard DLLs for release comparisons with Cake, KingsRow, GuiNN and
Checkers System Tal. The native ports below also allow development matches on Linux and macOS.
Regicide exports the same API. The top-level CMake target `regicide_cb` builds it as a shared library
(`build/libregicide_cb.dylib` on macOS), which `match` loads through `cbhost` like any other engine.

| Path | What |
|---|---|
| `common/` | Self-contained English checkers referee (movegen, FEN/PDN, CheckerBoard board and time packing). Independent of `src/`. |
| `cbhost/` | `cbhost`: loads one CheckerBoard-API engine (dylib/so, or a 64-bit DLL on Windows) per process and speaks a line protocol ([PROTOCOL.md](cbhost/PROTOCOL.md)). |
| `match/` | `match`: the match runner. |
| `opponents/` | Scripts that fetch, patch and build the opponent engines into `build/opponents/`. |

## Build

```sh
cmake -S . -B build -G Ninja && cmake --build build   # builds cbhost, match, referee_test
ctest --test-dir build                                # includes the referee perft test
tools/opponents/build_all.sh                          # simplech, Cake 1.22, GuiNN 2.06
```

The tools also build on Linux, including WSL on Windows: engines are then `.so` files instead
of `.dylib`, and x86-64 builds use GuiNN's original AVX2 code. Each opponent script clones the upstream repository at a pinned commit into
`build/opponents/src/`, applies our patch, and writes the dylib and its data files to
`build/opponents/<engine>/`. No upstream source is committed here (Cake is GPL, GuiNN is
CC BY-NC-SA). `build_guinn.sh` also runs the NN equivalence check (below).

| Engine | Script | Source | Notes |
|---|---|---|---|
| GuiNN Checkers 2.06 | `build_guinn.sh` | [eygilbert/GuiNN_Checkers](https://github.com/eygilbert/GuiNN_Checkers) `615336a` | Nets `Nets206.gnn`, book `opening.gbk`, 4-piece db `database.jef`. |
| Cake 1.22 | `build_cake.sh` | [hungerburg/capers](https://github.com/hungerburg/capers) `90cf176`, `cake/` | GPL fork of Cake 1.4. Book `xbook.bin`, Chinook 4-piece db. |
| Simple Checkers 1.15 | `build_simplech.sh` | [eygilbert/CheckerBoard](https://github.com/eygilbert/CheckerBoard) `32f194f`, `source/simplech.c` | Weak sanity opponent. |

## Checkers System Tal on Windows

[Chris Whittington's Checkers System Tal 1.0](https://github.com/Chris-Whittington-Chess/Checkers-System-Tal/releases/tag/v1.0.0)
ships a Windows x64 AVX2 DLL, a separate search executable, a net, a book and tables through five pieces.
`tal.py` verifies the release ZIP and stages it in a fresh directory, keeping the DLL, its `cstal`
folder and the upstream notices together. The DLL writes its own settings in that folder. Use a
private copy per concurrent match. No CheckerBoard installation is needed.

Run from the project root in WSL. Supply Windows executables via their WSL paths. The optional
six-piece build uses the [pinned upstream sources](https://github.com/Chris-Whittington-Chess/Checkers-System-Tal/tree/8836208af608d17f51e35730c4396d8771a39c7f)
with Git, Clang and Python 3. It requires about 9 GB of temporary space. Only the offline table builder
is compiled. Finish the build before running timed matches.

```sh
TAL=tools/opponents/tal.py
WORK="$HOME/regicide-data/tal-v1"
ENGINE=/mnt/c/regicide-match/opponents/tal-v1
python3 "$TAL" tables "$WORK" --threads 8
python3 "$TAL" prepare "$ENGINE" --six "$WORK/egdb6d.bin"
python3 "$TAL" match "$ENGINE" --runner build/tools/match \
  --host build-win/tools/cbhost.exe --regicide build-win/regicide_cb.dll \
  --db "$HOME/regicide-data/egdb" --out build/matches/tal-v1
```

With native Windows Python, use the Windows runner and Windows paths throughout. This PowerShell
example uses the same prepared folder. Add `--cpu N` to pin both hosts to logical processor N.

```powershell
python tools/opponents/tal.py match C:\regicide-match\opponents\tal-v1 `
  --runner build-win\tools\match.exe --host build-win\tools\cbhost.exe `
  --regicide build-win\regicide_cb.dll --db C:\regicide-match\regicide\egdb `
  --out build-win\matches\tal-v1
```

The wrapper decodes each six-piece block before playing. If a decoded cache is already present,
it compares the contents too, since the original engine reuses a cache of the expected size.

For the bundled five-piece profile skip `tables` and omit `--six`. For an offline install pass
`--archive /path/to/Checkers-System-Tal-1.0-win64.zip` to `prepare`. The same digest is checked.

The wrapper checks file hashes and reads back the settings in a probe process before starting a fresh
pair of engines. It uses the [standard match profile](../docs/CHECKERBOARD_MATCH.md), with Tal's
best-move book on (`set book 1`), 128 MiB hash, one thread and WLD enabled. Record the actual
table coverage of each side separately. Tal uses five or six pieces, Regicide eight. When checking
CPU affinity and worker lifetime include `cstal/rcheck.exe`, the process launched by `cstal64.dll`.
The run directory contains preflight transcripts, file hashes, the exact runner command and normal
match outputs. `--openings FILE` and `--book FILE` support separate discovery runs.

The standard 200-search limit can leave games without a result when neither engine claims
a draw. To play through to an actual result, add `--play-out` before starting the match.
This disables the 200-search cutoff and leaves claims, threefold repetition and the 79-ply
no-progress rule in force. The 16,000-ply safety limit is beyond the maximum possible legal
game under these rules. Report this choice alongside the score. Never count an unfinished game
as a draw.

## Exporting an ordered opponent match

With a complete ACF156 directory, run

```sh
python3 tools/booklab/export_match.py results/tal --replay build/booklab_replay > tal.json
```

The JSON contains the opponent, version, game numbers of wins and losses, decisive replays, final
positions and source hashes. `beyond200` lists games whose recorded play continued past the
standard attempt limit. The exporter checks all 312 games against both files, replays the moves
and checks the ballot order, colours, clock and engine ages. It uses `booklab_replay --match`
to reconstruct the first rule ending, including immobilisation, repetition and 79 consecutive
reversible plies. Any contradiction, restart, incomplete game or engine error rejects the run.
Verify claims on still-playable boards and the engine settings separately before publication.

## Fixed-position self-play

`selfplay` compares two Regicide configurations without opening books. Each position is played once with A as
Black and once with A as White. Use `--positions` in place of the default three-ply starts to reproduce a panel.
Each line contains a PDN FEN (an optional integer selection score is ignored) or a sequence of legal moves
from the start, as in `experiments/holdout/h4_unresolved156.txt`. Write full capture paths using `x`.
Each resulting board starts a fresh game with no prior history. A `#` starts a comment. Duplicate boards
with the same side to move are rejected, including transpositions.

```sh
build/selfplay --positions experiments/holdout/h4_unresolved156.txt --evala candidate.nnue --nodes 800000 --threads 6 \
  --egdb ~/regicide-data/egdb --draw-plies 79 --log-pairs > pairs.log
```

The shuffle is deterministic. Each `PAIR index FEN black white` line records the zero-based scheduled index
and A's two scores (1, 0.5 or 0). Complete pairs are flushed as they finish, so parallel workers can emit rows
out of order. `--draw-plies 79` matches the search's no-progress limit. Omitting it keeps the historical 80.

### Using the same referee for training and matches

Both `datagen` and `selfplay` accept the match runner's `--adjudicate-egdb DIR` in place of
`--egdb DIR`. This uses the 79-ply rule, third occurrences and immobility, plus database draws
and decisive results on a fresh clock with a known conversion bound through six pieces.
Play continues past unsupported table wins, including seven and eight pieces. Scores and
fixed game lengths no longer end the game. The generator still records search labels only
above the tables. A final game result describes play from the starting board. Individual
search labels can still disagree with that result.

```sh
build/datagen --indexed-from 0 --games 12000 --seed 700 --random-min 9 --random-max 19 \
  --nodes 75000 --threads 12 --adjudicate-egdb "$DB" --out fresh.bin
python3 tools/nnue/curate.py fresh.bin --out training.bin --exclude experiments/n9a/starts.txt \
  --exclude frozen/primary/positions.tsv --exclude frozen/reserve/positions.tsv
build/selfplay --evala candidate.nnue --positions experiments/n9a/starts.txt \
  --nodes 100000 --threads 12 --adjudicate-egdb "$DB" --log-pairs
```

`--indexed-from N` seeds each opening attempt from its own index. The next range begins
at N plus `--games`, even if the opening screen rejected games. Use a new file per range.
Only curate successfully completed runs. Each input must fit in memory and carry game-start
markers. The script rejects a whole game if **any stored record** matches an excluded FEN,
including colour reversal with rotation. It keeps one game per distinct first recorded board,
selecting and ordering by the SHA-256 of the game. Worker completion order and input file
order therefore do not change the output. Different games can still share later positions.

## Checking a win above the database limit

The match runner can end a game on an engine claim. To check the claim, `booklab_prove` looks for a
forced route from the final FEN to a terminal win or a winning WLD position. It uses neither the playing
search nor an evaluator. `booklab_verify` replays the strategy with the independent match referee and
checks the database at each leaf. Both programs use the same WLD tables.

For example, put `10-15` into `played.txt` and use the three-king position before that move as the
initial board. With two-piece tables, the verifier checks both White replies to 10-15.

```sh
build/booklab_prove "$DB" B W:WK12:BK3,K15 4 100000 > win.tsv
build/booklab_verify "$DB" B B:WK12:BK3,K10 win.tsv played.txt
```

For an ordinary game supply `startpos` instead of the initial FEN and include every move, including
the ballot, in the text file. Use space-separated PDN moves without tags or annotations. The prover
arguments after the final FEN limit non-capturing plies and total visits, respectively. An optional
final argument sets the cache to 2^N entries (0 through 26, default 21). Difficult positions can
benefit from `24` (256 MiB for the table, plus memory for the proof). Exit 1 means
unresolved. Exit 2 means an input or execution error. Only a successful verification confirms the route.

Each certificate row gives a canonical FEN, a move and the successor FEN, separated by tabs. The
winner needs one move at each turn and the opponent needs every legal reply. A leaf names `WLD`
or `immobile` and the winning colour. The verifier rejects cycles, third occurrences and the 79-ply
draw before reaching a leaf. A WLD leaf with legal moves requires a fresh clock. The certificate ends
at that table result and does not establish how long the rest of the game would take.

## Running a match

For a controlled engine comparison from identical, slightly unbalanced boards with
both colours, see [paired starting positions](paired/README.md). The panel, time
control, scoring unit and proof checks are kept separate from the ACF records.

The full build offers `--adjudicate-egdb DIR` for paired strength tests. It records all
engine claims and lets the referee decide when to stop. Use the standard 40-move rule
and omit `--cb-claims` and `--accept-draw-claims`. After each move, immobility, repetition
and no progress take precedence. A table draw ends the game. For a decisive table result
the clock must be fresh and the conversion bound must fit inside 79 plies, with distance
tables covering the position up to six pieces. Otherwise the engines keep playing. The
summary and PDN tags report the actual table limits.

To verify these endings pass the same `--adjudicate-egdb DIR` to `booklab_replay --match`.
Give replay the position where the clocks started, followed by the engine moves. Its
final column identifies the first applicable ending and includes the PDN result for a
table decision. Ordinary CheckerBoard validation uses the original claim rules and
leaves referee tables off.

On Windows the tools build produces `match.exe` and `cbhost.exe`. Keep them together to load DLLs
directly. The native runner gives each engine a separate Windows job so a timeout or an interrupted
run also stops that host's child processes. The referee, opening order, claim handling and time bank
are shared with the POSIX runner.

```powershell
.\build\tools\match.exe -a C:\engines\regicide_cb.dll -b C:\engines\cstal64.dll `
  --option-a "set threads 1" --option-a "set hashsize 128" --option-a "set book 3" `
  --option-b "set threads 1" --option-b "set hashsize 128" --option-b "set book 1" `
  --option-b "set enable_wld 1" --openings acf156 --movetime 0.5 -c 1 `
  --pairs-together --cb-claims --cb-move-limit 200 --pdn-comments -o results\tal
```

For a pinned single-game worker, use an engine specification such as
`'exec:"C:\tools\cbhost.exe" --cpu 3 "C:\engines\cstal64.dll"'` on each side with a CPU available
on that machine. Check the DLLs' database and opening-book settings separately before comparing results.

```sh
build/tools/match -a build/opponents/cake/cake.dylib -b build/opponents/guinn/guinn.dylib \
    --movetime 0.2 -c 6 -o build/matches/cake-vs-guinn
```

`-a` is the engine under test; everything is reported from its point of view. An engine is a
CheckerBoard `.dylib` (run through `cbhost`) or `exec:COMMAND` for a program that speaks the
cbhost protocol itself (the `regicide` CLI does not). `match --help` lists all options;
the important ones:

- `--openings acf156|acf174|acf144|FILE`. Every opening is played twice with colours reversed.
  `acf156` (default) is the ACF 3-move deck without the 18 barred ballots (144 cross-board +
  12 mail-play), the usual tournament set; `acf174` adds the barred ones; `acf144` is
  CheckerBoard's default (cross-board only). The deck is CheckerBoard's `three_move_table`
  (`utility.c`), in ACF order. A file can hold FENs, move sequences from the start position,
  `FEN | moves`, or PDN games (FEN tag + movetext).
- Time control, with CheckerBoard semantics so engines see exactly what CheckerBoard sends:
  - `--movetime S` (default 0.1): fixed time per move as in a CheckerBoard engine match: S is
    added to a per-side bank each move, and `maxtime = S + (bank - S) / 2.5`. `--movetime-mode
    plain` sends `maxtime = S`; `exact` also sets `CB_EXACT_TIME`.
  - `--tc 60+0.5`: initial time + increment, packed into `info`/`moreinfo` like CheckerBoard's
    `format_time_args()`, with `maxtime` from `maxtime_for_incremental_tc()` for engines that
    ignore the packed times. Clocks start at initial + increment. Games are forfeited on time
    (`--no-time-forfeit` to disable).
  - `CB_RESET_MOVES` is set on each side's first search of a game, and the game history goes
    to engines via `enginecommand("set gamehist ...")` before every search, as in CheckerBoard.
- Adjudication: no legal moves loses; threefold repetition draws; `--no-progress 40` draws
  after 40 moves by one side and 39 by the other with no capture or man move (CheckerBoard's
  rule); `--max-plies 1000`. Engine result claims are ignored unless `--accept-draw-claims`
  (CheckerBoard ends engine-match games on a draw claim) or `--cb-claims` (CheckerBoard with
  its default early adjudication: a draw, win or loss claim ends the game after its move);
  they are always recorded (PDN tags `FirstClaim`, `ClaimsA`, `ClaimsB`, results.csv
  `first_claim`); the two options cannot be combined. `--cb-move-limit N` ends a game that
  passes N search attempts (engine move N + 1, or finding a side without a move) with result
  `*`, not scored, whatever that attempt brought (CheckerBoard: 200 with early adjudication).
  `Adjudicator` in `match/main.cpp` is the hook for endgame-database adjudication.
- Robustness: every move is validated by the referee (identified by from/to/captured set,
  so multi-jump paths are never ambiguous). Illegal moves lose. An engine that does not answer
  gets `stop` after `--stop-factor` x maxtime + `--grace` (fixed time) or its remaining clock
  (increment), and is killed `--kill-after` seconds later: loss, process restarted. A crashed
  engine loses the game and is restarted.
- `--option-a`/`--option-b TEXT`: engine commands sent after startup (`set hashsize 64`). If an
  engine rejects one (its reply starts with `reply 0`), the match does not start, so an engine
  never plays with settings other than the ones asked for. `--allow-rejected-options` prints a
  warning and plays on.
- `--sprt ELO0,ELO1[,ALPHA,BETA]`: stop early when the GSPRT decides (never before
  `--sprt-min-pairs`, default 20).
- `-c N` games in parallel (default 6; two processes each). The CheckerBoard engines here are
  single-threaded. Use fewer games than performance cores for time-based matches.

Output directory: `games/NNNNN.pdn` (one file per game), `games.pdn` (all games),
`results.csv`, `summary.txt`, and `logs/` (each engine process's stderr). The runner prints
one line per finished game with the running score.

### Statistics

The unit is the game pair (same opening, colours reversed), whose score for A is 0, 1/2, 1,
3/2 or 2: the pentanomial model. Pairing cancels most of the opening bias, which matters in
checkers, where many ballots are lopsided and most games between strong engines are draws.

- Score, W/D/L, draw rate, results by colour.
- A breakdown of complete pairs. Two draws and one win each give the same points.
  The summary distinguishes them so a forced win for each colour does not look like
  two games in which the weaker side held. An unfinished leg leaves the pair out.
- Elo = -400 log10(1/s - 1) of the mean score s; the 95% interval maps s +- 1.96 SE through
  the same formula, with SE from the variance of the pair scores. The trinomial (per-game)
  estimate is printed for comparison; it overstates confidence when pairs are correlated.
- LOS = Phi((s - 0.5) / SE).
- When every observation has the same score, the sample has no variation from which
  to estimate uncertainty. The runner omits that Elo interval and LOS. The game
  and pair summaries apply this check separately.
- GSPRT: LLR = N (s1 - s0)(2s - s0 - s1) / (2 var), with N pairs, s the mean pair score, and
  s0, s1 the scores of elo0, elo1 (normal approximation). var is the per-pair variance with two
  pseudo-pairs added, a quarter point above and below the mean: var = (N v + 2 * 0.25^2) / (N + 2),
  where v is the variance of the N pair scores. Without them a run of identical pairs would have
  variance 0. Bounds log(beta/(1-alpha)) and log((1-beta)/alpha).
- As `--help` says: with very few decisive pairs the GSPRT's error rates are not guaranteed, and a
  long run of drawn pairs can accept elo0 too easily. Use a fixed number of pairs for decisions.

## Engine port notes

- **clock()**: CheckerBoard engines time their searches with `clock()`, which is wall time on
  Windows but CPU time on POSIX. `opponents/compat/cbport.h` maps it to a monotonic wall clock.
- **Cake 1.22**: upstream disabled the endgame database on 64-bit targets because the Chinook
  db code assumes 32-bit `long` (it also passed a struct with 64-bit fields to the db). The
  patch makes `db.c` LP64-clean and re-enables it; Cake then reports DB wins in 4-piece
  endings. Its `getmove` did not write the new position back into the board (CheckerBoard
  identifies the move from the board); the patch adds that, and passes `CB_RESET_MOVES`
  through (upstream never reset its repetition history).
- **GuiNN 2.06**: the NN inference SIMD (`NeuralNet/mathSimd.h`) gets NEON versions that keep
  the AVX2 integer semantics (wrapping int16 accumulators, saturating 32-to-16 pack, ReLU);
  the x86 paths are unchanged. `build_guinn.sh` builds `nn_check`, which evaluates 4000
  positions from random games (all four game-phase nets) three ways: full evaluation,
  incremental first-layer updates as in search, and an independent scalar reference. All must
  agree exactly. On Apple silicon it also builds the original AVX2 code for x86_64 and runs it
  under Rosetta: the two builds' outputs are byte-identical. The KingsRow egdb driver is not
  available, so the egdb hook loads GuiNN's own 4-piece database (`database.jef`), as the
  standalone program does; settings are not persisted (no registry), defaults are 128 MB hash
  and book on.
- **simplech**: compiled as C++ with C linkage for the exports; its My Documents log is off.
