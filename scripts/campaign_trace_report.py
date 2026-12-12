"""Compare native Campaign observations without treating missing coverage as a pass."""
import argparse
import json
from pathlib import Path

SUBSYSTEMS=((0,1,'delta'),(1,2,'phase'),(2,10,'mission'),(10,14,'rng'),(32,38,'rng'))
KINDS={4:'admitted_batch',6:'admitted_input',7:'tank',8:'tank_destruction',9:'tank_damage',13:'rng_draw',
       14:'object_before',15:'object_after',16:'projectile_hit',17:'object_birth',18:'object_retirement',19:'mission_results'}


def difference(left,right):
    """Expand the first changed word without hiding unequal record lengths."""
    for index,(a,b) in enumerate(zip(left,right)):
        if a!=b:
            return dict(word=index,left=a,right=b)
    if len(left)!=len(right):
        return dict(word=min(len(left),len(right)),left_length=len(left),right_length=len(right))
    return None


def load(path):
    rows=[json.loads(line) for line in Path(path).read_text().splitlines() if line.strip()]
    if not rows or rows[0].get('schema')!=1:
        raise ValueError('Missing Campaign trace header')
    header=rows[0];events=rows[1:]
    serials=[e['serial'] for e in events]
    if serials and serials!=list(range(serials[0],serials[-1]+1)):
        raise ValueError('Missing or duplicate trace serial')
    return header,events


def compare(left,right):
    ah,a=load(left);bh,b=load(right)
    if ah.get('tick_basis') not in ('simulation','actor_update_pass') or bh.get('tick_basis') not in ('simulation','actor_update_pass'):
        return {'status':'incomplete','reason':'Observations are not aligned to an established simulation boundary'}
    if not ah.get('session') or ah['session']!=bh.get('session'):
        return {'status':'incomplete','reason':'No common negotiated session identity'}
    def index(events):
        result={}
        for e in events:
            # Only completed simulation-boundary snapshots are comparable here.
            if e['kind']!=2:continue
            identity=e.get('session',ah['session'])
            if identity!=ah['session']:continue
            key=(identity,)+tuple(e[k] for k in ('attempt','chapter','mission','tick'))
            if key in result:raise ValueError('Duplicate completed simulation tick')
            result[key]=e
        return result
    ai,bi=index(a),index(b)
    def detail(events):
        result={}
        for e in events:
            # Generated local input and RNG context lookups are observations,
            # not admitted gameplay commands or RNG draws.
            if e['kind'] not in KINDS:continue
            identity=e.get('session',ah['session'])
            if identity!=ah['session']:continue
            key=(identity,)+tuple(e[k] for k in ('attempt','chapter','mission','tick'))
            result.setdefault(key,[]).append(e)
        return result
    ad,bd=detail(a),detail(b)
    keys=sorted(set(ai)|set(bi))
    if not keys:return {'status':'incomplete','reason':'No completed simulation snapshots'}
    for key in keys:
        if key not in ai or key not in bi:
            return {'status':'incomplete','key':key,'reason':'Missing peer simulation tick'}
        if ai[key]['frame']==0xffffffff or bi[key]['frame']==0xffffffff:
            return {'status':'incomplete','key':key,'reason':'No consumed native command frame at this tick'}
        for field in ('frame','words'):
            if ai[key][field]!=bi[key][field]:
                result={'status':'mismatch','key':key,'field':field}
                if field=='words':
                    result.update(difference(ai[key][field],bi[key][field]))
                    result['subsystem']=next((name for start,end,name in SUBSYSTEMS if start<=result['word']<end),'state')
                else:result.update(subsystem='consumed_input',left=ai[key][field],right=bi[key][field])
                return result
        ae,be=ad.get(key,[]),bd.get(key,[])
        if len(ae)!=len(be):
            return dict(status='incomplete',key=key,reason='Unequal gameplay event coverage',left_events=len(ae),right_events=len(be))
        for order,(le,re) in enumerate(zip(ae,be)):
            for field in ('kind','slot','generation','frame','words'):
                if le[field]!=re[field]:
                    result=dict(status='mismatch',key=key,event=order,kind=le['kind'],field=field,
                                subsystem=KINDS[le['kind']])
                    if field=='words':result.update(difference(le[field],re[field]))
                    else:result.update(left=le[field],right=re[field])
                    return result
    incomplete=ah.get('overwritten',0) or bh.get('overwritten',0) or ah.get('dropped',0) or bh.get('dropped',0) or not ah.get('complete') or not bh.get('complete')
    return {'status':'incomplete' if incomplete else 'match','compared_ticks':len(keys),
            'reason':'Retained interval only; evicted or incomplete history' if incomplete else 'Declared interval agrees'}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('left',type=Path);parser.add_argument('right',type=Path)
    parser.add_argument('--trigger-on-mismatch',action='store_true',
                        help='Request both running observers freeze and flush their retained history on a proven mismatch')
    args=parser.parse_args();result=compare(args.left,args.right)
    if args.trigger_on_mismatch and result['status']=='mismatch':
        for path in (args.left,args.right):Path(str(path)+'.trigger').write_text('mismatch\n')
    print(json.dumps(result,indent=2))
    return 0 if result['status']=='match' else 1


if __name__=='__main__':raise SystemExit(main())
