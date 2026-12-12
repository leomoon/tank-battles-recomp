import json
from pathlib import Path
import tempfile
import unittest
from campaign_trace_report import compare,load


class CampaignTraceReportTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
    def trace(self,name,events,**header):
        path=self.root/name
        h=dict(schema=1,session=10,complete=True,overwritten=0,tick_basis='simulation');h.update(header)
        path.write_text('\n'.join(map(json.dumps,[h,*events]))+'\n')
        return path
    def event(self,tick,**changes):
        e=dict(serial=tick,attempt=1,chapter=0,mission=4,tick=tick,kind=2,frame=100+tick,words=[0,1,2],caller=123)
        e.update(changes);return e
    def test_first_state_divergence_is_reported(self):
        a=self.trace('a',[self.event(1),self.event(2)])
        b=self.trace('b',[self.event(1,caller=456),self.event(2,words=[0,1,3])])
        r=compare(a,b);self.assertEqual(r['status'],'mismatch');self.assertEqual(r['key'][-1],2)
    def test_missing_tick_is_not_a_pass(self):
        a=self.trace('a',[self.event(1),self.event(2)])
        b=self.trace('b',[self.event(1)])
        self.assertEqual(compare(a,b)['status'],'incomplete')
    def test_eviction_is_explicit(self):
        a=self.trace('a',[self.event(10)],overwritten=10)
        b=self.trace('b',[self.event(10)])
        self.assertEqual(compare(a,b)['status'],'incomplete')
    def test_round_update_counter_cannot_claim_simulation_equivalence(self):
        a=self.trace('a',[self.event(1)],tick_basis='round_update_call')
        self.assertEqual(compare(a,a)['status'],'incomplete')
    def test_serial_gap_rejected(self):
        a=self.trace('a',[self.event(1),self.event(3)])
        with self.assertRaisesRegex(ValueError,'serial'):load(a)
    def test_local_pointer_attempt_is_not_negotiated_identity(self):
        a=self.trace('a',[self.event(1)],session=0)
        self.assertEqual(compare(a,a)['status'],'incomplete')
    def test_complete_interval_matches_and_duplicate_ticks_fail(self):
        a=self.trace('a',[self.event(1)])
        self.assertEqual(compare(a,a)['status'],'match')
        b=self.trace('b',[self.event(1),self.event(1,serial=2)])
        with self.assertRaisesRegex(ValueError,'Duplicate'):compare(a,b)
    def test_actor_divergence_is_not_hidden_by_matching_round_state(self):
        actor=self.event(1,serial=0,kind=7,slot=4,generation=1)
        end=self.event(1,serial=1)
        a=self.trace('a',[actor,end])
        b=self.trace('b',[dict(actor,words=[0,9,2]),end])
        result=compare(a,b)
        self.assertEqual(result['status'],'mismatch')
        self.assertEqual(result['subsystem'],'tank')
        self.assertEqual(result['word'],1)
    def test_last_ai_slot_difference_is_reported_in_admitted_batch(self):
        batch=self.event(1,serial=0,kind=4,slot=0,generation=0,words=[0]*50)
        end=self.event(1,serial=1)
        changed=[0]*50;changed[45]=1
        a=self.trace('a',[batch,end])
        b=self.trace('b',[dict(batch,words=changed),end])
        result=compare(a,b)
        self.assertEqual(result['status'],'mismatch')
        self.assertEqual(result['subsystem'],'admitted_batch')
        self.assertEqual(result['word'],45)
    def test_missing_damage_record_is_incomplete(self):
        damage=self.event(1,serial=0,kind=9,slot=4,generation=1)
        a=self.trace('a',[damage,self.event(1,serial=1)])
        b=self.trace('b',[self.event(1)])
        self.assertEqual(compare(a,b)['status'],'incomplete')
    def test_word_vector_length_cannot_hide_missing_values(self):
        a=self.trace('a',[self.event(1)])
        b=self.trace('b',[self.event(1,words=[0,1])])
        result=compare(a,b)
        self.assertEqual(result['status'],'mismatch')
        self.assertEqual(result['word'],2)
    def test_unknown_consumed_frame_is_not_zero_or_a_match(self):
        a=self.trace('a',[self.event(1,frame=0xffffffff)])
        self.assertEqual(compare(a,a)['status'],'incomplete')
    def test_prior_session_events_do_not_alias_a_new_attempt(self):
        a=self.trace('a',[self.event(1,serial=0,session=9),self.event(1,serial=1,session=10)])
        self.assertEqual(compare(a,a)['status'],'match')
    def test_lifetime_table_overflow_is_reported(self):
        a=self.trace('a',[self.event(1)],dropped=1)
        self.assertEqual(compare(a,a)['status'],'incomplete')


if __name__=='__main__':unittest.main()
