#include "../windows/native/Queue.h"
#include <cassert>
#include <cstdio>
#include <cstring>
int main() {
    GProQueue q{};
    unsigned char in[960]{},out[3840]{};
    assert(!q.push(0,in));
    q.run(true);
    unsigned id=q.epoch;
    assert(id);
    in[1]=128; in[2]=255; in[3]=127;
    assert(q.push(id,in));
    q.read(out,3840);
    assert(q.used==480 && out[3]==0);
    assert(q.push(id,in));
    q.read(out,3840);
    assert(out[3]==128 && out[7]==128 && out[10]==255 && out[11]==127);
    assert(!memcmp(out,out+4,4));
    q.read(out,3840);
    q.read(out,3840);
    for (auto x:out) assert(x==0);
    for (int i=1;i<=7;i++) { in[0]=(unsigned char)i; q.push(id,in); }
    assert(q.used==q.Capacity);
    q.read(out,8);
    assert(out[2]==2);
    q.run(false);
    assert(!q.used && !q.epoch && !q.push(id,in));
    for(auto v:q.data) assert(!v);
    q.run(true);
    assert(q.epoch!=id && !q.push(id,in));
    for(unsigned i=0;i<100000;i++) {
        if(i%4==0) q.push(q.epoch,in);
        out[3840-1]=97;
        q.read(out,8*(i%480));
        assert(out[3839]==97 && q.used<=q.Capacity && q.first<q.Capacity);
    }
    puts("PASS: native demand, stale sessions, PCM conversion, pre-roll, overflow, silence, 100000 reads");
}
