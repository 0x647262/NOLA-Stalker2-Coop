#pragma once
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace s2m_vault
{
void host_on_load(const std::string &hguid);
void host_on_save(const std::string &hguid);
void client_on_host_save_loaded(const std::string &hguid, int hs, int kh);
void client_push_now(const std::string &why);
bool client_upload_busy();
bool client_restore_pending();
void cloud_restore_on_boot();
void cloud_mirror_async(const std::wstring &localRel, const std::string &bytes);
void cloud_mirror_file_async(const std::wstring &localRel);

namespace cloud
{
inline bool same_ci(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    return true;
}

inline bool safe_stem(std::wstring_view s)
{
    if (s.empty() || s.size() > 96)
        return false;
    for (wchar_t c : s)
    {
        bool ok =
            (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c == L'-';
        if (!ok)
            return false;
    }
    return true;
}

inline bool local_to_mirror_name(std::wstring_view localRel, std::wstring &outSavName)
{
    outSavName.clear();
    std::wstring norm(localRel);
    for (wchar_t &c : norm)
        if (c == L'/')
            c = L'\\';
    if (same_ci(norm, L"taken.txt"))
    {
        outSavName = L"taken.sav";
        return true;
    }
    if (same_ci(norm, L"art_taken.txt"))
    {
        outSavName = L"art_taken.sav";
        return true;
    }
    if (norm.size() > 10 && same_ci(std::wstring_view(norm).substr(0, 6), L"vault\\") &&
        same_ci(std::wstring_view(norm).substr(norm.size() - 4), L".txt"))
    {
        std::wstring_view stem = std::wstring_view(norm).substr(6, norm.size() - 10);
        if (!safe_stem(stem))
            return false;
        outSavName = L"vault_";
        outSavName.append(stem);
        outSavName += L".sav";
        return true;
    }
    return false;
}

inline bool mirror_name_to_local(std::wstring_view savName, std::wstring &outLocalRel)
{
    outLocalRel.clear();
    if (same_ci(savName, L"taken.sav"))
    {
        outLocalRel = L"taken.txt";
        return true;
    }
    if (same_ci(savName, L"art_taken.sav"))
    {
        outLocalRel = L"art_taken.txt";
        return true;
    }
    if (savName.size() > 10 && same_ci(savName.substr(0, 6), L"vault_") &&
        same_ci(savName.substr(savName.size() - 4), L".sav"))
    {
        std::wstring_view stem = savName.substr(6, savName.size() - 10);
        if (!safe_stem(stem))
            return false;
        outLocalRel = L"vault\\";
        outLocalRel.append(stem);
        outLocalRel += L".txt";
        return true;
    }
    return false;
}

inline bool read_all_bytes(const std::filesystem::path &src, std::string &out)
{
    out.clear();
    std::ifstream in(src, std::ios::binary);
    if (!in)
        return false;
    char buf[65536];
    while (in)
    {
        in.read(buf, sizeof buf);
        std::streamsize got = in.gcount();
        if (got > 0)
            out.append(buf, static_cast<size_t>(got));
    }
    return !in.bad();
}

inline bool atomic_write_bytes(const std::filesystem::path &dst, const std::string &bytes)
{
    std::error_code ec;
    if (!dst.parent_path().empty())
    {
        std::filesystem::create_directories(dst.parent_path(), ec);
        if (ec)
            return false;
    }
    std::filesystem::path tmp = dst;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        if (!bytes.empty())
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out.good())
        {
            out.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, dst, ec);
    if (ec)
    {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

inline bool mirror_bytes(const std::filesystem::path &mirrorDir, std::wstring_view localRel, const std::string &bytes)
{
    std::wstring savName;
    if (mirrorDir.empty() || !local_to_mirror_name(localRel, savName))
        return false;
    return atomic_write_bytes(mirrorDir / savName, bytes);
}

inline bool mirror_file(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir,
                        std::wstring_view localRel)
{
    std::wstring savName;
    if (bridgeDir.empty() || mirrorDir.empty() || !local_to_mirror_name(localRel, savName))
        return false;
    std::filesystem::path src = bridgeDir / std::wstring(localRel);
    std::string bytes;
    if (!read_all_bytes(src, bytes))
        return false;
    std::error_code mtEc;
    auto mt = std::filesystem::last_write_time(src, mtEc);
    bool haveMt = !mtEc;
    std::filesystem::path dst = mirrorDir / savName;
    if (!atomic_write_bytes(dst, bytes))
        return false;
    if (haveMt)
    {
        std::error_code setEc;
        std::filesystem::last_write_time(dst, mt, setEc);
    }
    return true;
}

inline std::string ascii_rel(const std::wstring &w)
{
    std::string out;
    out.reserve(w.size());
    for (wchar_t c : w)
        out.push_back(c == L'\\' ? '/' : ((c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '?'));
    return out;
}

struct RestoreReport
{
    int restored = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> restoredFiles;
};

inline RestoreReport restore_from_mirror(const std::filesystem::path &bridgeDir, const std::filesystem::path &mirrorDir)
{
    namespace fs = std::filesystem;
    RestoreReport rep;
    std::error_code ec;
    if (bridgeDir.empty() || mirrorDir.empty() || !fs::is_directory(mirrorDir, ec))
        return rep;
    for (auto it = fs::directory_iterator(mirrorDir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        std::error_code fec;
        if (!it->is_regular_file(fec))
            continue;
        std::wstring localRel;
        if (!mirror_name_to_local(it->path().filename().wstring(), localRel))
            continue;
        fs::path src = it->path();
        fs::path dst = bridgeDir / localRel;
        std::error_code srcMtEc;
        auto srcMt = fs::last_write_time(src, srcMtEc);
        bool haveSrcMt = !srcMtEc;
        std::error_code dstEc;
        bool dstExists = fs::is_regular_file(dst, dstEc);
        if (dstExists)
        {
            std::error_code dstMtEc;
            auto dstMt = fs::last_write_time(dst, dstMtEc);
            if (!haveSrcMt || dstMtEc || !(srcMt > dstMt))
            {
                ++rep.skipped;
                continue;
            }
        }
        std::string bytes;
        if (!read_all_bytes(src, bytes) || !atomic_write_bytes(dst, bytes))
        {
            ++rep.failed;
            continue;
        }
        if (haveSrcMt)
        {
            std::error_code setEc;
            fs::last_write_time(dst, srcMt, setEc);
        }
        ++rep.restored;
        rep.restoredFiles.push_back(ascii_rel(localRel));
    }
    return rep;
}
} // namespace cloud
} // namespace s2m_vault
