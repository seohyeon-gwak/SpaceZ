"""Initialize the pinned Zstandard submodule on first use."""

import fcntl
import os
from pathlib import Path
import signal
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
ZSTD = ROOT / "third_party/zstd"
UPDATE = ["git", "submodule", "update", "--init", "--", "third_party/zstd"]
TIMEOUT = 300


def _ready():
    return all((ZSTD / "lib" / name).is_file() for name in ("zstd.h", "Makefile"))


def _initialize():
    if _ready():
        return
    hint = "Run " + " ".join(UPDATE)
    if ZSTD.exists() and any(ZSTD.iterdir()):
        raise ValueError(f"Incomplete third_party/zstd. Check local changes first. {hint}")
    try:
        with subprocess.Popen(UPDATE, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, start_new_session=True,
                              env={**os.environ, "GIT_TERMINAL_PROMPT": "0"}) as git:
            try:
                output, _ = git.communicate(timeout=TIMEOUT)
            except subprocess.TimeoutExpired:
                # Limit cancellation to this update and its transport helpers.
                try:
                    os.killpg(git.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                git.wait()
                raise ValueError(f"Zstd initialization timed out after {TIMEOUT}s. {hint}") from None
    except OSError as error:
        raise ValueError(f"Could not initialize Zstd. {hint}\n{error}") from error
    if git.returncode or not _ready():
        raise ValueError(f"Could not initialize Zstd. {hint}\n{output.strip()}")


def ensure_zstd():
    if not (ROOT / ".git").exists():
        if _ready():
            return
        raise ValueError("Missing Zstd sources. Use a Git clone of SpaceZ or supply third_party/zstd/lib.")

    # Lock before checking files: Git may still be checking out the rest of lib/.
    deadline = time.monotonic() + TIMEOUT
    with (ROOT / ".gitmodules").open("rb") as lock:
        while True:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    raise ValueError("Another Zstd initialization is still running. Retry later.")
                time.sleep(0.1)
        _initialize()


if __name__ == "__main__":
    try:
        ensure_zstd()
    except (OSError, ValueError) as error:
        raise SystemExit(str(error))
