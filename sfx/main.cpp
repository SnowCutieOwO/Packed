#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <gdiplus.h>
#include <mmsystem.h>

#include "../common/config.h"
#include "../common/image.h"
#include "../common/process.h"
#include "../common/resource_ids.h"
#include "../common/util.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shlwapi.lib")

namespace {

using packed::SfxConfig;
using packed::SfxFooter;

constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_PROGRESS = WM_APP + 2;
constexpr UINT WM_APP_DONE = WM_APP + 3;

constexpr int IDC_PATH_EDIT = 2001;
constexpr int IDC_BROWSE = 2002;
constexpr int IDC_START = 2003;
constexpr int IDC_PAUSE = 2004;
constexpr int IDC_CANCEL = 2005;
constexpr int IDC_DONE = 2006;
constexpr int IDC_CHECK_RUN = 2007;
constexpr int IDC_CHECK_SHORTCUT = 2008;
constexpr int IDC_PROGRESS = 2009;
constexpr int IDC_LOG = 2010;
constexpr int IDC_BODY = 2011;
constexpr int IDC_IMAGE = 2012;
constexpr int IDC_IMAGE_PANEL = 2020; // + direction 0..3
constexpr int IDC_PWD = 3001;

HINSTANCE g_instance = nullptr;
int g_dpi = 96;

int S(int value) { return MulDiv(value, g_dpi, 96); }

std::wstring WindowText(HWND hwnd) {
    if (!hwnd) return {};
    int length = GetWindowTextLengthW(hwnd);
    std::wstring text(length + 1, L'\0');
    GetWindowTextW(hwnd, text.data(), length + 1);
    text.resize(length);
    return text;
}

std::wstring ExpandEnv(const std::wstring& text) {
    if (text.empty()) return text;
    DWORD size = ExpandEnvironmentStringsW(text.c_str(), nullptr, 0);
    if (size == 0) return text;
    std::wstring out(size, L'\0');
    DWORD got = ExpandEnvironmentStringsW(text.c_str(), out.data(), size);
    if (got == 0 || got > size) return text;
    out.resize(got > 0 ? got - 1 : 0);
    return out;
}

std::wstring FullPathOf(const std::wstring& input) {
    std::wstring text = util::Trim(input);
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = text.substr(1, text.size() - 2);
    text = ExpandEnv(text);
    if (text.empty()) return {};
    DWORD need = GetFullPathNameW(text.c_str(), 0, nullptr, nullptr);
    if (need == 0) return {};
    std::wstring out(need, L'\0');
    DWORD got = GetFullPathNameW(text.c_str(), need, out.data(), nullptr);
    if (got == 0 || got >= need) return {};
    out.resize(got);
    while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
    return out;
}

bool DirectoryHasEntries(const std::wstring& path) {
    WIN32_FIND_DATAW data{};
    HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if (wcscmp(data.cFileName, L".") != 0 && wcscmp(data.cFileName, L"..") != 0) {
            found = true;
            break;
        }
    } while (FindNextFileW(search, &data));
    FindClose(search);
    return found;
}

std::wstring LastUsefulLines(const std::string& out, const std::string& err, size_t maxLines = 4) {
    std::string combined = out;
    combined.push_back('\n');
    combined += err;
    std::vector<std::wstring> lines;
    std::wstring current;
    for (unsigned char c : combined) {
        if (c == '\r' || c == '\n') {
            if (!current.empty()) {
                lines.push_back(util::Trim(current));
                current.clear();
            }
        } else if (c != '\b' && c >= 32) {
            current.push_back(static_cast<wchar_t>(c));
        }
    }
    if (!current.empty()) lines.push_back(util::Trim(current));
    std::wstring result;
    size_t start = lines.size() > maxLines ? lines.size() - maxLines : 0;
    for (size_t i = start; i < lines.size(); ++i) {
        if (lines[i].empty()) continue;
        if (!result.empty()) result += L" | ";
        result += lines[i];
    }
    if (result.size() > 800) result = result.substr(result.size() - 800);
    return result;
}

bool LaunchCommandLine(const std::wstring& rawCommand, const std::wstring& workDir, std::wstring& error) {
    std::wstring command = util::Trim(ExpandEnv(rawCommand));
    if (command.empty()) {
        error = L"命令为空";
        return false;
    }
    std::wstring mutableCommand = command;
    // A configured launcher is usually relative to the extraction directory
    // (for example "app\launcher.exe"). CreateProcess resolves a relative
    // executable against the *parent* process working directory, not against
    // lpCurrentDirectory, so rewrite the first argument to an absolute path
    // when it names a file in the freshly extracted directory.
    int argCount = 0;
    LPWSTR* parsed = CommandLineToArgvW(command.c_str(), &argCount);
    if (parsed && argCount > 0) {
        std::wstring exe = parsed[0];
        bool absolute = (exe.size() >= 3 && exe[1] == L':') ||
                        (!exe.empty() && (exe[0] == L'\\' || exe[0] == L'/')) ||
                        exe.rfind(L"\\\\", 0) == 0;
        if (!absolute && util::IsDirectory(workDir)) {
            std::wstring candidate = util::PathJoin(workDir, exe);
            if (util::PathExists(candidate) && !util::IsDirectory(candidate)) {
                std::vector<std::wstring> rebuilt;
                rebuilt.push_back(candidate);
                for (int i = 1; i < argCount; ++i) rebuilt.push_back(parsed[i]);
                mutableCommand = util::FormatCommandLine(rebuilt);
            }
        }
        LocalFree(parsed);
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cwd = util::IsDirectory(workDir) ? workDir : util::GetExeDir();
    BOOL created = CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                  cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    if (created) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    DWORD createError = GetLastError();
    // Fall back to ShellExecute for documents, folders, URLs and file associations.
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.nShow = SW_SHOWNORMAL;
    sei.lpFile = command.c_str();
    sei.lpDirectory = cwd.empty() ? nullptr : cwd.c_str();
    if (ShellExecuteExW(&sei)) {
        if (sei.hProcess) CloseHandle(sei.hProcess);
        return true;
    }
    error = util::Win32Error(createError) + L"（" + command + L"）";
    return false;
}

std::wstring CreateShortcuts(const SfxConfig& cfg, const std::wstring& destination) {
    if (cfg.shortcuts.empty()) return {};
    std::wstring desktop = util::GetDesktopDir();
    if (desktop.empty()) return L"无法定位桌面目录，快捷方式未创建。\r\n";
    std::wstring failures;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (const auto& sc : cfg.shortcuts) {
        std::wstring target = util::Trim(ExpandEnv(sc.target));
        if (target.size() >= 2 && target.front() == L'"' && target.back() == L'"')
            target = target.substr(1, target.size() - 2);
        if (target.empty()) continue;
        std::filesystem::path tp(target);
        if (!tp.is_absolute()) tp = std::filesystem::path(destination) / tp;
        std::error_code ec;
        std::filesystem::path absolute = std::filesystem::weakly_canonical(tp, ec);
        if (ec) absolute = tp;
        if (!std::filesystem::exists(absolute, ec)) {
            failures += L"找不到快捷方式目标：" + absolute.wstring() + L"\r\n";
            continue;
        }
        std::wstring name = util::Trim(sc.name);
        if (name.empty()) name = absolute.stem().wstring();
        for (auto& ch : name) {
            if (wcschr(L"<>:\"/\\|?*", ch) != nullptr || ch < 32) ch = L'_';
        }
        if (name.empty()) name = L"快捷方式";
        if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".lnk") != 0) name += L".lnk";
        std::wstring lnkPath = util::PathJoin(desktop, name);
        IShellLinkW* link = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                      reinterpret_cast<void**>(&link));
        if (FAILED(hr) || !link) {
            failures += L"无法创建快捷方式：" + name + L"\r\n";
            continue;
        }
        link->SetPath(absolute.c_str());
        std::wstring parent = absolute.parent_path().wstring();
        link->SetWorkingDirectory(parent.c_str());
        link->SetDescription(L"由 Packed 自解压程序创建");
        IPersistFile* file = nullptr;
        hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file));
        if (SUCCEEDED(hr) && file) {
            hr = file->Save(lnkPath.c_str(), TRUE);
            if (FAILED(hr)) {
                // Managed desktops may deny writes to the desktop while still
                // allowing the freshly extracted directory. Keep the feature
                // useful there instead of leaving no shortcut at all.
                std::wstring fallback = util::PathJoin(destination, name);
                HRESULT fallbackResult = file->Save(fallback.c_str(), TRUE);
                if (SUCCEEDED(fallbackResult)) hr = fallbackResult;
            }
            file->Release();
        }
        link->Release();
        if (FAILED(hr)) {
            wchar_t code[24] = {};
            swprintf_s(code, L"0x%08X", static_cast<unsigned int>(hr));
            failures += L"保存快捷方式失败（" + std::wstring(code) + L"）：" + lnkPath + L"\r\n";
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return failures;
}

HBITMAP LoadThumbnail(const std::vector<uint8_t>& bytes, int maxWidth, int maxHeight, int& outWidth, int& outHeight) {
    outWidth = outHeight = 0;
    if (bytes.empty()) return nullptr;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!memory) return nullptr;
    void* target = GlobalLock(memory);
    if (!target) {
        GlobalFree(memory);
        return nullptr;
    }
    std::memcpy(target, bytes.data(), bytes.size());
    GlobalUnlock(memory);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream)) || !stream) {
        GlobalFree(memory);
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> bitmap(Gdiplus::Bitmap::FromStream(stream, FALSE));
    if (!bitmap || bitmap->GetLastStatus() != Gdiplus::Ok) {
        stream->Release();
        return nullptr;
    }
    int width = static_cast<int>(bitmap->GetWidth());
    int height = static_cast<int>(bitmap->GetHeight());
    if (width <= 0 || height <= 0) {
        stream->Release();
        return nullptr;
    }
    double scale = std::min({1.0, static_cast<double>(maxWidth) / width, static_cast<double>(maxHeight) / height});
    outWidth = std::max(1, static_cast<int>(std::lround(width * scale)));
    outHeight = std::max(1, static_cast<int>(std::lround(height * scale)));
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = outWidth;
    bmi.bmiHeader.biHeight = -outHeight;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP result = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (result) {
        HDC dc = CreateCompatibleDC(screen);
        HGDIOBJ old = SelectObject(dc, result);
        {
            Gdiplus::Graphics graphics(dc);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            Gdiplus::SolidBrush background(Gdiplus::Color(255, 255, 255));
            graphics.FillRectangle(&background, 0, 0, outWidth, outHeight);
            graphics.DrawImage(bitmap.get(), 0, 0, outWidth, outHeight);
        }
        SelectObject(dc, old);
        DeleteDC(dc);
    }
    ReleaseDC(nullptr, screen);
    stream->Release();
    if (!result) outWidth = outHeight = 0;
    return result;
}

// ---------------- Password dialog template ----------------
class TemplateBuilder {
public:
    std::vector<BYTE> bytes;

    void Put16(WORD v) {
        bytes.push_back(static_cast<BYTE>(v & 0xFF));
        bytes.push_back(static_cast<BYTE>((v >> 8) & 0xFF));
    }
    void Put32(DWORD v) {
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<BYTE>((v >> (8 * i)) & 0xFF));
    }
    void Align4() {
        while (bytes.size() % 4 != 0) bytes.push_back(0);
    }
    void PutString(const wchar_t* s) {
        do {
            Put16(static_cast<WORD>(*s));
        } while (*s++ != L'\0');
    }
    void Begin(DWORD style, DWORD exStyle, WORD count, short x, short y, short cx, short cy,
               const wchar_t* title, WORD fontPoint, const wchar_t* face) {
        Put32(style);
        Put32(exStyle);
        Put16(count);
        Put16(static_cast<WORD>(x));
        Put16(static_cast<WORD>(y));
        Put16(static_cast<WORD>(cx));
        Put16(static_cast<WORD>(cy));
        Put16(0); // menu
        Put16(0); // default dialog class
        PutString(title);
        Put16(fontPoint);
        PutString(face);
    }
    void Item(DWORD style, DWORD exStyle, short x, short y, short cx, short cy, WORD id, WORD atom,
              const wchar_t* text) {
        Align4();
        Put32(style);
        Put32(exStyle);
        Put16(static_cast<WORD>(x));
        Put16(static_cast<WORD>(y));
        Put16(static_cast<WORD>(cx));
        Put16(static_cast<WORD>(cy));
        Put16(id);
        Put16(0xFFFF);
        Put16(atom);
        PutString(text);
        Put16(0); // no creation data
    }
};

INT_PTR CALLBACK PasswordDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        SetDlgItemTextW(hwnd, IDC_PWD, L"");
        SetFocus(GetDlgItem(hwnd, IDC_PWD));
        return FALSE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDOK) {
            auto* password = reinterpret_cast<std::wstring*>(GetWindowLongPtrW(hwnd, DWLP_USER));
            std::wstring text = WindowText(GetDlgItem(hwnd, IDC_PWD));
            if (text.empty()) {
                MessageBoxW(hwnd, L"请输入解压密码。", L"Packed", MB_OK | MB_ICONINFORMATION);
                SetFocus(GetDlgItem(hwnd, IDC_PWD));
                return TRUE;
            }
            if (password) *password = text;
            EndDialog(hwnd, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    case WM_CLOSE:
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

bool PromptPassword(HWND owner, std::wstring& password) {
    const DWORD dlgStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER;
    const DWORD child = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    TemplateBuilder b;
    b.Begin(dlgStyle, 0, 4, 0, 0, 250, 92, L"请输入解压密码", 9, L"SimSun");
    b.Item(WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 10, 10, 230, 12, static_cast<WORD>(-1), 0x0084,
           L"该压缩包已加密，请输入解压密码：");
    b.Item(child | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 10, 26, 230, 14, IDC_PWD, 0x0081, L"");
    b.Item(WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 124, 54, 52, 16, IDOK, 0x0080, L"确定");
    b.Item(WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 188, 54, 52, 16, IDCANCEL, 0x0080, L"取消");
    for (;;) {
        password.clear();
        INT_PTR result = DialogBoxIndirectParamW(g_instance, reinterpret_cast<LPCDLGTEMPLATEW>(b.bytes.data()),
                                                 owner, PasswordDialogProc, reinterpret_cast<LPARAM>(&password));
        if (result != IDOK) return false;
        if (!password.empty()) return true;
    }
}

struct WorkerDone {
    bool success = false;
    bool cancelled = false;
    std::wstring error;
};

class App {
public:
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    SfxConfig cfg;
    SfxFooter footer{};
    std::wstring exePath;
    std::wstring exeDir;
    std::wstring exeStem;
    std::wstring defaultDest;
    std::wstring destInput;
    std::wstring dest;
    std::wstring tempDir;
    std::wstring archivePath;
    std::wstring sevenZipExe;
    std::wstring logText;
    std::wstring loadError;

    enum class Stage { Start, Extracting, Completed };
    Stage stage = Stage::Start;
    int progressValue = 0;
    bool runChecked = false;
    bool shortcutChecked = false;
    bool pendingClose = false;

    HFONT uiFont = nullptr;
    HFONT logFont = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH whiteBrush = nullptr;
    HBITMAP screenshot = nullptr;
    int imageWidth = 0;
    int imageHeight = 0;
    HICON iconBig = nullptr;
    HICON iconSmall = nullptr;

    std::vector<HWND> controls;
    HWND hPath = nullptr;
    HWND hBrowse = nullptr;
    HWND hStart = nullptr;
    HWND hPause = nullptr;
    HWND hCancel = nullptr;
    HWND hDone = nullptr;
    HWND hRun = nullptr;
    HWND hShortcut = nullptr;
    HWND hProgress = nullptr;
    HWND hLog = nullptr;

    std::thread worker;
    std::atomic<bool> cancelRequested{false};
    std::atomic<bool> paused{false};
    std::atomic<DWORD> workerPid{0};

    ~App() {
        if (worker.joinable()) {
            cancelRequested = true;
            DWORD pid = workerPid.load();
            if (pid) util::SuspendProcess(pid, false);
            worker.join();
        }
        if (screenshot) DeleteObject(screenshot);
        if (uiFont) DeleteObject(uiFont);
        if (logFont) DeleteObject(logFont);
        if (bgBrush) DeleteObject(bgBrush);
        if (iconBig) DestroyIcon(iconBig);
        if (iconSmall) DestroyIcon(iconSmall);
        if (!tempDir.empty()) util::RemoveTree(tempDir);
    }

    bool LoadSelf() {
        exePath = util::GetExePath();
        exeDir = std::filesystem::path(exePath).parent_path().wstring();
        exeStem = util::RemoveExtension(util::FileName(exePath));
        defaultDest = util::PathJoin(exeDir, exeStem.empty() ? L"Packed" : exeStem);
        destInput = defaultDest;
        if (!packed::ReadFooterFromFile(exePath, footer, &loadError)) return false;
        bool sizeOk = false;
        uint64_t fileSize = util::FileSize(exePath, &sizeOk);
        if (!sizeOk || footer.stubSize > footer.configOffset ||
            footer.configOffset + footer.configSize + sizeof(SfxFooter) != fileSize) {
            loadError = L"自解压文件结构无效或已损坏";
            return false;
        }
        HANDLE file = CreateFileW(exePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            loadError = L"无法打开自解压文件：" + util::LastErrorText();
            return false;
        }
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(footer.configOffset);
        std::string configText(footer.configSize, '\0');
        DWORD read = 0;
        BOOL ok = SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) &&
                  ReadFile(file, configText.data(), footer.configSize, &read, nullptr) && read == footer.configSize;
        CloseHandle(file);
        if (!ok) {
            loadError = L"无法读取内嵌配置：" + util::LastErrorText();
            return false;
        }
        uint32_t crc = util::Crc32(configText.data(), configText.size());
        if (crc != footer.configCrc) {
            loadError = L"内嵌配置校验失败，文件可能已损坏";
            return false;
        }
        std::wstring parseError;
        if (!packed::ParseSfxConfig(configText, cfg, &parseError)) {
            loadError = parseError.empty() ? L"无法解析内嵌配置" : parseError;
            return false;
        }
        if (cfg.totalPayloadSize != footer.totalPayloadSize || cfg.payloadCrc != footer.payloadCrc) {
            loadError = L"内嵌配置与数据尾记录不一致，文件可能已损坏";
            return false;
        }
        if (cfg.volumes.empty()) {
            loadError = L"内嵌配置缺少分卷信息";
            return false;
        }
        uint64_t firstChunk = footer.configOffset - footer.stubSize;
        if (firstChunk > footer.totalPayloadSize || footer.totalPayloadSize == 0) {
            loadError = L"压缩数据长度无效";
            return false;
        }
        // Directional pictures are painted directly from cfg.images at their
        // natural size by BuildUi/WM_DRAWITEM.  The old single-image cache is
        // intentionally unused (legacy configs are migrated to images[0]).
        screenshot = nullptr;
        imageWidth = imageHeight = 0;
        // Extract the private 7-Zip console host and its DLL to a unique temp folder.
        if (!util::CreateUniqueTempDir(L"sfx", tempDir)) {
            loadError = L"无法创建临时工作目录：" + util::LastErrorText();
            return false;
        }
        sevenZipExe = util::PathJoin(tempDir, L"7z.exe");
        archivePath = util::PathJoin(tempDir, L"payload.7z");
        std::vector<uint8_t> exeBytes =
            util::LoadPackedResourceBytes(instance, PACKED_IDR_SEVENZIP_EXE, RT_RCDATA);
        std::vector<uint8_t> dllBytes =
            util::LoadPackedResourceBytes(instance, PACKED_IDR_SEVENZIP_DLL, RT_RCDATA);
        if (exeBytes.empty() || dllBytes.empty()) {
            loadError = L"自解压程序缺少内置解压引擎";
            return false;
        }
        if (!util::WriteFileBytes(sevenZipExe, exeBytes.data(), exeBytes.size(), true) ||
            !util::WriteFileBytes(util::PathJoin(tempDir, L"7z.dll"), dllBytes.data(), dllBytes.size(), true)) {
            loadError = L"无法释放内置解压引擎：" + util::LastErrorText();
            return false;
        }
        return true;
    }

    bool CreateMainWindow(int showCommand) {
        g_dpi = GetDpiForSystem();
        if (g_dpi <= 0) g_dpi = 96;
        uiFont = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             L"SimSun");
        logFont = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_DONTCARE,
                              L"SimSun");
        bgBrush = CreateSolidBrush(GetSysColor(COLOR_BTNFACE));
        whiteBrush = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        iconBig = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(PACKED_IDI_SFX_ICON), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
        iconSmall = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(PACKED_IDI_SFX_ICON), IMAGE_ICON,
                                                  GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = instance;
        wc.hIcon = iconBig;
        wc.hIconSm = iconSmall;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = bgBrush;
        wc.lpszClassName = L"PackedSfxWindowClass";
        RegisterClassExW(&wc);

        hwnd = CreateWindowExW(0, wc.lpszClassName, L"解压界面",
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT,
                               S(400), S(280), nullptr, nullptr, instance, this);
        if (!hwnd) {
            loadError = L"无法创建自解压窗口：" + util::LastErrorText();
            return false;
        }
        BuildUi();
        // Center on the primary work area.
        RECT windowRect{};
        GetWindowRect(hwnd, &windowRect);
        int w = windowRect.right - windowRect.left;
        int h = windowRect.bottom - windowRect.top;
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int x = work.left + ((work.right - work.left) - w) / 2;
        int y = work.top + ((work.bottom - work.top) - h) / 2;
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(hwnd, showCommand);
        UpdateWindow(hwnd);
        return true;
    }

    void SetClientSize(int width, int height) {
        RECT rc{0, 0, width, height};
        DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
        DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
        AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, g_dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    HWND MakeControl(const wchar_t* klass, const wchar_t* text, DWORD style, DWORD exStyle, int x, int y, int w,
                     int h, int id, HFONT font = nullptr) {
        HWND control = CreateWindowExW(exStyle, klass, text, style | WS_CHILD | WS_VISIBLE, S(x), S(y), S(w), S(h),
                                       hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        if (control) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : uiFont), TRUE);
            controls.push_back(control);
        }
        return control;
    }

    int MeasureBody(const std::wstring& text, int width) {
        if (text.empty()) return 0;
        HDC dc = GetDC(hwnd);
        HGDIOBJ old = SelectObject(dc, uiFont);
        RECT rc{0, 0, S(width), 0};
        DrawTextW(dc, text.c_str(), -1, &rc, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS | DT_CALCRECT);
        SelectObject(dc, old);
        ReleaseDC(hwnd, dc);
        int h = MulDiv(rc.bottom - rc.top, 96, g_dpi);
        if (h < 20) h = 20;
        if (h > 240) h = 240;
        return h + 4;
    }

    void BuildUi() {
        if (!hwnd) return;
        SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);
        if (hPath) destInput = WindowText(hPath);
        if (hRun) runChecked = SendMessageW(hRun, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (hShortcut) shortcutChecked = SendMessageW(hShortcut, BM_GETCHECK, 0, 0) == BST_CHECKED;
        for (HWND control : controls) if (control) DestroyWindow(control);
        controls.clear();
        hPath = hBrowse = hStart = hPause = hCancel = hDone = hRun = hShortcut = hProgress = hLog = nullptr;

        int stepIndex = stage == Stage::Start ? 0 : (stage == Stage::Extracting ? 1 : 2);
        // In the single-window presentation the caption belongs to the one
        // persistent window, so it must not change as that window advances
        // through start / extracting / finished.  Use the middle-stage title
        // (the default "解压界面") for all three states in this mode.
        std::wstring caption = cfg.oneWindow ? cfg.steps[1].title : cfg.steps[stepIndex].title;
        if (caption.empty()) caption = L"解压界面";
        SetWindowTextW(hwnd, caption.c_str());

        // Compact classic-dialog layout.  builder/preview.cpp mirrors these
        // metrics so the editor's live sample matches the generated SFX.
        const int W = 400;
        const int left = 16;
        const int contentWidth = W - left * 2;
        int y = 10;

        if (screenshot && imageWidth > 0 && imageHeight > 0) {
            int logicalW = std::max(1, MulDiv(imageWidth, 96, g_dpi));
            int logicalH = std::max(1, MulDiv(imageHeight, 96, g_dpi));
            int imgX = (W - logicalW) / 2;
            HWND image = MakeControl(L"STATIC", nullptr, SS_BITMAP | SS_CENTERIMAGE, 0, imgX, y, logicalW, logicalH,
                                     IDC_IMAGE);
            if (image) {
                SendMessageW(image, STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(screenshot));
                y += logicalH + 10;
            }
        }

        const std::wstring& body = cfg.steps[stepIndex].body;
        if (!body.empty()) {
            int bodyHeight = MeasureBody(body, contentWidth);
            HWND hBody = MakeControl(L"STATIC", body.c_str(), SS_LEFT | SS_NOPREFIX, 0, left, y, contentWidth,
                                     bodyHeight, IDC_BODY);
            (void)hBody;
            y += bodyHeight + 6;
        }

        if (stage == Stage::Start && cfg.allowPathSelect) {
            const int pathHeight = 24;
            const int labelWidth = 42;
            const int gap = 4;
            const int browseWidth = 56;
            const int browseX = left + contentWidth - browseWidth;
            const int editX = left + labelWidth + gap;
            MakeControl(L"STATIC", L"解压至", SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, 0, left, y, labelWidth,
                        pathHeight, -1);
            hPath = MakeControl(L"EDIT", destInput.c_str(), WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE,
                                editX, y, browseX - gap - editX, pathHeight, IDC_PATH_EDIT);
            hBrowse = MakeControl(L"BUTTON", L"浏览…", WS_TABSTOP | BS_PUSHBUTTON, 0, browseX, y, browseWidth,
                                  pathHeight,
                                  IDC_BROWSE);
            y += pathHeight + 8;
        }

        if (stage == Stage::Completed) {
            bool any = false;
            if (!cfg.runProgram.empty()) {
                hRun = MakeControl(L"BUTTON", L"运行程序", WS_TABSTOP | BS_AUTOCHECKBOX, 0, left, y, contentWidth, 22,
                                   IDC_CHECK_RUN);
                if (hRun) SendMessageW(hRun, BM_SETCHECK, runChecked ? BST_CHECKED : BST_UNCHECKED, 0);
                y += 24;
                any = true;
            }
            if (!cfg.shortcuts.empty()) {
                hShortcut = MakeControl(L"BUTTON", L"创建快捷方式", WS_TABSTOP | BS_AUTOCHECKBOX, 0, left, y,
                                        contentWidth, 22, IDC_CHECK_SHORTCUT);
                if (hShortcut) SendMessageW(hShortcut, BM_SETCHECK, shortcutChecked ? BST_CHECKED : BST_UNCHECKED, 0);
                y += 24;
                any = true;
            }
            if (any) y += 2;
        }

        // Progress belongs to extraction itself: in the three-window flow it
        // is shown on the extracting page, and in the persistent one-window
        // flow it appears once extraction starts and stays full on completion.
        // It is never drawn on the initial start screen.
        bool showProgressBar = (stage == Stage::Extracting ||
                                (cfg.oneWindow && stage == Stage::Completed)) &&
                               cfg.showProgress;
        if (showProgressBar) {
            hProgress = MakeControl(PROGRESS_CLASSW, L"", PBS_SMOOTH, 0, left, y, contentWidth, 14, IDC_PROGRESS);
            if (hProgress) {
                SendMessageW(hProgress, PBM_SETRANGE32, 0, 100);
                SendMessageW(hProgress, PBM_SETPOS, progressValue, 0);
            }
            y += 14 + 8;
        }

        bool showLogBox = (stage == Stage::Extracting || cfg.oneWindow) && cfg.showLog;
        if (showLogBox) {
            MakeControl(L"STATIC", L"日志", SS_LEFT | SS_NOPREFIX, 0, left, y, contentWidth, 18, -1);
            y += 20;
            int logHeight = cfg.oneWindow ? 92 : 108;
            hLog = MakeControl(L"EDIT", logText.c_str(),
                               WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
                               WS_EX_CLIENTEDGE, left, y, contentWidth, logHeight, IDC_LOG, logFont);
            y += logHeight + 8;
        }

        y += 2;
        int buttonY = y;
        int buttonW = 68;
        int buttonH = 26;
        if (stage == Stage::Start) {
            hStart = MakeControl(L"BUTTON", L"开始", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, W - left - buttonW, buttonY,
                                 buttonW, buttonH, IDC_START);
        } else if (stage == Stage::Extracting) {
            hCancel = MakeControl(L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON, 0, W - left - buttonW, buttonY,
                                  buttonW, buttonH, IDC_CANCEL);
            hPause = MakeControl(L"BUTTON", L"暂停", WS_TABSTOP | BS_PUSHBUTTON, 0,
                                 W - left - buttonW * 2 - 6, buttonY, buttonW, buttonH, IDC_PAUSE);
        } else {
            hDone = MakeControl(L"BUTTON", L"完成", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, W - left - buttonW, buttonY,
                                buttonW, buttonH, IDC_DONE);
        }
        // Direction pictures use their natural pixel dimensions.  The same
        // sizing model as builder/preview.cpp:
        //   top/bottom add height; left/right add width;
        //   the other axis grows to the largest picture (or stays at the UI's
        //   default size if it is already larger).  The default UI remains
        //   centred in the middle cell, and pictures are never stretched.
        const int contentH = buttonY + buttonH + 12;
        int pictureW[4] = {}, pictureH[4] = {};
        for (size_t i = 0; i < cfg.images.size(); ++i) {
            if (!cfg.images[i].enabled) continue;
            int pixelsW = 0, pixelsH = 0;
            if (!packed::ImageDimensions(cfg.images[i].imageBytes, pixelsW, pixelsH)) {
                pixelsW = 120;
                pixelsH = 84;
            }
            pictureW[i] = (pixelsW * 96 + g_dpi - 1) / g_dpi;
            pictureH[i] = (pixelsH * 96 + g_dpi - 1) / g_dpi;
        }
        const int midW = std::max({W, pictureW[0], pictureW[1]});
        const int leftW = pictureW[2];
        const int rightW = pictureW[3];
        const int topH = pictureH[0];
        const int bottomH = pictureH[1];
        const int midH = std::max({contentH, pictureH[2], pictureH[3]});
        const int totalW = midW + leftW + rightW;
        const int totalH = topH + midH + bottomH;
        const int contentDX = leftW + (midW - W) / 2;
        const int contentDY = topH + (midH - contentH) / 2;
        if (contentDX != 0 || contentDY != 0) {
            for (HWND control : controls) {
                RECT cr{};
                GetWindowRect(control, &cr);
                MapWindowPoints(HWND_DESKTOP, hwnd, reinterpret_cast<POINT*>(&cr), 2);
                int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
                SetWindowPos(control, nullptr, cr.left + S(contentDX), cr.top + S(contentDY), cw, ch,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        struct PicturePanel { int dir, x, y, w, h; };
        std::vector<PicturePanel> panels;
        if (pictureW[0] > 0)
            panels.push_back({0, (totalW - pictureW[0]) / 2, 0, pictureW[0], pictureH[0]});
        if (pictureW[1] > 0)
            panels.push_back({1, (totalW - pictureW[1]) / 2, topH + midH, pictureW[1], pictureH[1]});
        if (pictureW[2] > 0)
            panels.push_back({2, 0, topH + (midH - pictureH[2]) / 2, pictureW[2], pictureH[2]});
        if (pictureW[3] > 0) {
            const int x = midW + leftW;
            panels.push_back({3, x, topH + (midH - pictureH[3]) / 2, pictureW[3], pictureH[3]});
        }
        for (const auto& panel : panels) {
            MakeControl(L"STATIC", L"", SS_OWNERDRAW, 0, panel.x, panel.y, panel.w, panel.h,
                        IDC_IMAGE_PANEL + panel.dir);
        }
        SetClientSize(S(totalW), S(totalH));
        SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(hwnd, nullptr, TRUE);
        if (stage == Stage::Start) {
            if (hPath) SetFocus(hPath);
            else if (hStart) SetFocus(hStart);
        } else if (stage == Stage::Extracting) {
            if (hPause) SetFocus(hPause);
        } else if (stage == Stage::Completed) {
            if (hDone) SetFocus(hDone);
        }
    }

    void AddLog(const std::wstring& text) {
        if (text.empty()) return;
        bool trimmed = false;
        if (!logText.empty()) logText += L"\r\n";
        logText += text;
        if (logText.size() > 180000) {
            size_t cut = logText.find(L'\n', logText.size() - 120000);
            if (cut != std::wstring::npos) logText.erase(0, cut + 1);
            else logText.erase(0, logText.size() - 120000);
            trimmed = true;
        }
        if (hLog) {
            if (trimmed) {
                SetWindowTextW(hLog, logText.c_str());
                int len = GetWindowTextLengthW(hLog);
                SendMessageW(hLog, EM_SETSEL, len, len);
                SendMessageW(hLog, EM_SCROLLCARET, 0, 0);
            } else {
                int len = GetWindowTextLengthW(hLog);
                std::wstring addition = (len > 0 ? L"\r\n" : L"") + text;
                SendMessageW(hLog, EM_SETSEL, len, len);
                SendMessageW(hLog, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(addition.c_str()));
                SendMessageW(hLog, EM_SCROLLCARET, 0, 0);
            }
        }
    }

    void SetProgress(int value) {
        progressValue = std::max(0, std::min(100, value));
        if (hProgress) SendMessageW(hProgress, PBM_SETPOS, progressValue, 0);
    }

    void OnBrowse() {
        std::wstring initial = hPath ? util::Trim(WindowText(hPath)) : destInput;
        IFileOpenDialog* dialog = nullptr;
        std::wstring chosen;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                       reinterpret_cast<void**>(&dialog))) && dialog) {
            DWORD options = 0;
            dialog->GetOptions(&options);
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            if (!initial.empty()) {
                IShellItem* folder = nullptr;
                if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_IShellItem,
                                                          reinterpret_cast<void**>(&folder))) && folder) {
                    dialog->SetFolder(folder);
                    folder->Release();
                }
            }
            if (SUCCEEDED(dialog->Show(hwnd))) {
                IShellItem* result = nullptr;
                if (SUCCEEDED(dialog->GetResult(&result)) && result) {
                    PWSTR raw = nullptr;
                    if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &raw)) && raw) {
                        chosen = raw;
                        CoTaskMemFree(raw);
                    }
                    result->Release();
                }
            }
            dialog->Release();
        }
        if (!chosen.empty()) {
            destInput = chosen;
            if (hPath) SetWindowTextW(hPath, chosen.c_str());
        }
    }

    void OnStart() {
        if (stage != Stage::Start) return;
        std::wstring input = (cfg.allowPathSelect && hPath) ? WindowText(hPath) : destInput;
        destInput = input;
        std::wstring target = FullPathOf(input);
        if (target.empty()) {
            MessageBoxW(hwnd, L"请输入有效的解压目录。", L"Packed", MB_OK | MB_ICONWARNING);
            return;
        }
        if (util::PathExists(target) && !util::IsDirectory(target)) {
            MessageBoxW(hwnd, L"解压路径是一个文件，请选择文件夹。", L"Packed", MB_OK | MB_ICONWARNING);
            return;
        }
        std::wstring overwriteArg = L"-aoa";
        if (util::IsDirectory(target) && DirectoryHasEntries(target)) {
            if (cfg.duplicateMode == 0) {
                int answer = MessageBoxW(hwnd,
                                         L"目标目录中已经存在文件。\n\n是：覆盖已有文件\n否：跳过已有文件\n取消：返回",
                                         L"遇到重复文件", MB_YESNOCANCEL | MB_ICONQUESTION);
                if (answer == IDCANCEL) return;
                overwriteArg = (answer == IDYES) ? L"-aoa" : L"-aos";
            } else {
                overwriteArg = (cfg.duplicateMode == 1) ? L"-aoa" : L"-aos";
            }
        }
        std::wstring password;
        if (cfg.encrypted) {
            if (!PromptPassword(hwnd, password)) return;
        }
        if (!util::EnsureDirectory(target)) {
            MessageBoxW(hwnd, (L"无法创建解压目录：" + util::LastErrorText()).c_str(), L"Packed", MB_OK | MB_ICONERROR);
            return;
        }
        dest = target;
        destInput = target;
        progressValue = 0;
        logText.clear();
        runChecked = false;
        shortcutChecked = false;
        pendingClose = false;
        cancelRequested = false;
        paused = false;
        workerPid = 0;
        AddLog(L"开始解压到 " + dest);
        for (const auto& trigger : cfg.triggers) {
            if (trigger.stage != L"before") continue;
            std::wstring error;
            if (LaunchCommandLine(trigger.command, dest, error)) AddLog(L"[解压前触发] " + trigger.command);
            else AddLog(L"[解压前触发失败] " + error);
        }
        stage = Stage::Extracting;
        BuildUi();
        worker = std::thread([this, target, overwriteArg, password]() { WorkerExtract(target, overwriteArg, password); });
    }

    bool BuildPayloadArchive(std::wstring& error, const std::wstring& passwordUnused = L"") {
        (void)passwordUnused;
        HANDLE out = CreateFileW(archivePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            error = L"无法创建临时压缩包：" + util::LastErrorText();
            return false;
        }
        std::vector<uint8_t> buffer(1u << 20);
        uint32_t crcState = util::Crc32Start();
        uint64_t total = 0;
        std::wstring failure;
        auto copyRange = [&](const std::wstring& path, uint64_t offset, uint64_t length) -> bool {
            HANDLE input = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (input == INVALID_HANDLE_VALUE) {
                failure = L"无法读取分卷：" + path + L"（" + util::LastErrorText() + L"）";
                return false;
            }
            LARGE_INTEGER pos{};
            pos.QuadPart = static_cast<LONGLONG>(offset);
            BOOL ok = SetFilePointerEx(input, pos, nullptr, FILE_BEGIN);
            uint64_t remaining = length;
            while (ok && remaining > 0) {
                if (cancelRequested.load()) {
                    failure.clear();
                    ok = FALSE;
                    break;
                }
                DWORD want = static_cast<DWORD>(std::min<uint64_t>(remaining, buffer.size()));
                DWORD read = 0;
                if (!ReadFile(input, buffer.data(), want, &read, nullptr) || read != want) {
                    failure = L"读取分卷数据失败：" + path + L"（" + util::LastErrorText() + L"）";
                    ok = FALSE;
                    break;
                }
                DWORD written = 0;
                if (!WriteFile(out, buffer.data(), read, &written, nullptr) || written != read) {
                    failure = L"写入临时压缩包失败：" + util::LastErrorText();
                    ok = FALSE;
                    break;
                }
                crcState = util::Crc32Update(crcState, buffer.data(), read);
                total += read;
                remaining -= read;
            }
            CloseHandle(input);
            return ok != FALSE;
        };

        bool ok = true;
        uint64_t firstLength = footer.configOffset - footer.stubSize;
        if (firstLength > footer.totalPayloadSize) {
            failure = L"内嵌压缩数据长度无效";
            ok = false;
        }
        if (ok && !copyRange(exePath, footer.stubSize, firstLength)) ok = false;
        uint64_t copied = ok ? firstLength : 0;
        for (size_t i = 1; ok && copied < footer.totalPayloadSize; ++i) {
            if (i >= cfg.volumes.size()) {
                failure = L"找不到后续分卷，压缩数据不完整";
                ok = false;
                break;
            }
            std::wstring volumePath = util::PathJoin(exeDir, cfg.volumes[i]);
            bool sizeOk = false;
            uint64_t volumeSize = util::FileSize(volumePath, &sizeOk);
            if (!sizeOk) {
                failure = L"缺少分卷文件：" + volumePath;
                ok = false;
                break;
            }
            uint64_t needed = footer.totalPayloadSize - copied;
            if (volumeSize > needed) {
                failure = L"分卷文件长度与配置不一致：" + volumePath;
                ok = false;
                break;
            }
            if (!copyRange(volumePath, 0, volumeSize)) {
                ok = false;
                break;
            }
            copied += volumeSize;
        }
        if (ok && copied != footer.totalPayloadSize) {
            failure = L"分卷数据不完整，仍缺少 " + std::to_wstring(footer.totalPayloadSize - copied) + L" 字节";
            ok = false;
        }
        if (ok && util::Crc32End(crcState) != footer.payloadCrc) {
            failure = L"压缩数据校验失败，文件可能已损坏";
            ok = false;
        }
        if (ok && !FlushFileBuffers(out)) {
            failure = L"写入临时压缩包失败：" + util::LastErrorText();
            ok = false;
        }
        CloseHandle(out);
        if (!ok) {
            if (!cancelRequested.load()) error = failure.empty() ? L"准备压缩数据失败" : failure;
            return false;
        }
        return true;
    }

    void WorkerExtract(std::wstring target, std::wstring overwriteArg, std::wstring password) {
        auto sendLog = [this](const std::wstring& text) {
            PostMessageW(hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(new std::wstring(text)));
        };
        auto done = new WorkerDone();
        sendLog(L"[1/2] 校验并准备压缩数据…");
        std::wstring error;
        if (!BuildPayloadArchive(error)) {
            done->cancelled = cancelRequested.load();
            done->error = error;
            PostMessageW(hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(done));
            return;
        }
        if (cancelRequested.load()) {
            done->cancelled = true;
            PostMessageW(hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(done));
            return;
        }
        sendLog(L"[2/2] 开始解压文件…");
        std::wstring cmd = util::QuoteArg(sevenZipExe) + L" x -y -sccUTF-8 -bsp1 -bso1 -bse1 " + overwriteArg +
                           L" " + util::QuoteArg(archivePath) + L" " + util::QuoteArg(L"-o" + target);
        if (!password.empty()) cmd += L" " + util::QuoteArg(L"-p" + password);
        util::ProcessOptions options;
        options.commandLine = cmd;
        options.workDir = tempDir;
        options.pollIntervalMs = 12;
        options.shouldCancel = [this]() { return cancelRequested.load(); };
        options.onStarted = [this](DWORD pid) {
            workerPid = pid;
            if (paused.load()) util::SuspendProcess(pid, true);
        };
        options.onPercent = [this](int percent) { PostMessageW(hwnd, WM_APP_PROGRESS, percent, 0); };
        options.onLine = [&](const std::wstring& line) { sendLog(line); };
        util::ProcessOutcome outcome = util::RunProcess(options);
        workerPid = 0;
        if (outcome.cancelled || cancelRequested.load()) {
            done->cancelled = true;
        } else if (!outcome.started) {
            done->error = outcome.error.empty() ? L"无法启动内置解压引擎" : outcome.error;
        } else if (outcome.exitCode == 0 || outcome.exitCode == 1) {
            done->success = true;
        } else {
            std::wstring tail = LastUsefulLines(outcome.rawOut, outcome.rawErr);
            done->error = L"解压失败（7-Zip 退出码 " + std::to_wstring(outcome.exitCode) + L"）。";
            if (!tail.empty()) done->error += L"\n" + tail;
            if (password.empty() && cfg.encrypted) done->error += L"\n请确认压缩包设置了密码。";
        }
        PostMessageW(hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(done));
    }

    void OnWorkerDone(std::unique_ptr<WorkerDone> done) {
        if (worker.joinable()) worker.join();
        workerPid = 0;
        paused = false;
        cancelRequested = false;
        if (pendingClose) {
            pendingClose = false;
            DestroyWindow(hwnd);
            return;
        }
        if (done->cancelled) {
            AddLog(L"[已取消] 解压已取消。");
            progressValue = 0;
            stage = Stage::Start;
            BuildUi();
            return;
        }
        if (!done->success) {
            AddLog(L"[错误] " + done->error);
            MessageBoxW(hwnd, done->error.c_str(), L"解压失败", MB_OK | MB_ICONERROR);
            progressValue = 0;
            stage = Stage::Start;
            BuildUi();
            return;
        }
        progressValue = 100;
        AddLog(L"解压完成。");
        for (const auto& trigger : cfg.triggers) {
            if (trigger.stage != L"after") continue;
            std::wstring error;
            if (LaunchCommandLine(trigger.command, dest, error)) AddLog(L"[解压后触发] " + trigger.command);
            else AddLog(L"[解压后触发失败] " + error);
        }
        if (cfg.soundReminder) {
            if (!cfg.soundBytes.empty()) {
                PlaySoundW(reinterpret_cast<LPCWSTR>(cfg.soundBytes.data()), nullptr,
                           SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
            } else {
                // No custom WAV was embedded: use the familiar Windows chime.
                PlaySoundW(L"SystemAsterisk", nullptr, SND_ALIAS | SND_ASYNC | SND_NODEFAULT);
            }
        }
        if (cfg.openDirAfter) {
            ShellExecuteW(hwnd, L"open", dest.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        if (cfg.popupReminder) {
            std::wstring text = cfg.steps[2].body.empty() ? L"解压完成。" : cfg.steps[2].body;
            std::wstring title = cfg.steps[2].title.empty() ? L"解压完成" : cfg.steps[2].title;
            MessageBoxW(hwnd, text.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
        }
        if (cfg.autoExit) {
            DestroyWindow(hwnd);
            return;
        }
        stage = Stage::Completed;
        BuildUi();
    }

    void OnPause() {
        if (stage != Stage::Extracting) return;
        bool newPaused = !paused.load();
        paused = newPaused;
        DWORD pid = workerPid.load();
        if (pid) util::SuspendProcess(pid, newPaused);
        if (hPause) SetWindowTextW(hPause, newPaused ? L"继续" : L"暂停");
        AddLog(newPaused ? L"[已暂停]" : L"[继续解压]");
    }

    void OnCancel() {
        if (stage != Stage::Extracting) return;
        cancelRequested = true;
        paused = false;
        DWORD pid = workerPid.load();
        if (pid) util::SuspendProcess(pid, false);
        if (hPause) EnableWindow(hPause, FALSE);
        if (hCancel) EnableWindow(hCancel, FALSE);
        AddLog(L"正在取消解压…");
    }

    void OnDone() {
        if (stage != Stage::Completed) return;
        bool run = hRun && SendMessageW(hRun, BM_GETCHECK, 0, 0) == BST_CHECKED;
        bool shortcut = hShortcut && SendMessageW(hShortcut, BM_GETCHECK, 0, 0) == BST_CHECKED;
        std::wstring errors;
        if (run && !cfg.runProgram.empty()) {
            std::wstring error;
            if (!LaunchCommandLine(cfg.runProgram, dest, error)) errors += L"运行程序失败：" + error + L"\r\n";
        }
        if (shortcut && !cfg.shortcuts.empty()) errors += CreateShortcuts(cfg, dest);
        if (!errors.empty()) MessageBoxW(hwnd, errors.c_str(), L"操作未全部完成", MB_OK | MB_ICONWARNING);
        DestroyWindow(hwnd);
    }

    void OnClose() {
        if (stage == Stage::Extracting) {
            int answer = MessageBoxW(hwnd, L"解压尚未完成。确定要取消并退出吗？", L"Packed",
                                     MB_YESNO | MB_ICONQUESTION);
            if (answer != IDYES) return;
            pendingClose = true;
            cancelRequested = true;
            paused = false;
            DWORD pid = workerPid.load();
            if (pid) util::SuspendProcess(pid, false);
            if (hPause) EnableWindow(hPause, FALSE);
            if (hCancel) EnableWindow(hCancel, FALSE);
            AddLog(L"正在取消解压…");
            return;
        }
        DestroyWindow(hwnd);
    }

    void OnDestroy() {
        if (worker.joinable()) {
            cancelRequested = true;
            paused = false;
            DWORD pid = workerPid.load();
            if (pid) util::SuspendProcess(pid, false);
            worker.join();
        }
        PostQuitMessage(0);
    }

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            app = reinterpret_cast<App*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->hwnd = hwnd;
        }
        if (!app) return DefWindowProcW(hwnd, msg, wp, lp);
        switch (msg) {
        case WM_ERASEBKGND: {
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            HGDIOBJ old = SelectObject(dc, app->bgBrush);
            PatBlt(dc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, PATCOPY);
            SelectObject(dc, old);
            return 1;
        }
        case WM_DRAWITEM: {
            auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (item && item->CtlID >= IDC_IMAGE_PANEL && item->CtlID < IDC_IMAGE_PANEL + 4) {
                const size_t dir = static_cast<size_t>(item->CtlID - IDC_IMAGE_PANEL);
                const auto& slot = app->cfg.images[dir];
                packed::DrawImagePanel(item->hDC, item->rcItem, slot.imageBytes,
                                       slot.imageBytes.empty() ? L"请添加图片" : L"", app->uiFont);
                return TRUE;
            }
            return FALSE;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
            return reinterpret_cast<LRESULT>(app->bgBrush);
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            SetBkMode(dc, OPAQUE);
            return reinterpret_cast<LRESULT>(app->whiteBrush);
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            if (code == BN_CLICKED) {
                if (id == IDC_BROWSE) app->OnBrowse();
                else if (id == IDC_START) app->OnStart();
                else if (id == IDC_PAUSE) app->OnPause();
                else if (id == IDC_CANCEL) app->OnCancel();
                else if (id == IDC_DONE) app->OnDone();
                return 0;
            }
            if (id == IDOK && code == BN_CLICKED) return 0;
            break;
        }
        case WM_APP_LOG: {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
            if (text) app->AddLog(*text);
            return 0;
        }
        case WM_APP_PROGRESS:
            app->SetProgress(static_cast<int>(wp));
            return 0;
        case WM_APP_DONE: {
            std::unique_ptr<WorkerDone> done(reinterpret_cast<WorkerDone*>(lp));
            if (done) app->OnWorkerDone(std::move(done));
            return 0;
        }
        case WM_CLOSE:
            app->OnClose();
            return 0;
        case WM_DESTROY:
            app->OnDestroy();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g_instance = instance;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_dpi = GetDpiForSystem();
    if (g_dpi <= 0) g_dpi = 96;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);
    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr);

    int exitCode = 0;
    {
        App app;
        app.instance = instance;
        if (!app.LoadSelf()) {
            MessageBoxW(nullptr, app.loadError.c_str(), L"Packed 自解压程序", MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else if (!app.CreateMainWindow(showCommand)) {
            MessageBoxW(nullptr, app.loadError.c_str(), L"Packed 自解压程序", MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else {
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            exitCode = static_cast<int>(msg.wParam);
        }
    }
    Gdiplus::GdiplusShutdown(gdiToken);
    CoUninitialize();
    return exitCode;
}
