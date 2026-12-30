#include "UpdateCore.h"

#include <algorithm>
#include <cctype>
#include <vector>
#include <regex>

namespace GProUpdate
{
    namespace
    {
        std::string_view TrimView(std::string_view s)
        {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
            return s;
        }

        bool ParseNonNegativeInt(std::string_view s, int& out)
        {
            if (s.empty() || s.size() > 9) return false;
            int val = 0;
            for (char c : s)
            {
                if (c < '0' || c > '9') return false;
                val = val * 10 + (c - '0');
            }
            out = val;
            return true;
        }

        std::vector<std::string_view> Split(std::string_view s, char delim)
        {
            std::vector<std::string_view> parts;
            size_t pos = 0;
            while (true)
            {
                size_t next = s.find(delim, pos);
                if (next == std::string_view::npos)
                {
                    parts.push_back(s.substr(pos));
                    break;
                }
                parts.push_back(s.substr(pos, next - pos));
                pos = next + 1;
            }
            return parts;
        }

        bool IsAllDigits(std::string_view s)
        {
            if (s.empty()) return false;
            for (char c : s)
            {
                if (c < '0' || c > '9') return false;
            }
            return true;
        }

        void SkipWhitespace(std::string_view s, size_t& i)
        {
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        }

        bool ParseJsonString(std::string_view s, size_t& i, std::string& out)
        {
            if (i >= s.size() || s[i] != '"') return false;
            ++i;
            out.clear();
            while (i < s.size())
            {
                char c = s[i++];
                if (c == '"') return true;
                if (c == '\\')
                {
                    if (i >= s.size()) return false;
                    char esc = s[i++];
                    switch (esc)
                    {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                        // Skip 4 hex digits safely (not needed for version/URL fields).
                        if (i + 4 <= s.size()) i += 4;
                        break;
                    default:
                        out.push_back(esc);
                        break;
                    }
                }
                else
                {
                    out.push_back(c);
                }
            }
            return false;
        }

        bool SkipJsonValue(std::string_view s, size_t& i)
        {
            SkipWhitespace(s, i);
            if (i >= s.size()) return false;
            char c = s[i];
            if (c == '"')
            {
                std::string dummy;
                return ParseJsonString(s, i, dummy);
            }
            if (c == '{' || c == '[')
            {
                char open = c;
                char close = (c == '{') ? '}' : ']';
                int depth = 1;
                ++i;
                while (i < s.size() && depth > 0)
                {
                    char cur = s[i];
                    if (cur == '"')
                    {
                        std::string dummy;
                        if (!ParseJsonString(s, i, dummy)) return false;
                        continue;
                    }
                    if (cur == open) ++depth;
                    else if (cur == close) --depth;
                    ++i;
                }
                return depth == 0;
            }
            while (i < s.size())
            {
                char cur = s[i];
                if (cur == ',' || cur == '}' || cur == ']' || std::isspace(static_cast<unsigned char>(cur)))
                    break;
                ++i;
            }
            return true;
        }
    }

    std::string NormalizeVersion(std::string_view raw)
    {
        auto s = TrimView(raw);
        if (!s.empty() && (s.front() == 'v' || s.front() == 'V'))
            s.remove_prefix(1);
        return std::string(s);
    }

    SemVer ParseSemVer(std::string_view raw)
    {
        SemVer result{};
        auto s = TrimView(raw);
        if (!s.empty() && (s.front() == 'v' || s.front() == 'V'))
            s.remove_prefix(1);
        if (s.empty()) return result;

        // Strip build metadata (+...)
        if (auto plus = s.find('+'); plus != std::string_view::npos)
            s = s.substr(0, plus);

        std::string_view core = s;
        std::string_view pre;
        if (auto dash = s.find('-'); dash != std::string_view::npos)
        {
            core = s.substr(0, dash);
            pre = s.substr(dash + 1);
            if (pre.empty()) return result;
        }

        auto parts = Split(core, '.');
        if (parts.size() < 2 || parts.size() > 3) return result;
        if (!ParseNonNegativeInt(parts[0], result.major)) return result;
        if (!ParseNonNegativeInt(parts[1], result.minor)) return result;
        if (parts.size() == 3)
        {
            if (!ParseNonNegativeInt(parts[2], result.patch)) return result;
        }
        result.prerelease = std::string(pre);
        result.valid = true;
        return result;
    }

    int CompareSemVer(SemVer const& a, SemVer const& b)
    {
        if (a.major != b.major) return a.major < b.major ? -1 : 1;
        if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
        if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;

        bool aPre = !a.prerelease.empty();
        bool bPre = !b.prerelease.empty();
        if (!aPre && !bPre) return 0;
        if (!aPre && bPre) return 1;  // 1.2.2 > 1.2.2-beta.1
        if (aPre && !bPre) return -1; // 1.2.2-beta.1 < 1.2.2

        auto ap = Split(a.prerelease, '.');
        auto bp = Split(b.prerelease, '.');
        size_t n = std::min(ap.size(), bp.size());
        for (size_t i = 0; i < n; ++i)
        {
            if (ap[i] == bp[i]) continue;
            bool aNum = IsAllDigits(ap[i]);
            bool bNum = IsAllDigits(bp[i]);
            if (aNum && bNum)
            {
                int ai = 0, bi = 0;
                if (ParseNonNegativeInt(ap[i], ai) && ParseNonNegativeInt(bp[i], bi))
                    return ai < bi ? -1 : 1;
            }
            if (aNum != bNum) return aNum ? -1 : 1; // SemVer: numeric < non-numeric
            return ap[i] < bp[i] ? -1 : 1;
        }
        if (ap.size() != bp.size()) return ap.size() < bp.size() ? -1 : 1;
        return 0;
    }

    bool IsNewerVersion(std::string_view current, std::string_view candidate)
    {
        auto cur = ParseSemVer(current);
        auto cand = ParseSemVer(candidate);
        if (!cur.valid || !cand.valid) return false;
        return CompareSemVer(cand, cur) > 0;
    }

    ReleaseInfo ParseGitHubReleaseJson(std::string_view json)
    {
        ReleaseInfo info{};
        size_t i = 0;
        SkipWhitespace(json, i);
        if (i >= json.size() || json[i] != '{') return info;
        ++i;

        while (i < json.size())
        {
            SkipWhitespace(json, i);
            if (i >= json.size() || json[i] == '}') break;
            if (json[i] == ',') { ++i; continue; }

            std::string key;
            if (!ParseJsonString(json, i, key)) break;
            SkipWhitespace(json, i);
            if (i >= json.size() || json[i] != ':') break;
            ++i;
            SkipWhitespace(json, i);

            if (key == "tag_name" || key == "html_url" || key == "name")
            {
                if (i < json.size() && json[i] == '"')
                {
                    std::string val;
                    if (!ParseJsonString(json, i, val)) break;
                    if (key == "tag_name") info.tagName = std::move(val);
                    else if (key == "html_url") info.htmlUrl = std::move(val);
                    else if (key == "name") info.name = std::move(val);
                }
                else
                {
                    if (!SkipJsonValue(json, i)) break;
                }
            }
            else if (key == "prerelease" || key == "draft")
            {
                size_t start = i;
                if (!SkipJsonValue(json, i)) break;
                auto tok = TrimView(json.substr(start, i - start));
                bool bval = (tok == "true");
                if (key == "prerelease") info.prerelease = bval;
                else info.draft = bval;
            }
            else
            {
                if (!SkipJsonValue(json, i)) break;
            }
        }

        if (!info.tagName.empty())
        {
            info.version = NormalizeVersion(info.tagName);
            if (info.htmlUrl.empty()) info.htmlUrl = kReleasesPageUrl;
            auto parsed = ParseSemVer(info.version);
            info.valid = parsed.valid;
        }
        return info;
    }
}

GProUpdate::ReleaseInfo GProUpdate::Preview(std::string const& tag, std::string const& body)
{
    ReleaseInfo out;
    if (body.size()>256) return out;
    static std::regex const format(R"(GPRO1 ([0-9]{1,6}[.][0-9]{1,6}[.][0-9]{1,6}-usb[.][1-9][0-9]{0,7}) [1-9][0-9]{0,8} ([a-f0-9]{64}) [a-f0-9]{64})");
    std::smatch m;
    if (!std::regex_match(body,m,format) || tag!="usb-"+m[1].str()) return out;
    out.version=m[1].str();
    out.sha256=m[2].str();
    out.tagName=tag;
    out.valid=out.prerelease=true;
    out.htmlUrl=std::string(kReleasesPageUrl)+"/tag/"+tag;
    return out;
}
