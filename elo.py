#!/usr/bin/env python3
"""Estimate CAT ZERO's rating from fastchess PGN files named games_<level>.pgn.

Each file holds games between CATZERO and Stockfish limited to UCI_Elo = <level>.
Usage: python3 elo.py            (reads games_*.pgn in the current folder)
"""
import glob
import math
import os
import re

ENGINE = "CATZERO"


def elo_from_score(s):
    s = min(max(s, 0.001), 0.999)
    return -400.0 * math.log10(1.0 / s - 1.0)


def read_results(path):
    """Returns (wins, draws, losses) from CATZERO's point of view."""
    text = open(path, encoding="utf-8", errors="ignore").read()
    w = d = l = 0
    for chunk in text.split('[Event "')[1:]:
        mw = re.search(r'\[White "([^"]*)"\]', chunk)
        mr = re.search(r'\[Result "([^"]*)"\]', chunk)
        if not mw or not mr:
            continue
        white_is_us = mw.group(1) == ENGINE
        res = mr.group(1)
        if res == "1/2-1/2":
            d += 1
        elif res == "1-0":
            w, l = w + white_is_us, l + (not white_is_us)
        elif res == "0-1":
            w, l = w + (not white_is_us), l + white_is_us
    return w, d, l


def analyse(level, w, d, l):
    n = w + d + l
    s = (w + 0.5 * d) / n
    var = (w * (1 - s) ** 2 + d * (0.5 - s) ** 2 + l * s ** 2) / n
    se = math.sqrt(var / n)
    diff = elo_from_score(s)
    lo = elo_from_score(s - 1.96 * se)
    hi = elo_from_score(s + 1.96 * se)
    return {"level": level, "n": n, "w": w, "d": d, "l": l, "score": s,
            "diff": diff, "lo": lo, "hi": hi, "est": level + diff}


def main():
    rows = []
    for path in sorted(glob.glob("games_*.pgn")):
        m = re.search(r"games_(\d+)\.pgn$", path)
        if not m:
            continue
        w, d, l = read_results(path)
        if w + d + l:
            rows.append(analyse(int(m.group(1)), w, d, l))
    if not rows:
        print("No finished games found.")
        return

    lines = ["| Stockfish level | Games | W-D-L | Score | Elo diff (95%) | CAT ZERO estimate |",
             "|---|---|---|---|---|---|"]
    for r in rows:
        lines.append("| %d | %d | %d-%d-%d | %.1f%% | %+.0f (%+.0f .. %+.0f) | %.0f |" % (
            r["level"], r["n"], r["w"], r["d"], r["l"], 100 * r["score"],
            r["diff"], r["lo"], r["hi"], r["est"]))

    usable = [r for r in rows if 0.1 < r["score"] < 0.9] or rows
    total = sum(r["n"] for r in usable)
    estimate = sum(r["est"] * r["n"] for r in usable) / total
    lines.append("")
    lines.append("**Estimated CAT ZERO strength: about %.0f Elo** "
                 "(on Stockfish's UCI_Elo scale, at this time control; approximate)." % estimate)
    report = "\n".join(lines)
    print(report)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write("## CAT ZERO strength test\n\n" + report + "\n")


if __name__ == "__main__":
    main()
