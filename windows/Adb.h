#pragma once

#include <optional>
#include <string>
#include <vector>

struct ProcResult
{
    int exitCode{ -1 };
    std::wstring output;
};

namespace Adb
{
    std::optional<std::wstring> Binary();
    bool UsesBundledBinary();
    void InvalidateBinary();
    ProcResult Run(std::wstring const& executable, std::vector<std::wstring> const& arguments, int timeoutMs = 5000);
    std::optional<ProcResult> Exec(std::vector<std::wstring> const& arguments, int timeoutMs = 5000);
    bool Connect();
    std::optional<std::wstring> Shell(std::wstring const& command, int timeoutMs = 5000);
    bool Push(std::wstring const& localPath, std::wstring const& remotePath);
    bool InstallApk(std::wstring const& localApkPath);
    std::wstring BuildTvServiceCommand(std::vector<std::vector<std::wstring>> const& commands);
    std::optional<std::wstring> TvServiceRun(std::vector<std::wstring> const& parts, int timeoutMs = 5000);
    std::optional<std::wstring> TvServiceRunChained(std::vector<std::vector<std::wstring>> const& commands, int timeoutMs = 5000);

    // Explicit-address ADB helpers that work regardless of current Config::Mode() (e.g. one-click companion APK install)
    std::optional<ProcResult> ExecOn(std::wstring const& address, std::vector<std::wstring> const& arguments, int timeoutMs = 5000);
    bool ConnectTo(std::wstring const& address);
    std::optional<std::wstring> ShellOn(std::wstring const& address, std::wstring const& command, int timeoutMs = 5000);
    bool PushTo(std::wstring const& address, std::wstring const& localPath, std::wstring const& remotePath);
    bool InstallApkOn(std::wstring const& address, std::wstring const& localApkPath);
    std::optional<std::wstring> TvServiceRunChainedOn(
        std::wstring const& address,
        std::vector<std::vector<std::wstring>> const& commands,
        int timeoutMs = 5000);
}
