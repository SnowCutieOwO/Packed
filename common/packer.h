#pragma once
#include "config.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace packed {

struct ArchiveEntry {
    std::wstring path; // normalized with backslashes, no trailing slash
    bool isDirectory = false;
    uint64_t size = 0;
    bool encrypted = false;
};

// --------------------------- archive helpers ---------------------------
bool ListArchiveEntries(const std::wstring& sevenZipExe, const std::wstring& archive,
                        std::vector<ArchiveEntry>& entries, std::wstring& error,
                        const std::wstring& password = std::wstring(),
                        bool* containsEncrypted = nullptr);
bool VerifyArchivePassword(const std::wstring& sevenZipExe, const std::wstring& archive,
                           const std::wstring& password, std::wstring& error);

bool ExtractArchiveEntries(const std::wstring& sevenZipExe, const std::wstring& archive,
                           const std::vector<std::wstring>& entries, const std::wstring& destination,
                           std::wstring& error, const std::wstring& password = std::wstring());

// Normalizes an archive entry path into a safe relative Windows path. Returns an
// empty string when the path is absolute, contains "..", or otherwise escapes.
std::wstring NormalizeRelativeEntry(const std::wstring& raw);

// --------------------------- packaging ---------------------------
struct SourceSpec {
    enum class Kind { File, Folder, ArchiveEntry, MappedFile, MappedFolder };
    Kind kind = Kind::File;
    std::wstring path;   // file/folder/archive path on disk
    std::wstring entry;  // archive entry, or destination-relative path for Mapped*
    std::wstring password; // archive password used only while staging entries
};

struct VolumeLayout {
    int count = 0;
    uint64_t perVolume = 0;
    std::vector<uint64_t> offsets;
    std::vector<uint64_t> sizes;
    std::vector<std::wstring> names;
};

VolumeLayout PlanVolumes(uint64_t payloadSize, const std::wstring& baseName, uint64_t requestedSize,
                         int requestedCount, VolumeNaming naming, const std::wstring& namePattern = std::wstring());

struct BuildTools {
    std::wstring sevenZipExe; // full path to 7z.exe with 7z.dll beside it
    std::wstring sfxTemplate; // full path to the template SFX executable
};

struct BuildCallbacks {
    std::function<void(const std::wstring&)> log;
    std::function<void(int)> progress; // archive creation progress, 0..100
    std::function<bool()> shouldCancel; // polled during staging and compression
};

struct BuildRequest {
    SfxConfig sfx;
    CompressionOptions compression;
    std::vector<SourceSpec> sources;
    std::wstring outputDir;
    std::wstring baseName; // without .exe
    std::vector<uint8_t> customIcon; // .ico bytes, or empty for default
    uint64_t volumeSize = 0; // payload bytes per volume; 0 = auto/single
    int volumeCount = 1;
    VolumeNaming naming = VolumeNaming::Suffix;
    std::wstring volumePattern; // optional; without {num} the selected style is appended automatically
};

struct BuildResult {
    bool ok = false;
    std::wstring error;
    std::vector<std::wstring> outputs;
    std::wstring log;
};

// Validates the request, stages the selected sources, compresses them with
// 7-Zip, and writes the self-extracting executable (and volumes).
BuildResult BuildSfxPackage(const BuildRequest& request, const BuildTools& tools, const BuildCallbacks& callbacks = {});

// Converts a PNG (max 256x256) to an ICO container in memory.
bool LoadIconFileForImport(const std::wstring& path, const std::vector<uint8_t>& fileBytes,
                           std::vector<uint8_t>& icoBytes, std::wstring& error);

} // namespace packed
