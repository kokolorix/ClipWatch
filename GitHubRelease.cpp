/**
 * @file GitHubRelease.cpp
 * @brief Version comparison and the answer of GitHub's releases/latest.
 */

#include "pch.h"
#include "GitHubRelease.h"
#include "Json.h"

namespace
{
    [[nodiscard]] char LowerAscii(char c) noexcept
    {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }

    [[nodiscard]] std::string Lowered(std::string_view text)
    {
        std::string out(text);
        for (char& c : out)
        {
            c = LowerAscii(c);
        }
        return out;
    }

    [[nodiscard]] bool EndsWithNoCase(std::string_view text, std::string_view suffix)
    {
        return text.size() >= suffix.size() && Lowered(text.substr(text.size() - suffix.size())) == Lowered(suffix);
    }

    [[nodiscard]] bool IsDigit(char c) noexcept
    {
        return c >= '0' && c <= '9';
    }

    /// @brief One field of a version at @p i: its number, then past the dot; anything else ends the version.
    [[nodiscard]] unsigned long long NextField(std::string_view text, std::size_t& i) noexcept
    {
        if (i >= text.size() || !IsDigit(text[i]))
        {
            i = text.size();
            return 0;
        }
        unsigned long long value = 0;
        while (i < text.size() && IsDigit(text[i]))
        {
            value = value * 10 + static_cast<unsigned>(text[i++] - '0');
        }
        if (i < text.size() && text[i] == '.')
        {
            ++i;
        }
        else
        {
            i = text.size();
        }
        return value;
    }
}

int GitHubRelease::CompareVersions(std::string_view a, std::string_view b) noexcept
{
    std::size_t ia = 0;
    std::size_t ib = 0;
    while (ia < a.size() || ib < b.size())
    {
        const unsigned long long va = NextField(a, ia);
        const unsigned long long vb = NextField(b, ib);
        if (va != vb)
        {
            return va < vb ? -1 : 1;
        }
    }
    return 0;
}

std::string GitHubRelease::VersionFromTag(std::string_view tag)
{
    std::size_t start = 0;
    while (start < tag.size() && !IsDigit(tag[start]))
    {
        ++start;
    }
    if (start == tag.size())
    {
        return {};
    }
    std::size_t end = start;
    while (end < tag.size() && (IsDigit(tag[end]) || tag[end] == '.'))
    {
        ++end;
    }
    std::string version(tag.substr(start, end - start));
    while (!version.empty() && version.back() == '.')
    {
        version.pop_back();
    }
    return version;
}

bool GitHubRelease::ParseLatestRelease(std::string_view json, std::string_view platform, Release& release,
                                       std::string& error)
{
    const Json::ParseResult parsed = Json::Parse(json);
    if (!parsed || !parsed.value.IsObject())
    {
        error = "GitHub's answer is no valid JSON" + (parsed.message.empty() ? std::string() : ": " + parsed.message);
        return false;
    }
    const Json::Value& root = parsed.value;
    release = Release{};
    release.tag = root.GetString("tag_name", "");
    release.page = root.GetString("html_url", "");
    release.published = root.GetString("published_at", "").substr(0, 10);
    release.version = VersionFromTag(release.tag);
    if (release.version.empty())
    {
        release.version = VersionFromTag(root.GetString("name", ""));
    }
    if (release.version.empty())
    {
        error = "The latest release (" + release.tag + ") has no version in its tag.";
        return false;
    }

    // ClipWatch.Version.1.0.0.240.x64.zip; failing that, any ZIP that names the platform.
    const Json::Value* assets = root.Find("assets");
    const Json::Value* chosen = nullptr;
    if (assets != nullptr && assets->IsArray())
    {
        const std::string suffix = "." + std::string(platform) + ".zip";
        for (std::size_t i = 0; i < assets->Size() && chosen == nullptr; ++i)
        {
            const Json::Value* asset = assets->At(i);
            if (asset != nullptr && EndsWithNoCase(asset->GetString("name", ""), suffix))
            {
                chosen = asset;
            }
        }
        const std::string lowerPlatform = Lowered(platform);
        for (std::size_t i = 0; i < assets->Size() && chosen == nullptr; ++i)
        {
            const Json::Value* asset = assets->At(i);
            if (asset == nullptr)
            {
                continue;
            }
            const std::string name = asset->GetString("name", "");
            if (EndsWithNoCase(name, ".zip") && Lowered(name).find(lowerPlatform) != std::string::npos)
            {
                chosen = asset;
            }
        }
    }
    if (chosen != nullptr)
    {
        release.assetName = chosen->GetString("name", "");
        release.assetUrl = chosen->GetString("browser_download_url", "");
        const double size = chosen->GetNumber("size", 0);
        release.assetSize = size > 0 ? static_cast<std::uint64_t>(size) : 0;
        const std::string digest = chosen->GetString("digest", "");
        if (digest.size() > 7 && Lowered(digest.substr(0, 7)) == "sha256:")
        {
            release.assetSha256 = Lowered(digest.substr(7));
        }
    }
    return true;
}
