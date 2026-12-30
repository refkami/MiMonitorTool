#include "../windows/usbmic/AudioDevice.h"
#include <cstdio>
#include <cassert>
#include <deque>
#include <random>
using namespace GProUsb;
// Compare every sample against an independent FIFO, including fractional
// frame overflow, read underrun, reconnect and out-of-session writes.
int main(){
    std::mt19937 rng(20261230);
    std::deque<B> model;
    Queue q;
    bool playing=false;
    unsigned drops=0,gaps=0,resets=0;
    std::array<B,960> frame;
    std::array<B,96*16> data;
    for(unsigned i=0;i<200000;++i){
        if(i%200==0){
            q.clear();model.clear();playing=false;++resets;
            frame.fill(17);
            assert(!q.pushIf(frame,[]{return false;}));
        }
        auto burst=(i%32==0)?9u:unsigned(rng()%3);
        for(unsigned j=0;j<burst;++j){
            for(unsigned k=0;k<frame.size();++k)frame[k]=B(k+(i*13+j)*71);
            q.push(frame);
            model.insert(model.end(),frame.begin(),frame.end());
            if(model.size()>5760)++drops;
            while(model.size()>5760)model.pop_front();
        }
        const unsigned n=96*(1+rng()%16);
        q.pull(data.data(),n);
        if(model.size()>=1920)playing=true;
        for(unsigned k=0;k<n;++k){
            if(!playing || model.empty()){
                if(playing)++gaps;
                playing=false;assert(data[k]==0);
            }else{
                assert(data[k]==model.front());model.pop_front();
            }
        }
    }
    assert(drops && gaps && resets==1000);
    printf("PASS: 200000 randomized USB reads, %u overflows, %u underruns, %u resets\n",drops,gaps,resets);
}
