"""Summarize presentation and update cadence inside an exact pacing capture."""
import argparse,bisect,json,statistics
from pathlib import Path


def report(pacing,gameplay):
    rows=[json.loads(x) for x in Path(pacing).read_text().splitlines()]
    header=rows[0];lo,hi=header['start_ns'],header['end_ns']
    if not header['complete']:raise ValueError('A complete pacing window is required')
    events=rows[1:]
    if len(events)!=header['events']:raise ValueError('Incomplete pacing events')
    streams=[[] for _ in range(3)]
    for line in Path(gameplay).read_text().splitlines():
        row=json.loads(line);base=row['monotonic_ns']-row['elapsed_ns']
        for kind,values in enumerate(row['events']):
            streams[kind].extend(base+x for x in values if lo<=base+x<hi)
    result={'seconds':(hi-lo)/1e9,'pacing_lossless':header['dropped']==0}
    for name,times in zip(('guest_flips','completed_frames','window_presents'),streams):
        times.sort();gaps=[(b-a)/1e6 for a,b in zip(times,times[1:])]
        # Every complete sliding one-second interval ending at an event.
        rolling=[i-bisect.bisect_left(times,t-1_000_000_000)+1 for i,t in enumerate(times) if t-lo>=1_000_000_000]
        result[name]=dict(count=len(times),per_second=len(times)/result['seconds'],
            minimum_sliding_second_count=min(rolling) if rolling else None,
            gaps_ms=dict(p50=statistics.median(gaps),p95=sorted(gaps)[min(len(gaps)-1,int(.95*len(gaps)))],maximum=max(gaps),above_50ms=sum(x>50 for x in gaps)) if gaps else None)
    result.update(main_updates=sum(e['kind']==18 for e in events),original_skip_decisions=sum(e['kind']==17 and e['flags'] for e in events),
                  recovery_renders=sum(e['kind']==16 for e in events),
                  scope='Completed guest frame serials, distinct from window refreshes and simulation speed. Movement/input latency needs separate evidence. With dropped pacing events, update/skip/recovery counts are lower bounds; independent frame timestamps remain separate.')
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pacing',type=Path);p.add_argument('gameplay',type=Path);a=p.parse_args()
    print(json.dumps(report(a.pacing,a.gameplay),indent=2))
