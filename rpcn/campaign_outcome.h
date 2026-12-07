#pragma once
#include "campaign_session.h"
#include <cmath>
#include <cstring>

namespace tb::rpcn::campaign {
// A single host-owned final timer carried by stock Matching2 room messages.
// Actor/input/RNG traffic continues through the title's original peer protocol.
struct Outcome {
    uint64_t session=0;
    uint32_t round=0,remaining=0;
    uint8_t chapter=0,mission=0;
    bool operator==(const Outcome&) const = default;
};
inline bool valid_time(uint32_t bits) {
    float value;std::memcpy(&value,&bits,sizeof value);
    return std::isfinite(value) && value>=0 && value<=86400;
}
inline Bytes encode_outcome(const Outcome& value) {
    if (!value.session || !value.round || value.chapter>=10 || value.mission>=5 ||
        !valid_time(value.remaining)) throw std::runtime_error("Invalid Campaign outcome");
    Bytes bytes{'T','B','C','O',1,value.chapter,value.mission,0};
    append(bytes,value.session,8);append(bytes,value.round,4);append(bytes,value.remaining,4);
    return bytes;
}
inline Outcome decode_outcome(View bytes) {
    if (bytes.size()!=24 || !prefix(bytes,{'T','B','C','O'}) || bytes[4]!=1 || bytes[7])
        throw std::runtime_error("Unsupported Campaign outcome");
    Outcome value{read(bytes,8,8),uint32_t(read(bytes,16,4)),uint32_t(read(bytes,20,4)),bytes[5],bytes[6]};
    encode_outcome(value);
    return value;
}
class Outcomes {
    std::optional<Outcome> expected,received;
public:
    void begin(Outcome value) {encode_outcome(value);expected=value;received.reset();}
    void clear() {expected.reset();received.reset();}
    bool accept(const Outcome& value) {
        if (!expected || value.session!=expected->session || value.round!=expected->round ||
            value.chapter!=expected->chapter || value.mission!=expected->mission ||
            !valid_time(value.remaining) || (received && *received!=value)) return false;
        received=value;return true;
    }
    std::optional<Outcome> result() const {return received;}
    std::optional<Outcome> current() const {return expected;}
};

enum class BriefingAction : uint8_t { ready=1, dismiss=2, start=3 };
struct Briefing {
    uint64_t session=0;
    uint32_t round=0;
    uint8_t chapter=0,mission=0;
    BriefingAction action=BriefingAction::ready;
    bool operator==(const Briefing&) const = default;
};
inline Bytes encode_briefing(const Briefing& value) {
    if (!value.session || !value.round || value.chapter>=10 || value.mission>=5 ||
        value.action<BriefingAction::ready || value.action>BriefingAction::start)
        throw std::runtime_error("Invalid Campaign briefing");
    Bytes bytes{'T','B','C','B',1,value.chapter,value.mission,uint8_t(value.action)};
    append(bytes,value.session,8);append(bytes,value.round,4);append(bytes,0,4);
    return bytes;
}
inline Briefing decode_briefing(View bytes) {
    if (bytes.size()!=24 || !prefix(bytes,{'T','B','C','B'}) || bytes[4]!=1 || read(bytes,20,4))
        throw std::runtime_error("Unsupported Campaign briefing");
    Briefing value{read(bytes,8,8),uint32_t(read(bytes,16,4)),bytes[5],bytes[6],BriefingAction(bytes[7])};
    encode_briefing(value);return value;
}
// One remote status may arrive just before this machine enters the next round.
// Keep only that exact next generation, never an unbounded message history.
class Briefings {
    uint64_t session=0;
    uint32_t round=0;
    std::optional<Briefing> expected,early;
    bool peer_ready=false,requested=false,released=false;
    void apply(const Briefing& value) {
        peer_ready=true;
        if (value.action==BriefingAction::dismiss) requested=true;
        if (value.action==BriefingAction::start) released=true;
    }
public:
    void reset(uint64_t nonce=0) {
        session=nonce;round=0;expected.reset();early.reset();
        peer_ready=requested=released=false;
    }
    void begin(Briefing value) {
        encode_briefing(value);
        if (session!=value.session) reset(value.session);
        expected=value;round=value.round;peer_ready=requested=released=false;
        if (early && early->session==value.session && early->round==value.round &&
            early->chapter==value.chapter && early->mission==value.mission) apply(*early);
        early.reset();
    }
    bool accept(const Briefing& value) {
        encode_briefing(value);
        if (value.session!=session) return false;
        if (expected && value.round==round && value.chapter==expected->chapter && value.mission==expected->mission) {
            apply(value);return true;
        }
        if (round!=UINT32_MAX && value.round==round+1) {
            if (early && (early->chapter!=value.chapter || early->mission!=value.mission)) return false;
            if (!early || value.action>early->action) early=value;
            return true;
        }
        return false;
    }
    void confirm() {requested=true;}
    void release() {released=true;}
    bool can_start() const {return expected && peer_ready && requested;}
    bool started() const {return released;}
    std::optional<Briefing> current() const {return expected;}
};
}
