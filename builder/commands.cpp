// Builder actions: source list, media, SFX configuration, and preset library.
#include "app.h"
#include "ids.h"

#include "../common/packer.h"
#include "../common/util.h"
#include "../common/image.h"

#include <shellapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <functional>

namespace builder {

namespace {

bool SameSource(const SourceItem& a, const SourceItem& b) {
    return a.kind == b.kind && _wcsicmp(a.path.c_str(), b.path.c_str()) == 0 &&
           _wcsicmp(a.entry.c_str(), b.entry.c_str()) == 0;
}

bool AlreadyContains(const std::vector<SourceItem>& sources, const SourceItem& item) {
    for (const auto& existing : sources) {
        if (SameSource(existing, item)) return true;
    }
    return false;
}

bool EndsWithI(const std::wstring& text, const std::wstring& suffix) {
    if (text.size() < suffix.size()) return false;
    return _wcsicmp(text.c_str() + text.size() - suffix.size(), suffix.c_str()) == 0;
}

bool BadPresetName(const std::wstring& name) {
    if (name.empty() || name.back() == L'.' || name.back() == L' ') return true;
    return name.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos;
}

std::wstring PresetStem(std::wstring file) {
    if (EndsWithI(file, L".packed.json")) file.resize(file.size() - 12);
    else {
        size_t slash = file.find_last_of(L"\\/");
        if (slash != std::wstring::npos) file.erase(0, slash + 1);
        if (file.size() > 5 && _wcsicmp(file.c_str() + file.size() - 5, L".json") == 0) file.resize(file.size() - 5);
    }
    return file;
}

const std::wstring kH7 = L".packed.json";

void LoadFolderChildren(SourceItem& folder) {
    folder.children.clear();
    std::error_code ec;
    std::filesystem::directory_iterator it(std::filesystem::path(folder.path), ec);
    if (ec) return;
    std::vector<SourceItem> loaded;
    for (const auto& entry : it) {
        std::error_code statusError;
        const auto status = entry.symlink_status(statusError);
        if (statusError || std::filesystem::is_symlink(status)) continue;
        if (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status)) continue;
        SourceItem child;
        child.path = entry.path().wstring();
        child.checkState = 1;
        if (std::filesystem::is_directory(status)) {
            child.kind = SourceItem::Kind::Folder;
            LoadFolderChildren(child);
        } else {
            child.kind = SourceItem::Kind::File;
        }
        loaded.push_back(std::move(child));
    }
    std::sort(loaded.begin(), loaded.end(), [](const SourceItem& a, const SourceItem& b) {
        const bool ad = a.kind == SourceItem::Kind::Folder;
        const bool bd = b.kind == SourceItem::Kind::Folder;
        if (ad != bd) return ad;
        return _wcsicmp(SourceDisplayName(a).c_str(), SourceDisplayName(b).c_str()) < 0;
    });
    folder.children = std::move(loaded);
}

bool IsArchiveName(const std::wstring& path) {
    static const wchar_t* kExtensions[] = {
        L".zip", L".rar", L".iso", L".7z", L".tar", L".gz", L".tgz",
        L".bz2", L".xz", L".cab", L".wim", L".zipx"
    };
    for (const wchar_t* ext : kExtensions) if (EndsWithI(path, ext)) return true;
    return false;
}

std::vector<std::wstring> SplitArchivePath(const std::wstring& entry) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (size_t i = 0; i <= entry.size(); ++i) {
        if (i == entry.size() || entry[i] == L'\\' || entry[i] == L'/') {
            if (i > start) parts.push_back(entry.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

std::wstring JoinArchiveParts(const std::vector<std::wstring>& parts, size_t count) {
    std::wstring out;
    for (size_t i = 0; i < count; ++i) {
        if (!out.empty()) out += L'\\';
        out += parts[i];
    }
    return out;
}

SourceItem* EnsureArchiveDir(SourceItem& root, const std::wstring& archive,
                             const std::vector<std::wstring>& parts, size_t count) {
    SourceItem* parent = &root;
    for (size_t i = 0; i < count; ++i) {
        const std::wstring prefix = JoinArchiveParts(parts, i + 1);
        SourceItem* found = nullptr;
        for (auto& child : parent->children) {
            if (child.kind == SourceItem::Kind::ArchiveEntry && !child.children.empty() &&
                _wcsicmp(child.entry.c_str(), prefix.c_str()) == 0) {
                found = &child;
                break;
            }
        }
        if (!found) {
            SourceItem dir;
            dir.kind = SourceItem::Kind::ArchiveEntry;
            dir.path = archive;
            dir.entry = prefix;
            dir.checkState = 1;
            dir.expanded = true;
            parent->children.push_back(std::move(dir));
            found = &parent->children.back();
        }
        parent = found;
    }
    return parent;
}

} // namespace

void BuilderApp::AddFiles() {
    std::vector<std::wstring> paths;
    if (!PickOpenFiles(hwnd_, {{L"所有文件 (*.*)", L"*.*"}}, true, paths)) return;
    int added = 0;
    bool archiveHandled = false;
    for (const auto& path : paths) {
        if (IsArchiveName(path)) {
            archiveHandled = true;
            AddArchivePath(path);
            continue;
        }
        SourceItem item;
        item.kind = SourceItem::Kind::File;
        item.path = path;
        if (AlreadyContains(state_.sources, item)) continue;
        state_.sources.push_back(item);
        ++added;
    }
    if (added == 0) {
        if (!archiveHandled) ShowMessage(L"所选文件已在打包列表中。", L"添加文件", MB_ICONINFORMATION | MB_OK);
        return;
    }
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已添加 " + std::to_wstring(added) + L" 个文件。");
}

void BuilderApp::AddFolder() {
    std::wstring folder;
    if (!PickFolder(hwnd_, state_.outputDir, folder)) return;
    SourceItem item;
    item.kind = SourceItem::Kind::Folder;
    item.path = folder;
    if (AlreadyContains(state_.sources, item)) {
        ShowMessage(L"该文件夹已在打包列表中。", L"添加文件夹", MB_ICONINFORMATION | MB_OK);
        return;
    }
    item.checkState = 1;
    item.expanded = false;
    LoadFolderChildren(item);
    state_.sources.push_back(item);
    selectedSource_ = static_cast<int>(state_.sources.size()) - 1;
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已添加文件夹。");
}

void BuilderApp::AddArchive() {
    std::vector<std::wstring> paths;
    if (!PickOpenFiles(hwnd_,
                       {{L"压缩包与镜像 (*.zip;*.rar;*.iso;*.7z;*.tar;*.gz;*.tgz;*.bz2;*.xz;*.cab)",
                         L"*.zip;*.rar;*.iso;*.7z;*.tar;*.gz;*.tgz;*.bz2;*.xz;*.cab"},
                        {L"所有文件 (*.*)", L"*.*"}},
                       true, paths)) {
        return;
    }
    for (const auto& path : paths) AddArchivePath(path);
}

bool BuilderApp::AddArchivePath(const std::wstring& archive) {
    for (size_t i = 0; i < state_.sources.size(); ++i) {
        SourceItem& existing = state_.sources[i];
        if (existing.kind == SourceItem::Kind::Archive && _wcsicmp(existing.path.c_str(), archive.c_str()) == 0) {
            existing.expanded = true;
            selectedSource_ = static_cast<int>(i);
            RebuildUi();
            SaveState();
            SetFooterStatus(L"压缩包已在列表中，已展开。");
            return true;
        }
    }
    std::wstring error;
    if (!EnsureTools(error)) {
        ShowMessage(L"无法准备内置的 7-Zip 工具。\n\n" + error, L"读取压缩包", MB_ICONERROR | MB_OK);
        return false;
    }
    const std::wstring sevenZip = util::PathJoin(toolsDir_, L"7z.exe");
    std::vector<packed::ArchiveEntry> entries;
    bool encryptedEntries = false;
    bool needPassword = false;
    if (!packed::ListArchiveEntries(sevenZip, archive, entries, error, std::wstring(), &encryptedEntries)) {
        // Header-encrypted 7z archives cannot even be listed without the
        // password.  7-Zip asks for it on stdout, so recognise that prompt
        // (localised or English) and offer our own native password dialog.
        const bool passwordRequired =
            error.find(L"password") != std::wstring::npos ||
            error.find(L"Password") != std::wstring::npos ||
            error.find(L"PASSWORD") != std::wstring::npos ||
            error.find(L"密码") != std::wstring::npos;
        if (!passwordRequired) {
            ShowMessage(L"无法读取压缩包：\n" + archive + L"\n\n" + error, L"读取压缩包", MB_ICONERROR | MB_OK);
            return false;
        }
        needPassword = true;
    } else if (encryptedEntries) {
        needPassword = true;
    }
    // A password is held only for this unlocked archive root; it is never
    // written into the builder state file.
    std::wstring password;
    if (needPassword) {
        if (encryptedEntries) {
            const std::wstring prompt =
                L"检测到压缩包包含加密内容：\n" + archive +
                L"\n\n是否现在解锁并展开其中的文件？\n\n选择“否”将取消添加此压缩包。";
            if (MessageBoxW(hwnd_, prompt.c_str(), L"加密压缩包",
                             MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON1) != IDYES) {
                return false;
            }
        }
        for (;;) {
            std::wstring candidate;
            if (!AskArchivePassword(archive, candidate)) return false;
            std::vector<packed::ArchiveEntry> unlocked;
            std::wstring unlockError;
            bool stillEncrypted = false;
            const bool listed = packed::ListArchiveEntries(sevenZip, archive, unlocked, unlockError,
                                                           candidate, &stillEncrypted);
            bool valid = listed;
            if (valid && stillEncrypted) {
                std::wstring testError;
                valid = packed::VerifyArchivePassword(sevenZip, archive, candidate, testError);
            }
            if (valid) {
                entries = std::move(unlocked);
                password = candidate;
                break;
            }
            ShowMessage(L"密码不正确，无法解锁该压缩包。\n请重新输入正确的密码，或选择“取消”放弃添加。",
                        L"解锁失败", MB_ICONWARNING | MB_OK);
        }
    }
    SourceItem root;
    root.kind = SourceItem::Kind::Archive;
    root.path = archive;
    root.archivePassword = password;
    root.checkState = 1;
    root.expanded = true;
    int added = 0;
    for (const auto& entry : entries) {
        if (entry.isDirectory || entry.path.empty()) continue;
        std::vector<std::wstring> parts = SplitArchivePath(entry.path);
        if (parts.empty()) continue;
        SourceItem* parent = EnsureArchiveDir(root, archive, parts, parts.size() - 1);
        const std::wstring full = JoinArchiveParts(parts, parts.size());
        bool duplicate = false;
        for (const auto& child : parent->children) {
            if (child.children.empty() && _wcsicmp(child.entry.c_str(), full.c_str()) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        SourceItem leaf;
        leaf.kind = SourceItem::Kind::ArchiveEntry;
        leaf.path = archive;
        leaf.entry = full;
        leaf.checkState = 1;
        parent->children.push_back(std::move(leaf));
        ++added;
    }
    if (added == 0) {
        ShowMessage(L"压缩包中没有可添加的文件。", L"添加压缩包", MB_ICONINFORMATION | MB_OK);
        return false;
    }
    std::function<void(SourceItem&)> sortTree = [&](SourceItem& node) {
        std::sort(node.children.begin(), node.children.end(), [](const SourceItem& a, const SourceItem& b) {
            const bool ad = !a.children.empty();
            const bool bd = !b.children.empty();
            if (ad != bd) return ad;
            return _wcsicmp(SourceDisplayName(a).c_str(), SourceDisplayName(b).c_str()) < 0;
        });
        for (auto& child : node.children) if (!child.children.empty()) sortTree(child);
    };
    sortTree(root);
    RecomputeSourceCheck(root);
    state_.sources.push_back(std::move(root));
    selectedSource_ = static_cast<int>(state_.sources.size()) - 1;
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已添加压缩包（" + std::to_wstring(added) + L" 个文件），可展开勾选。");
    return true;
}

void BuilderApp::RemoveSelectedSources() {
    if (state_.sources.empty()) return;
    std::vector<bool> remove(state_.sources.size(), false);
    // The checkbox is the primary selection used by this list.  Also honour
    // the row highlighted with the mouse, so right-click -> 移除 keeps
    // working when the user has not ticked anything else.
    for (size_t i = 0; i < state_.sources.size(); ++i) {
        if (state_.sources[i].checkState != 0) remove[i] = true;
    }
    if (HWND list = Get(IDC_SRC_LIST)) {
        const int count = static_cast<int>(SendMessageW(list, LB_GETSELCOUNT, 0, 0));
        if (count > 0) {
            std::vector<int> selected(static_cast<size_t>(count), 0);
            const int got = static_cast<int>(SendMessageW(list, LB_GETSELITEMS, count,
                                                          reinterpret_cast<LPARAM>(selected.data())));
            for (int k = 0; k < got; ++k) {
                const int row = selected[static_cast<size_t>(k)];
                if (row >= 0 && row < static_cast<int>(sourceRows_.size()) && sourceRows_[static_cast<size_t>(row)].path.size() == 1) {
                    const size_t root = sourceRows_[static_cast<size_t>(row)].path[0];
                    if (root < remove.size()) remove[root] = true;
                }
            }
        }
    }
    size_t erased = 0;
    for (size_t i = state_.sources.size(); i-- > 0;) {
        if (remove[i]) {
            state_.sources.erase(state_.sources.begin() + static_cast<std::ptrdiff_t>(i));
            ++erased;
        }
    }
    if (erased == 0) {
        SetFooterStatus(L"请先勾选要移除的项目。");
        return;
    }
    selectedSource_ = -1;
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已移除 " + std::to_wstring(erased) + L" 个已勾选的来源项。");
}

void BuilderApp::SelectAllSources() {
    HWND list = Get(IDC_SRC_LIST);
    if (!list) return;
    for (auto& item : state_.sources) SetSourceCheck(item, 1);
    SaveState();
    RebuildUi();
    RefreshSourceStatus();
    if (HWND refreshed = Get(IDC_SRC_LIST)) SetFocus(refreshed);
}

void BuilderApp::ImportIcon() {
    std::vector<std::wstring> paths;
    if (!PickOpenFiles(hwnd_, {{L"图标文件 (*.ico;*.png)", L"*.ico;*.png"}, {L"所有文件 (*.*)", L"*.*"}},
                       false, paths)) {
        return;
    }
    const std::wstring path = paths[0];
    std::vector<uint8_t> raw;
    if (!util::ReadFileBytes(path, raw, 16u * 1024u * 1024u)) {
        ShowMessage(L"无法读取图标文件（最大支持 16 MB）。\n\n" + path, L"导入图标", MB_ICONERROR | MB_OK);
        return;
    }
    std::vector<uint8_t> ico;
    std::wstring error;
    if (!packed::LoadIconFileForImport(path, raw, ico, error)) {
        ShowMessage(L"无法使用该图标。\n\n" + error, L"导入图标", MB_ICONERROR | MB_OK);
        return;
    }
    state_.customIcon = std::move(ico);
    state_.customIconPath = path;
    state_.iconChoice = 2;
    if (customIconHic_) { DestroyIcon(customIconHic_); customIconHic_ = nullptr; }
    EnsureCustomIconHandle();
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已导入自定义图标（PNG 已转换为 ICO）。");
}

void BuilderApp::ClearIcon() {
    state_.customIcon.clear();
    state_.customIconPath.clear();
    state_.iconChoice = 1;
    if (customIconHic_) { DestroyIcon(customIconHic_); customIconHic_ = nullptr; }
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已恢复默认图标。");
}

void BuilderApp::AddTrigger() {
    packed::SfxTrigger trigger;
    trigger.stage = L"after";
    if (!EditTriggerDialog(trigger)) return;
    state_.sfx.triggers.push_back(trigger);
    selectedTrigger_ = static_cast<int>(state_.sfx.triggers.size()) - 1;
    RebuildUi();
    SaveState();
}

void BuilderApp::EditTriggerAt(int index) {
    if (index < 0 || index >= static_cast<int>(state_.sfx.triggers.size())) return;
    packed::SfxTrigger trigger = state_.sfx.triggers[static_cast<size_t>(index)];
    if (!EditTriggerDialog(trigger)) return;
    state_.sfx.triggers[static_cast<size_t>(index)] = trigger;
    selectedTrigger_ = index;
    RebuildUi();
    SaveState();
}

void BuilderApp::DeleteTrigger() {
    if (selectedTrigger_ < 0 || selectedTrigger_ >= static_cast<int>(state_.sfx.triggers.size())) {
        ShowMessage(L"请先选择要删除的触发命令。", L"触发", MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (!Confirm(L"确定删除选中的触发命令吗？", L"触发")) return;
    state_.sfx.triggers.erase(state_.sfx.triggers.begin() + selectedTrigger_);
    if (selectedTrigger_ >= static_cast<int>(state_.sfx.triggers.size())) {
        selectedTrigger_ = static_cast<int>(state_.sfx.triggers.size()) - 1;
    }
    RebuildUi();
    SaveState();
}

void BuilderApp::MoveTrigger(int delta) {
    if (selectedTrigger_ < 0 || selectedTrigger_ >= static_cast<int>(state_.sfx.triggers.size())) return;
    int target = selectedTrigger_ + delta;
    if (target < 0 || target >= static_cast<int>(state_.sfx.triggers.size())) return;
    std::swap(state_.sfx.triggers[static_cast<size_t>(selectedTrigger_)],
              state_.sfx.triggers[static_cast<size_t>(target)]);
    selectedTrigger_ = target;
    RebuildUi();
    SaveState();
}

void BuilderApp::PickSound() {
    std::vector<std::wstring> paths;
    if (!PickOpenFiles(hwnd_, {{L"WAV 音频 (*.wav)", L"*.wav"}, {L"所有文件 (*.*)", L"*.*"}}, false, paths)) return;
    const std::wstring path = paths[0];
    std::vector<uint8_t> bytes;
    if (!util::ReadFileBytes(path, bytes, 30u * 1024u * 1024u)) {
        ShowMessage(L"无法读取提示音文件（最大支持 30 MB）。\n\n" + path, L"选择提示音", MB_ICONERROR | MB_OK);
        return;
    }
    if (bytes.size() < 12 || memcmp(bytes.data(), "RIFF", 4) != 0 || memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        ShowMessage(L"请选择有效的 WAV 音频文件（RIFF/WAVE）。", L"选择提示音", MB_ICONERROR | MB_OK);
        return;
    }
    state_.sfx.soundBytes = std::move(bytes);
    state_.sfx.soundFileName = util::FileName(path);
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已选择提示音，并内嵌到自解压程序。");
}

void BuilderApp::ClearSound() {
    state_.sfx.soundBytes.clear();
    state_.sfx.soundFileName.clear();
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已恢复默认系统提示音。");
}

void BuilderApp::AddShortcut() {
    packed::SfxShortcut shortcut;
    bool accepted = false;
    while (EditShortcutDialog(shortcut)) {
        bool duplicate = false;
        for (const auto& existing : state_.sfx.shortcuts) {
            if (_wcsicmp(existing.name.c_str(), shortcut.name.c_str()) == 0) duplicate = true;
        }
        if (!duplicate) {
            accepted = true;
            break;
        }
        ShowMessage(L"已存在同名快捷方式，请换一个名称。", L"添加快捷方式", MB_ICONWARNING | MB_OK);
        shortcut.name.clear();
    }
    if (!accepted) return;
    state_.sfx.shortcuts.push_back(shortcut);
    selectedShortcut_ = static_cast<int>(state_.sfx.shortcuts.size()) - 1;
    RebuildUi();
    SaveState();
}

void BuilderApp::EditShortcutAt(int index) {
    if (index < 0 || index >= static_cast<int>(state_.sfx.shortcuts.size())) return;
    packed::SfxShortcut shortcut = state_.sfx.shortcuts[static_cast<size_t>(index)];
    bool accepted = false;
    while (EditShortcutDialog(shortcut)) {
        bool duplicate = false;
        for (int i = 0; i < static_cast<int>(state_.sfx.shortcuts.size()); ++i) {
            if (i == index) continue;
            if (_wcsicmp(state_.sfx.shortcuts[static_cast<size_t>(i)].name.c_str(), shortcut.name.c_str()) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            accepted = true;
            break;
        }
        ShowMessage(L"已存在同名快捷方式，请换一个名称。", L"编辑快捷方式", MB_ICONWARNING | MB_OK);
    }
    if (!accepted) return;
    state_.sfx.shortcuts[static_cast<size_t>(index)] = shortcut;
    selectedShortcut_ = index;
    RebuildUi();
    SaveState();
}

void BuilderApp::DeleteShortcut() {
    if (selectedShortcut_ < 0 || selectedShortcut_ >= static_cast<int>(state_.sfx.shortcuts.size())) {
        ShowMessage(L"请先选择要删除的快捷方式。", L"快捷方式", MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (!Confirm(L"确定删除选中的快捷方式吗？", L"快捷方式")) return;
    state_.sfx.shortcuts.erase(state_.sfx.shortcuts.begin() + selectedShortcut_);
    if (selectedShortcut_ >= static_cast<int>(state_.sfx.shortcuts.size())) {
        selectedShortcut_ = static_cast<int>(state_.sfx.shortcuts.size()) - 1;
    }
    RebuildUi();
    SaveState();
}

void BuilderApp::ImportImageFile(const std::wstring& path) {
    const int direction = std::max(0, std::min(3, imageTab_));
    if (!state_.sfx.images[static_cast<size_t>(direction)].enabled) {
        ShowMessage(L"请先勾选“启用该方向图片”，再选择图片。", L"选择图片", MB_ICONINFORMATION | MB_OK);
        RefreshAllUi();
        return;
    }
    if (path.empty()) {
        RefreshAllUi();
        return;
    }
    std::vector<uint8_t> bytes;
    if (!util::ReadFileBytes(path, bytes, 20u * 1024u * 1024u)) {
        ShowMessage(L"无法读取图片文件，或文件超过 20 MB。\n\n" + path, L"导入图片", MB_ICONERROR | MB_OK);
        RefreshAllUi();
        return;
    }
    if (!packed::ValidateImageBytes(bytes)) {
        ShowMessage(L"无法识别该图片。请选择 PNG、JPG、BMP 或 GIF 格式的图片。", L"导入图片",
                    MB_ICONERROR | MB_OK);
        RefreshAllUi();
        return;
    }
    auto& slot = state_.sfx.images[static_cast<size_t>(direction)];
    slot.enabled = true;
    slot.fileName = util::FileName(path);
    slot.sourcePath = path;
    slot.originalBytes = bytes;
    slot.imageBytes = std::move(bytes);
    if (slot.imageBytes.size() > 2u * 1024u * 1024u && !state_.sfx.optimizeImages) {
        if (Confirm(L"图片过大，是否开启优化选项？", L"图片优化")) {
            state_.sfx.optimizeImages = true;
        }
    }
    ReprocessImages();
    SaveState();
    RefreshAllUi();
    SetFooterStatus(L"已选择解压界面图片。");
}

void BuilderApp::ImportImage() {
    const int direction = std::max(0, std::min(3, imageTab_));
    if (!state_.sfx.images[static_cast<size_t>(direction)].enabled) {
        ShowMessage(L"请先勾选“启用该方向图片”，再选择图片。", L"选择图片", MB_ICONINFORMATION | MB_OK);
        return;
    }
    std::vector<std::wstring> paths;
    if (!PickOpenFiles(hwnd_,
                       {{L"界面图片 (*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff)", L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff"},
                        {L"所有文件 (*.*)", L"*.*"}},
                       false, paths)) {
        return;
    }
    ImportImageFile(paths[0]);
}

void BuilderApp::ClearImage() {
    const int direction = std::max(0, std::min(3, imageTab_));
    state_.sfx.images[static_cast<size_t>(direction)] = packed::SfxImageSlot{};
    SaveState();
    RefreshAllUi();
    SetFooterStatus(L"已清除该方向的图片。");
}

void BuilderApp::ReprocessImages() {
    const int level = std::max(0, std::min(2, state_.sfx.imageCompressLevel));
    for (int direction = 0; direction < 4; ++direction) {
        auto& slot = state_.sfx.images[static_cast<size_t>(direction)];
        if (slot.originalBytes.empty()) {
            slot.imageBytes.clear();
            continue;
        }
        if (!state_.sfx.optimizeImages) {
            slot.imageBytes = slot.originalBytes;
            continue;
        }
        std::vector<uint8_t> optimized;
        int width = 0, height = 0;
        std::wstring error;
        if (packed::OptimizeImageBytes(slot.originalBytes, slot.fileName, level,
                                       optimized, width, height, error)) {
            slot.imageBytes = std::move(optimized);
        } else {
            ShowMessage(L"图片优化失败：" + slot.fileName + L"\n" + error, L"图片优化",
                        MB_ICONWARNING | MB_OK);
        }
    }
    state_.sfx.imageBytes.clear();
    state_.sfx.imageFileName.clear();
}

void BuilderApp::ResetAll() {
    if (!Confirm(L"确定要恢复所有默认设置吗？\n\n当前源文件列表、输出路径、压缩参数、界面设置和已填写的密码都会被清空，已保存的预设不会删除。",
                 L"恢复默认")) {
        return;
    }
    BuilderState fresh;
    fresh.SetDefaults();
    state_ = std::move(fresh);
    compTab_ = 0;
    sfxSubTab_ = 0;
    stageTab_ = 0;
    selectedTrigger_ = selectedShortcut_ = -1;
    RebuildUi();
    SaveState();
    SetFooterStatus(L"已恢复默认设置。");
}

void BuilderApp::SavePreset() {
    std::wstring suggested = util::Trim(state_.baseName);
    for (wchar_t& ch : suggested) {
        if (ch < 32 || wcschr(L"<>:\"/\\|?*", ch)) ch = L'_';
    }
    while (!suggested.empty() && (suggested.back() == L'.' || suggested.back() == L' ')) suggested.pop_back();
    if (suggested.empty()) suggested = L"我的配置";

    std::wstring path;
    if (!PickSaveFile(hwnd_, {{L"Packed 预设 (*.packed.json)", L"*.packed.json"}, {L"JSON 文件 (*.json)", L"*.json"}},
                      suggested + kH7, L"json", path, presetsDir_)) {
        return;
    }
    path = util::NormalizePath(path);
    std::wstring name = util::Trim(PresetStem(util::FileName(path)));
    if (name.empty()) name = suggested;
    const std::string text = BuildPresetText(state_, name, util::NowStamp());
    if (!util::WriteTextFile(path, text)) {
        ShowMessage(L"无法保存预设文件。\n\n" + path + L"\n\n" + util::LastErrorText(), L"保存预设",
                    MB_ICONERROR | MB_OK);
        return;
    }
    RememberExternalPreset(path);
    LoadPresets();
    selectedPreset_ = -1;
    for (int i = 0; i < static_cast<int>(presets_.size()); ++i) {
        if (_wcsicmp(util::NormalizePath(presets_[static_cast<size_t>(i)].path).c_str(), path.c_str()) == 0) {
            selectedPreset_ = i;
            break;
        }
    }
    RebuildUi();
    SaveState();
    SetFooterStatus(L"预设已保存：" + name + L" · " + path);
    ShowMessage(L"配置已保存。\n\n名称：" + name + L"\n路径：" + path, L"保存预设", MB_OK | MB_ICONINFORMATION);
}

void BuilderApp::ApplyPresetSettings(const BuilderState& source, bool fromFile) {
    BuilderState mixed = source;
    mixed.sources = state_.sources;
    mixed.outputDir = state_.outputDir;
    mixed.baseName = state_.baseName;
    mixed.compression.password.clear();
    mixed.passwordConfirm.clear();
    mixed.showPassword = false;
    state_ = std::move(mixed);
    selectedTrigger_ = -1;
    selectedShortcut_ = -1;
    RebuildUi();
    SaveState();
    SetFooterStatus(fromFile ? L"已导入预设设置。" : L"已应用预设设置。");
}

void BuilderApp::ApplyPreset(int index) {
    if (index < 0 || index >= static_cast<int>(presets_.size())) {
        ShowMessage(L"请先在列表中选择一个预设。", L"应用预设", MB_ICONINFORMATION | MB_OK);
        return;
    }
    const PresetEntry& entry = presets_[static_cast<size_t>(index)];
    std::string text;
    if (!util::ReadTextFile(entry.path, text)) {
        ShowMessage(L"无法读取预设文件。\n\n" + entry.path, L"应用预设", MB_ICONERROR | MB_OK);
        return;
    }
    BuilderState temp;
    temp.SetDefaults();
    std::wstring displayName, savedAt, error;
    if (!ParsePresetText(text, entry.name, temp, displayName, savedAt, error)) {
        ShowMessage(L"预设文件无效。\n\n" + error, L"应用预设", MB_ICONERROR | MB_OK);
        return;
    }
    selectedPreset_ = index;
    ApplyPresetSettings(temp, false);
    SetFooterStatus(L"已应用预设：" + (displayName.empty() ? entry.name : displayName));
}

void BuilderApp::ImportPreset() {
    std::vector<std::wstring> paths;
    if (!PickOpenFiles(hwnd_,
                       {{L"Packed 预设 (*.packed.json;*.json)", L"*.packed.json;*.json"}, {L"所有文件 (*.*)", L"*.*"}},
                       false, paths)) {
        return;
    }
    const std::wstring path = paths[0];
    std::string text;
    if (!util::ReadTextFile(path, text)) {
        ShowMessage(L"无法读取预设文件。\n\n" + path, L"导入预设", MB_ICONERROR | MB_OK);
        return;
    }
    BuilderState temp;
    temp.SetDefaults();
    std::wstring displayName, savedAt, error;
    if (!ParsePresetText(text, PresetStem(util::FileName(path)), temp, displayName, savedAt, error)) {
        ShowMessage(L"预设文件无效。\n\n" + error, L"导入预设", MB_ICONERROR | MB_OK);
        return;
    }
    std::wstring name = util::Trim(displayName);
    if (name.empty()) name = PresetStem(util::FileName(path));
    if (BadPresetName(name)) name = L"导入的预设";
    util::EnsureDirectory(presetsDir_);
    const std::wstring target = util::PathJoin(presetsDir_, name + kH7);
    if (util::PathExists(target) && !Confirm(L"已存在同名预设，是否覆盖？", L"导入预设")) return;
    const std::string stored = BuildPresetText(temp, name, savedAt.empty() ? util::NowStamp() : savedAt);
    if (!util::WriteTextFile(target, stored)) {
        ShowMessage(L"无法写入预设文件。\n\n" + target + L"\n\n" + util::LastErrorText(), L"导入预设",
                    MB_ICONERROR | MB_OK);
        return;
    }
    LoadPresets();
    for (int i = 0; i < static_cast<int>(presets_.size()); ++i) {
        if (_wcsicmp(presets_[static_cast<size_t>(i)].path.c_str(), target.c_str()) == 0) {
            selectedPreset_ = i;
            break;
        }
    }
    RebuildUi();
    SetFooterStatus(L"已导入预设到配置列表：" + name + L"（点击“应用”使用）");
}

void BuilderApp::ExportPreset() {
    if (selectedPreset_ < 0 || selectedPreset_ >= static_cast<int>(presets_.size())) {
        ShowMessage(L"请先在列表中选择要导出的预设。", L"导出预设", MB_ICONINFORMATION | MB_OK);
        return;
    }
    const PresetEntry& entry = presets_[static_cast<size_t>(selectedPreset_)];
    std::string text;
    if (!util::ReadTextFile(entry.path, text)) {
        ShowMessage(L"无法读取预设文件。\n\n" + entry.path, L"导出预设", MB_ICONERROR | MB_OK);
        return;
    }
    std::wstring path;
    if (!PickSaveFile(hwnd_, {{L"Packed 预设 (*.packed.json)", L"*.packed.json"}, {L"JSON 文件 (*.json)", L"*.json"}},
                      entry.name + L".packed.json", L"json", path)) {
        return;
    }
    if (_wcsicmp(path.c_str(), entry.path.c_str()) == 0) {
        SetFooterStatus(L"导出位置与预设原文件相同，无需复制。");
        return;
    }
    if (!util::WriteTextFile(path, text)) {
        ShowMessage(L"无法导出预设文件。\n\n" + path + L"\n\n" + util::LastErrorText(), L"导出预设",
                    MB_ICONERROR | MB_OK);
        return;
    }
    SetFooterStatus(L"预设已导出：" + path);
}

void BuilderApp::DeletePreset() {
    if (selectedPreset_ < 0 || selectedPreset_ >= static_cast<int>(presets_.size())) {
        ShowMessage(L"请先在列表中选择要删除的预设。", L"删除预设", MB_ICONINFORMATION | MB_OK);
        return;
    }
    const PresetEntry entry = presets_[static_cast<size_t>(selectedPreset_)];
    if (!Confirm(L"确定删除预设“" + entry.name + L"”吗？此操作不会删除已生成的程序。", L"删除预设")) return;
    if (!DeleteFileW(entry.path.c_str())) {
        ShowMessage(L"无法删除预设文件。\n\n" + entry.path + L"\n\n" + util::LastErrorText(), L"删除预设",
                    MB_ICONERROR | MB_OK);
        return;
    }
    LoadPresets();
    selectedPreset_ = -1;
    RebuildUi();
    SetFooterStatus(L"已删除预设：" + entry.name);
}

void BuilderApp::OpenFolder(const std::wstring& path) {
    if (path.empty()) return;
    if (!util::IsDirectory(path)) util::EnsureDirectory(path);
    HINSTANCE result = ShellExecuteW(hwnd_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        ShowMessage(L"无法打开目录。\n\n" + path, L"Packed", MB_ICONERROR | MB_OK);
    }
}

} // namespace builder
