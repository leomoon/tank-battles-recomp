"""Builder inputs, setup process, progress, and preferences shared by the desktop windows."""
from __future__ import annotations

import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import threading
import time
import uuid

from player_folder import default_output, launcher_name, launcher_path
from setup_engine import STAGES

ROOT = Path(__file__).resolve().parents[1]
LOG_LINES = 4000
FIELDS = (
    ("pkg", "Game package (.pkg)", ("*.pkg", "*.PKG")),
    ("unlock", "Unlock (.edat)", ("*.edat", "*.EDAT")),
    ("elf", "Decrypted EBOOT.elf", ("*.elf", "*.ELF")),
    ("output", "Install to", ()),
    ("keys", "SELF keys (instead of an ELF)", ("*",)),
    ("rap", "RAP (license-2 unlocks only)", ("*.rap", "*.RAP")),
    ("workspace", "Workspace (several GB)", ()),
)
STAGE_SYMBOLS = {"waiting": "  ", "started": "> ", "reused": "= ", "done": "+ ", "failed": "x ", "cancelled": "- "}


def settings_path() -> Path:
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA") or Path.home() / "AppData/Roaming") / "TankBattlesRecomp"
    elif sys.platform == "darwin":
        base = Path.home() / "Library/Application Support/Tank Battles Recomp"
    else:
        config = os.environ.get("XDG_CONFIG_HOME")
        base = (Path(config) if config and Path(config).is_absolute() else Path.home() / ".config") / "tank-battles-recomp"
    return base / "builder.json"


def load_settings() -> dict:
    try:
        values = json.loads(settings_path().read_text())
        return values if isinstance(values, dict) else {}
    except (OSError, ValueError):
        return {}


def save_settings(values: dict) -> None:
    path = settings_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(values, indent=2) + "\n")


def engine_command(values: dict) -> list[str]:
    """The setup engine invocation for the chosen inputs. Paths only; no secrets."""
    python = Path(sys.executable)
    if python.name.lower() == "pythonw.exe":
        python = python.with_name("python.exe")
    command = [str(python), "-E", "-s", "-u", str(ROOT / "scripts/setup_engine.py"), "--json"]
    if values.get("workspace"):
        command += ["--workspace", values["workspace"]]
    for option, key in (("--pkg", "pkg"), ("--unlock", "unlock"), ("--elf", "elf"), ("--keys", "keys"), ("--rap", "rap")):
        if values.get(key):
            command += [option, values[key]]
    command += ["--output", values.get("output") or str(default_output())]
    if values.get("jobs"):
        command += ["--jobs", str(values["jobs"])]
    return command


def check_values(values: dict) -> list[str]:
    """Problems the window can name before starting; the engine checks the rest."""
    problems = []
    for key, label in (("pkg", "Game package"), ("unlock", "Unlock file"), ("elf", "Decrypted EBOOT.elf"),
                       ("keys", "SELF keys"), ("rap", "RAP file")):
        if values.get(key) and not Path(values[key]).is_file():
            problems.append(f"{label} not found: {values[key]}")
    if not values.get("pkg") and not values.get("previous_build"):
        problems.append("Choose your purchased Tank Battles package (.pkg).")
    return problems


class Model:
    """Build state from engine events, independent of the window toolkit."""

    def __init__(self):
        self.stages = {name: "waiting" for name, _ in STAGES}
        self.progress = None          # (done, total) for the running stage
        self.lines: list[str] = []
        self.log_count = 0
        self.result: dict | None = None
        self.log_path = None

    def apply(self, event: dict) -> None:
        kind = event.get("event")
        if kind == "stage":
            self.stages[event["stage"]] = event["state"]
            if event["state"] in ("started", "done", "reused"):
                self.progress = None
        elif kind == "progress":
            self.progress = (event["done"], event["total"])
        elif kind == "log":
            self.lines.append(event["line"])
            self.log_count += 1
            del self.lines[:-LOG_LINES]
        elif kind == "result":
            self.result = event
            self.log_path = event.get("log")

    def log_update(self, seen: int) -> tuple[int, list[str]]:
        """Return the number of expired displayed lines and the unread lines."""
        first = self.log_count - len(self.lines)
        previously_first = max(0, seen - LOG_LINES)
        expired = min(first, seen) - previously_first
        return expired, self.lines[max(0, seen - first):]

    def problems(self) -> list[str]:
        """The failed input checks, as the engine printed them."""
        found, lines = [], self.lines
        for index, line in enumerate(lines):
            if line.startswith("[error] "):
                action = lines[index + 1].strip() if index + 1 < len(lines) and lines[index + 1].startswith("  ") else ""
                found.append(line[len("[error] "):] + (f": {action}" if action else ""))
        return found


class Engine:
    """Bootstrap off the UI thread; retain diagnostics even when Python never starts."""
    def __init__(self, command: list[str], log_dir: Path, startup_timeout=15):
        log_dir.mkdir(parents=True, exist_ok=True)
        self.log_path = log_dir / ("bootstrap-" + uuid.uuid4().hex + ".log")
        self.control_path = self.log_path.with_suffix(".control")
        self.command = command
        self.startup_timeout = startup_timeout
        self.process = None
        self.events: queue.Queue = queue.Queue()
        self.cancelled = threading.Event()
        self.finished = threading.Event()
        # Created by the window, before preflight or Popen can fail.
        self.log_path.write_text("Builder bootstrap\ncommand=" + subprocess.list2cmdline(command) +
                                 "\nparent_python=" + sys.executable + "\ncwd=" + str(ROOT) + "\n", encoding="utf-8")
        self.control_path.write_text("running")
        self.events.put(dict(event="log", line=f"[bootstrap] Log: {self.log_path}"))
        threading.Thread(target=self._run, daemon=True).start()

    def _log(self, text):
        with self.log_path.open("a", encoding="utf-8") as log:
            log.write(text + "\n")
        self.events.put(dict(event="log", line="[bootstrap] " + text))

    @staticmethod
    def _options(recovery=False):
        options = dict(stdin=subprocess.DEVNULL, cwd=str(ROOT))
        if os.name == "nt":
            options["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP | (
                subprocess.CREATE_NEW_CONSOLE if recovery else subprocess.CREATE_NO_WINDOW)
            if recovery:
                startup = subprocess.STARTUPINFO()
                startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
                startup.wShowWindow = subprocess.SW_HIDE
                options["startupinfo"] = startup
        else:
            options["start_new_session"] = True
        return options

    def _event(self, line):
        line = line.rstrip("\r")
        try:
            event = json.loads(line)
            if not isinstance(event, dict) or not isinstance(event.get("event"), str):
                raise ValueError("Not an engine event")
        except ValueError:
            event = dict(event="log", line=line)
        self.events.put(event)

    def _run(self):
        status = -1
        try:
            probe = [self.command[0], "-E", "-s", "-u", "-c", "import sys; print(sys.version, flush=True)"]
            self._log("Python preflight: " + subprocess.list2cmdline(probe))
            for attempt in range(2):
                if self.cancelled.is_set():
                    self.events.put(dict(event="result", ok=False, cancelled=True,
                                         error="Setup was cancelled.", log=str(self.log_path)))
                    return
                try:
                    checked = subprocess.run(probe, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                             timeout=self.startup_timeout, **self._options(recovery=bool(attempt)))
                    self._log(f"Preflight exit={checked.returncode}: {checked.stdout.decode('utf-8', 'replace').strip()}")
                    if checked.returncode or not checked.stdout.strip():
                        raise RuntimeError("Bundled Python preflight failed")
                    break
                except (OSError, subprocess.TimeoutExpired) as error:
                    self._log(f"Preflight attempt {attempt + 1} failed: {error!r}")
                    if attempt:
                        raise
            for attempt in range(2):
                if self.cancelled.is_set():
                    break
                command = [*self.command, "--control-file", str(self.control_path)]
                output_path = self.log_path.with_suffix(f".attempt-{attempt + 1}.log")
                self._log(f"Attempt {attempt + 1}; recovery={bool(attempt)}; output={output_path}; command=" + subprocess.list2cmdline(command))
                try:
                    with output_path.open("wb", buffering=0) as output:
                        self.process = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT,
                                                        **self._options(recovery=bool(attempt)))
                    self._log(f"Popen succeeded; pid={self.process.pid}")
                except OSError as error:
                    self._log(f"Popen failed: {error!r}")
                    if attempt == 0:
                        continue
                    raise
                started = time.monotonic()
                received = False
                pending = b""
                cancel_started = None
                with output_path.open("rb") as output:
                    while True:
                        chunk = output.read()
                        if chunk:
                            received = True   # Includes output without a trailing newline.
                            pending += chunk
                            while b"\n" in pending:
                                line, pending = pending.split(b"\n", 1)
                                if line.strip():
                                    self._event(line.decode("utf-8", "replace"))
                            if len(pending) > 65536:
                                self._event(pending.decode("utf-8", "replace"))
                                pending = b""
                        status = self.process.poll()
                        if status is not None:
                            # Read again after observing exit so the final event is not lost.
                            pending += output.read()
                            for line in pending.decode("utf-8", "replace").splitlines():
                                if line.strip():
                                    self._event(line)
                            break
                        if self.cancelled.is_set():
                            if cancel_started is None:
                                self.control_path.write_text("cancel")
                                cancel_started = time.monotonic()
                            if time.monotonic() - cancel_started > 5:
                                from setup_engine import Children
                                Children.stop(self.process)
                        else:
                            self.control_path.touch()  # Parent liveness for the engine.
                        if not received and time.monotonic() - started >= self.startup_timeout:
                            self.process.kill()  # No engine output: pipeline has not started.
                            status = self.process.wait(timeout=5)
                            self._log(f"The build engine did not start within {self.startup_timeout}s; exit={status}")
                            break
                        time.sleep(0.05)
                self._log(f"Engine exit={status}; output_received={received}")
                if self.cancelled.is_set() or received:
                    break  # Never replay a build that may have started doing work.
                if attempt == 1:
                    raise RuntimeError(f"The build engine did not start (exit {status})")
                self._log("Retrying engine startup once.")
            if self.cancelled.is_set():
                self.events.put(dict(event="result", ok=False, cancelled=True,
                                     error="Setup was cancelled.", log=str(self.log_path)))
        except Exception as error:
            self._log(f"Startup failure: {error!r}")
            self.events.put(dict(event="result", ok=False, error=f"Could not start the build engine: {error}",
                                 action=f"See {self.log_path}", log=str(self.log_path)))
        finally:
            try:
                self.control_path.unlink(missing_ok=True)
            except OSError:
                pass
            self.events.put(dict(event="exit", status=status))
            self.finished.set()

    def cancel(self):
        self.cancelled.set()

    def wait(self, timeout=None):
        return self.finished.wait(timeout)


class BuilderSession:
    """Shared build lifecycle for both desktop front ends."""

    def __init__(self):
        self.saved = load_settings()
        self.engine: Engine | None = None
        self.model = Model()
        self.message = ""
        self.success: bool | None = None
        self.output: Path | None = None

    def start(self, chosen: dict) -> bool:
        chosen["previous_build"] = self.saved.get("previous_build")
        problems = check_values(chosen)
        if problems:
            self.message, self.success = "\n".join(problems), False
            return False
        try:
            save_settings(chosen)
            from install_layout import Layout
            workspace = Layout(ROOT, chosen.get("workspace")).workspace
            self.engine = Engine(engine_command(chosen), workspace / "logs")
        except (OSError, ValueError) as error:
            self.message, self.success = f"Could not start the build. {error}", False
            return False
        self.saved = chosen
        self.model = Model()
        self.model.log_path = str(self.engine.log_path)
        self.output = Path(chosen["output"] or default_output())
        self.message, self.success = "Building. You can cancel and continue later.", None
        return True

    def poll(self) -> bool:
        if self.engine is None:
            return False
        changed = False
        while True:
            try:
                event = self.engine.events.get_nowait()
            except queue.Empty:
                return changed
            changed = True
            if event["event"] == "exit":
                break
            self.model.apply(event)
        self.engine = None
        result = self.model.result or {
            "ok": False, "error": f"The build stopped unexpectedly (exit {event['status']}).",
            "action": f"See {self.model.log_path}. Press Build to retry.",
        }
        self.success = bool(result.get("ok"))
        if self.success:
            self.message = f"Done. Your game is in {self.output}. Saves and settings are kept when you rebuild."
            self.saved["previous_build"] = True
            try:
                save_settings(self.saved)
            except OSError as error:
                self.message += f" Could not save the builder settings. {error}"
        else:
            details = "\n".join(self.model.problems())
            self.message = f"{result.get('error', '')} {result.get('action', '')}".strip()
            if details:
                self.message += f"\n{details}"
        return changed

    def cancel(self) -> None:
        if self.engine:
            self.message = "Cancelling. Finished stages are kept."
            self.engine.cancel()


def open_path(path: Path) -> None:
    if os.name == "nt":
        os.startfile(str(path))  # noqa: S606 - opens the user's own folder
    elif sys.platform == "darwin":
        subprocess.Popen(["open", str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        subprocess.Popen(["xdg-open", str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def play(output: Path) -> None:
    if sys.platform == "darwin" and output.suffix == ".app":
        subprocess.Popen(["open", str(output)])      # Launch Services, as a double-click does
        return
    launcher = launcher_path(output)
    options = {"cwd": str(output)}
    if os.name == "nt":
        options["creationflags"] = subprocess.DETACHED_PROCESS
    else:
        options["start_new_session"] = True
    subprocess.Popen([str(launcher)], **options)


def output_folder(values: dict) -> Path:
    return Path(values.get("output") or default_output())


def browse_output(values: dict) -> None:
    output = output_folder(values)
    if sys.platform == "darwin" and output.suffix == ".app":
        output = output.parent   # Show the app and its portable data, rather than launching it.
    open_path(output if output.exists() else output.parent if output.parent.exists() else Path.home())
