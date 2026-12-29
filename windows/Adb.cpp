#include "pch.h"

#include "Adb.h"
#include "Config.h"
#include "Util.h"

namespace
{
    std::mutex g_ioMutex;
    std::mutex g_binaryMutex;
    std::optional<std::wstring> g_cachedBinary;

    std::wstring QuoteArgument(std::wstring const& argument)
    {
        if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
            return argument;

        std::wstring quoted;
        quoted.push_back(L'"');
        for (auto it = argument.begin();; ++it)
        {
            size_t backslashes = 0;
            while (it != argument.end() && *it == L'\\') { ++it; ++backslashes; }
            if (it == argument.end()) { quoted.append(backslashes * 2, L'\\'); break; }
            if (*it == L'"')
            {
                quoted.append(backslashes * 2 + 1, L'\\');
                quoted.push_back(L'"');
            }
            else
            {
                quoted.append(backslashes, L'\\');
                quoted.push_back(*it);
            }
        }
        quoted.push_back(L'"');
        return quoted;
    }

    std::wstring BuildCommandLine(std::wstring const& executable, std::vector<std::wstring> const& arguments)
    {
        std::wstring line = QuoteArgument(executable);
        for (auto const& argument : arguments)
        {
            line.push_back(L' ');
            line += QuoteArgument(argument);
        }
        return line;
    }

    void DrainPipe(HANDLE pipe, std::string& output)
    {
        char buffer[4096];
        for (;;)
        {
            DWORD read = 0;
            if (ReadFile(pipe, buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr) == FALSE || read == 0)
                break;
            output.append(buffer, read);
        }
    }

    std::optional<std::wstring> FindAdb()
    {
        std::vector<std::wstring> candidates;
        auto exeDirectory = Util::ExeDirectory();
        candidates.push_back(Util::JoinPath(exeDirectory, L"adb.exe"));
        candidates.push_back(Util::JoinPath(Util::JoinPath(exeDirectory, L"Assets"), L"adb.exe"));

        wchar_t pathBuffer[MAX_PATH * 4]{};
        DWORD found = SearchPathW(nullptr, L"adb.exe", nullptr, static_cast<DWORD>(std::size(pathBuffer)), pathBuffer, nullptr);
        if (found > 0 && found < std::size(pathBuffer))
            candidates.emplace_back(pathBuffer, found);

        auto localAppData = Util::EnvironmentPath(L"LOCALAPPDATA");
        auto userProfile = Util::EnvironmentPath(L"USERPROFILE");
        auto programData = Util::EnvironmentPath(L"ProgramData");
        if (!localAppData.empty())
        {
            candidates.push_back(Util::JoinPath(localAppData, L"Android\\Sdk\\platform-tools\\adb.exe"));
            candidates.push_back(Util::JoinPath(localAppData, L"Microsoft\\WinGet\\Links\\adb.exe"));
        }
        if (!userProfile.empty())
        {
            auto scoop = Util::JoinPath(userProfile, L"scoop");
            auto apps = Util::JoinPath(scoop, L"apps");
            candidates.push_back(Util::JoinPath(scoop, L"shims\\adb.exe"));
            candidates.push_back(Util::JoinPath(apps, L"android-clt\\current\\platform-tools\\adb.exe"));
            candidates.push_back(Util::JoinPath(apps, L"android-platform-tools\\current\\platform-tools\\adb.exe"));
            candidates.push_back(Util::JoinPath(apps, L"adb\\current\\adb.exe"));
        }
        if (!programData.empty())
            candidates.push_back(Util::JoinPath(programData, L"chocolatey\\bin\\adb.exe"));
        candidates.emplace_back(L"C:\\platform-tools\\adb.exe");
        candidates.emplace_back(L"C:\\Android\\platform-tools\\adb.exe");

        for (auto const& candidate : candidates)
            if (Util::FileExists(candidate)) return candidate;
        return std::nullopt;
    }
}

std::optional<std::wstring> Adb::Binary()
{
    std::lock_guard<std::mutex> lock(g_binaryMutex);
    if (g_cachedBinary) return g_cachedBinary;
    auto found = FindAdb();
    if (found) g_cachedBinary = found;
    return found;
}

bool Adb::UsesBundledBinary()
{
    auto bin = Binary();
    if (!bin) return false;
    auto dir = Util::ExeDirectory();
    if (dir.empty()) return false;
    if (dir.back() != L'\\' && dir.back() != L'/') dir.push_back(L'\\');
    if (bin->size() <= dir.size()) return false;
    return _wcsnicmp(bin->c_str(), dir.c_str(), dir.size()) == 0;
}

void Adb::InvalidateBinary()
{
    std::lock_guard<std::mutex> lock(g_binaryMutex);
    g_cachedBinary.reset();
}

ProcResult Adb::Run(std::wstring const& executable, std::vector<std::wstring> const& arguments, int timeoutMs)
{
    ProcResult result;
    SECURITY_ATTRIBUTES attributes{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE stdoutRead = nullptr, stdoutWrite = nullptr;
    HANDLE stderrRead = nullptr, stderrWrite = nullptr;
    if (CreatePipe(&stdoutRead, &stdoutWrite, &attributes, 0) == FALSE) return result;
    if (CreatePipe(&stderrRead, &stderrWrite, &attributes, 0) == FALSE)
    {
        CloseHandle(stdoutRead); CloseHandle(stdoutWrite);
        return result;
    }
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = stdoutWrite;
    startup.hStdError = stderrWrite;

    PROCESS_INFORMATION process{};
    std::wstring commandLine = BuildCommandLine(executable, arguments);
    BOOL created = CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &process);

    CloseHandle(stdoutWrite);
    CloseHandle(stderrWrite);
    if (created == FALSE)
    {
        CloseHandle(stdoutRead); CloseHandle(stderrRead);
        return result;
    }

    std::string outBytes, errBytes;
    std::thread outReader([&outBytes, stdoutRead] { DrainPipe(stdoutRead, outBytes); });
    std::thread errReader([&errBytes, stderrRead] { DrainPipe(stderrRead, errBytes); });

    DWORD wait = WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeoutMs > 0 ? timeoutMs : 1));
    bool timedOut = wait == WAIT_TIMEOUT;
    if (timedOut)
    {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 1000);
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    outReader.join();
    errReader.join();
    CloseHandle(stdoutRead);
    CloseHandle(stderrRead);

    if (timedOut)
    {
        result.exitCode = -1;
        result.output.clear();
        return result;
    }
    result.exitCode = static_cast<int>(exitCode);
    result.output = Util::Trim(Config::Utf8ToWide(outBytes));
    return result;
}

std::optional<ProcResult> Adb::Exec(std::vector<std::wstring> const& arguments, int timeoutMs)
{
    if (Config::Mode() != Config::ConnectionMode::Adb) return std::nullopt;
    auto binary = Binary();
    auto address = Config::DeviceAddress();
    if (!binary || !address) return std::nullopt;

    std::vector<std::wstring> full;
    full.reserve(arguments.size() + 2);
    full.push_back(L"-s");
    full.push_back(*address);
    full.insert(full.end(), arguments.begin(), arguments.end());

    std::lock_guard<std::mutex> lock(g_ioMutex);
    if (Config::Mode() != Config::ConnectionMode::Adb) return std::nullopt;
    return Run(*binary, full, timeoutMs);
}

bool Adb::Connect()
{
    if (Config::Mode() != Config::ConnectionMode::Adb) return false;
    auto binary = Binary();
    auto address = Config::DeviceAddress();
    if (!binary || !address) return false;

    std::lock_guard<std::mutex> lock(g_ioMutex);
    if (Config::Mode() != Config::ConnectionMode::Adb) return false;
    Run(*binary, { L"connect", *address }, 3000);
    auto state = Run(*binary, { L"-s", *address, L"get-state" }, 3000);
    return state.output == L"device";
}

std::optional<std::wstring> Adb::Shell(std::wstring const& command, int timeoutMs)
{
    auto result = Exec({ L"shell", command }, timeoutMs);
    if (!result || result->exitCode != 0) return std::nullopt;
    return result->output;
}

bool Adb::Push(std::wstring const& localPath, std::wstring const& remotePath)
{
    auto result = Exec({ L"push", localPath, remotePath }, 12000);
    return result && result->exitCode == 0;
}

bool Adb::InstallApk(std::wstring const& localApkPath)
{
    auto result = Exec({ L"install", L"-r", L"-d", localApkPath }, 25000);
    return result && result->exitCode == 0;
}

std::wstring Adb::BuildTvServiceCommand(std::vector<std::vector<std::wstring>> const& commands)
{
    std::wstring encoded;
    for (size_t i = 0; i < commands.size(); ++i)
    {
        if (i > 0) encoded += L";";
        encoded += L"eval";
        for (auto const& part : commands[i])
        {
            encoded += L"\\${IFS}";
            encoded += part;
        }
    }
    std::wstring command = L"service call TvService 3 s16 \"sh -c ";
    command += encoded;
    command += L"\"";
    return command;
}

std::optional<std::wstring> Adb::TvServiceRun(std::vector<std::wstring> const& parts, int timeoutMs)
{
    return Shell(BuildTvServiceCommand({ parts }), timeoutMs);
}

std::optional<std::wstring> Adb::TvServiceRunChained(std::vector<std::vector<std::wstring>> const& commands, int timeoutMs)
{
    return Shell(BuildTvServiceCommand(commands), timeoutMs);
}

std::optional<ProcResult> Adb::ExecOn(std::wstring const& address, std::vector<std::wstring> const& arguments, int timeoutMs)
{
    if (address.empty()) return std::nullopt;
    auto binary = Binary();
    if (!binary) return std::nullopt;

    std::vector<std::wstring> full;
    full.reserve(arguments.size() + 2);
    full.push_back(L"-s");
    full.push_back(address);
    full.insert(full.end(), arguments.begin(), arguments.end());

    std::lock_guard<std::mutex> lock(g_ioMutex);
    return Run(*binary, full, timeoutMs);
}

bool Adb::ConnectTo(std::wstring const& address)
{
    if (address.empty()) return false;
    auto binary = Binary();
    if (!binary) return false;

    std::lock_guard<std::mutex> lock(g_ioMutex);
    Run(*binary, { L"connect", address }, 4000);
    auto state = Run(*binary, { L"-s", address, L"get-state" }, 4000);
    return state.output == L"device";
}

std::optional<std::wstring> Adb::ShellOn(std::wstring const& address, std::wstring const& command, int timeoutMs)
{
    auto result = ExecOn(address, { L"shell", command }, timeoutMs);
    if (!result || result->exitCode != 0) return std::nullopt;
    return result->output;
}

bool Adb::PushTo(std::wstring const& address, std::wstring const& localPath, std::wstring const& remotePath)
{
    auto result = ExecOn(address, { L"push", localPath, remotePath }, 12000);
    return result && result->exitCode == 0;
}

bool Adb::InstallApkOn(std::wstring const& address, std::wstring const& localApkPath)
{
    auto result = ExecOn(address, { L"install", L"-r", L"-d", localApkPath }, 30000);
    return result && result->exitCode == 0;
}

std::optional<std::wstring> Adb::TvServiceRunChainedOn(
    std::wstring const& address,
    std::vector<std::vector<std::wstring>> const& commands,
    int timeoutMs)
{
    return ShellOn(address, BuildTvServiceCommand(commands), timeoutMs);
}
