#!/usr/bin/env python3
"""Paired UCI match: null-move verification enabled vs disabled."""
import argparse
import json
import random
from pathlib import Path

import chess
import chess.engine
import chess.pgn

def opening(seed, plies=8):
    rng = random.Random(seed)
    board = chess.Board()
    for _ in range(plies):
        moves = list(board.legal_moves)
        if not moves or board.is_game_over():
            break
        board.push(rng.choice(moves))
    return board

def play_game(enabled, disabled, enabled_white, seed, movetime, max_plies):
    board = opening(seed)
    game = chess.pgn.Game()
    game.setup(board)
    game.headers["Event"] = "CAT ZERO Null Move Verification Ablation"
    game.headers["White"] = "NMP_VERIFY_ON" if enabled_white else "NMP_VERIFY_OFF"
    game.headers["Black"] = "NMP_VERIFY_OFF" if enabled_white else "NMP_VERIFY_ON"
    game.headers["OpeningSeed"] = str(seed)
    game.headers["TimeControl"] = f"{movetime}+0"
    node = game
    engines = {chess.WHITE: enabled if enabled_white else disabled,
               chess.BLACK: disabled if enabled_white else enabled}
    for _ in range(max_plies):
        if board.is_game_over(claim_draw=True):
            break
        engine = engines[board.turn]
        result = engine.play(board, chess.engine.Limit(time=movetime))
        if result.move not in board.legal_moves:
            raise RuntimeError(f"Illegal move from engine: {result.move} in {board.fen()}")
        board.push(result.move)
        node = node.add_variation(result.move)
    outcome = board.outcome(claim_draw=True)
    if outcome is None:
        game.headers["Result"] = "1/2-1/2"
        game.headers["Termination"] = "Ply limit"
        score = 0.5
    else:
        game.headers["Result"] = outcome.result()
        game.headers["Termination"] = outcome.termination.name
        score = 1.0 if outcome.winner == (chess.WHITE if enabled_white else chess.BLACK) else (0.5 if outcome.winner is None else 0.0)
    game.headers["FinalFEN"] = board.fen()
    return game, score

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--on", required=True)
    ap.add_argument("--off", required=True)
    ap.add_argument("--pairs", type=int, default=100)
    ap.add_argument("--movetime", type=float, default=0.10)
    ap.add_argument("--max-plies", type=int, default=160)
    ap.add_argument("--seed", type=int, default=20261224)
    ap.add_argument("--out", default="null-move-ablation.pgn")
    args = ap.parse_args()

    on = chess.engine.SimpleEngine.popen_uci(args.on)
    off = chess.engine.SimpleEngine.popen_uci(args.off)
    for engine in (on, off):
        engine.configure({"Threads": 1, "Hash": 16})
    scores = []
    try:
        with open(args.out, "w", encoding="utf-8") as pgn:
            for pair in range(args.pairs):
                seed = args.seed + pair
                g1, s1 = play_game(on, off, True, seed, args.movetime, args.max_plies)
                g2, s2 = play_game(on, off, False, seed, args.movetime, args.max_plies)
                scores.extend((s1, s2))
                pgn.write(str(g1) + "\n\n" + str(g2) + "\n\n")
                if (pair + 1) % 10 == 0:
                    points = sum(scores)
                    print(f"Pairs {pair+1}/{args.pairs}: verify-on {points:.1f}/{len(scores)} ({100*points/len(scores):.1f}%)", flush=True)
    finally:
        on.quit()
        off.quit()

    points = sum(scores)
    result = {"pairs": args.pairs, "games": len(scores), "verify_on_points": points,
              "score_pct": 100.0 * points / len(scores), "wins_as_white_and_black_paired": True,
              "movetime_seconds": args.movetime, "max_plies": args.max_plies}
    Path("null-move-ablation.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))

if __name__ == "__main__":
    main()
