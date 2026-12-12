#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tb::campaign_trace {
// Caller owns synchronization. No allocations occur while recording an event.
struct Event {
    uint64_t serial=0, session=0, tick=0;
    uint32_t attempt=0, chapter=0, mission=0, kind=0, slot=0, generation=0;
    uint32_t frame=0xffffffffu, caller=0, network_frame=0xffffffffu;
    std::array<uint32_t,48> words{};
};
// Guest addresses remain local lookup keys and are never serialized.
template<std::size_t Capacity> class Lifetimes {
    struct Entry {uint32_t address=0,id=0,generation=0;bool live=false;};
    std::array<Entry,Capacity> entries{};
    uint32_t next=0;
public:
    struct Handle {uint32_t id=0,generation=0;bool born=false;};
    Handle lookup(uint32_t address) const {
        if(!address)return {};
        for(std::size_t n=0;n<Capacity;++n) {
            const auto& e=entries[((address>>4)+n)%Capacity];
            if(e.address==address)return e.live?Handle{e.id,e.generation,false}:Handle{};
            if(!e.address)return {};
        }
        return {};
    }
    Handle observe(uint32_t address) {
        if(!address)return {};
        std::size_t available=Capacity;
        for(std::size_t n=0;n<Capacity;++n) {
            const auto i=((address>>4)+n)%Capacity;
            auto& e=entries[i];
            if(e.address==address) {
                const bool born=!e.live;
                if(born){e.id=++next;++e.generation;e.live=true;}
                return {e.id,e.generation,born};
            }
            if(!e.live && available==Capacity)available=i;
            if(!e.address)break;
        }
        if(available==Capacity)return {};
        auto& e=entries[available];e={address,++next,1,true};
        return {e.id,e.generation,true};
    }
    void retire(uint32_t address) {
        for(std::size_t n=0;n<Capacity;++n) {
            auto& e=entries[((address>>4)+n)%Capacity];
            if(e.address==address){e.live=false;return;}
            if(!e.address)return;
        }
    }
};
template<std::size_t Capacity> class Ring {
    static_assert(Capacity>0);
    std::array<Event,Capacity> events{};
    uint64_t next=0;
    std::size_t used=0;
public:
    void push(Event event) {
        event.serial=next;
        events[next%Capacity]=event;
        ++next;
        if(used<Capacity)++used;
    }
    uint64_t overwritten() const {return next-used;}
    std::vector<Event> snapshot() const {
        std::vector<Event> result;result.reserve(used);
        for(uint64_t i=next-used;i<next;++i)result.push_back(events[i%Capacity]);
        return result;
    }
};
}
