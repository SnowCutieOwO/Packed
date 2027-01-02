// Build orchestration: validates the model, shows a modal progress window, and
// runs packed::BuildSfxPackage on a worker thread.
#include "app.h"
#include "ids.h"

#include "../common/packer.h"
#include "../common/resource_ids.h"
#include "../common/util.h"

#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace builder {

namespace {

constexpr UINT kMsgBuildProgress = WM_APP + 41;
const wchar_t* kProgressClass = L"PackedBuilderProgressWindow";
constexpr int kProgressBarId = 601;

struct ProgressSession {
    HWND hwnd = nullptr;
    HWND bar = nullptr;
    std::thread worker;
    std::mutex mutex;
    int pendingProgress = -1;
    bool messagePosted = false;
    std::atomic<bool> finished{false};
    std::atomic<bool> cancel{false};
    bool destroyed = false;
    packed::BuildResult result;
};

void NotifyProgress(ProgressSession* s) {
    bool post = false;
    {
        std::lock_guard<std::mutex> lock(s->mutex);
        if (!s->messagePosted) {
            s->messagePosted = true;
            post = true;
        }
    }
    if (post && s->hwnd) PostMessageW(s->hwnd, kMsgBuildProgress, 0, 0);
}

void RequestCancel(ProgressSession* s) {
    if (s->finished.load()) return;
    s->cancel.store(true);
}

void DrainProgress(ProgressSession* s) {
    int progress = -1;
    bool finished = false;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(s->mutex);
        s->messagePosted = false;
        progress = s->pendingProgress;
        s->pendingProgress = -1;
        finished = s->finished.load();
        if (finished) ok = s->result.ok;
    }
    if (progress >= 0 && s->bar) SendMessageW(s->bar, PBM_SETPOS, static_cast<WPARAM>(std::max(0, std::min(100, progress))), 0);
    if (!finished) return;
    if (s->bar && ok) SendMessageW(s->bar, PBM_SETPOS, 100, 0);
    if (s->hwnd) DestroyWindow(s->hwnd);
}

LRESULT CALLBACK ProgressProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ProgressSession* s = reinterpret_cast<ProgressSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        s = reinterpret_cast<ProgressSession*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
        if (s) s->hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!s) return DefWindowProcW(hwnd, msg, wParam, lParam);
    switch (msg) {
    case kMsgBuildProgress:
        DrainProgress(s);
        return 0;
    case WM_COMMAND: {
        if (LOWORD(wParam) == IDCANCEL) {
            if (s->finished.load()) DestroyWindow(hwnd);
            else RequestCancel(s);
            return 0;
        }
        return 0;
    }
    case WM_CLOSE:
        if (s->finished.load()) DestroyWindow(hwnd);
        else RequestCancel(s);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { RequestCancel(s); return 0; }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_DESTROY:
        s->destroyed = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void RegisterProgressClass(HINSTANCE instance) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ProgressProc;
    wc.hInstance = instance;
    wc.lpszClassName = kProgressClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(PACKED_IDI_BUILDER_ICON), IMAGE_ICON,
                                             32, 32, LR_DEFAULTCOLOR));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassExW(&wc);
    registered = true;
}

HWND PAdd(HWND parent, HINSTANCE instance, HFONT font, const wchar_t* cls, const std::wstring& text,
          DWORD style, int id, int x, int y, int w, int h, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style,
                             S(x), S(y), S(w), S(h), parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    if (c && font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

} // namespace

void BuilderApp::OnBuild() {
    SyncFromUi();

    auto showValidation = [&](const std::wstring& message, int page, int compTab) {
        page_ = page;
        if (compTab >= 0) compTab_ = compTab;
        if (page == 1) sfxSubTab_ = 0;
        RebuildUi();
        ShowMessage(message, L"Packed", MB_ICONWARNING | MB_OK);
    };

    if (state_.sources.empty()) {
        showValidation(L"请先添加要打包的文件或文件夹。", 0, compTab_);
        return;
    }
    const std::vector<packed::SourceSpec> specs = BuildSourceSpecs(state_.sources);
    if (specs.empty()) {
        showValidation(L"请至少勾选一个要打包的文件或文件夹。", 0, compTab_);
        return;
    }
    if (state_.baseName.empty()) {
        showValidation(L"请输入输出文件名（不需要输入 .exe 扩展名）。", 1, compTab_);
        return;
    }
    if (state_.outputDir.empty()) state_.outputDir = util::GetExeDir();
    if (!util::EnsureDirectory(state_.outputDir)) {
        showValidation(L"无法创建或访问输出目录：\n" + state_.outputDir + L"\n\n" + util::LastErrorText(), 1, compTab_);
        return;
    }
    if (!state_.compression.password.empty() &&
        state_.compression.password.find_first_of(L"\r\n") != std::wstring::npos) {
        showValidation(L"压缩密码不能包含换行符。", 0, 2);
        return;
    }

    uint64_t volumeSize = 0;
    int volumeCount = 1;
    std::wstring parseError;
    if (state_.splitMode == 1) {
        if (!ParseVolumeSize(state_.volumeSizeText, volumeSize, parseError)) {
            showValidation(parseError.empty() ? L"请输入有效的每卷大小。" : parseError, 0, 1);
            return;
        }
    } else if (state_.splitMode == 2) {
        if (!ParseVolumeCount(state_.volumeCountText, volumeCount, parseError)) {
            showValidation(parseError.empty() ? L"请输入有效的分卷数量。" : parseError, 0, 1);
            return;
        }
    }

    std::wstring toolError;
    if (!EnsureTools(toolError)) {
        ShowMessage(L"无法准备内置的打包工具。\n\n" + toolError, L"Packed", MB_ICONERROR | MB_OK);
        return;
    }

    packed::BuildRequest request;
    request.sfx = state_.sfx;
    for (auto& image : request.sfx.images) {
        image.originalBytes.clear();
        image.sourcePath.clear();
    }
    request.sfx.imageBytes.clear();
    request.sfx.imageFileName.clear();
    request.compression = state_.compression;
    request.sources = specs;
    request.outputDir = state_.outputDir;
    request.baseName = state_.baseName;
    if (state_.iconChoice == 1) {
        request.customIcon = util::LoadResourceBytes(instance_, PACKED_IDR_BUILDER_ICON_PACKED, RT_RCDATA);
    } else if (state_.iconChoice == 2) {
        request.customIcon = state_.customIcon;
    } else {
        // Selecting sfx.ico explicitly still gives the plain box even though
        // the packaged Packed icon is now the default and the fallback icon of
        // the SFX template itself.
        request.customIcon = util::LoadResourceBytes(instance_, PACKED_IDR_BUILDER_ICON_SFX, RT_RCDATA);
    }
    request.volumeSize = volumeSize;
    request.volumeCount = volumeCount;
    request.naming = state_.naming;
    request.volumePattern = state_.splitMode == 0 ? std::wstring() : state_.volumeNamePattern;

    packed::BuildTools tools;
    tools.sevenZipExe = util::PathJoin(toolsDir_, L"7z.exe");
    tools.sfxTemplate = util::PathJoin(toolsDir_, L"PackedSFX.exe");

    SaveState();
    RegisterProgressClass(instance_);

    ProgressSession session;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    constexpr int kProgressWidth = 268;
    constexpr int kProgressHeight = 36;
    RECT rc{0, 0, S(kProgressWidth), S(kProgressHeight)};
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    const int ww = rc.right - rc.left;
    const int wh = rc.bottom - rc.top;
    RECT ownerRect{};
    GetWindowRect(hwnd_, &ownerRect);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    // Keep the small progress window outside the main window whenever the
    // desktop has room: prefer directly below it, then to its right or left.
    int px = ownerRect.left + ((ownerRect.right - ownerRect.left) - ww) / 2;
    int py = ownerRect.bottom + 8;
    if (py + wh > work.bottom) {
        py = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - wh) / 2;
        px = ownerRect.right + 8;
        if (px + ww > work.right) {
            px = ownerRect.left - ww - 8;
            if (px < work.left) {
                px = static_cast<int>(work.right) - ww - 12;
                py = static_cast<int>(work.bottom) - wh - 12;
            }
        }
    }
    px = std::max(static_cast<int>(work.left), std::min(px, static_cast<int>(work.right) - ww));
    py = std::max(static_cast<int>(work.top), std::min(py, static_cast<int>(work.bottom) - wh));

    EnableWindow(hwnd_, FALSE);
    HWND progressWindow = CreateWindowExW(WS_EX_TOOLWINDOW, kProgressClass, L"正在打包 — Packed", style, px, py, ww, wh,
                                          hwnd_, nullptr, instance_, &session);
    if (!progressWindow) {
        EnableWindow(hwnd_, TRUE);
        ShowMessage(L"无法创建打包进度窗口。", L"Packed", MB_ICONERROR | MB_OK);
        return;
    }

    session.bar = PAdd(progressWindow, instance_, font_, PROGRESS_CLASSW, L"",
                       PBS_SMOOTH, kProgressBarId, 8, 7, kProgressWidth - 16, 22);
    SendMessageW(session.bar, PBM_SETRANGE32, 0, 100);
    SendMessageW(session.bar, PBM_SETPOS, 0, 0);

    ShowWindow(progressWindow, SW_SHOW);
    UpdateWindow(progressWindow);
    SetForegroundWindow(progressWindow);

    session.worker = std::thread([&session, &request, &tools]() {
        packed::BuildCallbacks callbacks;
        callbacks.progress = [&session](int percent) {
            {
                std::lock_guard<std::mutex> lock(session.mutex);
                session.pendingProgress = std::max(0, std::min(100, percent));
            }
            NotifyProgress(&session);
        };
        callbacks.shouldCancel = [&session]() -> bool { return session.cancel.load(); };
        packed::BuildResult result = packed::BuildSfxPackage(request, tools, callbacks);
        {
            std::lock_guard<std::mutex> lock(session.mutex);
            session.result = std::move(result);
            session.finished.store(true);
        }
        NotifyProgress(&session);
    });

    MSG msg{};
    bool quitReceived = false;
    WPARAM quitCode = 0;
    for (;;) {
        if (session.destroyed) break;
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got > 0) {
            if (!IsDialogMessageW(progressWindow, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else if (got == 0) {
            quitReceived = true;
            quitCode = msg.wParam;
            break;
        } else {
            break;
        }
    }
    if (session.worker.joinable()) session.worker.join();
    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);
    if (quitReceived) PostQuitMessage(static_cast<int>(quitCode));

    const packed::BuildResult result = std::move(session.result);
    const bool wasCancelled = session.cancel.load();
    if (result.ok) {
        std::wstring message = L"打包完成！已生成以下文件：\n\n";
        for (const auto& output : result.outputs) message += L"· " + output + L"\n";
        message += L"\n是否打开输出目录？";
        int answer = MessageBoxW(hwnd_, message.c_str(), L"Packed", MB_YESNO | MB_ICONINFORMATION);
        SaveState();
        SetFooterStatus(L"打包完成，共生成 " + std::to_wstring(result.outputs.size()) + L" 个文件。");
        if (answer == IDYES) OpenFolder(request.outputDir);
    } else if (wasCancelled || result.error == L"已取消打包。") {
        SetFooterStatus(L"已取消打包。");
        ShowMessage(L"已取消打包，没有发布不完整的输出文件。", L"Packed", MB_ICONINFORMATION | MB_OK);
    } else {
        std::wstring text = L"打包失败。\n\n" + result.error;
        std::wstring log = result.log;
        if (!log.empty()) {
            if (log.size() > 4000) log = log.substr(log.size() - 4000);
            text += L"\n\n--- 日志（最后部分）---\n" + log;
        }
        SetFooterStatus(L"打包失败。");
        ShowMessage(text, L"Packed", MB_ICONERROR | MB_OK);
    }
}

} // namespace builder
