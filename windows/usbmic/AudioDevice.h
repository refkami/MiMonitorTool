#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace GProUsb {
using B=unsigned char;
using Bytes=std::vector<B>;
using U=std::uint32_t;
inline U get(const B* p) { return U(p[0])<<24|U(p[1])<<16|U(p[2])<<8|p[3]; }
inline void put(B* p,U n) { p[0]=B(n>>24);p[1]=B(n>>16);p[2]=B(n>>8);p[3]=B(n); }
inline unsigned le(const B* p) { return p[0]+256u*p[1]; }

// One full-speed UAC 1.0 input, 48 kHz signed little-endian mono, 96 bytes/ms.
// 1209:0001 is a development ID. Never bind a vendor-specific USB driver to it.
inline Bytes descriptor(unsigned type,unsigned id) {
    if (type==1 && !id) return {18,1,0,2,0,0,0,64,9,0x12,1,0,0,1,1,2,3,1};
    if (type==2 && !id) {
        Bytes d={
            9,2,0,0,2,1,0,0x80,25,
            9,4,0,0,0,1,1,0,0,
            9,0x24,1,0,1,30,0,1,1,
            12,0x24,2,1,1,2,0,1,0,0,0,0,
            9,0x24,3,2,1,1,0,1,0,
            9,4,1,0,0,1,2,0,0,
            9,4,1,1,1,1,2,0,0,
            7,0x24,1,2,1,1,0,
            11,0x24,2,1,1,2,16,1,0x80,0xbb,0,
            9,5,0x81,0x0d,96,0,1,0,0,
            7,0x25,1,0,0,0,0
        };
        d[2]=B(d.size());
        return d;
    }
    if (type!=3 || id>3) return {};
    if (!id) return {4,3,9,4};
    const char* name=id==1?"GProControl":id==2?"Redmi G Pro 27U Microphone":"GPRO27UMIC01";
    Bytes d={0,3};
    while (*name) { d.push_back(B(*name++)); d.push_back(0); }
    d[0]=B(d.size());return d;
}
inline Bytes imported(const std::string& bus) {
    Bytes b(320);
    put(b.data(),0x01110003);
    std::memcpy(b.data()+8,"/gpro/mic",9);
    std::memcpy(b.data()+264,bus.data(),(std::min)(size_t(31),bus.size()));
    put(b.data()+296,1);put(b.data()+300,1);put(b.data()+304,2);
    b[308]=0x12;b[309]=9;b[311]=1;b[312]=1;
    b[317]=1;b[318]=1;b[319]=2;
    return b;
}
struct Device {
    B config=0,alt=0;
    bool control(const B* s,Bytes& response) {
        unsigned value=le(s+2),index=le(s+4);
        response.clear();
        switch (unsigned(s[0])*256+s[1]) {
        case 0x8006:
            response=descriptor(value>>8,value&255);
            if(response.empty()) return false;
            break;
        case 0x8000: case 0x8100: case 0x8200: response={0,0};break;
        case 0x8008: response={config};break;
        case 0x810a: response={B(index==1?alt:0)};break;
        case 0x0005: case 0x0201: break;
        case 0x0009:
            if (value>1) return false;
            config=B(value);alt=0;break;
        case 0x010b:
            if (index>1 || value>index) return false;
            if (index==1) alt=B(value);
            break;
        case 0xa281:
            if (index!=129 || value!=256) return false;
            response={0x80,0xbb,0};break;
        case 0x2201: return index==129 && value==256 && le(s+6)==3;
        default: return false;
        }
        response.resize((std::min)(response.size(),size_t(le(s+6))));
        return true;
    }
};

class Queue {
    std::mutex lock;
    std::array<B,960*6> ring{};
    size_t head=0,used=0;
    bool playing=false;
public:
    void clear() {
        std::lock_guard<std::mutex> guard(lock);
        used=head=0;playing=false;ring.fill(0);
    }
    void push(const std::array<B,960>& frame) { pushIf(frame,[]{return true;}); }
    template<class Accept>
    bool pushIf(const std::array<B,960>& frame,Accept accept) {
        std::lock_guard<std::mutex> guard(lock);
        if(!accept())return false;
        if (used+frame.size()>ring.size()) {
            head=(head+used+frame.size())%ring.size();
            used=ring.size()-frame.size();
        }
        size_t tail=(head+used)%ring.size();
        size_t a=(std::min)(ring.size()-tail,frame.size());
        std::memcpy(ring.data()+tail,frame.data(),a);
        std::memcpy(ring.data(),frame.data()+a,frame.size()-a);
        used+=frame.size();
        return true;
    }
    void pull(B* out,size_t n) {
        std::lock_guard<std::mutex> guard(lock);
        if (used>=1920) playing=true;
        size_t count=playing?(std::min)(used,n):0;
        size_t a=(std::min)(ring.size()-head,count);
        std::memcpy(out,ring.data()+head,a);
        std::memcpy(out+a,ring.data(),count-a);
        std::memset(out+count,0,n-count);
        head=(head+count)%ring.size(); used-=count;
        if(count<n) playing=false;
    }
};
}
