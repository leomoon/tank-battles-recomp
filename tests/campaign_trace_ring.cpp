#include "campaign_trace_ring.h"
#include <cassert>
int main() {
    tb::campaign_trace::Ring<3> ring;
    for(unsigned i=0;i<10000;++i) {
        tb::campaign_trace::Event event;event.attempt=i/10;event.tick=i;ring.push(event);
    }
    auto snapshot=ring.snapshot();assert(snapshot.size()==3);
    assert(ring.overwritten()==9997);
    for(unsigned i=0;i<3;++i) {
        assert(snapshot[i].serial==9997+i);assert(snapshot[i].tick==9997+i);
    }
    // A new attempt does not exhaust a process-wide quota or discard the previous tail.
    tb::campaign_trace::Event event;event.attempt=1001;ring.push(event);
    snapshot=ring.snapshot();assert(snapshot.back().attempt==1001);
    assert(snapshot.front().tick==9998);
    tb::campaign_trace::Lifetimes<2> objects;
    const auto first=objects.observe(0x10000);
    assert(first.id && first.born);
    assert(objects.lookup(0x10000).id==first.id);
    assert(!objects.lookup(0x10040).id);
    assert(!objects.observe(0x10000).born);
    const auto other=objects.observe(0x10020);
    assert(other.id!=first.id);
    assert(!objects.observe(0x10040).id); // Explicit full-table failure.
    objects.retire(0x10000);
    assert(!objects.lookup(0x10000).id);
    const auto reused=objects.observe(0x10000);
    assert(reused.born && reused.id>other.id && reused.generation==2);
    objects.retire(0x10000);
    assert(objects.observe(0x10040).id>reused.id);
    assert(objects.observe(0x10020).id==other.id); // Tombstone keeps probe chain.
}
