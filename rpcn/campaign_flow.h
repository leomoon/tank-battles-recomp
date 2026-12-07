#pragma once
#include "campaign_session.h"

namespace tb::rpcn::campaign {
// Mission choices use the same stock room-message transport as the briefing.
// Capability/member metadata remains immutable for the lifetime of the room.
enum class MissionPhase : uint8_t { selection=1, progression=2 };
enum class MissionAction : uint8_t { offer=1, ready=2, commit=3, advance=4 };
struct MissionChange {
    uint64_t session=0;
    uint32_t sequence=0,round=0;
    uint8_t chapter=0,mission=0;
    MissionPhase phase=MissionPhase::selection;
    MissionAction action=MissionAction::offer;
    bool terminal=false;
    bool operator==(const MissionChange&) const = default;
};
inline Bytes encode_mission_change(const MissionChange& value) {
    if (!value.session || !value.sequence || value.chapter>=10 || value.mission>=5 ||
        (value.phase!=MissionPhase::selection && value.phase!=MissionPhase::progression) ||
        (value.phase==MissionPhase::selection ? value.round!=0 : value.round==0) ||
        value.action<MissionAction::offer || value.action>MissionAction::advance ||
        ((value.terminal || value.action==MissionAction::advance) && value.phase!=MissionPhase::progression))
        throw std::runtime_error("Invalid Campaign mission change");
    Bytes bytes{'T','B','C','G',1,uint8_t(value.phase),uint8_t(value.action),0};
    append(bytes,value.session,8);append(bytes,value.sequence,4);append(bytes,value.round,4);
    bytes.insert(bytes.end(),{value.chapter,value.mission,0,uint8_t(value.terminal)});
    return bytes;
}
inline MissionChange decode_mission_change(View bytes) {
    if (bytes.size()!=28 || !prefix(bytes,{'T','B','C','G'}) || bytes[4]!=1 ||
        bytes[7] || bytes[26] || bytes[27]>1)
        throw std::runtime_error("Unsupported Campaign mission change");
    MissionChange value{read(bytes,8,8),uint32_t(read(bytes,16,4)),uint32_t(read(bytes,20,4)),
                        bytes[24],bytes[25],MissionPhase(bytes[5]),MissionAction(bytes[6]),bool(bytes[27])};
    encode_mission_change(value);return value;
}
class MissionGate {
    uint64_t session=0;
    uint32_t round=0,sequence=0;
    MissionPhase phase=MissionPhase::selection;
    std::optional<MissionChange> offer;
    bool applied=false,peer_ready=false,released=false,peer_continue=false;
    bool matches(MissionChange value) const {
        if (!offer) return false;
        value.action=MissionAction::offer;return value==*offer;
    }
public:
    void reset(uint64_t nonce=0,uint32_t attempt=0,MissionPhase kind=MissionPhase::selection) {
        session=nonce;round=attempt;phase=kind;sequence=0;offer.reset();
        applied=peer_ready=released=peer_continue=false;
    }
    MissionChange propose(uint8_t chapter,uint8_t mission,bool terminal=false) {
        if (offer && offer->chapter==chapter && offer->mission==mission && offer->terminal==terminal) return *offer;
        if (sequence==UINT32_MAX) throw std::runtime_error("Campaign selection sequence exhausted");
        MissionChange value{session,sequence+1,round,chapter,mission,phase,MissionAction::offer,terminal};
        encode_mission_change(value);
        offer=value;++sequence;applied=true;peer_ready=released=false;return value;
    }
    bool accept(const MissionChange& value) {
        encode_mission_change(value);
        if (value.session!=session || value.round!=round || value.phase!=phase) return false;
        if (value.action==MissionAction::offer) {
            if (value.sequence<sequence || (value.sequence==sequence && !matches(value))) return false;
            if (value.sequence==sequence) return true;
            offer=value;sequence=value.sequence;applied=peer_ready=released=peer_continue=false;return true;
        }
        if (!matches(value)) return false;
        if (value.action==MissionAction::ready) peer_ready=true;
        else if (value.action==MissionAction::advance) peer_ready=peer_continue=true;
        else if (applied) released=true;
        else return false;
        return true;
    }
    bool apply(uint32_t revision) {
        if (!offer || offer->sequence!=revision) return false;
        applied=true;return true;
    }
    bool can_commit() const {return offer && applied && peer_ready;}
    bool committed() const {return released;}
    bool peer_requested_continue() const {return peer_continue;}
    void commit() {if (can_commit()) released=true;}
    std::optional<MissionChange> current() const {return offer;}
};
}
