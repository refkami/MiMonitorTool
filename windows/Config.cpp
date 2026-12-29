#include "pch.h"

#include <wincrypt.h>
#include <vector>
#pragma comment(lib, "Crypt32.lib")
#include "Config.h"
#include "Util.h"

namespace
{
    constexpr wchar_t kRegistryPath[] = L"Software\\GProControl";

    std::optional<std::wstring> ReadString(wchar_t const* name)
    {
        wchar_t buffer[1024]{};
        DWORD size = sizeof(buffer);
        if (RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
            return std::nullopt;
        std::wstring value(buffer, size / sizeof(wchar_t));
        while (!value.empty() && value.back() == L'\0') value.pop_back();
        if (value.empty()) return std::nullopt;
        return value;
    }

    bool WriteString(wchar_t const* name, std::optional<std::wstring> const& value)
    {
        if (value)
            return RegSetKeyValueW(HKEY_CURRENT_USER, kRegistryPath, name, REG_SZ, value->c_str(),
                static_cast<DWORD>((value->size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        auto status = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRegistryPath, name);
        return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
    }

    std::optional<DWORD> ReadDword(wchar_t const* name)
    {
        DWORD value = 0;
        DWORD size = sizeof(value);
        auto status = RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
        if (status != ERROR_SUCCESS) return std::nullopt;
        return value;
    }

    bool WriteDword(wchar_t const* name, DWORD value)
    {
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegistryPath, 0, nullptr, 0,
            KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
        auto status = RegSetValueExW(key, name, 0, REG_DWORD,
            reinterpret_cast<BYTE const*>(&value), sizeof(value));
        RegCloseKey(key);
        return status == ERROR_SUCCESS;
    }
}

std::string Config::WideToUtf8(std::wstring_view wide)
{
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring Config::Utf8ToWide(std::string_view utf8)
{
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

std::wstring Config::AppDataDirectory()
{
    wchar_t* folder = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder)) && folder)
    {
        base = folder;
        CoTaskMemFree(folder);
    }
    else
    {
        base = Util::EnvironmentPath(L"LOCALAPPDATA");
        if (base.empty()) base = Util::ExeDirectory();
    }
    std::wstring dir = Util::JoinPath(base, L"GProControl");
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::string Config::PresetsFilePathUtf8()
{
    return WideToUtf8(Util::JoinPath(AppDataDirectory(), L"presets.json"));
}

std::optional<std::wstring> Config::DeviceAddress() { return ReadString(L"DeviceAddress"); }
bool Config::SetDeviceAddress(std::optional<std::wstring> const& address) { return WriteString(L"DeviceAddress", address); }

std::optional<std::wstring> Config::LanAddress()
{
    if (auto addr = ReadString(L"LanAddress")) return addr;
    // Fallback to IP part of DeviceAddress if previously configured
    if (auto adb = DeviceAddress())
    {
        auto colon = adb->find(L':');
        std::wstring host = colon == std::wstring::npos ? *adb : adb->substr(0, colon);
        if (!host.empty()) return host + L":27892";
    }
    return std::nullopt;
}
bool Config::SetLanAddress(std::optional<std::wstring> const& address) { return WriteString(L"LanAddress", address); }

std::optional<std::wstring> Config::NormalizeLan(std::wstring const& raw)
{
    auto norm = Normalize(raw);
    if (!norm) return std::nullopt;
    // Normalize() defaults port to 5555 when no port was supplied; replace with 27892 if raw had no ':'
    if (raw.find(L':') == std::wstring::npos)
    {
        auto colon = norm->rfind(L':');
        if (colon != std::wstring::npos)
            return norm->substr(0, colon) + L":27892";
    }
    return norm;
}

Config::ConnectionMode Config::Mode()
{
    auto mode = ReadString(L"ConnectionMode");
    if (mode == L"lan") return ConnectionMode::Lan;
    if (mode == L"bluetooth") return ConnectionMode::Bluetooth;
    if (mode == L"adb") return ConnectionMode::Adb;
    return DeviceAddress() ? ConnectionMode::Adb : ConnectionMode::Lan;
}

bool Config::HasSavedMode()
{
    auto mode = ReadString(L"ConnectionMode");
    return mode == L"lan" || mode == L"bluetooth" || mode == L"adb";
}

bool Config::SetMode(ConnectionMode mode)
{
    wchar_t const* value = L"lan";
    if (mode == ConnectionMode::Bluetooth) value = L"bluetooth";
    else if (mode == ConnectionMode::Adb) value = L"adb";
    return WriteString(L"ConnectionMode", value);
}

std::wstring Config::BleToken()
{
    DWORD size = 0;
    auto status = RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, L"ProtectedToken", RRF_RT_REG_BINARY,
                               nullptr, nullptr, &size);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
    {
        auto old = ReadString(L"BleToken");
        if (!old || *old == L"GProControlBLE") return {};
        return SetBleToken(*old) ? *old : std::wstring{};
    }
    if (status != ERROR_SUCCESS || !size || size > 8192) return {};
    std::vector<BYTE> bytes(size);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, L"ProtectedToken", RRF_RT_REG_BINARY,
                     nullptr, bytes.data(), &size) != ERROR_SUCCESS) return {};
    DATA_BLOB input{size, bytes.data()}, output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};
    std::wstring value(reinterpret_cast<wchar_t*>(output.pbData), output.cbData / sizeof(wchar_t));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return value;
}

bool Config::SetBleToken(std::wstring const& token)
{
    if (token.empty() || token == L"GProControlBLE" || token.size() > 113) return false;
    DATA_BLOB input{static_cast<DWORD>(token.size() * sizeof(wchar_t)),
                    reinterpret_cast<BYTE*>(const_cast<wchar_t*>(token.data()))}, output{};
    if (!CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return false;
    auto status = RegSetKeyValueW(HKEY_CURRENT_USER, kRegistryPath, L"ProtectedToken", REG_BINARY,
                                  output.pbData, output.cbData);
    LocalFree(output.pbData);
    return status == ERROR_SUCCESS && WriteString(L"BleToken", std::nullopt);
}

std::optional<Config::BlePeer> Config::RememberedBlePeer()
{
    uint64_t value{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, L"BlePeer", RRF_RT_REG_QWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return std::nullopt;
    constexpr uint64_t addressMask = (uint64_t{ 1 } << 48) - 1;
    if ((value >> 48) > 2 || !(value & addressMask)) return std::nullopt;
    return BlePeer{ value & addressMask, static_cast<int>(value >> 48) };
}

void Config::RememberBlePeer(BlePeer peer)
{
    auto current = RememberedBlePeer();
    if (current && current->address == peer.address && current->type == peer.type) return;
    uint64_t value = peer.address | (static_cast<uint64_t>(peer.type) << 48);
    RegSetKeyValueW(HKEY_CURRENT_USER, kRegistryPath, L"BlePeer", REG_QWORD, &value, sizeof(value));
}

std::optional<bool> Config::CaptureVolumeKeys()
{
    DWORD value = 0, size = sizeof(value);
    auto status = RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, L"CaptureVolumeKeys",
        RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return false;
    if (status != ERROR_SUCCESS) return std::nullopt;
    return value != 0;
}

bool Config::SetCaptureVolumeKeys(bool enabled) { return WriteDword(L"CaptureVolumeKeys", enabled ? 1 : 0); }

int Config::VolumeKeyCaptureMode()
{
    DWORD value = 0, size = sizeof(value);
    auto status = RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, L"CaptureVolumeKeys",
        RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (status != ERROR_SUCCESS) return 0;
    return (value <= 2) ? static_cast<int>(value) : 1;
}

bool Config::SetVolumeKeyCaptureMode(int mode)
{
    int clamped = (mode >= 0 && mode <= 2) ? mode : 0;
    return WriteDword(L"CaptureVolumeKeys", static_cast<DWORD>(clamped));
}

bool Config::HdrAutoFollowPreset() { return ReadDword(L"HdrAutoFollowPreset").value_or(1) != 0; }
bool Config::SetHdrAutoFollowPreset(bool enabled) { return WriteDword(L"HdrAutoFollowPreset", enabled ? 1 : 0); }

std::wstring Config::HdrTargetDisplayId() { return ReadString(L"HdrTargetDisplayId").value_or(L""); }
bool Config::SetHdrTargetDisplayId(std::wstring const& deviceId)
{
    if (deviceId.empty()) return WriteString(L"HdrTargetDisplayId", std::nullopt);
    return WriteString(L"HdrTargetDisplayId", deviceId);
}

std::string Config::MonitorModelOverride()
{
    auto raw = ReadString(L"MonitorModelOverride");
    if (!raw || raw->empty()) return "auto";
    return WideToUtf8(*raw);
}

bool Config::SetMonitorModelOverride(std::string const& modelKey)
{
    if (modelKey.empty() || modelKey == "auto")
        return WriteString(L"MonitorModelOverride", std::nullopt);
    return WriteString(L"MonitorModelOverride", Utf8ToWide(modelKey));
}

bool Config::AutoCheckUpdates() { return ReadDword(L"AutoCheckUpdates").value_or(1) != 0; }
bool Config::SetAutoCheckUpdates(bool enabled) { return WriteDword(L"AutoCheckUpdates", enabled ? 1 : 0); }

std::string Config::IgnoredUpdateVersion()
{
    auto raw = ReadString(L"IgnoredUpdateVersion");
    if (!raw || raw->empty()) return {};
    return WideToUtf8(*raw);
}

bool Config::SetIgnoredUpdateVersion(std::string const& version)
{
    if (version.empty()) return WriteString(L"IgnoredUpdateVersion", std::nullopt);
    return WriteString(L"IgnoredUpdateVersion", Utf8ToWide(version));
}

std::optional<std::wstring> Config::Normalize(std::wstring const& raw)
{
    auto address = Util::Trim(raw);
    auto colon = address.find(L':');
    auto host = address.substr(0, colon);
    auto portText = colon == std::wstring::npos ? L"5555" : address.substr(colon + 1);
    auto digits = [](std::wstring const& text) {
        return !text.empty() && text.find_first_not_of(L"0123456789") == std::wstring::npos;
    };
    if (!digits(portText) || portText.size() > 5) return std::nullopt;
    auto port = Util::ParseInt(portText);
    if (!port || *port < 1 || *port > 65535) return std::nullopt;

    size_t begin = 0;
    std::wstring normalized;
    for (int octet = 0; octet < 4; ++octet)
    {
        auto end = host.find(L'.', begin);
        if ((octet < 3) != (end != std::wstring::npos)) return std::nullopt;
        auto part = host.substr(begin, end == std::wstring::npos ? end : end - begin);
        if (!digits(part) || part.size() > 3) return std::nullopt;
        auto value = Util::ParseInt(part);
        if (!value || *value > 255) return std::nullopt;
        if (octet != 0) normalized += L'.';
        normalized += std::to_wstring(*value);
        begin = end + 1;
    }
    return normalized + L":" + std::to_wstring(*port);
}
