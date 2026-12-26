#pragma once
#include <string>
#include <filesystem>
#include <cstdio>
#include <vector>
#include <cstdint>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace PathUtils {

#ifdef _WIN32
// UTF-8 -> UTF-16；若输入意外来自本地 ANSI 代码页（例如旧调用方传入的 argv/path::string），自动回退 CP_ACP。
inline std::wstring ToWidePath(const std::string& path) {
    if (path.empty()) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (wlen <= 0) {
        cp = CP_ACP;
        flags = 0;
        wlen = MultiByteToWideChar(cp, flags, path.c_str(), -1, nullptr, 0);
    }
    if (wlen <= 0) return {};
    std::wstring wpath(static_cast<size_t>(wlen), L'\0');
    if (MultiByteToWideChar(cp, flags, path.c_str(), -1, &wpath[0], wlen) <= 0) return {};
    if (!wpath.empty() && wpath.back() == L'\0') wpath.pop_back();
    return wpath;
}

inline std::string FromWidePath(const std::wstring& wpath) {
    if (wpath.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wpath.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wpath.c_str(), -1, &out[0], len, nullptr, nullptr) <= 0) return {};
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}
#endif

inline std::filesystem::path ToFsPath(const std::string& path) {
#ifdef _WIN32
    return std::filesystem::path(ToWidePath(path));
#else
    return std::filesystem::path(path);
#endif
}

inline std::string FromFsPath(const std::filesystem::path& p) {
#ifdef _WIN32
    return FromWidePath(p.wstring());
#else
    return p.string();
#endif
}

// 原子写入二进制文件（写 .tmp 再替换目标文件），Windows 下全链宽字符支持中文与空格路径。
inline bool WriteFileBytesAtomic(const std::string& path, const void* data, size_t size) {
    if (path.empty()) return false;
    const std::filesystem::path dest = ToFsPath(path);
    if (dest.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(dest.parent_path(), ec);
    }
    std::filesystem::path temp = dest;
    temp += ".tmp";
#ifdef _WIN32
    std::FILE* f = _wfopen(temp.c_str(), L"wb");
#else
    std::FILE* f = std::fopen(temp.c_str(), "wb");
#endif
    if (!f) return false;
    const bool written = (size == 0) || (std::fwrite(data, 1, size, f) == size);
    const bool flushed = (std::fflush(f) == 0);
    const bool closed = (std::fclose(f) == 0);
    if (!written || !flushed || !closed) {
        std::error_code ec;
        std::filesystem::remove(temp, ec);
        return false;
    }
#ifdef _WIN32
    if (!MoveFileExW(temp.c_str(), dest.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code ec;
        std::filesystem::remove(temp, ec);
        return false;
    }
#else
    std::error_code ec;
    std::filesystem::rename(temp, dest, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return false;
    }
#endif
    return true;
}

// 二进制读入整个文件，返回是否成功。
// Windows 下用 UTF-8 → UTF-16 + _wfopen，因此安装路径含中文/空格也能打开
// （第三方库自带的 fopen(path) 在非 ASCII 路径下会失败，如 cgltf_parse_file）。
inline bool ReadFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
#ifdef _WIN32
    const std::wstring wpath = ToWidePath(path);
    if (wpath.empty()) return false;
    std::FILE* f = _wfopen(wpath.c_str(), L"rb");
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;

    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); return false; }
    const long size = std::ftell(f);
    constexpr long kMaxReadBytes = 256L * 1024L * 1024L;
    if (size < 0 || size > kMaxReadBytes) { std::fclose(f); return false; }
    if (std::fseek(f, 0, SEEK_SET) != 0) { std::fclose(f); return false; }

    out.resize(static_cast<size_t>(size));
    const size_t got = out.empty() ? 0 : std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (got != out.size()) { out.clear(); return false; }
    return true;
}

// 读文本文件（UTF-8 原样返回，含 BOM；调用方按需处理）
inline bool ReadFileText(const std::string& path, std::string& out) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes)) return false;
    out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

// 文件是否存在（Windows 下同样支持非 ASCII 路径）
inline bool FileExists(const std::string& path) {
#ifdef _WIN32
    const std::wstring wpath = ToWidePath(path);
    if (wpath.empty()) return false;
    std::FILE* f = _wfopen(wpath.c_str(), L"rb");
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    std::fclose(f);
    return true;
}

// 进程级基准目录：构建产物 / 打包场景下 = 可执行文件所在目录。
// 由 main() 在启动时依据可执行文件路径设置；未设置时保持为空，
// 两个解析函数会自动退回到当前工作目录与源码根回退。
inline std::string& MutableBaseDir() {
    static std::string baseDir;
    return baseDir;
}

inline void SetBaseDir(const std::string& dir) {
    MutableBaseDir() = dir;
}

inline const std::string& BaseDir() {
    return MutableBaseDir();
}

// 从当前进程可执行文件路径初始化基准目录（Windows 优先使用 Unicode API GetModuleFileNameW）。
inline void InitBaseDirFromExecutable(const char* argv0 = nullptr) {
#ifdef _WIN32
    std::wstring buf(512, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
        if (n == 0) break;
        if (n < buf.size() - 1) {
            buf.resize(n);
            const std::filesystem::path exeDir = std::filesystem::path(buf).parent_path();
            if (!exeDir.empty()) {
                SetBaseDir(FromFsPath(exeDir));
                return;
            }
            break;
        }
        if (buf.size() >= 32768) break;
        buf.resize(buf.size() * 2, L'\0');
    }
#endif
    if (argv0 && argv0[0] != '\0') {
        std::error_code ec;
        const std::filesystem::path exeDir =
            std::filesystem::absolute(ToFsPath(argv0), ec).parent_path();
        if (!ec && !exeDir.empty()) {
            SetBaseDir(FromFsPath(exeDir));
        }
    }
}

// 源码根目录：本文件位于 <repo>/PixelEngine/Core/PathUtils.hpp，
// 向上三级即仓库根。仓库内的只读资源（assets/）相对仓库根定位。
inline std::string SourceRoot() {
    return FromFsPath(ToFsPath(__FILE__).parent_path().parent_path().parent_path());
}

// 解析"项目相对路径"（相对于仓库根，例如 "assets/maps/map1.txt"），用于【读取】。
// 依次探测：基准目录（exe 所在目录）→ 当前工作目录 → 源码根。
// 若都不存在，优先返回基准目录下的路径。
inline std::string ResolveAppPath(const std::string& rel) {
    const std::filesystem::path relative = ToFsPath(rel);
    const std::string& base = MutableBaseDir();

    if (!base.empty()) {
        std::error_code ec;
        const std::filesystem::path p = ToFsPath(base) / relative;
        if (std::filesystem::exists(p, ec) && !ec) {
            return FromFsPath(p);
        }
    }

    {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        if (!ec) {
            const std::filesystem::path p = cwd / relative;
            if (std::filesystem::exists(p, ec) && !ec) {
                return FromFsPath(p);
            }
        }
    }

    {
        std::error_code ec;
        const std::filesystem::path p = ToFsPath(SourceRoot()) / relative;
        if (std::filesystem::exists(p, ec) && !ec) {
            return FromFsPath(p);
        }
    }

    if (!base.empty()) {
        return FromFsPath(ToFsPath(base) / relative);
    }
    return rel;
}

// 解析"项目相对路径"，用于【写入】（存档、生成的迷宫文件、文字配置等）。
// 始终落到可执行文件所在目录（未设置基准目录时落到当前工作目录），
// 不受其它位置同名文件的影响，保证落盘位置稳定；必要时创建父目录。
inline std::string ResolveWritablePath(const std::string& rel) {
    const std::filesystem::path relative = ToFsPath(rel);
    const std::string& base = MutableBaseDir();

    std::filesystem::path root;
    if (!base.empty()) {
        root = ToFsPath(base);
    } else {
        std::error_code ec;
        root = std::filesystem::current_path(ec);
    }

    std::filesystem::path p = root / relative;
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    return FromFsPath(p);
}

// 兼容旧调用名的别名（读取语义）。
inline std::string ResolveProjectFile(const std::string& filename) {
    return ResolveAppPath(filename);
}

} // namespace PathUtils
