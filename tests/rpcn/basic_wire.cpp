#include "rpcn/basic.h"
#include <cassert>
#include <cstdio>
#include <stdexcept>
using Bytes=std::vector<unsigned char>;
int main() {
    tb::rpcn::BasicMessage original;
    original.communication_id="NPWR00718_00";original.features=1;
    original.data=Bytes(24);original.data[7]=56;
    const auto request=tb::rpcn::encode_basic_message(original,{"PlayerB"});
    // SendMessageRequest.message is a length-delimited protobuf field.
    assert(request[4]==10 && request[5]<128);
    Bytes notification={'P','l','a','y','e','r','A',0};
    const unsigned size=request[5];
    for (unsigned i=0;i<4;++i) notification.push_back(size>>(8*i));
    notification.insert(notification.end(),request.begin()+6,request.begin()+6+size);
    const auto decoded=tb::rpcn::decode_basic_notification(notification);
    assert(decoded.sender=="PlayerA" && decoded.communication_id==original.communication_id);
    assert(decoded.type==3 && decoded.subtype==0 && decoded.features==1 && decoded.data==original.data);
    // Every truncation must reject the notification, including inside its attachment.
    for (size_t i=0;i<notification.size();++i) {
        bool rejected=false;
        try { tb::rpcn::decode_basic_notification(std::span(notification).first(i)); }
        catch (const std::runtime_error&) { rejected=true; }
        assert(rejected);
    }
    auto invalid=original;invalid.data.resize(1025);
    bool rejected=false;
    try {tb::rpcn::encode_basic_message(invalid,{"PlayerB"});}
    catch(const std::runtime_error&) {rejected=true;}
    assert(rejected);
    tb::rpcn::campaign::Descriptor descriptor{123,456,1,0,0,0,{}};descriptor.content[0]=7;
    original.campaign=descriptor;
    auto campaign_request=tb::rpcn::encode_basic_message(original,{"PlayerB"});
    size_t cursor=5;unsigned message_size=0,shift=0;
    while(true){const auto byte=campaign_request.at(cursor++);message_size|=unsigned(byte&127)<<shift;if(!(byte&128))break;shift+=7;}
    Bytes campaign_notice={'P','l','a','y','e','r','A',0};
    for(unsigned n=0;n<4;++n)campaign_notice.push_back(message_size>>(8*n));
    campaign_notice.insert(campaign_notice.end(),campaign_request.begin()+cursor,campaign_request.begin()+cursor+message_size);
    const auto coop=tb::rpcn::decode_basic_notification(campaign_notice);
    assert(coop.campaign==descriptor && coop.data==original.data);
    assert(!tb::rpcn::campaign::accept_invitation(descriptor,"PlayerA"));
    tb::rpcn::campaign::invitation_validator(+[](const tb::rpcn::campaign::Descriptor& d,std::string_view sender){return d.session==123 && sender=="PlayerA";});
    assert(tb::rpcn::campaign::accept_invitation(descriptor,"PlayerA"));
    assert(!tb::rpcn::campaign::accept_invitation(descriptor,"WrongPlayer"));
    tb::rpcn::campaign::invitation_validator(nullptr);
    original.campaign.reset();original.data={'T','B','C','P',0};
    const auto malformed=tb::rpcn::encode_basic_message(original,{"PlayerB"});
    Bytes malformed_notice={'P','l','a','y','e','r','A',0};
    const auto malformed_size=malformed[5];
    for(unsigned n=0;n<4;++n)malformed_notice.push_back(malformed_size>>(8*n));
    malformed_notice.insert(malformed_notice.end(),malformed.begin()+6,malformed.begin()+6+malformed_size);
    rejected=false;
    try{tb::rpcn::decode_basic_notification(malformed_notice);}catch(const std::runtime_error&){rejected=true;}
    assert(rejected);
    puts("PASS: RPCN invitation fields, exact attachment and malformed/truncated payloads");
}
