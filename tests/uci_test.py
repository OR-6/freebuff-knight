#!/usr/bin/env python3
"""Repeatable UCI and clock checks. Uses only the Python standard library."""
import os
import queue
import re
import subprocess
import sys
import threading
import time
import unittest

ENGINE = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./freebuff-knight")
sys.argv = [sys.argv[0]]
MOVE = re.compile(r"^[a-h][1-8][a-h][1-8][nbrq]?$", re.ASCII)


class Engine:
    def __init__(self):
        self.process = subprocess.Popen(
            [ENGINE], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, bufsize=1,
        )
        self.output = queue.Queue()
        self.lines = []
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        for line in self.process.stdout:
            self.output.put(line.rstrip("\r\n"))
        self.output.put(None)

    def send(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def until(self, prefix, timeout=3):
        end = time.monotonic() + timeout
        while True:
            remaining = end - time.monotonic()
            if remaining <= 0:
                raise AssertionError(f"Timed out waiting for {prefix!r}; output: {self.lines!r}")
            try:
                line = self.output.get(timeout=remaining)
            except queue.Empty as exc:
                raise AssertionError(f"Timed out waiting for {prefix!r}; output: {self.lines!r}") from exc
            if line is None:
                raise AssertionError(f"Engine exited before {prefix!r}; output: {self.lines!r}")
            self.lines.append(line)
            if line.startswith(prefix):
                return line

    def bestmove(self, timeout=3):
        line = self.until("bestmove ", timeout)
        fields = line.split()
        if len(fields) != 2 or (fields[1] != "0000" and not MOVE.fullmatch(fields[1])):
            raise AssertionError(f"Invalid bestmove format: {line!r}")
        return fields[1]

    def close(self):
        try:
            if self.process.poll() is None:
                self.send("quit")
                self.process.wait(timeout=3)
            if self.process.returncode != 0:
                raise AssertionError(f"Engine exited with {self.process.returncode}: {self.process.stderr.read()}")
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait(timeout=3)
            self.process.stdin.close()
            self.process.stdout.close()
            self.process.stderr.close()
            self.reader.join(timeout=1)


class UCITests(unittest.TestCase):
    def setUp(self):
        self.engine = Engine()
        self.addCleanup(self.engine.close)
        self.engine.send("uci")
        self.engine.until("uciok")
        self.assertTrue(any(x.startswith("id name ") for x in self.engine.lines))
        self.assertTrue(any(x.startswith("id author ") for x in self.engine.lines))
        self.engine.send("isready")
        self.assertEqual(self.engine.until("readyok"), "readyok")

    def test_position_moves_and_illegal_command_is_atomic(self):
        e = self.engine
        e.send("position startpos moves e2e4")
        # Invalid command must not partly change the previous board.
        e.send("position startpos moves d2d4 d7d5 e1e8")
        self.assertEqual(e.until("info string Invalid position command"), "info string Invalid position command")
        e.send("go searchmoves e7e5 depth 1")
        self.assertEqual(e.bestmove(), "e7e5")
        e.send("ucinewgame")
        e.send("position startpos")
        e.send("go depth 1 searchmoves a2a3 h2h3")
        self.assertIn(e.bestmove(), {"a2a3", "h2h3"})

    def test_fen_promotion_and_terminal_positions(self):
        e = self.engine
        e.send("position fen 4k3/P7/8/8/8/8/8/4K3 w - - 0 1")
        e.send("go searchmoves a7a8n depth 1")
        self.assertEqual(e.bestmove(), "a7a8n")
        for position in ("7k/6Q1/6K1/8/8/8/8/8 b - - 0 1", "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"):
            e.send("position fen " + position)
            e.send("go movetime 20")
            self.assertEqual(e.bestmove(), "0000")

    def test_infinite_ready_stop(self):
        e = self.engine
        e.send("position startpos")
        e.send("go infinite searchmoves e2e4")
        e.send("isready")
        self.assertEqual(e.until("readyok"), "readyok")
        time.sleep(0.05)
        # Other info is allowed, but a result must not arrive before stop.
        while True:
            try:
                line = e.output.get_nowait()
            except queue.Empty:
                break
            self.assertIsNotNone(line, "Engine exited during infinite search")
            e.lines.append(line)
        self.assertFalse(any(line.startswith("bestmove ") for line in e.lines), e.lines)
        e.send("stop")
        self.assertEqual(e.bestmove(), "e2e4")

    def test_move_time_and_short_clocks(self):
        e = self.engine
        # Use a clear middlegame outside the opening book so search really runs.
        middlegame = "position fen r1bq1rk1/ppp2ppp/2np1n2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1 w - - 0 1"
        cases = [
            (middlegame, "go movetime 80", 1.5),
            # A nearly empty clock must return promptly instead of overrunning it.
            (middlegame, "go wtime 1 btime 180000 winc 0 binc 0", 0.25),
            # Each side must use its own short clock, not its opponent's 180 seconds.
            # The 1.5-second deadline leaves a margin before the 2-second flag.
            (middlegame, "go wtime 2000 btime 180000 winc 0 binc 0", 1.5),
            ("position fen r1bq1rk1/ppp2ppp/2np1n2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1 b - - 1 1",
             "go wtime 180000 btime 2000 winc 0 binc 0", 1.5),
            # Full three-minute clock, without altering the tournament parameters.
            (middlegame, "go wtime 180000 btime 180000 winc 0 binc 0", 15.0),
        ]
        for position, command, maximum in cases:
            with self.subTest(command=command):
                e.send(position)
                start = time.monotonic()
                e.send(command)
                move = e.bestmove(timeout=maximum)
                self.assertNotEqual(move, "0000")
                self.assertLess(time.monotonic() - start, maximum)


if __name__ == "__main__":
    unittest.main(verbosity=2)
