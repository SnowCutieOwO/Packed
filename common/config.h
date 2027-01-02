#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace packed {

constexpr uint32_t kFormatVersion = 1;
constexpr char kFooterMagic[8] = {'P','K','D','S','F','X','0','1'};
// Fixed marker used by presets and tests. Keep in sync with kFooterMagic.
constexpr char kFooterMagicText[] = "PKDSFX01";

#pragma pack(push, 1)
struct SfxFooter {
    char magic[8];
    uint32_t version;
    uint32_t flags;
    uint64_t stubSize;          // payload starts here in volume 1
    uint64_t configOffset;      // UTF-8 config JSON starts here in volume 1
    uint32_t configSize;
    uint32_t configCrc;         // CRC-32 of config bytes
    uint64_t totalPayloadSize;  // size of the whole 7z archive
    uint32_t payloadCrc;        // CRC-32 of the whole 7z archive
    uint64_t reserved;          // keeps the footer 64 bytes and leaves room for flags
    uint32_t reserved2;
};
#pragma pack(pop)
static_assert(sizeof(SfxFooter) == 64, "SfxFooter must stay 64 bytes");

struct SfxStep {
    std::wstring title;
    std::wstring body;
};

struct SfxTrigger {
    // "before": runs automatically when extraction starts.
    // "after": runs automatically after extraction succeeds, before the completion page.
    std::wstring stage = L"after";
    std::wstring command;
};

struct SfxShortcut {
    std::wstring name;    // .lnk filename without extension
    std::wstring target;  // path relative to the extraction directory
};

// One picture for the extraction dialog.  Order used by the editor and the
// runtime is 上, 下, 左, 右.  `originalBytes` and `sourcePath` are builder-only:
// they let the editor re-optimise repeatedly and display clickable paths.  They
// are stripped before the configuration is embedded in an exe.
struct SfxImageSlot {
    bool enabled = false;
    std::wstring fileName;
    std::wstring sourcePath;
    std::vector<uint8_t> originalBytes;
    std::vector<uint8_t> imageBytes;
};

struct SfxConfig {
    bool oneWindow = false;      // false: three-stage windows, true: single-window flow
    std::array<SfxStep, 3> steps; // start, middle, end
    bool allowPathSelect = true;
    bool showProgress = true;
    bool showLog = false;

    std::wstring imageFileName;
    std::vector<uint8_t> imageBytes;
    std::array<SfxImageSlot, 4> images; // 上、下、左、右
    bool optimizeImages = false;
    int imageCompressLevel = 1; // 0 小, 1 中, 2 大
    std::wstring soundFileName;
    std::vector<uint8_t> soundBytes;

    bool openDirAfter = false;
    bool soundReminder = false;
    bool popupReminder = false;
    bool autoExit = false;
    int duplicateMode = 0; // 0 prompt, 1 overwrite, 2 skip
    bool encrypted = false;       // payload needs a password
    bool encryptHeaders = false;  // 7z header encryption ("allow preview" off)

    std::wstring runProgram;      // optional program offered on the completion page
    std::vector<SfxTrigger> triggers;
    std::vector<SfxShortcut> shortcuts;

    // Filled by the builder when packaging.
    std::vector<std::wstring> volumes; // filenames (no directory) in payload order
    uint64_t totalPayloadSize = 0;
    uint32_t payloadCrc = 0;

    void SetDefaults();
};

struct CompressionOptions {
    int level = 5;                     // 0..9 (0 = store)
    std::wstring method = L"LZMA2";    // LZMA2, LZMA, PPMd, BZip2, Deflate, Copy
    std::wstring dictionary = L"16m";  // used by LZMA/LZMA2
    int wordSize = 32;                 // LZMA fast bytes (mfb), 5..273
    bool solid = true;                 // -ms=on/off
    std::wstring password;
    bool encryptHeaders = true;        // when password is non-empty and preview is not allowed
};

enum class VolumeNaming { Suffix = 0, FileName = 1 };

struct VolumePlan {
    uint64_t volumeSize = 0; // bytes per volume; 0 = single volume
    int volumeCount = 1;     // 1 = single volume
    VolumeNaming naming = VolumeNaming::Suffix;
};

std::string SerializeSfxConfig(const SfxConfig& config);
bool ParseSfxConfig(const std::string& text, SfxConfig& config, std::wstring* error = nullptr);

// Footer helpers. The footer sits in the last 64 bytes of volume 1.
bool ReadFooterFromFile(const std::wstring& path, SfxFooter& footer, std::wstring* error = nullptr);
bool WriteFooterBytes(std::vector<uint8_t>& target, const SfxFooter& footer);

} // namespace packed
