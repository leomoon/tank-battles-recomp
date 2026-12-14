#include "content_identity.h"
#include <algorithm>
#include <bit>
namespace tb::rpcn::campaign {
void ContentHash::block() {
    static constexpr uint32_t k[]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64]{};
    for(unsigned i=0;i<16;++i)for(unsigned j=0;j<4;++j)w[i]=(w[i]<<8)|buffer_[i*4+j];
    for(unsigned i=16;i<64;++i) {
        const auto x=w[i-15],y=w[i-2];
        w[i]=w[i-16]+(std::rotr(x,7)^std::rotr(x,18)^(x>>3))+w[i-7]+(std::rotr(y,17)^std::rotr(y,19)^(y>>10));
    }
    auto a=state_[0],b=state_[1],c=state_[2],d=state_[3],e=state_[4],f=state_[5],g=state_[6],h=state_[7];
    for(unsigned i=0;i<64;++i) {
        const auto t1=h+(std::rotr(e,6)^std::rotr(e,11)^std::rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];
        const auto t2=(std::rotr(a,2)^std::rotr(a,13)^std::rotr(a,22))+((a&b)^(a&c)^(b&c));
        h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    const std::array<uint32_t,8> result{a,b,c,d,e,f,g,h};
    for(unsigned i=0;i<8;++i)state_[i]+=result[i];
}
void ContentHash::update(std::span<const uint8_t> input) {
    bytes_+=input.size();
    while(!input.empty()) {
        const auto count=std::min<size_t>(64-used_,input.size());
        std::copy_n(input.begin(),count,buffer_.begin()+used_);used_+=count;input=input.subspan(count);
        if(used_==64){block();used_=0;}
    }
}
std::array<uint8_t,32> ContentHash::finish()const {
    auto value=*this;const auto bits=bytes_*8;
    const uint8_t marker=0x80,zero=0;value.update({&marker,1});
    while(value.used_!=56)value.update({&zero,1});
    std::array<uint8_t,8> length{};
    for(unsigned i=0;i<8;++i)length[i]=uint8_t(bits>>(56-8*i));
    value.update(length);
    std::array<uint8_t,32> output{};
    for(unsigned i=0;i<32;++i)output[i]=uint8_t(value.state_[i/4]>>(24-8*(i%4)));
    return output;
}
}
