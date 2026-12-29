#include "state.h"

#include "../common/packer.h"
#include "../common/util.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <functional>

namespace builder {

using json::Value;

void BuilderState::SetDefaults() {
    sources.clear();
    sfx.SetDefaults();
    compression = packed::CompressionOptions{};
    passwordConfirm.clear();
    showPassword = false;
    outputDir = util::GetExeDir();
    baseName = L"Packed";
    customIcon.clear();
    customIconPath.clear();
    iconChoice = 1;
    splitMode = 0;
    volumeSizeText.clear();
    volumeCountText.clear();
    volumeNamePattern.clear();
    naming = packed::VolumeNaming::Suffix;
}

std::wstring SourceKindLabel(SourceItem::Kind kind) {
    switch (kind) {
    case SourceItem::Kind::Folder: return L"文件夹";
    case SourceItem::Kind::Archive: return L"压缩包";
    case SourceItem::Kind::ArchiveEntry: return L"压缩包内容";
    default: return L"文件";
    }
}

std::wstring SourceDisplayName(const SourceItem& item) {
    if (item.kind == SourceItem::Kind::ArchiveEntry) {
        std::wstring entry = item.entry;
        while (entry.size() > 1 && (entry.back() == L'\\' || entry.back() == L'/')) entry.pop_back();
        std::wstring leaf = util::FileName(entry);
        return leaf.empty() ? entry : leaf;
    }
    std::wstring path = item.path;
    while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    std::wstring name = util::FileName(path);
    return name.empty() ? path : name;
}

std::wstring SourceInfoText(const SourceItem& item) {
    if (item.kind == SourceItem::Kind::ArchiveEntry) {
        return util::FileName(item.path) + L" › " + item.entry;
    }
    return item.path;
}

void SetSourceCheck(SourceItem& item, int state) {
    item.checkState = state == 1 ? 1 : 0;
    for (auto& child : item.children) SetSourceCheck(child, state);
}

void RecomputeSourceCheck(SourceItem& item) {
    if (item.children.empty()) return;
    bool any = false;
    bool all = true;
    for (const auto& child : item.children) {
        if (child.checkState != 0) any = true;
        if (child.checkState != 1) all = false;
    }
    item.checkState = all ? 1 : (any ? 2 : 0);
}

void CountSourceFiles(const SourceItem& item, int& selected, int& total) {
    if (item.children.empty()) {
        // A folder with no children is an empty folder, not a container that
        // can be omitted: it is still one selectable item. An archive root
        // without entries is never created by the UI.
        if (item.kind != SourceItem::Kind::Archive) {
            ++total;
            if (item.checkState == 1) ++selected;
        }
        return;
    }
    for (const auto& child : item.children) CountSourceFiles(child, selected, total);
}

static void CollectMapped(const SourceItem& item, const std::wstring& prefix,
                          std::vector<packed::SourceSpec>& out) {
    if (item.checkState == 0) return;
    if (item.kind == SourceItem::Kind::File) {
        if (item.checkState != 1) return;
        std::wstring name = SourceDisplayName(item);
        std::wstring full = prefix.empty() ? name : prefix + L"\\" + name;
        packed::SourceSpec spec;
        spec.kind = prefix.empty() ? packed::SourceSpec::Kind::File : packed::SourceSpec::Kind::MappedFile;
        spec.path = item.path;
        spec.entry = prefix.empty() ? std::wstring() : full;
        out.push_back(std::move(spec));
        return;
    }
    if (item.kind == SourceItem::Kind::Folder) {
        std::wstring name = SourceDisplayName(item);
        std::wstring full = prefix.empty() ? name : prefix + L"\\" + name;
        if (item.checkState == 1) {
            packed::SourceSpec spec;
            spec.kind = prefix.empty() ? packed::SourceSpec::Kind::Folder : packed::SourceSpec::Kind::MappedFolder;
            spec.path = item.path;
            spec.entry = prefix.empty() ? std::wstring() : full;
            out.push_back(std::move(spec));
        } else {
            for (const auto& child : item.children) CollectMapped(child, full, out);
        }
    }
}

std::vector<packed::SourceSpec> BuildSourceSpecs(const std::vector<SourceItem>& sources) {
    std::vector<packed::SourceSpec> out;
    for (const auto& item : sources) {
        if (item.checkState == 0) continue;
        if (item.kind == SourceItem::Kind::Archive) {
            std::function<void(const SourceItem&)> addArchive = [&](const SourceItem& child) {
                if (child.checkState == 0) return;
                if (!child.children.empty()) {
                    for (const auto& grand : child.children) addArchive(grand);
                    return;
                }
                if (child.kind != SourceItem::Kind::ArchiveEntry || child.entry.empty()) return;
                packed::SourceSpec spec;
                spec.kind = packed::SourceSpec::Kind::ArchiveEntry;
                spec.path = item.path;
                spec.entry = child.entry;
                spec.password = item.archivePassword;
                out.push_back(std::move(spec));
            };
            for (const auto& child : item.children) addArchive(child);
        } else if (item.kind == SourceItem::Kind::ArchiveEntry) {
            if (item.checkState == 1) {
                packed::SourceSpec spec;
                spec.kind = packed::SourceSpec::Kind::ArchiveEntry;
                spec.path = item.path;
                spec.entry = item.entry;
                spec.password = item.archivePassword;
                out.push_back(std::move(spec));
            }
        } else {
            CollectMapped(item, std::wstring(), out);
        }
    }
    return out;
}

std::wstring PreviewVolumeNames(const std::wstring& baseName, packed::VolumeNaming naming) {
    std::wstring base = util::Trim(baseName);
    if (base.size() > 4 && _wcsicmp(base.c_str() + base.size() - 4, L".exe") == 0) base.resize(base.size() - 4);
    if (base.empty()) base = L"Packed";
    if (naming == packed::VolumeNaming::Suffix) {
        return base + L".exe   →   " + base + L".sfx002   →   …";
    }
    return base + L"_part001.exe   →   " + base + L"_part002.sfx   →   …";
}

bool ParseVolumeSize(const std::wstring& text, uint64_t& bytes, std::wstring& error) {
    std::wstring s = util::Trim(text);
    if (s.empty()) {
        error = L"请输入每卷大小，例如 50M、1G；不支持无限大。";
        return false;
    }
    wchar_t* end = nullptr;
    double number = wcstod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(number) || number <= 0) {
        error = L"每卷大小的格式不正确，请输入正数，例如 50M、1G 或 734003200。";
        return false;
    }
    std::wstring unit = util::Trim(std::wstring(end));
    std::transform(unit.begin(), unit.end(), unit.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    double multiplier = 1.0;
    if (unit.empty() || unit == L"b" || unit == L"字节" || unit == L"byte" || unit == L"bytes") multiplier = 1.0;
    else if (unit == L"k" || unit == L"kb" || unit == L"kib") multiplier = 1024.0;
    else if (unit == L"m" || unit == L"mb" || unit == L"mib") multiplier = 1024.0 * 1024.0;
    else if (unit == L"g" || unit == L"gb" || unit == L"gib") multiplier = 1024.0 * 1024.0 * 1024.0;
    else if (unit == L"t" || unit == L"tb" || unit == L"tib") multiplier = 1024.0 * 1024.0 * 1024.0 * 1024.0;
    else {
        error = L"无法识别每卷大小的单位“" + unit + L"”。请使用 KB、MB、GB，例如 50M 或 1G。";
        return false;
    }
    double total = number * multiplier;
    if (!(total >= 1.0) || total > 9.0e18) {
        error = L"每卷大小超出有效范围（至少 1 字节，且不能大于约 8 EB）。";
        return false;
    }
    bytes = static_cast<uint64_t>(total + 0.5);
    return true;
}

bool ParseVolumeCount(const std::wstring& text, int& count, std::wstring& error) {
    std::wstring s = util::Trim(text);
    if (s.empty()) {
        error = L"请输入分卷数量（1 到 9999）。";
        return false;
    }
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') {
            error = L"分卷数量必须是 1 到 9999 之间的整数。";
            return false;
        }
    }
    unsigned long long value = 0;
    try {
        value = std::stoull(s);
    } catch (...) {
        error = L"分卷数量必须是 1 到 9999 之间的整数。";
        return false;
    }
    if (value < 1 || value > 9999) {
        error = L"分卷数量必须在 1 到 9999 之间。";
        return false;
    }
    count = static_cast<int>(value);
    return true;
}

static Value BytesObject(const std::vector<uint8_t>& bytes, const std::wstring& origin) {
    Value o = Value::object();
    o.set("path", util::WideToUtf8(origin));
    o.set("data", util::Base64Encode(bytes));
    return o;
}

json::Value SettingsToValue(const BuilderState& state) {
    Value root = Value::object();

    packed::SfxConfig configForStorage = state.sfx;
    configForStorage.volumes.clear();
    configForStorage.totalPayloadSize = 0;
    configForStorage.payloadCrc = 0;
    configForStorage.encrypted = false;
    configForStorage.encryptHeaders = false;
    Value sfxValue;
    std::string parseError;
    if (Value::parse(packed::SerializeSfxConfig(configForStorage), sfxValue, &parseError)) {
        root.set("sfx", std::move(sfxValue));
    }

    Value comp = Value::object();
    comp.set("level", state.compression.level);
    comp.set("method", util::WideToUtf8(state.compression.method));
    comp.set("dictionary", util::WideToUtf8(state.compression.dictionary));
    comp.set("wordSize", state.compression.wordSize);
    comp.set("solid", state.compression.solid);
    comp.set("encryptHeaders", state.compression.encryptHeaders);
    // Never persist compression.password here.
    root.set("compression", std::move(comp));

    Value split = Value::object();
    split.set("mode", state.splitMode);
    split.set("volumeSizeText", util::WideToUtf8(state.volumeSizeText));
    split.set("volumeCountText", util::WideToUtf8(state.volumeCountText));
    split.set("volumeNamePattern", util::WideToUtf8(state.volumeNamePattern));
    split.set("naming", state.naming == packed::VolumeNaming::FileName ? "filename" : "suffix");
    root.set("split", std::move(split));

    Value icon = BytesObject(state.customIcon, state.customIconPath);
    icon.set("choice", state.iconChoice);
    root.set("icon", std::move(icon));
    return root;
}

bool ApplySettingsValue(const json::Value& root, BuilderState& target, std::wstring& error) {
    if (!root.isObject()) {
        error = L"配置内容不是有效的 JSON 对象。";
        return false;
    }
    BuilderState next = target;
    next.sfx.SetDefaults();
    next.compression = packed::CompressionOptions{};
    next.customIcon.clear();
    next.customIconPath.clear();
    next.iconChoice = 1;
    next.splitMode = 0;
    next.volumeSizeText.clear();
    next.volumeCountText.clear();
    next.volumeNamePattern.clear();
    next.naming = packed::VolumeNaming::Suffix;
    next.passwordConfirm.clear();
    next.showPassword = false;

    const Value* sfxValue = root.find("sfx");
    if (!sfxValue || !sfxValue->isObject()) {
        error = L"配置缺少 sfx 节。";
        return false;
    }
    std::wstring sfxError;
    if (!packed::ParseSfxConfig(sfxValue->dump(), next.sfx, &sfxError)) {
        error = sfxError.empty() ? L"无法解析 sfx 节。" : sfxError;
        return false;
    }
    next.sfx.volumes.clear();
    next.sfx.totalPayloadSize = 0;
    next.sfx.payloadCrc = 0;
    next.sfx.encrypted = false;
    next.sfx.encryptHeaders = false;

    if (const Value* comp = root.find("compression"); comp && comp->isObject()) {
        next.compression.level = std::max(0, std::min(9, comp->getInt("level", next.compression.level)));
        next.compression.method = util::Utf8ToWide(comp->getString("method", util::WideToUtf8(next.compression.method)));
        next.compression.dictionary = util::Utf8ToWide(comp->getString("dictionary", util::WideToUtf8(next.compression.dictionary)));
        next.compression.wordSize = std::max(5, std::min(273, comp->getInt("wordSize", next.compression.wordSize)));
        next.compression.solid = comp->getBool("solid", next.compression.solid);
        next.compression.encryptHeaders = comp->getBool("encryptHeaders", next.compression.encryptHeaders);
    }
    next.compression.password.clear();

    if (const Value* split = root.find("split"); split && split->isObject()) {
        next.splitMode = std::max(0, std::min(2, split->getInt("mode", next.splitMode)));
        next.volumeSizeText = util::Utf8ToWide(split->getString("volumeSizeText", util::WideToUtf8(next.volumeSizeText)));
        next.volumeCountText = util::Utf8ToWide(split->getString("volumeCountText", util::WideToUtf8(next.volumeCountText)));
        next.volumeNamePattern = util::Utf8ToWide(split->getString("volumeNamePattern"));
        next.naming = split->getString("naming", "suffix") == "filename" ? packed::VolumeNaming::FileName
                                                                             : packed::VolumeNaming::Suffix;
    }

    if (const Value* icon = root.find("icon"); icon && icon->isObject()) {
        next.customIconPath = util::Utf8ToWide(icon->getString("path"));
        next.customIcon = util::Base64Decode(icon->getString("data"));
        const int fallbackChoice = next.customIcon.empty() ? 1 : 2;
        next.iconChoice = std::max(0, std::min(2, icon->getInt("choice", fallbackChoice)));
        if (next.iconChoice == 2 && next.customIcon.empty()) next.iconChoice = 1;
    }

    target = std::move(next);
    return true;
}

std::string BuildPresetText(const BuilderState& state, const std::wstring& name, const std::wstring& savedAt) {
    Value root = Value::object();
    root.set("kind", "packed-preset");
    root.set("version", 1);
    root.set("name", util::WideToUtf8(name));
    root.set("savedAt", util::WideToUtf8(savedAt));
    root.set("settings", SettingsToValue(state));
    return root.dump(2);
}

bool ParsePresetText(const std::string& text, const std::wstring& fallbackName, BuilderState& target,
                     std::wstring& displayName, std::wstring& savedAt, std::wstring& error) {
    Value root;
    std::string parseError;
    if (!Value::parse(text, root, &parseError) || !root.isObject()) {
        error = L"这不是有效的配置预设文件：" + util::Utf8ToWide(parseError);
        return false;
    }
    displayName = util::Utf8ToWide(root.getString("name", util::WideToUtf8(fallbackName)));
    savedAt = util::Utf8ToWide(root.getString("savedAt"));
    const Value* settings = root.find("settings");
    if (settings && settings->isObject()) {
        return ApplySettingsValue(*settings, target, error);
    }
    // Also accept a bare settings object (for convenience when hand-editing).
    if (root.find("sfx")) {
        if (!ApplySettingsValue(root, target, error)) return false;
        if (displayName.empty()) displayName = fallbackName;
        return true;
    }
    error = L"预设文件缺少 settings 节。";
    return false;
}

std::string BuildStateText(const BuilderState& state) {
    Value root = SettingsToValue(state);
    root.set("kind", "packed-builder-state");
    root.set("version", 2);
    Value sources = Value::array();
    std::function<Value(const SourceItem&)> encode = [&](const SourceItem& item) {
        Value s = Value::object();
        s.set("kind", item.kind == SourceItem::Kind::Archive ? "archive_root"
                        : (item.kind == SourceItem::Kind::ArchiveEntry ? "archive"
                           : (item.kind == SourceItem::Kind::Folder ? "folder" : "file")));
        s.set("path", util::WideToUtf8(item.path));
        s.set("entry", util::WideToUtf8(item.entry));
        s.set("check", item.checkState);
        s.set("expanded", item.expanded);
        if (!item.children.empty()) {
            Value children = Value::array();
            for (const auto& child : item.children) children.push(encode(child));
            s.set("children", std::move(children));
        }
        return s;
    };
    for (const auto& item : state.sources) sources.push(encode(item));
    root.set("sources", std::move(sources));
    root.set("outputDir", util::WideToUtf8(state.outputDir));
    root.set("baseName", util::WideToUtf8(state.baseName));
    return root.dump(2);
}

bool ParseStateText(const std::string& text, BuilderState& target, std::wstring& error) {
    Value root;
    std::string parseError;
    if (!Value::parse(text, root, &parseError) || !root.isObject()) {
        error = L"自动保存的状态文件损坏：" + util::Utf8ToWide(parseError);
        return false;
    }
    BuilderState next = target;
    if (!ApplySettingsValue(root, next, error)) return false;
    // Version 1 had the plain-box icon as its implicit default.  It also let
    // users import the bundled default artwork as a "custom" icon before the
    // built-in icon chooser existed.  Migrate those old implicit choices to
    // the box-plus-paper Packed icon; an explicitly imported third-party icon
    // is left untouched.
    const int savedVersion = root.getInt("version", 1);
    if (root.getString("kind") == "packed-builder-state" && savedVersion < 2) {
        if (next.iconChoice == 0) next.iconChoice = 1;
        if (next.iconChoice == 2) {
            std::wstring iconName = util::FileName(next.customIconPath);
            std::transform(iconName.begin(), iconName.end(), iconName.begin(),
                           [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (iconName == L"icon_sfx_default.png") {
                next.iconChoice = 1;
                next.customIcon.clear();
                next.customIconPath.clear();
            }
        }
    }
    next.sources.clear();
    if (const Value* sources = root.find("sources"); sources && sources->isArray()) {
        std::function<bool(const Value&, SourceItem&)> decode = [&](const Value& s, SourceItem& item) -> bool {
            if (!s.isObject()) return false;
            std::string kind = s.getString("kind");
            if (kind == "archive_root") item.kind = SourceItem::Kind::Archive;
            else if (kind == "archive") item.kind = SourceItem::Kind::ArchiveEntry;
            else if (kind == "folder") item.kind = SourceItem::Kind::Folder;
            else item.kind = SourceItem::Kind::File;
            item.path = util::Utf8ToWide(s.getString("path"));
            item.entry = util::Utf8ToWide(s.getString("entry"));
            item.checkState = std::max(0, std::min(2, s.getInt("check", 1)));
            item.expanded = s.getBool("expanded", false);
            if (item.path.empty()) return false;
            if (item.kind == SourceItem::Kind::ArchiveEntry && item.entry.empty()) return false;
            if (const Value* children = s.find("children"); children && children->isArray()) {
                for (const auto& childValue : children->items()) {
                    SourceItem child;
                    if (decode(childValue, child)) item.children.push_back(std::move(child));
                }
            }
            return true;
        };
        for (const auto& s : sources->items()) {
            SourceItem item;
            if (decode(s, item)) next.sources.push_back(std::move(item));
        }
    }
    if (const Value* outDir = root.find("outputDir"); outDir && outDir->isString())
        next.outputDir = util::Utf8ToWide(outDir->asString());
    if (const Value* baseName = root.find("baseName"); baseName && baseName->isString())
        next.baseName = util::Utf8ToWide(baseName->asString());
    if (next.outputDir.empty()) next.outputDir = util::GetExeDir();
    target = std::move(next);
    return true;
}

} // namespace builder
