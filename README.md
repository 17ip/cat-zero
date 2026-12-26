# CAT ZERO

A UCI chess engine written from scratch in C++.

**Version 0.3.2** — a classical engine with iterative search and hand-crafted evaluation. This release is an experimental engine update; its strength comparison against 0.3.1 was inconclusive.

- Bitboards with magic move generation, legal-move verification through perft, and a classical evaluation based on material, piece-square tables, mobility, king safety, pawn structure, passed pawns, rook files, outposts, and mop-up endgames. No NNUE network is included.
- PVS alpha-beta search, iterative deepening, aspiration windows, a transposition table, null-move pruning, late-move reductions, futility/SEE pruning, quiescence search, move-ordering heuristics, and multi-threaded Lazy SMP.
- Additional FEN validation, selected theoretical endgame-draw recognition, improved fifty-move/qsearch handling, and guarded transposition-table allocation.
- UCI-compatible with interfaces such as Arena, Cute Chess, Lichess-bot, and DroidFish.

## Build

Linux / macOS:

```sh
g++ -O3 -std=c++17 -pthread -mpopcnt -Ithird_party/fathom -o cat-zero main.cpp third_party/fathom/tbprobe.c
```

Android Termux:

```sh
pkg install clang
clang++ -O3 -std=c++17 -pthread -mpopcnt -Ithird_party/fathom -o cat-zero main.cpp third_party/fathom/tbprobe.c
```

## UCI options

| Option | Default | Maximum / Meaning |
|---|---:|---|
| Hash | 16 MB | Up to 2048 MB |
| Threads | 1 | Up to 64 search threads |
| Move Overhead | 50 ms | Time reserved per move |
| SyzygyPath | <empty> | Folder path(s) containing Syzygy .rtbw / .rtbz files |
| Clear Hash | — | Clears the transposition table |

### Syzygy tablebases

CAT ZERO uses the Fathom Syzygy probe library. Set the UCI option to the directory containing your tablebase files:

```text
setoption name SyzygyPath value /path/to/syzygy
isready
```

Fathom can probe positions up to seven pieces when the corresponding files are present. At the root, CAT ZERO uses DTZ probing to select a tablebase move while accounting for the fifty-move clock. During search it uses the thread-safe WDL probe only when the half-move clock is zero and castling rights are absent; cursed wins and blessed losses are scored as draws. Positions that cannot be probed continue through the normal search and the existing KPK/KBNK fallback logic. No tablebase data files are included in this repository; provide your own .rtbw and .rtbz files and configure SyzygyPath.


#### Download a small starter set (optional)

The engine binary and Fathom reader stay small; Syzygy data is downloaded separately, just as it is with Stockfish. The repository does **not** bundle the multi-gigabyte tablebase collection.

Python 3 is enough to download a small, known-good KQvK starter set (one WDL file and one DTZ file):

Linux / macOS:
```sh
python3 scripts/download_syzygy.py
```

Android Termux:
```sh
pkg install python
python scripts/download_syzygy.py
```

This creates a local `syzygy/` folder, ignored by Git, and prints the exact `SyzygyPath` command. To add more table pairs, repeat `--table` with table names available in the Lichess 3-4-5 tablebase collection, for example:

```sh
python3 scripts/download_syzygy.py --table KQvK --table KRvK
```

You can download only one file family with `--format wdl` or `--format dtz`, or choose a different destination with `--dir /path/to/tablebases`. The default is intentionally small; downloading every 3-4-5 table can consume substantial storage and bandwidth. The downloader skips files already present and writes downloads atomically so interrupted transfers do not leave partial table files.

Fathom source and its MIT license are vendored in third_party/fathom/ from https://github.com/jdart1/Fathom. Its license and upstream copyright notices are retained. tbprobe.c includes tbchess.c and stdendian.h directly, so keep all three source/header files together; only tbprobe.c is passed to the compiler.

## Tests

```sh
./cat-zero perftsuite
./cat-zero searchsuite
./cat-zero evalsym
./cat-zero bench
python3 tests/uci_regression.py ./cat-zero
python3 tests/syzygy_regression.py ./cat-zero /path/to/syzygy
```

The UCI regression test checks startup, a depth-limited best move, mate-in-one search, and checkmate/stalemate responses. The Syzygy regression test requires the KQvK `.rtbw` and `.rtbz` files and verifies DTZ root probing for both sides to move plus WDL probing inside search after a capture. CI downloads only these small test tables temporarily; no tablebase data is committed to the repository.

## Strength-test note

The candidate source that became 0.3.2 was compared against 0.3.1 in a paired SPRT run using 0.2 seconds per move, one thread, 16 MB Hash, and UHO openings. At the 200-game cap it scored 53.00% (65 wins, 82 draws, 53 losses), with an estimated +20.87 Elo (reported uncertainty ±35.73). The LLR was 0.28, between the decision boundaries −2.94 and +2.94. The result is **inconclusive** and does not establish that 0.3.2 is stronger.

## Roadmap

- Automated evaluation-parameter tuning from self-play.
- NNUE evaluation trained from self-play data.
- Continued SPRT strength testing for future changes.
- Optional WebAssembly build for browser play.

## Experimental KPK and KBNK endgame knowledge

The `experiment/kpk-kbn-endgames` branch adds two endgame-specific features:

- **KPK WDL table:** a generated king-and-pawn-versus-king win/draw table, normalized across colours and files. The search still enforces the fifty-move rule; this is a theoretical WDL table, not a DTZ/FIDE-claim tablebase.
- **KBNK corner guidance:** a lightweight evaluation guide that drives the bare king toward a corner matching the bishop's square colour. It is not an exact mate solver.

The search correctness suite exhaustively checks every legal KPK table state against its legal successor choices, then checks representative wins, draws, colour normalization, file reflection, and KBNK scoring. These changes remain experimental until the CI run and code review complete.
The branch also fixes a root-node fifty-move-rule omission. The regression suite checks that a KPK win is adjudicated as a draw at 100 half-moves, while checkmate still takes precedence.
