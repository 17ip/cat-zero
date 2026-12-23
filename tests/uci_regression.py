#!/usr/bin/env python3
"""Small UCI regression tests for CAT ZERO. Uses only the Python standard library."""

import re
import selectors
import subprocess
import sys
import time


CASES = [
    {
        "name": "find mate in one",
        "fen": "7k/5K2/6Q1/8/8/8/8/8 w - - 0 1",
        "depth": 4,
        "bestmoves": {"g6g7", "g6g8"},
        "score": re.compile(r"\bscore mate 1\b"),
    },
    {
        "name": "recognize checkmate at root",
        "fen": "7k/5KQ2/8/8/8/8/8/8 b - - 0 1",
        "depth": 2,
        "bestmoves": {"0000"},
        "score": re.compile(r"\bscore mate -?0\b"),
    },
    {
        "name": "recognize stalemate at root",
        "fen": "7k/5K2/6Q1/8/8/8/8/8 b - - 0 1",
        "depth": 2,
        "bestmoves": {"0000"},
        "score": re.compile(r"\bscore cp 0\b"),
    },
]


def run_case(engine, case):
    proc = subprocess.Popen(
        [engine],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    selector = selectors.DefaultSelector()
    selector.register(proc.stdout, selectors.EVENT_READ)
    output = []
    bestmove = None
    deadline = time.monotonic() + 20.0

    try:
        proc.stdin.write(
            "uci\nisready\n"
            f"position fen {case['fen']}\n"
            f"go depth {case['depth']}\n"
        )
        proc.stdin.flush()

        while time.monotonic() < deadline:
            ready = selector.select(max(0.0, deadline - time.monotonic()))
            if not ready:
                raise RuntimeError("timed out waiting for bestmove")
            line = proc.stdout.readline()
            if not line:
                raise RuntimeError("engine exited before returning bestmove")
            line = line.strip()
            output.append(line)
            if line.startswith("bestmove "):
                parts = line.split()
                bestmove = parts[1] if len(parts) > 1 else None
                break

        if bestmove is None:
            raise RuntimeError("bestmove was not returned")
        if bestmove not in case["bestmoves"]:
            raise AssertionError(f"unexpected bestmove {bestmove!r}")

        if "score" in case and not any(case["score"].search(line) for line in output):
            raise AssertionError("expected search score was not reported")

        print(f"PASS: {case['name']} ({bestmove})")
    finally:
        selector.close()
        if proc.poll() is None:
            try:
                proc.stdin.write("quit\n")
                proc.stdin.flush()
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
                proc.wait()


def main():
    if len(sys.argv) != 2:
        print("usage: python3 tests/uci_regression.py ./cat-zero", file=sys.stderr)
        return 2

    engine = sys.argv[1]
    try:
        for case in CASES:
            run_case(engine, case)
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"All {len(CASES)} UCI regression tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
