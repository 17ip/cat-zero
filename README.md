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
g++ -O3 -std=c++17 -pthread -o cat-zero main.cpp
```

Android Termux:

```sh
pkg install clang
clang++ -O3 -std=c++17 -pthread -o cat-zero main.cpp
```

## UCI options

| Option | Default | Maximum / Meaning |
|---|---:|---|
| Hash | 16 MB | Up to 2048 MB |
| Threads | 1 | Up to 64 search threads |
| Move Overhead | 50 ms | Time reserved per move |
| Clear Hash | — | Clears the transposition table |

## Tests

```sh
./cat-zero perftsuite
./cat-zero searchsuite
./cat-zero evalsym
./cat-zero bench
python3 tests/uci_regression.py ./cat-zero
```

The UCI regression test checks startup, a depth-limited best move, mate-in-one search, and checkmate/stalemate responses.

## Strength-test note

The candidate source that became 0.3.2 was compared against 0.3.1 in a paired SPRT run using 0.2 seconds per move, one thread, 16 MB Hash, and UHO openings. At the 200-game cap it scored 53.00% (65 wins, 82 draws, 53 losses), with an estimated +20.87 Elo (reported uncertainty ±35.73). The LLR was 0.28, between the decision boundaries −2.94 and +2.94. The result is **inconclusive** and does not establish that 0.3.2 is stronger.

## Roadmap

- Automated evaluation-parameter tuning from self-play.
- NNUE evaluation trained from self-play data.
- Continued SPRT strength testing for future changes.
- Optional WebAssembly build for browser play.


## Experimental king-safety evaluation

The `experiment/stockfish-inspired-king-safety` branch adds a Stockfish-inspired king-danger model to the handcrafted evaluation. It considers weak squares in the king zone, multiply-attacked squares, and the concentration of enemy attackers. This is an experimental port of evaluation concepts, not copied Stockfish source code.

The change passes the CI build, perft, search, evaluation-symmetry, and UCI regression suites. Playing-strength impact is not yet established; the branch includes a paired 200-game ablation workflow against the `dev/fen-parser-hardening` baseline.


## King shelter refinement experiment

Branch: `experiment/king-shelter-refinement`.

This experiment starts from the Stockfish-inspired king-safety candidate and refines the middlegame pawn-shelter score:
- missing shelter pawns carry a slightly smaller penalty;
- distant shelter pawns are penalized by their distance from the king;
- enemy pawns directly attacking a shelter pawn add a capped, modest penalty.

The new term is intentionally static and conservative. It does not replace tactical search or claim that a challenged pawn is necessarily lost. The dedicated A/B workflow compares this branch against `experiment/stockfish-inspired-king-safety` over 200 paired games at 3+0.1, Hash 16, one thread.

Status: experimental. Do not merge based on build success alone; inspect the paired-game score and PGN first.
