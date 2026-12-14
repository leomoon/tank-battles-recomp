"""Exercise the production Campaign widget bridge against separate native radio lists."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]


class CampaignSelectionWidgetsTests(unittest.TestCase):
    def test_guest_mirrors_both_lists_and_cannot_navigate(self):
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp)
            (out/'ppu_recomp.h').write_text('''#pragma once
#include <cstdint>
#define PPU_THREAD_LOCAL thread_local
struct ppu_context {uint64_t gpr[32]{};double fpr[32]{};uint64_t lr=0;};
uint8_t vm_read8(uint64_t);
uint32_t vm_read32(uint64_t);
void vm_write8(uint64_t,uint8_t);
void vm_write32(uint64_t,uint32_t);
''')
            (out/'main.cpp').write_text(r'''
#include "ppu_recomp.h"
#include "rpcn/basic.h"
#include "rpcn/matching.h"
#include "campaign_native_input.h"
#include "campaign_ui_native.h"
#include <cassert>
#include <cstring>
#include <vector>
#include <map>
#include <string>
static std::vector<uint8_t> memory(0xb00000);
static std::optional<tb::rpcn::RoomMembership> room;
static tb::rpcn::campaign::Session runtime_session;
static bool shared_paused=false;
static unsigned requests=0,restores=0,constructs=0;
static uint32_t menu_object=0x180000;
static std::map<uint32_t,std::string> strings;
static unsigned ready_calls=0,round_starts=0;
static unsigned network_resets=0,roster_bindings=0;
void tb_show_network_toast(const char*,const char*){}

static std::optional<std::array<uint8_t,32>> identity;
static bool allow_join=false;
static bool ready_players=true;
static unsigned join_requests=0;
static std::optional<tb::rpcn::campaign::Descriptor> offered;
static unsigned pickers=0;
std::optional<std::array<uint8_t,32>> tank_battles_campaign_identity(){return identity;}
namespace tb::campaign_native {
rpcn::campaign::Session& session(){return runtime_session;}
void close(){runtime_session.close();shared_paused=false;}
void capture_progress(uint32_t){}
bool paused(){return shared_paused;}
bool players_ready(){return ready_players;}
rpcn::campaign::input::PauseState pause_state(){return {unsigned(shared_paused),shared_paused};}
bool pause_request(bool,uint16_t,uint64_t,uint32_t,uint32_t){++requests;return true;}
void flow_ready(bool){++ready_calls;}
void flow_retry(void*){++ready_calls;}
}
uint8_t vm_read8(uint64_t at){return memory.at(at);}
uint32_t vm_read32(uint64_t at){uint32_t n=0;for(unsigned i=0;i<4;++i)n=n*256+vm_read8(at+i);return n;}
void vm_write8(uint64_t at,uint8_t n){memory.at(at)=n;}
void vm_write32(uint64_t at,uint32_t n){for(unsigned i=0;i<4;++i)vm_write8(at+i,n>>(24-i*8));}
namespace tb::rpcn {
bool guest_range(uint64_t at,uint64_t size){return at>=0x10000 && at<memory.size() && size<=memory.size()-at;}
void campaign_shortcut(CampaignShortcut){}
void campaign_attachment(CampaignAttachment){}
void campaign_invite_result(CampaignInviteResult){}
std::optional<RoomMembership> active_room_membership(){return room;}
bool send_campaign_pause_request(uint64_t,const CampaignPauseRequest&){++requests;return true;}
std::vector<CampaignPauseRequest> take_campaign_pause_requests(uint64_t){return {};}
void cancel_campaign_offer(){}
bool prepare_campaign_offer(const campaign::Descriptor&){return false;}
std::optional<campaign::Descriptor> current_campaign_offer(){return offered;}
bool expect_campaign_invitation(const campaign::Descriptor&,std::string_view){++join_requests;return allow_join;}
}
extern "C" {thread_local void (*g_trampoline_fn)(void*)=nullptr;}
static uint32_t selected_child(uint32_t widget,bool index) {
 const auto head=vm_read32(widget+0x28);auto node=vm_read32(head);unsigned n=0;
 while(node!=head){const auto child=vm_read32(node+8);if(vm_read8(child+0x78))return index?n:child;node=vm_read32(node);++n;}
 return index?~0u:0;
}
extern "C" void ps3_indirect_call_to(ppu_context* ctx,uint32_t function) {
 const auto widget=uint32_t(ctx->gpr[3]);
 if(function==0x14b1d4)ctx->gpr[3]=selected_child(widget,true);
 else if(function==0x14a7e8)ctx->gpr[3]=selected_child(widget,false);
 else if(function==0x14b384){vm_write8(widget+0x78,ctx->gpr[4]);if(ctx->gpr[5])vm_write8(widget+0x79,ctx->gpr[4]);}
 else if(function==0xbc1c4){assert(!tb_campaign_pause_open(ctx));++constructs;ctx->gpr[3]=menu_object;vm_write8(menu_object+0x78,1);}
 else if(function==0x1434b8){vm_write32(widget+0xc,ctx->gpr[4]);vm_write8(widget+0x10,!ctx->gpr[4]);}
 else if(function==0xad8a4)++round_starts;
 else if(function==0x1694c8)ctx->gpr[3]=0x170000;
 else if(function==0x169284){assert(ctx->gpr[4]<=1);vm_write8(ctx->gpr[3]+8,ctx->gpr[4]);}
 else if(function==0x154508)ctx->gpr[3]=0x171000;
 else if(function==0x1af47c)ctx->gpr[3]=room->local;
 else if(function==0x154150){assert(ctx->gpr[4]==2);}
 else if(function==0x156924){++roster_bindings;ctx->gpr[3]=1;}
 else if(function==0x1536a0)++network_resets;
 else if(function==0xdce84)++pickers;
 else if(function==0xc6b1c)ctx->gpr[3]=0x182000;
 else if(function==0x1f2e4)ctx->gpr[3]=0x14000;
 else if(function==0x33ab0)ctx->gpr[3]=0x15000;
 else if(function==0x2e748){tb_campaign_pause_hold(ctx);vm_write8(widget+0x20,ctx->gpr[4]);++restores;}
 else if(function==0x7cb718){std::string value;for(auto at=uint32_t(ctx->gpr[4]);vm_read8(at);++at)value+=char(vm_read8(at));strings[widget]=value;}
 else if(function==0x7c8de8)strings[widget]=strings.at(ctx->gpr[4]);
 else if(function==0x7cb480)strings.erase(widget);
 else std::abort();
}
#include "campaign_ui_native.cpp"
static uint32_t next=0x20000;
static uint32_t allocate(unsigned size){auto at=next;next+=size;return at;}
static uint32_t widget(const char* name,bool visible=true) {
 auto at=allocate(0x500);vm_write32(at,0x18000);vm_write32(at+0x18,std::strlen(name));
 const bool heap=std::strlen(name)>15;const auto text=heap?allocate(std::strlen(name)+1):at+8;
 vm_write32(at+0x1c,heap?std::strlen(name):15);if(heap)vm_write32(at+8,text);
 for(unsigned i=0;i<std::strlen(name);++i)vm_write8(text+i,name[i]);vm_write8(at+0x78,visible);vm_write8(at+0x79,visible);return at;
}
static void children(uint32_t parent,std::initializer_list<uint32_t> items) {
 auto head=allocate(12),last=head;vm_write32(parent+0x28,head);
 for(auto child:items){auto node=allocate(12);vm_write32(last,node);vm_write32(node+8,child);last=node;}
 vm_write32(last,head);
}
static uint32_t radio(const char* name,bool visible=true) {
 auto list=widget(name,visible),a=widget("first"),b=widget("second",false);children(list,{a,b});return list;
}
int main(){
 vm_write32(0xaf1b38,0x10000);vm_write32(0x18020,0x19000);vm_write32(0x19000,0x14b384);vm_write32(0x19004,0xae26e0);
 auto level=widget("level"),chapters=widget("Chapters"),page=widget("levelinfo"),other=widget("levelinfo",false);
 auto preview=radio("levellist"),rows=radio("levellist",false),untouched=radio("levellist");
 children(page,{preview,rows});children(other,{untouched});children(chapters,{page,other});children(level,{chapters});
 ppu_context ctx;assert(apply_selection(ctx,level,0,1));
 assert(selected_child(preview,true)==1);assert(selected_child(rows,true)==1);assert(selected_child(untouched,true)==0);
 auto head=vm_read32(preview+0x28),first_node=vm_read32(head),second_node=vm_read32(first_node);
 assert(vm_read8(vm_read32(first_node+8)+0x79)==1);
 assert(vm_read8(vm_read32(second_node+8)+0x79)==0);
 assert(vm_read32(0x1002c)==0 && vm_read32(0x10030)==1);
 selected=campaign::Descriptor{};selected->session=17;
 room=tb::rpcn::RoomMembership{42,16,33,{16,33},selected};stage=Stage::guest_selection;
 ctx.gpr[4]=1;assert(tb_campaign_level_input(&ctx)==1);
 owner_widget=level;ctx.gpr[3]=level;ctx.gpr[5]=2;
 assert(consume_guest_confirm(&ctx) && ctx.gpr[3]==1);
 ctx.gpr[3]=level;ctx.gpr[5]=1;assert(!consume_guest_confirm(&ctx));
 stage=Stage::tanks;ctx.gpr[5]=2;assert(!consume_guest_confirm(&ctx));stage=Stage::guest_selection;
 ctx.gpr[4]=3;assert(tb_campaign_level_input(&ctx)==0);
 ctx.gpr[4]=4;assert(tb_campaign_level_input(&ctx)==0);
 ctx.gpr[4]=5;assert(tb_campaign_level_input(&ctx)==0);
 ctx.gpr[4]=6;assert(tb_campaign_level_input(&ctx)==0);
 room->local=16;ctx.gpr[4]=1;assert(tb_campaign_level_input(&ctx)==0);
 stage=Stage::tanks;assert(tb_campaign_selection_player(0)==0);
 room->local=33;assert(tb_campaign_selection_player(0)==1);assert(tb_campaign_selection_player(1)==~0u);
 stage=Stage::idle;assert(tb_campaign_selection_player(0)==0);
 // Exercise the production UI bridge for both local member roles. Neither
 // opening request nor Options navigation may independently resume gameplay.
 for(auto local:{16u,33u}) {
  tb::rpcn::campaign::Descriptor d{100+local,42,16,33,0,0,{}};d.content[0]=7;
  runtime_session.close();assert(runtime_session.open(d,local,d.content));room->local=local;
  vm_write32(0x10028,1);vm_write32(0x10020,0x11000);vm_write32(0x11004,0x13000);vm_write32(0x136d8,1);
  vm_write32(0x110a4,0);vm_write32(0x110a8,0);shared_paused=false;
  tb_campaign_pause_poll(&ctx);auto before=requests;
  assert(tb_campaign_pause_open(&ctx)==1 && ctx.gpr[3]==0 && requests==before+1);
  assert(!vm_read8(0x15020));shared_paused=true;tb_campaign_pause_apply(&ctx,true);
  assert(vm_read32(0x110a8)==menu_object && vm_read8(0x15020)==1);
  vm_write32(0x110a4,menu_object);vm_write32(0x110a8,0);tb_campaign_pause_poll(&ctx);
  vm_write32(0x110a4,menu_object+0x1000);before=requests;tb_campaign_pause_poll(&ctx);assert(requests==before);
  vm_write32(0x110a4,0);tb_campaign_pause_poll(&ctx);assert(requests==before+1);
  ctx.gpr[4]=0;tb_campaign_pause_hold(&ctx);assert(ctx.gpr[4]==1);
  shared_paused=false;tb_campaign_pause_apply(&ctx,false);
  assert(vm_read8(0x110ac)==1 && vm_read8(0x15020)==0);
  ctx.gpr[4]=0;tb_campaign_pause_hold(&ctx);assert(ctx.gpr[4]==0);
 }
 assert(constructs==2 && restores==4);
 runtime_session.close();tb::rpcn::campaign::Descriptor d{101,42,16,33,0,0,{}};d.content[0]=7;
 assert(runtime_session.open(d,16,d.content,tb::rpcn::campaign::Phase::loading));
 ctx.gpr[1]=0x1a0000;
 for(unsigned chapter=0;chapter<10;++chapter){
  vm_write32(0x1002c,chapter);ctx.gpr[3]=0x160000;ctx.gpr[4]=0x160100;
  assert(tb_campaign_briefing_copy(&ctx,0));
  assert(strings.at(0x160000)=="data/2d/sprites/prologues/chapter"+std::to_string(chapter+1)+"/chapter"+std::to_string(chapter+1)+".xml");
  assert(ctx.gpr[1]==0x1a0000 && ctx.gpr[4]==0x160100);
  assert(tb_campaign_briefing_copy(&ctx,1));assert(strings.at(0x160000)=="data/2d/sprites/prologues/basicwindow/basicwindow.xml");
 }
 vm_write32(0x160114,10);assert(!tb_campaign_briefing_copy(&ctx,0));vm_write32(0x160114,0);
 auto advance=[&](tb::rpcn::campaign::Phase to,unsigned mission=0){
  auto c=runtime_session.propose(to,tb::rpcn::campaign::Action::advance,0,0,mission,0);assert(c);
  assert(runtime_session.ready(33,d.session,c->transition));assert(runtime_session.apply(*c,16,0));return *c;
 };
 tb_campaign_flow_round(&ctx);assert(vm_read32(0x1002c)==0);
 const auto before_players=ready_calls;ready_players=false;
 assert(!tb_campaign_briefing_gate(&ctx,1));assert(ready_calls==before_players);
 assert(flow_view.briefing_confirm); // Early confirmation remains latched.
 ready_players=true;assert(!tb_campaign_briefing_gate(&ctx,0));assert(ready_calls==before_players+1);
 advance(tb::rpcn::campaign::Phase::briefing);assert(!tb_campaign_briefing_gate(&ctx,0));
 advance(tb::rpcn::campaign::Phase::intro);assert(tb_campaign_briefing_gate(&ctx,0));assert(!tb_campaign_briefing_gate(&ctx,1));
 advance(tb::rpcn::campaign::Phase::playing);advance(tb::rpcn::campaign::Phase::debrief);
 assert(!tb_campaign_results_dismiss(&ctx,1));assert(flow_view.debrief_confirm);assert(!flow_view.result_closing);
 assert(!tb_campaign_results_dismiss(&ctx,1));assert(!flow_view.result_closing);
 auto next=advance(tb::rpcn::campaign::Phase::loading,1);tb_campaign_flow_apply(&ctx,&next);
 assert(vm_read32(0x10030)==1);assert(!tb_campaign_results_gate(&ctx,0));
 assert(tb_campaign_results_dismiss(&ctx,0));assert(!tb_campaign_results_dismiss(&ctx,1));
 assert(tb_campaign_results_gate(&ctx,1));assert(!tb_campaign_results_gate(&ctx,1));
 assert(tb_campaign_results_continue(&ctx));assert(vm_read8(0x14016)==1);assert(vm_read32(0x10030)==1);
 tb_campaign_flow_apply(&ctx,&next);assert(!tb_campaign_results_gate(&ctx,1));assert(vm_read32(0x10030)==1);
 tb_campaign_flow_round(&ctx);assert(!tb_campaign_briefing_gate(&ctx,1));
 advance(tb::rpcn::campaign::Phase::briefing,1);advance(tb::rpcn::campaign::Phase::intro,1);
 assert(tb_campaign_briefing_gate(&ctx,0));assert(!tb_campaign_briefing_gate(&ctx,1));
 advance(tb::rpcn::campaign::Phase::playing,1);tb_campaign_flow_round(&ctx);
 assert(flow_view.retrying);assert(!tb_campaign_briefing_gate(&ctx,1));
 auto retry=runtime_session.propose(tb::rpcn::campaign::Phase::loading,tb::rpcn::campaign::Action::retry,0,0,1,0);assert(retry);
 assert(runtime_session.ready(33,d.session,retry->transition));assert(runtime_session.apply(*retry,16,0));tb_campaign_flow_apply(&ctx,&*retry);
 assert(runtime_session.attempt()==3 && flow_view.attempt==3 && !flow_view.retrying && !flow_view.result_release);
 assert(round_starts==1);
 assert(vm_read32(0x10030)==1 && !tb_campaign_briefing_gate(&ctx,0));
 advance(tb::rpcn::campaign::Phase::briefing,1);advance(tb::rpcn::campaign::Phase::intro,1);
 assert(tb_campaign_briefing_gate(&ctx,0));assert(!tb_campaign_briefing_gate(&ctx,1));
 // Quitting co-op must release the Campaign invitation filter for Battle.
 stage=Stage::tanks;selected=d;owner_widget=level;roster_room=d.room;
 published_selection=std::pair<uint16_t,uint16_t>{0,1};
 pause_presenting=true;pause_menu_seen=true;pause_menu=menu_object;
 tb::rpcn::BasicMessage invitation;assert(!attachment(invitation));
 tb_campaign_network_reset();
 assert(stage==Stage::idle && !selected && !owner_widget && !roster_room && !published_selection);
 assert(!flow_view.session && !pause_presenting && !pause_menu_seen && !pause_menu);
 assert(!runtime_session.descriptor().session && attachment(invitation) && !invitation.campaign);
 tb_campaign_network_reset();assert(attachment(invitation));
 stage=Stage::tanks;selected=d;flow_view.session=d.session;
 tb_campaign_network_reset();assert(stage==Stage::idle && !selected && !flow_view.session && attachment(invitation));
 assert(runtime_session.open(d,33,d.content,tb::rpcn::campaign::Phase::loading));stage=Stage::tanks;selected=d;
 tb_campaign_network_reset();assert(!runtime_session.descriptor().session && stage==Stage::idle && attachment(invitation));
 for(auto pending_stage:{Stage::content,Stage::creating,Stage::joining}) {
  stage=pending_stage;selected=d;tb_campaign_network_reset();assert(stage==pending_stage && selected==d);
 }
 // Native room closure during level selection has no gameplay Session yet.
 // Both the hosting selector and invited selector must release their filter.
 for(auto selecting:{Stage::hosting,Stage::guest_selection}) {
  runtime_session.close();stage=selecting;selected=d;owner_widget=level;
  roster_room=42;roster_members={16,33};published_selection=std::pair<uint16_t,uint16_t>{0,0};
  tb_campaign_network_reset();
  assert(stage==Stage::idle && !selected && !owner_widget && !roster_room && roster_members.empty());
  assert(!published_selection && attachment(invitation));
  identity=d.content;allow_join=true;
  assert(accept(d,"Host") && stage==Stage::joining);cancel(ctx);
 }
 join_requests=0;allow_join=false;identity.reset();
 assert(!tb_campaign_briefing_copy(&ctx,0));
 for(auto pending_stage:{Stage::requested,Stage::content,Stage::creating,Stage::hosting,Stage::joining,Stage::guest_selection}) {
  stage=pending_stage;selected=d;owner_widget=level;roster_room=42;
  flow_view.session=d.session;pause_menu=menu_object;invitation_cancelled=true;
  ctx.gpr[3]=level;ctx.gpr[5]=6;
  assert(!tb_campaign_selector_event(&ctx));
  assert(stage==Stage::idle && !selected && !owner_widget && !roster_room);
  assert(!flow_view.session && !pause_menu && !invitation_cancelled && attachment(invitation));
 }
 assert(network_resets==8);
 stage=Stage::hosting;selected=d;roster_room=42;roster_members={16,33};published_selection=std::pair<uint16_t,uint16_t>{0,0};
 room=tb::rpcn::RoomMembership{42,16,16,{16,33},d};
 bind_native_roster(ctx);assert(roster_bindings==0 && published_selection);
 room->members={16};bind_native_roster(ctx);assert(!published_selection && !roster_room);
 published_selection=std::pair<uint16_t,uint16_t>{0,0};room->members={16,34};bind_native_roster(ctx);
 assert(roster_bindings==1 && roster_room==42 && !published_selection);
 bind_native_roster(ctx);assert(roster_bindings==1);cancel(ctx);room.reset();
 identity=d.content;auto incompatible=d;incompatible.content[0]^=1;
 assert(!accept(incompatible,"Host") && join_requests==0 && stage==Stage::idle);
 assert(!accept(d,"Host") && join_requests==1 && stage==Stage::idle);
 allow_join=true;assert(accept(d,"Host") && stage==Stage::joining);
 auto count=join_requests;assert(!accept(d,"Host") && join_requests==count);
 deadline=Clock::now()-std::chrono::seconds(1);
 assert(accept(d,"Host") && join_requests==count+1 && stage==Stage::joining);
 room=tb::rpcn::RoomMembership{42,16,33,{16,33},d};
 assert(tb_campaign_join_selector(&ctx));
 assert(stage==Stage::guest_selection && vm_read8(0x170008)==1);
 assert(vm_read32(0x10028)==1 && vm_read32(vm_read32(0x10020)+0xfb8+0x520)==2);
 assert(!tb_campaign_join_selector(&ctx));
 cancel(ctx);assert(stage==Stage::idle && attachment(invitation));
 // The native teardown hook must retire UI/input latches in every bound
 // lifecycle phase, for both roles.
 // Reopening immediately must not inherit a prior confirmation or pause.
 for(uint16_t local:{16,33})for(auto phase:{campaign::Phase::selection,campaign::Phase::tanks,
     campaign::Phase::loading,campaign::Phase::briefing,campaign::Phase::intro,
     campaign::Phase::playing,campaign::Phase::debrief,campaign::Phase::transition}) {
  runtime_session.close();assert(runtime_session.open(d,local,d.content));
  campaign::Session leader;assert(leader.open(d,d.host,d.content));
  for(auto to:{campaign::Phase::tanks,campaign::Phase::loading,campaign::Phase::briefing,
      campaign::Phase::intro,campaign::Phase::playing,campaign::Phase::debrief,campaign::Phase::transition}) {
   if(runtime_session.phase()==phase)break;
   const auto commit=leader.propose(to,campaign::Action::advance,0,0,0,0);assert(commit);
   assert(runtime_session.stage(*commit,d.host,0));
   assert(leader.ready(d.guest,d.session,commit->transition));
   assert(runtime_session.ready(local==d.host?d.guest:d.host,d.session,commit->transition));
   assert(leader.apply(*commit,d.host,0));assert(runtime_session.apply(*commit,d.host,0));
  }
  assert(runtime_session.phase()==phase);
  room=tb::rpcn::RoomMembership{42,16,local,{16,33},d};
  stage=Stage::tanks;selected=d;owner_widget=level;roster_room=42;roster_members={16,33};
  published_selection=std::pair<uint16_t,uint16_t>{0,0};invitation_cancelled=true;
  flow_view.session=d.session;flow_view.briefing_confirm=true;flow_view.briefing_released=true;
  flow_view.debrief_confirm=true;flow_view.result_closing=true;flow_view.retrying=true;
  flow_view.result_release=77;flow_view.result_consumed=76;
  pause_presenting=true;pause_menu_seen=true;pause_menu=menu_object;
  pause_session=d.session;pause_request_serial=9;pause_request_value=true;shared_paused=true;
  tb_campaign_network_reset();
  assert(!runtime_session.descriptor().session && !runtime_session.pending() && !shared_paused);
  assert(stage==Stage::idle && !selected && !owner_widget && !roster_room && roster_members.empty() && !published_selection);
  assert(!invitation_cancelled && !flow_view.session && !flow_view.briefing_confirm && !flow_view.briefing_released);
  assert(!flow_view.debrief_confirm && !flow_view.result_closing && !flow_view.retrying);
  assert(!flow_view.result_release && !flow_view.result_consumed);
  assert(!pause_presenting && !pause_menu_seen && !pause_menu && !pause_session);
  assert(pause_request_serial==~0u && !pause_request_value && attachment(invitation));
  tb_campaign_network_reset();assert(stage==Stage::idle && attachment(invitation));
  auto reopened=d;reopened.session+=1000;
  assert(runtime_session.open(reopened,local,reopened.content,campaign::Phase::loading));
  assert(runtime_session.attempt()==1 && !runtime_session.pending() && !runtime_session.paused());
 }
 // Room creation reconstructs the host's selector with its native default
 // selection. Preserve the offered mission in both image and label radios
 // before opening the picker or allowing a default preview to be published.
 for(unsigned chapter:{0,1}) {
 runtime_session.close();stage=Stage::creating;selected=d;selected->chapter=chapter;selected->mission=1;offered=selected;
 deadline=Clock::now()+std::chrono::seconds(15);
 room=tb::rpcn::RoomMembership{42,16,16,{16},selected};
 const auto restored_level=widget("localmultiplayermap"),restored_chapters=widget("Chapters");
 const auto restored_page=widget("levelinfo"),restored_images=radio("levellist"),restored_labels=radio("levellist",false);
 const auto other_page=widget("levelinfo",false),other_images=radio("levellist"),other_labels=radio("levellist",false);
 children(restored_page,{restored_images,restored_labels});children(other_page,{other_images,other_labels});
 children(restored_chapters,{restored_page,other_page});children(restored_level,{restored_chapters});
 vm_write32(restored_level+0x64,0xaae228);vm_write32(0x10020,0x130000);vm_write32(0x1300a4,restored_level);vm_write32(0x10028,1);
 requested_construction=constructions;tb_campaign_selector_construct();
 assert(selected_child(restored_images,true)==0 && selected_child(restored_labels,true)==0);
 ctx.gpr[3]=restored_level;ctx.gpr[5]=1;
 assert(tb_campaign_selector_event(&ctx));
 assert(stage==Stage::hosting && pickers==chapter+1 && selected->chapter==chapter && selected->mission==1);
 assert(selected_child(restored_images,true)==(chapter?0:1) && selected_child(restored_labels,true)==(chapter?0:1));
 assert(selected_child(other_images,true)==(chapter?1:0) && selected_child(other_labels,true)==(chapter?1:0));
 assert(vm_read32(0x1002c)==chapter && vm_read32(0x10030)==1);
 }
}
''')
            exe=out/'selection'
            result=subprocess.run(['c++','-std=c++20','-O2','-ffunction-sections','-fdata-sections',
                                   '-DTB_DEVELOPER_DIAGNOSTICS=0','-I'+str(out),'-I'+str(ROOT),
                                   str(out/'main.cpp'),str(ROOT/'rpcn/campaign_session.cpp'),'-Wl,--gc-sections','-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            subprocess.run([str(exe)],check=True,timeout=10)


if __name__=='__main__':unittest.main()
