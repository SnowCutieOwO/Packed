// Builder pages reconstructed from the supplied 379x382 screenshots.
// Every visible element is a stock Win32 control.  The screenshots themselves
// are never loaded, copied, painted or used as textures.  Coordinates below are
// the raw pixels measured in those screenshots; S() in app.h presents the
// complete builder at 1.5x without changing the measured proportions.
#include "app.h"
#include "ids.h"

#include "../common/util.h"

#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <functional>
#include <initializer_list>

// rpcndr.h (pulled in by the shell headers) defines `small` as a type macro.
#undef small

namespace builder {

namespace {

template <typename T>
int IndexOf(const std::vector<T>& items, const T& value) {
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        if (items[static_cast<size_t>(i)] == value) return i;
    }
    return -1;
}

std::wstring VerticalText(const std::wstring& text) {
    std::wstring out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (i) out += L'\n';
        out += text[i];
    }
    return out;
}

std::wstring TriggerArguments(const std::wstring& command) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(command.c_str(), &argc);
    if (!argv) return {};
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    LocalFree(argv);
    return args.empty() ? std::wstring() : util::FormatCommandLine(args);
}

std::wstring WithTriggerArguments(const std::wstring& oldCommand, const std::wstring& argumentText) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(oldCommand.c_str(), &argc);
    if (!argv || argc < 1) {
        if (argv) LocalFree(argv);
        return oldCommand;
    }
    std::wstring program = util::QuoteArg(argv[0]);
    LocalFree(argv);
    const std::wstring args = util::Trim(argumentText);
    return args.empty() ? program : program + L" " + args;
}

void SetTabSizes(HWND tab, std::initializer_list<int> widths, int height) {
    if (!tab) return;
    int index = 0;
    for (int w : widths) {
        SendMessageW(tab, TCM_SETITEMSIZE, static_cast<WPARAM>(index),
                     MAKELPARAM(S(w), S(height)));
        ++index;
    }
    InvalidateRect(tab, nullptr, TRUE);
}

const std::vector<std::wstring> kLevelItems = {
    L"仅存储 (0)", L"最快 (1)", L"1", L"快速 (3)", L"4", L"标准 (5)",
    L"6", L"最大 (7)", L"8", L"极限 (9)"
};
const std::vector<std::wstring> kMethodItems = {L"LZMA2", L"LZMA", L"PPMd", L"BZip2", L"Deflate", L"Copy"};
const std::vector<std::wstring> kDictionaryItems = {
    L"64k", L"256k", L"1m", L"4m", L"8m", L"16m", L"32m", L"64m", L"128m", L"256m", L"512m", L"1g"
};
const std::vector<std::wstring> kWordItems = {L"8", L"16", L"32", L"64", L"128", L"273"};
const std::vector<std::wstring> kSolidItems = {L"开启", L"关闭"};

} // namespace

// ---------------------------------------------------------------------------
// Stock control helpers.  All x/y/w/h arguments are screenshot pixels.
// ---------------------------------------------------------------------------
HWND BuilderApp::Add(int id, const wchar_t* cls, const std::wstring& text, DWORD style,
                     int x, int y, int w, int h, DWORD exStyle) {
    if (!hwnd_) return nullptr;
    HWND c = CreateWindowExW(exStyle, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style,
                             S(x + pageOffsetX_), S(y + pageOffsetY_), S(w), S(h), hwnd_,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    if (!c) return nullptr;
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    // CreateWindowEx inserts child windows below older siblings by default.
    // Group boxes are siblings too, so a tab created after its enclosing group
    // would otherwise be painted underneath that group.  Keep creation order
    // as stacking order: each new control sits above the background chrome.
    SetWindowPos(c, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    controls_.push_back(c);
    controlGroup_[c] = buildGroup_;
    if (id) ui_[id] = c;
    return c;
}

HWND BuilderApp::AddButton(int id, const std::wstring& text, int x, int y, int w, int h, bool defaultButton) {
    return Add(id, L"BUTTON", text, WS_TABSTOP | (defaultButton ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), x, y, w, h);
}

HWND BuilderApp::AddStatic(int id, const std::wstring& text, int x, int y, int w, int h, DWORD extra) {
    return Add(id, L"STATIC", text, SS_NOPREFIX | extra, x, y, w, h);
}

HWND BuilderApp::AddEdit(int id, const std::wstring& text, int x, int y, int w, int h, DWORD extra) {
    // The reference fields use a flat one-pixel RGB(122) frame, which is a
    // plain WS_BORDER edit, not the thicker WS_EX_CLIENTEDGE variant.
    // ES_AUTOHSCROLL disables soft wrapping for multiline edits, so only
    // single-line fields get horizontal scrolling.  Multiline fields (such
    // as the three prompt bodies) wrap at the control width and scroll
    // vertically when their content overflows.
    DWORD flags = WS_TABSTOP | WS_BORDER;
    if (extra & ES_MULTILINE)
        flags |= ES_AUTOVSCROLL;
    else
        flags |= ES_AUTOHSCROLL;
    return Add(id, L"EDIT", text, flags | extra, x, y, w, h);
}

HWND BuilderApp::AddCheck(int id, const std::wstring& text, int x, int y, int w, int h) {
    return Add(id, L"BUTTON", text, WS_TABSTOP | BS_AUTOCHECKBOX, x, y, w, h);
}

HWND BuilderApp::AddRadio(int id, const std::wstring& text, int x, int y, int w, int h, bool groupStart) {
    return Add(id, L"BUTTON", text, WS_TABSTOP | BS_AUTORADIOBUTTON | (groupStart ? WS_GROUP : 0), x, y, w, h);
}

HWND BuilderApp::AddCombo(int id, int x, int y, int w, int h, const std::vector<std::wstring>& items, int selected) {
    // Keep room for the popup list; CB_SETITEMHEIGHT controls the compact
    // closed height (18 screenshot pixels) independently of the drop height.
    HWND c = Add(id, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, x, y, w, h + 130);
    if (!c) return nullptr;
    for (const auto& item : items) SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
    if (selected < 0 || selected >= static_cast<int>(items.size())) selected = 0;
    if (!items.empty()) SendMessageW(c, CB_SETCURSEL, static_cast<WPARAM>(selected), 0);
    // The combo's total height is the item height plus its 6px themed frame.
    // Subtract that frame so the closed control matches the 18px reference.
    SendMessageW(c, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), static_cast<LPARAM>(std::max(1, S(h) - 6)));
    return c;
}

HWND BuilderApp::AddGroup(int id, const std::wstring& text, int x, int y, int w, int h) {
    return Add(id, L"BUTTON", text, BS_GROUPBOX, x, y, w, h);
}

// The native themed tab control paints its whole header strip with the gray
// dialog face, and leaves a two-pixel gray shadow outside the right pane
// border.  The builder's pages use the system window (white) surface, so the
// unused header strip looked like a gray band above the page and the shadow
// made the right frame twice as thick as the left.  Keep the stock control
// for all input and for the real tabs; after its own paint, clear only the
// unused area to the right of the last tab and the outside shadow.
LRESULT CALLBACK TopTabBackdropProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                    UINT_PTR, DWORD_PTR) {
    // Never let the native hot/selected paint reach the screen directly: its
    // caption is left-aligned, and the later centring pass caused a one-frame
    // jump whenever the mouse entered or left a tab.  Render the themed tab
    // into an off-screen bitmap, centre the captions there, and present the
    // finished frame in one BitBlt.  WM_ERASEBKGND is suppressed because the
    // back buffer below is always fully initialised.
    if (msg == WM_ERASEBKGND) return 1;
    if (msg != WM_PAINT) return DefSubclassProc(hwnd, msg, wParam, lParam);
    {
        PAINTSTRUCT ps{};
        HDC target = BeginPaint(hwnd, &ps);
        if (!target) return 0;
        RECT client{};
        if (!GetClientRect(hwnd, &client) ||
            client.right <= client.left || client.bottom <= client.top) {
            EndPaint(hwnd, &ps);
            return 0;
        }
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        HDC dc = CreateCompatibleDC(target);
        HBITMAP bitmap = dc ? CreateCompatibleBitmap(target, width, height) : nullptr;
        if (!dc || !bitmap) {
            if (bitmap) DeleteObject(bitmap);
            if (dc) DeleteDC(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
        // Start from the white pane surface.  WM_PRINTCLIENT then draws the
        // stock control (themed tab faces, hot/selected states, pane frame)
        // into this bitmap without touching the window DC.
        FillRect(dc, &client, GetSysColorBrush(COLOR_WINDOW));
        DefSubclassProc(hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc),
                        PRF_CLIENT | PRF_ERASEBKGND);
        const int count = TabCtrl_GetItemCount(hwnd);
        RECT last{};
        if (count > 0 && TabCtrl_GetItemRect(hwnd, count - 1, &last) &&
            last.right > 0) {
            {
                HBRUSH surface = GetSysColorBrush(COLOR_WINDOW);
                // Unused part of the header, inside the two-pixel top rule
                // and above the horizontal pane rule.
                RECT blank{last.right, 2, client.right, last.bottom};
                if (blank.right > blank.left && blank.bottom > blank.top) {
                    FillRect(dc, &blank, surface);
                }
                // The native control reserves two extra columns at the right
                // and one extra row at the bottom as an outer gray shadow.
                // Removing them leaves a single one-pixel frame like the
                // left edge.
                RECT rightShadow{client.right - 2, last.bottom, client.right, client.bottom};
                FillRect(dc, &rightShadow, surface);
                RECT bottomShadow{1, client.bottom - 1, client.right - 2, client.bottom};
                FillRect(dc, &bottomShadow, surface);

                // The stock tab control is left-aligned with a fixed inset.
                // That only looks centred while a tab happens to be almost
                // the same width as its caption ("其他" was visibly stuck to
                // the left).  Keep the native themed frame, hit testing and
                // selected/hot states, then repaint each caption centred
                // inside its own tab rectangle.
                HGDIOBJ oldFont = nullptr;
                HFONT tabFont = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
                if (tabFont) oldFont = SelectObject(dc, tabFont);
                const int savedBkMode = SetBkMode(dc, TRANSPARENT);
                const COLORREF oldTextColor = GetTextColor(dc);
                SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
                const int selected = TabCtrl_GetCurSel(hwnd);
                const int inset = std::max(3, S(2));
                for (int i = 0; i < count; ++i) {
                    RECT itemRect{};
                    if (!TabCtrl_GetItemRect(hwnd, i, &itemRect)) continue;
                    wchar_t label[128]{};
                    TCITEMW item{};
                    item.mask = TCIF_TEXT;
                    item.pszText = label;
                    item.cchTextMax = static_cast<int>(std::size(label));
                    if (!TabCtrl_GetItem(hwnd, i, &item)) continue;
                    const int sampleX = itemRect.left + inset;
                    const int sampleY = (itemRect.top + itemRect.bottom) / 2;
                    COLORREF fillColor = GetPixel(dc, sampleX, sampleY);
                    if (fillColor == CLR_INVALID) {
                        fillColor = GetSysColor(i == selected ? COLOR_WINDOW : COLOR_BTNFACE);
                    }
                    RECT clearRect{itemRect.left + inset, itemRect.top + inset,
                                   itemRect.right - inset, itemRect.bottom - inset};
                    if (clearRect.right > clearRect.left && clearRect.bottom > clearRect.top) {
                        HBRUSH fill = CreateSolidBrush(fillColor);
                        if (fill) {
                            FillRect(dc, &clearRect, fill);
                            DeleteObject(fill);
                        }
                    }
                    RECT textRect = itemRect;
                    DrawTextW(dc, label, -1, &textRect,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                SetTextColor(dc, oldTextColor);
                SetBkMode(dc, savedBkMode);
                if (oldFont) SelectObject(dc, oldFont);
            }
        }
        BitBlt(target, ps.rcPaint.left, ps.rcPaint.top,
               ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
               dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(dc, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
}

HWND BuilderApp::AddTab(int id, int x, int y, int w, int h, const std::vector<std::wstring>& labels, int selected) {
    HWND tab = Add(id, WC_TABCONTROLW, L"", WS_TABSTOP | WS_CLIPSIBLINGS, x, y, w, h);
    if (!tab) return nullptr;
    if (id == IDC_MAIN_TAB) SetWindowSubclass(tab, TopTabBackdropProc, 1, 0);
    for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<wchar_t*>(labels[static_cast<size_t>(i)].c_str());
        TabCtrl_InsertItem(tab, i, &item);
    }
    if (selected >= 0 && selected < static_cast<int>(labels.size())) TabCtrl_SetCurSel(tab, selected);
    return tab;
}

HWND BuilderApp::AddListView(int id, int x, int y, int w, int h, DWORD extra) {
    // Preset list in the screenshot has the same one-pixel RGB(122) border as
    // the edits.  Avoid the thick 3-D client edge.
    HWND list = Add(id, WC_LISTVIEWW, L"", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SHOWSELALWAYS | extra,
                    x, y, w, h);
    if (list) ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT);
    return list;
}

void BuilderApp::ListViewAddColumn(HWND list, int index, const std::wstring& title, int width, int format) {
    if (!list) return;
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
    col.fmt = format;
    col.cx = S(width);
    col.pszText = const_cast<wchar_t*>(title.c_str());
    col.iSubItem = index;
    ListView_InsertColumn(list, index, &col);
}

std::wstring BuilderApp::ComboText(int id) const {
    HWND c = Get(id);
    if (!c) return {};
    LRESULT index = SendMessageW(c, CB_GETCURSEL, 0, 0);
    if (index == CB_ERR) return {};
    // CB_GETLBTEXT needs a caller-supplied buffer.  Ask for its length first;
    // passing nullptr here is an access violation inside the combo box.
    LRESULT len = SendMessageW(c, CB_GETLBTEXTLEN, static_cast<WPARAM>(index), 0);
    if (len < 0) return {};
    std::wstring out(static_cast<size_t>(len) + 1, L'\0');
    SendMessageW(c, CB_GETLBTEXT, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(out.data()));
    out.resize(static_cast<size_t>(len));
    return out;
}

std::wstring BuilderApp::EditText(int id) const {
    HWND c = Get(id);
    if (!c) return {};
    // WM_GETTEXT also returns the selection-field text of an editable combo.
    // GetWindowTextW would return an empty string for CBS_DROPDOWN here.
    int len = static_cast<int>(SendMessageW(c, WM_GETTEXTLENGTH, 0, 0));
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len) + 1, L'\0');
    int copied = static_cast<int>(SendMessageW(c, WM_GETTEXT, static_cast<WPARAM>(len + 1),
                                               reinterpret_cast<LPARAM>(out.data())));
    out.resize(static_cast<size_t>(std::max(copied, 0)));
    return out;
}

void BuilderApp::SetEditText(int id, const std::wstring& text) {
    HWND c = Get(id);
    if (c) SetWindowTextW(c, text.c_str());
}

bool BuilderApp::IsChecked(int id) const {
    HWND c = Get(id);
    if (!c) return false;
    return Button_GetCheck(c) == BST_CHECKED;
}

HWND BuilderApp::Get(int id) const {
    auto it = ui_.find(id);
    return it == ui_.end() ? nullptr : it->second;
}

void BuilderApp::DestroyUi() {
    for (HWND h : controls_) {
        if (h && IsWindow(h)) DestroyWindow(h);
    }
    controls_.clear();
    ui_.clear();
    controlGroup_.clear();
    footerStatus_ = nullptr;
}

void BuilderApp::RemoveCover() {
    if (coverTimer_) {
        if (hwnd_) KillTimer(hwnd_, coverTimer_);
        coverTimer_ = 0;
    }
    if (cover_ && IsWindow(cover_)) DestroyWindow(cover_);
    cover_ = nullptr;
    if (coverBitmap_) {
        DeleteObject(coverBitmap_);
        coverBitmap_ = nullptr;
    }
}

// ---------------------------------------------------------------------------
// A single stock TabControl provides the primary navigation.  It is genuine
// common-control chrome, so mouse tracking, keyboard navigation, focus and
// hit-testing all come from Windows instead of an owner-drawn substitute.
// ---------------------------------------------------------------------------
void BuilderApp::RebuildUi() {
    if (!hwnd_) return;
    // Build the complete window once.  No child window is destroyed or
    // recreated while navigating: the persisted page/sub-page groups are just
    // shown or hidden inside one locked paint transaction.  This removes the
    // white flashes and the delayed repaint of the previous rebuild strategy.
    if (controls_.empty()) {
        syncing_ = true;
        pageOffsetX_ = pageOffsetY_ = 0;
        buildGroup_ = 0;
        const wchar_t* names[4] = {L"基本文件处理", L"解压程序配置", L"解压界面调整", L"其他"};
        HWND topTabs = AddTab(IDC_MAIN_TAB, 8, 4, 361, 361,
                              {names[0], names[1], names[2], names[3]}, page_);
        SetTabSizes(topTabs, {88, 88, 88, 48}, 24);
        pageOffsetX_ = kContentOffsetX;
        pageOffsetY_ = kContentOffsetY;
        buildGroup_ = 1; BuildPage0();
        BuildPage1();
        BuildPage2();
        BuildPage3();
        buildGroup_ = 0;
        BuildFooter();
        pageOffsetX_ = pageOffsetY_ = 0;
        syncing_ = false;
    }
    RefreshAllUi();
}

void BuilderApp::RefreshAllUi() {
    if (!hwnd_ || controls_.empty()) return;
    ResizeForCurrentPage();
    const bool visibleWindow = IsWindowVisible(hwnd_) && !IsIconic(hwnd_);
    // Update the whole pane while painting is locked, release the lock and
    // repaint synchronously.  With WS_CLIPCHILDREN removed from the frame the
    // erase pass also clears pixels of groups that just became hidden, while
    // the lock prevents a partially painted page from reaching the screen.
    const bool locked = visibleWindow && LockWindowUpdate(hwnd_);
    syncing_ = true;

    auto check = [&](int id, bool on) {
        if (HWND c = Get(id)) SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    auto combo = [&](int id, int index) {
        if (HWND c = Get(id)) SendMessageW(c, CB_SETCURSEL, index < 0 ? static_cast<WPARAM>(CB_ERR) : static_cast<WPARAM>(index), 0);
    };

    if (HWND tab = Get(IDC_MAIN_TAB)) TabCtrl_SetCurSel(tab, page_);
    if (HWND b = Get(IDC_PREV)) EnableWindow(b, page_ > 0);
    if (HWND b = Get(IDC_NEXT)) EnableWindow(b, page_ < 3);

    // ---- page 0: all three compression sub-tabs are persistent ------------
    const auto& c = state_.compression;
    combo(IDC_CMP_LEVEL, std::max(0, std::min(9, c.level)));
    combo(IDC_CMP_METHOD, IndexOf(kMethodItems, c.method));
    combo(IDC_CMP_DICT, IndexOf(kDictionaryItems, c.dictionary));
    combo(IDC_CMP_WORD, IndexOf(kWordItems, std::to_wstring(c.wordSize)));
    combo(IDC_CMP_SOLID, c.solid ? 0 : 1);
    if (HWND tab = Get(IDC_COMP_TAB)) TabCtrl_SetCurSel(tab, compTab_);
    SetEditText(IDC_SIZE_EDIT, state_.volumeSizeText);
    SetEditText(IDC_COUNT_EDIT, state_.volumeCountText);
    check(IDC_NAME_SUFFIX, state_.naming == packed::VolumeNaming::Suffix);
    check(IDC_NAME_FILE, state_.naming == packed::VolumeNaming::FileName);
    SetEditText(IDC_SPLIT_PREVIEW, state_.volumeNamePattern);
    if (HWND pattern = Get(IDC_SPLIT_PREVIEW)) {
        // Keep the hint in step with the naming style (and the chosen output
        // stem).  An empty field means "use the built-in naming scheme"; once
        // the user types a template it becomes the custom expansion pattern.
        std::wstring exampleBase = util::Trim(state_.baseName);
        if (exampleBase.size() > 4 &&
            _wcsicmp(exampleBase.c_str() + exampleBase.size() - 4, L".exe") == 0) {
            exampleBase.resize(exampleBase.size() - 4);
        }
        if (exampleBase.empty()) exampleBase = L"Packed";
        const std::wstring example = state_.naming == packed::VolumeNaming::Suffix
                                         ? exampleBase + L".sfx{num}"
                                         : exampleBase + L"_part{num}.sfx";
        const std::wstring hint = L"例：" + example + L"（留空使用默认）";
        SendMessageW(pattern, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(hint.c_str()));
    }
    SetEditText(IDC_PASS, c.password);
    if (HWND pass = Get(IDC_PASS)) {
        SendMessageW(pass, EM_SETPASSWORDCHAR, state_.showPassword ? 0 : 0x25CF, 0);
        InvalidateRect(pass, nullptr, TRUE);
    }
    check(IDC_SHOW_PASS, state_.showPassword);
    combo(IDC_ENC_METHOD, 0);
    check(IDC_ALLOW_PREVIEW, !c.encryptHeaders);

    // Source tree: only the list items are refreshed, never the list control.
    BuildSourceRows();
    if (HWND list = Get(IDC_SRC_LIST)) {
        int oldTop = static_cast<int>(SendMessageW(list, LB_GETTOPINDEX, 0, 0));
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < sourceRows_.size(); ++i) {
            LRESULT pos = SendMessageW(list, LB_ADDSTRING, 0, 0);
            if (pos != LB_ERR) SendMessageW(list, LB_SETITEMDATA, static_cast<WPARAM>(pos), static_cast<LPARAM>(i));
        }
        int selectRow = -1;
        for (size_t i = 0; i < sourceRows_.size(); ++i) {
            if (sourceRows_[i].path.size() == 1 && static_cast<int>(sourceRows_[i].path[0]) == selectedSource_) {
                selectRow = static_cast<int>(i);
                break;
            }
        }
        if (selectRow < 0 && !sourceRows_.empty()) {
            if (selectedSource_ >= static_cast<int>(state_.sources.size())) selectedSource_ = static_cast<int>(state_.sources.size()) - 1;
            if (selectedSource_ >= 0) {
                for (size_t i = 0; i < sourceRows_.size(); ++i) {
                    if (sourceRows_[i].path.size() == 1 && static_cast<int>(sourceRows_[i].path[0]) == selectedSource_) {
                        selectRow = static_cast<int>(i);
                        break;
                    }
                }
            }
        }
        if (selectedSource_ < 0) selectedSource_ = -1;
        SendMessageW(list, LB_SETCURSEL, selectRow == -1 ? static_cast<WPARAM>(LB_ERR) : static_cast<WPARAM>(selectRow), 0);
        if (oldTop > 0) SendMessageW(list, LB_SETTOPINDEX, std::min(oldTop, std::max(0, static_cast<int>(sourceRows_.size()) - 1)), 0);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
    }
    RefreshSourceStatus();

    // ---- page 1: both SFX sub-pages ---------------------------------------
    SetEditText(IDC_OUT_NAME, state_.baseName);
    SetEditText(IDC_OUT_DIR, state_.outputDir);
    if (HWND icons = Get(IDC_ICON_TEXT)) {
        if (state_.iconChoice == 2 && state_.customIcon.empty()) state_.iconChoice = 0;
        if (!iconImages_) {
            iconImages_ = ImageList_Create(32, 32, ILC_COLOR32 | ILC_MASK, 3, 1);
            if (iconImages_) ListView_SetImageList(icons, iconImages_, LVSIL_NORMAL);
        }
        if (iconImages_) {
            ImageList_RemoveAll(iconImages_);
            ImageList_AddIcon(iconImages_, iconSfx_ ? iconSfx_ : iconBig_);
            ImageList_AddIcon(iconImages_, iconBig_ ? iconBig_ : iconSfx_);
            HICON customDisplay = customIconHic_;
            if (!customDisplay) customDisplay = static_cast<HICON>(LoadIconW(nullptr, IDI_APPLICATION));
            ImageList_AddIcon(iconImages_, customDisplay);
        }
        const std::wstring customLabel = state_.customIconPath.empty()
            ? L"自定义图标" : util::FileName(state_.customIconPath);
        const std::wstring labels[3] = {L"sfx.ico", L"packed.ico", customLabel};
        ListView_DeleteAllItems(icons);
        // Elide a long imported file name to one desktop-tile caption.  The
        // chooser shows the file name (not its full path), just like Explorer.
        auto tileCaption = [&](const std::wstring& text) {
            HDC dc = GetDC(icons);
            if (!dc) return text;
            HGDIOBJ old = font_ ? SelectObject(dc, font_) : nullptr;
            auto width = [&](const std::wstring& s) {
                SIZE size{};
                GetTextExtentPoint32W(dc, s.c_str(), static_cast<int>(s.size()), &size);
                return size.cx;
            };
            const int limit = S(62);
            std::wstring shown = text;
            if (width(shown) > limit) {
                do { shown.pop_back(); } while (!shown.empty() && width(shown + L"…") > limit);
                shown += L"…";
            }
            if (old) SelectObject(dc, old);
            ReleaseDC(icons, dc);
            return shown;
        };
        for (int i = 0; i < 3; ++i) {
            const std::wstring label = tileCaption(labels[i]);
            wchar_t textBuf[260]{};
            wcsncpy_s(textBuf, label.c_str(), _TRUNCATE);
            LVITEMW item{};
            item.mask = LVIF_TEXT | LVIF_IMAGE;
            item.iItem = i;
            item.iImage = i;
            item.pszText = textBuf;
            ListView_InsertItem(icons, &item);
        }
        // This must be applied after the items exist; an empty list resets it.
        ListView_SetIconSpacing(icons, S(66), S(54));
        const int choice = std::max(0, std::min(2, state_.iconChoice));
        ListView_SetItemState(icons, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemState(icons, choice, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(icons, choice, FALSE);
    }
    selectedTrigger_ = std::max(-1, std::min(selectedTrigger_, static_cast<int>(state_.sfx.triggers.size()) - 1));
    if (HWND triggers = Get(IDC_TRIG_LIST)) {
        SendMessageW(triggers, WM_SETREDRAW, FALSE, 0);
        SendMessageW(triggers, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < state_.sfx.triggers.size(); ++i) {
            const auto& t = state_.sfx.triggers[i];
            std::wstring line = (t.stage == L"before" ? L"[解压前] " : L"[解压后] ") + t.command;
            LRESULT pos = SendMessageW(triggers, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
            if (static_cast<int>(i) == selectedTrigger_) SendMessageW(triggers, LB_SETCURSEL, pos, 0);
        }
        SendMessageW(triggers, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(triggers, nullptr, TRUE);
    }
    std::wstring args;
    if (selectedTrigger_ >= 0 && selectedTrigger_ < static_cast<int>(state_.sfx.triggers.size()))
        args = TriggerArguments(state_.sfx.triggers[static_cast<size_t>(selectedTrigger_)].command);
    SetEditText(IDC_TRIG_PARAM, args);

    check(IDC_OPEN_DIR, state_.sfx.openDirAfter);
    check(IDC_SOUND, state_.sfx.soundReminder);
    check(IDC_POPUP, state_.sfx.popupReminder);
    check(IDC_AUTO_EXIT, state_.sfx.autoExit);
    check(IDC_DUP_PROMPT, state_.sfx.duplicateMode == 0);
    check(IDC_DUP_OVERWRITE, state_.sfx.duplicateMode == 1);
    check(IDC_DUP_SKIP, state_.sfx.duplicateMode == 2);

    BuildShortcutRows();
    if (selectedShortcut_ >= static_cast<int>(state_.sfx.shortcuts.size())) selectedShortcut_ = static_cast<int>(state_.sfx.shortcuts.size()) - 1;
    if (selectedShortcut_ < -1) selectedShortcut_ = -1;
    if (HWND shortcuts = Get(IDC_SC_LIST)) {
        int oldTop = static_cast<int>(SendMessageW(shortcuts, LB_GETTOPINDEX, 0, 0));
        SendMessageW(shortcuts, WM_SETREDRAW, FALSE, 0);
        SendMessageW(shortcuts, LB_RESETCONTENT, 0, 0);
        int selectRow = -1;
        for (size_t i = 0; i < shortcutRows_.size(); ++i) {
            LRESULT pos = SendMessageW(shortcuts, LB_ADDSTRING, 0, 0);
            if (pos != LB_ERR) SendMessageW(shortcuts, LB_SETITEMDATA, static_cast<WPARAM>(pos), static_cast<LPARAM>(i));
            if (!shortcutRows_[i].container && shortcutRows_[i].order > 0 && shortcutRows_[i].order - 1 == selectedShortcut_)
                selectRow = static_cast<int>(i);
        }
        SendMessageW(shortcuts, LB_SETCURSEL, selectRow == -1 ? static_cast<WPARAM>(LB_ERR) : static_cast<WPARAM>(selectRow), 0);
        if (oldTop > 0) SendMessageW(shortcuts, LB_SETTOPINDEX, std::min(oldTop, std::max(0, static_cast<int>(shortcutRows_.size()) - 1)), 0);
        SendMessageW(shortcuts, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(shortcuts, nullptr, TRUE);
    }
    std::wstring rename;
    if (selectedShortcut_ >= 0 && selectedShortcut_ < static_cast<int>(state_.sfx.shortcuts.size()))
        rename = state_.sfx.shortcuts[static_cast<size_t>(selectedShortcut_)].name;
    SetEditText(IDC_SC_RENAME, rename);

    // ---- page 2: all three stages share the persistent edits ---------------
    check(IDC_UI_THREE, !state_.sfx.oneWindow);
    check(IDC_UI_ONE, state_.sfx.oneWindow);
    if (HWND tab = Get(IDC_UI_TAB)) TabCtrl_SetCurSel(tab, stageTab_);
    stageTab_ = std::max(0, std::min(2, stageTab_));
    SetEditText(IDC_STEP_TITLE, state_.sfx.steps[static_cast<size_t>(stageTab_)].title);
    SetEditText(IDC_STEP_BODY, state_.sfx.steps[static_cast<size_t>(stageTab_)].body);
    check(IDC_ALLOW_PATH, state_.sfx.allowPathSelect);
    check(IDC_SHOW_PROGRESS, state_.sfx.showProgress);
    check(IDC_SHOW_LOG, state_.sfx.showLog);

    if (HWND imageTabs = Get(IDC_IMG_TAB)) TabCtrl_SetCurSel(imageTabs, imageTab_);
    imageTab_ = std::max(0, std::min(3, imageTab_));
    const auto& imageSlot = state_.sfx.images[static_cast<size_t>(imageTab_)];
    check(IDC_IMG_ENABLED, imageSlot.enabled);
    check(IDC_IMG_OPTIMIZE, state_.sfx.optimizeImages);
    check(IDC_IMG_COMPRESS_OFF, !state_.sfx.optimizeImages);
    check(IDC_IMG_LEVEL_SMALL, state_.sfx.imageCompressLevel == 0);
    check(IDC_IMG_LEVEL_MEDIUM, state_.sfx.imageCompressLevel == 1);
    check(IDC_IMG_LEVEL_LARGE, state_.sfx.imageCompressLevel == 2);
    for (int id : {IDC_IMG_LEVEL_SMALL, IDC_IMG_LEVEL_MEDIUM, IDC_IMG_LEVEL_LARGE}) {
        if (HWND r = Get(id)) EnableWindow(r, state_.sfx.optimizeImages);
    }
    std::wstring pathText;
    if (!imageSlot.sourcePath.empty()) pathText = imageSlot.sourcePath;
    else if (!imageSlot.fileName.empty()) pathText = imageSlot.fileName;
    SetWindowTextW(Get(IDC_IMG_PATH), pathText.c_str());
    auto kb = [](size_t bytes) {
        wchar_t buf[48]{};
        if (bytes < 1024) swprintf_s(buf, L"%zu B", bytes);
        else swprintf_s(buf, L"%.1f KB", static_cast<double>(bytes) / 1024.0);
        return std::wstring(buf);
    };
    static const wchar_t* kDirections[4] = {L"上", L"下", L"左", L"右"};
    static const wchar_t* kLevelNames[3] = {L"小", L"中", L"大"};
    std::wstring info;
    if (imageSlot.imageBytes.empty() || imageSlot.fileName.empty()) {
        info = std::wstring(L"方向：") + kDirections[imageTab_];
        if (imageSlot.enabled) {
            info += L"\r\n已启用，尚未选择图片。\r\n\r\n"
                    L"解压窗口会显示“请添加图片”占位图。";
        } else {
            info += L"\r\n此方向图片未启用。\r\n\r\n"
                    L"先勾选“启用该方向图片”，再选择图片。\r\n"
                    L"未启用时不会在解压窗口显示。";
        }
    } else {
        info = std::wstring(L"方向：") + kDirections[imageTab_] + L"\r\n文件：" + imageSlot.fileName;
        info += L"\r\n原图：" + kb(imageSlot.originalBytes.empty() ? imageSlot.imageBytes.size()
                                                                  : imageSlot.originalBytes.size());
        if (state_.sfx.optimizeImages) {
            info += L"\r\n处理后：" + kb(imageSlot.imageBytes.size()) + L"（" +
                    kLevelNames[std::max(0, std::min(2, state_.sfx.imageCompressLevel))] + L"档）";
        } else {
            info += L"\r\n处理后：" + kb(imageSlot.imageBytes.size()) + L"（未压缩）";
        }
        info += imageSlot.enabled ? L"\r\n状态：将在解压窗口显示" : L"\r\n状态：已选择，暂未启用";
    }
    SetWindowTextW(Get(IDC_IMG_INFO), info.c_str());
    for (int id : {IDC_IMG_PREVIEW, IDC_IMG_PATH, IDC_IMG_INFO}) {
        if (HWND w = Get(id)) InvalidateRect(w, nullptr, TRUE);
    }

    // ---- page 3: preset list -------------------------------------------------
    RefreshPresetList();

    // Only visibility changes now; every HWND already holds its final state.
    for (HWND ctl : controls_) {
        if (!ctl || !IsWindow(ctl)) continue;
        auto it = controlGroup_.find(ctl);
        const int group = it == controlGroup_.end() ? 0 : it->second;
        bool show = false;
        switch (group) {
        case 0: show = true; break;
        case 1: show = page_ == 0; break;
        case 2: show = page_ == 0 && compTab_ == 0; break;
        case 3: show = page_ == 0 && compTab_ == 1; break;
        case 4: show = page_ == 0 && compTab_ == 2; break;
        case 5: show = page_ == 1 && sfxSubTab_ == 0; break;
        case 6: show = page_ == 1 && sfxSubTab_ == 1; break;
        case 7: show = page_ == 2 && themeSubTab_ == 0; break;
        case 8: show = page_ == 2 && themeSubTab_ == 0 && stageTab_ == 0; break;
        case 9: show = page_ == 2 && themeSubTab_ == 0 && stageTab_ == 1; break;
        case 10: show = page_ == 2 && themeSubTab_ == 0 && stageTab_ == 2; break;
        case 11: show = page_ == 3; break;
        case 13: show = page_ == 2 && themeSubTab_ == 1; break;
        case 14: show = page_ == 2; break;
        default: break;
        }
        if ((IsWindowVisible(ctl) != FALSE) != show) ShowWindow(ctl, show ? SW_SHOWNA : SW_HIDE);
    }

    syncing_ = false;
    if (visibleWindow) {
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
    }
    if (locked) LockWindowUpdate(nullptr);
    UpdatePreview();
}

void BuilderApp::BuildFooter() {
    // Shared by every page: 53x19 native push buttons at the measured spots.
    AddButton(IDC_PREV, L"上一步", 39, 307, 53, 19);
    AddButton(IDC_NEXT, L"下一步", 96, 307, 53, 19);
    AddButton(IDC_BUILD, L"开始打包", 292, 307, 68, 19);
}

void BuilderApp::ResizeForCurrentPage() {
    if (!hwnd_) return;
    RECT wr{}, cr{};
    GetWindowRect(hwnd_, &wr);
    GetClientRect(hwnd_, &cr);
    const int targetClientH = S(kShortLogicalHeight);
    if (cr.bottom - cr.top != targetClientH) {
        const int outerH = wr.bottom - wr.top + (targetClientH - (cr.bottom - cr.top));
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int y = wr.top;
        if (y + outerH > work.bottom) y = std::max(work.top, work.bottom - outerH);
        SetWindowPos(hwnd_, nullptr, wr.left, y, wr.right - wr.left, outerH,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    const int fy = 307 + kContentOffsetY;
    const struct { int id, x, w; } footers[] = {
        {IDC_PREV, 39, 53}, {IDC_NEXT, 96, 53}, {IDC_BUILD, 292, 68}
    };
    for (const auto& f : footers) {
        if (HWND b = Get(f.id)) {
            SetWindowPos(b, nullptr, S(f.x), S(fy), S(f.w), S(19), SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
}

void BuilderApp::RefreshSourceStatus() {
    HWND list = Get(IDC_SRC_LIST);
    HWND status = Get(IDC_SRC_STATUS);
    if (!list || !status) return;
    int total = 0;
    int selected = 0;
    for (const auto& item : state_.sources) CountSourceFiles(item, selected, total);
    wchar_t text[96]{};
    swprintf_s(text, L"已选 %d 项，共 %d 项", selected, total);
    SetWindowTextW(status, text);
}

namespace {
SourceItem* SourceNodeAt(std::vector<SourceItem>& roots, const std::vector<size_t>& path) {
    SourceItem* node = nullptr;
    std::vector<SourceItem>* level = &roots;
    for (size_t index : path) {
        if (!level || index >= level->size()) return nullptr;
        node = &(*level)[index];
        level = &node->children;
    }
    return node;
}

std::wstring JoinRelative(const std::wstring& prefix, const std::wstring& name) {
    if (prefix.empty()) return name;
    if (name.empty()) return prefix;
    return prefix + L"\\" + name;
}

std::wstring ShortcutTargetFor(const SourceItem& item, const std::wstring& parentPrefix) {
    if (item.kind == SourceItem::Kind::ArchiveEntry) {
        std::wstring value = item.entry;
        for (auto& c : value) if (c == L'/') c = L'\\';
        return value;
    }
    return JoinRelative(parentPrefix, SourceDisplayName(item));
}

void GatherShortcutTargets(const SourceItem& item, const std::wstring& parentPrefix,
                           std::vector<std::wstring>& out) {
    if (item.checkState == 0) return;
    if (item.kind == SourceItem::Kind::Folder) {
        const std::wstring prefix = JoinRelative(parentPrefix, SourceDisplayName(item));
        for (const auto& child : item.children) GatherShortcutTargets(child, prefix, out);
    } else if (item.kind == SourceItem::Kind::Archive) {
        for (const auto& child : item.children) GatherShortcutTargets(child, std::wstring(), out);
    } else if (item.kind == SourceItem::Kind::ArchiveEntry && !item.children.empty()) {
        for (const auto& child : item.children) GatherShortcutTargets(child, parentPrefix, out);
    } else if (item.kind == SourceItem::Kind::File || item.kind == SourceItem::Kind::ArchiveEntry) {
        if (item.checkState == 1) out.push_back(ShortcutTargetFor(item, parentPrefix));
    }
}

int ShortcutOrderOf(const std::vector<packed::SfxShortcut>& shortcuts, const std::wstring& target) {
    for (size_t i = 0; i < shortcuts.size(); ++i) {
        if (_wcsicmp(shortcuts[i].target.c_str(), target.c_str()) == 0) return static_cast<int>(i) + 1;
    }
    return 0;
}
} // namespace

void BuilderApp::BuildSourceRows() {
    sourceRows_.clear();
    std::function<void(const SourceItem&, std::vector<size_t>&, int)> walk =
        [&](const SourceItem& item, std::vector<size_t>& path, int depth) {
            SourceRow row;
            row.path = path;
            row.depth = depth;
            row.expandable = (item.kind == SourceItem::Kind::Folder || item.kind == SourceItem::Kind::Archive ||
                              (item.kind == SourceItem::Kind::ArchiveEntry && !item.children.empty())) &&
                             !item.children.empty();
            row.expanded = row.expandable && item.expanded;
            row.checkState = item.checkState;
            row.kind = item.kind;
            row.name = SourceDisplayName(item);
            sourceRows_.push_back(row);
            if (!row.expanded) return;
            for (size_t i = 0; i < item.children.size(); ++i) {
                path.push_back(i);
                walk(item.children[i], path, depth + 1);
                path.pop_back();
            }
        };
    for (size_t i = 0; i < state_.sources.size(); ++i) {
        std::vector<size_t> path = {i};
        walk(state_.sources[i], path, 0);
    }
}

void BuilderApp::BuildShortcutRows() {
    shortcutRows_.clear();
    std::function<void(const SourceItem&, std::vector<size_t>&, int, const std::wstring&)> walk =
        [&](const SourceItem& item, std::vector<size_t>& path, int depth, const std::wstring& parentPrefix) {
            if (item.checkState == 0) return;
            if (item.kind == SourceItem::Kind::Folder || item.kind == SourceItem::Kind::Archive ||
                (item.kind == SourceItem::Kind::ArchiveEntry && !item.children.empty())) {
                std::vector<std::wstring> targets;
                GatherShortcutTargets(item, parentPrefix, targets);
                if (targets.empty()) return;
                int covered = 0;
                for (const auto& target : targets) if (ShortcutOrderOf(state_.sfx.shortcuts, target) > 0) ++covered;
                ShortcutRow row;
                row.path = path;
                row.depth = depth;
                row.kind = item.kind;
                row.name = SourceDisplayName(item);
                row.container = true;
                row.expandable = !item.children.empty();
                row.expanded = item.expanded && row.expandable;
                row.parentPrefix = parentPrefix;
                row.checkState = covered == 0 ? 0 : (covered == static_cast<int>(targets.size()) ? 1 : 2);
                shortcutRows_.push_back(row);
                if (!row.expanded) return;
                const std::wstring childPrefix = item.kind == SourceItem::Kind::Folder
                                                     ? JoinRelative(parentPrefix, SourceDisplayName(item))
                                                     : parentPrefix;
                for (size_t i = 0; i < item.children.size(); ++i) {
                    path.push_back(i);
                    walk(item.children[i], path, depth + 1, childPrefix);
                    path.pop_back();
                }
                return;
            }
            if (item.checkState != 1) return;
            ShortcutRow row;
            row.path = path;
            row.depth = depth;
            row.kind = item.kind;
            row.name = SourceDisplayName(item);
            row.target = ShortcutTargetFor(item, parentPrefix);
            row.order = ShortcutOrderOf(state_.sfx.shortcuts, row.target);
            row.checkState = row.order > 0 ? 1 : 0;
            shortcutRows_.push_back(std::move(row));
        };
    for (size_t i = 0; i < state_.sources.size(); ++i) {
        std::vector<size_t> path = {i};
        walk(state_.sources[i], path, 0, std::wstring());
    }
}

void BuilderApp::ToggleSourceCheck(int rowIndex) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(sourceRows_.size())) return;
    SyncFromUi();
    const SourceRow row = sourceRows_[static_cast<size_t>(rowIndex)];
    SourceItem* node = SourceNodeAt(state_.sources, row.path);
    if (!node) return;
    SetSourceCheck(*node, node->checkState == 1 ? 0 : 1);
    for (size_t length = row.path.size(); length > 1; --length) {
        std::vector<size_t> parentPath(row.path.begin(), row.path.begin() + static_cast<ptrdiff_t>(length - 1));
        if (SourceItem* parent = SourceNodeAt(state_.sources, parentPath)) RecomputeSourceCheck(*parent);
    }
    SaveState();
    RebuildUi();
}

void BuilderApp::ToggleShortcutCheck(int rowIndex) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(shortcutRows_.size())) return;
    SyncFromUi();
    const ShortcutRow row = shortcutRows_[static_cast<size_t>(rowIndex)];
    SourceItem* node = SourceNodeAt(state_.sources, row.path);
    if (!node) return;
    if (row.container) {
        std::vector<std::wstring> targets;
        GatherShortcutTargets(*node, row.parentPrefix, targets);
        if (row.checkState == 1) {
            auto& list = state_.sfx.shortcuts;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const packed::SfxShortcut& shortcut) {
                for (const auto& target : targets) {
                    if (_wcsicmp(shortcut.target.c_str(), target.c_str()) == 0) return true;
                }
                return false;
            }), list.end());
            selectedShortcut_ = -1;
        } else {
            for (const auto& target : targets) {
                if (ShortcutOrderOf(state_.sfx.shortcuts, target) > 0) continue;
                packed::SfxShortcut shortcut;
                shortcut.target = target;
                shortcut.name = util::Stem(util::FileName(target));
                if (shortcut.name.empty()) shortcut.name = util::FileName(target);
                state_.sfx.shortcuts.push_back(std::move(shortcut));
            }
        }
    } else {
        const int order = ShortcutOrderOf(state_.sfx.shortcuts, row.target);
        if (order > 0) {
            const size_t index = static_cast<size_t>(order - 1);
            state_.sfx.shortcuts.erase(state_.sfx.shortcuts.begin() + static_cast<ptrdiff_t>(index));
            if (selectedShortcut_ == static_cast<int>(index)) selectedShortcut_ = -1;
            else if (selectedShortcut_ > static_cast<int>(index)) --selectedShortcut_;
        } else {
            packed::SfxShortcut shortcut;
            shortcut.target = row.target;
            shortcut.name = util::Stem(util::FileName(row.target));
            if (shortcut.name.empty()) shortcut.name = util::FileName(row.target);
            state_.sfx.shortcuts.push_back(std::move(shortcut));
            selectedShortcut_ = static_cast<int>(state_.sfx.shortcuts.size()) - 1;
        }
    }
    SaveState();
    RebuildUi();
}

bool BuilderApp::HandleSourceRowClick(int rowIndex, int x) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(sourceRows_.size())) return false;
    SyncFromUi();
    const SourceRow row = sourceRows_[static_cast<size_t>(rowIndex)];
    SourceItem* node = SourceNodeAt(state_.sources, row.path);
    if (!node) return false;
    int cursor = S(5) + row.depth * S(30) + 16 + S(3); // after the native 16 px icon
    if (row.expandable) {
        const int left = cursor;
        const int width = S(14);
        if (x >= left && x < left + width) {
            node->expanded = !node->expanded;
            SaveState();
            RebuildUi();
            return true;
        }
        cursor += width + S(3);
    }
    const int checkLeft = cursor;
    if (x >= checkLeft && x < checkLeft + S(18)) {
        ToggleSourceCheck(rowIndex);
        return true;
    }
    return false;
}

bool BuilderApp::HandleShortcutRowClick(int rowIndex, int x) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(shortcutRows_.size())) return false;
    SyncFromUi();
    const ShortcutRow row = shortcutRows_[static_cast<size_t>(rowIndex)];
    SourceItem* node = SourceNodeAt(state_.sources, row.path);
    if (!node) return false;
    int cursor = S(5) + row.depth * S(30) + 16 + S(3);
    if (row.expandable) {
        const int left = cursor;
        const int width = S(14);
        if (x >= left && x < left + width) {
            node->expanded = !node->expanded;
            SaveState();
            RebuildUi();
            return true;
        }
        cursor += width + S(3);
    }
    const int checkLeft = cursor;
    if (x >= checkLeft && x < checkLeft + S(18)) {
        ToggleShortcutCheck(rowIndex);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Page 0 - 基本文件处理
// ---------------------------------------------------------------------------
void BuilderApp::BuildPage0() {
    AddGroup(0, L"选择文件", 39, 8, 321, 124);
    BuildSourceRows();
    HWND list = Add(IDC_SRC_LIST, L"LISTBOX", L"",
                    WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
                    46, 32, 307, 71, WS_EX_CLIENTEDGE);
    if (list) {
        SetWindowSubclass(list, &BuilderApp::ListSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(list, LB_SETITEMHEIGHT, 0, S(19));
        for (size_t i = 0; i < sourceRows_.size(); ++i) {
            LRESULT pos = SendMessageW(list, LB_ADDSTRING, 0, 0);
            if (pos != LB_ERR) SendMessageW(list, LB_SETITEMDATA, static_cast<WPARAM>(pos), static_cast<LPARAM>(i));
        }
        if (selectedSource_ >= static_cast<int>(sourceRows_.size())) selectedSource_ = static_cast<int>(sourceRows_.size()) - 1;
        if (selectedSource_ >= 0 && list) {
            SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(selectedSource_), 0);
        }
    }
    AddButton(IDC_ADD_FILES, L"添加", 46, 106, 38, 19);
    AddButton(IDC_REMOVE_SRC, L"移除", 87, 106, 38, 19);
    AddButton(IDC_SELECT_ALL, L"全选", 128, 106, 38, 19);
    AddStatic(IDC_SRC_STATUS, L"", 200, 107, 155, 18, SS_RIGHT);
    RefreshSourceStatus();

    AddGroup(0, L"打包选项", 39, 142, 321, 157);
    // Leave four logical pixels of breathing room below the "打包选项"
    // caption.  The pane's top edge used to touch the caption glyphs.
    HWND tab = AddTab(IDC_COMP_TAB, 46, 156, 308, 89, {L"压缩参数", L"分卷压缩", L"加密压缩"}, compTab_);
    SetTabSizes(tab, {67, 65, 65}, 20);
    // Every sub-tab lives in the same window for its whole lifetime.
    buildGroup_ = 2; BuildCompressTab();
    buildGroup_ = 3; BuildSplitTab();
    buildGroup_ = 4; BuildEncryptTab();
    buildGroup_ = 1;
}

void BuilderApp::BuildCompressTab() {
    const auto& c = state_.compression;
    AddStatic(0, L"压缩等级", 56, 181, 58, 17);
    const int level = std::max(0, std::min(9, c.level));
    AddCombo(IDC_CMP_LEVEL, 114, 181, 79, 18, kLevelItems, level);
    AddStatic(0, L"压缩方法", 209, 181, 58, 17);
    AddCombo(IDC_CMP_METHOD, 268, 181, 79, 18, kMethodItems, IndexOf(kMethodItems, c.method));

    AddStatic(0, L"字典大小", 56, 202, 58, 17);
    AddCombo(IDC_CMP_DICT, 114, 202, 79, 18, kDictionaryItems, IndexOf(kDictionaryItems, c.dictionary));
    AddStatic(0, L"单词大小", 209, 202, 58, 17);
    AddCombo(IDC_CMP_WORD, 268, 202, 79, 18, kWordItems, IndexOf(kWordItems, std::to_wstring(c.wordSize)));

    AddStatic(0, L"固实数据", 55, 223, 58, 17);
    AddCombo(IDC_CMP_SOLID, 114, 223, 79, 18, kSolidItems, c.solid ? 0 : 1);
}

void BuilderApp::BuildSplitTab() {
    AddStatic(0, L"每卷大小", 55, 181, 58, 17);
    AddEdit(IDC_SIZE_EDIT, state_.volumeSizeText, 114, 181, 79, 18);
    AddStatic(0, L"分卷数量", 209, 181, 58, 17);
    AddEdit(IDC_COUNT_EDIT, state_.volumeCountText, 268, 181, 79, 18);

    AddStatic(0, L"分卷命名", 55, 201, 58, 17);
    // The two radio controls must not overlap: at 2x, the 24px UI font needs
    // the full width of "文件名区分" including the native radio glyph.
    AddRadio(IDC_NAME_SUFFIX, L"后缀区分", 163, 202, 88, 19, true);
    AddRadio(IDC_NAME_FILE, L"文件名区分", 254, 202, 92, 19, false);
    if (state_.naming == packed::VolumeNaming::Suffix)
        SendMessageW(Get(IDC_NAME_SUFFIX), BM_SETCHECK, BST_CHECKED, 0);
    else
        SendMessageW(Get(IDC_NAME_FILE), BM_SETCHECK, BST_CHECKED, 0);

    // Freely editable per-volume filename pattern.  {num} is expanded by the
    // backend; when it is omitted the selected naming style appends the
    // default counter automatically.
    HWND pattern = AddEdit(IDC_SPLIT_PREVIEW, state_.volumeNamePattern, 51, 222, 296, 18, ES_AUTOHSCROLL);
    if (pattern) {
        SendMessageW(pattern, EM_SETLIMITTEXT, 200, 0);
        SendMessageW(pattern, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"例：Packed.sfx{num}（留空使用默认）"));
    }
}

void BuilderApp::BuildEncryptTab() {
    AddStatic(0, L"压缩密码", 55, 181, 58, 17);
    HWND pass = AddEdit(IDC_PASS, state_.compression.password, 114, 181, 149, 18, ES_PASSWORD);
    if (pass && state_.showPassword) SendMessageW(pass, EM_SETPASSWORDCHAR, 0, 0);

    // Keep both checkboxes inside the tab pane's right border.
    HWND show = AddCheck(IDC_SHOW_PASS, L"显示密码", 268, 181, 78, 18);
    if (show && state_.showPassword) SendMessageW(show, BM_SETCHECK, BST_CHECKED, 0);

    AddStatic(0, L"加密方式", 55, 202, 58, 17);
    AddCombo(IDC_ENC_METHOD, 114, 202, 149, 18, {L"AES-256"}, 0);

    HWND preview = AddCheck(IDC_ALLOW_PREVIEW, L"允许预览", 268, 202, 78, 18);
    if (preview && !state_.compression.encryptHeaders) SendMessageW(preview, BM_SETCHECK, BST_CHECKED, 0);
}

// ---------------------------------------------------------------------------
// Page 1 - 解压程序配置 (sub-page switches are the small << / >> buttons)
// ---------------------------------------------------------------------------
void BuilderApp::BuildPage1() {
    buildGroup_ = 5; BuildSfxConfigSubpage();
    buildGroup_ = 6; BuildSfxStartupSubpage();
    buildGroup_ = 1;
}

void BuilderApp::BuildSfxConfigSubpage() {
    AddGroup(0, L"输出", 39, 8, 321, 124);

    // All three captions start at the same left edge.  The three field
    // columns likewise begin at x=93 so the icons, triggers and parameter
    // editor line up with the filename/path boxes above them.
    AddStatic(0, L"文件名", 47, 27, 45, 17);
    HWND name = Add(IDC_OUT_NAME, L"COMBOBOX", state_.baseName,
                    WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL, 93, 29, 221, 140);
    if (name) {
        SetWindowTextW(name, state_.baseName.c_str());
        SendMessageW(name, CB_LIMITTEXT, 240, 0);
        SendMessageW(name, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), static_cast<LPARAM>(std::max(1, S(18) - 6)));
    }

    AddStatic(0, L"路径", 47, 50, 45, 17);
    HWND dir = Add(IDC_OUT_DIR, L"COMBOBOX", state_.outputDir,
                   WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL, 93, 50, 221, 140);
    if (dir) {
        SetWindowTextW(dir, state_.outputDir.c_str());
        SendMessageW(dir, CB_LIMITTEXT, 1024, 0);
        SendMessageW(dir, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), static_cast<LPARAM>(std::max(1, S(18) - 6)));
    }
    AddButton(IDC_BROWSE_OUT, L"浏览", 317, 50, 38, 18);

    AddStatic(0, L"图标", 47, 70, 43, 17);
    // Desktop-style chooser: large icon above a short file/name label, three
    // tiles in one row.  LVS_ICON is the stock shell-like layout and gives
    // native selection/hover/keyboard behaviour without custom drawing.
    HWND icons = Add(IDC_ICON_TEXT, WC_LISTVIEWW, L"",
                     WS_TABSTOP | LVS_ICON | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSCROLL |
                         LVS_NOLABELWRAP,
                     93, 71, 221, 56, WS_EX_CLIENTEDGE);
    if (icons) {
        SetWindowTheme(icons, L"Explorer", nullptr);
        ListView_SetExtendedListViewStyle(icons, LVS_EX_DOUBLEBUFFER);
        ListView_SetIconSpacing(icons, S(66), S(54));
        ListView_SetBkColor(icons, GetSysColor(COLOR_WINDOW));
        ListView_SetTextBkColor(icons, GetSysColor(COLOR_WINDOW));
        ListView_SetTextColor(icons, GetSysColor(COLOR_WINDOWTEXT));
    }
    AddButton(IDC_IMPORT_ICON, L"导入", 317, 72, 38, 18);

    // Leave one caption line above the list and keep the buttons inside the
    // group frame after the UI font was doubled.
    AddGroup(0, L"触发", 39, 142, 321, 116);
    HWND triggers = Add(IDC_TRIG_LIST, L"LISTBOX", L"",
                        WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                        93, 156, 262, 48, WS_EX_CLIENTEDGE);
    if (triggers) {
        for (size_t i = 0; i < state_.sfx.triggers.size(); ++i) {
            const auto& t = state_.sfx.triggers[i];
            std::wstring line = (t.stage == L"before" ? L"[解压前] " : L"[解压后] ") + t.command;
            LRESULT pos = SendMessageW(triggers, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
            if (static_cast<int>(i) == selectedTrigger_) SendMessageW(triggers, LB_SETCURSEL, pos, 0);
        }
    }
    AddStatic(0, L"参数", 47, 209, 44, 17);
    std::wstring args;
    if (selectedTrigger_ >= 0 && selectedTrigger_ < static_cast<int>(state_.sfx.triggers.size())) {
        args = TriggerArguments(state_.sfx.triggers[static_cast<size_t>(selectedTrigger_)].command);
    }
    AddEdit(IDC_TRIG_PARAM, args, 93, 209, 262, 18);
    AddButton(IDC_TRIG_ADD, L"选定", 93, 233, 38, 19);
    AddButton(IDC_TRIG_UP, L"上移", 134, 233, 38, 19);
    AddButton(IDC_TRIG_DOWN, L"下移", 175, 233, 38, 19);

    AddGroup(0, L"", 39, 265, 321, 33);
    AddButton(IDC_SFX_SUB_PREV, L"<<", 174, 275, 24, 19);
    AddButton(IDC_SFX_SUB_NEXT, L">>", 202, 275, 24, 19);
}

void BuilderApp::BuildSfxStartupSubpage() {
    AddGroup(0, L"启动", 39, 8, 321, 65);
    HWND c1 = AddCheck(IDC_OPEN_DIR, L"解压后打开目录", 44, 30, 132, 19);
    HWND c2 = AddCheck(IDC_SOUND, L"完成后音效提醒", 178, 30, 132, 19);
    HWND c3 = AddCheck(IDC_POPUP, L"完成后弹窗提醒", 44, 51, 132, 19);
    HWND c4 = AddCheck(IDC_AUTO_EXIT, L"解压后自动退出", 178, 51, 132, 19);
    if (c1 && state_.sfx.openDirAfter) SendMessageW(c1, BM_SETCHECK, BST_CHECKED, 0);
    if (c2 && state_.sfx.soundReminder) SendMessageW(c2, BM_SETCHECK, BST_CHECKED, 0);
    if (c3 && state_.sfx.popupReminder) SendMessageW(c3, BM_SETCHECK, BST_CHECKED, 0);
    if (c4 && state_.sfx.autoExit) SendMessageW(c4, BM_SETCHECK, BST_CHECKED, 0);

    AddGroup(0, L"其他", 39, 83, 321, 39);
    AddStatic(0, L"遇到重复文件时", 45, 98, 145, 17);
    AddRadio(IDC_DUP_PROMPT, L"提示", 199, 99, 50, 19, true);
    AddRadio(IDC_DUP_OVERWRITE, L"覆盖", 253, 99, 52, 19, false);
    AddRadio(IDC_DUP_SKIP, L"跳过", 307, 99, 50, 19, false);
    const UINT dup = state_.sfx.duplicateMode == 1 ? IDC_DUP_OVERWRITE
                     : state_.sfx.duplicateMode == 2 ? IDC_DUP_SKIP : IDC_DUP_PROMPT;
    if (HWND c = Get(static_cast<int>(dup))) SendMessageW(c, BM_SETCHECK, BST_CHECKED, 0);

    AddGroup(0, L"快捷方式", 39, 128, 321, 96);
    BuildShortcutRows();
    HWND shortcuts = Add(IDC_SC_LIST, L"LISTBOX", L"",
                         WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
                         45, 142, 309, 47, WS_EX_CLIENTEDGE);
    if (shortcuts) {
        SetWindowSubclass(shortcuts, &BuilderApp::ListSubclassProc, 2, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(shortcuts, LB_SETITEMHEIGHT, 0, S(19));
        int selectRow = -1;
        for (size_t i = 0; i < shortcutRows_.size(); ++i) {
            LRESULT pos = SendMessageW(shortcuts, LB_ADDSTRING, 0, 0);
            if (pos != LB_ERR) SendMessageW(shortcuts, LB_SETITEMDATA, static_cast<WPARAM>(pos), static_cast<LPARAM>(i));
            if (!shortcutRows_[i].container && shortcutRows_[i].order > 0 && shortcutRows_[i].order - 1 == selectedShortcut_)
                selectRow = static_cast<int>(i);
        }
        if (selectRow >= 0) SendMessageW(shortcuts, LB_SETCURSEL, static_cast<WPARAM>(selectRow), 0);
    }
    AddStatic(0, L"重命名", 48, 199, 45, 17);
    std::wstring rename;
    if (selectedShortcut_ >= 0 && selectedShortcut_ < static_cast<int>(state_.sfx.shortcuts.size())) {
        rename = state_.sfx.shortcuts[static_cast<size_t>(selectedShortcut_)].name;
    }
    AddEdit(IDC_SC_RENAME, rename, 93, 198, 261, 18);

    AddGroup(0, L"", 39, 265, 321, 33);
    AddButton(IDC_SFX_SUB_PREV, L"<<", 174, 275, 24, 19);
    AddButton(IDC_SFX_SUB_NEXT, L">>", 202, 275, 24, 19);
}

// ---------------------------------------------------------------------------
// Page 2 - 解压界面调整
// ---------------------------------------------------------------------------
void BuilderApp::BuildPage2() {
    buildGroup_ = 7;
    AddGroup(0, L"解压步骤", 39, 8, 321, 157);
    AddRadio(IDC_UI_THREE, L"三段窗口", 46, 29, 86, 19, true);
    AddRadio(IDC_UI_ONE, L"一段窗口", 212, 29, 86, 19, false);
    if (HWND r = Get(IDC_UI_ONE)) {
        if (state_.sfx.oneWindow) SendMessageW(r, BM_SETCHECK, BST_CHECKED, 0);
    }
    if (HWND r = Get(IDC_UI_THREE)) {
        if (!state_.sfx.oneWindow) SendMessageW(r, BM_SETCHECK, BST_CHECKED, 0);
    }
    HWND tab = AddTab(IDC_UI_TAB, 46, 49, 308, 109, {L"解压开始", L"解压中途", L"解压结束"}, stageTab_);
    SetTabSizes(tab, {67, 65, 65}, 20);
    BuildStageTab();

    // ---- four directions of pictures shown by the SFX dialog --------------
    buildGroup_ = 13;
    // The picture editor is a second sub-page, selected with the same << / >>
    // buttons as page 1.  Its controls stay inside the normal compact window.
    AddGroup(0, L"界面图片", 39, 8, 321, 254);
    HWND imageTabs = AddTab(IDC_IMG_TAB, 46, 22, 308, 234,
                            {L"上", L"下", L"左", L"右"}, imageTab_);
    SetTabSizes(imageTabs, {46, 46, 46, 46}, 20);
    AddCheck(IDC_IMG_ENABLED, L"启用该方向图片", 56, 56, 130, 19);
    AddStatic(0, L"图片链接", 56, 79, 50, 19, SS_CENTERIMAGE);
    HWND imagePath = AddEdit(IDC_IMG_PATH, L"", 109, 79, 140, 19);
    if (imagePath) {
        SendMessageW(imagePath, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"未选择图片，可直接输入文件路径"));
    }
    AddButton(IDC_IMG_CHOOSE, L"选择图片…", 254, 78, 82, 21);
    AddStatic(IDC_IMG_PREVIEW, L"", 56, 104, 120, 84, SS_OWNERDRAW);
    AddStatic(IDC_IMG_INFO, L"", 184, 103, 158, 87, SS_LEFT);
    AddRadio(IDC_IMG_OPTIMIZE, L"启用压缩", 56, 195, 78, 19, true);
    AddRadio(IDC_IMG_COMPRESS_OFF, L"不压缩", 143, 195, 70, 19, false);
    AddStatic(0, L"压缩程度", 56, 217, 56, 19, SS_CENTERIMAGE);
    AddRadio(IDC_IMG_LEVEL_SMALL, L"小（轻）", 117, 217, 54, 19, true);
    AddRadio(IDC_IMG_LEVEL_MEDIUM, L"中（推荐）", 181, 217, 82, 19, false);
    AddRadio(IDC_IMG_LEVEL_LARGE, L"大（强）", 263, 217, 64, 19, false);
    AddStatic(0, L"三档均会移除 EXIF 等元数据，并重新编码图片。", 56, 238, 290, 16, SS_LEFT);

    buildGroup_ = 14;
    AddGroup(0, L"", 39, 265, 321, 33);
    AddButton(IDC_THEME_SUB_PREV, L"<<", 174, 275, 24, 19);
    AddButton(IDC_THEME_SUB_NEXT, L">>", 202, 275, 24, 19);
    buildGroup_ = 7;
}

void BuilderApp::BuildStageTab() {
    const int stage = std::max(0, std::min(2, stageTab_));
    const auto& step = state_.sfx.steps[static_cast<size_t>(stage)];
    buildGroup_ = 7;
    AddStatic(0, L"标题文本", 52, 74, 55, 17);
    AddEdit(IDC_STEP_TITLE, step.title, 110, 74, 242, 18);
    AddStatic(0, L"正文内容", 52, 95, 55, 17);
    // The vertical scrollbar takes 17px at 2x.  A slightly wider multiline
    // edit lets the default prompt fit on one line while still wrapping any
    // longer text instead of clipping it horizontally.
    AddEdit(IDC_STEP_BODY, step.body, 110, 95, 242, 39, ES_MULTILINE | ES_WANTRETURN | WS_VSCROLL);
    buildGroup_ = 8;
    HWND c = AddCheck(IDC_ALLOW_PATH, L"路径选择", 51, 137, 132, 19);
    if (c && state_.sfx.allowPathSelect) SendMessageW(c, BM_SETCHECK, BST_CHECKED, 0);
    buildGroup_ = 9;
    HWND p = AddCheck(IDC_SHOW_PROGRESS, L"展示进度", 51, 137, 100, 19);
    HWND l = AddCheck(IDC_SHOW_LOG, L"展示日志", 161, 137, 100, 19);
    if (p && state_.sfx.showProgress) SendMessageW(p, BM_SETCHECK, BST_CHECKED, 0);
    if (l && state_.sfx.showLog) SendMessageW(l, BM_SETCHECK, BST_CHECKED, 0);
    buildGroup_ = 7;
}

// ---------------------------------------------------------------------------
// Page 3 - 其他
// ---------------------------------------------------------------------------
void BuilderApp::BuildPage3() {
    buildGroup_ = 11;
    AddGroup(0, L"压缩配置", 39, 8, 321, 157);
    HWND list = AddListView(IDC_PRESET_LIST, 46, 32, 307, 104);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_INFOTIP | LVS_EX_LABELTIP);
    ListViewAddColumn(list, 0, L"", 0);
    ListViewAddColumn(list, 1, L"配置名", 76);
    ListViewAddColumn(list, 2, L"路径", 176);
    ListViewAddColumn(list, 3, L"时间", 55);
    RefreshPresetList();
    AddButton(IDC_PRESET_SAVE, L"保存", 46, 139, 38, 19);
    AddButton(IDC_PRESET_IMPORT, L"导入", 87, 139, 38, 19);
    AddButton(IDC_PRESET_EXPORT, L"导出", 129, 139, 38, 19);

    AddGroup(0, L"软件信息", 39, 175, 321, 124);
    AddStatic(0, L"作者：SnowCutieOwO", 47, 190, 230, 17);
    AddStatic(0, L"一款写给自己的自解压软件制作器。", 48, 213, 300, 18);
    AddButton(IDC_LICENSE, L"Github", 46, 273, 53, 19);

    (void)titleFont_;
    (void)boldFont_;
    (void)brandFont_;
    (void)navFont_;
    buildGroup_ = 1;
}

// ---------------------------------------------------------------------------
// Read visible controls back into the model.
// ---------------------------------------------------------------------------
void BuilderApp::SyncFromUi() {
    if (syncing_ || !hwnd_) return;
    syncing_ = true;

    if (Get(IDC_CMP_LEVEL)) {
        LRESULT sel = SendMessageW(Get(IDC_CMP_LEVEL), CB_GETCURSEL, 0, 0);
        if (sel != CB_ERR) state_.compression.level = static_cast<int>(sel);
        std::wstring method = ComboText(IDC_CMP_METHOD);
        if (!method.empty()) state_.compression.method = method;
        std::wstring dict = ComboText(IDC_CMP_DICT);
        if (!dict.empty()) state_.compression.dictionary = dict;
        std::wstring word = ComboText(IDC_CMP_WORD);
        if (!word.empty()) state_.compression.wordSize = _wtoi(word.c_str());
        std::wstring solid = ComboText(IDC_CMP_SOLID);
        if (!solid.empty()) state_.compression.solid = solid == L"开启";
    }
    if (Get(IDC_SIZE_EDIT)) {
        state_.volumeSizeText = util::Trim(EditText(IDC_SIZE_EDIT));
        state_.volumeCountText = util::Trim(EditText(IDC_COUNT_EDIT));
        state_.volumeNamePattern = util::Trim(EditText(IDC_SPLIT_PREVIEW));
        // An empty field means "not set".  Size takes precedence if both are
        // supplied; the backend validates that the size can hold the payload.
        const bool hasSize = !state_.volumeSizeText.empty() && state_.volumeSizeText != L"0";
        const bool hasCount = !state_.volumeCountText.empty() && state_.volumeCountText != L"0";
        state_.splitMode = hasSize ? 1 : (hasCount ? 2 : 0);
        state_.naming = IsChecked(IDC_NAME_FILE) ? packed::VolumeNaming::FileName
                                                  : packed::VolumeNaming::Suffix;
    }
    if (Get(IDC_PASS)) {
        state_.compression.password = EditText(IDC_PASS);
        state_.passwordConfirm.clear();
        state_.showPassword = IsChecked(IDC_SHOW_PASS);
        state_.compression.encryptHeaders = !IsChecked(IDC_ALLOW_PREVIEW);
    }

    if (Get(IDC_OUT_NAME)) state_.baseName = util::Trim(EditText(IDC_OUT_NAME));
    if (Get(IDC_OUT_DIR)) state_.outputDir = util::Trim(EditText(IDC_OUT_DIR));
    if (Get(IDC_TRIG_LIST)) {
        const int sel = static_cast<int>(SendMessageW(Get(IDC_TRIG_LIST), LB_GETCURSEL, 0, 0));
        if (sel != LB_ERR) selectedTrigger_ = sel;
        if (Get(IDC_TRIG_PARAM) && selectedTrigger_ >= 0 &&
            selectedTrigger_ < static_cast<int>(state_.sfx.triggers.size())) {
            auto& command = state_.sfx.triggers[static_cast<size_t>(selectedTrigger_)].command;
            command = WithTriggerArguments(command, EditText(IDC_TRIG_PARAM));
        }
    }

    if (Get(IDC_OPEN_DIR)) {
        state_.sfx.openDirAfter = IsChecked(IDC_OPEN_DIR);
        state_.sfx.soundReminder = IsChecked(IDC_SOUND);
        state_.sfx.popupReminder = IsChecked(IDC_POPUP);
        state_.sfx.autoExit = IsChecked(IDC_AUTO_EXIT);
        if (IsChecked(IDC_DUP_OVERWRITE)) state_.sfx.duplicateMode = 1;
        else if (IsChecked(IDC_DUP_SKIP)) state_.sfx.duplicateMode = 2;
        else state_.sfx.duplicateMode = 0;
    }
    if (Get(IDC_SC_LIST)) {
        if (Get(IDC_SC_RENAME) && selectedShortcut_ >= 0 &&
            selectedShortcut_ < static_cast<int>(state_.sfx.shortcuts.size())) {
            std::wstring renamed = util::Trim(EditText(IDC_SC_RENAME));
            if (!renamed.empty()) state_.sfx.shortcuts[static_cast<size_t>(selectedShortcut_)].name = renamed;
        }
    }

    if (Get(IDC_UI_THREE)) state_.sfx.oneWindow = IsChecked(IDC_UI_ONE);
    if (Get(IDC_STEP_TITLE)) {
        const int stage = std::max(0, std::min(2, stageTab_));
        state_.sfx.steps[static_cast<size_t>(stage)].title = EditText(IDC_STEP_TITLE);
        state_.sfx.steps[static_cast<size_t>(stage)].body = EditText(IDC_STEP_BODY);
    }
    if (Get(IDC_ALLOW_PATH)) state_.sfx.allowPathSelect = IsChecked(IDC_ALLOW_PATH);
    if (Get(IDC_SHOW_PROGRESS)) state_.sfx.showProgress = IsChecked(IDC_SHOW_PROGRESS);
    if (Get(IDC_SHOW_LOG)) state_.sfx.showLog = IsChecked(IDC_SHOW_LOG);
    if (Get(IDC_IMG_ENABLED)) {
        const int direction = std::max(0, std::min(3, imageTab_));
        state_.sfx.images[static_cast<size_t>(direction)].enabled = IsChecked(IDC_IMG_ENABLED);
        state_.sfx.optimizeImages = IsChecked(IDC_IMG_OPTIMIZE);
        if (IsChecked(IDC_IMG_LEVEL_SMALL)) state_.sfx.imageCompressLevel = 0;
        else if (IsChecked(IDC_IMG_LEVEL_MEDIUM)) state_.sfx.imageCompressLevel = 1;
        else if (IsChecked(IDC_IMG_LEVEL_LARGE)) state_.sfx.imageCompressLevel = 2;
    }

    if (HWND list = Get(IDC_PRESET_LIST)) {
        selectedPreset_ = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    }

    syncing_ = false;
}

} // namespace builder
