// Live sample of the one-window SFX interface, shown beside the builder while
// page 2 is editing the "one window" presentation.  This is a read-only
// visual mock: its controls never invoke extraction, file pickers or config
// changes, and the window is created with WS_EX_NOACTIVATE so it does not
// steal focus from the builder.
#include "app.h"
#include "ids.h"
#include "../common/image.h"
#include "../common/resource_ids.h"

#include <algorithm>
#include <array>
#include <commctrl.h>

namespace builder {

namespace {

const wchar_t* kPreviewClass = L"PackedBuilderSfxPreviewWindow";

// Image panels are painted by the preview frame itself (the content controls
// remain ordinary read-only children).  RefreshPreviewContent fills these
// values before each repaint; PreviewProc never touches BuilderApp state.
const packed::SfxConfig* g_previewImages = nullptr;
std::array<RECT, 4> g_previewImageRects{};
HFONT g_previewImageFont = nullptr;

LRESULT CALLBACK PreviewProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_CLOSE:
        // The close button only dismisses the hint; it does not alter the
        // document.  It reappears on the next relevant editor change.
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wParam), &rc, GetSysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));
        if (g_previewImages) {
            for (size_t i = 0; i < g_previewImageRects.size(); ++i) {
                const RECT& r = g_previewImageRects[i];
                if (r.right > r.left && r.bottom > r.top) {
                    const auto& slot = g_previewImages->images[i];
                        packed::DrawImagePanel(dc, r, slot.imageBytes,
                                               slot.imageBytes.empty() ? L"请添加图片" : L"",
                                               g_previewImageFont);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        wchar_t cls[16]{};
        GetClassNameW(reinterpret_cast<HWND>(lParam), cls, 16);
        if (_wcsicmp(cls, L"EDIT") == 0) {
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        SetBkMode(dc, TRANSPARENT);
        SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, TRANSPARENT);
        SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND:
        // All controls on the sample are deliberately inert.  In particular,
        // pressing its buttons must not start a real extraction or browses.
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

bool RegisterPreviewClass(HINSTANCE instance) {
    static bool registered = false;
    if (registered) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PreviewProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kPreviewClass;
    wc.style = CS_DBLCLKS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    registered = true;
    return true;
}

} // namespace

void BuilderApp::DestroyPreview() {
    g_previewImages = nullptr;
    g_previewImageFont = nullptr;
    g_previewImageRects = {};
    if (preview_ && IsWindow(preview_)) DestroyWindow(preview_);
    preview_ = nullptr;
    previewControls_.clear();
    if (previewFont_) {
        DeleteObject(previewFont_);
        previewFont_ = nullptr;
    }
    previewDpi_ = 0;
    previewWidth_ = 0;
    previewHeight_ = 0;
    previewSide_ = 0;
}

void BuilderApp::UpdatePreview() {
    if (!hwnd_) return;
    // Both presentation modes benefit from the live sample.  In three-window
    // mode the sample predicts the window for the currently selected stage;
    // switching the stage tab rebuilds its title and stage-specific content.
    const bool want = page_ == 2;
    if (!want) {
        if (preview_) DestroyPreview();
        return;
    }
    const int dpi = g_builderDpi > 0 ? g_builderDpi : 96;
    if (preview_ && previewDpi_ != dpi) DestroyPreview();
    if (!preview_) {
        if (!RegisterPreviewClass(instance_)) return;
        previewDpi_ = dpi;
        previewFont_ = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"SimSun");
        const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        preview_ = CreateWindowExW(exStyle, kPreviewClass, L"解压界面", style,
                                   0, 0, MulDiv(480, dpi, 96), MulDiv(240, dpi, 96),
                                   hwnd_, nullptr, instance_, nullptr);
        if (!preview_) {
            if (previewFont_) { DeleteObject(previewFont_); previewFont_ = nullptr; }
            previewDpi_ = 0;
            return;
        }
        // Share the owner's SFX icon handle (loaded from RCDATA).  It remains
        // alive until BuilderApp::DeleteResources, after DestroyPreview().
        if (iconSfx_) {
            SendMessageW(preview_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSfx_));
            SendMessageW(preview_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconSfx_));
        }
    }
    RefreshPreviewContent();
    ShowWindow(preview_, SW_SHOWNOACTIVATE);
}

void BuilderApp::RefreshPreviewContent() {
    if (!preview_ || !IsWindow(preview_) || !previewFont_) return;
    const int dpi = previewDpi_ > 0 ? previewDpi_ : 96;
    auto P = [dpi](int logical) { return MulDiv(logical, dpi, 96); };
    const auto& cfg = state_.sfx;
    const int stage = std::max(0, std::min(2, stageTab_));
    HICON previewIcon = iconSfx_;
    if (state_.iconChoice == 1) previewIcon = iconBig_ ? iconBig_ : iconSmall_;
    else if (state_.iconChoice == 2 && customIconHic_) previewIcon = customIconHic_;
    if (previewIcon) {
        SendMessageW(preview_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(previewIcon));
        SendMessageW(preview_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(previewIcon));
    }

    LockWindowUpdate(preview_);
    for (HWND c : previewControls_) {
        if (c && IsWindow(c)) DestroyWindow(c);
    }
    previewControls_.clear();

    auto add = [&](const wchar_t* cls, const std::wstring& text, DWORD style,
                   int x, int y, int w, int h, DWORD ex = 0) -> HWND {
        HWND c = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style,
                                 P(x), P(y), P(w), P(h), preview_, nullptr, instance_, nullptr);
        if (c) {
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(previewFont_), TRUE);
            previewControls_.push_back(c);
        }
        return c;
    };

    // In single-window mode one caption stays on the one persistent window
    // (middle-stage title, default "解压界面").  Three separate windows use
    // their own start/extracting/completed titles, just like the SFX runtime.
    std::wstring caption = cfg.oneWindow ? cfg.steps[1].title : cfg.steps[static_cast<size_t>(stage)].title;
    if (caption.empty()) caption = L"解压界面";
    SetWindowTextW(preview_, caption.c_str());

    // Compact classic-dialog metrics.  Keep these in sync with the runtime
    // SFX layout in sfx/main.cpp so the sample really predicts the result.
    const int W = 400;
    const int left = 16;
    const int contentWidth = W - left * 2;
    // Natural on-screen picture dimensions, in the same logical units as the
    // native controls.  At the active DPI P(logicalSize) reproduces the image
    // pixel dimensions.  Enabled-but-empty slots use a neutral card size.
    int pictureW[4] = {}, pictureH[4] = {};
    for (size_t i = 0; i < cfg.images.size(); ++i) {
        if (!cfg.images[i].enabled) continue;
        int pixelsW = 0, pixelsH = 0;
        if (!packed::ImageDimensions(cfg.images[i].imageBytes, pixelsW, pixelsH)) {
            pixelsW = 120;
            pixelsH = 84;
        }
        pictureW[i] = (pixelsW * 96 + dpi - 1) / dpi;
        pictureH[i] = (pixelsH * 96 + dpi - 1) / dpi;
    }
    const int midW = std::max({W, pictureW[0], pictureW[1]});
    const int leftW = pictureW[2];
    const int rightW = pictureW[3];
    const int totalW = midW + leftW + rightW;
    const int contentX = leftW + (midW - W) / 2 + left;
    int y = 10;

    const std::wstring& body = cfg.steps[static_cast<size_t>(stage)].body;
    if (!body.empty()) {
        int bodyHeight = 24;
        HDC dc = GetDC(preview_);
        if (dc) {
            HGDIOBJ old = SelectObject(dc, previewFont_);
            RECT rc{0, 0, P(contentWidth), 0};
            DrawTextW(dc, body.c_str(), -1, &rc,
                      DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS | DT_CALCRECT);
            SelectObject(dc, old);
            ReleaseDC(preview_, dc);
            bodyHeight = MulDiv(std::max<LONG>(20, rc.bottom - rc.top), 96, dpi) + 4;
            bodyHeight = std::max(20, std::min(bodyHeight, 240));
        }
        add(L"STATIC", body, SS_LEFT | SS_NOPREFIX, contentX, y, contentWidth, bodyHeight);
        y += bodyHeight + 6;
    }

    if (stage == 0 && cfg.allowPathSelect) {
        const int pathHeight = 24;
        const int labelWidth = 42;
        const int gap = 4;
        const int browseWidth = 56;
        const int browseX = contentX + contentWidth - browseWidth;
        const int editX = contentX + labelWidth + gap;
        add(L"STATIC", L"解压至", SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, contentX, y, labelWidth, pathHeight);
        add(L"EDIT", L"D:\\示例\\演示程序", WS_BORDER | ES_AUTOHSCROLL | ES_READONLY,
            editX, y, browseX - gap - editX, pathHeight, WS_EX_CLIENTEDGE);
        add(L"BUTTON", L"浏览…", BS_PUSHBUTTON, browseX, y, browseWidth, pathHeight);
        y += pathHeight + 8;
    }

    if (stage == 2) {
        bool any = false;
        if (!cfg.runProgram.empty()) {
            add(L"BUTTON", L"运行程序", BS_AUTOCHECKBOX, contentX, y, contentWidth, 22);
            y += 24;
            any = true;
        }
        if (!cfg.shortcuts.empty()) {
            add(L"BUTTON", L"创建快捷方式", BS_AUTOCHECKBOX, contentX, y, contentWidth, 22);
            y += 24;
            any = true;
        }
        if (any) y += 2;
    }

    // Progress is specific to the extracting screen.  The persistent
    // one-window sample also keeps the full bar visible on its completion
    // screen, mirroring exactly what the generated extractor draws.
    const bool showProgress = cfg.showProgress && (stage == 1 || (cfg.oneWindow && stage == 2));
    if (showProgress) {
        HWND bar = add(PROGRESS_CLASSW, L"", PBS_SMOOTH, contentX, y, contentWidth, 14);
        if (bar) {
            SendMessageW(bar, PBM_SETRANGE32, 0, 100);
            SendMessageW(bar, PBM_SETPOS, stage == 1 ? 58 : 100, 0);
        }
        y += 14 + 8;
    }

    // Logs are likewise extracting-screen content in three-window mode.  A
    // one-window preview shows them on every state because the same controls
    // remain in that single window.
    const bool showLog = cfg.showLog && (stage == 1 || cfg.oneWindow);
    if (showLog) {
        add(L"STATIC", L"日志", SS_LEFT | SS_NOPREFIX, contentX, y, contentWidth, 18);
        y += 20;
        const int logHeight = cfg.oneWindow ? 92 : 108;
        std::wstring sample;
        if (stage == 0) {
            sample = L"已准备好，等待点击“开始”。";
        } else if (stage == 1) {
            sample = L"正在解压…\r\n示例文件.txt";
        } else {
            sample = L"解压完成，已处理示例文件。";
        }
        HWND hLog = add(L"EDIT", sample,
                        WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                            ES_NOHIDESEL,
                        contentX, y, contentWidth, logHeight, WS_EX_CLIENTEDGE);
        (void)hLog;
        y += logHeight + 8;
    }

    y += 2;
    const int buttonY = y;
    const int buttonW = 68;
    const int buttonH = 26;
    if (stage == 0) {
        add(L"BUTTON", L"开始", BS_DEFPUSHBUTTON, contentX + contentWidth - buttonW, buttonY, buttonW, buttonH);
    } else if (stage == 1) {
        add(L"BUTTON", L"取消", BS_PUSHBUTTON, contentX + contentWidth - buttonW, buttonY, buttonW, buttonH);
        add(L"BUTTON", L"暂停", BS_PUSHBUTTON, contentX + contentWidth - buttonW * 2 - 6, buttonY, buttonW, buttonH);
    } else {
        add(L"BUTTON", L"完成", BS_DEFPUSHBUTTON, contentX + contentWidth - buttonW, buttonY, buttonW, buttonH);
    }
    const int contentBottom = buttonY + buttonH + 12;
    // User-specified picture sizing model:
    //   left/right : height = max(image height, default height), width += image width
    //   top/bottom : width  = max(image width,  default width),  height += image height
    // For combined directions this is a cross layout: the top/bottom middle
    // column is as wide as the widest of the default UI and those pictures,
    // and left/right columns are added outward from it.  The original UI stays
    // centred in the middle cell.  Pictures are shown at their natural pixel
    // size; the window grows, the artwork is never stretched or shrunk.
    const int topH = pictureH[0];
    const int bottomH = pictureH[1];
    const int midH = std::max({contentBottom, pictureH[2], pictureH[3]});
    const int totalH = topH + midH + bottomH;
    const int contentOffsetY = topH + (midH - contentBottom) / 2;
    if (contentOffsetY != 0) {
        for (HWND control : previewControls_) {
            RECT cr{};
            GetWindowRect(control, &cr);
            MapWindowPoints(HWND_DESKTOP, preview_, reinterpret_cast<POINT*>(&cr), 2);
            SetWindowPos(control, nullptr, cr.left, cr.top + P(contentOffsetY), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    std::array<RECT, 4> imageRects{};
    if (pictureW[0] > 0) {
        int x = (totalW - pictureW[0]) / 2;
        imageRects[0] = {x, 0, x + pictureW[0], topH};
    }
    if (pictureW[1] > 0) {
        int x = (totalW - pictureW[1]) / 2;
        int top = topH + midH;
        imageRects[1] = {x, top, x + pictureW[1], top + bottomH};
    }
    if (pictureW[2] > 0) {
        int top = topH + (midH - pictureH[2]) / 2;
        imageRects[2] = {0, top, leftW, top + pictureH[2]};
    }
    if (pictureW[3] > 0) {
        int top = topH + (midH - pictureH[3]) / 2;
        int x = midW + leftW;
        imageRects[3] = {x, top, x + rightW, top + pictureH[3]};
    }

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    RECT outer{0, 0, P(totalW), P(totalH)};
    AdjustWindowRectEx(&outer, style, FALSE, exStyle);
    const int ww = outer.right - outer.left;
    const int wh = outer.bottom - outer.top;
    previewWidth_ = ww;
    previewHeight_ = wh;
    g_previewImages = &cfg;
    g_previewImageFont = previewFont_;
    for (size_t i = 0; i < imageRects.size(); ++i) {
        g_previewImageRects[i] = {P(imageRects[i].left), P(imageRects[i].top),
                                  P(imageRects[i].right), P(imageRects[i].bottom)};
    }
    // CreateWindowEx uses the old, roomier sample size.  Apply the freshly
    // calculated outer size before docking, otherwise the visual shrinks but
    // the left-side dock offset still reserves space for the wrong width.
    SetWindowPos(preview_, nullptr, 0, 0, ww, wh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    PositionPreviewWindow();
    RedrawWindow(preview_, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
    LockWindowUpdate(nullptr);
}

void BuilderApp::PositionPreviewWindow() {
    if (!hwnd_ || !preview_ || !IsWindow(preview_) || previewWidth_ <= 0 || previewHeight_ <= 0) return;
    RECT mr{};
    if (!GetWindowRect(hwnd_, &mr)) return;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& work = mi.rcWork;
    const int ww = previewWidth_;
    const int wh = previewHeight_;
    const int dpi = previewDpi_ > 0 ? previewDpi_ : g_builderDpi;
    const int gap = MulDiv(10, dpi, 96);

    auto fitsRight = [&]() { return mr.right + gap + ww <= work.right; };
    auto fitsLeft = [&]() { return mr.left - gap - ww >= work.left; };
    // Stay on the side of the previous docking position while that side still
    // has room.  Only flip when the main window gets too close to a screen
    // edge, so the pair behaves like one old-fashioned magnetised window.
    if (previewSide_ == 0) previewSide_ = fitsRight() ? 1 : (fitsLeft() ? -1 : 0);
    else if (previewSide_ == 1 && !fitsRight() && fitsLeft()) previewSide_ = -1;
    else if (previewSide_ == -1 && !fitsLeft() && fitsRight()) previewSide_ = 1;

    int px = 0;
    int py = 0;
    bool placed = false;
    if (previewSide_ == 1 && fitsRight()) {
        px = mr.right + gap;
        py = mr.top;
        placed = true;
    } else if (previewSide_ == -1 && fitsLeft()) {
        px = mr.left - gap - ww;
        py = mr.top;
        placed = true;
    }
    if (!placed) {
        if (mr.bottom + gap + wh <= work.bottom) {
            // Last resort on narrow desktops: dock underneath.
            px = mr.left;
            py = mr.bottom + gap;
        } else {
            // If neither side nor the bottom can hold the sample, stay as
            // close to the main window as possible and keep all controls in
            // the work area.
            px = (work.right - mr.right >= mr.left - work.left) ? mr.right + gap : mr.left - gap - ww;
            py = mr.top;
        }
    }
    const int minX = work.left;
    const int maxX = std::max(work.left, work.right - ww);
    const int minY = work.top;
    const int maxY = std::max(work.top, work.bottom - wh);
    px = std::max(minX, std::min(maxX, px));
    py = std::max(minY, std::min(maxY, py));
    SetWindowPos(preview_, nullptr, px, py, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

} // namespace builder
