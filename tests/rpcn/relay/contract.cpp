#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <stdexcept>
using Bytes=std::vector<unsigned char>;
struct Reader {
 const Bytes& b; size_t n=0;
 unsigned u16(){if(b.size()-n<2)throw std::runtime_error("short"); unsigned v=b[n]|b[n+1]<<8;n+=2;return v;}
 std::string str(size_t cap){auto len=u16();if(len>cap||len>b.size()-n)throw std::runtime_error("length");std::string s(b.begin()+n,b.begin()+n+len);n+=len;return s;}
};
Bytes check(const Bytes& b){
 Reader r{b}; auto flags=r.u16();auto host=r.str(253);auto port=r.u16();auto url=r.str(2048);
 if(r.n!=b.size()||!flags||(flags&~3))throw std::runtime_error("flags/trailing");
 if(flags&1){if(host.empty()||!port||host=="0.0.0.0"||host=="::"||host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:")!=std::string::npos)throw std::runtime_error("host");}
 else if(!host.empty()||port)throw std::runtime_error("disabled UDP");
 if(flags&2){auto slash=url.find('/',6); if(!url.starts_with("wss://")||slash==std::string::npos||slash==6||url.find_first_of("@?#\\")!=std::string::npos)throw std::runtime_error("url");for(unsigned char c:url)if(c<=32||c>=127)throw std::runtime_error("url chars");}
 else if(!url.empty())throw std::runtime_error("disabled WSS");
 Bytes out; auto word=[&](unsigned v){out.push_back(v&255);out.push_back(v>>8);};
 auto string=[&](const std::string& v){word(v.size());out.insert(out.end(),v.begin(),v.end());};
 word(flags);string(host);word(port);string(url);return out;
}
bool greeting(const Bytes& b,bool alpn){
 if(!alpn)return b==Bytes{34,0,0,0};
 return b.size()==12&&Bytes(b.begin(),b.begin()+10)==Bytes{34,0,0,0,'R','L','Y','1',1,0}&&b[10]>0&&b[10]<=3&&b[11]==0;
}
void greetings(){
 Bytes stock{34,0,0,0}, extension{34,0,0,0,'R','L','Y','1',1,0,3,0};
 if(!greeting(stock,false)||greeting(stock,true)||greeting(extension,false)||!greeting(extension,true))throw std::runtime_error("greeting negotiation");
 for(size_t n=0;n<extension.size();++n)if(greeting(Bytes(extension.begin(),extension.begin()+n),true))throw std::runtime_error("short greeting");
 extension[8]=2;if(greeting(extension,true))throw std::runtime_error("unknown version");
 extension[8]=1;extension[10]=4;if(greeting(extension,true))throw std::runtime_error("unknown capabilities");
 stock[0]=35;if(greeting(stock,false))throw std::runtime_error("unknown stock version");
}
int main(int argc,char**argv){try{greetings();if(argc!=2)return 2;std::ifstream f(argv[1]);std::string hex;f>>hex;if(!f||hex.size()%2)return 2;Bytes b;for(size_t i=0;i<hex.size();i+=2)b.push_back(std::stoul(hex.substr(i,2),nullptr,16));if(check(b)!=b)return 5;for(size_t i=0;i<b.size();++i){Bytes cut(b.begin(),b.begin()+i);try{check(cut);return 3;}catch(const std::runtime_error&){}}auto extra=b;extra.push_back(0);try{check(extra);return 4;}catch(const std::runtime_error&){} std::cout<<hex<<'\n';}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
