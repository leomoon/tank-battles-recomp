#include "relay_transport.h"
#include "relay_routes.h"
#include "peer_queue.h"
#include "external/ps3recomp/libs/network/np_peer_transport.h"
#include "client.h"
#include "worker.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <cstdio>
#include <algorithm>
#include <deque>
#include <limits>
#include <mutex>
#include <thread>
#include <openssl/rand.h>
namespace tb::rpcn::relay {
namespace {using Clock=std::chrono::steady_clock;
#ifdef _WIN32
using Socket=SOCKET;constexpr Socket invalid=INVALID_SOCKET;void close_socket(Socket s){closesocket(s);}
#else
using Socket=int;constexpr Socket invalid=-1;void close_socket(Socket s){close(s);}
#endif
}
struct UdpBinding::Impl {
 Allocation allocation;Socket socket=invalid;bool bound=false,winsock=false;uint64_t sequence=0;ReplayWindow window;Clock::time_point next{},heard=Clock::now();
 explicit Impl(Allocation a):allocation(std::move(a)){}
 ~Impl(){if(socket!=invalid)close_socket(socket);
#ifdef _WIN32
 if(winsock)WSACleanup();
#endif
 }
 bool send(unsigned char kind,Member member,std::span<const unsigned char> payload){if(sequence==std::numeric_limits<uint64_t>::max())return false;auto bytes=seal(allocation,true,{kind,sequence++,member,{payload.begin(),payload.end()}});return ::send(socket,reinterpret_cast<const char*>(bytes.data()),bytes.size(),0)==static_cast<int>(bytes.size());}
};
UdpBinding::UdpBinding(Allocation a):impl_(std::make_unique<Impl>(std::move(a))){
#ifdef _WIN32
 WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data))throw std::runtime_error("Relay Winsock startup failed");impl_->winsock=true;
#endif
 const auto&e=impl_->allocation.endpoints;if(!(e.flags&1))throw std::runtime_error("Server has no UDP relay");
 addrinfo hints{};hints.ai_socktype=SOCK_DGRAM;hints.ai_family=AF_UNSPEC;addrinfo* addresses=nullptr;
 if(getaddrinfo(e.udp_host.c_str(),std::to_string(e.udp_port).c_str(),&hints,&addresses))throw std::runtime_error("Cannot resolve UDP relay");
 std::unique_ptr<addrinfo,decltype(&freeaddrinfo)>guard(addresses,freeaddrinfo);
 for(auto*address=addresses;address;address=address->ai_next){auto s=::socket(address->ai_family,SOCK_DGRAM,0);if(s==invalid)continue;if(::connect(s,address->ai_addr,address->ai_addrlen)==0){impl_->socket=s;break;}close_socket(s);}
 if(impl_->socket==invalid)throw std::runtime_error("Cannot connect UDP relay");
#ifdef _WIN32
 u_long mode=1;if(ioctlsocket(impl_->socket,FIONBIO,&mode))throw std::runtime_error("Cannot set relay nonblocking");
#else
 if(fcntl(impl_->socket,F_SETFL,O_NONBLOCK)<0)throw std::runtime_error("Cannot set relay nonblocking");
#endif
}
UdpBinding::~UdpBinding()=default;
bool UdpBinding::ready()const{return impl_->bound&&Clock::now()-impl_->heard<std::chrono::seconds(15);}
bool UdpBinding::send(Member to,std::span<const unsigned char> data){return ready()&&data.size()<=1126&&impl_->send(3,to,data);}
std::vector<Datagram> UdpBinding::pump(){
 std::vector<Datagram> result;auto&i=*impl_;auto now=Clock::now();
 if(now>=i.next){if(i.bound)i.send(4,{},{});else{std::array<unsigned char,16>nonce{};if(RAND_bytes(nonce.data(),nonce.size())!=1)throw std::runtime_error("Relay random generator failed");i.send(1,{},nonce);}i.next=now+(i.bound?std::chrono::seconds(5):std::chrono::seconds(1));}
 for(unsigned count=0;count<64;++count){std::array<unsigned char,1201>b{};const auto n=::recv(i.socket,reinterpret_cast<char*>(b.data()),b.size(),0);if(n<0)break;if(n>1200)continue;try{auto frame=open(i.allocation,false,std::span(b.data(),static_cast<size_t>(n)));if(!i.window.accept(frame.seq))continue;if(frame.kind==6&&frame.member==Member{}&&frame.payload.size()==16)i.send(7,{},frame.payload);else if(frame.kind==2&&frame.member==Member{}&&frame.payload.size()==16){i.bound=true;i.heard=now;}else if(frame.kind==5)i.heard=now;else if(frame.kind==3&&i.bound){i.heard=now;result.push_back({frame.member,std::move(frame.payload)});}}catch(const std::exception&){}}
 return result;
}
}
namespace tb::rpcn {
namespace {
using Clock=std::chrono::steady_clock;using namespace std::chrono_literals;
struct Intent {std::vector<unsigned char>title;uint64_t room=0,revision=0;};
struct Runtime {
 std::mutex mutex;Intent intent;relay::Routes routes;bool bound=false;std::deque<relay::Datagram> outgoing;std::deque<relay::Id> revoked;Worker worker;
 Runtime(){worker.start([this](WorkerStopToken stop){run(stop);});}
 ~Runtime(){worker.request_stop();if(worker.joinable())worker.join();}
 void run(WorkerStopToken stop){
  Intent active;std::optional<relay::Allocation> allocation;std::unique_ptr<relay::UdpBinding> udp;std::future<Reply> pending;bool refreshing=false;Clock::time_point refresh{},expiry{};uint64_t session=0;
  while(!stop.stop_requested()){
   Intent next;std::deque<relay::Id> removed;{std::lock_guard guard(mutex);next=intent;removed.swap(revoked);}
   if(allocation&&std::find(removed.begin(),removed.end(),allocation->id)!=removed.end()){allocation.reset();udp.reset();pending={};}
   auto identity=status();
   if(next.revision!=active.revision||relationships().generation!=session||identity.state!=State::online){
    if(allocation)submit(Request::relay_release,relay::allocation_identity(*allocation));
    active=std::move(next);session=relationships().generation;allocation.reset();udp.reset();pending={};refreshing=false;
    if(active.room&&active.title.size()==12&&identity.relay_capabilities){auto bytes=active.title;for(unsigned i=0;i<8;++i)bytes.push_back(active.room>>(8*i));pending=submit(Request::relay_allocate,std::move(bytes));}
   }
   try{
    if(pending.valid()&&pending.wait_for(0ms)==std::future_status::ready){auto reply=pending.get();if(!refreshing){allocation=relay::allocation(reply.body);udp=std::make_unique<relay::UdpBinding>(*allocation);expiry=Clock::now()+std::chrono::seconds(allocation->lifetime);refresh=Clock::now()+std::chrono::seconds(allocation->lifetime/2);std::fprintf(stderr,"[rpcn-relay] allocated room=%llu\n",static_cast<unsigned long long>(active.room));}else{if(reply.body.size()<7||reply.body[0])throw std::runtime_error("Relay allocation refresh failed");expiry=Clock::now()+60s;refresh=Clock::now()+30s;refreshing=false;}}
    if(allocation&&Clock::now()>=expiry)throw std::runtime_error("Relay allocation expired");
    if(allocation&&!pending.valid()&&Clock::now()>=refresh){pending=submit(Request::relay_refresh,relay::allocation_identity(*allocation));refreshing=true;refresh=Clock::now()+5s;}
    if(udp){
        std::deque<relay::Datagram> sends;{std::lock_guard guard(mutex);bound=intent.revision==active.revision&&udp->ready();if(intent.revision==active.revision)sends.swap(outgoing);else outgoing.clear();}
        for(auto& datagram:sends)udp->send(datagram.sender,datagram.payload);
        auto queue_generation=peer_queue_generation();auto received=udp->pump();
        for(const auto& datagram:received){std::optional<PeerAddress> source;{std::lock_guard guard(mutex);if(intent.revision==active.revision)source=routes.address(datagram.sender);}if(source)peer_queue_push(*source,datagram.payload,queue_generation);}
    }else{std::lock_guard guard(mutex);bound=false;outgoing.clear();}
   }catch(const std::exception&error){std::fprintf(stderr,"[rpcn-relay] %s\n",error.what());if(allocation)submit(Request::relay_release,relay::allocation_identity(*allocation));allocation.reset();udp.reset();pending={};}
   std::this_thread::sleep_for(10ms);
  }
  if(allocation)submit(Request::relay_release,relay::allocation_identity(*allocation));
 }
};
Runtime& runtime(){static Runtime value;return value;}
}
std::optional<PeerAddress> relay_install_peer(std::string npid,relay::Member member){auto&r=runtime();std::lock_guard guard(r.mutex);return r.routes.install(std::move(npid),member);}
int32_t relay_send(const void* data,uint32_t len,PeerAddress destination){
 if(!relay::Routes::synthetic(destination))return NP_PEER_PASS;
 auto&r=runtime();std::lock_guard guard(r.mutex);auto member=r.routes.resolve(destination);
 if(!member)return NP_PEER_UNREACHABLE;
 if(len>1126)return NP_PEER_TOO_LARGE;
 if(!r.bound||r.outgoing.size()>=256)return NP_PEER_WOULD_BLOCK;
 const auto*bytes=static_cast<const unsigned char*>(data);relay::Bytes payload;if(len)payload.assign(bytes,bytes+len);r.outgoing.push_back({*member,std::move(payload)});return static_cast<int32_t>(len);
}
void relay_enter_room(std::span<const unsigned char>title,uint64_t room){if(!status().relay_capabilities)return;auto&r=runtime();std::lock_guard guard(r.mutex);r.routes.clear();r.outgoing.clear();r.bound=false;r.intent={{title.begin(),title.end()},room,r.intent.revision+1};}
void relay_leave_room(uint64_t room){auto&r=runtime();std::lock_guard guard(r.mutex);if(r.intent.room==room){r.routes.clear();r.outgoing.clear();r.bound=false;r.intent.room=0;++r.intent.revision;}}
void relay_revoked(std::span<const unsigned char> body){if(body.size()!=33)return;auto&r=runtime();std::lock_guard guard(r.mutex);if(r.revoked.size()<64){relay::Id id;std::copy_n(body.begin(),16,id.begin());r.revoked.push_back(id);}}
void relay_reset(){auto&r=runtime();std::lock_guard guard(r.mutex);r.routes.clear();r.outgoing.clear();r.bound=false;r.intent.room=0;++r.intent.revision;}
}
