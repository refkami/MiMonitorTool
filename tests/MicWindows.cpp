// This executable uses the production Winsock/CNG receiver with a synthetic sink.
// It never opens a physical audio device or writes a user credential.
#include "../windows/Microphone.cpp"
#include "../windows/native/Queue.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
std::optional<std::wstring> Config::LanAddress() { return {}; }

struct CheckedSink {
    int count=0;
    GProQueue q{};
    CheckedSink() { q.run(true); }
    void Push(Frame const& f) {
        for (int j=0;j<960;++j) assert(f[j]==Byte(count+j));
        assert(q.push(q.epoch,f.data()));
        if (count) {
            // A frame behind after the two-frame pre-roll.
            Byte stereo[3840];
            q.read(stereo,sizeof(stereo));
            for (int i=0;i<480;i++) {
                auto p=stereo+8*i;
                assert(!p[0] && !p[1] && !memcmp(p,p+4,4));
                assert(p[2]==Byte(count-1+2*i) && p[3]==Byte(count+2*i));
            }
        }
        ++count;
    }
};

struct Adaptor {
    Connection& tcp;
    int run;
    int packet=0;
    Packet first{};
    void Write(Byte* p,size_t n) { tcp.Write(p,n); }
    void Read(Byte* p,size_t n) {
        tcp.Read(p,n);
        if(n!=first.size()) return;
        if(packet==0) std::copy_n(p,n,first.data());
        if(packet==1 && run==2) p[37]^=1;
        if(packet==1 && run==3) std::copy_n(first.data(),n,p);
        ++packet;
    }
};

int main(int argc,char** argv) {
    assert(argc==2);
    auto name = L"Local\\MicTest." + std::to_wstring(GetCurrentProcessId());
    SettingsWake sender(name.c_str()), receiver(name.c_str());
    assert(sender.event && receiver.event);
    sender.Signal();
    assert(receiver.Changed() && !receiver.Changed());
    std::thread trigger([&]{ Sleep(50); sender.Signal(); });
    assert(WaitForSingleObject(receiver.event,2000)==WAIT_OBJECT_0);
    trigger.join();
    WSADATA ws{};
    assert(WSAStartup(MAKEWORD(2,2),&ws)==0);
    assert(PrivateHost(L"192.168.1.2") && PrivateHost(L"172.31.0.1") && PrivateHost(L"10.1.2.3"));
    assert(!PrivateHost(L"172.32.0.1") && !PrivateHost(L"127.0.0.1") && !PrivateHost(L"example.org"));
    Secret parsed;
    assert(!ParseCode(L"bad",parsed));
    assert(ParseCode(L"00aa 1234 5678 9000 0000 0000 0000 00FF",parsed));
    assert(parsed.bytes[1]==0xaa && parsed.bytes[15]==0xff);
    assert(SignalMeter::Db(0)==-96 && SignalMeter::Db(32768)==0);
    std::atomic<bool> stopped{false};
    for(int run=0;run<6;++run) {
        Secret secret;
        if(run==0) secret.bytes[0]=1;
        Aes aes;
        aes.Init(secret.bytes);
        Connection tcp{INVALID_SOCKET,Generation(),stopped};
        tcp.Connect(L"127.0.0.1",static_cast<unsigned short>(std::atoi(argv[1])));
        Adaptor adapter{tcp,run};
        CheckedSink sink;
        bool rejected=false;
        try { MicWire::Stream(adapter,aes,sink); assert(false); }
        catch(wchar_t const* e) { rejected=std::wstring(e).find(L"声音数据验证失败")!=std::wstring::npos; }
        assert(rejected==(run==2 || run==3));
        const int expected[]={0,1000,1,1,0,3};
        assert(sink.count==expected[run]);
    }
    WSACleanup();
    puts("PASS: Windows CNG and Java, 1000 PCM frames, rejection, partial frame, reconnect");
}
