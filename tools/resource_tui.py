#!/usr/bin/env python3

from __future__ import annotations

import json
import math
import re
import shlex
import subprocess
import tempfile
from dataclasses import asdict
from datetime import datetime, timezone
from pathlib import Path
from typing import Dict, Optional, Tuple

try:
    from textual import on
    from textual.app import App, ComposeResult
    from textual.containers import Grid, Horizontal, Vertical, VerticalScroll
    from textual.widgets import (
        Button,
        ContentSwitcher,
        Footer,
        Header,
        Input,
        Label,
        Select,
        Static,
    )
except ImportError as error:
    raise SystemExit(
        "Textual is not installed. Run: python3 -m pip install -r "
        "requirements-tui.txt"
    ) from error

from models import design_selector, resource_model
from models.resource_model_dictionary import validate_dictionary_capacity
from dictionary_tui import DictionaryGenerator
from benchmark_tui import Benchmarks

ROOT = Path(__file__).resolve().parent.parent
PROFILE_PATH = ROOT / "config" / "resource_tui_profiles.json"
BUILD_PLAN_DIR = ROOT / "build_plans"

MAIN_STEP_IDS = (
    "platform-pane",
    "application-pane",
    "policy-pane",
    "result-pane",
    "build-pane",
)

MAIN_STEP_LABELS = (
    "Platform",
    "Application",
    "Policy",
    "Result",
    "Build",
)

AUX_PANE_IDS = (
    "platform-editor-pane",
    "application-editor-pane",
    "manual-pane",
)

RESOURCE_LABELS = {
    "LUT": "LUT",
    "FF": "FF",
    "BRAM36": "BRAM36",
    "URAM288": "URAM288",
    "DSP": "DSP",
}

POLICY_INPUT_IDS = {
    "budget-percent",
    "target-frequency",
}


def load_profile_file() -> dict:
    value = json.loads(PROFILE_PATH.read_text(encoding="utf-8"))
    if not isinstance(value, dict) or not all(
        isinstance(value.get(section), dict) for section in ("platforms", "applications")
    ):
        raise ValueError("Expected platforms and applications objects.")
    return value


def save_profile(data: dict, section: str, key: str, entry: dict) -> None:
    if load_profile_file() != data:
        raise ValueError("Profiles changed on disk. Restart SpaceZ before saving.")
    updated = {**data, section: {**data[section], key: entry}}
    payload = json.dumps(updated, indent=2, allow_nan=False) + "\n"
    with tempfile.TemporaryDirectory(dir=PROFILE_PATH.parent) as folder:
        temporary = Path(folder) / PROFILE_PATH.name
        temporary.write_text(payload, encoding="utf-8")
        temporary.replace(PROFILE_PATH)
    data[section] = updated[section]


def validate_platform(value: str) -> None:
    if not isinstance(value, str):
        raise ValueError("Make PLATFORM must be a string.")
    if value and (value.startswith("-") or value != value.strip() or not re.fullmatch(
        r"(?:/?(?:[A-Za-z0-9_.+ -]+/)*[A-Za-z0-9_][A-Za-z0-9_.+-]*\.xpfm|[A-Za-z0-9_][A-Za-z0-9_.+-]*)",
        value,
    )):
        raise ValueError("Use a Vitis platform name or a path to an .xpfm file without shell metacharacters.")


def _profile_key(text: str) -> str:
    key = re.sub(r"[^a-z0-9]+", "-", text.strip().lower()).strip("-")
    if not key:
        raise ValueError("profile key must contain a letter or digit")
    return key


def _number(value: float) -> str:
    if abs(value - round(value)) < 1e-9:
        return f"{int(round(value)):,}"
    return f"{value:,.2f}"


class ResourceConfigurator(App[None]):
    TITLE = "SpaceZ"

    CSS = """
    Screen { background: #08110f; color: #d9ebe5; }
    Header { background: #0d1d19; color: #42d392; }
    Footer { background: #0d1d19; }

    #modes, #body { height: 1fr; }
    #home { align: center middle; }
    #choices { width: 64; max-width: 95%; height: auto; padding: 0 2; }
    #choices Button { width: 100%; margin-top: 1; }
    #choices Static { text-align: center; width: 100%; }
    #design-home { dock: bottom; width: 100%; }
    #sidebar {
        width: 27;
        min-width: 24;
        padding: 1 2;
        border-right: solid #29423d;
        background: #0b1714;
    }
    #sidebar-title {
        color: #7f9e95;
        text-style: bold;
        margin-bottom: 1;
    }
    #flow-status { height: auto; }

    #workspace { width: 1fr; height: 1fr; }
    #screens { width: 1fr; height: 1fr; }
    .pane { padding: 1 2; }
    .pane-title { text-style: bold; color: #54e2aa; margin-bottom: 1; }
    .muted { color: #89a49c; }

    .panel {
        border: round #29423d;
        background: #0f1d1a;
        padding: 1 2;
        margin-bottom: 1;
        height: auto;
    }
    .panel-title { text-style: bold; color: #d9ebe5; margin-bottom: 1; }
    .good { color: #54e2aa; }
    .warning { color: #e3bb55; }
    .error { color: #ff7187; }

    .selection-list { height: auto; margin: 1 0; }
    .selection-item {
        width: 100%;
        height: 4;
        margin-bottom: 1;
        padding: 0 2;
        text-align: left;
        border: round #29423d;
        background: #0f1d1a;
        color: #c5d8d2;
    }
    .selection-item:hover {
        border: round #3b6b5e;
        background: #122720;
    }
    .selection-selected {
        border: round #42d392;
        background: #17342c;
        color: #e9fff7;
    }
    .add-item {
        border: round #3b6b5e;
        color: #54e2aa;
        background: #0b1714;
    }

    .form-grid { grid-size: 3; grid-gutter: 1 2; height: auto; }
    #policy-pane .form-grid { grid-size: 2; }
    .form-grid Input, .form-grid Select { width: 1fr; }
    .field { height: auto; }
    .field Label { color: #89a49c; margin-bottom: 0; }
    .readonly-value { height: 3; padding: 1; background: #07110f; border: tall #29423d; color: #54e2aa; }
    Input, Select { background: #07110f; border: tall #29423d; }
    Input:focus, Select:focus { border: tall #42d392; }

    Button { min-width: 15; }
    .primary { background: #1b7657; color: #e9fff7; }
    .secondary { background: #20342f; color: #d9ebe5; }
    .danger { background: #5b2931; color: #ffd9df; }
    .action-row { height: auto; margin: 1 0; }
    .action-row Button { margin-right: 1; }

    #wizard-nav {
        height: 5;
        padding: 1 2;
        border-top: solid #29423d;
        background: #0b1714;
        align-horizontal: right;
    }
    #wizard-nav Button { margin-left: 1; }

    #resource-grid, #manual-resource-grid {
        grid-size: 3;
        grid-columns: 11 1fr 32;
        grid-gutter: 0 1;
        height: auto;
        border: round #29423d;
        background: #0f1d1a;
        padding: 1 2;
        margin-bottom: 1;
    }
    .resource-name { color: #a8c0b9; content-align: left middle; }
    .resource-meter {
        width: 100%;
        min-width: 24;
        height: 1;
        content-align: left middle;
    }
    .resource-usage { color: #b7cdc6; content-align: right middle; }

    #recommendation-layout { color: #54e2aa; text-style: bold; }
    #manual-output, #build-command, #build-status {
        border: round #29423d;
        background: #07110f;
        padding: 1;
        height: auto;
    }
    #build-command { color: #62c8d0; }

    DictionaryGenerator { align-horizontal: center; padding: 0 2; }
    #dict-form { width: 84; max-width: 100%; height: auto; }
    #dict-form .pane-title { margin: 0; }
    #dict-form .action-row { margin: 1 0 0 0; }
    #dict-profile { border: none; }
    #dict-form Label { color: #89a49c; }
    #dict-layout { margin-bottom: 1; color: #54e2aa; }
    #dict-status { height: auto; }
    #dict-cancel { display: none; }
    """

    BINDINGS = [
        ("q", "quit", "Quit"),
        ("left", "previous_step", "Previous"),
        ("right", "next_step", "Next"),
    ]

    def __init__(self) -> None:
        super().__init__()
        self.profile_data = load_profile_file()
        self.platforms: Dict[str, resource_model.Platform] = {}
        self.applications: Dict[str, design_selector.Application] = {}
        self.platform_build_args: Dict[str, str] = {}
        self._load_profiles()

        self.selected_platform_key: Optional[str] = next(iter(self.platforms), None)
        self.selected_application_key: Optional[str] = next(
            iter(self.applications), None
        )

        self.current_main_step = 0
        self.platform_editor_mode = "add"
        self.application_editor_mode = "add"
        self.editing_platform_key: Optional[str] = None
        self.editing_application_key: Optional[str] = None

        self.recommendation: Optional[design_selector.Recommendation] = None
        self.active_candidate: Optional[design_selector.Candidate] = None
        self.manual_candidate: Optional[design_selector.Candidate] = None
        self.build_process: Optional[subprocess.Popen[bytes]] = None
        self.build_log_path: Optional[Path] = None

    def _load_profiles(self) -> None:
        platforms = self.profile_data.get("platforms", {})
        if isinstance(platforms, dict):
            for key, raw in platforms.items():
                if not isinstance(raw, dict):
                    raise ValueError(f"Invalid platform profile: {key}")
                try:
                    platform = resource_model.Platform(
                        key=str(key),
                        name=str(raw["name"]),
                        scenario=str(raw.get("scenario", "custom")),
                        lut=float(raw["lut"]),
                        ff=float(raw["ff"]),
                        bram36=float(raw["bram36"]),
                        uram288=float(raw["uram288"]),
                        dsp=float(raw["dsp"]),
                        dram_bw_gbps=(
                            float(raw["dram_bw_gbps"])
                            if raw.get("dram_bw_gbps") is not None
                            else None
                        ),
                    )
                    platform_arg = raw.get("platform_arg", "")
                    validate_platform(platform_arg)
                except (KeyError, TypeError, ValueError) as error:
                    raise ValueError(f"Invalid platform {key}: {error}") from error
                self.platforms[str(key)] = platform
                self.platform_build_args[str(key)] = platform_arg

        applications = self.profile_data.get("applications", {})
        if isinstance(applications, dict):
            for key, raw in applications.items():
                if not isinstance(raw, dict):
                    raise ValueError(f"Invalid application profile: {key}")
                try:
                    application = design_selector.Application(
                        key=str(key),
                        name=str(raw["name"]),
                        scenario=str(raw.get("scenario", "custom")),
                        mode=str(raw["mode"]),
                        config_overrides={
                            str(name): int(value)
                            for name, value in dict(raw["config_overrides"]).items()
                        },
                    )
                    if application.mode not in ("plain", "dictionary"):
                        raise ValueError("Mode must be plain or dictionary.")
                    design_selector.application_config(application)
                except (KeyError, TypeError, ValueError) as error:
                    raise ValueError(f"Invalid application {key}: {error}") from error
                self.applications[str(key)] = application

    def compose(self) -> ComposeResult:
        yield Header()
        with ContentSwitcher(initial="home", id="modes"):
            with VerticalScroll(id="home"):
                with Vertical(id="choices"):
                    yield Button("Design Explorer", id="open-design", classes="primary")
                    yield Static("Find a layout and build a custom kernel.", classes="muted")
                    yield Button("Generate Kernel Dictionary", id="open-dictionary", classes="secondary")
                    yield Static("Convert a trained Zstd dictionary to .kdict.", classes="muted")
                    yield Button("Benchmarks", id="open-benchmark", classes="secondary")
                    yield Static("Build and measure eight configurations on the U55C.", classes="muted")
            yield from self._design_flow()
            yield DictionaryGenerator(id="dictionary")
            yield Benchmarks(id="benchmark")
        yield Footer()

    def _design_flow(self) -> ComposeResult:
        with Horizontal(id="body"):
            with Vertical(id="sidebar"):
                yield Static("DESIGN FLOW", id="sidebar-title")
                yield Static(id="flow-status")
                yield Button("Home", id="design-home", classes="secondary")
            with Vertical(id="workspace"):
                with ContentSwitcher(initial=MAIN_STEP_IDS[0], id="screens"):
                    yield from self._platform_pane()
                    yield from self._application_pane()
                    yield from self._policy_pane()
                    yield from self._result_pane()
                    yield from self._build_pane()
                    yield from self._platform_editor_pane()
                    yield from self._application_editor_pane()
                    yield from self._manual_pane()
                with Horizontal(id="wizard-nav"):
                    yield Button(
                        "< Previous", id="wizard-previous", classes="secondary"
                    )
                    yield Button("Next >", id="wizard-next", classes="primary")

    def _platform_pane(self) -> ComposeResult:
        with VerticalScroll(id="platform-pane", classes="pane"):
            yield Static("Step 1 / 5", classes="muted")
            yield Static("Select Platform", classes="pane-title")
            yield Static(
                "Choose a registered platform. Platform capacities can be edited at any time.",
                classes="muted",
            )
            with Vertical(id="platform-list", classes="selection-list"):
                for key, platform in self.platforms.items():
                    yield self._platform_button(key, platform)
                yield Button(
                    "+  Add new platform",
                    id="platform-add",
                    classes="selection-item add-item",
                )
            yield Static(id="platform-summary", classes="panel")
            with Horizontal(classes="action-row"):
                yield Button("Edit selected", id="platform-edit", classes="secondary")

    def _application_pane(self) -> ComposeResult:
        with VerticalScroll(id="application-pane", classes="pane"):
            yield Static("Step 2 / 5", classes="muted")
            yield Static("Select Application", classes="pane-title")
            yield Static(
                "Choose an application profile. Each profile supplies the Zstd configuration used by the recommendation.",
                classes="muted",
            )
            with Vertical(id="application-list", classes="selection-list"):
                for key, application in self.applications.items():
                    yield self._application_button(key, application)
                yield Button(
                    "+  Add new application",
                    id="application-add",
                    classes="selection-item add-item",
                )
            yield Static(id="application-summary", classes="panel")
            with Horizontal(classes="action-row"):
                yield Button(
                    "Edit selected", id="application-edit", classes="secondary"
                )

    def _policy_pane(self) -> ComposeResult:
        with VerticalScroll(id="policy-pane", classes="pane"):
            yield Static("Step 3 / 5", classes="muted")
            yield Static("Policy", classes="pane-title")
            with Vertical(classes="panel"):
                with Grid(classes="form-grid"):
                    yield from self._input_field(
                        "Per-resource budget (%)", "budget-percent", "25", "number"
                    )
                    yield from self._input_field(
                        "Target frequency (MHz)", "target-frequency", "300", "number"
                    )
                yield Static(
                    "DSE ranks layouts by estimated throughput for one block per input.",
                    classes="muted",
                )

    def _result_pane(self) -> ComposeResult:
        with VerticalScroll(id="result-pane", classes="pane"):
            yield Static("Step 4 / 5", classes="muted")
            yield Static("Recommendation", classes="pane-title")
            with Vertical(classes="panel"):
                yield Static("No recommendation yet", id="recommendation-layout")
                yield Static(id="recommendation-detail", classes="muted")
            yield Static("Resource / bandwidth budget usage", classes="panel-title")
            with Grid(id="resource-grid"):
                for key in resource_model.RESOURCE_ORDER:
                    yield Static(RESOURCE_LABELS[key], classes="resource-name")
                    yield Static(
                        self._render_meter(0.0, True),
                        id=f"bar-{key.lower()}",
                        classes="resource-meter",
                    )
                    yield Static(
                        "-", id=f"usage-{key.lower()}", classes="resource-usage"
                    )
                yield Static("DRAM BW", classes="resource-name")
                yield Static(
                    self._render_meter(0.0, True),
                    id="bar-dram",
                    classes="resource-meter",
                )
                yield Static("-", id="usage-dram", classes="resource-usage")
            yield Static(id="resource-values", classes="muted")
            yield Static(id="alternatives", classes="panel")
            with Horizontal(classes="action-row"):
                yield Button("Manual layout", id="open-manual", classes="secondary")

    def _build_pane(self) -> ComposeResult:
        with VerticalScroll(id="build-pane", classes="pane"):
            yield Static("Step 5 / 5", classes="muted")
            yield Static("Build", classes="pane-title")
            yield Static("Select a recommendation first", id="build-command")
            with Horizontal(classes="action-row"):
                yield Button("Refresh command", id="refresh-build", classes="secondary")
                yield Button(
                    "Start detached HW build", id="start-build", classes="primary"
                )
            yield Static(
                "The build continues after the TUI exits. Manifest, PID, and log path are stored under build_plans/.",
                classes="muted",
            )
            yield Static("No build running", id="build-status")

    def _platform_editor_pane(self) -> ComposeResult:
        with VerticalScroll(id="platform-editor-pane", classes="pane"):
            yield Static("Platform profile", classes="muted")
            yield Static(
                "Add / Edit Platform", id="platform-editor-title", classes="pane-title"
            )
            with Vertical(classes="panel"):
                with Grid(classes="form-grid"):
                    yield from self._input_field("Key", "cp-key", "my-fpga")
                    yield from self._input_field("Name", "cp-name", "My FPGA")
                    yield from self._input_field("Scenario", "cp-scenario", "custom")
                    yield from self._input_field("Make PLATFORM", "cp-arg", "")
                    yield from self._input_field("LUT", "cp-lut", "1000000", "integer")
                    yield from self._input_field("FF", "cp-ff", "2000000", "integer")
                    yield from self._input_field("BRAM36", "cp-bram", "1000", "number")
                    yield from self._input_field("URAM288", "cp-uram", "500", "number")
                    yield from self._input_field("DSP", "cp-dsp", "2000", "number")
                    yield from self._input_field(
                        "DRAM BW (GB/s)", "cp-bw", "100", "number"
                    )
            with Horizontal(classes="action-row"):
                yield Button("Cancel", id="cancel-platform-editor", classes="secondary")
                yield Button("Save Platform", id="save-platform", classes="primary")
            yield Static(id="platform-message", classes="muted")

    def _application_editor_pane(self) -> ComposeResult:
        with VerticalScroll(id="application-editor-pane", classes="pane"):
            yield Static("Application profile", classes="muted")
            yield Static(
                "Add / Edit Application",
                id="application-editor-title",
                classes="pane-title",
            )
            with Vertical(classes="panel"):
                with Grid(classes="form-grid"):
                    yield from self._input_field("Key", "ca-key", "my-app")
                    yield from self._input_field("Name", "ca-name", "My application")
                    yield from self._input_field("Scenario", "ca-scenario", "custom")
                    with Vertical(classes="field"):
                        yield Label("Mode")
                        yield Select(
                            [("plain", "plain"), ("dictionary", "dictionary")],
                            value="plain",
                            allow_blank=False,
                            id="ca-mode",
                        )
                    yield from self._input_field(
                        "WINDOW_LOG", "ca-window", "17", "integer"
                    )
                    yield from self._input_field(
                        "BLOCK_LOG", "ca-block", "17", "integer"
                    )
                    yield from self._input_field(
                        "CHAIN_LOG", "ca-chain", "15", "integer"
                    )
                    yield from self._input_field(
                        "HASH_TABLE_LOG", "ca-hash", "16", "integer"
                    )
                    yield from self._input_field(
                        "SRC_SHORT_HASH_LOG", "ca-short", "14", "integer"
                    )
                    yield from self._input_field(
                        "SRC_LONG_HASH_LOG", "ca-long", "15", "integer"
                    )
                    yield from self._input_field(
                        "DICT_CAPACITY_LOG", "ca-dict", "17", "integer"
                    )
                    yield from self._input_field(
                        "MAX_FILE_LOG", "ca-max-file", "21", "integer"
                    )
            with Horizontal(classes="action-row"):
                yield Button(
                    "Cancel", id="cancel-application-editor", classes="secondary"
                )
                yield Button(
                    "Save Application", id="save-application", classes="primary"
                )
            yield Static(id="application-message", classes="muted")

    def _manual_pane(self) -> ComposeResult:
        with VerticalScroll(id="manual-pane", classes="pane"):
            yield Static("Result / Manual layout", classes="muted")
            yield Static("Evaluate a user-defined layout", classes="pane-title")
            yield Static("Application mode: -", id="manual-mode-label", classes="muted")
            with Grid(classes="form-grid"):
                yield from self._input_field("LZ_SETS (engines per set, sets)", "manual-layout", "(2,2)")
            with Horizontal(classes="action-row"):
                yield Button("Back to Result", id="manual-back", classes="secondary")
                yield Button("Evaluate layout", id="evaluate-manual", classes="primary")
                yield Button(
                    "Use this layout",
                    id="use-manual",
                    classes="secondary",
                    disabled=True,
                )
            yield Static("No manual result", id="manual-output")
            yield Static("Resource / bandwidth budget usage", classes="panel-title")
            with Grid(id="manual-resource-grid"):
                for key in resource_model.RESOURCE_ORDER:
                    yield Static(RESOURCE_LABELS[key], classes="resource-name")
                    yield Static(
                        self._render_meter(0.0, True),
                        id=f"manual-bar-{key.lower()}",
                        classes="resource-meter",
                    )
                    yield Static(
                        "-",
                        id=f"manual-usage-{key.lower()}",
                        classes="resource-usage",
                    )
                yield Static("DRAM BW", classes="resource-name")
                yield Static(
                    self._render_meter(0.0, True),
                    id="manual-bar-dram",
                    classes="resource-meter",
                )
                yield Static("-", id="manual-usage-dram", classes="resource-usage")
            yield Static(id="manual-resource-values", classes="muted")

    @staticmethod
    def _render_meter(percent: float, fits: bool, width: int = 36) -> str:
        clamped = max(0.0, min(float(percent), 100.0))
        filled = min(width, int(round(width * clamped / 100.0)))
        empty = width - filled
        fill_color = "#54e2aa" if fits else "#ff7187"
        return f"[{fill_color}]{'█' * filled}[/]" f"[#29423d]{'░' * empty}[/]"

    @staticmethod
    def _input_field(
        label: str, widget_id: str, value: str, input_type: str = "text"
    ) -> ComposeResult:
        with Vertical(classes="field"):
            yield Label(label)
            yield Input(value=value, type=input_type, id=widget_id)

    def _platform_button(self, key: str, platform: resource_model.Platform) -> Button:
        summary = (
            f"LUT {_number(platform.lut)} · FF {_number(platform.ff)} · "
            f"BRAM36 {_number(platform.bram36)} · URAM288 {_number(platform.uram288)}"
        )
        classes = "selection-item"
        if key == self.selected_platform_key:
            classes += " selection-selected"
        return Button(
            f"[b]{platform.name}[/b]\n[dim]{summary}[/dim]",
            id=f"platform-item-{key}",
            classes=classes,
        )

    def _application_button(
        self, key: str, application: design_selector.Application
    ) -> Button:
        max_file_bytes = 1 << int(application.config_overrides["MAX_FILE_LOG"])
        summary = (
            f"{application.mode} · MAX_FILE_LOG={application.config_overrides['MAX_FILE_LOG']} "
            f"({ _number(float(max_file_bytes)) } bytes max) · {application.scenario}"
        )
        classes = "selection-item"
        if key == self.selected_application_key:
            classes += " selection-selected"
        return Button(
            f"[b]{application.name}[/b]\n[dim]{summary}[/dim]",
            id=f"application-item-{key}",
            classes=classes,
        )

    async def on_mount(self) -> None:
        self.query_one("#open-design", Button).focus()
        self._update_flow_status()
        self._update_wizard_nav()
        self._update_platform_summary()
        self._update_application_summary()
        self._sync_selection_classes()
        self._update_manual_mode_label()
        self.set_interval(2.0, self._poll_build)

    def _update_manual_mode_label(self) -> None:
        if self.selected_application_key in self.applications:
            mode = self.applications[self.selected_application_key].mode
        else:
            mode = "-"
        self.query_one("#manual-mode-label", Static).update(
            f"Application mode: [b]{mode}[/b]"
        )

    def _show_main_step(self, index: int) -> None:
        index = max(0, min(len(MAIN_STEP_IDS) - 1, index))
        self.current_main_step = index
        self.query_one("#screens", ContentSwitcher).current = MAIN_STEP_IDS[index]
        self.query_one("#wizard-nav", Horizontal).display = True
        self._update_flow_status()
        self._update_wizard_nav()

    def _show_aux_pane(self, pane_id: str) -> None:
        if pane_id not in AUX_PANE_IDS:
            raise ValueError(f"unknown auxiliary pane: {pane_id}")
        self.query_one("#screens", ContentSwitcher).current = pane_id
        self.query_one("#wizard-nav", Horizontal).display = False
        self._update_flow_status()

    def _update_flow_status(self) -> None:
        lines = []
        for index, label in enumerate(MAIN_STEP_LABELS):
            if index < self.current_main_step:
                marker = "[green]✓[/green]"
            elif index == self.current_main_step:
                marker = "[bold #54e2aa]●[/bold #54e2aa]"
            else:
                marker = "[dim]○[/dim]"
            lines.append(f"{marker}  {index + 1}. {label}")
            if index < len(MAIN_STEP_LABELS) - 1:
                lines.append("[dim]│[/dim]")
        self.query_one("#flow-status", Static).update("\n".join(lines))

    def _update_wizard_nav(self) -> None:
        previous = self.query_one("#wizard-previous", Button)
        next_button = self.query_one("#wizard-next", Button)
        previous.disabled = self.current_main_step == 0
        next_button.disabled = self.current_main_step == len(MAIN_STEP_IDS) - 1
        if self.current_main_step == 3:
            next_button.label = "Use recommendation >"
        else:
            next_button.label = "Next >"

    def _sync_selection_classes(self) -> None:
        for button in self.query("#platform-list Button"):
            if button.id and button.id.startswith("platform-item-"):
                key = button.id.removeprefix("platform-item-")
                button.set_class(
                    key == self.selected_platform_key, "selection-selected"
                )
        for button in self.query("#application-list Button"):
            if button.id and button.id.startswith("application-item-"):
                key = button.id.removeprefix("application-item-")
                button.set_class(
                    key == self.selected_application_key, "selection-selected"
                )

    async def _refresh_platform_list(self) -> None:
        container = self.query_one("#platform-list", Vertical)
        await container.remove_children()
        buttons = [
            self._platform_button(key, value) for key, value in self.platforms.items()
        ]
        buttons.append(
            Button(
                "+  Add new platform",
                id="platform-add",
                classes="selection-item add-item",
            )
        )
        await container.mount(*buttons)

    async def _refresh_application_list(self) -> None:
        container = self.query_one("#application-list", Vertical)
        await container.remove_children()
        buttons = [
            self._application_button(key, value)
            for key, value in self.applications.items()
        ]
        buttons.append(
            Button(
                "+  Add new application",
                id="application-add",
                classes="selection-item add-item",
            )
        )
        await container.mount(*buttons)

    def _update_platform_summary(self) -> None:
        widget = self.query_one("#platform-summary", Static)
        if (
            self.selected_platform_key is None
            or self.selected_platform_key not in self.platforms
        ):
            widget.update("[yellow]No platform selected.[/yellow]")
            return
        platform = self.platforms[self.selected_platform_key]
        try:
            budget = (
                float(self.query_one("#budget-percent", Input).value or "25") / 100.0
            )
        except ValueError:
            budget = 0.25
        peak = platform.dram_bw_gbps
        dram = ("DRAM bandwidth unspecified" if peak is None else
                f"DRAM {peak:.2f} GB/s  ·  {budget:.0%} budget {peak * budget:.2f} GB/s")
        widget.update(
            "[b]%s[/b]  ·  %s\n"
            "LUT %s  FF %s  BRAM36 %s  URAM288 %s  DSP %s\n"
            "%s"
            % (
                platform.name,
                platform.scenario,
                _number(platform.lut),
                _number(platform.ff),
                _number(platform.bram36),
                _number(platform.uram288),
                _number(platform.dsp),
                dram,
            )
        )

    def _update_application_summary(self) -> None:
        widget = self.query_one("#application-summary", Static)
        if (
            self.selected_application_key is None
            or self.selected_application_key not in self.applications
        ):
            widget.update("[yellow]No application selected.[/yellow]")
            return
        application = self.applications[self.selected_application_key]
        try:
            config = design_selector.application_config(application)
        except (OSError, ValueError) as error:
            widget.update(f"[red]Invalid application profile:[/red] {error}")
            return
        widget.update(
            "[b]%s[/b]  ·  mode=%s  ·  max file=%s bytes\n"
            "%s\n"
            "WINDOW/BLOCK=%d/%d  CHAIN/HASH=%d/%d  SRC short/long=%d/%d  "
            "DICT/MAX_FILE=%d/%d\n"
            "Burst (fixed): header32 / encoded32 / raw64 / seq-header8 / seq-payload16"
            % (
                application.name,
                application.mode,
                _number(float(1 << int(config["MAX_FILE_LOG"]))),
                application.scenario,
                config["WINDOW_LOG"],
                config["BLOCK_LOG"],
                config["CHAIN_LOG"],
                config["HASH_TABLE_LOG"],
                config["SRC_SHORT_HASH_LOG"],
                config["SRC_LONG_HASH_LOG"],
                config["DICT_CAPACITY_LOG"],
                config["MAX_FILE_LOG"],
            )
        )

    def _invalidate_manual(self) -> None:
        self.manual_candidate = None
        self.query_one("#use-manual", Button).disabled = True
        self.query_one("#manual-output", Static).update("Evaluate the current layout.")
        self.query_one("#manual-resource-values", Static).update("")
        for key in (*resource_model.RESOURCE_ORDER, "dram"):
            self.query_one(f"#manual-bar-{key.lower()}", Static).update(self._render_meter(0.0, True))
            self.query_one(f"#manual-usage-{key.lower()}", Static).update("-")

    def _invalidate_recommendation(self) -> None:
        self.recommendation = None
        self.active_candidate = None
        self._invalidate_manual()
        try:
            self.query_one("#recommendation-layout", Static).update(
                "No recommendation yet"
            )
            self.query_one("#recommendation-detail", Static).update("")
            self.query_one("#resource-values", Static).update("")
            self.query_one("#alternatives", Static).update("")
            self.query_one("#build-command", Static).update(
                "Select a recommendation first"
            )
            for key in resource_model.RESOURCE_ORDER:
                self.query_one(f"#bar-{key.lower()}", Static).update(
                    self._render_meter(0.0, True)
                )
                self.query_one(f"#usage-{key.lower()}", Static).update("-")
            self.query_one("#bar-dram", Static).update(self._render_meter(0.0, True))
            self.query_one("#usage-dram", Static).update("-")
        except Exception:
            pass

    def _policy(self) -> Tuple[float, float]:
        budget = float(self.query_one("#budget-percent", Input).value) / 100.0
        frequency = float(self.query_one("#target-frequency", Input).value)
        if not math.isfinite(budget) or budget <= 0 or budget > 1:
            raise ValueError("Per-resource budget must be in (0, 100].")
        if not math.isfinite(frequency) or frequency <= 0:
            raise ValueError("Target frequency must be positive.")
        return budget, frequency

    @staticmethod
    def _input_bytes(config: Dict[str, int]) -> int:
        return 1 << min(config["BLOCK_LOG"], config["MAX_FILE_LOG"])

    @staticmethod
    def _throughput_detail(candidate: design_selector.Candidate) -> str:
        t = candidate.throughput
        detail = f"Estimated {t.mbps:,.2f} MB/s @ {t.target_frequency_mhz:g} MHz"
        block = t.effective_block_bytes / 1024
        if t.input_bytes < t.effective_block_bytes:
            return f"{detail} · {t.input_bytes} B block (model minimum: {block:g} KiB)"
        return f"{detail} · {block:g} KiB block"

    def _can_advance(self) -> bool:
        if self.current_main_step == 0:
            if self.selected_platform_key not in self.platforms:
                self.notify("Select a platform before continuing.", severity="warning")
                return False
        elif self.current_main_step == 1:
            if self.selected_application_key not in self.applications:
                self.notify(
                    "Select an application before continuing.", severity="warning"
                )
                return False
        elif self.current_main_step == 2:
            try:
                self._policy()
            except ValueError as error:
                self.notify(str(error), severity="error")
                return False
            if not self._run_recommendation():
                return False
        elif self.current_main_step == 3:
            if self.recommendation is None:
                self.notify("No recommendation is available.", severity="warning")
                return False
            self.active_candidate = self.recommendation.selected
            self._update_build_command()
        return True

    async def _open_platform_editor(self, mode: str) -> None:
        self.platform_editor_mode = mode
        self.query_one("#platform-message", Static).update("")
        key_input = self.query_one("#cp-key", Input)
        if mode == "edit":
            if self.selected_platform_key not in self.platforms:
                self.notify("Select a platform to edit.", severity="warning")
                return
            key = self.selected_platform_key
            assert key is not None
            self.editing_platform_key = key
            platform = self.platforms[key]
            key_input.value = key
            key_input.disabled = True
            self.query_one("#cp-name", Input).value = platform.name
            self.query_one("#cp-scenario", Input).value = platform.scenario
            self.query_one("#cp-arg", Input).value = self.platform_build_args.get(
                key, ""
            )
            self.query_one("#cp-lut", Input).value = str(platform.lut)
            self.query_one("#cp-ff", Input).value = str(platform.ff)
            self.query_one("#cp-bram", Input).value = str(platform.bram36)
            self.query_one("#cp-uram", Input).value = str(platform.uram288)
            self.query_one("#cp-dsp", Input).value = str(platform.dsp)
            self.query_one("#cp-bw", Input).value = str(platform.dram_bw_gbps or "")
            self.query_one("#platform-editor-title", Static).update("Edit Platform")
        else:
            self.editing_platform_key = None
            key_input.disabled = False
            defaults = {
                "#cp-key": "my-fpga",
                "#cp-name": "My FPGA",
                "#cp-scenario": "custom",
                "#cp-arg": "",
                "#cp-lut": "1000000",
                "#cp-ff": "2000000",
                "#cp-bram": "1000",
                "#cp-uram": "500",
                "#cp-dsp": "2000",
                "#cp-bw": "100",
            }
            for selector, value in defaults.items():
                self.query_one(selector, Input).value = value
            self.query_one("#platform-editor-title", Static).update("Add Platform")
        self._show_aux_pane("platform-editor-pane")

    async def _open_application_editor(self, mode: str) -> None:
        self.application_editor_mode = mode
        self.query_one("#application-message", Static).update("")
        key_input = self.query_one("#ca-key", Input)
        if mode == "edit":
            if self.selected_application_key not in self.applications:
                self.notify("Select an application to edit.", severity="warning")
                return
            key = self.selected_application_key
            assert key is not None
            self.editing_application_key = key
            application = self.applications[key]
            config = application.config_overrides
            key_input.value = key
            key_input.disabled = True
            self.query_one("#ca-name", Input).value = application.name
            self.query_one("#ca-scenario", Input).value = application.scenario
            self.query_one("#ca-mode", Select).value = application.mode
            self.query_one("#ca-window", Input).value = str(config["WINDOW_LOG"])
            self.query_one("#ca-block", Input).value = str(config["BLOCK_LOG"])
            self.query_one("#ca-chain", Input).value = str(config["CHAIN_LOG"])
            self.query_one("#ca-hash", Input).value = str(config["HASH_TABLE_LOG"])
            self.query_one("#ca-short", Input).value = str(config["SRC_SHORT_HASH_LOG"])
            self.query_one("#ca-long", Input).value = str(config["SRC_LONG_HASH_LOG"])
            self.query_one("#ca-dict", Input).value = str(config["DICT_CAPACITY_LOG"])
            self.query_one("#ca-max-file", Input).value = str(config["MAX_FILE_LOG"])
            self.query_one("#application-editor-title", Static).update(
                "Edit Application"
            )
        else:
            self.editing_application_key = None
            key_input.disabled = False
            defaults = {
                "#ca-key": "my-app",
                "#ca-name": "My application",
                "#ca-scenario": "custom",
                "#ca-window": "17",
                "#ca-block": "17",
                "#ca-chain": "15",
                "#ca-hash": "16",
                "#ca-short": "14",
                "#ca-long": "15",
                "#ca-dict": "17",
                "#ca-max-file": "21",
            }
            for selector, value in defaults.items():
                self.query_one(selector, Input).value = value
            self.query_one("#ca-mode", Select).value = "plain"
            self.query_one("#application-editor-title", Static).update(
                "Add Application"
            )
        self._show_aux_pane("application-editor-pane")

    async def _save_platform(self) -> None:
        message = self.query_one("#platform-message", Static)
        try:
            if self.platform_editor_mode == "edit":
                key = self.editing_platform_key
                if key is None:
                    raise ValueError("no platform is being edited")
            else:
                key = _profile_key(self.query_one("#cp-key", Input).value)
                if key in self.platforms:
                    raise ValueError(
                        "that platform key already exists; select it and use Edit"
                    )

            dram_text = self.query_one("#cp-bw", Input).value.strip()
            dram_bw = float(dram_text) if dram_text else None
            platform = resource_model.Platform(
                key=key,
                name=self.query_one("#cp-name", Input).value.strip(),
                scenario=self.query_one("#cp-scenario", Input).value.strip()
                or "custom",
                lut=float(self.query_one("#cp-lut", Input).value),
                ff=float(self.query_one("#cp-ff", Input).value),
                bram36=float(self.query_one("#cp-bram", Input).value),
                uram288=float(self.query_one("#cp-uram", Input).value),
                dsp=float(self.query_one("#cp-dsp", Input).value),
                dram_bw_gbps=dram_bw,
            )
            capacities = (
                platform.lut,
                platform.ff,
                platform.bram36,
                platform.uram288,
                platform.dsp,
            )
            if not platform.name or min(capacities) <= 0:
                raise ValueError("name and all resource capacities must be positive")
            if platform.dram_bw_gbps is not None and platform.dram_bw_gbps <= 0:
                raise ValueError("DRAM bandwidth must be positive when provided")
            platform_arg = self.query_one("#cp-arg", Input).value.strip()
            validate_platform(platform_arg)
            save_profile(self.profile_data, "platforms", key, {**asdict(platform), "platform_arg": platform_arg})
        except (OSError, ValueError) as error:
            message.update(f"[red]{error}[/red]")
            return

        self.platforms[key] = platform
        self.platform_build_args[key] = platform_arg
        self.selected_platform_key = key
        self._invalidate_recommendation()
        await self._refresh_platform_list()
        self._update_platform_summary()
        self.notify(f"Saved {platform.name}")
        self._show_main_step(0)

    async def _save_application(self) -> None:
        message = self.query_one("#application-message", Static)
        try:
            if self.application_editor_mode == "edit":
                key = self.editing_application_key
                if key is None:
                    raise ValueError("no application is being edited")
            else:
                key = _profile_key(self.query_one("#ca-key", Input).value)
                if key in self.applications:
                    raise ValueError(
                        "that application key already exists; select it and use Edit"
                    )

            mode = self.query_one("#ca-mode", Select).value
            if not isinstance(mode, str):
                raise ValueError("select a mode")
            application = design_selector.Application(
                key=key,
                name=self.query_one("#ca-name", Input).value.strip(),
                scenario=self.query_one("#ca-scenario", Input).value.strip()
                or "custom",
                mode=mode,
                config_overrides={
                    "WINDOW_LOG": int(self.query_one("#ca-window", Input).value),
                    "BLOCK_LOG": int(self.query_one("#ca-block", Input).value),
                    "CHAIN_LOG": int(self.query_one("#ca-chain", Input).value),
                    "HASH_TABLE_LOG": int(self.query_one("#ca-hash", Input).value),
                    "SRC_SHORT_HASH_LOG": int(self.query_one("#ca-short", Input).value),
                    "SRC_LONG_HASH_LOG": int(self.query_one("#ca-long", Input).value),
                    "DICT_CAPACITY_LOG": int(self.query_one("#ca-dict", Input).value),
                    "MAX_FILE_LOG": int(self.query_one("#ca-max-file", Input).value),
                },
            )
            if not application.name:
                raise ValueError("application name is required")
            config = design_selector.application_config(application)
            if application.mode == "dictionary":
                validate_dictionary_capacity(config)
            save_profile(self.profile_data, "applications", key, asdict(application))
        except (OSError, ValueError) as error:
            message.update(f"[red]{error}[/red]")
            return

        self.applications[key] = application
        self.selected_application_key = key
        self._update_manual_mode_label()
        self._invalidate_recommendation()
        await self._refresh_application_list()
        self._update_application_summary()
        self.notify(f"Saved {application.name}")
        self._show_main_step(1)

    @on(Button.Pressed)
    async def _button_pressed(self, event: Button.Pressed) -> None:
        button_id = event.button.id or ""
        if button_id in ("open-design", "open-dictionary", "open-benchmark",
                         "design-home", "dictionary-home", "benchmark-home"):
            modes = self.query_one("#modes", ContentSwitcher)
            if button_id == "open-design":
                modes.current = "body"
                self.screen.focus_next("#screens Button, #screens Input, #screens Select")
            elif button_id == "open-dictionary":
                modes.current = "dictionary"
                self.query_one(DictionaryGenerator).load_profiles(
                    self.applications, self.selected_application_key
                )
            elif button_id == "open-benchmark":
                modes.current = "benchmark"
                self.query_one("#benchmark-corpus", Input).focus()
            else:
                modes.current = "home"
                self.query_one("#open-" + button_id.removesuffix("-home"), Button).focus()
            return

        if button_id.startswith("platform-item-"):
            key = button_id.removeprefix("platform-item-")
            if key in self.platforms:
                self.selected_platform_key = key
                self._sync_selection_classes()
                self._update_platform_summary()
                self._invalidate_recommendation()
            return

        if button_id.startswith("application-item-"):
            key = button_id.removeprefix("application-item-")
            if key in self.applications:
                self.selected_application_key = key
                self._update_manual_mode_label()
                self._sync_selection_classes()
                self._update_application_summary()
                self._invalidate_recommendation()
            return

        if button_id == "wizard-previous":
            self.action_previous_step()
        elif button_id == "wizard-next":
            self.action_next_step()
        elif button_id == "platform-add":
            await self._open_platform_editor("add")
        elif button_id == "platform-edit":
            await self._open_platform_editor("edit")
        elif button_id == "cancel-platform-editor":
            self._show_main_step(0)
        elif button_id == "save-platform":
            await self._save_platform()
        elif button_id == "application-add":
            await self._open_application_editor("add")
        elif button_id == "application-edit":
            await self._open_application_editor("edit")
        elif button_id == "cancel-application-editor":
            self._show_main_step(1)
        elif button_id == "save-application":
            await self._save_application()
        elif button_id == "open-manual":
            self._show_aux_pane("manual-pane")
            self._update_manual_mode_label()
        elif button_id == "manual-back":
            self._show_main_step(3)
        elif button_id == "evaluate-manual":
            self._evaluate_manual()
        elif button_id == "use-manual":
            if self.manual_candidate is not None and self.manual_candidate.feasible:
                self.active_candidate = self.manual_candidate
                self._update_build_command()
                self._show_main_step(4)
        elif button_id == "refresh-build":
            self._update_build_command()
        elif button_id == "start-build":
            self._start_build()

    @on(Input.Changed)
    def _input_changed(self, event: Input.Changed) -> None:
        if event.input.id == "manual-layout":
            self._invalidate_manual()
        elif event.input.id in POLICY_INPUT_IDS:
            if event.input.id == "budget-percent":
                self._update_platform_summary()
            self._invalidate_recommendation()

    def _run_recommendation(self) -> bool:
        if self.selected_platform_key not in self.platforms:
            self.notify("Select a platform first.", severity="error")
            return False
        if self.selected_application_key not in self.applications:
            self.notify("Select an application first.", severity="error")
            return False
        assert self.selected_platform_key is not None
        assert self.selected_application_key is not None
        try:
            budget, frequency = self._policy()
            application = self.applications[self.selected_application_key]
            config = design_selector.application_config(application)
            result = design_selector.recommend(
                application=application,
                config=config,
                platform=self.platforms[self.selected_platform_key],
                budget_fraction=budget,
                target_frequency_mhz=frequency,
                input_bytes=self._input_bytes(config),
            )
        except (OSError, ValueError) as error:
            self.notify(f"Recommendation failed: {error}", severity="error")
            return False

        self.recommendation = result
        self.active_candidate = result.selected
        self._update_result()
        self._update_build_command()
        return True

    def _update_result(self) -> None:
        if self.recommendation is None:
            return
        result = self.recommendation
        selected = result.selected
        layout_text = selected.estimate.lz_sets
        self.query_one("#recommendation-layout", Static).update(
            f"{result.application.mode} · LZ_SETS={layout_text}"
        )
        self.query_one("#recommendation-detail", Static).update(self._throughput_detail(selected))

        for key in resource_model.RESOURCE_ORDER:
            value = selected.estimate.kernel[key]
            budget_percent = float(value.budget_percent or 0.0)
            device_percent = float(value.safe_device_percent or 0.0)
            fits = value.fits_budget is not False
            self.query_one(f"#bar-{key.lower()}", Static).update(
                self._render_meter(budget_percent, fits)
            )
            fit_text = "FIT" if fits else "OVER"
            self.query_one(f"#usage-{key.lower()}", Static).update(
                f"{budget_percent:6.1f}% budget · {device_percent:5.1f}% device · {fit_text}"
            )

        self._update_bandwidth(selected)

        alternatives = [
            "LZ_SETS=%s · %s" % (value.estimate.lz_sets,
                f"{value.throughput.mbps:.2f} MB/s" if value.throughput is not None else
                f"{value.total_engines} engines · LUT {value.estimate.kernel['LUT'].raw:,.0f}")
            for value in result.alternatives
        ]
        self.query_one("#alternatives", Static).update(
            "Alternatives\n" + ("\n".join(alternatives) if alternatives else "none")
        )

    def _evaluate_manual(self) -> None:
        output = self.query_one("#manual-output", Static)
        if self.selected_platform_key not in self.platforms:
            output.update("[red]Select a platform first.[/red]")
            return
        if self.selected_application_key not in self.applications:
            output.update("[red]Select an application first.[/red]")
            return
        assert self.selected_platform_key is not None
        assert self.selected_application_key is not None
        try:
            layout = resource_model.parse_lz_sets(
                self.query_one("#manual-layout", Input).value
            )
            application = self.applications[self.selected_application_key]
            mode_value = application.mode
            budget, frequency = self._policy()
            config = design_selector.application_config(application)
            candidate = design_selector.evaluate_candidate(
                mode=mode_value,
                layout=layout,
                config=config,
                platform=self.platforms[self.selected_platform_key],
                budget_fraction=budget,
                target_frequency_mhz=frequency,
                input_bytes=self._input_bytes(config),
            )
        except (OSError, ValueError) as error:
            self.manual_candidate = None
            output.update(f"[red]Invalid layout:[/red] {error}")
            self.query_one("#use-manual", Button).disabled = True
            return

        self.manual_candidate = candidate
        layout_text = candidate.estimate.lz_sets
        output.update(f"{candidate.estimate.mode} · LZ_SETS={layout_text}\n" + self._throughput_detail(candidate))

        for key in resource_model.RESOURCE_ORDER:
            value = candidate.estimate.kernel[key]
            budget_percent = float(value.budget_percent or 0.0)
            device_percent = float(value.safe_device_percent or 0.0)
            fits = value.fits_budget is not False
            self.query_one(f"#manual-bar-{key.lower()}", Static).update(
                self._render_meter(budget_percent, fits)
            )
            fit_text = "FIT" if fits else "OVER"
            self.query_one(f"#manual-usage-{key.lower()}", Static).update(
                f"{budget_percent:6.1f}% budget · {device_percent:5.1f}% device · {fit_text}"
            )

        self._update_bandwidth(candidate, prefix="manual-")
        self.query_one("#use-manual", Button).disabled = not candidate.feasible

    def _update_bandwidth(self, candidate: design_selector.Candidate, prefix: str = "") -> None:
        bandwidth = candidate.bandwidth
        if bandwidth is None or bandwidth.budget_percent is None:
            self.query_one(f"#{prefix}bar-dram", Static).update("—")
            self.query_one(f"#{prefix}usage-dram", Static).update(
                "Not calibrated" if bandwidth is None else
                f"{bandwidth.required_gbs:.2f} GB/s estimated · budget unspecified")
            self.query_one(f"#{prefix}resource-values", Static).update(
                "Feasibility covers LUT / FF / BRAM / URAM / DSP only.")
            return
        dram_percent = float(bandwidth.budget_percent or 0.0)
        dram_device_percent = (
            100.0 * bandwidth.required_gbs / bandwidth.platform_peak_gbs
            if bandwidth.platform_peak_gbs
            else 0.0
        )
        dram_fits = bandwidth.fits_budget is not False
        self.query_one(f"#{prefix}bar-dram", Static).update(
            self._render_meter(dram_percent, dram_fits)
        )
        dram_fit_text = "FIT" if dram_fits else "OVER"
        self.query_one(f"#{prefix}usage-dram", Static).update(
            f"{dram_percent:6.1f}% budget · {dram_device_percent:5.1f}% device · {dram_fit_text}"
        )
        self.query_one(f"#{prefix}resource-values", Static).update(
            "Bars are normalized to the configured DSE budget (100% = budget limit). "
            f"Device usage is shown separately. DRAM traffic factor={bandwidth.traffic_factor:.3f}x."
        )

    def _build_root(self) -> Path:
        return ROOT

    def _build_command(self) -> Optional[list[str]]:
        if self.active_candidate is None or not self.active_candidate.feasible:
            return None
        if self.selected_platform_key is None:
            return None
        platform_arg = self.platform_build_args.get(self.selected_platform_key, "")
        if not platform_arg:
            return None
        estimate = self.active_candidate.estimate
        command = design_selector.hardware_build_command(
            platform_arg, estimate.mode, estimate.lz_sets, estimate.config
        )
        frequency = self.active_candidate.throughput.target_frequency_mhz
        command.append(f"KERNEL_FREQ={int(frequency) if frequency.is_integer() else frequency}")
        return command

    def _update_build_command(self) -> None:
        widget = self.query_one("#build-command", Static)
        command = self._build_command()
        if self.active_candidate is None:
            widget.update("Select or evaluate a feasible layout first.")
        elif not self.active_candidate.feasible:
            widget.update("The active layout exceeds at least one configured budget.")
        elif command is None:
            widget.update(
                "No local make PLATFORM value is registered for this platform. "
                "Edit the platform profile and set Make PLATFORM to the installed XSA name."
            )
        else:
            widget.update(f"cd {shlex.quote(str(self._build_root()))}\n" + shlex.join(command))

    def _start_build(self) -> None:
        status = self.query_one("#build-status", Static)
        if self.build_process is not None and self.build_process.poll() is None:
            status.update(f"Build already running: PID {self.build_process.pid}")
            return
        command = self._build_command()
        if (
            command is None
            or self.active_candidate is None
            or not self.active_candidate.feasible
            or self.selected_platform_key is None
            or self.selected_application_key is None
        ):
            status.update(
                "[red]A feasible layout and a local PLATFORM value are required.[/red]"
            )
            return

        build_root = self._build_root()
        if not (build_root / 'Makefile').is_file():
            status.update(f"[red]Build project missing:[/red] {build_root}")
            return
        BUILD_PLAN_DIR.mkdir(parents=True, exist_ok=True)
        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
        layout_slug = "_".join(str(value) for value in self.active_candidate.layout)
        base = BUILD_PLAN_DIR / f"{stamp}_{self.selected_platform_key}_{layout_slug}"
        manifest_path = base.with_suffix(".json")
        log_path = base.with_suffix(".log")
        manifest = {
            "created_utc": datetime.now(timezone.utc).isoformat(),
            "platform": asdict(self.platforms[self.selected_platform_key]),
            "application": asdict(self.applications[self.selected_application_key]),
            "candidate": design_selector.candidate_to_dict(self.active_candidate),
            "command": command,
            "working_directory": str(build_root),
        }
        manifest_path.write_text(
            json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
        log_file = log_path.open("wb")
        try:
            self.build_process = subprocess.Popen(
                command,
                cwd=build_root,
                stdout=log_file,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
        except OSError as error:
            log_file.close()
            status.update(f"[red]Failed to start build:[/red] {error}")
            return
        log_file.close()
        self.build_log_path = log_path
        status.update(
            "[green]RUNNING[/green] PID %d\nmanifest: %s\nlog: %s"
            % (self.build_process.pid, manifest_path, log_path)
        )

    def _poll_build(self) -> None:
        if self.build_process is None:
            return
        return_code = self.build_process.poll()
        if return_code is None:
            return
        state = "SUCCESS" if return_code == 0 else "FAILED"
        color = "green" if return_code == 0 else "red"
        self.query_one("#build-status", Static).update(
            "[%s]%s[/%s] return_code=%d\nlog: %s"
            % (color, state, color, return_code, self.build_log_path)
        )
        self.build_process = None

    def action_previous_step(self) -> None:
        if self.query_one("#modes", ContentSwitcher).current != "body":
            return
        current = self.query_one("#screens", ContentSwitcher).current
        if current in AUX_PANE_IDS:
            return
        if self.current_main_step > 0:
            self._show_main_step(self.current_main_step - 1)

    def action_next_step(self) -> None:
        if self.query_one("#modes", ContentSwitcher).current != "body":
            return
        current = self.query_one("#screens", ContentSwitcher).current
        if current in AUX_PANE_IDS:
            return
        if self.current_main_step >= len(MAIN_STEP_IDS) - 1:
            return
        if self._can_advance():
            self._show_main_step(self.current_main_step + 1)


def main() -> None:
    try:
        app = ResourceConfigurator()
    except (OSError, ValueError) as error:
        raise SystemExit(f"Cannot load {PROFILE_PATH}: {error}") from error
    app.run()


if __name__ == "__main__":
    main()
