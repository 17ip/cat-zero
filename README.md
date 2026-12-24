# CAT ZERO

A UCI chess engine written from scratch in C++.

**Version 0.3.3** — a classical engine with iterative search and hand-crafted evaluation. This is an experimental development version; strength changes must be validated with controlled match testing before being treated as improvements.

- Bitboards with magic move generation, legal-move verification through perft, and a classical evaluation based on material, piece-square tables, mobility, king safety, pawn structure, passed pawns, rook files, outposts, and mop-up endgames. No NNUE network is included.
- PVS alpha-beta search, iterative deepening, aspiration windows, a transposition table, null-move pruning, late-move reductions, futility/SEE pruning, quiescence search, move-ordering heuristics, and multi-threaded Lazy SMP.
- Additional FEN validation, selected theoretical endgame-draw recognition, improved fifty-move/qsearch handling, and guarded transposition-table allocation.
- UCI-compatible with interfaces such as Arena, Cute Chess, Lichess-bot, and DroidFish.

## Beta feature: K+B+N vs K corner guidance

**Status: BETA / experimental. Not yet strength-validated.**

The evaluation currently includes an experimental bonus intended to guide the defending king toward a mating corner whose square colour matches the attacking bishop in king-and-bishop-and-knight versus lone-king endings.

- The feature is restricted to the recognized K+B+N vs K material configuration.
- It evaluates the defending king's distance to a suitable corner and applies a positional bonus.
- The current regression test checks the expected bonus for a correct-colour corner and zero for the opposite-colour corner.
- Passing this regression test confirms the implemented rule behaves as intended in those test positions. It does **not** prove the engine finds the theoretical forced mate reliably, nor that playing strength or Elo has improved.

Keep this feature marked **BETA** until it has been tested on a dedicated suite of legal K+B+N vs K positions and compared in paired engine matches against the pre-feature baseline. Do not treat the evaluation bonus as a tablebase or a proof of checkmate.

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

- Dedicated theoretical-endgame test positions and practical conversion tests.
- Automated evaluation-parameter tuning from self-play.
- NNUE evaluation trained from self-play data.
- Continued SPRT strength testing for future changes.
- Optional WebAssembly build for browser play.
