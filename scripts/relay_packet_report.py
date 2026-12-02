"""Correlate opt-in relay fingerprints from two test peers on the SAME host clock.

Different-host traces cannot establish one-way latency without clock synchronization.
Unmatched fingerprints are boundary/queue observations, not proof of wire loss.
"""
import argparse
from collections import defaultdict, deque
import json
from pathlib import Path
import statistics


def load(path):
    rows=[]
    for line in Path(path).read_text().splitlines():
        ns,stage,size,fingerprint=line.split()
        row=(int(ns),int(stage),int(size),fingerprint)
        if row[0]<0 or row[1] not in range(4) or not 0<=row[2]<=65507:
            raise ValueError('Invalid packet metadata')
        rows.append(row)
    if len(rows)>65536:raise ValueError('Packet trace exceeds bound')
    return rows


def match(source,target):
    pending=defaultdict(deque)
    for row in sorted(target):pending[row[2:]].append(row[0])
    values=[]
    for row in sorted(source):
        queue=pending[row[2:]]
        while queue and queue[0]<row[0]:queue.popleft()
        if queue and queue[0]-row[0]<=2_000_000_000:
            values.append((queue.popleft()-row[0])/1e6)
    ordered=sorted(values)
    return dict(matched=len(values),source_count=len(source),target_count=len(target),
                milliseconds=dict(mean=statistics.mean(values),p50=statistics.median(values),
                  p95=ordered[min(len(ordered)-1,int(.95*len(ordered)))],maximum=max(values)) if values else None)


def report(a,b):
    def stage(rows,n):return [r for r in rows if r[1]==n]
    return dict(A_outgoing=match(stage(a,0),stage(a,1)),B_outgoing=match(stage(b,0),stage(b,1)),
                A_to_B=match(stage(a,1),stage(b,2)),B_to_A=match(stage(b,1),stage(a,2)),
                A_decoded=match(stage(a,2),stage(a,3)),B_decoded=match(stage(b,2),stage(b,3)),
                scope='Same-host monotonic-clock test only; fingerprints contain no payload. Unmatched observations do not prove loss.')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('a',type=Path);p.add_argument('b',type=Path)
    p.add_argument('--same-host',action='store_true',required=True)
    args=p.parse_args();print(json.dumps(report(load(args.a),load(args.b)),indent=2))
