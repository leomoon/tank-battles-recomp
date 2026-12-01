#include <curl/curl.h>
#include <curl/websockets.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
int main(){auto *c=curl_easy_init();if(!c)return 1;unsigned char alpn[]={12,'r','p','c','n','-','r','e','l','a','y','/','1'};auto *ctx=SSL_CTX_new(TLS_client_method());if(!ctx)return 2;int result=SSL_CTX_set_alpn_protos(ctx,alpn,sizeof(alpn));if(!EVP_chacha20_poly1305())return 3;auto send=&curl_ws_send;auto recv=&curl_ws_recv;curl_easy_cleanup(c);SSL_CTX_free(ctx);return result||!send||!recv;}
