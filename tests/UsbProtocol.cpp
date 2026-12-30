#define NOMINMAX
#define GPRO_USB_TEST
#include "../windows/usbmic/Bridge.h"
#include <cassert>
#include <cstdlib>
#undef assert
#define assert(expr) do { if(!(expr)) { std::fprintf(stderr,"Line %d failed: %s, WSA %d\n",__LINE__,#expr,WSAGetLastError());std::exit(1); } }while(0)
namespace GProUsb {
struct Probe {
    static void run(U frames) {
        Sock listener,peer;
        Bridge b;
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int len=sizeof(addr);
        listener.s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        assert(!bind(listener.s,reinterpret_cast<sockaddr*>(&addr),len));
        assert(!listen(listener.s,1));
        assert(!getsockname(listener.s,reinterpret_cast<sockaddr*>(&addr),&len));
        peer.s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        assert(!connect(peer.s,reinterpret_cast<sockaddr*>(&addr),len));
        b.client.s=accept(listener.s,nullptr,nullptr);
        assert(b.client.s!=INVALID_SOCKET);
        DWORD timeout=3000;
        assert(!setsockopt(peer.s,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,sizeof(timeout)));
        assert(!setsockopt(peer.s,SOL_SOCKET,SO_SNDTIMEO,(char*)&timeout,sizeof(timeout)));
        BOOL one=TRUE;
        for(auto s : {peer.s,b.client.s})assert(!setsockopt(s,IPPROTO_TCP,TCP_NODELAY,(char*)&one,sizeof(one)));
        b.bus="1-9";
        b.boundIO();
        b.worker=std::thread([&]{try{b.serve();}catch(...){b.dead=true;shutdown(b.client.s,SD_BOTH);}});
        auto exchange=[&](Bytes req,int length){
            assert(send(peer.s,(char*)req.data(),int(req.size()),0)==int(req.size()));
            Bytes r(length);
            assert(recv(peer.s,(char*)r.data(),length,MSG_WAITALL)==length);
            return r;
        };
        Bytes login(40);
        put(login.data(),0x01118003);
        memcpy(login.data()+8,b.bus.c_str(),3);
        assert(get(exchange(login,320).data())==0x01110003);
        auto alt=[&](B value){
            Bytes h(48);
            put(h.data(),1);put(h.data()+32,0xffffffff);
            h[40]=1;h[41]=11;h[42]=value;h[44]=1;
            assert(!get(exchange(h,48).data()+20));
        };
        auto started=Clock::now();
        alt(1);
        std::array<B,960> f{},expected{};
        for(U n=0;n<frames;n++){
            Bytes h(48+160);
            put(h.data(),1);put(h.data()+4,n+1);put(h.data()+12,1);put(h.data()+16,1);
            put(h.data()+24,960);put(h.data()+32,10);
            for(U i=0;i<10;i++){
                put(h.data()+48+16*i,i*96);put(h.data()+52+16*i,96);
            }
            auto r=exchange(h,48+960+160);
            assert(get(r.data())==3 && get(r.data()+4)==n+1 && !get(r.data()+20));
            assert(get(r.data()+24)==960 && get(r.data()+32)==10);
            assert(!memcmp(r.data()+48,expected.data(),960));
            for(U i=0;i<10;i++)assert(get(r.data()+48+960+16*i+8)==96);
            assert(b.requested());
            expected=f;
            for(U i=0;i<960;i++)f[i]=B((i*37+n*71)%251);
            b.Push(f);
        }
        auto previous=b.session();
        alt(0);
        assert(previous!=b.session());
        bool stale=false;
        try {b.Push(f,previous);}catch(wchar_t const*){stale=true;}
        assert(stale);
        assert(!b.requested());
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-started).count();
        printf("Stream: %lld ms for %u ms of audio\n",ms,frames*10);
        fflush(stdout);
        assert(ms>=frames*10-60 && ms<frames*10+300+frames/10);
        Bytes request(64);
        put(request.data(),1);put(request.data()+12,1);put(request.data()+16,1);
        put(request.data()+24,96);put(request.data()+32,1);put(request.data()+52,96);
        for(int i=0;i<30;i++){
            auto r=exchange(request,160);
            assert(!b.requested());
            alt(1);
            r=exchange(request,160);
            assert(b.requested());
            for(int k=48;k<144;k++)assert(r[k]==0);
            try {b.Push(f,previous);assert(false);}catch(wchar_t const*){}
            b.Push(f); b.Push(f);
            alt(0);
        }
        puts("PASS: fast close and reopen rejects stale audio across 30 sessions");
        printf("PASS: %u USB/IP isochronous packets, byte-exact PCM and release\n",frames*10);
    }
};
}
int main(int argc,char** argv){
    const unsigned frames=(argc==2 && std::string(argv[1])=="--soak")?12000:301;
    WSADATA data{};
    if(WSAStartup(MAKEWORD(2,2),&data))return 1;
    auto started=GProUsb::Clock::now();
    GProUsb::Probe::run(frames);
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(GProUsb::Clock::now()-started).count();
    printf("Including idle shutdown: %lld ms\n",ms);
    assert(ms<frames*10+1000+frames/10);
    WSACleanup();
}
