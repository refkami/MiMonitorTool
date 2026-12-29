#pragma once
// Serialized by the miniport. Fixed 60 ms capacity, 20 ms pre-roll after underrun.
// Source: 48 kHz mono LE16. Destination: 48 kHz stereo signed 32-bit PCM.
struct GProQueue {
    enum : unsigned { Frame=480, Capacity=6*Frame };
    unsigned short data[Capacity]{};
    unsigned first=0, used=0, epoch=0, counter=0;
    bool playing=false;

    void clear() {
        first=used=0;
        playing=false;
        for (auto& v:data) v=0;
    }
    void run(bool on) {
        if (on == (epoch!=0)) return;
        clear();
        if (on && ++counter==0) ++counter;
        epoch=on ? counter : 0;
    }
    bool push(unsigned session,const unsigned char* pcm) {
        if (!epoch || epoch!=session) return false;
        if (used>Capacity-Frame) {
            first=(first+used-(Capacity-Frame))%Capacity;
            used=Capacity-Frame;
        }
        for (unsigned i=0;i<Frame;i++) {
            data[(first+used)%Capacity]=static_cast<unsigned short>(pcm[2*i] | (pcm[2*i+1]<<8));
            ++used;
        }
        return true;
    }
    void read(unsigned char* out,unsigned bytes) {
        if (used>=2*Frame) playing=true;
        while (bytes>=8) {
            unsigned short v=0;
            if (playing && used) {
                v=data[first];
                first=(first+1)%Capacity;
                --used;
            } else playing=false;
            out[0]=out[1]=out[4]=out[5]=0;
            out[2]=out[6]=static_cast<unsigned char>(v);
            out[3]=out[7]=static_cast<unsigned char>(v>>8);
            out+=8;
            bytes-=8;
        }
        while (bytes) { *out++=0; --bytes; }
    }
};
