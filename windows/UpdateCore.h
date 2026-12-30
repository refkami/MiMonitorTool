#pragma once

#include <string>
#include <string_view>

#if __has_include("AppVersion.generated.h")
#include "AppVersion.generated.h"
#endif

#ifndef GPRO_APP_VERSION
#define GPRO_APP_VERSION "1.2.2-usb.2"
#endif

namespace GProUpdate
{
    inline constexpr char const* kGitHubOwner = "refkami";
    inline constexpr char const* kGitHubRepo = "MiMonitorTool";
    inline constexpr char const* kLatestReleaseApiPath = "/repos/refkami/MiMonitorTool/releases?per_page=30";
    inline constexpr char const* kReleasesPageUrl = "https://github.com/refkami/MiMonitorTool/releases";

    struct SemVer
    {
        int major{ 0 };
        int minor{ 0 };
        int patch{ 0 };
        std::string prerelease;
        bool valid{ false };
    };

    struct ReleaseInfo
    {
        std::string sha256;
        std::string tagName;
        std::string version;
        std::string htmlUrl;
        std::string name;
        bool prerelease{ false };
        bool draft{ false };
        bool valid{ false };
    };

    enum class Status : int
    {
        Idle = 0,
        Checking = 1,
        UpToDate = 2,
        Available = 3,
        Failed = 4,
        Downloading = 5,
    };

    ReleaseInfo Preview(std::string const& tag, std::string const& body);
    SemVer ParseSemVer(std::string_view raw);
    // Returns <0 if a < b, 0 if a == b, >0 if a > b.
    int CompareSemVer(SemVer const& a, SemVer const& b);
    bool IsNewerVersion(std::string_view current, std::string_view candidate);
    std::string NormalizeVersion(std::string_view raw);

    // Parses top-level fields of GitHub Releases API JSON response.
    ReleaseInfo ParseGitHubReleaseJson(std::string_view json);
}
