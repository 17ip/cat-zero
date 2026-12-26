#!/usr/bin/env python3
"""Download selected Syzygy tablebase files from the Lichess tablebase mirror.

The large tablebase files are deliberately stored outside Git and are ignored by
this repository. By default this downloads only KQvK WDL+DTZ as a small starter
set and as a known-good smoke-test dataset.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

BASE = "https://tablebase.lichess.ovh/tables/standard"
VALID_TABLE = re.compile(r"^[KQRBNP]+v[KQRBNP]+$", re.IGNORECASE)


def download(url: str, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.exists() and destination.stat().st_size > 0:
        print(f"Already present, skipping: {destination.name}")
        return

    request = urllib.request.Request(
        url, headers={"User-Agent": "CAT-ZERO-Syzygy-Downloader/1.0"}
    )
    temp_name = None
    try:
        with urllib.request.urlopen(request, timeout=60) as response:
            total = response.headers.get("Content-Length")
            total_text = f" ({int(total):,} bytes)" if total and total.isdigit() else ""
            print(f"Downloading {destination.name}{total_text}")
            with tempfile.NamedTemporaryFile(
                mode="wb", dir=destination.parent, delete=False
            ) as output:
                temp_name = output.name
                downloaded = 0
                while True:
                    chunk = response.read(1024 * 1024)
                    if not chunk:
                        break
                    output.write(chunk)
                    downloaded += len(chunk)
        if downloaded == 0:
            raise RuntimeError("server returned an empty file")
        os.replace(temp_name, destination)
        temp_name = None
        print(f"Saved {destination} ({downloaded:,} bytes)")
    except (urllib.error.URLError, TimeoutError, OSError, RuntimeError) as exc:
        if temp_name:
            try:
                os.unlink(temp_name)
            except OSError:
                pass
        raise RuntimeError(f"Could not download {url}: {exc}") from exc


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Download optional Syzygy .rtbw/.rtbz files outside Git."
    )
    parser.add_argument(
        "--dir", default="syzygy",
        help="destination directory (default: ./syzygy; ignored by Git)"
    )
    parser.add_argument(
        "--table", action="append", dest="tables",
        help="table name without extension, e.g. KQvK; repeat to add tables. "
             "Default: KQvK"
    )
    parser.add_argument(
        "--format", choices=("both", "wdl", "dtz"), default="both",
        help="download WDL (.rtbw), DTZ (.rtbz), or both (default: both)"
    )
    parser.add_argument(
        "--max-pieces", choices=("3-4-5",), default="3-4-5",
        help="Lichess tablebase family used by this downloader (default: 3-4-5)"
    )
    args = parser.parse_args()

    tables = args.tables or ["KQvK"]
    for table in tables:
        if not VALID_TABLE.fullmatch(table):
            parser.error(f"invalid table name: {table!r}")

    root = Path(args.dir).expanduser()
    formats = []
    if args.format in ("both", "wdl"):
        formats.append(("wdl", ".rtbw"))
    if args.format in ("both", "dtz"):
        formats.append(("dtz", ".rtbz"))

    try:
        for table in tables:
            for family, extension in formats:
                url = f"{BASE}/3-4-5-{family}/{table}{extension}"
                download(url, root / f"{table}{extension}")
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    print()
    print("Done. Set the engine option to this directory:")
    print(f"  setoption name SyzygyPath value {root.resolve()}")
    print("  isready")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
