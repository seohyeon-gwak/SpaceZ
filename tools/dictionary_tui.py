"""Build a kernel dictionary from a saved SpaceZ application."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from textual import on, work
from textual.app import ComposeResult
from textual.containers import Horizontal, Vertical, VerticalScroll
from textual.widgets import Button, Input, Label, Select, Static

from ensure_zstd import ensure_zstd
from models import design_selector, resource_model

ROOT = Path(__file__).resolve().parents[1]
LAYOUT_KEYS = ("DICT_CAPACITY_LOG", "CHAIN_LOG", "HASH_TABLE_LOG")


def build_converter(folder, config):
    ensure_zstd()
    # The Make target regenerates kernel sources, so use a private build tree.
    for name in ("Makefile", "makefile_us_alveo.mk", "utils.mk"):
        shutil.copy2(ROOT / name, folder)
    for name in ("src", "tools", "third_party/zstd/lib"):
        shutil.copytree(ROOT / name, folder / name, ignore=shutil.ignore_patterns(
            "gen_*.*pp", "gen_connectivity.ini", "kernel_dict_builder",
            "__pycache__", "obj", "*.a", "*.o", "*.d",
        ))
    defines = " ".join(
        f"-D{resource_model.CONFIG_MACROS[key][0]}={config[key]}"
        for key in resource_model.CONFIG_KEYS if key not in resource_model.FIXED_BURSTS
    )
    subprocess.run(
        ["make", "-j2", "kernel_dict_builder", "ZSTD_MODE=dictionary",
         "RESOURCE_CFG_DEFINES=" + defines],
        cwd=folder, check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    return folder / "tools" / "kernel_dict_builder"


class DictionaryGenerator(VerticalScroll):
    def compose(self) -> ComposeResult:
        self.busy = False
        self.profiles = {}
        self.pending = None
        self.suggested = ""
        with Vertical(id="dict-form"):
            yield Static("Generate Kernel Dictionary", classes="pane-title")
            yield Label("Application")
            yield Select([], id="dict-profile", prompt="Select a dictionary application")
            yield Static(id="dict-layout", markup=False)
            yield Label("Source dictionary")
            yield Input(placeholder="/path/to/trained.dict", id="dict-source")
            yield Label("Output file")
            yield Input(placeholder="/path/to/trained.kdict", id="dict-output")
            with Horizontal(classes="action-row"):
                yield Button("Generate", id="dict-generate", classes="primary")
                yield Button("Cancel", id="dict-cancel", classes="secondary")
                yield Button("Home", id="dictionary-home", classes="secondary")
            yield Static(id="dict-status", markup=False)

    def load_profiles(self, applications, selected):
        if self.busy:
            return
        self._cancel()
        self.profiles = {k: v for k, v in applications.items() if v.mode == "dictionary"}
        menu = self.query_one("#dict-profile", Select)
        previous = menu.value
        menu.set_options((v.name, k) for k, v in self.profiles.items())
        menu.disabled = not self.profiles
        menu.value = next((k for k in (selected, previous) if k in self.profiles),
                          next(iter(self.profiles), Select.NULL))
        self._profile_changed()
        self.query_one("#dict-source", Input).focus()

    @on(Select.Changed, "#dict-profile")
    def _profile_changed(self):
        self._cancel()
        profile = self.profiles.get(self.query_one("#dict-profile", Select).value)
        self.config = None
        message = "Select a dictionary application."
        if not self.profiles:
            message = "Add a dictionary application in Design Explorer first."
        elif profile:
            try:
                self.config = design_selector.application_config(profile)
                message = "   ".join(f"{k}  {self.config[k]}" for k in LAYOUT_KEYS)
            except (ValueError, OSError, KeyError) as error:
                message = str(error)
        self.query_one("#dict-layout", Static).update(message)
        self.query_one("#dict-generate", Button).disabled = self.config is None or self.busy

    @on(Input.Changed, "#dict-source")
    def _suggest_output(self, event):
        output = self.query_one("#dict-output", Input)
        source = Path(event.value.strip())
        suggestion = str(source.with_suffix(".kdict")) if source.name else ""
        if not output.value or output.value == self.suggested:
            output.value = suggestion
        self.suggested = suggestion

    @on(Input.Changed, "#dict-source")
    @on(Input.Changed, "#dict-output")
    @on(Button.Pressed, "#dict-cancel")
    def _cancel(self):
        self.pending = None
        button = self.query_one("#dict-generate", Button)
        button.label = "Generate"
        button.set_class(False, "danger")
        self.query_one("#dict-cancel", Button).display = False
        self.query_one("#dict-status", Static).update("")

    @on(Button.Pressed, "#dict-generate")
    def _generate(self):
        if self.busy or self.config is None:
            return
        status = self.query_one("#dict-status", Static)
        try:
            source, output = (Path(self.query_one("#dict-" + name, Input).value.strip())
                              .expanduser().absolute() for name in ("source", "output"))
            if not source.is_file():
                raise ValueError("Choose a readable Zstandard dictionary.")
            if output.suffix != ".kdict" or not output.parent.is_dir():
                raise ValueError("Choose a .kdict file in an existing directory.")
            if output.is_symlink() or (output.exists() and not output.is_file()):
                raise ValueError("Choose a regular output file.")
            existing = output.stat() if output.exists() else None
            if existing and source.samefile(output):
                raise ValueError("Choose a different output file from the source.")
        except (ValueError, RuntimeError, OSError) as error:
            status.update(str(error))
            return
        if existing and self.pending != (output, existing):
            self.pending = (output, existing)
            button = self.query_one("#dict-generate", Button)
            button.label = "Overwrite"
            button.add_class("danger")
            self.query_one("#dict-cancel", Button).display = True
            status.update(f"Replace {output}?")
            return
        self._cancel()
        self._set_busy(True)
        status.update("Building the dictionary converter…")
        self._convert(source, output, existing, self.config, status)

    def _set_busy(self, busy):
        self.busy = busy
        for widget in self.query("Input, Select, #dict-generate"):
            widget.disabled = busy

    @work(thread=True)
    def _convert(self, source, output, existing, config, status):
        try:
            with tempfile.TemporaryDirectory() as tmp:
                converter = build_converter(Path(tmp), config)
                self.app.call_from_thread(status.update, "Generating kernel dictionary…")
                with tempfile.TemporaryDirectory(dir=output.parent) as staging:
                    image = Path(staging) / "image.kdict"
                    subprocess.run([str(converter), str(source), str(image)], check=True,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                    size = image.stat().st_size
                    if not size:
                        raise ValueError("The converter produced an empty file.")
                    if existing is None:
                        os.link(image, output)
                    elif not output.is_symlink() and output.stat() == existing:
                        image.replace(output)
                    else:
                        raise ValueError("Output changed during conversion. Try again.")
            message = f"Generated {output} ({size:,} bytes)"
        except subprocess.CalledProcessError as error:
            message = "Failed: " + (error.stdout.strip() or str(error))[-750:]
        except (ValueError, OSError) as error:
            message = f"Failed: {error}"
        self.app.call_from_thread(self._set_busy, False)
        self.app.call_from_thread(status.update, message)
