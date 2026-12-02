#!/usr/bin/env python3
"""Capture one named phase of the authorized dual-network gameplay fixture."""
import argparse,json,shutil,time,signal
from pathlib import Path
from pacing_report import report as pacing_report
from relay_cadence_report import report as cadence_report


def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('--fixture',required=True,type=Path);p.add_argument('--run',required=True);p.add_argument('--label',required=True)
 p.add_argument('--delay-ms',type=float,default=0);p.add_argument('--jitter-ms',type=float,default=0);p.add_argument('--loss',type=float,default=0)
 a=p.parse_args()
 for value in (a.run,a.label):
  if not value or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_' for c in value):p.error('Unsafe run/phase name')
 if not (0<=a.delay_ms<=500 and 0<=a.jitter_ms<=500 and 0<=a.loss<=1):p.error('Packet conditions outside limits')
 r=a.fixture.resolve();cfg=dict(delay_ms=a.delay_ms,jitter_ms=a.jitter_ms,loss=a.loss)
 dest=r/'B/conditions.json';tmp=dest.with_suffix('.tmp');tmp.write_text(json.dumps(cfg));tmp.replace(dest)
 def cancel(sig,frame):raise SystemExit(128+sig)
 signal.signal(signal.SIGTERM,cancel)
 try:
  print('Settling phase '+a.label+' '+json.dumps(cfg),flush=True);time.sleep(5)
  for x in 'AB':
   (r/x/a.run/'trigger').touch();(r/x/a.run/'frame.trigger').touch()
  time.sleep(12)
  for x in 'AB':
   run=r/x/a.run;directory=run/a.label;directory.mkdir(exist_ok=False)
   shutil.copy2(run/'pacing.jsonl',directory/'pacing.jsonl')
   v=pacing_report(directory/'pacing.jsonl');(directory/'pacing-report.json').write_text(json.dumps(v,indent=2))
   raw=[json.loads(line) for line in (directory/'pacing.jsonl').read_text().splitlines()[1:]]
   if not any(e['kind']==8 for e in raw):raise ValueError('No game frame headers captured; menu/results are not a gameplay phase')
   c=cadence_report(directory/'pacing.jsonl',run/'gameplay.jsonl');(directory/'cadence-report.json').write_text(json.dumps(c,indent=2))
   (directory/'conditions.json').write_text(json.dumps(cfg))
   print(x,json.dumps(c),flush=True)
 finally:
  tmp.write_text('{"delay_ms":0,"jitter_ms":0,"loss":0}');tmp.replace(dest)



if __name__=='__main__':main()
