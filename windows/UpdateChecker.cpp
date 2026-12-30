#ifndef GPRO_TEST_UPDATER
#include "pch.h"
#else
#include <windows.h>
#include <thread>
#include <winrt/Windows.Foundation.Collections.h>
#endif
#include "UpdateChecker.h"
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Security.Cryptography.Core.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>
#include <filesystem>
#include <array>

namespace
{
    using namespace winrt;
    using namespace winrt::Windows::Security::Cryptography;
    namespace fs = std::filesystem;
    struct Internet {
        HINTERNET h;
        explicit Internet(HINTERNET value): h(value) { if (!h) throw L"无法连接 GitHub"; }
        Internet(Internet const&)=delete;
        ~Internet(){WinHttpCloseHandle(h);}
    };

    template<class Sink>
    void Get(bool api, std::wstring const& path, size_t limit, Sink sink)
    {
        Internet session(WinHttpOpen(L"GProControl-Preview",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
        WinHttpSetTimeouts(session.h,10000,12000,15000,25000);
        Internet host(WinHttpConnect(session.h,api?L"api.github.com":L"github.com",443,0));
        Internet req(WinHttpOpenRequest(host.h,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
        DWORD redirect=api?WINHTTP_OPTION_REDIRECT_POLICY_NEVER:
                           WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        if(!WinHttpSetOption(req.h,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect)) ||
           !WinHttpSendRequest(req.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0) ||
           !WinHttpReceiveResponse(req.h,nullptr)) throw L"GitHub 连接失败，请稍后重试";
        DWORD status=0,len=sizeof(status);
        if(!WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
            nullptr,&status,&len,nullptr) || status!=200){
            if(status==403 || status==429) throw L"GitHub 请求受限，请稍后再试";
            throw L"无法获取更新，请稍后重试";
        }
        std::array<uint8_t,65536> block;
        auto start=GetTickCount64();
        for(;;){
            DWORD n=0;
            if(!WinHttpReadData(req.h,block.data(),DWORD(block.size()),&n) ||
               GetTickCount64()-start>(api?45000:600000)) throw L"下载中断或超时，请重试";
            if(!n)break;
            if(n>limit)throw L"更新内容过大，已停止";
            limit-=n;
            sink(block.data(),n);
        }
    }

    GProUpdate::ReleaseInfo ParseFeed(std::string const& json)
    {
        auto list=winrt::Windows::Data::Json::JsonArray::Parse(to_hstring(json));
        GProUpdate::ReleaseInfo best;
        for(auto const& value:list){
            if(value.ValueType()!=winrt::Windows::Data::Json::JsonValueType::Object)continue;
            auto item=value.GetObject();
            if(item.GetNamedBoolean(L"draft",true)||!item.GetNamedBoolean(L"prerelease",false))continue;
            auto candidate=GProUpdate::Preview(to_string(item.GetNamedString(L"tag_name",L"")),
                                               to_string(item.GetNamedString(L"body",L"")));
            if(candidate.valid && (!best.valid || GProUpdate::IsNewerVersion(best.version,candidate.version)))
                best=std::move(candidate);
        }
        if(!best.valid)throw L"暂未找到已发布的 USB 测试版";
        return best;
    }

    GProUpdate::ReleaseInfo Latest()
    {
        std::string json;
        Get(true,to_hstring(GProUpdate::kLatestReleaseApiPath).c_str(),2097152,
            [&](uint8_t* data,DWORD n){json.append(reinterpret_cast<char*>(data),n);});
        return ParseFeed(json);
    }

    struct Staged {
        fs::path dir;
        HANDLE file=INVALID_HANDLE_VALUE;
        bool launched=false;
        ~Staged(){
            if(file!=INVALID_HANDLE_VALUE) CloseHandle(file);
            if(!launched && !dir.empty()){
                std::error_code ec;
                fs::remove(dir/L"Setup.exe",ec);
                fs::remove(dir,ec);
            }
        }
    };

    // Keep the verified file open against writers until process creation.
    template<class Download>
    void Stage(Staged& tmp, GProUpdate::ReleaseInfo const& r, Download download)
    {
        GUID id{};
        check_hresult(CoCreateGuid(&id));
        wchar_t guid[40]{};
        StringFromGUID2(id,guid,40);
        auto root=fs::temp_directory_path()/L"GProControl-Updates";
        fs::create_directories(root);
        auto dir=root/guid;
        if(!fs::create_directory(dir))throw L"无法创建更新目录";
        tmp.dir=dir;
        auto exe=dir/L"Setup.exe";
        tmp.file=CreateFileW(exe.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(tmp.file==INVALID_HANDLE_VALUE)throw L"无法保存安装包";
        download([&](uint8_t* data,DWORD n){
            DWORD written=0;
            if(!WriteFile(tmp.file,data,n,&written,nullptr)||written!=n)throw L"写入失败，请检查磁盘空间";
        });
        CloseHandle(tmp.file);
        tmp.file=CreateFileW(exe.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(tmp.file==INVALID_HANDLE_VALUE)throw L"无法读取安装包";
        auto hash=Core::HashAlgorithmProvider::OpenAlgorithm(Core::HashAlgorithmNames::Sha256()).CreateHash();
        std::array<uint8_t,65536> data;
        for(;;){
            DWORD n=0;
            if(!ReadFile(tmp.file,data.data(),DWORD(data.size()),&n,nullptr))throw L"安装包读取失败";
            if(!n)break;
            hash.Append(CryptographicBuffer::CreateFromByteArray(array_view<uint8_t const>(data.data(),data.data()+n)));
        }
        auto hex=to_string(CryptographicBuffer::EncodeToHexString(hash.GetValueAndReset()));
        if(_stricmp(hex.c_str(),r.sha256.c_str())!=0)throw L"安装包校验失败，已取消更新";
    }

    void Install(GProUpdate::ReleaseInfo const& r)
    {
        if(!r.valid || !GProUpdate::IsNewerVersion(GPRO_APP_VERSION,r.version)) throw L"版本信息已失效";
        Staged tmp;
        Stage(tmp,r,[&](auto sink){
            auto asset="/refkami/MiMonitorTool/releases/download/"+r.tagName+"/GProControl-"+r.version+"-Windows-x64-Setup.exe";
            Get(false,to_hstring(asset).c_str(),150*1024*1024,sink);
        });
        auto dir=tmp.dir;
        auto exe=dir/L"Setup.exe";
        STARTUPINFOW si{};si.cb=sizeof(si);
        PROCESS_INFORMATION pi{};
        std::wstring args=L"\""+exe.wstring()+L"\"";
        if(!CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi))
            throw L"无法运行安装程序，当前版本保持不变";
        tmp.launched=true;
        CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
    }
}

void UpdateChecker::FetchLatestReleaseAsync(std::string, std::function<void(Result)> completion)
{
    std::thread([cb=std::move(completion)]{
        Result result;
        try{winrt::init_apartment();result.release=Latest();result.ok=true;}
        catch(wchar_t const* e){result.error=e;}
        catch(...){result.error=L"更新信息无效或网络异常";}
        cb(std::move(result));
    }).detach();
}

void UpdateChecker::DownloadAsync(GProUpdate::ReleaseInfo release,std::function<void(std::wstring)> completion)
{
    std::thread([r=std::move(release),cb=std::move(completion)]{
        std::wstring error;
        try{winrt::init_apartment();Install(r);}
        catch(wchar_t const* e){error=e;}
        catch(...){error=L"下载或校验失败，请重试";}
        cb(std::move(error));
    }).detach();
}
