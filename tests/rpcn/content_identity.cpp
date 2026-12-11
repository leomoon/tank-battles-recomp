#include "rpcn/content_identity.h"
#include <cassert>
#include <string>
using tb::rpcn::campaign::ContentHash;
static std::string hex(const ContentHash& hash) {
    static constexpr char digits[]="0123456789abcdef";std::string out;
    for(auto value:hash.finish()){out+=digits[value>>4];out+=digits[value&15];}return out;
}
int main() {
    ContentHash empty;assert(hex(empty)=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const uint8_t abc[]={'a','b','c'};ContentHash short_input;short_input.update(abc);
    assert(hex(short_input)=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    ContentHash million;const uint8_t a='a';for(unsigned n=0;n<1000000;++n)million.update({&a,1});
    assert(hex(million)=="cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    assert(hex(million)==hex(million)); // Finishing is non-destructive.
}
