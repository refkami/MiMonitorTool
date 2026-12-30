#pragma once

#include <functional>
#include <string>

#include "UpdateCore.h"

namespace UpdateChecker
{
    struct Result
    {
        bool ok{ false };
        GProUpdate::ReleaseInfo release{};
        std::wstring error;
    };

    void DownloadAsync(GProUpdate::ReleaseInfo release, std::function<void(std::wstring)> completion);
    void FetchLatestReleaseAsync(std::string currentVersion, std::function<void(Result)> completion);
}
