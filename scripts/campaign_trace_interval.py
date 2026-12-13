"""Assemble an explicitly bounded, lossless gameplay interval from rolling traces.

This never fills missing records or changes game state. A complete interval is
not a claim that the whole session, mission, or unsupported fields were captured.
"""
import argparse
from collections import Counter
import glob
import json
from pathlib import Path
from campaign_trace_report import compare, load, birth_correspondence

POLICY = ('schema', 'session', 'tick_basis', 'shared_rng_domains',
          'simulation_phases', 'batch_layout', 'execution_layout')


def collect(paths, epoch, max_events=1_000_000):
    if not 1 <= max_events <= 2_000_000:
        raise ValueError('Invalid capture event budget')
    paths = list(paths)
    if not paths or len(paths) > 1000:
        raise ValueError('Require 1 to 1000 source snapshots')
    header = None
    records = {}
    overwritten = 0
    birth_prefix_complete = False
    for path in paths:
        h, rows = load(path)
        if h.get('dropped'):
            raise ValueError('Source reports dropped observations')
        if header is None:
            header = h
        elif any(h.get(k) != header.get(k) for k in POLICY):
            raise ValueError('Incompatible source capture identity or policy')
        if not h.get('session') or h.get('batch_layout') != 2 or h.get('simulation_phases') != [1]:
            raise ValueError('Require bound session, full batch layout and playing-phase policy')
        overwritten = max(overwritten, h.get('overwritten', 0))
        for index,row in enumerate(rows):
            if row.get('session') != h['session'] or tuple(row[k] for k in ('attempt', 'chapter', 'mission')) != tuple(epoch):
                continue
            serial = row['serial']
            previous=rows[index-1] if index else None
            if serial==0 or previous is not None and previous['serial']+1==serial and (previous.get('session')!=h['session'] or tuple(previous[k] for k in ('attempt','chapter','mission'))!=tuple(epoch)):
                birth_prefix_complete=True
            if serial in records and records[serial] != row:
                raise ValueError('Conflicting overlapping observation')
            records[serial] = row
            if len(records) > max_events:
                raise ValueError('Capture event budget exceeded')
    return header, records, dict(source_snapshots=len(paths), source_overwritten=overwritten, object_birth_prefix_complete=birth_prefix_complete)


def completed(records):
    found = {}
    for row in records.values():
        if row['kind'] != 2 or row['words'][1] != 1 or row['frame'] == 0xffffffff:
            continue
        if row['tick'] in found:
            raise ValueError('Duplicate completed gameplay tick')
        found[row['tick']] = row
    return found


def write_interval(capture, output, epoch, start, end):
    header, records, provenance = capture
    passes = completed(records)
    if start < 0 or start > end or end - start > 250_000:
        raise ValueError('Invalid gameplay tick interval')
    ticks = range(start, end + 1)
    if any(t not in passes for t in ticks):
        raise ValueError('Missing completed gameplay tick in declared interval')
    entries = {}
    for row in records.values():
        if row['kind'] == 1 and row['words'][1] == 1 and start <= row['tick'] <= end:
            if row['tick'] in entries:
                raise ValueError('Duplicate gameplay entry tick')
            entries[row['tick']] = row
    if any(t not in entries or entries[t]['serial'] >= passes[t]['serial'] for t in ticks):
        raise ValueError('Missing full gameplay entry/completion pair')
    first = entries[start]['serial']
    # Include admission records assigned to the first pass, before its entry.
    first = min([first] + [r['serial'] for r in records.values()
                           if r['kind'] == 4 and r['tick'] == start and r['words'][1] == 1])
    last = passes[end]['serial']
    if any(s not in records for s in range(first, last + 1)):
        raise ValueError('Missing observation serial inside declared interval')
    rows = [records[s] for s in range(first, last + 1)]
    # Preserve observed birth evidence needed to interpret local IDs after
    # trimming away loading/prefix events. This is metadata, not filled ticks.
    required={(r['attempt'],r['chapter'],r['mission'],r['slot']) for r in rows if r['kind'] in (14,15,16,17,18)}
    required.update((r['attempt'],r['chapter'],r['mission'],r['words'][19]) for r in rows if r['kind']==16 and len(r['words'])>19)
    construction=max([s for s,r in records.items() if r['kind']==12 and s<=first],default=min(records))
    births=birth_correspondence([records[s] for s in sorted(records) if construction<=s<=last],header['session'],header.get('object_identities',()),prefix_complete=provenance.get('object_birth_prefix_complete',False))
    identities=[[*identity,key[3],*key[4],key[5]] for key,identity in births.items() if identity in required]
    if len(identities)>65536:raise ValueError('Object identity context budget exceeded')
    # Old result animation can share the new attempt before scene construction
    # resets its local tick. It cannot become a second playing interval here.
    for row in rows:
        if row['kind'] == 2 and row['words'][1] == 1 and not start <= row['tick'] <= end:
            raise ValueError('Unexpected gameplay tick inside interval serial range')
    h = dict(header, complete=True, overwritten=0, dropped=0,
             object_identity_layout=1,object_identities=identities,
             scope='declared_gameplay_interval',
             interval=dict(epoch=list(epoch), first_tick=start, last_tick=end),
             provenance=dict(provenance, serial_range=[first, last]))
    Path(output).write_text('\n'.join(json.dumps(r) for r in [h, *rows]) + '\n')
    return h


def assemble_pair(left, right, output, epoch, start=None, end=None, max_events=1_000_000):
    captures = [collect(paths, epoch, max_events) for paths in (left, right)]
    common = set(completed(captures[0][1])) & set(completed(captures[1][1]))
    if not common:
        raise ValueError('No common completed gameplay interval')
    start = min(common) if start is None else start
    end = max(common) if end is None else end
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    paths = [output / 'A.jsonl', output / 'B.jsonl']
    for capture, path in zip(captures, paths):
        write_interval(capture, path, epoch, start, end)
    result = compare(*paths)
    result['scope'] = 'declared_gameplay_interval'
    result['interval'] = dict(epoch=list(epoch), first_tick=start, last_tick=end)
    result['observed_events'] = {
        label: dict(Counter(str(e['kind']) for e in load(path)[1] if e['words'][1] == 1))
        for label, path in zip(('A', 'B'), paths)
    }
    (output / 'comparison.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--left', required=True, help='Quoted glob for left snapshots')
    p.add_argument('--right', required=True, help='Quoted glob for right snapshots')
    p.add_argument('--epoch', nargs=3, type=int, required=True, metavar=('ATTEMPT', 'CHAPTER', 'MISSION'))
    p.add_argument('--first-tick', type=int)
    p.add_argument('--last-tick', type=int)
    p.add_argument('--max-events', type=int, default=1_000_000)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    result = assemble_pair(sorted(glob.glob(args.left)), sorted(glob.glob(args.right)), args.output,
                           args.epoch, args.first_tick, args.last_tick, args.max_events)
    print(json.dumps(result, indent=2))
    return 0 if result['status'] == 'match' else 1


if __name__ == '__main__':
    raise SystemExit(main())
