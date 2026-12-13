"""Exercise native Matching2 departure delivery for Campaign and ordinary Battle."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


class CampaignDeparture(unittest.TestCase):
    def test_partner_departure_uses_native_room_closure(self):
        # Reuse the existing game-free HLE/memory/client fixture, replacing only
        # its notification source. Production Matching2 decoding and delivery run.
        fixture=(ROOT/'tests/rpcn/room_browser.cpp').read_text().split('int main(){',1)[0]
        fixture=fixture.replace('std::vector<Notification> take_notifications(){return {};}',
            'static std::vector<Notification> notices;\nstd::vector<Notification> take_notifications(){auto result=std::move(notices);notices.clear();return result;}')
        fixture=fixture.replace('std::vector<SignalingFailure> take_signaling_failures(){return {};}',
            'static std::vector<SignalingFailure> failures;\nstd::vector<SignalingFailure> take_signaling_failures(){auto result=std::move(failures);failures.clear();return result;}')
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp)
            subprocess.run(['python3',str(ROOT/'scripts/runtime_abi.py'),'--sdk',str(ROOT/'external/ps3recomp'),'--output',str(out/'abi')],check=True,capture_output=True)
            source=out/'departure.cpp'
            source.write_text(fixture+r'''
#include "rpcn/matching.cpp"
int main(){
 for(bool campaign_room:{false,true})for(bool owner_departure:{false,true})for(bool auto_grant:{false,true}) {
  tb::rpcn::reset_matching();tb::rpcn::pump_matching();callbacks.clear();
  auto& c=tb::rpcn::contexts[1];c.started=true;c.room=9;c.owner=16;
  c.local=owner_departure?33:16;c.members={16,33};c.room_event={ids,77};
  c.room_flags=auto_grant?room_owner_auto_grant:0;
  if(campaign_room){c.campaign=campaign::Descriptor{101,9,16,33,0,0,{}};
   c.pause_requests.push_back({});c.campaign_ready.push_back({});c.campaign_control.push_back({});}
  Bytes row,update;number(row,3,owner_departure?16:33);data(update,1,row);
  Bytes reason;number(reason,1,1);data(update,2,reason);
  auto body=frame_protobuf({},update);body.insert(body.begin(),{9,0,0,0,0,0,0,0});
  tb::rpcn::notices.push_back({1,body});const bool exited=tb::rpcn::pump_matching();
  const bool closes=campaign_room||(owner_departure&&!auto_grant);
  std::fprintf(stderr,"campaign=%d owner=%d callbacks=%zu event=%llu\n",campaign_room,owner_departure,callbacks.size(),static_cast<unsigned long long>(callbacks.empty()?0:callbacks[0][2]));
  assert(callbacks.size()==1 && callbacks[0][2]==(closes?0x1104:0x1102));
  assert(bool(tb::rpcn::active_room_membership())==!closes);
  assert(exited==closes);
  if(closes)assert(!c.room && !c.owner && !c.local && c.members.empty() && !c.campaign);
  else assert(c.room==9 && c.members==std::vector<uint16_t>{uint16_t(owner_departure?33:16)});
  if(closes)assert(c.pause_requests.empty() && c.campaign_ready.empty() && c.campaign_control.empty());
  // Delivered closure is one shot, including while the title's pause UI runs.
  assert(!tb::rpcn::pump_matching());assert(callbacks.size()==1);
  // Settle the ordinary Battle owner-migration lookup before resetting its fixture.
  if(!closes && owner_departure){response.set_value(Reply{});tb::rpcn::pump_matching();}
 }
 for(bool campaign_room:{false,true})for(uint16_t local:{16,33})for(unsigned failure=0;failure<5;++failure) {
  tb::rpcn::reset_matching();tb::rpcn::pump_matching();callbacks.clear();
  auto& c=tb::rpcn::contexts[1];c.started=true;c.room=9;c.owner=16;c.local=local;
  c.members={16,33};c.room_event={ids,77};
  c.member_names={{16,"Host"},{33,"Guest"}};
  c.joined=std::chrono::steady_clock::now();
  if(campaign_room)c.campaign=campaign::Descriptor{101,9,16,33,0,0,{}};
  auto peer=local==16?"Guest":"Host";
  if(failure==1)peer="Unrelated";
  if(failure==2)peer=local==16?"Host":"Guest";
  if(failure==4)c.members={local};
  tb::rpcn::failures.push_back({peer,c.joined+(failure==3?-std::chrono::seconds(1):std::chrono::seconds(1))});
  const bool closes=campaign_room && failure==0;
  assert(tb::rpcn::pump_matching()==closes);
  assert(callbacks.size()==unsigned(closes));
  if(closes){assert(callbacks[0][2]==0x1104);assert(tb::rpcn::events.at(callbacks[0][3]).image.read(0,1)==7);}
  assert(bool(tb::rpcn::active_room_membership())==!closes);
  assert(!tb::rpcn::pump_matching());assert(callbacks.size()==unsigned(closes));
 }
}
''')
            exe=out/'departure'
            compiled=subprocess.run(['c++','-std=c++20','-O1','-DPPU_NO_INLINE_LOADS','-DNOMINMAX',
                '-I'+str(out/'abi'),'-I'+str(ROOT),'-I'+str(ROOT/'external/ps3recomp/include'),
                str(source),str(ROOT/'rpcn/matching_room.cpp'),str(ROOT/'rpcn/campaign_session.cpp'),
                str(ROOT/'rpcn/online_pause.cpp'),str(ROOT/'rpcn/online_pause_transport.cpp'),'-pthread','-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(compiled.returncode,0,compiled.stderr)
            result=subprocess.run([str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)


if __name__=='__main__':unittest.main()
