#pragma once
#include "rpcn/campaign_input.h"
namespace tb::campaign_native {
// Accessed only on the native title/pump thread. Background RPCN work queues
// notifications; it must not call these functions directly.
bool open(const rpcn::campaign::Descriptor&,uint16_t local,const std::array<uint8_t,32>& content,uint8_t host_peer,uint8_t guest_peer,bool native_loading=false);
void close();
void capture_progress(uint32_t scene);
bool players_ready();
rpcn::campaign::Session& session();
void generations(const std::array<uint32_t,16>&);
void simulation(uint64_t tick,float delta);
bool commit(const rpcn::campaign::Commit&);
bool pause_request(bool paused,uint16_t sender,uint64_t session,uint32_t attempt,uint32_t serial);
bool paused();
rpcn::campaign::input::PauseState pause_state();
void flow_ready(bool confirmed=false);
void flow_retry(void* context=nullptr);
rpcn::campaign::ReadyReport flow_report();
bool flow_peer(const rpcn::campaign::ReadyReport&,uint16_t sender);
void flow_prepare();
bool flow_menu_apply(void*,const rpcn::campaign::Commit&,uint16_t sender);
}
extern "C" unsigned tb_campaign_native_slots(uint32_t);
extern "C" unsigned tb_campaign_native_payload(uint32_t);
extern "C" void tb_campaign_native_init(uint32_t);
extern "C" void tb_campaign_native_finalize(uint32_t);
extern "C" int tb_campaign_native_load(void*);
extern "C" int tb_campaign_native_admit(void*);
extern "C" int tb_campaign_native_expand(void*);
extern "C" void tb_campaign_native_bind_controller(void*);
extern "C" void tb_campaign_native_bind_turret(void*);
extern "C" void tb_campaign_native_save_snapshot(void*);
// Nonzero means the local application animation call is handled by actor passes.
extern "C" int tb_campaign_native_animations_local();
extern "C" void tb_campaign_native_animations_step(void*);
extern "C" void tb_campaign_native_retire_controller(uint32_t);
// Capture the application-owned world root; defer only negotiated playing updates.
extern "C" int tb_campaign_native_model_local(void*);
extern "C" void tb_campaign_native_model_clock(void*);
