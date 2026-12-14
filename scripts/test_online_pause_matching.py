"""Exercise pause controls through production Matching2 decoding and send futures."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


class OnlinePauseMatching(unittest.TestCase):
    def test_authenticated_delivery_sends_and_cleanup(self):
        fixture=(ROOT/'tests/rpcn/room_browser.cpp').read_text().split('int main(){',1)[0]
        fixture=fixture.replace('std::vector<Notification> take_notifications(){return {};}',
            'static std::vector<Notification> notices;\nstd::vector<Notification> take_notifications(){return std::exchange(notices,{});}')
        fixture=fixture.replace('static unsigned searches=0;', 'static unsigned searches=0,sends=0;')
        fixture=fixture.replace('if(command==Request::search_room) ++searches;',
            'if(command==Request::search_room) ++searches;if(command==Request::send_room_message)++sends;')
        # std::exchange is used by the notification stub before matching.cpp.
        # POSIX headers may also arrive transitively through standard libraries.
        fixture='#include <utility>\n#ifndef _WIN32\n#include <unistd.h>\n#endif\n'+fixture
        with tempfile.TemporaryDirectory() as temporary:
            out=Path(temporary)
            subprocess.run(['python3',str(ROOT/'scripts/runtime_abi.py'),'--sdk',str(ROOT/'external/ps3recomp'),
                            '--output',str(out/'abi')],check=True,capture_output=True)
            source=out/'matching-pause.cpp'
            source.write_text(fixture+r'''
#include "rpcn/matching.cpp"
namespace battle_pause=tb::rpcn::online_pause;
constexpr battle_pause::Binding binding{101,9,1,1,16};
static void setup(uint16_t local,unsigned count=2) {
 reset_matching();pump_matching();callbacks.clear();sends=0;
 auto& c=tb::rpcn::contexts[1];c.started=true;c.room=9;c.owner=16;c.local=local;
 c.members={16,33};if(count>=3)c.members.push_back(71);if(count>=4)c.members.push_back(405);
 c.room_message={ids,77};c.room_event={ids,77};c.pause_capabilities={{16,101},{33,102}};
}
static Notification notice(uint16_t sender,const Bytes& payload,uint64_t room_id=9) {
 Bytes message;data(message,5,payload);auto framed=frame_protobuf({},message);
 Bytes body;for(unsigned i=0;i<8;++i)body.push_back(uint8_t(room_id>>(8*i)));
 body.push_back(uint8_t(sender));body.push_back(uint8_t(sender>>8));
 body.insert(body.end(),framed.begin(),framed.end());return {9,body};
}
static void incoming(uint16_t sender,const battle_pause::Record& record) {
 const auto bytes=*battle_pause::encode(record);tb::rpcn::notices.push_back(notice(sender,Bytes(bytes.begin(),bytes.end())));
 pump_matching();
}
int main(){
 for(unsigned count=2;count<=4;++count) {
  setup(16,count);assert(open_online_pause_channel(binding));assert(open_online_pause_channel(binding));
  auto changed=binding;++changed.session;assert(!open_online_pause_channel(changed));
  battle_pause::Record request{battle_pause::Kind::request,binding,0,0,0,0,true};
  incoming(33,request);incoming(33,request);
  auto got=take_online_pause_records(9);assert(got.size()==1 && got[0].sender==33 && got[0].record==request);
  assert(callbacks.empty());assert(take_online_pause_records(9).empty());
  incoming(999,request);assert(take_online_pause_records(9).empty());
  auto spoof=request;spoof.kind=battle_pause::Kind::prepare;spoof.serial=1;spoof.frame=120;
  incoming(33,spoof);assert(take_online_pause_records(9).empty());
  auto stale=request;++stale.binding.round;incoming(33,stale);assert(take_online_pause_records(9).empty());
  stale=request;++stale.binding.roster_revision;incoming(33,stale);assert(take_online_pause_records(9).empty());
  auto bad=*battle_pause::encode(request);bad[5]=battle_pause::version-1;
  tb::rpcn::notices.push_back(notice(33,Bytes(bad.begin(),bad.end())));pump_matching();
  assert(take_online_pause_records(9).empty() && callbacks.empty());
  const auto bytes=*battle_pause::encode(request);
  tb::rpcn::notices.push_back(notice(33,Bytes(bytes.begin(),bytes.end()-1)));pump_matching();
  assert(take_online_pause_records(9).empty() && callbacks.empty());
  // Ordinary native room messages retain the original guest callback route.
  tb::rpcn::notices.push_back(notice(33,Bytes{1,2,3,4}));pump_matching();
  assert(callbacks.size()==1 && callbacks[0][3]==0x2102);callbacks.clear();
  battle_pause::Record prepare{battle_pause::Kind::prepare,binding,1,120,0,0,true};
  assert(queue_online_pause_record(9,prepare)==battle_pause::Queued::queued);
  assert(queue_online_pause_record(9,prepare)==battle_pause::Queued::duplicate);
  pump_matching();assert(sends==1);pump_matching();assert(sends==1); // Future is stalled.
  auto next=prepare;++next.serial;++next.frame;assert(queue_online_pause_record(9,next)==battle_pause::Queued::queued);
  pump_matching();assert(sends==1);
  response.set_value(Reply{{0}});pump_matching();assert(sends==2);
  auto results=take_online_pause_results(9);assert(results.size()==1 && results[0].success && results[0].record==prepare);
  response.set_value(Reply{{8}});pump_matching();results=take_online_pause_results(9);
  assert(results.size()==1 && !results[0].success && results[0].record==next);
  assert(queue_online_pause_record(9,next)==battle_pause::Queued::duplicate);
  assert(queue_online_pause_record(9,next,true)==battle_pause::Queued::queued);
  pump_matching();assert(sends==3);
  response.set_exception(std::make_exception_ptr(std::runtime_error("fixture send failed")));
  pump_matching();results=take_online_pause_results(9);assert(results.size()==1 && !results[0].success);
  assert(callbacks.empty());
  close_online_pause_channel(9);assert(queue_online_pause_record(9,prepare)==battle_pause::Queued::rejected);
  incoming(33,request);assert(take_online_pause_records(9).empty() && callbacks.empty());
  assert(open_online_pause_channel(binding));
  // A real member departure invalidates the old roster's control queues.
  Bytes row,update;number(row,3,33);data(update,1,row);Bytes reason;number(reason,1,1);data(update,2,reason);
  auto departed=frame_protobuf({},update);departed.insert(departed.begin(),{9,0,0,0,0,0,0,0});
  tb::rpcn::notices.push_back({1,departed});pump_matching();
  assert(!tb::rpcn::contexts[1].battle_pause.opened());
  assert(!active_room_membership());assert(tb::rpcn::contexts[1].pause_capabilities.empty());assert(callbacks.size()==1 && callbacks[0][2]==0x1104);
 }
 // Joining a negotiated round cannot silently add a non-acknowledging peer.
 setup(16);assert(open_online_pause_channel(binding));
 {Bytes row,update;number(row,3,71);data(update,1,row);
  Bytes envelope;number(envelope,1,9);data(envelope,2,update);auto joined=frame_protobuf({},envelope);
  tb::rpcn::notices.push_back({0,joined});pump_matching();}
 assert(!active_room_membership());assert(tb::rpcn::contexts[1].pause_capabilities.empty());assert(callbacks.size()==1 && callbacks[0][2]==0x1104);
 // Failed controls use a one-shot native closure and cannot target another room.
 setup(16);assert(open_online_pause_channel(binding));
 assert(!fail_online_pause_channel(99));assert(fail_online_pause_channel(9));
 assert(pump_matching());assert(!active_room_membership());
 assert(callbacks.size()==1 && callbacks[0][2]==0x1104);
 callbacks.clear();assert(!pump_matching() && callbacks.empty());
 setup(33);assert(open_online_pause_channel(binding));
 battle_pause::Record prepare{battle_pause::Kind::prepare,binding,1,120,0,0,true};
 incoming(16,prepare);assert(take_online_pause_records(9).size()==1 && callbacks.empty());
 assert(queue_online_pause_record(9,prepare)==battle_pause::Queued::rejected); // Guest cannot author a release/prepare.
 close_online_pause_channel(9);tb::rpcn::contexts[1].campaign=campaign::Descriptor{};
 assert(!open_online_pause_channel(binding));incoming(16,prepare);assert(callbacks.empty());
}
''')
            exe=out/'matching-pause'
            result=subprocess.run(['c++','-std=c++20','-O1','-DPPU_NO_INLINE_LOADS','-DNOMINMAX',
                '-I'+str(out/'abi'),'-I'+str(ROOT),'-I'+str(ROOT/'external/ps3recomp/include'),str(source),
                str(ROOT/'rpcn/matching_room.cpp'),str(ROOT/'rpcn/campaign_session.cpp'),
                str(ROOT/'rpcn/online_pause.cpp'),str(ROOT/'rpcn/online_pause_transport.cpp'),
                '-pthread','-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            result=subprocess.run([str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)


if __name__=='__main__':unittest.main()
