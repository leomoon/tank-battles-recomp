"""Compare native Campaign observations without treating missing coverage as a pass."""
import argparse
import json
from pathlib import Path

SUBSYSTEMS=((0,1,'delta'),(1,2,'phase'),(2,10,'mission'),(10,14,'rng'),(32,38,'rng'))
KINDS={4:'admitted_batch',6:'admitted_input',7:'tank',8:'tank_destruction',9:'tank_damage',13:'rng_draw',
       14:'object_before',15:'object_after',16:'projectile_hit',17:'object_birth',18:'object_retirement',19:'mission_results',24:'applied_controller_input'}


def difference(left,right):
    """Expand the first changed word without hiding unequal record lengths."""
    for index,(a,b) in enumerate(zip(left,right)):
        if a!=b:
            return dict(word=index,left=a,right=b)
    if len(left)!=len(right):
        return dict(word=min(len(left),len(right)),left_length=len(left),right_length=len(right))
    return None


def rng_evidence(left, right, key, domains):
    """Retain the first differing recorded consumer without inferring missing calls."""
    def at_tick(events):
        return [e for e in events if tuple(e[k] for k in ('attempt','chapter','mission','tick'))==key[1:]
                and len(e['words'])>1 and e['words'][1]==1 and e.get('slot') in domains]
    a,b=map(at_tick,(left,right))
    # Animation requests carry object IDs in slot, not an RNG domain. Keep
    # them separately and do not treat them as compared gameplay records.
    requests=[[e for e in events if e['kind']==28 and
               tuple(e[k] for k in ('attempt','chapter','mission','tick'))==key[1:]
               and len(e['words'])>1 and e['words'][1]==1] for events in (left,right)]
    wrappers=[[e for e in rows if e['kind'] in (22,23)] for rows in (a,b)]
    result=dict(draws=[sum(e['kind']==13 for e in rows) for rows in (a,b)])
    def signature(e):
        return (e['kind'],e['caller'],e['slot'],e['words'][14:18] if e['kind']==22 else [])
    def describe(e):
        return {k:e[k] for k in ('kind','caller','slot','words')} if e else None
    for i in range(max(map(len,wrappers))):
        pair=[rows[i] if i<len(rows) else None for rows in wrappers]
        if any(e is None for e in pair) or signature(pair[0])!=signature(pair[1]):
            result['first_recorded_consumer_difference']=dict(index=i,left=describe(pair[0]),right=describe(pair[1]))
            break
    if any(requests):
        result['animation_requests']=[[{k:e[k] for k in ('serial','caller','slot','words')}
                                       for e in rows] for rows in requests]
    return result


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
    if ah.get('interval') != bh.get('interval'):
        return {'status':'incomplete','reason':'Different declared gameplay intervals'}
    for header,events in ((ah,a),(bh,b)):
        interval=header.get('interval')
        if interval is not None:
            if not 0<=interval['first_tick']<=interval['last_tick']<=interval['first_tick']+250_000:
                raise ValueError('Invalid declared gameplay interval bounds')
            expected=set(range(interval['first_tick'],interval['last_tick']+1))
            actual=[e for e in events if e['kind']==2 and e['words'][1]==1]
            if (not expected or {e['tick'] for e in actual}!=expected or
                any([e[k] for k in ('attempt','chapter','mission')]!=interval['epoch'] for e in actual)):
                raise ValueError('Capture does not cover its declared gameplay interval')
    if ah.get('tick_basis') not in ('simulation','actor_update_pass') or bh.get('tick_basis') not in ('simulation','actor_update_pass'):
        return {'status':'incomplete','reason':'Observations are not aligned to an established simulation boundary'}
    if not ah.get('session') or ah['session']!=bh.get('session'):
        return {'status':'incomplete','reason':'No common negotiated session identity'}
    domains=ah.get('shared_rng_domains',[0,1])
    if domains!=bh.get('shared_rng_domains',[0,1]) or domains not in ([0,1],[1]):
        return {'status':'incomplete','reason':'Incompatible RNG comparison policy'}
    phases=ah.get('simulation_phases')
    if phases!=bh.get('simulation_phases') or phases not in (None,[1]):
        return {'status':'incomplete','reason':'Incompatible native simulation phase policy'}
    batch_layout=ah.get('batch_layout',1)
    if batch_layout!=bh.get('batch_layout',1) or batch_layout not in (1,2):
        return {'status':'incomplete','reason':'Incompatible admitted batch trace layout'}
    if ah.get('execution_layout',1)!=bh.get('execution_layout',1):
        return {'status':'incomplete','reason':'Incompatible execution observation layout'}
    def words(event):
        values=list(event['words'])
        if event['kind']==4:
            # Admission observes local state before the next completed pass.
            # Compare the copied wire batch, not that local pre-update state.
            for i in range(min(14,len(values))):values[i]=0
            counter=46 if batch_layout==2 else 36
            if domains==[1] and len(values)>counter:values[counter]=0
            return values
        if event['kind']==16 and len(values)>20:
            # Target ID is monotonically unique; its address-reuse count is local.
            values[20]=0
        if domains==[1]:
            for i in (10,11,32,33,36):
                if i<len(values):values[i]=0
        return values
    def index(events):
        result={}
        for e in events:
            # Only completed simulation-boundary snapshots are comparable here.
            if e['kind']!=2:continue
            if phases and (len(e['words'])<2 or e['words'][1] not in phases):continue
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
            # A loading commit binds the next attempt before the old results
            # animation ends. Round construction then resets the local tick.
            # Apply the declared phase policy to events as well as snapshots,
            # so old animation events cannot alias new gameplay tick keys.
            if phases and (len(e['words'])<2 or e['words'][1] not in phases):continue
            # Generated local input and RNG context lookups are observations,
            # not admitted gameplay commands or RNG draws.
            if e['kind'] not in KINDS:continue
            if e['kind']==13 and e['slot'] not in domains:continue
            identity=e.get('session',ah['session'])
            if identity!=ah['session']:continue
            key=(identity,)+tuple(e[k] for k in ('attempt','chapter','mission','tick'))
            result.setdefault(key,[]).append(e)
        return result
    ad,bd=detail(a),detail(b)
    keys=sorted(set(ai)|set(bi))
    if not keys:return {'status':'incomplete','reason':'No completed simulation snapshots'}
    coverage=[]
    if batch_layout==1 and any(e['kind']==4 for e in a+b):
        coverage.append({'reason':'Legacy trace overwrote two admitted input words with RNG counters'})
    for key in keys:
        if key not in ai or key not in bi:
            coverage.append({'key':key,'reason':'Missing peer simulation tick'})
            continue
        if ai[key]['frame']==0xffffffff or bi[key]['frame']==0xffffffff:
            coverage.append({'key':key,'reason':'No consumed native command frame at this tick'})
            continue
        for field in ('frame','words'):
            av,bv=(words(ai[key]),words(bi[key])) if field=='words' else (ai[key][field],bi[key][field])
            if av!=bv:
                result={'status':'mismatch','key':key,'field':field}
                if field=='words':
                    result.update(difference(av,bv))
                    result['subsystem']=next((name for start,end,name in SUBSYSTEMS if start<=result['word']<end),'state')
                    if result['subsystem']=='rng':result['rng_evidence']=rng_evidence(a,b,key,domains)
                else:result.update(subsystem='consumed_input',left=ai[key][field],right=bi[key][field])
                if coverage:result['prior_coverage_gaps']=len(coverage)
                return result
        ae,be=ad.get(key,[]),bd.get(key,[])
        if len(ae)!=len(be):
            coverage.append(dict(key=key,reason='Unequal gameplay event coverage',left_events=len(ae),right_events=len(be)))
            continue
        for order,(le,re) in enumerate(zip(ae,be)):
            for field in ('kind','slot','generation','frame','words'):
                if field=='generation' and le['kind'] in (14,15,16,17,18):
                    # Lifetime IDs increase per birth. Generation here counts
                    # reuse of a process-local address, not shared actor identity.
                    continue
                lv,rv=(words(le),words(re)) if field=='words' else (le[field],re[field])
                if lv!=rv:
                    result=dict(status='mismatch',key=key,event=order,kind=le['kind'],field=field,
                                subsystem=KINDS[le['kind']])
                    if field=='words':result.update(difference(lv,rv))
                    else:result.update(left=le[field],right=re[field])
                    if coverage:result['prior_coverage_gaps']=len(coverage)
                    return result
    if coverage:
        return dict(status='incomplete',**coverage[0],coverage_gaps=len(coverage),compared_ticks=len(set(ai)&set(bi)))
    incomplete=ah.get('overwritten',0) or bh.get('overwritten',0) or ah.get('dropped',0) or bh.get('dropped',0) or not ah.get('complete') or not bh.get('complete')
    return {'status':'incomplete' if incomplete else 'match','compared_ticks':len(keys),
            'shared_rng_domains':domains,
            'simulation_phases':phases,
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
