#include "../windows/usbmic/AudioDevice.h"
#include <cassert>
#include <cstdio>
using namespace GProUsb;
int main() {
    auto d=descriptor(2,0);
    assert(le(d.data()+2)==d.size());
    size_t curr=0;
    while(curr<d.size()) {assert(d[curr]>=2);curr+=d[curr];}
    assert(curr==d.size());
    auto b=imported("1-1");
    assert(b.size()==320 && get(b.data()+304)==2 && b[319]==2);
    B req[]={128,6,0,2,0,0,9,0};
    Device dev;Bytes r;
    assert(dev.control(req,r) && r.size()==9);
    B set[]={1,11,1,0,1,0,0,0};
    assert(dev.control(set,r) && dev.alt==1);
    set[2]=2;assert(!dev.control(set,r));
    Queue q; std::array<B,960> f{};
    B out[96]{};
    for(int n=0;n<10000;n++) {
        f.fill(B(n+1));q.push(f);
        for(int i=0;i<10;i++){
            q.pull(out,96);
            for(auto v:out)assert(v==B(n));
        }
    }
    q.clear();
    for(int n=0;n<8;n++){f.fill(B(n+1));q.push(f);}
    q.pull(out,96);assert(out[0]==3);
    q.clear();q.pull(out,96);assert(out[0]==0);
    puts("PASS: UAC descriptors and 100000 USB packets, pre-roll, overflow and stop");
}
