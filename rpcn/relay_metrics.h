#pragma once
// Opt-in, bounded local durations. Never subtract clocks from different peers.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
namespace tb::rpcn {
inline bool relay_metrics_enabled() {
    static const bool enabled=[] {const char* p=std::getenv("TB_RELAY_METRICS");return p && *p=='1';}();
    return enabled;
}
inline void relay_metric(unsigned stage, double microseconds, size_t depth=0) {
    if(!relay_metrics_enabled())return;
    struct Bin {unsigned long long count=0;double sum=0,maximum=0;size_t depth=0;};
    static std::mutex mutex;
    static std::array<Bin,4> bins{};
    static auto next=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    std::lock_guard guard(mutex);
    if(stage>=bins.size())return;
    auto& b=bins[stage];++b.count;b.sum+=microseconds;b.maximum=std::max(b.maximum,microseconds);b.depth=std::max(b.depth,depth);
    auto now=std::chrono::steady_clock::now();
    if(now<next)return;
    const char* names[]={"outgoing-age","decoded-age","decoded-reject","decoded-expired"};
    for(unsigned i=0;i<bins.size();++i) {
        const auto& v=bins[i];
        std::fprintf(stderr,"[relay-metric] stage=%s count=%llu mean_us=%.3f max_us=%.3f max_depth=%zu\n",names[i],v.count,v.count?v.sum/v.count:0,v.maximum,v.depth);
    }
    bins={};next=now+std::chrono::seconds(5);
}
}

namespace tb::rpcn {
// Same-host test peers may correlate these fingerprints on one monotonic clock.
// Across machines use local durations only. No payload bytes or keys are stored.
inline void relay_packet_trace(unsigned stage, const unsigned char* data, size_t size) {
    static const char* path=std::getenv("TB_RELAY_PACKET_TRACE");
    if(!path || !*path)return;
    static std::mutex mutex;
    std::lock_guard guard(mutex);
    static unsigned count=0;
    if(count>=65536)return;
    static FILE* file=std::fopen(path,"w");
    if(!file)return;
    unsigned long long hash=14695981039346656037ULL;
    for(size_t i=0;i<size;++i)hash=(hash^data[i])*1099511628211ULL;
    const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::fprintf(file,"%lld %u %zu %016llx\n",static_cast<long long>(ns),stage,size,hash);
    if((++count%128)==0 || count==65536)std::fflush(file);
}
}
