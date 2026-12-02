import json,tempfile,unittest
from pathlib import Path
from pacing_report import report, frame_accounting, update_timing, received_intervals

class PacingReportTests(unittest.TestCase):
 def write(self,root,**changes):
  header=dict(schema=1,clock='host_monotonic_ns',events=1,start_ns=100,end_ns=200,complete=True,dropped=0)
  header.update(changes)
  event=dict(ns=150,kind=3,correction_u32=1000)
  path=Path(root)/'trace.jsonl';path.write_text(json.dumps(header)+'\n'+json.dumps(event)+'\n');return path
 def test_correction_only_trace_does_not_invent_pacing_observations(self):
  with tempfile.TemporaryDirectory() as root:
   value=report(self.write(root))
   self.assertEqual(value['correction_us']['mean'],1000)
   self.assertIsNone(value['deadline_lateness_guest_us'])
   self.assertTrue(value['usable_timeline'])
 def test_dropped_and_interrupted_traces_are_not_complete_timelines(self):
  with tempfile.TemporaryDirectory() as root:
   self.assertFalse(report(self.write(root,dropped=1))['usable_timeline'])
   self.assertFalse(report(self.write(root,complete=False))['usable_timeline'])
 def test_truncated_trace_and_wrong_clock_rejected(self):
  with tempfile.TemporaryDirectory() as root:
   with self.assertRaisesRegex(ValueError,'Incomplete'):report(self.write(root,events=2))
   with self.assertRaisesRegex(ValueError,'schema'):report(self.write(root,clock='guest_clock'))


 def test_frame_correlation_requires_an_exact_clock_mapping(self):
  with tempfile.TemporaryDirectory() as root:
   path=self.write(root)
   budget=Path(root)/'budget.trace';budget.write_text('# ps3_ftrace dropped=0\n8 1 0 0 0.000 0.000\n8 1 0 0 0.100 0.100\n')
   log=Path(root)/'startup.log';log.write_text('[frame-budget] base_monotonic_ns=100\n')
   result=report(path,budget,log)['frame_correlation']
   self.assertEqual(result['base_monotonic_ns'],100)
   self.assertEqual(result['events_inside_complete_frames'],1)
   budget.write_text('# ps3_ftrace dropped=0\n8 1 0 0 100.000 100.000\n8 1 0 0 200.000 200.000\n')
   with self.assertRaisesRegex(ValueError,'overlap'):report(path,budget,log)
   log.write_text('')
   with self.assertRaisesRegex(ValueError,'clock mapping'):report(path,budget,log)

class UpdateTimingTests(unittest.TestCase):
 def test_delta_uses_update_boundaries_and_excludes_uncaptured_preceding_time(self):
  rows=[dict(kind=18,ns=1000000000,interval_bits=0x3f800000),
        dict(kind=18,ns=1010000000,interval_bits=0x3c23d70a),
        dict(kind=18,ns=1020000000,interval_bits=0x3c23d70a)]
  result=update_timing(rows)
  self.assertAlmostEqual(result['delta_per_wall_second'],1.,places=6)
  self.assertEqual(result['update_hz'],100.)
  self.assertIsNone(update_timing(rows[:1]))
  rows[-1]['interval_bits']=0x7fc00000
  with self.assertRaisesRegex(ValueError,'Invalid'):update_timing(rows)

class FrameAccountingTests(unittest.TestCase):
 def test_clock_mapping_and_exclusive_overlap(self):
  base=1000000000
  # A 20 ms frame; pacing covers [2,10], semaphore [8,15].
  events=[dict(kind=1,object=1,ns=base+2000000),
          dict(kind=2,object=1,ns=base+10000000,correction_u32=2000,interval_bits=0x3c888889,flags=0),
          dict(kind=9,object=1,ns=base+16000000),dict(kind=3,ns=base+21000000)]
  events.insert(0,dict(kind=3,ns=base-1))
  spans=[(8,0,0,0,0.,0.),(8,0,0,0,20.,20.),(37,1,1,0,8.,15.),
         (37,2,1,0,0.,20.)] # other thread must not enter main accounting
  result=frame_accounting(events,spans,base)
  row=result['timeline'][0]
  self.assertEqual(result['frames'],1)
  self.assertEqual([row[k] for k in ('pacing_only_ms','semaphore_only_ms','overlapping_wait_ms','remaining_ms')],[6.,5.,2.,7.])
  self.assertEqual(sum(row[k] for k in ('pacing_only_ms','semaphore_only_ms','overlapping_wait_ms','remaining_ms')),row['frame_ms'])
  self.assertEqual(result['reset_count'],1)
  self.assertIsNone(result['zero_correction_frames'])
 def test_probe_action_closes_wait_without_inventing_ordinary_exit(self):
  events=[dict(kind=3,ns=0),dict(kind=1,object=1,ns=2000000),
          dict(kind=15,object=1,ns=3000000),dict(kind=9,object=1,ns=4000000),dict(kind=3,ns=11000000)]
  result=frame_accounting(events,[(8,0,0,0,0.,0.),(8,0,0,0,10.,10.)],0)
  self.assertEqual(result['deadline_bypasses'],1)
  self.assertEqual(result['exit_count'],0)
  self.assertEqual(result['exclusive_ms']['pacing_only_ms']['mean'],1.)
 def test_incomplete_windows_and_reset_do_not_invent_waits(self):
  events=[dict(kind=3,ns=0),dict(kind=1,object=1,ns=1),dict(kind=9,object=1,ns=2),
          dict(kind=2,object=1,ns=3,correction_u32=0,interval_bits=0x3c888889,flags=0),dict(kind=3,ns=20000000)]
  result=frame_accounting(events,[(8,0,0,0,0.,0.),(8,0,0,0,10.,10.),(8,0,0,0,30.,30.)],0)
  self.assertEqual(result['frames'],1)
  self.assertEqual(result['exclusive_ms']['pacing_only_ms']['mean'],0)
  self.assertEqual(result['zero_correction_frames']['mean'],10.)

if __name__=='__main__':unittest.main()

class ReceivedIntervalTests(unittest.TestCase):
 def test_received_value_and_lower_bound_are_distinguished(self):
  import struct
  def row(incoming,minimum,selected):
   return dict(kind=23,ns=1,observed_float_us=incoming,deadline_guest_us=minimum,
               interval_bits=struct.unpack('!I',struct.pack('!f',selected))[0])
  value=received_intervals([row(.033,.016,.033),row(.010,.016,.016)])
  self.assertEqual(value['minimum_selected'],1)
  self.assertEqual(value['mismatches'],0)
  self.assertEqual(received_intervals([row(.033,.016,.016)])['mismatches'],1)
  with self.assertRaises(ValueError):received_intervals([row(float('nan'),.016,.016)])
  self.assertIsNone(received_intervals([]))
