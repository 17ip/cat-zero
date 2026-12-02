# CAT ZERO

A UCI chess engine written from scratch in C++.

**Version 0.3** - strong classical engine:

- Bitboards with magic move generation, fully legal moves (verified with perft)
- Evaluation: material, piece-square tables, mobility, king safety, pawn structure,
  passed pawns, rook files, outposts, mop-up endgames
- Search: PVS alpha-beta, iterative deepening, aspiration windows, transposition table (2-way buckets),
  null-move pruning, late move reductions, futility / SEE pruning, static exchange evaluation,
  killer / counter-move / continuation history, internal iterative reduction
- Multi-threaded search (Lazy SMP): set the UCI option `Threads`
- UCI protocol (Arena, Cute Chess, Lichess-bot, DroidFish, ...)

## Build

Linux / macOS:

    g++ -O3 -std=c++17 -pthread -o cat-zero main.cpp

Termux (Android):

    pkg install clang
    clang++ -O3 -std=c++17 -pthread -o cat-zero main.cpp

## UCI options

| Option | Default | Meaning |
|---|---|---|
| Hash | 16 | transposition table size in MB |
| Threads | 1 | number of search threads |
| Move Overhead | 50 | milliseconds kept in reserve per move |
| Clear Hash | - | clears the transposition table |

## Test

    ./cat-zero perftsuite   # move generator must match the known node counts
    ./cat-zero evalsym      # evaluation must be colour-symmetric
    ./cat-zero bench        # fixed search, prints nodes and nodes/second

## Roadmap

1. Automatic parameter tuning from self-play (GitHub Actions)
2. A neural network evaluation (NNUE) trained on our own self-play games
3. Strength tests against other engines with SPRT
4. WebAssembly build for the website
