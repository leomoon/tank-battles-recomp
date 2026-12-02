import json,tempfile,unittest
from pathlib import Path
from relay_cadence_report import report
class CadenceReport(unittest.TestCase):
 def test_refreshes_are_not_completed_frames_and_gaps_remain_visible(self):
  with tempfile.TemporaryDirectory() as d:
   p=Path(d)/'pacing';g=Path(d)/'gameplay'
   p.write_text(json.dumps(dict(start_ns=100,end_ns=2000000100,complete=True,dropped=0,events=0))+'\n')
   g.write_text(json.dumps(dict(monotonic_ns=2000000100,elapsed_ns=2000000000,events=[[0,500000000,1500000000],[0,1500000000],[0,500000000,1000000000,1500000000]]))+'\n')
   r=report(p,g)
   self.assertEqual(r['completed_frames']['count'],2)
   self.assertEqual(r['window_presents']['count'],4)
   self.assertEqual(r['completed_frames']['gaps_ms']['maximum'],1500)
   p.write_text(json.dumps(dict(start_ns=100,end_ns=2000000100,complete=True,dropped=1,events=0))+'\n')
   self.assertFalse(report(p,g)['pacing_lossless'])
   p.write_text(json.dumps(dict(start_ns=100,end_ns=2000000100,complete=False,dropped=0,events=0))+'\n')
   with self.assertRaises(ValueError):report(p,g)
