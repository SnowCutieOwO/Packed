// Modal dialogs and shell file/folder pickers used by the builder.
#include "app.h"

#include "../common/util.h"

#include <commctrl.h>
#include <shobjidl.h>
#include <shlobj.h>

#include <algorithm>
#include <functional>

#undef small

namespace builder {

struct BuilderDialogAccess {
    static HINSTANCE Instance(const BuilderApp& app) { return app.instance_; }
    static HWND Owner(const BuilderApp& app) { return app.hwnd_; }
    static HFONT Font(const BuilderApp& app) { return app.font_; }
    static HFONT SmallFont(const BuilderApp& app) { return app.smallFont_; }
};

namespace {

const wchar_t* kModalClass = L"PackedBuilderModalDialog";

struct ModalDialog {
    bool done = false;
    bool result = false;
    HWND hwnd = nullptr;
    std::function<bool()> onOk;
    std::function<void()> onReady;
    std::function<bool(int, int)> onCommand;
    std::function<LRESULT(NMHDR*)> onNotify;
};

LRESULT CALLBACK ModalProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ModalDialog* self = reinterpret_cast<ModalDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ModalDialog*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    switch (msg) {
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if (id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDOK) {
            if (!self->onOk || self->onOk()) {
                self->result = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }
        if (self->onCommand && self->onCommand(id, code)) return 0;
        return 0;
    }
    case WM_NOTIFY:
        if (self->onNotify) return self->onNotify(reinterpret_cast<NMHDR*>(lParam));
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkMode(hdc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(hdc, GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        self->done = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void EnsureModalClass(HINSTANCE instance) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ModalProc;
    wc.hInstance = instance;
    wc.lpszClassName = kModalClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassExW(&wc);
    registered = true;
}

bool RunModal(const BuilderApp& app, ModalDialog& dialog, int clientW, int clientH, const std::wstring& title) {
    HINSTANCE instance = BuilderDialogAccess::Instance(app);
    EnsureModalClass(instance);
    HWND owner = BuilderDialogAccess::Owner(app);
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT rc{0, 0, S(clientW), S(clientH)};
    AdjustWindowRectEx(&rc, style, FALSE, 0);
    const int ww = rc.right - rc.left;
    const int wh = rc.bottom - rc.top;
    RECT orc{};
    GetWindowRect(owner, &orc);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = orc.left + ((orc.right - orc.left) - ww) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - wh) / 2;
    x = std::max(static_cast<int>(work.left), std::min(x, static_cast<int>(work.right) - ww));
    y = std::max(static_cast<int>(work.top), std::min(y, static_cast<int>(work.bottom) - wh));

    EnableWindow(owner, FALSE);
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kModalClass, title.c_str(), style,
                                x, y, ww, wh, owner, nullptr, instance, &dialog);
    if (!hwnd) {
        EnableWindow(owner, TRUE);
        return dialog.result;
    }
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    if (dialog.onReady) dialog.onReady();
    MSG msg{};
    while (!dialog.done) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    return dialog.result;
}

HWND DAdd(HWND parent, HINSTANCE instance, HFONT font, const wchar_t* cls, const std::wstring& text,
          DWORD style, int id, int x, int y, int w, int h, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style,
                             S(x), S(y), S(w), S(h), parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    if (c && font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

HWND DStatic(HWND parent, HINSTANCE instance, HFONT font, const std::wstring& text,
             int x, int y, int w, int h, DWORD extra = 0) {
    return DAdd(parent, instance, font, L"STATIC", text, SS_NOPREFIX | extra, 0, x, y, w, h);
}

HWND DGroup(HWND parent, HINSTANCE instance, HFONT font, const std::wstring& text,
            int x, int y, int w, int h) {
    return DAdd(parent, instance, font, L"BUTTON", text, BS_GROUPBOX, 0, x, y, w, h);
}

HWND DEdit(HWND parent, HINSTANCE instance, HFONT font, int id, const std::wstring& text,
           int x, int y, int w, int h, DWORD extra = 0) {
    return DAdd(parent, instance, font, L"EDIT", text, WS_TABSTOP | ES_AUTOHSCROLL | extra,
                id, x, y, w, h, WS_EX_CLIENTEDGE);
}

HWND DButton(HWND parent, HINSTANCE instance, HFONT font, int id, const std::wstring& text,
             int x, int y, int w, int h, bool defaultButton = false) {
    return DAdd(parent, instance, font, L"BUTTON", text,
                WS_TABSTOP | (defaultButton ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), id, x, y, w, h);
}

HWND DCheck(HWND parent, HINSTANCE instance, HFONT font, int id, const std::wstring& text,
            int x, int y, int w, int h, bool checked) {
    HWND c = DAdd(parent, instance, font, L"BUTTON", text, WS_TABSTOP | BS_AUTOCHECKBOX, id, x, y, w, h);
    if (c) SendMessageW(c, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return c;
}

HWND DRadio(HWND parent, HINSTANCE instance, HFONT font, int id, const std::wstring& text,
            int x, int y, int w, int h, bool checked, bool groupStart) {
    HWND c = DAdd(parent, instance, font, L"BUTTON", text,
                  WS_TABSTOP | BS_AUTORADIOBUTTON | (groupStart ? WS_GROUP : 0), id, x, y, w, h);
    if (c) SendMessageW(c, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return c;
}

std::wstring DialogEditText(HWND dlg, int id) {
    HWND c = GetDlgItem(dlg, id);
    if (!c) return {};
    int len = GetWindowTextLengthW(c);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(c, out.data(), len + 1);
    out.resize(static_cast<size_t>(std::max(copied, 0)));
    return out;
}

void DialogSetText(HWND dlg, int id, const std::wstring& text) {
    if (HWND c = GetDlgItem(dlg, id)) SetWindowTextW(c, text.c_str());
}

bool DialogRadioChecked(HWND dlg, int id) {
    HWND c = GetDlgItem(dlg, id);
    return c && SendMessageW(c, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

int CALLBACK FilterCallback(const WIN32_FIND_DATAW*, LPARAM) { return 0; }

struct ComHolder {
    IUnknown* ptr = nullptr;
    ~ComHolder() { if (ptr) ptr->Release(); }
    template <typename T>
    T* as() const { return static_cast<T*>(ptr); }
};

std::wstring ShellItemPath(IShellItem* item) {
    if (!item) return {};
    PWSTR raw = nullptr;
    std::wstring out;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) && raw) {
        out = raw;
        CoTaskMemFree(raw);
    }
    return out;
}

std::wstring StripLnkExtension(std::wstring name) {
    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".lnk") == 0) name.resize(name.size() - 4);
    return name;
}

bool SafeRelativeTarget(const std::wstring& value) {
    if (value.empty()) return false;
    if (value[0] == L'\\' || value[0] == L'/' || value.find(L':') != std::wstring::npos) return false;
    std::wstring current;
    auto reject = [&](const std::wstring& part) {
        return part.empty() || part == L"." || part == L"..";
    };
    for (wchar_t ch : value) {
        if (ch == L'/' || ch == L'\\') {
            if (reject(current)) return false;
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    return !reject(current);
}

std::wstring NormalizeRelativeTarget(std::wstring value) {
    value = util::Trim(value);
    for (auto& ch : value) {
        if (ch == L'/') ch = L'\\';
    }
    while (value.size() >= 2 && value[0] == L'.' && value[1] == L'\\') value.erase(0, 2);
    return value;
}

} // namespace

bool BuilderApp::PickOpenFiles(HWND owner, const std::vector<std::pair<std::wstring, std::wstring>>& filters,
                              bool multi, std::vector<std::wstring>& paths) {
    paths.clear();
    ComHolder holder;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                  reinterpret_cast<void**>(&holder.ptr));
    if (FAILED(hr)) {
        ShowMessage(L"无法打开文件选择对话框。", L"Packed");
        return false;
    }
    IFileOpenDialog* dialog = holder.as<IFileOpenDialog>();
    DWORD opts = 0;
    dialog->GetOptions(&opts);
    opts |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST;
    if (multi) opts |= FOS_ALLOWMULTISELECT;
    dialog->SetOptions(opts);

    std::vector<COMDLG_FILTERSPEC> specs;
    specs.reserve(filters.size());
    for (const auto& f : filters) specs.push_back({f.first.c_str(), f.second.c_str()});
    if (!specs.empty()) dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
    hr = dialog->Show(owner);
    if (FAILED(hr)) {
        if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) ShowMessage(L"文件选择对话框返回了错误。", L"Packed", MB_ICONERROR | MB_OK);
        return false;
    }
    if (multi) {
        IShellItemArray* results = nullptr;
        if (SUCCEEDED(dialog->GetResults(&results)) && results) {
            DWORD count = 0;
            results->GetCount(&count);
            for (DWORD i = 0; i < count; ++i) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(results->GetItemAt(i, &item)) && item) {
                    std::wstring path = ShellItemPath(item);
                    item->Release();
                    if (!path.empty()) paths.push_back(path);
                }
            }
            results->Release();
        }
    } else {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item) {
            std::wstring path = ShellItemPath(item);
            item->Release();
            if (!path.empty()) paths.push_back(path);
        }
    }
    return !paths.empty();
}

bool BuilderApp::PickSaveFile(HWND owner, const std::vector<std::pair<std::wstring, std::wstring>>& filters,
                              const std::wstring& defaultName, const std::wstring& defaultExt, std::wstring& path,
                              const std::wstring& initialDir) {
    path.clear();
    ComHolder holder;
    HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileSaveDialog,
                                  reinterpret_cast<void**>(&holder.ptr));
    if (FAILED(hr)) {
        ShowMessage(L"无法打开文件保存对话框。", L"Packed");
        return false;
    }
    IFileSaveDialog* dialog = holder.as<IFileSaveDialog>();
    DWORD opts = 0;
    dialog->GetOptions(&opts);
    dialog->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    std::vector<COMDLG_FILTERSPEC> specs;
    specs.reserve(filters.size());
    for (const auto& f : filters) specs.push_back({f.first.c_str(), f.second.c_str()});
    if (!specs.empty()) {
        dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
        dialog->SetFileTypeIndex(1);
    }
    if (!defaultName.empty()) dialog->SetFileName(defaultName.c_str());
    if (!defaultExt.empty()) dialog->SetDefaultExtension(defaultExt.c_str());
    if (!initialDir.empty() && util::IsDirectory(initialDir)) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initialDir.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }
    hr = dialog->Show(owner);
    if (FAILED(hr)) {
        if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) ShowMessage(L"文件保存对话框返回了错误。", L"Packed", MB_ICONERROR | MB_OK);
        return false;
    }
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
        path = ShellItemPath(item);
        item->Release();
    }
    return !path.empty();
}

bool BuilderApp::PickFolder(HWND owner, const std::wstring& initial, std::wstring& path) {
    path.clear();
    ComHolder holder;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                  reinterpret_cast<void**>(&holder.ptr));
    if (FAILED(hr)) {
        ShowMessage(L"无法打开文件夹选择对话框。", L"Packed");
        return false;
    }
    IFileOpenDialog* dialog = holder.as<IFileOpenDialog>();
    DWORD opts = 0;
    dialog->GetOptions(&opts);
    dialog->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (!initial.empty() && util::IsDirectory(initial)) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }
    hr = dialog->Show(owner);
    if (FAILED(hr)) return false;
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
        path = ShellItemPath(item);
        item->Release();
    }
    return !path.empty();
}

bool BuilderApp::PromptText(const std::wstring& title, const std::wstring& label, std::wstring& value) {
    ModalDialog d;
    HINSTANCE inst = instance_;
    HFONT font = font_;
    HWND edit = nullptr;
    constexpr int kEditId = 4101;
    d.onReady = [&]() { SetFocus(edit); SendMessageW(edit, EM_SETSEL, 0, -1); };
    d.onOk = [&]() {
        std::wstring text = util::Trim(DialogEditText(d.hwnd, kEditId));
        if (text.empty()) {
            MessageBoxW(d.hwnd, L"请输入名称。", title.c_str(), MB_OK | MB_ICONWARNING);
            SetFocus(edit);
            return false;
        }
        value = text;
        return true;
    };
    // Controls are created after the window exists; use a one-shot custom creation in onReady.
    // The empty modal is created with blank content then controls are added in WM_CREATE would be cleaner;
    // instead we create the window here, then populate it inside RunModal's onReady before the loop.
    d.onReady = [&]() {
        HWND h = d.hwnd;
        DStatic(h, inst, font, label, 22, 20, 436, 24);
        edit = DEdit(h, inst, font, kEditId, value, 22, 48, 436, 26);
        DButton(h, inst, font, IDOK, L"确定", 260, 96, 88, 30, true);
        DButton(h, inst, font, IDCANCEL, L"取消", 358, 96, 88, 30);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
    };
    return RunModal(*this, d, 480, 150, title);
}

bool BuilderApp::AskArchivePassword(const std::wstring& archive, std::wstring& password) {
    password.clear();
    ModalDialog d;
    HINSTANCE inst = instance_;
    HFONT font = font_;
    HFONT small = smallFont_;
    constexpr int kPasswordId = 4102;
    HWND edit = nullptr;
    d.onReady = [&]() {
        HWND h = d.hwnd;
        DStatic(h, inst, font, L"压缩包已加密，请输入密码以解锁。", 18, 12, 324, 24);
        DStatic(h, inst, small, L"压缩包：" + util::FileName(archive), 18, 36, 324, 20,
                SS_PATHELLIPSIS);
        DGroup(h, inst, font, L"解压密码", 16, 56, 328, 56);
        edit = DEdit(h, inst, font, kPasswordId, L"", 26, 76, 308, 24, ES_PASSWORD);
        if (edit) SendMessageW(edit, EM_SETPASSWORDCHAR, static_cast<WPARAM>(L'●'), 0);
        DButton(h, inst, font, IDOK, L"解锁", 188, 116, 76, 28, true);
        DButton(h, inst, font, IDCANCEL, L"取消", 272, 116, 76, 28);
    };
    d.onOk = [&]() {
        const std::wstring value = DialogEditText(d.hwnd, kPasswordId);
        if (value.empty()) {
            MessageBoxW(d.hwnd, L"请输入密码，或点击“取消”放弃解锁。", L"加密压缩包", MB_OK | MB_ICONWARNING);
            SetFocus(edit);
            return false;
        }
        password = value;
        return true;
    };
    return RunModal(*this, d, 360, 152, L"解锁加密压缩包");
}

bool BuilderApp::EditTriggerDialog(packed::SfxTrigger& trigger) {
    const bool adding = trigger.command.empty();
    const std::wstring title = adding ? L"添加触发" : L"编辑触发";
    ModalDialog d;
    HINSTANCE inst = instance_;
    HFONT font = font_;
    HFONT small = smallFont_;
    constexpr int kBefore = 4201, kAfter = 4202, kCmd = 4203, kBrowse = 4204;
    packed::SfxTrigger work = trigger;
    d.onReady = [&]() {
        HWND h = d.hwnd;
        DGroup(h, inst, font, L"触发阶段", 20, 18, 580, 66);
        DRadio(h, inst, font, kBefore, L"解压前", 36, 46, 120, 24, work.stage == L"before", true);
        DRadio(h, inst, font, kAfter, L"解压后", 180, 46, 120, 24, work.stage != L"before", false);
        HWND hint = DStatic(h, inst, small, L"解压前：开始解压之前执行；解压后：解压成功完成后自动执行。", 20, 96, 580, 22);
        (void)hint;
        DStatic(h, inst, font, L"命令 / 程序路径", 20, 128, 300, 24);
        DEdit(h, inst, font, kCmd, work.command, 20, 156, 580, 26);
        DButton(h, inst, font, kBrowse, L"浏览程序…", 20, 194, 112, 30);
        DStatic(h, inst, small, L"程序路径可相对解压目录，后面可直接追加参数，例如 app.exe --silent。", 144, 198, 456, 24);
        DButton(h, inst, font, IDOK, L"确定", 406, 260, 88, 30, true);
        DButton(h, inst, font, IDCANCEL, L"取消", 506, 260, 88, 30);
        SetFocus(GetDlgItem(h, kCmd));
    };
    d.onCommand = [&](int id, int code) -> bool {
        if (id == kBrowse && code == BN_CLICKED) {
            std::vector<std::wstring> paths;
            if (PickOpenFiles(d.hwnd, {{L"程序", L"*.exe;*.bat;*.cmd;*.com"}}, false, paths) && !paths.empty()) {
                DialogSetText(d.hwnd, kCmd, paths[0]);
            }
            return true;
        }
        return false;
    };
    d.onOk = [&]() {
        std::wstring cmd = util::Trim(DialogEditText(d.hwnd, kCmd));
        if (cmd.empty()) {
            MessageBoxW(d.hwnd, L"请输入要执行的程序或命令。", title.c_str(), MB_OK | MB_ICONWARNING);
            SetFocus(GetDlgItem(d.hwnd, kCmd));
            return false;
        }
        work.stage = DialogRadioChecked(d.hwnd, kBefore) ? L"before" : L"after";
        work.command = cmd;
        trigger = work;
        return true;
    };
    return RunModal(*this, d, 620, 312, title);
}

bool BuilderApp::EditShortcutDialog(packed::SfxShortcut& shortcut) {
    const bool adding = shortcut.name.empty() && shortcut.target.empty();
    const std::wstring title = adding ? L"添加快捷方式" : L"编辑快捷方式";
    ModalDialog d;
    HINSTANCE inst = instance_;
    HFONT font = font_;
    HFONT small = smallFont_;
    constexpr int kName = 4301, kTarget = 4302;
    packed::SfxShortcut work = shortcut;
    d.onReady = [&]() {
        HWND h = d.hwnd;
        DStatic(h, inst, font, L"快捷方式名称", 20, 18, 300, 24);
        DEdit(h, inst, font, kName, work.name, 20, 46, 520, 26);
        DStatic(h, inst, font, L"目标程序（相对解压目录）", 20, 88, 400, 24);
        DEdit(h, inst, font, kTarget, work.target, 20, 116, 520, 26);
        DStatic(h, inst, small,
                L"例如 app.exe 或 bin\\tool.exe。目标必须位于解压后的目录内；名称可带中文，不需要输入 .lnk。\r\n"
                L"用户勾选完成页的“创建快捷方式”后，会在桌面创建 name.lnk。", 20, 154, 520, 42);
        DButton(h, inst, font, IDOK, L"确定", 352, 222, 88, 30, true);
        DButton(h, inst, font, IDCANCEL, L"取消", 452, 222, 88, 30);
        SetFocus(GetDlgItem(h, kName));
    };
    d.onOk = [&]() {
        std::wstring name = StripLnkExtension(util::Trim(DialogEditText(d.hwnd, kName)));
        std::wstring target = NormalizeRelativeTarget(DialogEditText(d.hwnd, kTarget));
        if (name.empty()) {
            MessageBoxW(d.hwnd, L"请输入快捷方式名称。", title.c_str(), MB_OK | MB_ICONWARNING);
            return false;
        }
        if (name.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos || name == L"." || name == L"..") {
            MessageBoxW(d.hwnd, L"快捷方式名称包含文件名中不允许的字符。", title.c_str(), MB_OK | MB_ICONWARNING);
            return false;
        }
        if (!SafeRelativeTarget(target)) {
            MessageBoxW(d.hwnd, L"请填写位于解压目录内的相对路径，例如 app.exe；不能是绝对路径或包含 ..。",
                        title.c_str(), MB_OK | MB_ICONWARNING);
            return false;
        }
        work.name = name;
        work.target = target;
        shortcut = work;
        return true;
    };
    return RunModal(*this, d, 560, 276, title);
}

bool BuilderApp::ArchiveBrowser(const std::wstring& archive, const std::vector<packed::ArchiveEntry>& entries,
                                std::vector<size_t>& selected) {
    // Editable choices are represented by the selection argument (entries are appended by AddArchive).
    // The dialog returns the chosen indices relative to the provided entries vector.
    std::vector<size_t> current = selected;
    if (entries.empty()) {
        ShowMessage(L"压缩包中没有可选择的内容。\n\n" + archive, L"压缩包内容", MB_ICONINFORMATION | MB_OK);
        return false;
    }
    ModalDialog d;
    HINSTANCE inst = instance_;
    HFONT font = font_;
    HFONT small = smallFont_;
    constexpr int kList = 4401, kAll = 4402, kClear = 4403;
    HWND list = nullptr;
    std::vector<size_t> byRow;
    byRow.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].path.empty()) byRow.push_back(i);
    }
    d.onReady = [&]() {
        HWND h = d.hwnd;
        DStatic(h, inst, small, L"压缩包：" + archive, 20, 14, 680, 22);
        DStatic(h, inst, small, L"勾选要加入打包列表的文件或文件夹；目录会包含其中全部内容。可以多次打开同一压缩包添加不同内容。",
                20, 38, 680, 22);
        list = DAdd(h, inst, font, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL,
                    kList, 20, 66, 680, 384, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER |
                                                     LVS_EX_CHECKBOXES);
        auto column = [&](int idx, const std::wstring& text, int width, int fmt) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
            c.fmt = fmt;
            c.cx = S(width);
            c.pszText = const_cast<wchar_t*>(text.c_str());
            c.iSubItem = idx;
            ListView_InsertColumn(list, idx, &c);
        };
        column(0, L"名称", 450, LVCFMT_LEFT);
        column(1, L"类型", 80, LVCFMT_LEFT);
        column(2, L"大小", 120, LVCFMT_RIGHT);
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        for (size_t row = 0; row < byRow.size(); ++row) {
            const auto& e = entries[byRow[row]];
            LVITEMW it{};
            it.mask = LVIF_TEXT | LVIF_PARAM;
            it.iItem = static_cast<int>(row);
            it.lParam = static_cast<LPARAM>(byRow[row]);
            it.pszText = const_cast<wchar_t*>(e.path.c_str());
            int inserted = ListView_InsertItem(list, &it);
            ListView_SetItemText(list, inserted, 1, const_cast<wchar_t*>(e.isDirectory ? L"文件夹" : L"文件"));
            std::wstring size = e.isDirectory ? L"—" : util::FormatSize(e.size);
            ListView_SetItemText(list, inserted, 2, const_cast<wchar_t*>(size.c_str()));
            bool checked = std::find(current.begin(), current.end(), byRow[row]) != current.end();
            ListView_SetItemState(list, inserted, INDEXTOSTATEIMAGEMASK(checked ? 2 : 1), LVIS_STATEIMAGEMASK);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);

        DButton(h, inst, font, kAll, L"全选", 20, 464, 78, 30);
        DButton(h, inst, font, kClear, L"清除", 104, 464, 78, 30);
        std::wstring count = L"共 " + std::to_wstring(entries.size()) + L" 项";
        DStatic(h, inst, small, count, 196, 470, 260, 22);
        DButton(h, inst, font, IDOK, L"确定", 518, 464, 86, 30, true);
        DButton(h, inst, font, IDCANCEL, L"取消", 612, 464, 88, 30);
    };
    d.onCommand = [&](int id, int code) -> bool {
        if (id == kAll || id == kClear) {
            if (code != BN_CLICKED) return true;
            int count = ListView_GetItemCount(list);
            for (int i = 0; i < count; ++i) {
                ListView_SetItemState(list, i, INDEXTOSTATEIMAGEMASK(id == kAll ? 2 : 1), LVIS_STATEIMAGEMASK);
            }
            return true;
        }
        return false;
    };
    d.onOk = [&]() {
        std::vector<size_t> picked;
        int count = ListView_GetItemCount(list);
        for (int i = 0; i < count; ++i) {
            UINT state = ListView_GetItemState(list, i, LVIS_STATEIMAGEMASK);
            if (((state & LVIS_STATEIMAGEMASK) >> 12) == 2) {
                LVITEMW it{};
                it.mask = LVIF_PARAM;
                it.iItem = i;
                if (ListView_GetItem(list, &it)) picked.push_back(static_cast<size_t>(it.lParam));
            }
        }
        if (picked.empty()) {
            MessageBoxW(d.hwnd, L"请至少勾选一个文件或文件夹。", L"压缩包内容", MB_OK | MB_ICONINFORMATION);
            return false;
        }
        selected = std::move(picked);
        return true;
    };
    return RunModal(*this, d, 720, 512, L"从压缩包选择内容");
}

} // namespace builder
