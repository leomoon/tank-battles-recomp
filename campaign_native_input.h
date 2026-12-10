#pragma once
#include "rpcn/campaign_input.h"
namespace tb::campaign_native {
// Accessed only on the native title/pump thread. Background RPCN work queues
// notifications; it must not call these functions directly.
bool open(const rpcn::campaign::Descriptor&,uint16_t local,const std::array<uint8_t,32>& content,uint8_t host_peer,uint8_t guest_peer);
void close();
rpcn::campaign::Session& session();
void generations(const std::array<uint32_t,16>&);
void simulation(uint64_t tick,float delta);
bool commit(const rpcn::campaign::Commit&);
}
extern "C" unsigned tb_campaign_native_slots(uint32_t);
extern "C" unsigned tb_campaign_native_payload(uint32_t);
extern "C" void tb_campaign_native_init(uint32_t);
extern "C" void tb_campaign_native_finalize(uint32_t);
extern "C" int tb_campaign_native_load(void*);
extern "C" int tb_campaign_native_admit(void*);
extern "C" int tb_campaign_native_expand(void*);
extern "C" void tb_campaign_native_bind_controller(void*);
extern "C" void tb_campaign_native_retire_controller(uint32_t);
