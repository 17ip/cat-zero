#!/usr/bin/env python3
"""Small UCI regression tests for CAT ZERO. Uses only the Python standard library."""

import os
import re
import selectors
import subprocess
import sys
import tempfile
import time


CASES = [
    {
        "name": "find mate in one",
        "fen": "7k/5K2/6Q1/8/8/8/8/8 w - - 0 1",
        "depth": 4,
        "bestmoves": {"g6g7", "g6g8", "g6h5", "g6h6"},
        "score": re.compile(r"\bscore mate 1\b"),
    },
    {
        "name": "recognize checkmate at root",
        "fen": "7k/5KQ1/8/8/8/8/8/8 b - - 0 1",
        "depth": 2,
        "bestmoves": {"0000"},
    },
    {
        "name": "recognize stalemate at root",
        "fen": "7k/5K2/6Q1/8/8/8/8/8 b - - 0 1",
        "depth": 2,
        "bestmoves": {"0000"},
    },
]


def run_case(engine, case):
    empty_tb = tempfile.TemporaryDirectory(prefix="cat-zero-syzygy-empty-")
    proc = subprocess.Popen(
        [engine],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        bufsize=0,
    )
    selector = selectors.DefaultSelector()
    selector.register(proc.stdout, selectors.EVENT_READ)
    output = []
    pending = b""
    bestmove = None
    deadline = time.monotonic() + 20.0

    try:
        commands = (
            "uci\n"
            f"setoption name SyzygyPath value {empty_tb.name}\n"
            "isready\n"
            f"position fen {case['fen']}\n"
            f"go depth {case['depth']}\n"
        ).encode("ascii")
        proc.stdin.write(commands)

        while time.monotonic() < deadline and bestmove is None:
            ready = selector.select(max(0.0, deadline - time.monotonic()))
            if not ready:
                tail = "\n".join(output[-12:])
                raise RuntimeError(f"timed out waiting for bestmove. Last engine output:\n{tail}")

            chunk = os.read(proc.stdout.fileno(), 4096)
            if not chunk:
                raise RuntimeError("engine exited before returning bestmove")
            pending += chunk

            while b"\n" in pending:
                raw, pending = pending.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").strip()
                output.append(line)
                if line.startswith("bestmove "):
                    parts = line.split()
                    bestmove = parts[1] if len(parts) > 1 else None
                    break

        if bestmove is None:
            raise RuntimeError("bestmove was not returned")
        if not any(line.startswith("option name SyzygyPath type string") for line in output):
            raise AssertionError("SyzygyPath UCI option was not advertised")
        if not any("Syzygy: no usable tablebase files found" in line for line in output):
            raise AssertionError("empty Syzygy path did not fall back cleanly")
        if bestmove not in case["bestmoves"]:
            raise AssertionError(
                f"unexpected bestmove {bestmove!r}. Output: {' | '.join(output[-12:])}"
            )

        if "score" in case and not any(case["score"].search(line) for line in output):
            raise AssertionError(
                f"expected search score was not reported. Output: {' | '.join(output[-12:])}"
            )

        print(f"PASS: {case['name']} ({bestmove})")
    finally:
        selector.close()
        if proc.poll() is None:
            try:
                proc.stdin.write(b"quit\n")
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
                proc.wait()
        empty_tb.cleanup()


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
