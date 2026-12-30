#include "pch.h"
#include "UpdateStaging.h"

namespace
{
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
