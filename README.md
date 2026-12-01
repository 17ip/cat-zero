# CAT ZERO

A UCI chess engine written from scratch in C++.

**Version 0.1** - the foundation:

- Bitboards and fully legal move generation (verified with perft)
- Alpha-beta search (PVS), iterative deepening, aspiration windows
- Transposition table, null-move pruning, late move reductions, futility pruning
- Killer moves, history heuristic, quiescence search
- Tapered piece-square evaluation
- UCI protocol (works with Arena, Cute Chess, Lichess-bot, DroidFish, ...)

## Build

Linux / macOS:

    g++ -O3 -std=c++17 -pthread -o cat-zero main.cpp

Termux (Android):

    pkg install clang
    clang++ -O3 -std=c++17 -pthread -o cat-zero main.cpp

## Test

    ./cat-zero perftsuite   # move generator must match the known node counts
    ./cat-zero bench        # fixed search, prints nodes and nodes/second

## Use

Run `./cat-zero` and talk UCI, or load it as an engine in any chess GUI.
Extra commands: `d` (show board), `eval`, `perft N`, `go perft N`, `bench [depth]`.

## Roadmap

1. Magic bitboards and faster move generation
2. Better evaluation, then a neural network (NNUE) trained on our own self-play games
3. Multi-threaded search (Lazy SMP)
4. Strength testing against other engines with SPRT
5. WebAssembly build for the website, Android build
