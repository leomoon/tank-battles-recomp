import json
from pathlib import Path
import tempfile
import unittest
from campaign_trace_report import compare,load,rng_evidence,birth_correspondence


class CampaignTraceReportTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
    def trace(self,name,events,**header):
        path=self.root/name
        h=dict(schema=1,session=10,complete=True,overwritten=0,tick_basis='simulation',batch_layout=2);h.update(header)
        path.write_text('\n'.join(map(json.dumps,[h,*events]))+'\n')
        return path
    def event(self,tick,**changes):
        e=dict(serial=tick,attempt=1,chapter=0,mission=4,tick=tick,kind=2,frame=100+tick,words=[0,1,2],caller=123)
        e.update(changes);return e
    def test_first_state_divergence_is_reported(self):
        a=self.trace('a',[self.event(1),self.event(2)])
        b=self.trace('b',[self.event(1,caller=456),self.event(2,words=[0,1,3])])
        r=compare(a,b);self.assertEqual(r['status'],'mismatch');self.assertEqual(r['key'][-1],2)
    def test_extra_integer_consumer_is_retained_with_shared_rng_failure(self):
        values=[0]*48;values[1]=1
        integer=self.event(1,serial=0,kind=23,slot=1,caller=0x5b5a0,words=values)
        floating=self.event(1,serial=5,kind=22,slot=1,caller=0x4db68,words=values)
        draws=[self.event(1,serial=i+1,kind=13,slot=1,words=values) for i in range(4)]
        end=self.event(1,serial=6,words=values)
        changed=list(values);changed[13]=99
        a=self.trace('a',[integer,*draws,floating,end],shared_rng_domains=[1])
        b=self.trace('b',[dict(floating,serial=0),dict(end,serial=1,words=changed)],shared_rng_domains=[1])
        result=compare(a,b)
        self.assertEqual(result['status'],'mismatch')
        evidence=result['rng_evidence']
        self.assertEqual(evidence['draws'],[4,0])
        self.assertEqual(evidence['first_recorded_consumer_difference']['left']['caller'],0x5b5a0)
        self.assertEqual(evidence['first_recorded_consumer_difference']['right']['kind'],22)
    def test_missing_tick_is_not_a_pass(self):
        a=self.trace('a',[self.event(1),self.event(2)])
        b=self.trace('b',[self.event(1)])
        self.assertEqual(compare(a,b)['status'],'incomplete')
    def test_invalid_or_conflicting_identity_context_is_rejected(self):
        identity=[1,0,4,100,None,0xa77340,0,0,0,0]
        self.assertTrue(birth_correspondence([],10,[identity]))
        for context in ([identity,identity],[[1]],[[*identity[:5],0,*identity[6:]]]):
            with self.assertRaises(ValueError):birth_correspondence([],10,context)
        with self.assertRaisesRegex(ValueError,'budget'):
            birth_correspondence([],10,[identity]*65537)
        values=[0]*48;values[14:18]=[0xa77340,1,2,3]
        first=self.event(0,kind=17,slot=100,words=values)
        self.assertFalse(birth_correspondence([first,dict(first,serial=2)],10))
    def test_evicted_birth_cannot_make_local_id_offset_a_world_failure(self):
        values=[0]*48;values[1]=1;values[14]=0xa77340
        actor=self.event(1,serial=0,kind=14,slot=100,generation=1,words=values)
        end=self.event(1,serial=1)
        a=self.trace('a',[actor,end],simulation_phases=[1])
        b=self.trace('b',[dict(actor,slot=102),end],simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'incomplete')
        changed=list(values);changed[13]=99
        b=self.trace('b',[dict(actor,slot=102),dict(end,words=changed)],simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')
    def test_future_reconstruction_birth_cannot_identify_previous_actor(self):
        values=[0]*48;values[1]=1;values[14]=0xa77340
        actor=self.event(10,serial=100,kind=14,slot=206,generation=1,words=values)
        end=self.event(10,serial=101,words=values)
        reset=self.event(0,serial=102,kind=12,words=values)
        loading=list(values);loading[1]=0;loading[14]=0xa763d0
        birth=self.event(1,serial=103,kind=17,slot=202,generation=1,words=loading)
        a=self.trace('a',[actor,end,reset,birth],overwritten=100,simulation_phases=[1])
        b=self.trace('b',[dict(actor,slot=202),end,reset,birth],overwritten=100,simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'incomplete')
        self.assertFalse(birth_correspondence([dict(actor,slot=202),reset,birth],10,prefix_complete=False))
        hit=list(values);hit[19]=202
        projectile=dict(actor,kind=16,slot=300,words=hit)
        self.assertFalse(birth_correspondence([projectile,reset,birth],10,prefix_complete=False))
        changed=list(values);changed[13]=99
        b=self.trace('b',[dict(actor,slot=202),dict(end,words=changed),reset,birth],overwritten=100,simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')
    def test_evicted_identical_loading_birth_cannot_shift_correspondence(self):
        values=[0]*48;values[14:19]=[0xa77340,11,12,13,14]
        birth=self.event(0,kind=17,slot=192,generation=1,words=values)
        playing=list(values);playing[1]=1
        actor=self.event(10,serial=102,kind=14,slot=193,generation=1,words=playing)
        end=self.event(10,serial=103)
        a=self.trace('a',[dict(birth,serial=100),dict(birth,serial=101,slot=193),actor,end],overwritten=100,simulation_phases=[1])
        b=self.trace('b',[dict(birth,serial=101,slot=193),actor,end],overwritten=101,simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'incomplete')
        # Losing the prefix also cannot invent occurrence zero midway through
        # a playing pass. An observed entry is required before numbering births.
        dynamic=dict(birth,tick=10,words=playing)
        self.assertFalse(birth_correspondence([dynamic],10,prefix_complete=False))
        reset=self.event(10,kind=12,words=playing)
        self.assertFalse(birth_correspondence([dynamic,reset,dynamic],10,prefix_complete=False))
        entry=self.event(10,kind=1,words=playing)
        self.assertTrue(birth_correspondence([entry,dynamic],10,prefix_complete=False))
        changed=dict(end,words=[0,1,99])
        b=self.trace('b',[dict(birth,serial=101,slot=193),actor,changed],overwritten=101,simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')

    def test_animation_request_context_is_not_filtered_as_rng_domain(self):
        values=[0]*48;values[1]=1;values[14:16]=[0xa763d0,3]
        request=self.event(1,kind=28,slot=300,words=values)
        old=dict(request,tick=0)
        result=rng_evidence([old,request],[],(10,1,0,4,1),[1])
        self.assertEqual(result['draws'],[0,0])
        self.assertEqual(result['animation_requests'][0][0]['slot'],300)
        self.assertEqual(len(result['animation_requests'][0]),1)
        self.assertEqual(result['animation_requests'][1],[])
        self.assertNotIn('first_recorded_consumer_difference',result)
    def test_old_results_events_cannot_alias_new_scene_ticks(self):
        old=self.event(1,serial=0,kind=7,slot=1,generation=1,words=[123,3,45])
        current=self.event(1,serial=1,kind=7,slot=4,generation=1,words=[0,1,7])
        end=self.event(1,serial=2)
        a=self.trace('a',[old,current,end],simulation_phases=[1])
        b=self.trace('b',[dict(old,words=[456,3,99]),current,end],simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'match')
        b=self.trace('b',[old,dict(current,words=[0,1,8]),end],simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')
    def test_missing_prefix_does_not_hide_later_state_mismatch(self):
        a=self.trace('a',[self.event(1),self.event(2),self.event(3)])
        b=self.trace('b',[self.event(2),self.event(3,words=[0,1,99])])
        result=compare(a,b)
        self.assertEqual(result['status'],'mismatch')
        self.assertEqual(result['key'][-1],3)
        self.assertEqual(result['prior_coverage_gaps'],1)
    def test_missing_events_do_not_hide_later_actor_mismatch(self):
        first=self.event(1,serial=1)
        second=self.event(2,serial=2)
        actor=self.event(2,serial=3,kind=7,slot=4,generation=1)
        a=self.trace('a',[dict(first,serial=0,kind=9),first,second,actor])
        b=self.trace('b',[first,second,dict(actor,words=[0,1,99])])
        result=compare(a,b)
        self.assertEqual(result['status'],'mismatch')
        self.assertEqual(result['subsystem'],'tank')
        self.assertEqual(result['prior_coverage_gaps'],1)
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
    def test_batch_slot11_is_not_masked_as_rng_or_local_preupdate_state(self):
        batch=self.event(1,serial=0,kind=4,slot=0,generation=0,words=[0]*48)
        end=self.event(1,serial=1)
        a=self.trace('a',[batch,end],shared_rng_domains=[1])
        changed=[0]*48;changed[9]=99
        b=self.trace('b',[dict(batch,words=changed),end],shared_rng_domains=[1])
        self.assertEqual(compare(a,b)['status'],'match')
        changed[36]=99
        b=self.trace('b',[dict(batch,words=changed),end],shared_rng_domains=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')
        self.assertEqual(compare(a,b)['word'],36)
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
    def test_explicit_local_rng_policy_preserves_shared_rng_and_world_checks(self):
        base=[0]*48;local=base.copy();local[11]=123;local[33]=456;local[36]=3
        a=self.trace('a',[self.event(1,words=base)],shared_rng_domains=[1])
        b=self.trace('b',[self.event(1,words=local)],shared_rng_domains=[1])
        self.assertEqual(compare(a,b)['status'],'match')
        local[35]=999
        b=self.trace('b',[self.event(1,words=local)],shared_rng_domains=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')
        self.assertEqual(compare(a,b)['word'],35)
        b=self.trace('b',[self.event(1,words=base)])
        self.assertEqual(compare(a,b)['status'],'incomplete')
    def test_object_address_reuse_does_not_change_unique_birth_identity(self):
        birth=self.event(1,serial=0,kind=17,slot=247,generation=2)
        end=self.event(1,serial=1)
        a=self.trace('a',[birth,end])
        b=self.trace('b',[dict(birth,generation=1),end])
        self.assertEqual(compare(a,b)['status'],'match')
        b=self.trace('b',[dict(birth,slot=248,generation=1),end])
        self.assertEqual(compare(a,b)['status'],'mismatch')
        b=self.trace('b',[dict(birth,words=[0,1,99],generation=1),end])
        self.assertEqual(compare(a,b)['status'],'mismatch')
    def test_initial_cleanup_objects_do_not_rename_playing_projectiles(self):
        def birth(slot,tick,kind,phase=1):
            values=[0]*48;values[1]=phase;values[14]=kind;values[15:19]=[11,12,13,14]
            return self.event(tick,kind=17,slot=slot,generation=1,words=values)
        initial=birth(1,0,0xa77340,0)
        cleanup=birth(2,0,0xa76360,0)
        bullet=birth(2,10,0xa765e0)
        hit=self.event(10,kind=16,slot=2,generation=1,words=list(bullet['words']))
        hit['words'][19]=1
        def numbered(rows):return [dict(e,serial=i) for i,e in enumerate(rows)]
        a=self.trace('a',numbered([initial,bullet,hit,self.event(10)]),simulation_phases=[1])
        other_initial=dict(initial,slot=3,tick=5)
        other_hit=dict(hit,slot=4,words=list(hit['words']));other_hit['words'][19]=3
        right=numbered([cleanup,other_initial,dict(bullet,slot=4),other_hit,self.event(10)])
        b=self.trace('b',right,simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'match')
        changed=list(other_hit['words']);changed[21]=999
        b=self.trace('b',numbered([cleanup,other_initial,dict(bullet,slot=4),dict(other_hit,words=changed),self.event(10)]),simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')
        # A projectile born at a different playing tick is never paired.
        b=self.trace('b',numbered([cleanup,other_initial,dict(bullet,slot=4,tick=11),other_hit,self.event(10)]),simulation_phases=[1])
        self.assertNotEqual(compare(a,b)['status'],'match')
    def test_render_driven_result_passes_are_explicitly_outside_playing_scope(self):
        playing=self.event(1,words=[0,1,10])
        local_result=self.event(2,words=[10,2,10])
        a=self.trace('a',[playing,local_result],simulation_phases=[1])
        b=self.trace('b',[playing,dict(local_result,frame=101,words=[12,2,10])],simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'match')
        changed=self.event(1,words=[0,1,11])
        b=self.trace('b',[changed,local_result],simulation_phases=[1])
        self.assertEqual(compare(a,b)['status'],'mismatch')


if __name__=='__main__':unittest.main()
