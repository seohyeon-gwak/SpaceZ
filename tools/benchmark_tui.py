"""Textual controls for the SpaceZ benchmarks."""

import os
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

from textual import on
from textual.app import ComposeResult
from textual.containers import Horizontal, ScrollableContainer, Vertical
from textual.widgets import Button, ContentSwitcher, Input, Label, Log, Markdown, Static

ROOT = Path(__file__).resolve().parents[1]


class Benchmarks(Vertical):
    DEFAULT_CSS = """
    Benchmarks { padding: 0 2; }
    Benchmarks Horizontal { height: 3; }
    Benchmarks Button { margin-right: 1; min-width: 10; }
    #benchmark-title { width: 1fr; content-align: left middle; height: 3; text-style: bold; }
    #benchmark-actions { margin: 1 0; }
    #benchmark-status { height: auto; }
    #benchmark-output { height: 1fr; border: round #29423d; }
    #benchmark-report { min-width: 142; padding: 0 1; }
    #benchmark-log { padding: 0 1; }
    """

    def compose(self) -> ComposeResult:
        with Horizontal():
            yield Static("SpaceZ Benchmarks", id="benchmark-title", classes="good")
            yield Button("Home", id="benchmark-home", classes="secondary")
        yield Label("Silesia directory (original files or prepared corpus)", classes="muted")
        yield Input(os.environ.get("CORPUS_DIR", ""), placeholder="CORPUS_DIR", id="benchmark-corpus")
        with Horizontal(id="benchmark-actions"):
            yield Button("Build & Measure", id="benchmark-all", classes="primary")
            yield Button("Build / Resume", id="benchmark-build", classes="secondary")
            yield Button("Measure", id="benchmark-measure", classes="secondary")
            yield Button("Latest Results", id="benchmark-results", classes="secondary")
        yield Static("8 sequential builds  ·  1 run each  ·  U55C", id="benchmark-status", markup=False)
        with ContentSwitcher(initial="benchmark-log", id="benchmark-output"):
            yield Log(id="benchmark-log", max_lines=2000)
            with ScrollableContainer(id="benchmark-tables"):
                yield Markdown(id="benchmark-report")

    def on_mount(self) -> None:
        self.process = None
        self.log_path = None
        self.report_path = None
        self.timer = self.set_interval(1, self._poll, pause=True)
        self.query_one("#benchmark-log", Log).write_lines([
            "01  Cloudflare (dictionary)    05  zram baseline",
            "02  RocksDB                    06  zram + epoch",
            "03  ZFS                        07  zram + two-byte processing",
            "04  zram                       08  ZFS (L1)",
        ])

    def _status(self, message: str) -> None:
        self.query_one("#benchmark-status", Static).update(message)

    def _set_busy(self, busy: bool) -> None:
        for button in self.query("#benchmark-actions Button"):
            button.disabled = busy
        self.query_one("#benchmark-corpus", Input).disabled = busy
        if busy:
            self.timer.resume()
        else:
            self.timer.pause()

    @on(Button.Pressed, "#benchmark-actions Button")
    def _action(self, event: Button.Pressed) -> None:
        event.stop()
        if self.process is not None:
            return
        action = event.button.id
        results = ROOT / "benchmark-results"
        if action == "benchmark-results":
            if self.query_one("#benchmark-output", ContentSwitcher).current == "benchmark-tables":
                self._show_log()
                self._status(str(self.log_path or "Benchmarks"))
                return
            latest = max(results.glob("*/tables.md"), default=None)
            if latest is None:
                self._status(f"No completed measurements in {results.name}/.")
            else:
                self._show_report(latest)
            return

        script = "measure.py" if action == "benchmark-measure" else "build.py"
        command = [sys.executable, "-u", str(ROOT / "experiments" / script)]
        if action != "benchmark-build":
            corpus = self.query_one("#benchmark-corpus", Input).value.strip()
            if not corpus:
                self._status("Enter the Silesia corpus directory before measuring.")
                return
            command.extend(["--corpus" if action == "benchmark-measure" else "--measure",
                            os.path.expanduser(corpus)])

        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
        path = results / "logs" / f"{stamp}.log"
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("xb") as log:
                self.process = subprocess.Popen(
                    command, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=log,
                    stderr=subprocess.STDOUT, start_new_session=True,
                )
        except OSError as error:
            self._status(f"Could not start: {error}")
            return
        self.log_path = path
        self.log_offset = 0
        self.report_path = None
        self.build_only = action == "benchmark-build"
        self.phase = "Preparing" if action == "benchmark-measure" else "Building"
        self._show_log()
        self.query_one("#benchmark-log", Log).clear()
        self._status(f"{self.phase}  ·  PID {self.process.pid}  ·  {path.relative_to(ROOT)}")
        self._set_busy(True)

    def _show_log(self) -> None:
        self.query_one("#benchmark-output", ContentSwitcher).current = "benchmark-log"
        self.query_one("#benchmark-results", Button).label = "Latest Results"

    def _show_report(self, path: Path) -> None:
        try:
            tables = path.read_text(encoding="utf-8")
        except OSError as error:
            self._status(f"Cannot open results: {error}")
            return
        self.query_one("#benchmark-report", Markdown).update(tables)
        self.query_one("#benchmark-output", ContentSwitcher).current = "benchmark-tables"
        self.query_one("#benchmark-tables", ScrollableContainer).scroll_home(animate=False)
        self.query_one("#benchmark-results", Button).label = "View Log"
        self._status(f"Results  ·  {path}")

    def _poll(self) -> None:
        if self.process is None:
            return
        code = self.process.poll()
        try:
            with self.log_path.open("rb") as stream:
                stream.seek(self.log_offset)
                for raw in stream:
                    if code is None and not raw.endswith(b"\n"):
                        break
                    self.log_offset += len(raw)
                    line = raw.decode("utf-8", errors="replace").rstrip()
                    self.query_one("#benchmark-log", Log).write_line(line)
                    if line.startswith(("Preparing ", "Training ")):
                        self.phase = "Preparing"
                        self._status(line)
                    if line.startswith("Measurement results: "):
                        self.phase = "Measuring"
                        self.report_path = Path(line.removeprefix("Measurement results: ")) / "tables.md"
                    if line.startswith("[") and "/8]" in line:
                        self._status(f"{self.phase}  ·  {line}")
        except OSError as error:
            self._status(f"Cannot read log: {error}")
        if code is None:
            return
        self.process = None
        self._set_busy(False)
        if code:
            self._status(f"{self.phase} failed  ·  exit {code}  ·  {self.log_path}")
        elif self.build_only:
            builds = ROOT / "benchmark-builds"
            self._status(f"All 8 builds ready  ·  {builds.name}/")
        elif self.report_path:
            self._show_report(self.report_path)
        else:
            self._status(f"No measurement report found  ·  {self.log_path}")
