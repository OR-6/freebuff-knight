# Freebuff Knight

Freebuff Knight is an original, single-threaded chess engine written in C++17. It speaks UCI over stdin and stdout, runs without network access, and uses its own move generator, search, evaluation, and small opening book. It does not wrap Stockfish, Lc0, another engine, or an external AI service.

## Build and run

Build with a C++17 compiler and `make` (macOS, Linux, or WSL):

```sh
make
./freebuff-knight
```

Send UCI commands on stdin and read replies on stdout:

```text
uci
isready
ucinewgame
position startpos moves e2e4 e7e5
go wtime 180000 btime 180000 winc 0 binc 0
```

The engine always flushes a complete reply line. `bestmove 0000` is returned when there is no legal move. Supported `go` controls include `wtime`, `btime`, `winc`, `binc`, `movetime`, `movestogo`, `depth`, `nodes`, `searchmoves`, and `infinite`, plus `stop` and `quit`. Output includes `info` lines for search progress.

## Cute Chess

Cute Chess 1.5.1 is not packaged in Homebrew. Build `cutechess-cli` from source once, following the official guide: <https://github.com/cutechess/cutechess/wiki/Building-from-source>. On macOS, install `cmake`, `qtbase`, `qtsvg`, and `qt5compat` with Homebrew.

Register `freebuff-knight` as a UCI engine in Cute Chess and choose the tournament clock. For a command-line paired match (180 seconds per side, no increment; each opening is played once per color):

```sh
CUTECHESS=/path/to/cutechess-cli TC=180+0 ROUNDS=2 tests/cutechess_match.sh
```

Cute Chess ends a game on an illegal move or a clock loss; check the PGN and match output for the result. `PGN_OUT`, `ENGINE`, `TC`, `ROUNDS`, and `CONCURRENCY` can be changed through the environment. No opening book file or engine options are required.

## Docker

```sh
docker build -t freebuff-knight .
docker run --rm -i --network none --cpus 1 --memory 512m freebuff-knight
```

The runtime image is `debian:bookworm-slim`; the build stage uses the same Debian release (`gcc:13-bookworm`) and links the C++ runtime statically. It runs as an unprivileged user and launches the engine directly through `CMD`, so Cute Chess can talk to it over stdin and stdout. It was checked with one CPU, 512 MB of memory, and networking disabled.

Cute Chess can also launch the container directly as an engine:

```sh
cutechess-cli \
  -engine name=DockerBot cmd=docker \
    arg=run arg=--rm arg=-i arg=--network arg=none \
    arg=--cpus arg=1 arg=--memory arg=512m arg=freebuff-knight proto=uci \
  -engine name=Rival cmd=/path/to/rival proto=uci \
  -each tc=180+0 -rounds 2 -repeat -concurrency 1 -recover
```

## Repeatable checks

```sh
make test
```

`make test` uses only a C++17 compiler and Python 3 (standard library):

- C++ perft counts on published positions, plus checks for castling, en passant, pinned pieces, promotion, FEN validation, checkmate, and stalemate.
- Opening-book legality and self-play.
- UCI handshake, position updates, illegal commands, restricted moves, terminal positions, asynchronous `isready`/`stop`, finite move time, short clocks on both colours, and the full three-minute clock.

`tests/cutechess_match.sh` is an optional longer check. It requires a built `cutechess-cli`.

## Tournament pre-flight check

The repository includes `validate_bot.py`, the supplied tournament checker. It tests the Docker image with no network, one CPU, 512 MB of memory, a 64-process limit, and a read-only filesystem:

```sh
docker build -t my-chess-bot .
python3 validate_bot.py my-chess-bot
```

The check covers the UCI handshake, `isready`, a move after `e2e4 e7e5`, a FEN position with promotion, move formatting, and clean shutdown.

## How it plays

- **Legal move generator:** all legal moves, including castling through safe squares, en passant, underpromotion, and king-safety checks.
- **Iterative deepening search:** principal-variation search, alpha-beta cutoffs, null-move pruning, late-move reductions, reverse futility pruning, quiescence search for captures and checks, and move ordering with a transposition cache, capture scores, killers, and history.
- **History-safe cache:** cached scores are trusted only immediately after a pawn move or capture, when earlier history cannot affect repetition. Repetition and fifty-move draws are checked directly against the real game path.
- **Evaluation:** tapered material and piece-square values, passed, doubled, isolated, and connected pawns, the bishop pair, rooks on open files, and middlegame king shelter.
- **Opening book:** a small original repertoire (180 positions, with sound central first moves and replies for both colours) built into the program. It is far below 5 MB and falls back to search when the opponent leaves the line.
- **Clock:** 6 seconds planned per move at 180+0 with a 9-second hard cap, leaving a reserve and adjusting as the remaining clock falls. Other time controls scale from the supplied clock and increment. A `stop` command cancels the active search and returns the best completed result.
- **Limits:** one search thread, about 24 MB for the position cache, no network, no tablebases, and no prebuilt engine.

## Submission notes

This folder is a local Git repository with committed source and checks. The submission still needs a public GitHub repository URL and the participant's Discord username. Create an empty GitHub repository, add it as a remote, push this repository, and submit the link. The UCI author is currently `Freebuff`; change the `id author` line in `main.cpp` before the final commit if you want your own name in the bot identity.
