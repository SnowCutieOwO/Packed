#pragma once
// Builder state and preset persistence. Passwords are deliberately never saved.
#include "../common/config.h"
#include "../common/json.h"
#include "../common/packer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace builder {

struct SourceItem {
    enum class Kind { File, Folder, Archive, ArchiveEntry };
    Kind kind = Kind::File;
    std::wstring path;   // source file / folder / archive path on disk
    std::wstring entry;  // entry inside the archive for Kind::ArchiveEntry
    std::wstring archivePassword; // in-memory only; never written to state.json
    int checkState = 1;  // 0 = unchecked, 1 = checked, 2 = partially checked
    bool expanded = false;
    std::vector<SourceItem> children;
};

struct BuilderState {
    std::vector<SourceItem> sources;
    packed::SfxConfig sfx;
    packed::CompressionOptions compression;
    std::wstring passwordConfirm; // UI-only confirmation, never serialized
    bool showPassword = false;    // UI-only
    std::wstring outputDir;
    std::wstring baseName = L"Packed";
    std::vector<uint8_t> customIcon; // normalized ICO bytes
    std::wstring customIconPath;     // display / origin only
    int iconChoice = 1;              // 0 = plain box SFX icon, 1 = Packed box+paper icon (default), 2 = custom
    int splitMode = 0;               // 0 none, 1 by size, 2 by count
    std::wstring volumeSizeText;
    std::wstring volumeCountText;
    // Empty means the built-in style (see PlanVolumes).  A non-empty value is
    // the user's freely editable volume-name pattern; {num} is the counter.
    std::wstring volumeNamePattern;
    packed::VolumeNaming naming = packed::VolumeNaming::Suffix;

    void SetDefaults();
};

struct PresetEntry {
    std::wstring name;
    std::wstring path;
    std::wstring time;
};

std::wstring SourceKindLabel(SourceItem::Kind kind);
std::wstring SourceDisplayName(const SourceItem& item);
std::wstring SourceInfoText(const SourceItem& item);
void SetSourceCheck(SourceItem& item, int state);
void RecomputeSourceCheck(SourceItem& item);
void CountSourceFiles(const SourceItem& item, int& selected, int& total);
std::vector<packed::SourceSpec> BuildSourceSpecs(const std::vector<SourceItem>& sources);
std::wstring PreviewVolumeNames(const std::wstring& baseName, packed::VolumeNaming naming);

bool ParseVolumeSize(const std::wstring& text, uint64_t& bytes, std::wstring& error);
bool ParseVolumeCount(const std::wstring& text, int& count, std::wstring& error);

// Settings = everything a preset stores: SFX config (including embedded image,
// sound and icon), compression options (without password) and volume options.
json::Value SettingsToValue(const BuilderState& state);
bool ApplySettingsValue(const json::Value& root, BuilderState& target, std::wstring& error);

std::string BuildPresetText(const BuilderState& state, const std::wstring& name, const std::wstring& savedAt);
bool ParsePresetText(const std::string& text, const std::wstring& fallbackName, BuilderState& target,
                     std::wstring& displayName, std::wstring& savedAt, std::wstring& error);

std::string BuildStateText(const BuilderState& state);
bool ParseStateText(const std::string& text, BuilderState& target, std::wstring& error);

} // namespace builder
