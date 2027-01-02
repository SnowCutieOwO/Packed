// Entry point and main window message handling for Packed's builder.
#include "app.h"
#include "ids.h"

#include "../common/resource_ids.h"
#include "../common/util.h"

#include <windowsx.h>
#include <gdiplus.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <vsstyle.h>
#include <vssym32.h>

#include <algorithm>
#include <cwctype>
#include <memory>

namespace builder {

int g_builderDpi = 96;

namespace {

const wchar_t* kMainClass = L"PackedBuilderMainWindow";
const wchar_t* kAppTitle = L"Packed - 自解压制作软件";
constexpr int kLogicalWidth = 377;
constexpr int kLogicalHeight = 343 + kContentOffsetY;

bool EnsureWritableDataDir(const std::wstring& dir) {
    if (!util::EnsureDirectory(dir)) return false;
    std::wstring probe = util::PathJoin(dir, L".write_test_" + std::to_wstring(GetCurrentProcessId()));
    if (!util::WriteFileBytes(probe, "ok", 2, true)) return false;
    DeleteFileW(probe.c_str());
    return true;
}

std::wstring FullPath(const std::wstring& raw) {
    if (raw.empty()) return raw;
    DWORD needed = GetFullPathNameW(raw.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return raw;
    std::wstring out(needed, L'\0');
    DWORD copied = GetFullPathNameW(raw.c_str(), needed, out.data(), nullptr);
    if (copied == 0) return raw;
    out.resize(copied);
    return out;
}

HICON LoadPngIconResource(HINSTANCE instance, int resourceId) {
    std::vector<uint8_t> bytes = util::LoadResourceBytes(instance, resourceId, RT_RCDATA);
    if (bytes.empty()) return nullptr;
    IStream* stream = SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size()));
    if (!stream) return nullptr;
    HICON icon = nullptr;
    {
        Gdiplus::Bitmap bitmap(stream, FALSE);
        if (bitmap.GetLastStatus() == Gdiplus::Ok) bitmap.GetHICON(&icon);
    }
    stream->Release();
    return icon;
}

HICON LoadIconFromIcoBytes(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 6) return nullptr;
    const uint16_t reserved = static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
    const uint16_t type = static_cast<uint16_t>(bytes[2] | (bytes[3] << 8));
    const uint16_t count = static_cast<uint16_t>(bytes[4] | (bytes[5] << 8));
    if (reserved != 0 || type != 1 || count == 0) return nullptr;
    int best = -1;
    int bestScore = -1;
    for (int i = 0; i < static_cast<int>(count); ++i) {
        const size_t p = 6 + static_cast<size_t>(i) * 16;
        if (p + 16 > bytes.size()) break;
        const int width = bytes[p] == 0 ? 256 : bytes[p];
        const int score = width == 32 ? 1000 : (width == 48 ? 900 : (width == 16 ? 800 : width));
        if (score > bestScore) {
            bestScore = score;
            best = i;
        }
    }
    if (best < 0) return nullptr;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const int idx = attempt == 0 ? best : 0;
        const size_t p = 6 + static_cast<size_t>(idx) * 16;
        if (p + 16 > bytes.size()) continue;
        const DWORD size = static_cast<DWORD>(bytes[p + 8] | (bytes[p + 9] << 8) |
                                              (bytes[p + 10] << 16) | (bytes[p + 11] << 24));
        const DWORD offset = static_cast<DWORD>(bytes[p + 12] | (bytes[p + 13] << 8) |
                                                (bytes[p + 14] << 16) | (bytes[p + 15] << 24));
        if (offset > bytes.size() || size == 0 || size > bytes.size() - offset) continue;
        // PNG-compressed entries (used by our bundled icon set and by many
        // modern .ico files) are not raw RT_ICON DIBs, so hand the selected
        // image to GDI+ instead of passing PNG bytes to CreateIconFromResourceEx.
        static const unsigned char kPngMagic[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        if (size >= sizeof(kPngMagic) && memcmp(bytes.data() + offset, kPngMagic, sizeof(kPngMagic)) == 0) {
            IStream* stream = SHCreateMemStream(bytes.data() + offset, static_cast<UINT>(size));
            if (stream) {
                HICON icon = nullptr;
                {
                    Gdiplus::Bitmap bitmap(stream, FALSE);
                    if (bitmap.GetLastStatus() == Gdiplus::Ok) bitmap.GetHICON(&icon);
                }
                stream->Release();
                if (icon) return icon;
            }
            continue;
        }
        HICON icon = static_cast<HICON>(CreateIconFromResourceEx(
            const_cast<BYTE*>(bytes.data() + offset), size, TRUE, 0x00030000, 32, 32, LR_DEFAULTCOLOR));
        if (icon) return icon;
    }
    return nullptr;
}

void DrawThemedCheckBox(HTHEME theme, HDC dc, const RECT& box, int checkState, bool enabled) {
    if (theme) {
        int state = CBS_UNCHECKEDNORMAL;
        if (checkState == 1) state = enabled ? CBS_CHECKEDNORMAL : CBS_CHECKEDDISABLED;
        else if (checkState == 2) state = enabled ? CBS_MIXEDNORMAL : CBS_MIXEDDISABLED;
        else if (!enabled) state = CBS_UNCHECKEDDISABLED;
        DrawThemeBackground(theme, dc, BP_CHECKBOX, state, &box, nullptr);
        return;
    }
    // Fallback for systems on the Windows Classic theme (no visual styles).
    DrawFrameControl(dc, const_cast<RECT*>(&box), DFC_BUTTON,
                     DFCS_BUTTONCHECK | (checkState == 1 ? DFCS_CHECKED : 0));
    if (checkState == 2) {
        RECT mark{box.left + S(3), box.top + S(3), box.right - S(3), box.bottom - S(3)};
        FillRect(dc, &mark, GetSysColorBrush(COLOR_BTNSHADOW));
    }
}

} // namespace

bool BuilderApp::Create(HINSTANCE instance, int nCmdShow) {
    instance_ = instance;
    Gdiplus::GdiplusStartupInput startup;
    Gdiplus::GdiplusStartup(&gdipToken_, &startup, nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES |
                                             ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &BuilderApp::MainProc;
    wc.hInstance = instance_;
    wc.lpszClassName = kMainClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(PACKED_IDI_BUILDER_ICON), IMAGE_ICON,
                                             32, 32, LR_DEFAULTCOLOR));
    wc.hIconSm = LoadPngIconResource(instance_, PACKED_IDR_BUILDER_ICON_MAIN);
    // The tab pane is a window surface.  Paint and erase it with the stock
    // COLOR_WINDOW brush so the client, the native tab pages and every group
    // box share one uniform system background.
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    // Deliberately no WS_CLIPCHILDREN: pane groups remain live child windows
    // but are hidden, and the parent must be able to erase their old pixels
    // during a persistent switch.
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT initial{0, 0, kLogicalWidth, kLogicalHeight};
    AdjustWindowRectEx(&initial, style, FALSE, 0);
    hwnd_ = CreateWindowExW(0, kMainClass, kAppTitle, style, CW_USEDEFAULT, CW_USEDEFAULT,
                            initial.right - initial.left, initial.bottom - initial.top,
                            nullptr, nullptr, instance_, this);
    if (!hwnd_) return false;
    g_builderDpi = GetDpiForWindow(hwnd_);
    if (g_builderDpi <= 0) g_builderDpi = 96;

    RECT wr{};
    GetWindowRect(hwnd_, &wr);
    int ww = S(kLogicalWidth) + (wr.right - wr.left) - kLogicalWidth;
    int wh = S(kLogicalHeight) + (wr.bottom - wr.top) - kLogicalHeight;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int wx = work.left + std::max(0L, ((work.right - work.left) - ww) / 2);
    int wy = work.top + std::max(0L, ((work.bottom - work.top) - wh) / 2);
    SetWindowPos(hwnd_, nullptr, wx, wy, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);

    state_.SetDefaults();
    CreateFonts();
    iconBig_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(PACKED_IDI_BUILDER_ICON), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    // Keep the title-bar icon at its supplied 16 px size.  Scaling the PNG
    // to SM_CXSMICON (20 px at 125%) gives the tiny outlined artwork uneven
    // stroke widths; the unpadded source stays crisp.
    iconSmall_ = LoadPngIconResource(instance_, PACKED_IDR_BUILDER_ICON_MAIN);
    // The SFX artwork is kept as RCDATA rather than a second RT_GROUP_ICON.
    // Windows uses the lowest-numbered icon group for the executable's own
    // file icon, so embedding SFX as ICON 101 made Explorer show the wrong
    // artwork while the window correctly used Packed (ICON 102).
    iconSfx_ = LoadIconFromIcoBytes(util::LoadResourceBytes(instance_, PACKED_IDR_BUILDER_ICON_SFX, RT_RCDATA));
    rowFileIcon_ = LoadPngIconResource(instance_, PACKED_IDR_BUILDER_ICON_FILE);
    rowFolderIcon_ = LoadPngIconResource(instance_, PACKED_IDR_BUILDER_ICON_FOLDER);
    rowArchiveIcon_ = LoadPngIconResource(instance_, PACKED_IDR_BUILDER_ICON_ARCHIVE);
    if (iconBig_) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig_));
    if (iconSmall_) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall_));

    InitDataDirs();
    LoadState();
    EnsureCustomIconHandle();
    LoadPresets();
    checkboxTheme_ = OpenThemeData(hwnd_, L"BUTTON");
    ShowWindow(hwnd_, nCmdShow);
    // The classic tab pane paints correctly only after the window has been
    // shown once.  Build the first page at that point rather than while the
    // top-level window is still hidden.
    RebuildUi();
    UpdateWindow(hwnd_);
    return true;
}

int BuilderApp::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (gdipToken_) {
        Gdiplus::GdiplusShutdown(gdipToken_);
        gdipToken_ = 0;
    }
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}

void BuilderApp::CreateFonts() {
    // Chinese Windows XP's dialog face.  SimSun ships with Chinese Windows and
    // is substituted with a healthy fallback on systems that do not have it.
    // Scale the font together with S() so the enlarged UI keeps the same text
    // to control proportions as the 1x reference layout.
    auto make = [&](int points, int weight) {
        return CreateFontW(-S(MulDiv(points, 96, 72)), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"SimSun");
    };
    // SimSun at this enlarged size is slightly lighter and smaller than the
    // first pass.  Non-antialiased output keeps the crisp bitmap character of
    // the original Win32 screenshots after integer scaling.
    font_ = make(8, FW_NORMAL);
    smallFont_ = make(8, FW_NORMAL);
    boldFont_ = make(8, FW_BOLD);
    titleFont_ = make(11, FW_BOLD);
    brandFont_ = make(11, FW_BOLD);
    navFont_ = make(8, FW_BOLD);
}

void BuilderApp::DeleteResources() {
    for (HWND h : controls_) {
        if (h && IsWindow(h)) DestroyWindow(h);
    }
    controls_.clear();
    ui_.clear();
    footerStatus_ = nullptr;
    for (HFONT* f : {&font_, &smallFont_, &boldFont_, &titleFont_, &brandFont_, &navFont_}) {
        if (*f) { DeleteObject(*f); *f = nullptr; }
    }
    if (iconBig_) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, 0);
    if (iconSmall_) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, 0);
    if (iconBig_) { DestroyIcon(iconBig_); iconBig_ = nullptr; }
    if (iconSmall_) { DestroyIcon(iconSmall_); iconSmall_ = nullptr; }
    if (iconSfx_) { DestroyIcon(iconSfx_); iconSfx_ = nullptr; }
    if (customIconHic_) { DestroyIcon(customIconHic_); customIconHic_ = nullptr; }
    if (rowFileIcon_) { DestroyIcon(rowFileIcon_); rowFileIcon_ = nullptr; }
    if (rowFolderIcon_) { DestroyIcon(rowFolderIcon_); rowFolderIcon_ = nullptr; }
    if (rowArchiveIcon_) { DestroyIcon(rowArchiveIcon_); rowArchiveIcon_ = nullptr; }
    if (iconImages_) { ImageList_Destroy(iconImages_); iconImages_ = nullptr; }
}

void BuilderApp::InitDataDirs() {
    std::wstring chosen;
    wchar_t envValue[32768]{};
    DWORD envLen = GetEnvironmentVariableW(L"PACKED_DATA_DIR", envValue, 32768);
    if (envLen > 0 && envLen < 32768) {
        chosen = FullPath(envValue);
        EnsureWritableDataDir(chosen);
    }
    if (chosen.empty()) {
        std::wstring portable = util::PathJoin(util::GetExeDir(), L"PackedData");
        if (EnsureWritableDataDir(portable)) {
            chosen = portable;
        } else {
            wchar_t appData[MAX_PATH]{};
            if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
                chosen = util::PathJoin(appData, L"Packed");
            } else {
                chosen = util::PathJoin(util::GetTempRoot(), L"PackedData");
            }
            EnsureWritableDataDir(chosen);
        }
    }
    dataDir_ = chosen;
    presetsDir_ = util::PathJoin(dataDir_, L"presets");
    util::EnsureDirectory(presetsDir_);
    statePath_ = util::PathJoin(dataDir_, L"state.json");
}

void BuilderApp::LoadState() {
    if (!util::PathExists(statePath_)) return;
    std::string text;
    if (!util::ReadTextFile(statePath_, text) || text.empty()) return;
    std::wstring error;
    if (!ParseStateText(text, state_, error)) {
        MessageBoxW(hwnd_, (L"未能恢复上次自动保存的设置，将使用默认设置。\n\n" + error).c_str(),
                    L"Packed", MB_ICONWARNING | MB_OK);
    }
}

bool BuilderApp::SaveState() {
    const std::string text = BuildStateText(state_);
    if (!util::WriteTextFile(statePath_, text)) {
        SetFooterStatus(L"自动保存失败 · " + dataDir_);
        return false;
    }
    SetFooterStatus(L"设置已自动保存 · " + dataDir_);
    return true;
}

bool BuilderApp::IsLibraryPresetPath(const std::wstring& path) const {
    const std::wstring normalized = util::NormalizePath(path);
    const size_t slash = normalized.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return false;
    std::wstring dir = normalized.substr(0, slash);
    std::wstring library = util::NormalizePath(presetsDir_);
    while (dir.size() > 3 && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    while (library.size() > 3 && (library.back() == L'\\' || library.back() == L'/')) library.pop_back();
    if (_wcsicmp(dir.c_str(), library.c_str()) != 0) return false;
    const std::wstring file = normalized.substr(slash + 1);
    const std::wstring suffix = L".packed.json";
    return file.size() > suffix.size() &&
           _wcsicmp(file.c_str() + file.size() - suffix.size(), suffix.c_str()) == 0;
}

void BuilderApp::SavePresetIndex() {
    std::string text;
    for (const auto& path : externalPresetPaths_) {
        text += util::WideToUtf8(util::NormalizePath(path));
        text += "\r\n";
    }
    util::WriteTextFile(util::PathJoin(dataDir_, L"preset_paths.txt"), text);
}

void BuilderApp::RememberExternalPreset(const std::wstring& path) {
    const std::wstring normalized = util::NormalizePath(path);
    if (IsLibraryPresetPath(normalized)) return;
    for (const auto& existing : externalPresetPaths_) {
        if (_wcsicmp(util::NormalizePath(existing).c_str(), normalized.c_str()) == 0) return;
    }
    externalPresetPaths_.push_back(normalized);
    SavePresetIndex();
}

void BuilderApp::LoadPresets() {
    presets_.clear();
    externalPresetPaths_.clear();

    auto fallbackName = [](const std::wstring& path) {
        std::wstring name = util::FileName(path);
        const std::wstring packed = L".packed.json";
        if (name.size() > packed.size() &&
            _wcsicmp(name.c_str() + name.size() - packed.size(), packed.c_str()) == 0) {
            name.resize(name.size() - packed.size());
        } else {
            const size_t dot = name.find_last_of(L'.');
            if (dot != std::wstring::npos && dot > 0) name.resize(dot);
        }
        return name.empty() ? std::wstring(L"我的配置") : name;
    };

    auto addEntry = [&](const std::wstring& rawPath) -> bool {
        const std::wstring path = util::NormalizePath(rawPath);
        for (const auto& existing : presets_) {
            if (_wcsicmp(util::NormalizePath(existing.path).c_str(), path.c_str()) == 0) return false;
        }
        std::string text;
        json::Value root;
        if (!util::ReadTextFile(path, text) || !json::Value::parse(text, root) || !root.isObject()) {
            return false; // not a usable preset
        }
        PresetEntry entry;
        entry.path = path;
        entry.name = fallbackName(path);
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(path.c_str(), &data);
        if (find != INVALID_HANDLE_VALUE) {
            entry.time = util::FileTimeString(data.ftLastWriteTime);
            FindClose(find);
        }
        const std::string n = root.getString("name");
        if (!n.empty()) entry.name = util::Utf8ToWide(n);
        const std::string t = root.getString("savedAt");
        if (!t.empty()) entry.time = util::Utf8ToWide(t);
        presets_.push_back(std::move(entry));
        return true;
    };

    // Built-in library: all *.packed.json files beside the application's data.
    const std::wstring pattern = util::PathJoin(presetsDir_, L"*.packed.json");
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            addEntry(util::PathJoin(presetsDir_, fd.cFileName));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }

    // Presets explicitly saved to another folder through the standard Save
    // dialog stay in the list after restart; missing/invalid entries are pruned.
    std::string indexText;
    if (util::ReadTextFile(util::PathJoin(dataDir_, L"preset_paths.txt"), indexText)) {
        size_t pos = 0;
        while (pos < indexText.size()) {
            size_t end = indexText.find('\n', pos);
            if (end == std::string::npos) end = indexText.size();
            std::string line = indexText.substr(pos, end - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::wstring path = util::Trim(util::Utf8ToWide(line));
            if (!path.empty() && !IsLibraryPresetPath(path) && addEntry(path)) {
                externalPresetPaths_.push_back(util::NormalizePath(path));
            }
            pos = end + 1;
        }
    }
    SavePresetIndex();

    std::sort(presets_.begin(), presets_.end(), [](const PresetEntry& a, const PresetEntry& b) {
        const int byName = _wcsicmp(a.name.c_str(), b.name.c_str());
        return byName != 0 ? byName < 0 : _wcsicmp(a.path.c_str(), b.path.c_str()) < 0;
    });
    selectedPreset_ = -1;
}

void BuilderApp::RefreshPresetList() {
    HWND list = Get(IDC_PRESET_LIST);
    if (!list) return;
    ListView_DeleteAllItems(list);
    for (int i = 0; i < static_cast<int>(presets_.size()); ++i) {
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = i;
        item.lParam = i;
        item.pszText = const_cast<wchar_t*>(L"");
        int row = ListView_InsertItem(list, &item);
        ListView_SetItemText(list, row, 1, const_cast<wchar_t*>(presets_[i].name.c_str()));
        ListView_SetItemText(list, row, 2, const_cast<wchar_t*>(presets_[i].path.c_str()));
        ListView_SetItemText(list, row, 3, const_cast<wchar_t*>(presets_[i].time.c_str()));
    }
    if (selectedPreset_ >= static_cast<int>(presets_.size())) selectedPreset_ = -1;
    if (selectedPreset_ >= 0) {
        ListView_SetItemState(list, selectedPreset_, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list, selectedPreset_, FALSE);
    }
}

void BuilderApp::SetFooterStatus(const std::wstring& text) {
    if (footerStatus_ && IsWindow(footerStatus_)) SetWindowTextW(footerStatus_, text.c_str());
}

void BuilderApp::ShowMessage(const std::wstring& text, const std::wstring& title, UINT flags) {
    MessageBoxW(hwnd_, text.c_str(), title.c_str(), flags);
}

bool BuilderApp::Confirm(const std::wstring& text, const std::wstring& title) {
    return MessageBoxW(hwnd_, text.c_str(), title.c_str(), MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) == IDYES;
}

bool BuilderApp::EnsureTools(std::wstring& error) {
    if (!toolsDir_.empty()) return true;
    std::wstring dir;
    if (!util::CreateUniqueTempDir(L"PackedBuilder", dir)) {
        error = L"无法创建临时工具目录：" + util::LastErrorText();
        return false;
    }
    auto fail = [&](const wchar_t* message) {
        error = message;
        util::RemoveTree(dir);
        return false;
    };

    // The builder embeds one compressed template. Its 7-Zip engine is the
    // single source of the tools too: load the unpacked template as a data
    // module and pull the compressed engine resources straight from it.
    const std::wstring templatePath = util::PathJoin(dir, L"PackedSFX.exe");
    std::vector<uint8_t> templateBytes =
        util::LoadPackedResourceBytes(instance_, PACKED_IDR_BUILDER_SFX_TEMPLATE, RT_RCDATA);
    if (templateBytes.empty()) return fail(L"内置模板资源缺失或已损坏");
    if (!util::WriteFileBytes(templatePath, templateBytes.data(), templateBytes.size(), true)) {
        return fail(L"无法释放内置的打包模板");
    }
    HMODULE templateModule = LoadLibraryExW(templatePath.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (!templateModule) return fail(L"无法读取内置模板的压缩引擎资源");
    const HINSTANCE templateInstance = reinterpret_cast<HINSTANCE>(templateModule);
    std::vector<uint8_t> exeBytes =
        util::LoadPackedResourceBytes(templateInstance, PACKED_IDR_SEVENZIP_EXE, RT_RCDATA);
    std::vector<uint8_t> dllBytes =
        util::LoadPackedResourceBytes(templateInstance, PACKED_IDR_SEVENZIP_DLL, RT_RCDATA);
    FreeLibrary(templateModule);
    if (exeBytes.empty() || dllBytes.empty()) return fail(L"内置模板的解压引擎资源缺失或已损坏");
    if (!util::WriteFileBytes(util::PathJoin(dir, L"7z.exe"), exeBytes.data(), exeBytes.size(), true) ||
        !util::WriteFileBytes(util::PathJoin(dir, L"7z.dll"), dllBytes.data(), dllBytes.size(), true)) {
        return fail(L"无法释放内置的打包工具");
    }
    toolsDir_ = dir;
    return true;
}

void BuilderApp::OnDestroy() {
    DestroyPreview();
    if (coverTimer_) {
        KillTimer(hwnd_, coverTimer_);
        coverTimer_ = 0;
    }
    if (cover_ && IsWindow(cover_)) DestroyWindow(cover_);
    cover_ = nullptr;
    if (coverBitmap_) {
        DeleteObject(coverBitmap_);
        coverBitmap_ = nullptr;
    }
    if (checkboxTheme_) {
        CloseThemeData(checkboxTheme_);
        checkboxTheme_ = nullptr;
    }
    if (!toolsDir_.empty()) {
        util::RemoveTree(toolsDir_);
        toolsDir_.clear();
    }
    DeleteResources();
    PostQuitMessage(0);
}

bool BuilderApp::EnsureCustomIconHandle() {
    if (customIconHic_) return true;
    if (state_.customIcon.empty()) return false;
    customIconHic_ = LoadIconFromIcoBytes(state_.customIcon);
    if (!customIconHic_ && !state_.customIconPath.empty()) {
        customIconHic_ = static_cast<HICON>(LoadImageW(nullptr, state_.customIconPath.c_str(), IMAGE_ICON,
                                                      32, 32, LR_LOADFROMFILE));
    }
    return customIconHic_ != nullptr;
}

LRESULT CALLBACK BuilderApp::MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    BuilderApp* app = reinterpret_cast<BuilderApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = reinterpret_cast<BuilderApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        if (app) app->hwnd_ = hwnd;
    }
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return app->HandleMessage(msg, wParam, lParam);
}

LRESULT CALLBACK BuilderApp::ListSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                               UINT_PTR id, DWORD_PTR refData) {
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        auto* app = reinterpret_cast<BuilderApp*>(refData);
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, MAKELPARAM(pt.x, pt.y));
        if (app && HIWORD(hit) == 0) {
            const int index = LOWORD(hit);
            const bool handled = (id == 1) ? app->HandleSourceRowClick(index, pt.x)
                                           : app->HandleShortcutRowClick(index, pt.x);
            if (handled) return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void BuilderApp::OnDrawItem(const DRAWITEMSTRUCT* item) {
    if (!item) return;
    if (item->CtlType == ODT_STATIC &&
        (item->CtlID == IDC_IMG_PATH || item->CtlID == IDC_IMG_PREVIEW)) {
        HDC dc = item->hDC;
        RECT rc = item->rcItem;
        FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
        const int direction = std::max(0, std::min(3, imageTab_));
        const auto& slot = state_.sfx.images[static_cast<size_t>(direction)];
        if (item->CtlID == IDC_IMG_PATH) {
            wchar_t text[1024]{};
            GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
            const bool linked = !slot.sourcePath.empty();
            const int savedMode = SetBkMode(dc, TRANSPARENT);
            const COLORREF oldColor = SetTextColor(dc, linked ? RGB(0, 102, 204) : RGB(110, 110, 110));
            HGDIOBJ oldFont = font_ ? SelectObject(dc, font_) : nullptr;
            RECT textRc = rc;
            DrawTextW(dc, text, -1, &textRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (linked) {
                SIZE extent{};
                GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &extent);
                const int width = std::min<int>(extent.cx, rc.right - rc.left);
                const int y = (rc.top + rc.bottom) / 2 + extent.cy / 2;
                HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 102, 204));
                HGDIOBJ oldPen = SelectObject(dc, pen);
                MoveToEx(dc, rc.left, y, nullptr);
                LineTo(dc, rc.left + width, y);
                SelectObject(dc, oldPen);
                DeleteObject(pen);
            }
            if (oldFont) SelectObject(dc, oldFont);
            SetTextColor(dc, oldColor);
            SetBkMode(dc, savedMode);
            return;
        }
        RECT inner{rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1};
        FillRect(dc, &inner, GetSysColorBrush(COLOR_WINDOW));
        HRGN clip = CreateRectRgn(inner.left, inner.top, inner.right, inner.bottom);
        SelectClipRgn(dc, clip);
        const bool showImage = slot.enabled && !slot.imageBytes.empty();
        if (showImage) {
            if (IStream* stream = SHCreateMemStream(slot.imageBytes.data(),
                                                    static_cast<UINT>(slot.imageBytes.size()))) {
                std::unique_ptr<Gdiplus::Bitmap> bitmap(Gdiplus::Bitmap::FromStream(stream, FALSE));
                stream->Release();
                if (bitmap && bitmap->GetLastStatus() == Gdiplus::Ok) {
                    const int iw = static_cast<int>(bitmap->GetWidth());
                    const int ih = static_cast<int>(bitmap->GetHeight());
                    if (iw > 0 && ih > 0) {
                        const int boxW = inner.right - inner.left - S(6);
                        const int boxH = inner.bottom - inner.top - S(6);
                        const double fit = std::min(static_cast<double>(boxW) / iw,
                                                    static_cast<double>(boxH) / ih);
                        const int dw = std::max(1, static_cast<int>(iw * fit));
                        const int dh = std::max(1, static_cast<int>(ih * fit));
                        const int dx = inner.left + (inner.right - inner.left - dw) / 2;
                        const int dy = inner.top + (inner.bottom - inner.top - dh) / 2;
                        Gdiplus::Graphics graphics(dc);
                        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                        graphics.DrawImage(bitmap.get(), dx, dy, dw, dh);
                    }
                }
            }
        } else {
            const COLORREF pale = RGB(247, 247, 249);
            HBRUSH base = CreateSolidBrush(pale);
            FillRect(dc, &inner, base);
            DeleteObject(base);
            HBRUSH hatch = CreateHatchBrush(HS_BDIAGONAL, RGB(222, 224, 230));
            HGDIOBJ oldBrush = SelectObject(dc, hatch);
            SetBkColor(dc, pale);
            PatBlt(dc, inner.left, inner.top, inner.right - inner.left, inner.bottom - inner.top, PATCOPY);
            SelectObject(dc, oldBrush);
            DeleteObject(hatch);
            const int cx = (inner.left + inner.right) / 2;
            const int top = inner.top + S(18);
            const int fw = S(38), fh = S(28);
            RECT frame{cx - fw / 2, top, cx + fw / 2, top + fh};
            HPEN framePen = CreatePen(PS_SOLID, std::max(1, S(1)), RGB(116, 132, 150));
            HGDIOBJ oldPen = SelectObject(dc, framePen);
            HGDIOBJ oldBrush2 = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, frame.left, frame.top, frame.right, frame.bottom);
            Ellipse(dc, frame.left + S(7), frame.top + S(5),
                    frame.left + S(14), frame.top + S(12));
            POINT mountains[5] = {
                {frame.left + S(3), frame.bottom - S(4)},
                {frame.left + S(14), frame.top + S(12)},
                {frame.left + S(21), frame.bottom - S(10)},
                {frame.left + S(27), frame.top + S(15)},
                {frame.right - S(3), frame.bottom - S(4)}
            };
            Polyline(dc, mountains, 5);
            SelectObject(dc, oldBrush2);
            SelectObject(dc, oldPen);
            DeleteObject(framePen);
            const wchar_t* caption = L"";
            if (!showImage) {
                if (slot.enabled) caption = L"请添加图片";
                else if (!slot.imageBytes.empty()) caption = L"未启用该方向";
                else caption = L"未选择图片";
            }
            RECT labelRc{inner.left + 2, top + fh + S(8), inner.right - 2, inner.bottom - 4};
            if (slot.enabled && slot.imageBytes.empty()) {
                // The editor tile mirrors the runtime's enabled-but-empty
                // placeholder: caption sits on a light label-coloured strip.
                RECT strip = labelRc;
                strip.left += S(4);
                strip.right -= S(4);
                HBRUSH stripBrush = CreateSolidBrush(RGB(231, 236, 244));
                FillRect(dc, &strip, stripBrush);
                DeleteObject(stripBrush);
            }
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(112, 120, 132));
            HGDIOBJ oldFont = smallFont_ ? SelectObject(dc, smallFont_) : nullptr;
            DrawTextW(dc, caption, -1, &labelRc,
                      DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (oldFont) SelectObject(dc, oldFont);
        }
        SelectClipRgn(dc, nullptr);
        DeleteObject(clip);
        HBRUSH border = CreateSolidBrush(RGB(132, 140, 150));
        FrameRect(dc, &rc, border);
        DeleteObject(border);
        return;
    }
    if (item->CtlType != ODT_LISTBOX) return;
    if (item->CtlID == IDC_ICON_TEXT) {
        if (item->itemID == static_cast<UINT>(-1)) return;
        HDC dc = item->hDC;
        RECT rc = item->rcItem;
        const bool selected = (item->itemState & ODS_SELECTED) != 0;
        FillRect(dc, &rc, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
        HICON icon = nullptr;
        std::wstring text;
        if (item->itemID == 0) {
            icon = iconSfx_;
            text = L"sfx.ico（纸箱图标）";
        } else if (item->itemID == 1) {
            icon = iconSmall_;
            text = L"packed.ico（默认：纸箱加纸片）";
        } else if (item->itemID == 2) {
            icon = customIconHic_ ? customIconHic_ : rowFileIcon_;
            text = state_.customIconPath.empty() ? L"自定义图标（点击“导入”选择）"
                                                 : util::FileName(state_.customIconPath);
        } else {
            return;
        }
        const int savedMode = SetBkMode(dc, TRANSPARENT);
        const COLORREF oldColor = SetTextColor(dc, selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_WINDOWTEXT));
        HGDIOBJ oldFont = font_ ? SelectObject(dc, font_) : nullptr;
        const int iconSize = S(16);
        const int left = rc.left + S(4);
        if (icon) DrawIconEx(dc, left, rc.top + ((rc.bottom - rc.top) - iconSize) / 2, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
        RECT textRc{left + iconSize + S(4), rc.top, rc.right - S(4), rc.bottom};
        DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &textRc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (oldFont) SelectObject(dc, oldFont);
        SetTextColor(dc, oldColor);
        SetBkMode(dc, savedMode);
        return;
    }
    const bool isSource = item->CtlID == IDC_SRC_LIST;
    if (!isSource && item->CtlID != IDC_SC_LIST) return;
    if (item->itemID == static_cast<UINT>(-1)) return;
    const LRESULT data = SendMessageW(item->hwndItem, LB_GETITEMDATA, item->itemID, 0);
    if (data == LB_ERR || data < 0) return;
    const size_t index = static_cast<size_t>(data);
    if (isSource ? index >= sourceRows_.size() : index >= shortcutRows_.size()) return;

    const SourceRow* source = isSource ? &sourceRows_[index] : nullptr;
    const ShortcutRow* shortcut = isSource ? nullptr : &shortcutRows_[index];
    const int depth = isSource ? source->depth : shortcut->depth;
    const bool expandable = isSource ? source->expandable : shortcut->expandable;
    const bool expanded = isSource ? source->expanded : shortcut->expanded;
    const int checkState = isSource ? source->checkState : shortcut->checkState;
    const SourceItem::Kind kind = isSource ? source->kind : shortcut->kind;
    const std::wstring& name = isSource ? source->name : shortcut->name;
    const bool selected = (item->itemState & ODS_SELECTED) != 0;

    HDC dc = item->hDC;
    RECT rc = item->rcItem;
    FillRect(dc, &rc, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    const int savedBkMode = SetBkMode(dc, TRANSPARENT);
    const COLORREF oldText = SetTextColor(dc, selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(41, 29, 29));
    HGDIOBJ oldFont = nullptr;
    if (font_) oldFont = SelectObject(dc, font_);
    const int rowHeight = rc.bottom - rc.top;
    // The supplied file/folder/archive artwork is pixel-authored at 16 px.
    // Drawing it at the native size preserves every source row and column;
    // stretching to the scaled row height made outlines look uneven.
    const int iconSize = 16;
    const int indentStep = S(30);
    const int expanderSize = S(14);
    const int iconLeft = rc.left + S(5) + depth * indentStep;
    const int expanderCenterX = iconLeft + iconSize + S(3) + expanderSize / 2;
    const int rowMidY = rc.top + rowHeight / 2;

    // Dotted tree guides.  Each expanded node has a guide below its
    // expander, and every descendant row carries its ancestors' guides and
    // a short branch to its own icon.  The final descendant of a branch
    // closes it with an elbow instead of letting the guide dangle.
    const int rowCount = isSource ? static_cast<int>(sourceRows_.size())
                                  : static_cast<int>(shortcutRows_.size());
    auto depthAtRow = [&](int row) -> int {
        return isSource ? sourceRows_[static_cast<size_t>(row)].depth
                        : shortcutRows_[static_cast<size_t>(row)].depth;
    };
    const COLORREF guideColor = selected ? RGB(196, 220, 248) : RGB(128, 128, 128);
    HPEN guidePen = CreatePen(PS_DOT, 1, guideColor);
    HGDIOBJ oldGuidePen = guidePen ? SelectObject(dc, guidePen) : nullptr;
    if (guidePen) {
        auto dottedVertical = [&](int x, int firstY, int lastY) {
            if (lastY <= firstY) return;
            MoveToEx(dc, x, firstY, nullptr);
            LineTo(dc, x, lastY);
        };
        auto dottedHorizontal = [&](int firstX, int lastX, int y) {
            if (lastX <= firstX) return;
            MoveToEx(dc, firstX, y, nullptr);
            LineTo(dc, lastX, y);
        };
        const int currentRow = static_cast<int>(index);
        for (int ancestorDepth = 0; ancestorDepth < depth; ++ancestorDepth) {
            const int guideX = expanderCenterX - (depth - ancestorDepth) * indentStep;
            bool hasLaterDescendant = false;
            for (int next = currentRow + 1; next < rowCount; ++next) {
                if (depthAtRow(next) <= ancestorDepth) break;
                hasLaterDescendant = true;
                break;
            }
            dottedVertical(guideX, rc.top, hasLaterDescendant ? rc.bottom : rowMidY);
            if (!hasLaterDescendant) {
                // Close the outer branch at the row where its subtree ends.
                const int endX = (ancestorDepth + 1 < depth) ? guideX + indentStep : iconLeft;
                dottedHorizontal(guideX, endX, rowMidY);
            }
        }
        if (depth > 0) dottedHorizontal(expanderCenterX - indentStep, iconLeft, rowMidY);
        if (expandable && expanded) {
            const int expanderTop = rc.top + (rowHeight - expanderSize) / 2;
            dottedVertical(expanderCenterX, expanderTop + expanderSize, rc.bottom);
        }
        if (oldGuidePen) SelectObject(dc, oldGuidePen);
        DeleteObject(guidePen);
    }
    int cursor = iconLeft;

    HICON icon = nullptr;
    if (kind == SourceItem::Kind::Folder || (kind == SourceItem::Kind::ArchiveEntry && expandable)) icon = rowFolderIcon_;
    else if (kind == SourceItem::Kind::Archive) icon = rowArchiveIcon_;
    else icon = rowFileIcon_;
    const int iconTop = rc.top + (rowHeight - iconSize) / 2;
    if (icon) {
        DrawIconEx(dc, cursor, iconTop, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
    } else {
        RECT marker{cursor + S(2), iconTop + S(2), cursor + iconSize - S(2), iconTop + iconSize - S(2)};
        FrameRect(dc, &marker, GetSysColorBrush(COLOR_GRAYTEXT));
    }
    cursor += iconSize + S(3);

    if (expandable) {
        const int buttonSize = S(14);
        const int buttonTop = rc.top + (rowHeight - buttonSize) / 2;
        RECT box{cursor, buttonTop, cursor + buttonSize, buttonTop + buttonSize};
        FillRect(dc, &box, GetSysColorBrush(COLOR_BTNFACE));
        FrameRect(dc, &box, GetSysColorBrush(COLOR_BTNSHADOW));
        const int midY = buttonTop + buttonSize / 2;
        const int left = cursor + S(3);
        const int right = cursor + buttonSize - S(3);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(40, 40, 40));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        MoveToEx(dc, left, midY, nullptr);
        LineTo(dc, right + 1, midY);
        if (!expanded) {
            const int midX = cursor + buttonSize / 2;
            MoveToEx(dc, midX, buttonTop + S(3), nullptr);
            LineTo(dc, midX, buttonTop + buttonSize - S(3) + 1);
        }
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        cursor += buttonSize + S(3);
    }

    // Match the native 16 px asset grid.  The 20 px fractional-DPI theme
    // glyph has soft, uneven tick strokes next to the bitmap icons.
    const int boxSize = 16;
    const int boxTop = rc.top + (rowHeight - boxSize) / 2;
    RECT check{cursor, boxTop, cursor + boxSize, boxTop + boxSize};
    DrawThemedCheckBox(checkboxTheme_, dc, check, checkState, true);
    cursor += boxSize + S(4);

    if (!isSource && shortcut->order > 0) {
        const int diameter = S(16);
        const int top = rc.top + (rowHeight - diameter) / 2;
        RECT circle{cursor, top, cursor + diameter, top + diameter};
        const COLORREF ringColor = RGB(0, 84, 166);
        HPEN pen = CreatePen(PS_SOLID, std::max(1, S(1)), ringColor);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, GetStockObject(WHITE_BRUSH)));
        Ellipse(dc, circle.left, circle.top, circle.right, circle.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        const COLORREF savedColor = SetTextColor(dc, ringColor);
        HGDIOBJ numberFont = smallFont_ ? SelectObject(dc, smallFont_) : nullptr;
        const std::wstring number = std::to_wstring(shortcut->order);
        RECT textRect = circle;
        DrawTextW(dc, number.c_str(), static_cast<int>(number.size()), &textRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (numberFont) SelectObject(dc, numberFont);
        SetTextColor(dc, selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : savedColor);
        cursor += diameter + S(4);
    }

    RECT textRect{cursor, rc.top, rc.right - S(3), rc.bottom};
    DrawTextW(dc, name.c_str(), static_cast<int>(name.size()), &textRect,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (oldFont) SelectObject(dc, oldFont);
    SetTextColor(dc, oldText);
    SetBkMode(dc, savedBkMode);
}

LRESULT BuilderApp::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCREATE:
        // DefWindowProc performs the default non-client initialisation
        // (including retaining the window title supplied to CreateWindowEx).
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    case WM_DPICHANGED: {
        SyncFromUi();
        g_builderDpi = HIWORD(wParam);
        DestroyUi();
        for (HFONT* f : {&font_, &smallFont_, &boldFont_, &titleFont_, &brandFont_, &navFont_}) {
            if (*f) { DeleteObject(*f); *f = nullptr; }
        }
        CreateFonts();
        // S() is a fixed 1.5x presentation factor, independent of monitor DPI.
        // Do not adopt the DPI-suggested rectangle, which would change the
        // requested client size on mixed-DPI desktops.
        RebuildUi();
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;
    }
    case WM_MOVE:
        // Teleport the docked sample window with the main window.  WM_MOVE is
        // delivered during the move loop as well as after a programmatic
        // move, so no animation or timer polling is required.
        if (!IsIconic(hwnd_) && preview_ && IsWindowVisible(preview_)) PositionPreviewWindow();
        return 0;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED && preview_ && IsWindowVisible(preview_)) PositionPreviewWindow();
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
        return 0;
    case WM_NOTIFY:
        OnNotify(reinterpret_cast<NMHDR*>(lParam));
        return 0;
    case WM_DRAWITEM: {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (item) OnDrawItem(item);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetBkMode(dc, OPAQUE);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetBkMode(dc, OPAQUE);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_THEMECHANGED:
        if (checkboxTheme_) CloseThemeData(checkboxTheme_);
        checkboxTheme_ = OpenThemeData(hwnd_, L"BUTTON");
        RefreshAllUi();
        return 0;
    case WM_CONTEXTMENU:
        OnContextMenu(reinterpret_cast<HWND>(wParam), GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT frame{0, 0, S(kLogicalWidth), S(kShortLogicalHeight)};
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        AdjustWindowRectEx(&frame, style, FALSE, 0);
        info->ptMinTrackSize.x = frame.right - frame.left;
        info->ptMinTrackSize.y = frame.bottom - frame.top;
        // Keep every page at one compact, fixed frame height.  Page content
        // that does not fit is reached through the << / >> sub-page buttons.
        info->ptMaxTrackSize.x = frame.right - frame.left;
        info->ptMaxTrackSize.y = frame.bottom - frame.top;
        return 0;
    }
    case WM_CLOSE:
        SyncFromUi();
        SaveState();
        DestroyWindow(hwnd_);
        return 0;
    case WM_TIMER:
        if (wParam == 0x51A1) {
            RemoveCover();
            return 0;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    case WM_DESTROY:
        hwnd_ = nullptr;
        OnDestroy();
        return 0;
    default:
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}

void BuilderApp::OnNotify(NMHDR* hdr) {
    if (!hdr) return;
    if (hdr->idFrom == IDC_MAIN_TAB && hdr->code == TCN_SELCHANGE) {
        const int newPage = TabCtrl_GetCurSel(Get(IDC_MAIN_TAB));
        if (newPage < 0 || newPage == page_) return;
        SyncFromUi();
        page_ = newPage;
        SaveState();
        RebuildUi();
        return;
    }
    if (hdr->idFrom == IDC_COMP_TAB && hdr->code == TCN_SELCHANGE) {
        SyncFromUi();
        compTab_ = TabCtrl_GetCurSel(Get(IDC_COMP_TAB));
        RebuildUi();
        return;
    }
    if (hdr->idFrom == IDC_UI_TAB && hdr->code == TCN_SELCHANGE) {
        SyncFromUi();
        stageTab_ = TabCtrl_GetCurSel(Get(IDC_UI_TAB));
        RebuildUi();
        return;
    }
    if (hdr->idFrom == IDC_IMG_TAB && hdr->code == TCN_SELCHANGE) {
        SyncFromUi();
        const int selected = TabCtrl_GetCurSel(Get(IDC_IMG_TAB));
        if (selected >= 0 && selected < 4) imageTab_ = selected;
        RefreshAllUi();
        return;
    }
    if (hdr->idFrom == IDC_PRESET_LIST && hdr->code == NM_DBLCLK) {
        HWND list = Get(IDC_PRESET_LIST);
        int sel = list ? ListView_GetNextItem(list, -1, LVNI_SELECTED) : -1;
        if (sel >= 0) {
            selectedPreset_ = sel;
            ApplyPreset(sel);
        }
        return;
    }
    if (hdr->idFrom == IDC_PRESET_LIST && hdr->code == LVN_ITEMCHANGED) {
        auto* info = reinterpret_cast<NMLISTVIEW*>(hdr);
        if ((info->uNewState & LVIS_SELECTED) && !(info->uOldState & LVIS_SELECTED)) selectedPreset_ = info->iItem;
        return;
    }
    if (hdr->idFrom == IDC_ICON_TEXT && hdr->code == LVN_ITEMCHANGED) {
        if (syncing_) return;
        auto* info = reinterpret_cast<NMLISTVIEW*>(hdr);
        if (!(info->uNewState & LVIS_SELECTED) || (info->uOldState & LVIS_SELECTED)) return;
        const int sel = info->iItem;
        if (sel == 0 || sel == 1) {
            state_.iconChoice = sel;
            SaveState();
            UpdatePreview();
        } else if (sel == 2) {
            if (state_.customIcon.empty()) {
                ImportIcon();
                if (state_.customIcon.empty()) RefreshAllUi();
            } else {
                state_.iconChoice = 2;
                SaveState();
                UpdatePreview();
            }
        }
        return;
    }
}

void BuilderApp::OnCommand(int id, int code, HWND control) {
    (void)control;
    if (code == EN_KILLFOCUS && id == IDC_IMG_PATH) {
        if (syncing_) return;
        const std::wstring typed = util::Trim(EditText(IDC_IMG_PATH));
        const auto& slot = state_.sfx.images[static_cast<size_t>(std::max(0, std::min(3, imageTab_)))];
        if (typed == slot.sourcePath || (!slot.fileName.empty() && typed == slot.fileName)) return;
        ImportImageFile(typed);
        return;
    }
    if (code == BN_CLICKED) {
        if (id == IDC_PREV) {
            SyncFromUi();
            if (page_ > 0) { --page_; SaveState(); RebuildUi(); }
            return;
        }
        if (id == IDC_NEXT) {
            SyncFromUi();
            if (page_ < 3) { ++page_; SaveState(); RebuildUi(); }
            return;
        }
        if (id == IDC_BUILD) {
            SyncFromUi();
            OnBuild();
            return;
        }
        if (id == IDC_SFX_SUB_PREV || id == IDC_SFX_SUB_NEXT) {
            SyncFromUi();
            sfxSubTab_ = (id == IDC_SFX_SUB_NEXT) ? 1 : 0;
            RebuildUi();
            return;
        }
        if (id == IDC_THEME_SUB_PREV || id == IDC_THEME_SUB_NEXT) {
            SyncFromUi();
            themeSubTab_ = (id == IDC_THEME_SUB_NEXT) ? 1 : 0;
            RefreshAllUi();
            return;
        }
        if (id == IDC_UI_THREE || id == IDC_UI_ONE) {
            SyncFromUi();
            // Owned preview windows can make the common radio control skip
            // its automatic uncheck of the other button.  The clicked choice
            // is authoritative, and RefreshAllUi normalises both marks.
            state_.sfx.oneWindow = (id == IDC_UI_ONE);
            SaveState();
            RebuildUi();
            return;
        }
        if (id == IDC_SPLIT_NONE || id == IDC_SPLIT_SIZE || id == IDC_SPLIT_COUNT ||
            id == IDC_NAME_SUFFIX || id == IDC_NAME_FILE || id == IDC_SHOW_PASS) {
            SyncFromUi();
            if (id == IDC_NAME_SUFFIX || id == IDC_NAME_FILE) {
                // Like the window-type radios, the naming pair can skip its
                // automatic uncheck after the page was refreshed in place.
                // The clicked choice is authoritative; RefreshAllUi then
                // normalises both marks.
                state_.naming = id == IDC_NAME_FILE ? packed::VolumeNaming::FileName
                                                     : packed::VolumeNaming::Suffix;
                SaveState();
            }
            RebuildUi();
            return;
        }
        // The one-window sample is a live reflection of the stage options.
        // A checkbox changes visible state immediately; no page change or
        // dummy "apply" step is required.  UpdatePreview only reads the model.
        if (id == IDC_ALLOW_PATH || id == IDC_SHOW_PROGRESS || id == IDC_SHOW_LOG) {
            SyncFromUi();
            SaveState();
            UpdatePreview();
            return;
        }
        if (id == IDC_IMG_ENABLED) {
            SyncFromUi();
            SaveState();
            RefreshAllUi();
            return;
        }
        if (id == IDC_IMG_CHOOSE) { SyncFromUi(); ImportImage(); return; }
        if (id == IDC_IMG_OPTIMIZE || id == IDC_IMG_COMPRESS_OFF ||
            id == IDC_IMG_LEVEL_SMALL ||
            id == IDC_IMG_LEVEL_MEDIUM || id == IDC_IMG_LEVEL_LARGE) {
            SyncFromUi();
            // Radio state is authoritative after a themed click.  The pair
            // stays usable after the in-place preview refresh too.
            if (id == IDC_IMG_OPTIMIZE) state_.sfx.optimizeImages = true;
            else if (id == IDC_IMG_COMPRESS_OFF) state_.sfx.optimizeImages = false;
            if (id == IDC_IMG_LEVEL_SMALL) state_.sfx.imageCompressLevel = 0;
            else if (id == IDC_IMG_LEVEL_MEDIUM) state_.sfx.imageCompressLevel = 1;
            else if (id == IDC_IMG_LEVEL_LARGE) state_.sfx.imageCompressLevel = 2;
            ReprocessImages();
            SaveState();
            RefreshAllUi();
            return;
        }
        if (id == IDC_ADD_FILES) { SyncFromUi(); AddFiles(); return; }
        if (id == IDC_ADD_FOLDER) { SyncFromUi(); AddFolder(); return; }
        if (id == IDC_ADD_ARCHIVE) { SyncFromUi(); AddArchive(); return; }
        if (id == IDC_REMOVE_SRC) { SyncFromUi(); RemoveSelectedSources(); return; }
        if (id == IDC_SELECT_ALL) { SyncFromUi(); SelectAllSources(); return; }
        if (id == IDC_IMPORT_ICON) { SyncFromUi(); ImportIcon(); return; }
        if (id == IDC_RESET_ICON) { SyncFromUi(); ClearIcon(); return; }
        if (id == IDC_BROWSE_OUT) {
            SyncFromUi();
            std::wstring folder;
            if (PickFolder(hwnd_, state_.outputDir, folder)) {
                state_.outputDir = folder;
                SetEditText(IDC_OUT_DIR, folder);
                SaveState();
                SetFooterStatus(L"已选择输出目录。");
            }
            return;
        }
        if (id == IDC_TRIG_ADD) { SyncFromUi(); AddTrigger(); return; }
        if (id == IDC_TRIG_EDIT) { SyncFromUi(); EditTriggerAt(selectedTrigger_); return; }
        if (id == IDC_TRIG_DEL) { SyncFromUi(); DeleteTrigger(); return; }
        if (id == IDC_TRIG_UP) { SyncFromUi(); MoveTrigger(-1); return; }
        if (id == IDC_TRIG_DOWN) { SyncFromUi(); MoveTrigger(1); return; }
        if (id == IDC_PICK_SOUND) { SyncFromUi(); PickSound(); return; }
        if (id == IDC_CLEAR_SOUND) { SyncFromUi(); ClearSound(); return; }
        if (id == IDC_SC_ADD) { SyncFromUi(); AddShortcut(); return; }
        if (id == IDC_SC_EDIT) { SyncFromUi(); EditShortcutAt(selectedShortcut_); return; }
        if (id == IDC_SC_DEL) { SyncFromUi(); DeleteShortcut(); return; }
        if (id == IDC_IMG_IMPORT) { SyncFromUi(); ImportImage(); return; }
        if (id == IDC_IMG_CLEAR) { SyncFromUi(); ClearImage(); return; }
        if (id == IDC_RESET_ALL) { SyncFromUi(); ResetAll(); return; }
        if (id == IDC_PRESET_SAVE) { SyncFromUi(); SavePreset(); return; }
        if (id == IDC_PRESET_APPLY) { SyncFromUi(); ApplyPreset(selectedPreset_); return; }
        if (id == IDC_PRESET_IMPORT) { SyncFromUi(); ImportPreset(); return; }
        if (id == IDC_PRESET_EXPORT) { SyncFromUi(); ExportPreset(); return; }
        if (id == IDC_PRESET_DELETE) { SyncFromUi(); DeletePreset(); return; }
        if (id == IDC_PRESET_OPEN) { SyncFromUi(); OpenFolder(presetsDir_); return; }
        if (id == IDC_OPEN_DATA) { SyncFromUi(); OpenFolder(dataDir_); return; }
        if (id == IDC_LICENSE) {
            ShellExecuteW(hwnd_, L"open", L"https://github.com/SnowCutieOwO/Packed", nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
        return;
    }
    if (id == IDC_SRC_LIST && code == LBN_SELCHANGE) {
        HWND list = Get(IDC_SRC_LIST);
        const int sel = list ? static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0)) : LB_ERR;
        if (sel != LB_ERR && sel >= 0 && sel < static_cast<int>(sourceRows_.size())) {
            selectedSource_ = static_cast<int>(sourceRows_[static_cast<size_t>(sel)].path[0]);
        }
        RefreshSourceStatus();
        return;
    }
    if (id == IDC_TRIG_LIST && code == LBN_SELCHANGE) {
        HWND list = Get(IDC_TRIG_LIST);
        const int sel = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
        if (sel != LB_ERR && sel != selectedTrigger_) {
            // Commit the argument box to the previously selected item before
            // moving to the new row.
            SendMessageW(list, LB_SETCURSEL, selectedTrigger_, 0);
            SyncFromUi();
            SendMessageW(list, LB_SETCURSEL, sel, 0);
            selectedTrigger_ = sel;
            RebuildUi();
            SaveState();
        }
        return;
    }
    if (id == IDC_TRIG_LIST && code == LBN_DBLCLK) {
        SyncFromUi();
        if (selectedTrigger_ >= 0) EditTriggerAt(selectedTrigger_);
        return;
    }
    if (id == IDC_SC_LIST && code == LBN_SELCHANGE) {
        HWND list = Get(IDC_SC_LIST);
        const int sel = list ? static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0)) : LB_ERR;
        if (sel != LB_ERR && sel >= 0 && sel < static_cast<int>(shortcutRows_.size())) {
            SyncFromUi();
            const ShortcutRow& row = shortcutRows_[static_cast<size_t>(sel)];
            selectedShortcut_ = (!row.container && row.order > 0) ? row.order - 1 : -1;
            RebuildUi();
            SaveState();
        }
        return;
    }
    if (id == IDC_SC_LIST && code == LBN_DBLCLK) {
        SyncFromUi();
        // The shortcut list now mirrors the source tree. Double-clicking an
        // enabled shortcut selects its inline name box instead of opening the
        // old free-form target editor (which could bypass the tree).
        if (selectedShortcut_ >= 0 && Get(IDC_SC_RENAME)) {
            SetFocus(Get(IDC_SC_RENAME));
            SendMessageW(Get(IDC_SC_RENAME), EM_SETSEL, 0, -1);
        }
        return;
    }
    if (id == IDC_PRESET_LIST) {
        HWND list = Get(IDC_PRESET_LIST);
        if (list) {
            int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
            selectedPreset_ = sel;
        }
    }
}

void BuilderApp::OnContextMenu(HWND source, int sx, int sy) {
    auto anchor = [&](HWND w, int& x, int& y) {
        if (x != -1 || y != -1) return;
        if (!w) w = hwnd_;
        RECT r{};
        GetWindowRect(w, &r);
        x = r.left + (r.right - r.left) / 2;
        y = r.top + (r.bottom - r.top) / 2;
    };
    auto choose = [&](HMENU menu) {
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, sx, sy, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        return cmd;
    };

    HWND srcList = Get(IDC_SRC_LIST);
    if (source == srcList) {
        SyncFromUi();
        anchor(srcList, sx, sy);
        POINT p{sx, sy};
        ScreenToClient(srcList, &p);
        const LRESULT hit = SendMessageW(srcList, LB_ITEMFROMPOINT, 0, MAKELPARAM(p.x, p.y));
        if (HIWORD(hit) == 0) {
            const int index = LOWORD(hit);
            if (index >= 0 && index < static_cast<int>(sourceRows_.size())) {
                selectedSource_ = static_cast<int>(sourceRows_[static_cast<size_t>(index)].path[0]);
                SendMessageW(srcList, LB_SETCURSEL, index, 0);
                RefreshSourceStatus();
            }
        }
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"添加文件…");
        AppendMenuW(m, MF_STRING, 2, L"添加文件夹…");
        AppendMenuW(m, MF_STRING, 3, L"从压缩包选择…");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 4, L"移除所选");
        AppendMenuW(m, MF_STRING, 5, L"全选");
        switch (choose(m)) {
        case 1: AddFiles(); break;
        case 2: AddFolder(); break;
        case 3: AddArchive(); break;
        case 4: RemoveSelectedSources(); break;
        case 5: SelectAllSources(); break;
        default: break;
        }
        return;
    }

    HWND trigList = Get(IDC_TRIG_LIST);
    if (trigList && (source == trigList || source == Get(IDC_TRIG_PARAM))) {
        anchor(source, sx, sy);
        POINT p{sx, sy};
        ScreenToClient(trigList, &p);
        const LRESULT hit = SendMessageW(trigList, LB_ITEMFROMPOINT, 0, MAKELPARAM(p.x, p.y));
        if (source == trigList && HIWORD(hit) == 0) {
            const int index = LOWORD(hit);
            if (index >= 0 && index < static_cast<int>(state_.sfx.triggers.size()) && index != selectedTrigger_) {
                SendMessageW(trigList, LB_SETCURSEL, selectedTrigger_, 0);
                SyncFromUi();
                SendMessageW(trigList, LB_SETCURSEL, index, 0);
                selectedTrigger_ = index;
                RebuildUi();
                SaveState();
            }
        } else {
            SyncFromUi();
        }
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"添加…");
        AppendMenuW(m, MF_STRING, 2, L"编辑…");
        AppendMenuW(m, MF_STRING, 3, L"删除");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 4, L"上移");
        AppendMenuW(m, MF_STRING, 5, L"下移");
        AppendMenuW(m, MF_STRING, 6, L"设为完成后“运行程序”");
        switch (choose(m)) {
        case 1: AddTrigger(); break;
        case 2: EditTriggerAt(selectedTrigger_); break;
        case 3: DeleteTrigger(); break;
        case 4: MoveTrigger(-1); break;
        case 5: MoveTrigger(1); break;
        case 6:
            if (selectedTrigger_ >= 0 && selectedTrigger_ < static_cast<int>(state_.sfx.triggers.size())) {
                state_.sfx.runProgram = state_.sfx.triggers[static_cast<size_t>(selectedTrigger_)].command;
                SaveState();
                ShowMessage(L"已设为完成后“运行程序”：\n" + state_.sfx.runProgram);
            }
            break;
        default: break;
        }
        return;
    }

    HWND shortcuts = Get(IDC_SC_LIST);
    if (shortcuts && (source == shortcuts || source == Get(IDC_SC_RENAME))) {
        anchor(source, sx, sy);
        SyncFromUi();
        POINT p{sx, sy};
        ScreenToClient(shortcuts, &p);
        const LRESULT hit = SendMessageW(shortcuts, LB_ITEMFROMPOINT, 0, MAKELPARAM(p.x, p.y));
        if (source == shortcuts && HIWORD(hit) == 0) {
            const int index = LOWORD(hit);
            if (index >= 0 && index < static_cast<int>(shortcutRows_.size())) {
                const ShortcutRow& row = shortcutRows_[static_cast<size_t>(index)];
                const int newSelected = (!row.container && row.order > 0) ? row.order - 1 : -1;
                if (newSelected != selectedShortcut_) {
                    selectedShortcut_ = newSelected;
                    RebuildUi();
                    SaveState();
                }
            }
        }
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING | (selectedShortcut_ >= 0 ? 0u : MF_GRAYED), 1, L"重命名快捷方式…");
        AppendMenuW(m, MF_STRING | (state_.sfx.shortcuts.empty() ? MF_GRAYED : 0u), 2, L"清除全部快捷方式");
        switch (choose(m)) {
        case 1:
            if (selectedShortcut_ >= 0 && selectedShortcut_ < static_cast<int>(state_.sfx.shortcuts.size())) {
                std::wstring value = state_.sfx.shortcuts[static_cast<size_t>(selectedShortcut_)].name;
                if (PromptText(L"重命名快捷方式", L"快捷方式名称：", value)) {
                    value = util::Trim(value);
                    if (!value.empty()) {
                        state_.sfx.shortcuts[static_cast<size_t>(selectedShortcut_)].name = value;
                        SaveState();
                        RebuildUi();
                    }
                }
            }
            break;
        case 2:
            if (!state_.sfx.shortcuts.empty() && Confirm(L"确定清除全部快捷方式吗？")) {
                state_.sfx.shortcuts.clear();
                selectedShortcut_ = -1;
                SaveState();
                RebuildUi();
            }
            break;
        default: break;
        }
        return;
    }

    if (page_ == 1 && sfxSubTab_ == 0 && (source == Get(IDC_ICON_TEXT) || source == Get(IDC_OUT_NAME) ||
                                          source == Get(IDC_OUT_DIR) || source == Get(IDC_BROWSE_OUT))) {
        anchor(source, sx, sy);
        SyncFromUi();
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"导入图标…");
        AppendMenuW(m, MF_STRING, 2, L"恢复默认图标");
        switch (choose(m)) {
        case 1: ImportIcon(); break;
        case 2: ClearIcon(); break;
        default: break;
        }
        return;
    }
    if (page_ == 2) {
        anchor(source == hwnd_ ? Get(IDC_UI_TAB) : source, sx, sy);
        SyncFromUi();
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"导入界面图片…");
        AppendMenuW(m, MF_STRING, 2, L"清除界面图片");
        switch (choose(m)) {
        case 1: ImportImage(); break;
        case 2: ClearImage(); break;
        default: break;
        }
        return;
    }
    if (page_ == 1 && sfxSubTab_ == 1) {
        anchor(source == hwnd_ ? Get(IDC_SC_LIST) : source, sx, sy);
        SyncFromUi();
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"选择提示音…");
        AppendMenuW(m, MF_STRING, 2, L"恢复默认系统提示音");
        switch (choose(m)) {
        case 1: PickSound(); break;
        case 2: ClearSound(); break;
        default: break;
        }
        return;
    }
    if (page_ == 3) {
        anchor(source == hwnd_ ? Get(IDC_PRESET_LIST) : source, sx, sy);
        SyncFromUi();
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"应用所选配置");
        AppendMenuW(m, MF_STRING, 2, L"删除所选配置");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 3, L"打开数据目录");
        AppendMenuW(m, MF_STRING, 4, L"恢复默认设置…");
        switch (choose(m)) {
        case 1: ApplyPreset(selectedPreset_); break;
        case 2: DeletePreset(); break;
        case 3: OpenFolder(dataDir_); break;
        case 4: ResetAll(); break;
        default: break;
        }
        return;
    }
}

} // namespace builder

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int nCmdShow) {
    builder::BuilderApp app;
    if (!app.Create(instance, nCmdShow)) return 1;
    return app.Run();
}
