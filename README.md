# CAT ZERO

A UCI chess engine written from scratch in C++.

**Version 0.3.1** — a classical engine with iterative search and hand-crafted evaluation.

- Bitboards with magic move generation and legal-move verification through perft.
- Classical evaluation: material, piece-square tables, mobility, king safety, pawn structure, passed pawns, rook files, outposts, and mop-up endgames. No NNUE network is included.
- PVS alpha-beta search, iterative deepening, aspiration windows, a transposition table, null-move pruning, late-move reductions, futility/SEE pruning, quiescence search, and move-ordering heuristics.
- Multi-threaded Lazy SMP search; configure the UCI `Threads` option to use more than one thread.
- Improved handling of fixed `go movetime` searches, check evasions, FEN castling/pawn validation, and quiescence transpositions.
- UCI compatible with interfaces such as Arena, Cute Chess, Lichess-bot, and DroidFish.

## Build

Linux / macOS:

```sh
g++ -O3 -std=c++17 -pthread -o cat-zero main.cpp
```

Android Termux:

```sh
pkg install clang
clang++ -O3 -std=c++17 -pthread -o cat-zero main.cpp
```

## UCI options

| Option | Default | Meaning |
|---|---:|---|
| Hash | 16 MB | Transposition-table size |
| Threads | 1 | Number of search threads |
| Move Overhead | 50 ms | Time reserved per move |
| Clear Hash | — | Clears the transposition table |

## Tests

```sh
./cat-zero perftsuite
./cat-zero evalsym
./cat-zero bench
```

The UCI smoke test also checks startup, a depth-limited search, stopping an infinite search, and checkmate reporting.

## Strength-test note

A paired SPRT comparison against 0.3.0 used fixed `go movetime` of 0.2 seconds per move, one thread, 16 MB Hash, and random UHO openings. With hypotheses 0 Elo versus +5 Elo and alpha/beta 0.05, the run reached its 200-game cap without crossing either decision boundary. The candidate scored 57.75% (73 wins, 85 draws, 42 losses from its perspective), with an approximate match estimate of +54 Elo (reported uncertainty ±34.55 Elo). This result is **inconclusive**, not a statistical acceptance of a strength gain.

## Roadmap

- Automated evaluation-parameter tuning from self-play.
- NNUE evaluation trained from self-play data.
- Continued SPRT strength testing for future changes.
- Optional WebAssembly build for browser play.
