"""Drive a QNX guest in QEMU over its serial console.

Each command is followed by `echo YOIN_$((40+2))_$?`. The shell echoes the arithmetic
unexpanded, so only real command completion prints `YOIN_42_<status>`. This survives
the console interleaving its echo with program output.
"""
import os
import re
import subprocess
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DONE = re.compile(rb"YOIN_42_(\d+)")


class Session:
    def __init__(self, log_path, boot_timeout=120):
        self.log = open(log_path, "wb")
        self.buf = bytearray()
        self.lock = threading.Lock()
        self.vm = subprocess.Popen([str(ROOT / "scripts/vm-run.sh")], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        threading.Thread(target=self._pump, daemon=True).start()
        self._wait(re.compile(rb"Startup complete"), 0, boot_timeout)
        time.sleep(1.5)  # let the shell settle before typing

    def _pump(self):
        while chunk := self.vm.stdout.read1(4096):
            with self.lock:
                self.buf.extend(chunk)
            self.log.write(chunk)
            self.log.flush()

    def _wait(self, pattern, start, timeout):
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                match = pattern.search(self.buf, start)
            if match:
                return match
            if self.vm.poll() is not None:
                raise RuntimeError("QEMU exited; see the serial log")
            time.sleep(0.02)
        raise TimeoutError(f"no answer from the guest within {timeout} s; see the serial log")

    def run(self, command, timeout=120):
        """Run one guest shell command. Returns (output, exit status)."""
        if command.rstrip().endswith("&"):
            command += " true"
        with self.lock:
            start = len(self.buf)
        self.vm.stdin.write(f"{command}; echo YOIN_$((40+2))_$?\r".encode())
        self.vm.stdin.flush()
        match = self._wait(DONE, start, timeout)
        text = self.buf[start:match.start()].decode(errors="replace").replace("\r", "")
        lines = [l for l in text.split("\n") if "YOIN_$((40+2))" not in l]
        return "\n".join(lines).strip("\n"), int(match.group(1))

    def close(self):
        if self.vm.poll() is None:
            self.vm.stdin.write(b"\x01x")
            self.vm.stdin.flush()
            try:
                self.vm.wait(timeout=20)
            except subprocess.TimeoutExpired:
                self.vm.kill()
        self.log.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def build_image(test=False, extra=()):
    env = dict(os.environ)
    if extra:
        env["YOIN_EXTRA"] = " ".join(extra)
    log = ROOT / "build/image.log"
    log.parent.mkdir(exist_ok=True)
    with open(log, "w") as f:
        result = subprocess.run([str(ROOT / "scripts/vm-create.sh")] + (["--test"] if test else []),
                                cwd=ROOT, env=env, stdout=f, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit(f"Image build failed; see {log}")
