#!/usr/bin/env bash
# Play a paired self-play match with Cute Chess. Requires cutechess-cli.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
engine="${ENGINE:-$root/freebuff-knight}"
cutechess="${CUTECHESS:-cutechess-cli}"
rounds="${ROUNDS:-2}"
tc="${TC:-180+0}"
concurrency="${CONCURRENCY:-1}"
pgn="${PGN_OUT:-${TMPDIR:-/tmp}/freebuff-knight-match.pgn}"

if [[ ! -x "$engine" ]]; then
    echo "Engine is not built: $engine (run make first)" >&2
    exit 2
fi
if ! command -v "$cutechess" >/dev/null 2>&1; then
    echo "cutechess-cli was not found. Set CUTECHESS to its full path." >&2
    exit 2
fi

"$cutechess" \
    -engine name=FreebuffKnight cmd="$engine" proto=uci \
    -engine name=FreebuffKnightRival cmd="$engine" proto=uci \
    -each tc="$tc" -rounds "$rounds" -repeat -concurrency "$concurrency" \
    -pgnout "$pgn" fi -recover
echo "PGN saved to $pgn"
