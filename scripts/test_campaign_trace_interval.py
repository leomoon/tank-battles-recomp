import json
from pathlib import Path
import tempfile
import unittest
from campaign_trace_interval import assemble_pair, collect, write_interval
from campaign_trace_report import compare


class IntervalTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name)
        self.header=dict(schema=1,session=7,complete=False,overwritten=500,dropped=0,
                         tick_basis='actor_update_pass',shared_rng_domains=[1],
                         simulation_phases=[1],batch_layout=2)
        self.rows=[]
        for tick in range(10,14):
            for kind in (4,1,7,2):
                self.rows.append(dict(serial=len(self.rows)+100,session=7,attempt=2,chapter=0,
                                      mission=4,tick=tick,kind=kind,slot=0,generation=1,
                                      frame=tick,words=[0,1,2]))
    def snapshot(self,name,rows,**changes):
        p=self.root/name
        p.write_text('\n'.join(map(json.dumps,[dict(self.header,**changes),*rows]))+'\n')
        return p
    def test_trimmed_interval_retains_birth_evidence_for_local_ids(self):
        values=[0]*48;values[1]=0;values[14:19]=[0xa77340,11,12,13,14]
        base=dict(session=7,attempt=2,chapter=0,mission=4,tick=0,kind=17,
                  slot=100,generation=1,frame=0,words=values)
        playing=list(values);playing[1]=1
        rows=[dict(base,serial=100+i,tick=10,kind=kind,words=playing) for i,kind in enumerate((1,14,2))]
        left=self.snapshot('left',[dict(base,serial=98,kind=12),dict(base,serial=99),*rows])
        cleanup=list(values);cleanup[14]=0xa76360
        right_rows=[dict(row,slot=102) for row in rows]
        right=self.snapshot('right',[dict(base,serial=97,kind=12),dict(base,serial=98,words=cleanup),dict(base,serial=99,slot=102,tick=5),*right_rows])
        result=assemble_pair([left],[right],self.root/'out',(2,0,4))
        self.assertEqual(result['status'],'match')
        header=json.loads((self.root/'out/A.jsonl').read_text().splitlines()[0])
        self.assertEqual(header['object_identity_layout'],1)
        self.assertEqual(len(header['object_identities']),1)
        # A later native reconstruction can reuse IDs before the next attempt
        # commit. It is outside this interval and cannot replace its evidence.
        late=list(values);late[15]=99
        right=self.snapshot('right',[dict(base,serial=97,kind=12),dict(base,serial=98,words=cleanup),dict(base,serial=99,slot=102,tick=5),*right_rows,
                                     dict(base,serial=103,kind=12),dict(base,serial=104,slot=102,words=late)])
        self.assertEqual(assemble_pair([left],[right],self.root/'later',(2,0,4))['status'],'match')
        changed=list(playing);changed[18]=99
        right_rows[1]=dict(right_rows[1],words=changed)
        right=self.snapshot('right',[dict(base,serial=97,kind=12),dict(base,serial=98,words=cleanup),dict(base,serial=99,slot=102,tick=5),*right_rows])
        result=assemble_pair([left],[right],self.root/'changed',(2,0,4))
        self.assertEqual(result['status'],'mismatch')
    def test_epoch_edge_proves_birth_prefix_but_evicted_loading_does_not(self):
        values=[0]*48;values[14]=0xa77340
        birth=dict(self.rows[0],serial=99,tick=0,kind=17,slot=100,words=values)
        old=dict(birth,serial=98,attempt=1,kind=2)
        cap=collect([self.snapshot('edge',[old,birth,*self.rows])],(2,0,4))
        self.assertTrue(cap[2]['object_birth_prefix_complete'])
        cap=collect([self.snapshot('evicted',[birth,*self.rows])],(2,0,4))
        self.assertFalse(cap[2]['object_birth_prefix_complete'])

    def test_overlap_restores_complete_explicit_interval_without_hiding_divergence(self):
        left=[self.snapshot('l1',self.rows[:10]),self.snapshot('l2',self.rows[6:])]
        right=[self.snapshot('r1',self.rows[:8]),self.snapshot('r2',self.rows[8:])]
        result=assemble_pair(left,right,self.root/'out',(2,0,4))
        self.assertEqual(result['status'],'match')
        self.assertEqual(result['compared_ticks'],4)
        h=json.loads((self.root/'out/A.jsonl').read_text().splitlines()[0])
        self.assertEqual(h['provenance']['source_overwritten'],500)
        self.assertEqual(h['provenance']['serial_range'],[100,115])
        changed=[dict(e) for e in self.rows];changed[10]['words']=[0,1,99]
        result=assemble_pair(left,[self.snapshot('changed',changed)],self.root/'bad',(2,0,4))
        self.assertEqual(result['status'],'mismatch')
    def test_serial_hole_is_rejected_even_when_completed_ticks_exist(self):
        rows=self.rows[:6]+self.rows[7:]
        # Separate source windows are individually valid; their gap must not
        # be papered over by the interval assembler.
        parts=[self.snapshot('a',rows[:6]),self.snapshot('b',rows[6:])]
        cap=collect(parts,(2,0,4))
        with self.assertRaisesRegex(ValueError,'serial'):
            write_interval(cap,self.root/'out',(2,0,4),10,13)
    def test_conflicting_overlap_and_budget_are_rejected(self):
        a=self.snapshot('a',self.rows)
        changed=[dict(e) for e in self.rows];changed[0]['frame']=999
        with self.assertRaisesRegex(ValueError,'Conflicting'):
            collect([a,self.snapshot('b',changed)],(2,0,4))
        with self.assertRaisesRegex(ValueError,'budget'):
            collect([a],(2,0,4),max_events=5)
    def test_missing_entry_dropped_records_and_policies_do_not_pass(self):
        cap=collect([self.snapshot('a',self.rows[2:])],(2,0,4))
        with self.assertRaisesRegex(ValueError,'entry'):
            write_interval(cap,self.root/'out',(2,0,4),10,13)
        with self.assertRaisesRegex(ValueError,'dropped'):
            collect([self.snapshot('drop',self.rows,dropped=1)],(2,0,4))
        with self.assertRaisesRegex(ValueError,'policy'):
            collect([self.snapshot('old',self.rows,batch_layout=1)],(2,0,4))
    def test_different_interval_and_false_declaration_are_rejected(self):
        a=self.snapshot('a',self.rows,interval=dict(epoch=[2,0,4],first_tick=10,last_tick=13))
        b=self.snapshot('b',self.rows,interval=dict(epoch=[2,0,4],first_tick=10,last_tick=14))
        self.assertEqual(compare(a,b)['status'],'incomplete')
        with self.assertRaisesRegex(ValueError,'declared'):
            compare(b,b)


if __name__=='__main__':unittest.main()
