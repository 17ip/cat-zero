#!/usr/bin/env python3
"""Exercise Fathom against real, downloaded Syzygy WDL and DTZ files."""

import os
import selectors
import subprocess
import sys
import time


POSITIONS = [
    ("white to move in KQvK", "k7/8/1QK5/8/8/8/8/8 w - - 0 1"),
    ("black to move in KQvK", "8/8/8/8/8/1qk5/8/K7 b - - 0 1"),
]


def run_position(engine, tablebase_dir, name, fen):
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
            f"setoption name SyzygyPath value {tablebase_dir}\n"
            "isready\n"
            f"position fen {fen}\n"
            "go depth 2\n"
        ).encode("ascii")
        proc.stdin.write(commands)

        while time.monotonic() < deadline and bestmove is None:
            ready = selector.select(max(0.0, deadline - time.monotonic()))
            if not ready:
                raise RuntimeError(
                    f"{name}: timed out. Last output: {' | '.join(output[-15:])}"
                )
            chunk = os.read(proc.stdout.fileno(), 4096)
            if not chunk:
                raise RuntimeError(f"{name}: engine exited before bestmove")
            pending += chunk
            while b"\n" in pending:
                raw, pending = pending.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").strip()
                output.append(line)
                if line.startswith("bestmove "):
                    parts = line.split()
                    bestmove = parts[1] if len(parts) > 1 else None
                    break

        if bestmove in (None, "0000"):
            raise AssertionError(f"{name}: no legal tablebase move. Output: {output[-15:]}")
        if not any("Syzygy ready: up to 3 pieces" in line for line in output):
            raise AssertionError(f"{name}: Fathom did not initialize. Output: {output[-15:]}")
        if not any("Syzygy root hit: WDL win, DTZ" in line for line in output):
            raise AssertionError(f"{name}: root DTZ probe did not hit. Output: {output[-15:]}")

        print(f"PASS: {name}, Syzygy DTZ root hit, bestmove {bestmove}")
    finally:
        selector.close()
        if proc.poll() is None:
            try:
                proc.stdin.write(b"quit\n")
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
                proc.wait()


def main():
    if len(sys.argv) != 3:
        print(
            "usage: python3 tests/syzygy_regression.py ./cat-zero TABLEBASE_DIR",
            file=sys.stderr,
        )
        return 2

    engine, tablebase_dir = sys.argv[1:]
    required = ("KQvK.rtbw", "KQvK.rtbz")
    missing = [name for name in required if not os.path.isfile(os.path.join(tablebase_dir, name))]
    if missing:
        print(f"missing Syzygy test files: {', '.join(missing)}", file=sys.stderr)
        return 2

    try:
        for name, fen in POSITIONS:
            run_position(engine, tablebase_dir, name, fen)
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1

    print(f"All {len(POSITIONS)} real Syzygy integration tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
