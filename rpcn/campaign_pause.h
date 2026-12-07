#pragma once
#include "campaign_session.h"

namespace tb::rpcn::campaign {
enum class PauseAction : uint8_t { request=1, state=2 };
struct Pause {
    uint64_t session=0;
    uint32_t round=0,sequence=0;
    PauseAction action=PauseAction::request;
    bool paused=false;
    bool operator==(const Pause&) const = default;
};
inline Bytes encode_pause(const Pause& value) {
    if (!value.session || !value.round || !value.sequence ||
        (value.action!=PauseAction::request && value.action!=PauseAction::state))
        throw std::runtime_error("Invalid Campaign pause");
    Bytes bytes{'T','B','C','U',1,uint8_t(value.action),uint8_t(value.paused),0};
    append(bytes,value.session,8);append(bytes,value.round,4);append(bytes,value.sequence,4);
    return bytes;
}
inline Pause decode_pause(View bytes) {
    if (bytes.size()!=24 || !prefix(bytes,{'T','B','C','U'}) || bytes[4]!=1 || bytes[6]>1 || bytes[7])
        throw std::runtime_error("Unsupported Campaign pause");
    Pause value{read(bytes,8,8),uint32_t(read(bytes,16,4)),uint32_t(read(bytes,20,4)),PauseAction(bytes[5]),bool(bytes[6])};
    encode_pause(value);return value;
}
class PauseVotes {
    uint64_t session=0;
    uint32_t round=0,sent=0,received=0;
    bool local=false,peer=false,canonical=false;
public:
    void reset(uint64_t nonce=0,uint32_t attempt=0) {
        session=nonce;round=attempt;sent=received=0;local=peer=canonical=false;
    }
    void local_menu(bool open) {local=open;}
    bool desired() const {return local || peer;}
    bool paused() const {return canonical;}
    Pause packet(bool host) {
        if (sent==UINT32_MAX) throw std::runtime_error("Campaign pause sequence exhausted");
        Pause value{session,round,sent+1,host?PauseAction::state:PauseAction::request,host?desired():local};
        encode_pause(value);++sent;return value;
    }
    bool accept(const Pause& value,bool host) {
        encode_pause(value);
        if (value.session!=session || value.round!=round || value.sequence<=received ||
            value.action!=(host?PauseAction::request:PauseAction::state)) return false;
        received=value.sequence;
        if (host) peer=value.paused;else canonical=value.paused;
        return true;
    }
    void acknowledged(const Pause& value) {
        if (value.session==session && value.round==round && value.action==PauseAction::state)
            canonical=value.paused;
    }
};
}
