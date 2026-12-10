#pragma once

// Client-owned metadata carried by existing RPCN binary attributes and Basic
// attachments. This is not a server command or a gameplay replication format.
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <mutex>
#include <string>
#include <chrono>
#include <span>
#include <stdexcept>
#include <vector>

namespace tb::rpcn::campaign {
using Bytes = std::vector<unsigned char>;
using View = std::span<const unsigned char>;
constexpr uint16_t room_attribute = 0x58;
constexpr uint16_t external_attribute = 0x56;
constexpr uint16_t member_attribute = 0x59;
// Bit 0: Campaign flow. Bit 1: sixteen-slot native compact input frames.
constexpr uint32_t required_capabilities = 3;
constexpr size_t metadata_size = 24;
constexpr size_t invitation_header_size = 46;

struct Mission {
    uint8_t chapter=0, mission=0;
    uint64_t session=0;
    bool operator==(const Mission&) const = default;
};

inline uint64_t read(View input, size_t offset, unsigned size) {
    if (offset>input.size() || size>input.size()-offset)
        throw std::runtime_error("Truncated Campaign metadata");
    uint64_t value=0;
    for (unsigned i=0;i<size;++i) value=(value<<8)|input[offset+i];
    return value;
}
inline void append(Bytes& output, uint64_t value, unsigned size) {
    for (unsigned i=size;i;--i) output.push_back(static_cast<unsigned char>(value>>(8*(i-1))));
}
inline bool prefix(View bytes, const std::array<unsigned char,4>& magic) {
    return bytes.size()>=magic.size() && std::equal(magic.begin(),magic.end(),bytes.begin());
}
inline Bytes encode(const Mission& value) {
    if (value.chapter>=10 || value.mission>=5 || !value.session)
        throw std::runtime_error("Invalid Campaign mission/session");
    Bytes bytes{'T','B','C','P',1,1,value.chapter,value.mission,2,0,0,metadata_size};
    append(bytes,required_capabilities,4);
    append(bytes,value.session,8);
    return bytes;
}
inline Mission decode(View bytes) {
    if (bytes.size()!=metadata_size || !prefix(bytes,{'T','B','C','P'}) ||
        bytes[4]!=1 || bytes[5]!=1 || bytes[8]!=2 || bytes[9] ||
        read(bytes,10,2)!=metadata_size || read(bytes,12,4)!=required_capabilities)
        throw std::runtime_error("Unsupported Campaign capability");
    Mission value{bytes[6],bytes[7],read(bytes,16,8)};
    if (value.chapter>=10 || value.mission>=5 || !value.session)
        throw std::runtime_error("Invalid Campaign mission/session");
    return value;
}

struct Invitation {
    Mission selected;
    uint64_t room=0, expires=0;
    Bytes original;
};
inline Bytes wrap_invitation(const Invitation& value) {
    if (!value.room || !value.expires || value.original.empty() ||
        value.original.size()>1024-invitation_header_size)
        throw std::runtime_error("Invalid Campaign invitation");
    Bytes bytes{'T','B','C','I'};
    auto metadata=encode(value.selected);
    bytes.insert(bytes.end(),metadata.begin(),metadata.end());
    append(bytes,value.room,8);append(bytes,value.expires,8);append(bytes,value.original.size(),2);
    bytes.insert(bytes.end(),value.original.begin(),value.original.end());
    return bytes;
}
// Non-Campaign attachments are returned unchanged by callers. Once the prefix
// matches, malformed/unsupported/expired data must fail closed, never fall back.
inline std::optional<Invitation> unwrap_invitation(View bytes, uint64_t now) {
    if (!prefix(bytes,{'T','B','C','I'})) return {};
    if (bytes.size()<invitation_header_size || bytes.size()>1024)
        throw std::runtime_error("Invalid Campaign invitation length");
    Invitation value;
    value.selected=decode(bytes.subspan(4,metadata_size));
    value.room=read(bytes,28,8);value.expires=read(bytes,36,8);
    const auto length=read(bytes,44,2);
    if (!value.room || value.expires<=now || value.expires-now>120 || !length ||
        length!=bytes.size()-invitation_header_size)
        throw std::runtime_error("Stale or malformed Campaign invitation");
    value.original.assign(bytes.begin()+invitation_header_size,bytes.end());
    return value;
}
inline Bytes wrap_member(const Mission& selected, View original) {
    // RPCN's existing member binary attribute is limited to 128 bytes.
    if (original.size()>128-4-metadata_size-2)
        throw std::runtime_error("Campaign member attribute exceeds 128 bytes");
    Bytes bytes{'T','B','C','M'};
    auto metadata=encode(selected);bytes.insert(bytes.end(),metadata.begin(),metadata.end());
    append(bytes,original.size(),2);bytes.insert(bytes.end(),original.begin(),original.end());
    return bytes;
}
struct Member { Mission selected; Bytes original; };
inline std::optional<Member> unwrap_member(View bytes) {
    if (!prefix(bytes,{'T','B','C','M'})) return {};
    if (bytes.size()<30 || bytes.size()>128 || read(bytes,28,2)!=bytes.size()-30)
        throw std::runtime_error("Invalid Campaign member capability");
    return Member{decode(bytes.subspan(4,metadata_size)),Bytes(bytes.begin()+30,bytes.end())};
}

// Captures identity and a local epoch for async work. Server-provided room data
// must match the selected session before it is exposed to the guest title.
struct Selection {
    Mission selected;
    std::string endpoint, npid;
    uint64_t identity_generation=0, epoch=0, expected_room=0, room=0;
    bool host=false;
    std::chrono::steady_clock::time_point deadline;
    bool peer_present=false;
};
class Sessions {
    mutable std::mutex mutex;
    std::optional<Selection> selected;
    uint64_t epoch=0;
public:
    bool begin(Mission mission, std::string endpoint, std::string npid,
               uint64_t generation, uint64_t room, bool host,
               std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now()) {
        encode(mission); // Validate before mutating any state.
        if (endpoint.empty() || npid.empty() || !generation || (host?room!=0:room==0)) return false;
        std::lock_guard guard(mutex);
        if (selected) return false;
        selected=Selection{mission,std::move(endpoint),std::move(npid),generation,++epoch,
                           room,0,host,now+std::chrono::seconds(120)};
        return true;
    }
    std::optional<Selection> snapshot(const std::string& endpoint,const std::string& npid,
                                      uint64_t generation,
                                      std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now()) {
        std::lock_guard guard(mutex);
        if (selected && (selected->endpoint!=endpoint || selected->npid!=npid ||
            selected->identity_generation!=generation || (!selected->room && now>=selected->deadline))) {
            selected.reset();++epoch;
        }
        return selected;
    }
    bool bind(uint64_t captured_epoch,uint64_t room,const Mission& mission) {
        std::lock_guard guard(mutex);
        if (!selected || captured_epoch!=selected->epoch || !room || selected->selected!=mission ||
            (selected->expected_room && selected->expected_room!=room) ||
            (selected->room && selected->room!=room) ||
            (!selected->room && std::chrono::steady_clock::now()>=selected->deadline)) return false;
        selected->room=room;selected->peer_present=!selected->host;return true;
    }
    void peer(uint64_t captured_epoch,bool present) {
        std::lock_guard guard(mutex);
        if (selected && selected->epoch==captured_epoch && selected->room)
            selected->peer_present=present;
    }
    void clear(uint64_t captured_epoch=0) {
        std::lock_guard guard(mutex);
        if (!captured_epoch || (selected && captured_epoch==selected->epoch)) {selected.reset();++epoch;}
    }
};
inline Sessions sessions;
}
