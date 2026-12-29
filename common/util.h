#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace util {

// ----- text / encoding -----
std::string WideToUtf8(std::wstring_view text);
std::wstring Utf8ToWide(std::string_view text);
std::string Base64Encode(const uint8_t* data, size_t size);
std::string Base64Encode(const std::vector<uint8_t>& data);
std::vector<uint8_t> Base64Decode(std::string_view text);
std::wstring Win32Error(DWORD code);
std::wstring LastErrorText();
uint32_t Crc32(const void* data, size_t size);
uint32_t Crc32Start();
uint32_t Crc32Update(uint32_t state, const void* data, size_t size);
uint32_t Crc32End(uint32_t state);

// ----- files -----
bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes = 0);
bool WriteFileBytes(const std::wstring& path, const void* data, size_t size, bool overwrite = true);
bool ReadTextFile(const std::wstring& path, std::string& out);
bool WriteTextFile(const std::wstring& path, const std::string& text);
bool PathExists(const std::wstring& path);
bool IsDirectory(const std::wstring& path);
uint64_t FileSize(const std::wstring& path, bool* ok = nullptr);
bool EnsureDirectory(const std::wstring& path);
bool AppendBytes(HANDLE file, const void* data, size_t size);

// ----- paths -----
std::wstring GetExePath();
std::wstring GetExeDir();
std::wstring GetTempRoot();
std::wstring PathJoin(const std::wstring& a, const std::wstring& b);
std::wstring FileName(const std::wstring& path);
std::wstring Stem(const std::wstring& path);
std::wstring ExtensionLower(const std::wstring& path); // includes dot, e.g. ".7z"
std::wstring RemoveExtension(const std::wstring& path);
std::wstring NormalizePath(const std::wstring& path);
std::wstring FormatSize(uint64_t bytes);
std::wstring NowStamp();
std::wstring FileTimeString(const FILETIME& ft);
std::wstring Trim(std::wstring s);

// ----- temp directories (only ever called on paths created by this app) -----
bool CreateUniqueTempDir(const std::wstring& prefix, std::wstring& out);
bool CreateUniqueTempDirIn(const std::wstring& parent, const std::wstring& prefix, std::wstring& out);
bool RemoveTree(const std::wstring& path);
bool CopyFileSimple(const std::wstring& src, const std::wstring& dst, bool overwrite = true);

// ----- process / resources -----
std::wstring QuoteArg(std::wstring_view arg);
std::wstring FormatCommandLine(const std::vector<std::wstring>& args);
std::vector<uint8_t> LoadResourceBytes(HINSTANCE instance, int id, LPCWSTR type);
// Loads an RCDATA resource packed by tools/rcpack.cpp (XPRESS + 8-byte header).
std::vector<uint8_t> LoadPackedResourceBytes(HINSTANCE instance, int id, LPCWSTR type);
bool HasResource(HINSTANCE instance, int id, LPCWSTR type);
std::wstring GetDesktopDir();

} // namespace util
