// The same feed parser, temporary file and SHA-256 verification as the tray.
// Does not launch any executable.
#define NOMINMAX
#define GPRO_TEST_UPDATER
#include "../windows/UpdateChecker.cpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#pragma comment(lib,"windowsapp.lib")
#pragma comment(lib,"winhttp.lib")
#pragma comment(lib,"ole32.lib")
int main(int argc,char** argv) {
    winrt::init_apartment();
    assert(argc==3);
    std::string version=GPRO_APP_VERSION;
    std::string hash=argv[2];
    auto feed=R"([null,{"tag_name":"unrelated","draft":false,"prerelease":false},{"draft":true,"prerelease":true},{"draft":false,"prerelease":true,"tag_name":"usb-)"+version+
        R"(","body":"GPRO1 )"+version+" 32 "+hash+" "+std::string(64,'a')+"\"}]";
    auto r=ParseFeed(feed);
    assert(r.version==version && r.sha256==hash);
    for(int mode=0;mode<4;++mode){
        std::filesystem::path directory;
        bool rejected=false;
        try{
            Staged tmp;
            Stage(tmp,r,[&](auto write){
                directory=tmp.dir;
                std::ifstream input(argv[1],std::ios::binary);
                assert(input);
                std::array<uint8_t,8192> buffer{};
                while(input){
                    input.read(reinterpret_cast<char*>(buffer.data()),buffer.size());
                    auto n=input.gcount();
                    if(!n)break;
                    if(mode==1)buffer[0]^=1;
                    write(buffer.data(),DWORD(n));
                    if(mode==2)break;
                    if(mode==3)throw L"interrupted";
                }
            });
            assert(std::filesystem::exists(directory/L"Setup.exe"));
        }catch(wchar_t const*){rejected=true;}
        assert(rejected==(mode!=0));
        assert(!directory.empty() && !std::filesystem::exists(directory));
    }
    puts("PASS: native feed and installer verification, tamper, truncation, interrupt and cleanup");
}
