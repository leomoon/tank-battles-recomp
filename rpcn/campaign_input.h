#pragma once
#include <cstdint>

namespace tb::rpcn::campaign::input {
constexpr unsigned battle_slots=4, campaign_slots=16;
constexpr uint8_t battle_tag=0xff, campaign_tag=16;
constexpr uint32_t compact_vtable=0xa78a68;
constexpr unsigned data_offset=0x30, encoded_slot_size=8;
// One frame number followed by the original eight-byte record for each slot.
constexpr unsigned battle_payload=4+battle_slots*encoded_slot_size;
constexpr unsigned control_offset=data_offset+campaign_slots*encoded_slot_size;
constexpr unsigned control_size=16;
constexpr unsigned campaign_payload=4+campaign_slots*encoded_slot_size+control_size;
// Capacity is fixed even when session state changes during native teardown.
constexpr unsigned allocation=control_offset+control_size;
constexpr bool valid_tag(uint8_t tag) {return tag==battle_tag || tag==campaign_tag;}
constexpr unsigned slots(uint8_t tag) {return tag==campaign_tag?campaign_slots:battle_slots;}
constexpr unsigned payload(uint8_t tag) {return tag==campaign_tag?campaign_payload:battle_payload;}

struct Control {
    uint64_t session=0;
    uint32_t round=0;
    uint8_t chapter=0,mission=0,flags=0;
};
constexpr uint8_t release_briefing=1, pause_simulation=2;
class Controls {
    Control wanted;
    uint8_t applied=0;
    uint32_t last_frame=0;
    bool received=false;
public:
    void begin(uint64_t session,uint32_t round,uint8_t chapter,uint8_t mission) {
        wanted={session,round,chapter,mission,0};applied=0;received=false;last_frame=0;
    }
    bool briefing(bool ready) {
        if(ready)wanted.flags|=release_briefing;
        return applied&release_briefing;
    }
    bool pause(bool paused) {
        wanted.flags=(wanted.flags&~pause_simulation)|(paused?pause_simulation:0);
        return applied&pause_simulation;
    }
    Control packet() const {return wanted;}
    uint32_t frame() const {return last_frame;}
    bool accept(uint32_t frame,Control value) {
        if(!wanted.round || value.session!=wanted.session || value.round!=wanted.round ||
            value.chapter!=wanted.chapter || value.mission!=wanted.mission ||
            (value.flags&~3u) || (received && frame<=last_frame))return false;
        applied=value.flags;last_frame=frame;received=true;return true;
    }
};
}

extern "C" void tb_campaign_input_begin(uint64_t session,uint32_t round,unsigned chapter,unsigned mission);
extern "C" int tb_campaign_input_briefing(int ready);
extern "C" int tb_campaign_input_pause(int paused);
extern "C" unsigned tb_campaign_input_frame();
