#include "util.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <shlobj.h>
#include <sstream>

namespace fs = std::filesystem;

namespace util {

std::string WideToUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64Encode(const uint8_t* data, size_t size) {
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for (size_t i = 0; i < size; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < size) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < size) v |= data[i + 2];
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(i + 1 < size ? kB64[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < size ? kB64[v & 63] : '=');
    }
    return out;
}

std::string Base64Encode(const std::vector<uint8_t>& data) {
    return Base64Encode(data.data(), data.size());
}

std::vector<uint8_t> Base64Decode(std::string_view text) {
    static int8_t table[256];
    static bool initialized = false;
    if (!initialized) {
        std::fill(std::begin(table), std::end(table), static_cast<int8_t>(-1));
        for (int i = 0; i < 64; ++i) table[static_cast<unsigned char>(kB64[i])] = static_cast<int8_t>(i);
        initialized = true;
    }
    std::vector<uint8_t> out;
    uint32_t buffer = 0;
    int bits = 0;
    for (unsigned char c : text) {
        if (c == '=' ) break;
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        int8_t v = table[c];
        if (v < 0) return {};
        buffer = (buffer << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

std::wstring Win32Error(DWORD code) {
    wchar_t* buffer = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring out;
    if (n && buffer) {
        out.assign(buffer, n);
        while (!out.empty() && (out.back() == L'\r' || out.back() == L'\n' || out.back() == L' ')) out.pop_back();
    }
    if (buffer) LocalFree(buffer);
    if (out.empty()) out = L"错误代码 " + std::to_wstring(code);
    return out;
}

std::wstring LastErrorText() {
    return Win32Error(GetLastError());
}

static const uint32_t* CrcTable() {
    static uint32_t table[256];
    static bool initialized = false;
    if (!initialized) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        initialized = true;
    }
    return table;
}

uint32_t Crc32Start() { return 0xFFFFFFFFu; }

uint32_t Crc32Update(uint32_t state, const void* data, size_t size) {
    const uint32_t* table = CrcTable();
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) state = table[(state ^ bytes[i]) & 0xFF] ^ (state >> 8);
    return state;
}

uint32_t Crc32End(uint32_t state) { return state ^ 0xFFFFFFFFu; }

uint32_t Crc32(const void* data, size_t size) {
    return Crc32End(Crc32Update(Crc32Start(), data, size));
}

bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0) { CloseHandle(h); return false; }
    if (maxBytes && static_cast<unsigned long long>(size.QuadPart) > maxBytes) { CloseHandle(h); return false; }
    out.resize(static_cast<size_t>(size.QuadPart));
    size_t done = 0;
    while (done < out.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1u << 26));
        DWORD read = 0;
        if (!ReadFile(h, out.data() + done, chunk, &read, nullptr)) { CloseHandle(h); out.clear(); return false; }
        if (read == 0) break;
        done += read;
    }
    CloseHandle(h);
    out.resize(done);
    return true;
}

bool WriteFileBytes(const std::wstring& path, const void* data, size_t size, bool overwrite) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, overwrite ? CREATE_ALWAYS : CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t done = 0;
    bool ok = true;
    while (done < size) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - done, 1u << 26));
        DWORD written = 0;
        if (!WriteFile(h, bytes + done, chunk, &written, nullptr) || written != chunk) { ok = false; break; }
        done += written;
    }
    if (ok) ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
}

bool ReadTextFile(const std::wstring& path, std::string& out) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes, 64u << 20)) return false;
    out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    // Skip a UTF-8 BOM when consuming files produced by other editors.
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF) {
        out.erase(0, 3);
    }
    return true;
}

bool WriteTextFile(const std::wstring& path, const std::string& text) {
    return WriteFileBytes(path, text.data(), text.size(), true);
}

bool PathExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

uint64_t FileSize(const std::wstring& path, bool* ok) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        if (ok) *ok = false;
        return 0;
    }
    if (ok) *ok = true;
    return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    if (IsDirectory(path)) return true;
    std::error_code ec;
    fs::create_directories(fs::path(path), ec);
    return !ec && IsDirectory(path);
}

bool AppendBytes(HANDLE file, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t done = 0;
    while (done < size) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - done, 1u << 26));
        DWORD written = 0;
        if (!WriteFile(file, bytes + done, chunk, &written, nullptr) || written != chunk) return false;
        done += written;
    }
    return true;
}

std::wstring GetExePath() {
    std::wstring buffer(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(n);
    return buffer;
}

std::wstring GetExeDir() {
    return std::filesystem::path(GetExePath()).parent_path().wstring();
}

static std::wstring EnvironmentValue(const wchar_t* name) {
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return {};
    std::wstring value(needed, L'\0');
    DWORD n = GetEnvironmentVariableW(name, value.data(), needed);
    if (n == 0 || n >= needed) return {};
    value.resize(n);
    return value;
}

static bool CanWriteDirectory(const std::wstring& dir) {
    if (dir.empty() || !EnsureDirectory(dir)) return false;
    std::wstring probe = PathJoin(dir, L"packed_write_probe_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                                       std::to_wstring(GetCurrentThreadId()) + L"_" +
                                       std::to_wstring(GetTickCount64()) + L".tmp");
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

std::wstring GetTempRoot() {
    static std::wstring cached;
    if (!cached.empty() && CanWriteDirectory(cached)) return cached;
    cached.clear();

    std::vector<std::wstring> candidates;
    auto add = [&](std::wstring base) {
        if (base.empty()) return;
        // Expand redirected profile paths that some machines expose through
        // an 8.3 alias; directory creation may be denied on the alias.
        std::wstring longPath(32768, L'\0');
        DWORD n = GetLongPathNameW(base.c_str(), longPath.data(), static_cast<DWORD>(longPath.size()));
        if (n > 0 && n < longPath.size()) { longPath.resize(n); base = longPath; }
        std::wstring root = PathJoin(base, L"Packed");
        for (const auto& existing : candidates) {
            if (_wcsicmp(existing.c_str(), root.c_str()) == 0) return;
        }
        candidates.push_back(std::move(root));
    };

    std::wstring temp(32768, L'\0');
    DWORD tempLen = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    if (tempLen > 0 && tempLen < temp.size()) { temp.resize(tempLen); add(temp); }

    const std::wstring localAppData = EnvironmentValue(L"LOCALAPPDATA");
    const std::wstring appData = EnvironmentValue(L"APPDATA");
    const std::wstring userProfile = EnvironmentValue(L"USERPROFILE");
    const std::wstring programData = EnvironmentValue(L"ProgramData");
    const std::wstring exeDir = GetExeDir();
    if (!localAppData.empty()) {
        add(PathJoin(localAppData, L"Temp"));
        add(PathJoin(localAppData, L"Packed\\Temp"));
    }
    if (!appData.empty()) add(PathJoin(appData, L"Packed\\Temp"));
    if (!userProfile.empty()) add(PathJoin(userProfile, L"AppData\\Local\\Temp"));
    add(PathJoin(exeDir, L"PackedData\\Temp"));
    add(PathJoin(exeDir, L"Temp"));
    // Fallbacks independent of profile redirection or environment variables.
    auto addDirect = [&](const std::wstring& root) {
        if (root.empty()) return;
        for (const auto& existing : candidates) {
            if (_wcsicmp(existing.c_str(), root.c_str()) == 0) return;
        }
        candidates.push_back(root);
    };
    addDirect(PathJoin(exeDir, L"PackedTemp"));
    if (!programData.empty()) add(PathJoin(programData, L"Packed\\Temp"));
    const std::wstring publicDir = EnvironmentValue(L"PUBLIC");
    if (!publicDir.empty()) add(PathJoin(publicDir, L"Packed\\Temp"));
    const std::wstring systemDrive = EnvironmentValue(L"SystemDrive");
    if (!systemDrive.empty()) addDirect(PathJoin(systemDrive + L"\\", L"PackedTemp"));
    wchar_t cwd[32768];
    DWORD cwdLen = GetCurrentDirectoryW(static_cast<DWORD>(std::size(cwd)), cwd);
    if (cwdLen > 0 && cwdLen < std::size(cwd)) add(PathJoin(cwd, L"PackedData\\Temp"));

    for (auto& candidate : candidates) {
        if (CanWriteDirectory(candidate)) {
            cached = candidate;
            return cached;
        }
    }
    return candidates.empty() ? std::wstring() : candidates.front();
}

std::wstring PathJoin(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    // Do not treat a drive-relative or rooted second path as relative.
    if (b.size() >= 2 && b[1] == L':') return b;
    std::wstring out = a;
    wchar_t last = out.back();
    if (last != L'\\' && last != L'/') out.push_back(L'\\');
    size_t start = 0;
    if (out.size() >= 2 && out[1] == L':' && !b.empty() && (b[0] == L'\\' || b[0] == L'/')) start = 1;
    out.append(b.substr(start));
    return out;
}

std::wstring FileName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

std::wstring Stem(const std::wstring& path) {
    return RemoveExtension(FileName(path));
}

std::wstring ExtensionLower(const std::wstring& path) {
    std::wstring name = FileName(path);
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) return L"";
    std::wstring ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return ext;
}

std::wstring RemoveExtension(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return path;
    // Keep dotfiles such as ".gitignore" unchanged.
    if (slash != std::wstring::npos ? dot == slash + 1 : dot == 0) return path;
    return path.substr(0, dot);
}

std::wstring NormalizePath(const std::wstring& path) {
    DWORD n = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (n == 0) return path;
    std::wstring out(n, L'\0');
    DWORD written = GetFullPathNameW(path.c_str(), n, out.data(), nullptr);
    out.resize(written);
    return out;
}

std::wstring FormatSize(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes < 1024) {
        std::swprintf(buf, std::size(buf), L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ull * 1024) {
        std::swprintf(buf, std::size(buf), L"%.1f KB", bytes / 1024.0);
    } else if (bytes < 1024ull * 1024 * 1024) {
        std::swprintf(buf, std::size(buf), L"%.1f MB", bytes / (1024.0 * 1024.0));
    } else {
        std::swprintf(buf, std::size(buf), L"%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

std::wstring NowStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64];
    std::swprintf(buf, std::size(buf), L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    return buf;
}

std::wstring FileTimeString(const FILETIME& ft) {
    FILETIME local{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return L"";
    wchar_t buf[64];
    std::swprintf(buf, std::size(buf), L"%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

std::wstring Trim(std::wstring s) {
    auto notSpace = [](wchar_t c) { return !iswspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

bool CreateUniqueTempDir(const std::wstring& prefix, std::wstring& out) {
    std::vector<std::wstring> roots;
    roots.push_back(GetTempRoot());
    const std::wstring exeDir = GetExeDir();
    roots.push_back(PathJoin(exeDir, L"PackedData\\Temp"));
    roots.push_back(PathJoin(exeDir, L"PackedTemp"));
    for (const auto& root : roots) {
        if (root.empty() || !CreateUniqueTempDirIn(root, prefix, out)) continue;
        return true;
    }
    return false;
}

bool CreateUniqueTempDirIn(const std::wstring& parent, const std::wstring& prefix, std::wstring& out) {
    if (parent.empty() || !EnsureDirectory(parent)) return false;
    // GetTempFileName can report access denied on filtered/redirected temp
    // folders, while direct directory creation still works. Build a unique
    // directory name ourselves and let CreateDirectory arbitrate collisions.
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    const unsigned long long stamp = static_cast<unsigned long long>(GetTickCount64()) ^
                                     static_cast<unsigned long long>(counter.QuadPart);
    const DWORD pid = GetCurrentProcessId();
    for (int attempt = 0; attempt < 512; ++attempt) {
        std::wstring name = prefix.empty() ? L"sfx" : prefix;
        name += L"_" + std::to_wstring(pid) + L"_" + std::to_wstring(stamp & 0xFFFFFFFFull) + L"_" +
                std::to_wstring(attempt);
        std::wstring candidate = PathJoin(parent, name);
        if (CreateDirectoryW(candidate.c_str(), nullptr)) {
            out = std::move(candidate);
            return true;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    return false;
}

bool RemoveTree(const std::wstring& path) {
    std::error_code ec;
    if (path.empty()) return false;
    fs::remove_all(fs::path(path), ec);
    return !ec;
}

bool CopyFileSimple(const std::wstring& src, const std::wstring& dst, bool overwrite) {
    return CopyFileW(src.c_str(), dst.c_str(), overwrite ? FALSE : TRUE) != 0;
}

std::wstring QuoteArg(std::wstring_view arg) {
    if (arg.empty()) return L"\"\"";
    bool needsQuote = arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
    if (!needsQuote) return std::wstring(arg);
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(c);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::wstring FormatCommandLine(const std::vector<std::wstring>& args) {
    std::wstring out;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) out.push_back(L' ');
        out += QuoteArg(args[i]);
    }
    return out;
}

static bool EqualResourceType(LPCWSTR a, LPCWSTR b) {
    if (a == b) return true;
    if (HIWORD(a) == 0 && HIWORD(b) == 0) return a == b;
    return lstrcmpiW(a, b) == 0;
}

std::vector<uint8_t> LoadResourceBytes(HINSTANCE instance, int id, LPCWSTR type) {
    std::vector<uint8_t> out;
    HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(id), type);
    if (!res) return out;
    DWORD size = SizeofResource(instance, res);
    HGLOBAL handle = LoadResource(instance, res);
    if (!handle) return out;
    const void* data = LockResource(handle);
    if (!data) return out;
    out.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    return out;
}

std::vector<uint8_t> LoadPackedResourceBytes(HINSTANCE instance, int id, LPCWSTR type) {
    std::vector<uint8_t> packed = LoadResourceBytes(instance, id, type);
    // "PKR1" + little-endian uint32 original size, followed by XPRESS data.
    static constexpr uint8_t kMagic[4] = {'P', 'K', 'R', '1'};
    constexpr size_t kHeaderSize = 8;
    constexpr uint32_t kMaxUnpackedBytes = 64u * 1024u * 1024u;
    if (packed.size() <= kHeaderSize || std::memcmp(packed.data(), kMagic, 4) != 0) return {};
    uint32_t originalSize = 0;
    std::memcpy(&originalSize, packed.data() + 4, sizeof(originalSize));
    if (originalSize == 0 || originalSize > kMaxUnpackedBytes) return {};

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return {};
    using DecompressFn = LONG(WINAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG);
    auto decompress = reinterpret_cast<DecompressFn>(GetProcAddress(ntdll, "RtlDecompressBuffer"));
    if (!decompress) return {};

    std::vector<uint8_t> out(originalSize);
    ULONG finalSize = 0;
    LONG status = decompress(3 /* COMPRESSION_FORMAT_XPRESS */, out.data(), originalSize,
                             packed.data() + kHeaderSize, static_cast<ULONG>(packed.size() - kHeaderSize),
                             &finalSize);
    if (status < 0 || finalSize != originalSize) return {};
    return out;
}

bool HasResource(HINSTANCE instance, int id, LPCWSTR type) {
    return FindResourceW(instance, MAKEINTRESOURCEW(id), type) != nullptr;
}

std::wstring GetDesktopDir() {
    PWSTR raw = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &raw)) && raw) out = raw;
    if (raw) CoTaskMemFree(raw);
    if (out.empty()) {
        wchar_t* profile = nullptr;
        size_t len = 0;
        if (_wdupenv_s(&profile, &len, L"USERPROFILE") == 0 && profile) {
            out = PathJoin(profile, L"Desktop");
            free(profile);
        }
    }
    return out;
}

} // namespace util
