// Uses the production C++ framing and independent OpenSSL primitives on Linux.
#include "../windows/MicWire.h"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cassert>
#include <cstdlib>
#include <cstdio>
using namespace MicWire;

struct Client {
    int run,fd=-1,received=0;
    Key key{};
    Packet saved{};
    ~Client(){ close(fd); }
    void Random(Byte* b,int n){assert(RAND_bytes(b,n)==1);}
    void Prove(Byte* nonce,Context& aad,Byte* tag){
        auto c=EVP_CIPHER_CTX_new();
        int n;
        Byte scratch[16];
        assert(EVP_EncryptInit_ex(c,EVP_aes_128_gcm(),nullptr,key.data(),nonce)==1);
        assert(EVP_EncryptUpdate(c,nullptr,&n,aad.data(),37)==1);
        assert(EVP_EncryptFinal_ex(c,scratch,&n)==1);
        assert(EVP_CIPHER_CTX_ctrl(c,EVP_CTRL_GCM_GET_TAG,16,tag)==1);
        EVP_CIPHER_CTX_free(c);
    }
    void Open(Packet& p,Context& aad,Frame& frame){
        if (received==0) saved=p;
        if (received==1 && run==2) p[37]^=1;
        if (received==1 && run==3) p=saved;
        auto c=EVP_CIPHER_CTX_new();
        int n;
        Byte scratch[16];
        assert(EVP_DecryptInit_ex(c,EVP_aes_128_gcm(),nullptr,key.data(),p.data())==1);
        assert(EVP_DecryptUpdate(c,nullptr,&n,aad.data(),37)==1);
        assert(EVP_DecryptUpdate(c,frame.data(),&n,p.data()+12,960)==1 && n==960);
        assert(EVP_CIPHER_CTX_ctrl(c,EVP_CTRL_GCM_SET_TAG,16,p.data()+972)==1);
        int valid=EVP_DecryptFinal_ex(c,scratch,&n);
        EVP_CIPHER_CTX_free(c);
        if(valid!=1) throw 2;
    }
    void Read(Byte* p,size_t n) {
        while(n){
            int count=recv(fd,p,std::min<size_t>(n,51),0);
            if(count<=0) throw 1;
            p+=count; n-=count;
        }
    }
    void Write(Byte* p,size_t n){assert(send(fd,p,n,0)==(ssize_t)n);}
    void Push(Frame& f) {
        for(int j=0;j<960;++j) assert(f[j]==Byte(received+j));
        ++received;
    }
};

int main(int argc,char** argv){
    assert(argc==2);
    sockaddr_in addr{};
    addr.sin_family=AF_INET; addr.sin_port=htons(atoi(argv[1])); addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    for(int i=0;i<6;i++){
        Client c{i};
        c.fd=socket(AF_INET,SOCK_STREAM,0);
        assert(connect(c.fd,(sockaddr*)&addr,sizeof(addr))==0);
        if(i==0)c.key[0]=1;
        try { Stream(c,c,c); assert(false); }
        catch(int reason){ assert(reason==((i==2||i==3)?2:1)); }
        const int expected[]={0,1000,1,1,0,3};
        assert(c.received==expected[i]);
    }
    puts("PASS: wrong key, 1000 exact frames, tamper rejection, replay rejection, partial frame, reconnect");
}
