#pragma once
// Packed builder application. All UI is native Win32; no external UI framework.
#include "state.h"
#include "../common/packer.h"

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace builder {

extern int g_builderDpi;
// Layout coordinates in ui.cpp start from the supplied reference window at
// 1x.  The builder is presented at 1.5x (3/2), preserving the proportions and
// stock-control details of the reference.
constexpr int kUiScaleNum = 3;
constexpr int kUiScaleDen = 2;
inline int S(int logical) {
    return (logical * kUiScaleNum + kUiScaleDen / 2) / kUiScaleDen;
}

// The former hand-drawn sidebar is replaced by a real top-docked TabControl.
// Page bodies keep their measured coordinates and move down as one block.
// The reference page body is 321 logical pixels wide.  With the stock top tab
// at x=8..369, a -11 logical offset centres the body exactly inside the pane.
constexpr int kContentOffsetX = -11;
constexpr int kContentOffsetY = 30;
// Every page keeps the same compact measured height.  Longer page content is
// split into sub-pages (see the << / >> buttons on pages 1 and 2).
constexpr int kShortLogicalHeight = 343 + kContentOffsetY;

struct SourceRow {
    std::vector<size_t> path;
    int depth = 0;
    bool expandable = false;
    bool expanded = false;
    int checkState = 1;
    SourceItem::Kind kind = SourceItem::Kind::File;
    std::wstring name;
};

struct ShortcutRow {
    std::vector<size_t> path; // path to the corresponding source-tree node
    int depth = 0;
    bool expandable = false;
    bool expanded = false;
    bool container = false;
    bool enabled = true;
    int checkState = 0;
    int order = 0;
    SourceItem::Kind kind = SourceItem::Kind::File;
    std::wstring name;
    std::wstring target;
    std::wstring parentPrefix;
};

class BuilderApp {
public:
    bool Create(HINSTANCE instance, int nCmdShow);
    int Run();

private:
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    ULONG_PTR gdipToken_ = 0;
    BuilderState state_;
    std::wstring dataDir_;
    std::wstring presetsDir_;
    std::wstring statePath_;
    std::wstring toolsDir_;
    std::vector<PresetEntry> presets_;
    // Presets saved outside the private library directory are remembered here
    // (persisted as a small line index beside state.json).
    std::vector<std::wstring> externalPresetPaths_;

    HFONT font_ = nullptr;
    HFONT smallFont_ = nullptr;
    HFONT boldFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT brandFont_ = nullptr;
    HFONT navFont_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH sideBrush_ = nullptr;
    HBRUSH whiteBrush_ = nullptr;
    HTHEME checkboxTheme_ = nullptr;
    HICON iconBig_ = nullptr;
    HICON iconSmall_ = nullptr;
    HICON iconSfx_ = nullptr;
    HICON customIconHic_ = nullptr;
    HICON rowFileIcon_ = nullptr;
    HICON rowFolderIcon_ = nullptr;
    HICON rowArchiveIcon_ = nullptr;
    HIMAGELIST iconImages_ = nullptr;

    int page_ = 0;
    int compTab_ = 0;
    int sfxSubTab_ = 0;
    int stageTab_ = 0;
    int themeSubTab_ = 0; // 0 解压步骤, 1 界面图片
    int imageTab_ = 0; // 0 上, 1 下, 2 左, 3 右
    int selectedTrigger_ = -1;
    int selectedShortcut_ = -1;
    int selectedPreset_ = -1;
    int selectedSource_ = -1;
    std::vector<SourceRow> sourceRows_;
    std::vector<ShortcutRow> shortcutRows_;
    bool syncing_ = false;
    bool rebuilding_ = false;
    bool closingAfterSave_ = false;
    std::vector<HWND> controls_;
    std::unordered_map<int, HWND> ui_;
    // Page/sub-page visibility group for each child.  All controls are built
    // once and kept alive; switching tabs only toggles groups, so no window is
    // ever destroyed or recreated during navigation.
    std::unordered_map<HWND, int> controlGroup_;
    int buildGroup_ = 0;
    HWND footerStatus_ = nullptr;
    HWND cover_ = nullptr;
    HBITMAP coverBitmap_ = nullptr;
    UINT_PTR coverTimer_ = 0;
    int pageOffsetX_ = 0;
    int pageOffsetY_ = 0;
    HWND preview_ = nullptr;
    std::vector<HWND> previewControls_;
    HFONT previewFont_ = nullptr;
    int previewDpi_ = 0;
    int previewWidth_ = 0;
    int previewHeight_ = 0;
    int previewSide_ = 0;  // +1: docked to the right, -1: docked to the left, 0: not chosen yet

    // ---- window / lifecycle (main.cpp) ----
    static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ListSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                             UINT_PTR id, DWORD_PTR refData);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void CreateFonts();
    void DeleteResources();
    void InitDataDirs();
    void LoadState();
    bool SaveState();
    void LoadPresets();
    void SavePresetIndex();
    bool IsLibraryPresetPath(const std::wstring& path) const;
    void RememberExternalPreset(const std::wstring& path);
    void RefreshPresetList();
    void SetFooterStatus(const std::wstring& text);
    void ShowMessage(const std::wstring& text, const std::wstring& title = L"Packed",
                     UINT flags = MB_OK | MB_ICONINFORMATION);
    bool Confirm(const std::wstring& text, const std::wstring& title = L"Packed");
    bool AskArchivePassword(const std::wstring& archive, std::wstring& password);
    bool EnsureCustomIconHandle();
    bool EnsureTools(std::wstring& error);
    void OnCommand(int id, int code, HWND control);
    void OnNotify(NMHDR* hdr);
    void OnContextMenu(HWND source, int screenX, int screenY);
    void OnDrawItem(const DRAWITEMSTRUCT* item);
    void OnDestroy();
    void UpdatePreview();
    void DestroyPreview();
    void RefreshPreviewContent();
    void PositionPreviewWindow();

    // ---- UI construction / reading (ui.cpp) ----
    HWND Add(int id, const wchar_t* cls, const std::wstring& text, DWORD style,
             int x, int y, int w, int h, DWORD exStyle = 0);
    HWND AddButton(int id, const std::wstring& text, int x, int y, int w, int h, bool defaultButton = false);
    HWND AddStatic(int id, const std::wstring& text, int x, int y, int w, int h, DWORD extra = 0);
    HWND AddEdit(int id, const std::wstring& text, int x, int y, int w, int h, DWORD extra = 0);
    HWND AddCheck(int id, const std::wstring& text, int x, int y, int w, int h);
    HWND AddRadio(int id, const std::wstring& text, int x, int y, int w, int h, bool groupStart);
    HWND AddCombo(int id, int x, int y, int w, int h, const std::vector<std::wstring>& items, int selected);
    HWND AddGroup(int id, const std::wstring& text, int x, int y, int w, int h);
    HWND AddTab(int id, int x, int y, int w, int h, const std::vector<std::wstring>& labels, int selected);
    HWND AddListView(int id, int x, int y, int w, int h, DWORD extra = 0);
    void ListViewAddColumn(HWND list, int index, const std::wstring& title, int width, int format = LVCFMT_LEFT);
    std::wstring ComboText(int id) const;
    std::wstring EditText(int id) const;
    void SetEditText(int id, const std::wstring& text);
    bool IsChecked(int id) const;
    HWND Get(int id) const;
    void DestroyUi();
    void RebuildUi();
    void RefreshAllUi();
    void RemoveCover();
    void ResizeForCurrentPage();
    void BuildPage0();
    void BuildPage1();
    void BuildPage2();
    void BuildPage3();
    void BuildFooter();
    void BuildCompressTab();
    void BuildSplitTab();
    void BuildEncryptTab();
    void BuildSfxConfigSubpage();
    void BuildSfxStartupSubpage();
    void BuildStageTab();
    void RefreshSourceStatus();
    void BuildSourceRows();
    void BuildShortcutRows();
    void ToggleSourceCheck(int rowIndex);
    void ToggleShortcutCheck(int rowIndex);
    bool HandleSourceRowClick(int rowIndex, int x);
    bool HandleShortcutRowClick(int rowIndex, int x);
    void SyncFromUi();

    // ---- command actions (commands.cpp, dialogs.cpp, build.cpp) ----
    void AddFiles();
    void AddFolder();
    void AddArchive();
    bool AddArchivePath(const std::wstring& archive);
    void RemoveSelectedSources();
    void SelectAllSources();
    void ImportIcon();
    void ClearIcon();
    void AddTrigger();
    void EditTriggerAt(int index);
    void DeleteTrigger();
    void MoveTrigger(int delta);
    void PickSound();
    void ClearSound();
    void AddShortcut();
    void EditShortcutAt(int index);
    void DeleteShortcut();
    void ImportImage();
    void ImportImageFile(const std::wstring& path);
    void ClearImage();
    void ReprocessImages();
    void ResetAll();
    void SavePreset();
    void ApplyPreset(int index);
    void ImportPreset();
    void ExportPreset();
    void DeletePreset();
    void OpenFolder(const std::wstring& path);
    void ApplyPresetSettings(const BuilderState& source, bool fromFile);
    void OnBuild();

    // Dialog helpers (dialogs.cpp).
    bool PromptText(const std::wstring& title, const std::wstring& label, std::wstring& value);
    bool EditTriggerDialog(packed::SfxTrigger& trigger);
    bool EditShortcutDialog(packed::SfxShortcut& shortcut);
    bool ArchiveBrowser(const std::wstring& archive, const std::vector<packed::ArchiveEntry>& entries,
                        std::vector<size_t>& selected);
    bool PickOpenFiles(HWND owner, const std::vector<std::pair<std::wstring, std::wstring>>& filters,
                       bool multi, std::vector<std::wstring>& paths);
    bool PickSaveFile(HWND owner, const std::vector<std::pair<std::wstring, std::wstring>>& filters,
                      const std::wstring& defaultName, const std::wstring& defaultExt, std::wstring& path,
                      const std::wstring& initialDir = L"");
    bool PickFolder(HWND owner, const std::wstring& initial, std::wstring& path);

    friend struct BuilderDialogAccess;
};

} // namespace builder
