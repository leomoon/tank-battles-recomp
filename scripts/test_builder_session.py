"""Exercise the GUI's actual subprocess boundary without game files or a build."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

from builder_session import Engine, engine_command
import builder_session


class BootstrapTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="builder startup ü ")
        self.addCleanup(self.directory.cleanup)
        self.logs = Path(self.directory.name)

    def run_engine(self, code, timeout=1):
        engine = Engine([sys.executable, "-u", "-c", code], self.logs, startup_timeout=timeout)
        self.assertTrue(engine.wait(15), "bootstrap worker hung")
        events = []
        while not engine.events.empty():
            events.append(engine.events.get_nowait())
        return engine, events

    def test_real_python_preflight_and_result(self):
        engine, events = self.run_engine('print(\'{"event":"result","ok":true}\', flush=True)')
        self.assertTrue(any(e.get("ok") for e in events))
        log = engine.log_path.read_text(encoding="utf-8")
        self.assertIn("Preflight exit=0", log)
        self.assertIn("Popen succeeded; pid=", log)
        self.assertIn("Engine exit=0", log)
        self.assertFalse(engine.control_path.exists())

    def test_silent_start_is_bounded_and_retried_once(self):
        engine, events = self.run_engine("import time; time.sleep(60)", timeout=0.5)
        log = engine.log_path.read_text(encoding="utf-8")
        self.assertEqual(log.count("Popen succeeded; pid="), 2)
        self.assertIn("did not start", next(e["error"] for e in events if e.get("event") == "result"))
        self.assertIsNotNone(engine.process.poll())

    def test_output_without_newline_counts_as_startup(self):
        engine, events = self.run_engine("import sys,time; sys.stdout.write('alive');sys.stdout.flush();time.sleep(1)", timeout=0.5)
        self.assertEqual(engine.log_path.read_text(encoding="utf-8").count("Popen succeeded; pid="), 1)
        self.assertIn(dict(event="log", line="alive"), events)

    def test_nonzero_exit_keeps_traceback_and_exit_code(self):
        engine, events = self.run_engine("raise RuntimeError('fixture startup failure')")
        self.assertEqual(events[-1], dict(event="exit", status=1))
        self.assertTrue(any("fixture startup failure" in e.get("line", "") for e in events))
        self.assertEqual(engine.log_path.read_text(encoding="utf-8").count("Popen succeeded; pid="), 1)

    def test_cancel_uses_control_file_with_devnull_stdin(self):
        code = """import pathlib,sys,time
print('started', flush=True)
assert sys.stdin.read() == ''
p=pathlib.Path(sys.argv[-1])
while p.read_text() != 'cancel': time.sleep(.02)
print('{"event":"result","ok":false,"cancelled":true}', flush=True)
"""
        engine = Engine([sys.executable, "-u", "-c", code], self.logs)
        deadline = time.monotonic() + 5
        while engine.process is None and time.monotonic() < deadline:
            time.sleep(0.02)
        engine.cancel()
        self.assertTrue(engine.wait(10))
        self.assertIsNotNone(engine.process.poll())
        self.assertFalse(engine.control_path.exists())

    def test_missing_interpreter_preserves_parent_log(self):
        engine = Engine([str(self.logs / "absent-python.exe"), "-c", "pass"], self.logs)
        self.assertTrue(engine.wait(5))
        log = engine.log_path.read_text(encoding="utf-8")
        self.assertIn("absent-python.exe", log)
        self.assertIn("Startup failure", log)

    def test_production_control_file_watchdog_cancels(self):
        code = """import sys,time
sys.path.insert(0,sys.argv[1])
from setup_engine import Children,Cancelled,install_cancellation
try:
 install_cancellation(Children(),False,sys.argv[-1])
 print('started',flush=True)
 while True: time.sleep(.02)
except Cancelled:
 print('{"event":"result","ok":false,"cancelled":true}',flush=True)
"""
        engine = Engine([sys.executable, "-u", "-c", code, str(Path(builder_session.__file__).parent)], self.logs)
        self.addCleanup(lambda: (engine.cancel(), engine.wait(10)))
        deadline = time.monotonic() + 15
        ready = False
        while time.monotonic() < deadline:
            if not engine.events.empty():
                ready |= engine.events.get_nowait().get("line") == "started"
            if ready:
                break
            time.sleep(.02)
        self.assertTrue(ready)
        engine.cancel()
        self.assertTrue(engine.wait(10))
        self.assertEqual(engine.process.returncode, 0)

    def test_stale_parent_heartbeat_stops_engine(self):
        control = self.logs / "dead-parent.control"
        control.write_text("running")
        old = time.time() - 60
        os.utime(control, (old, old))
        code = """import sys,time
sys.path.insert(0,sys.argv[1])
from setup_engine import Children,Cancelled,install_cancellation
try:
 install_cancellation(Children(),False,sys.argv[2])
 while True: time.sleep(.02)
except Cancelled: sys.exit(130)
"""
        result = subprocess.run([sys.executable, "-u", "-c", code, str(Path(builder_session.__file__).parent), str(control)],
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 130, result.stderr.decode("utf-8", "replace"))

    def test_engine_command_is_unbuffered_without_stdin_control(self):
        command = engine_command({})
        self.assertIn("-u", command)
        self.assertNotIn("--stdin-control", command)

    @unittest.skipUnless(os.name == "nt", "Windows pythonw parent")
    def test_engine_can_start_from_pythonw_parent(self):
        parent = Path(sys.executable).with_name("pythonw.exe")
        if not parent.exists():
            self.skipTest("pythonw is not installed")
        script = self.logs / "parent.py"
        result = self.logs / "parent-result.json"
        script.write_text("""import json,sys
from pathlib import Path
sys.path.insert(0,sys.argv[1])
from builder_session import Engine
e=Engine([sys.executable.replace('pythonw.exe','python.exe'),'-u','-c','print(123,flush=True)'],Path(sys.argv[2]))
done=e.wait(15)
Path(sys.argv[3]).write_text(json.dumps({'done':done,'exit':e.process.poll() if e.process else None}))
""", encoding="utf-8")
        child = subprocess.Popen([str(parent), str(script), str(Path(builder_session.__file__).parent), str(self.logs), str(result)])
        self.assertEqual(child.wait(timeout=20), 0)
        self.assertEqual(json.loads(result.read_text()), dict(done=True, exit=0))


if __name__ == "__main__":
    unittest.main()
