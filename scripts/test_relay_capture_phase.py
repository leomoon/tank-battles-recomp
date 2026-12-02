import json,subprocess,sys,tempfile,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
class PhaseCleanup(unittest.TestCase):
 def test_cancelled_phase_removes_artificial_conditions(self):
  with tempfile.TemporaryDirectory() as d:
   r=Path(d);(r/'B').mkdir()
   child=subprocess.Popen([sys.executable,str(ROOT/'scripts/relay_capture_phase.py'),'--fixture',d,'--run','fixture','--label','cancel','--delay-ms','30'],stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
   try:
    self.assertIn('Settling phase',child.stdout.readline())
    self.assertEqual(json.loads((r/'B/conditions.json').read_text())['delay_ms'],30)
    child.terminate();child.communicate(timeout=3)
    self.assertEqual(json.loads((r/'B/conditions.json').read_text())['delay_ms'],0)
   finally:
    if child.poll() is None:child.kill();child.communicate()
