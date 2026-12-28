import subprocess
import sys
import time
import re

# Matches standard UCI moves: e2e4, e7e8q, e1g1, etc.
UCI_MOVE_REGEX = re.compile(r"^[a-h][1-8][a-h][1-8][qrbn]?$")

def run_validation(image_name: str):
    print(f"🔍 Validating Docker image: '{image_name}'...\n")

    docker_cmd = [
        "docker", "run", "--rm", "-i",
        "--network=none",
        "--cpus=1.0",
        "--memory=512m",
        "--pids-limit=64",
        "--read-only",
        image_name
    ]

    try:
        proc = subprocess.Popen(
            docker_cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1
        )
    except FileNotFoundError:
        print("❌ Error: 'docker' command not found. Is Docker installed and running?")
        sys.exit(1)

    def send(cmd: str):
        print(f"  [HOST -> BOT] {cmd}")
        proc.stdin.write(cmd + "\n")
        proc.stdin.flush()

    def read_until(target_prefix: str, timeout: float = 5.0) -> str:
        start = time.time()
        while time.time() - start < timeout:
            if proc.poll() is not None:
                stderr_out = proc.stderr.read().strip()
                raise RuntimeError(f"Container exited unexpectedly (code {proc.returncode}).\nStderr: {stderr_out}")

            line = proc.stdout.readline()
            if not line:
                time.sleep(0.01)
                continue

            clean_line = line.strip()
            if clean_line:
                print(f"  [BOT -> HOST] {clean_line}")
                if clean_line.startswith(target_prefix):
                    return clean_line

        raise TimeoutError(f"Timed out after {timeout}s waiting for '{target_prefix}'. Did you flush stdout?")

    try:
        # 1. UCI Handshake
        print("1️⃣  Testing UCI handshake...")
        send("uci")
        read_until("uciok", timeout=5.0)

        # 2. Readiness Check
        print("\n2️⃣  Testing readiness...")
        send("isready")
        read_until("readyok", timeout=5.0)

        # 3. Starting Position Move
        print("\n3️⃣  Testing move from startpos...")
        send("ucinewgame")
        send("position startpos moves e2e4 e7e5")
        send("go wtime 10000 btime 10000 winc 100 binc 100")
        resp = read_until("bestmove", timeout=5.0)
        move = resp.split()[1]
        if not UCI_MOVE_REGEX.match(move):
            raise ValueError(f"Invalid UCI move format returned: '{move}'")

        # 4. Custom FEN + Pawn Promotion Check
        print("\n4️⃣  Testing custom FEN & promotion formatting...")
        # White pawn on a7 ready to promote on a8
        send("position fen 7k/P7/8/8/8/8/8/7K w - - 0 1")
        send("go movetime 1000")
        resp_fen = read_until("bestmove", timeout=3.0)
        move_fen = resp_fen.split()[1]
        if not UCI_MOVE_REGEX.match(move_fen):
            raise ValueError(f"Invalid UCI move format on FEN position: '{move_fen}'")

        # 5. Clean Exit
        print("\n5️⃣  Testing clean shutdown...")
        send("quit")
        proc.wait(timeout=3.0)

        print("\n✅ SUCCESS! Your bot passed all tournament sandbox and UCI checks.")

    except Exception as e:
        print(f"\n❌ FAILED: {e}")
        proc.kill()
        sys.exit(1)

if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("Usage: python validate_bot.py <docker-image-name>")
        sys.exit(1)
    run_validation(sys.argv[1])
