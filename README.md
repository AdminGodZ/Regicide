<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo/regicide-logo-white.svg">
    <source media="(prefers-color-scheme: light)" srcset="assets/logo/regicide-logo-black.svg">
    <img src="assets/logo/regicide-logo-black.svg" alt="Regicide: a dagger with a crown for a crossguard and a checkers piece for a pommel" width="150">
  </picture>
</p>

<h1 align="center">Regicide</h1>

<p align="center">
  <b>An 8×8 English checkers engine in C++26, built to one day dethrone Cake and KingsRow.</b>
</p>

<p align="center">
  <a href="https://regicide.admingod.ch">regicide.admingod.ch</a>
</p>

<p align="center">
  <img alt="C++26" src="https://img.shields.io/badge/C%2B%2B-26-000000?style=for-the-badge&logo=cplusplus&logoColor=white">
  <img alt="CMake + Ninja" src="https://img.shields.io/badge/CMake-Ninja-000000?style=for-the-badge&logo=cmake&logoColor=white">
  <img alt="NNUE" src="https://img.shields.io/badge/eval-NNUE-000000?style=for-the-badge">
  <img alt="Endgame database 2-8 pieces" src="https://img.shields.io/badge/endgame_db-2--8_pieces-000000?style=for-the-badge">
  <img alt="CheckerBoard engine" src="https://img.shields.io/badge/CheckerBoard-engine-000000?style=for-the-badge">
</p>

<p align="center">
  <a href="#quick-start">Quick start</a> ·
  <a href="#commands">Commands</a> ·
  <a href="#under-the-hood">Under the hood</a> ·
  <a href="#endgame-conversion">Endgame conversion</a> ·
  <a href="#opening-book-and-avoid-list">Opening book</a> ·
  <a href="#benchmarking">Benchmarking</a> ·
  <a href="#layout">Layout</a>
</p>

---

<table>
  <tr>
    <td width="50%" valign="top">
      <h3>♚ Search</h3>
      Iterative-deepening alpha-beta with aspiration windows, PVS, LMR, singular extensions and Lazy SMP,
      plus time management for fixed and CheckerBoard time controls.
    </td>
    <td width="50%" valign="top">
      <h3>♛ Evaluation</h3>
      NNUE (RGNN) with incremental accumulators and AVX2 / NEON SIMD, and a learned linear pattern eval (RGEV).
      Trained on its own self-play.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <h3>♜ Endgame database</h3>
      Win/draw/loss for 2–8 pieces and moves-to-conversion for 2–6, generated in-house. A conversion search
      plays won 7- and 8-piece positions out to the win instead of drawing them.
    </td>
    <td width="50%" valign="top">
      <h3>♝ Opening book</h3>
      88,344 entries, embedded at build time, plus an avoid list of moves that lost games: found by
      <code>lossprobe</code>, never played again.
    </td>
  </tr>
</table>

## Quick start

```sh
cmake -S . -B build -G Ninja      # Release, -march=native and LTO by default
cmake --build build
ctest --test-dir build            # unit and regression tests
./build/regicide
```

A build for other computers needs a fixed target CPU instead of `-march=native`: `-DREGICIDE_ARCH=x86-64-v3`
(AVX2) or `-DREGICIDE_ARCH=apple-m1`, and `-DREGICIDE_STATIC_RUNTIME=ON` to link the C++ runtime in. The release
files for Windows (the CheckerBoard DLL and the terminal program) and Linux are built this way by
[`.github/workflows/release.yml`](.github/workflows/release.yml); the macOS program is built by hand with Apple's
clang, as that file describes. The version is `project(... VERSION ...)` in `CMakeLists.txt`.

The x86-64-v3 build checks for AVX-VNNI at runtime and uses it for the first hidden layer of the network
when available. The CPU requirement stays at AVX2. To compare the AVX2 kernel on the same machine,
configure with `-DREGICIDE_ARCH=x86-64-v3 -DREGICIDE_RUNTIME_VNNI=OFF`.

## Commands

```
position startpos | position fen <FEN>   e.g. position fen W:WK14:B10,11,18,19
d                                         print board + FEN
moves / play <index>                      list / play legal moves
perft <n> / divide <n>                    move generator check
go depth <n> | movetime <ms> | nodes <n>  search; prints bestmove
help                                      all commands and options
```

Moves are written with every landing square of a capture (`move_text` in `src/movegen.hpp`), so `bestmove` and
`moves` output reads back as the same move with `play`, also where two captures share their end squares.

## Under the hood

**Search**
- Transposition table with Zobrist keys, iterative deepening with aspiration windows, principal variation search.
- Killers, history and continuation history, LMR (per engine), late-move and futility pruning, enhanced
  transposition cutoffs, singular extensions, Lazy SMP.
- Time management for fixed and CheckerBoard time controls.
- The 79-ply no-progress draw (`NO_PROGRESS_PLIES`) and repetitions are scored as draws inside the search, so the
  engine sees CheckerBoard's draw rules coming.
- `SearchResult::sound_score()`: the score as a statement about the position; a losing score from a cut-short
  iteration does not count as a proven loss. bookgen, datagen, selfplay and lossprobe use it.

**Evaluation**
- A learned linear pattern eval (RGEV) and NNUE (RGNN) with incremental accumulators and SIMD (AVX2, NEON).
- Trainer in [`tools/nnue/`](tools/nnue/README.md), self-play data from `tools/datagen.cpp`.

**Endgame database**
- WLD for 2–8 pieces and MTC for 2–6, generated by `egdb_gen`
  (see [src/egdb/README.md](src/egdb/README.md)); database play and the [conversion search](#endgame-conversion).

**Opening book**
- Opening book with avoid list, `bookgen` and `lossprobe` (see [below](#opening-book-and-avoid-list)).

**CheckerBoard**
- CheckerBoard engine library (`regicide_cb`) and a match runner that plays it against other CheckerBoard engines;
  the runner refuses to start when an engine rejects one of its options (`--allow-rejected-options` overrides).

**Not implemented yet**
- Probing KingsRow or Cake format endgame databases (8–10 pieces); Regicide uses its own database only.

## Endgame conversion

With the endgame database loaded (`set egdb <dir>`), a decided root within the database's moves-to-conversion
(MTC) tables (up to 6 pieces) is played from those tables without a search. The database has win/draw/loss values
up to 8 pieces but MTC only up to 6, so a won 7- or 8-piece root is played by a **conversion search**: only moves
that keep the database win are searched, and won and lost positions are scored by a progress eval (material,
advancement, king distance to the loser's pieces, the no-progress count) instead of being cut off as equal wins.

Before, the engine played the first winning move that did not repeat a position, and drew many such games by
repetition or the 40-move rule. In the conversion tests:

| Test | Before | Now |
|---|---:|---:|
| Sampled 3-piece wins, without MTC | 155 / 400 | **400 / 400** |
| Real 7-piece wins, 100k nodes per move | — | **199 / 200** |

See `Engine::go` and `Worker::search` in `src/search.cpp`, and
[experiments/wld-conversion/RESULTS.md](experiments/wld-conversion/RESULTS.md) for the design and measurements.

## Opening book and avoid list

The book file `src/weights/book.bin` (RGBK) is embedded at build time. The checked-in file is the current opening
book, r11f, **88,344 entries and 5 avoid entries** (1,413,600 bytes); an empty file builds an engine without a
book. At run time the book is switched off with `set book off` in the CLI or the engine command `set book 0` in
CheckerBoard and the match runner.

To test another RGBK file with the same DLL, send `set bookfile <path>` or pass
`--option-a "set bookfile C:\regicide-match\candidate.bin"` to the runner. The command returns the entry count.
`get bookfile` reports the selected path and `set bookfile builtin` restores the embedded book. The selection survives
`set book 0` and takes effect again when you enable the book. Loading a file leaves the separate `avoidfile` setting
alone. Book probes respect both the book's own exclusions and the enabled avoid list. A stored score ranks book
moves but never triggers a CheckerBoard win claim.

The book file can also carry an **avoid list**: (position, move) pairs the engine never plays at the root, unless
every legal move is on it. Book probes never return an avoided move either; positions decided by the endgame
database ignore the list. Books without avoid entries are still written as version 1; with them, version 2 (see
`src/book.hpp`).

| Where | How |
|---|---|
| CLI | `set avoidfile <path\|builtin>` (the avoid list of any book file), `set avoid 0\|1` |
| CheckerBoard DLL / match runner | The same as engine commands, e.g. `--option-a "set avoidfile C:\regicide-match\avoid.bin"`, `--option-a "set avoid 0"`. On by default (built-in list). |
| `selfplay` | `--avoida FILE --avoidb FILE` (off by default) |

### 1 · Find the losing moves

`build/lossprobe` walks each lost game from the end of the ballot; every Regicide position (forced moves skipped) is
searched twice: over all moves, then the played move alone (or, if it was the best, the other moves). The first move
whose score drops at least `--drop` (30) below the previous Regicide position's score, with an alternative at least
`--margin` (20) better, while the position was not yet lost (`--lost`, 300, or a proven loss) is blamed; otherwise
the game is reported as unclear. The run below (103 lost games from the three newest baselines, ~1,700 analysed
positions, two searches each) takes roughly 9 h with `--jobs 3` on a 24-core machine; halve `--movetime` to halve it.

```sh
cmake --build build --target lossprobe bookgen
R=results
build/lossprobe \
  --pdn $R/baseline-eb1037c-n4c/{kingsrow,kingsrow-2s,cake,guinn}/losses.pdn \
  --pdn $R/baseline-ae210fb/{kingsrow,cake,guinn}/losses.pdn \
  --pdn $R/baseline-747ab51/{kingsrow,cake,guinn}/losses.pdn \
  --movetime 30000 --threads 8 --jobs 3 --hash 1024 --egdb ~/regicide-data/egdb \
  --out avoid.bin --report report.txt
```

Regicide's side comes from the Black/White headers (`--name Regicide`, or `--side black|white`), the ballot length
from the Opening header (else `--ballot 3`). `--nodes N` / `--depth D` replace `--movetime`; `--merge old.bin` adds
the entries of an earlier avoid list. Check `report.txt` (ply, FEN, played move and score, best alternative and score,
PVs) before using the list.

### 2 · Build the book with it

`bookgen --avoid` never analyses, adds or expands avoided moves and writes them into the book; `--resume` keeps a
book's avoid entries.

```sh
build/bookgen --nodes 3000000 --expansions 20000 --threads 22 --avoid avoid.bin --out book.bin
```

### 3 · Embed it

Embed the book (or `avoid.bin` alone, for an avoid list without book moves) and rebuild:

```sh
cp book.bin src/weights/book.bin      # or: cp avoid.bin src/weights/book.bin
cmake --build build && ctest --test-dir build
build/avoid_test | head -1            # "built-in book: N entries, M avoid entries"
```

The bench signature (`regicide bench`) changes when book moves cover bench positions; an avoid-only file leaves it
unchanged unless a bench position is on the list. The expected signature is `REGICIDE_BENCH_SIGNATURE` in
`CMakeLists.txt`, checked by the ctest entry `bench_signature`; update it in the same commit.

## Benchmarking

The native Windows match runner plays Regicide against CheckerBoard DLLs, including
[Cake and KingsRow](https://edgilbert.org/EnglishCheckers/KingsRowEnglish.htm),
[GuiNN](https://3dkingdoms.com/checkers.htm) and
[Checkers System Tal](tools/README.md#checkers-system-tal-on-windows).
The [match guide](docs/CHECKERBOARD_MATCH.md) describes the reference settings.
The [exporter](tools/README.md#exporting-an-ordered-opponent-match) checks complete
ACF156 matches and prepares results and replays without publishing them.

For local development, the [opponent build scripts](tools/README.md#build) provide
Linux and macOS ports of GuiNN 2.06, Cake 1.22 and simplech.

```sh
tools/opponents/build_all.sh
build/tools/match -a build/opponents/cake/cake.dylib -b build/opponents/guinn/guinn.dylib --movetime 0.2
```

Measured results and what they support are collected in [docs/EVIDENCE.md](docs/EVIDENCE.md).

## Layout

| File | Purpose |
|---|---|
| `src/types.hpp` | 32-bit bitboard, diagonal shifts, PDN square mapping |
| `src/position.*` | Board state, PDN FEN, make move |
| `src/movegen.*` | Legal moves: compulsory captures, multi-jumps, crowning ends the move |
| `src/perft.*` | Node counting for move generation tests |
| `src/eval.*` | Learned linear pattern eval (RGEV weights), hand-crafted fallback, evaluator dispatch |
| `src/nnue.*` | NNUE inference (RGNN nets): quantised forward pass, incremental accumulators |
| `tools/nnue/` | PyTorch NNUE trainer and export check, see [tools/nnue/README.md](tools/nnue/README.md) |
| `src/search.*` | Iterative-deepening alpha-beta search, time management, database play and the conversion search |
| `src/egdb/` | Endgame database: generator, compressed storage and probes, see [src/egdb/README.md](src/egdb/README.md) |
| `src/book.*` | Opening book and avoid list (RGBK), embedded from `src/weights/book.bin` |
| `tools/bookgen.cpp` | Opening book generator (best-first drop-out expansion) |
| `tools/lossprobe.cpp` | Lost-game analysis: blames the losing move, writes an avoid list |
| `assets/logo/` | The Regicide logo as SVG, for light and dark backgrounds |
| `site/` | The homepage, [regicide.admingod.ch](https://regicide.admingod.ch): Astro, deployed by Vercel from master (see [site/README.md](site/README.md)) |

Square indices are 0..31 with 0 = a1; PDN numbering (1 = b8, 32 = g1) is used for all I/O.

## License

Regicide is free software under the [MIT license](LICENSE).

---

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo/regicide-logo-white.svg">
    <img src="assets/logo/regicide-logo-black.svg" alt="" width="40">
  </picture>
  <br>
  <sub><i>The king is dead. Long live the engine.</i></sub>
</p>
