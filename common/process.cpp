#include "process.h"

#include "util.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>
#include <tlhelp32.h>

namespace util {

namespace {

constexpr size_t kRawCap = 8u << 20;

struct PipeState {
    HANDLE read = nullptr;
    bool open = false;
    std::string lineBuf;
};

std::wstring CleanLine(const std::string& raw) {
    std::string clean;
    clean.reserve(raw.size());
    for (char c : raw) {
        if (c == '\b') {
            if (!clean.empty()) clean.pop_back();
        } else if (c == '\t') {
            clean.push_back(' ');
        } else if (static_cast<unsigned char>(c) >= 0x20) {
            clean.push_back(c);
        }
    }
    std::wstring w = Utf8ToWide(clean);
    return Trim(w);
}

// 7-Zip's redirected progress output looks like " 12% 8 - name" after removing
// backspaces. Return a percentage when the line is a progress line.
bool ParsePercent(const std::wstring& line, int& percent) {
    size_t len = line.size();
    size_t i = 0;
    while (i < len && iswspace(line[i])) ++i;
    size_t digitsStart = i;
    while (i < len && line[i] >= L'0' && line[i] <= L'9') ++i;
    if (i == digitsStart) return false;
    size_t digitsEnd = i;
    while (i < len && (line[i] == L' ' || line[i] == L'\t')) ++i;
    if (i >= len || line[i] != L'%') return false;
    int value = 0;
    for (size_t k = digitsStart; k < digitsEnd; ++k) value = value * 10 + (line[k] - L'0');
    if (value < 0 || value > 100) return false;
    percent = value;
    return true;
}

void HandleSegment(PipeState& state, const ProcessOptions& options, ProcessOutcome& outcome) {
    if (state.lineBuf.empty()) return;
    std::wstring line = CleanLine(state.lineBuf);
    state.lineBuf.clear();
    if (line.empty()) return;
    int percent = 0;
    if (ParsePercent(line, percent)) {
        if (options.onPercent) options.onPercent(percent);
        return;
    }
    // Some 7-Zip builds emit status text with percent fragments; drop fragments
    // that contain no useful characters besides progress glyphs.
    bool hasLetter = false;
    for (wchar_t c : line) {
        if (iswalnum(c)) { hasLetter = true; break; }
    }
    if (!hasLetter) {
        if (line.find(L'%') != std::wstring::npos) {
            size_t pctPos = line.find(L'%');
            size_t k = pctPos;
            while (k > 0 && iswspace(line[k - 1])) --k;
            size_t end = k;
            while (k > 0 && line[k - 1] >= L'0' && line[k - 1] <= L'9') --k;
            if (k < end) {
                int value = 0;
                for (size_t j = k; j < end; ++j) value = value * 10 + (line[j] - L'0');
                if (value >= 0 && value <= 100 && options.onPercent) options.onPercent(value);
            }
        }
        return;
    }
    if (options.onLine) options.onLine(line);
}

void ConsumeBytes(PipeState& state, const char* data, size_t size, const ProcessOptions& options,
                  ProcessOutcome& outcome) {
    state.lineBuf.append(data, size);
    // Guard against a chatty stderr/stdout stream without delimiters.
    for (;;) {
        size_t pos = state.lineBuf.find_first_of("\r\n");
        if (pos == std::string::npos) break;
        std::string segment = state.lineBuf.substr(0, pos);
        size_t eraseCount = pos + 1;
        // Treat CRLF as one delimiter.
        if (state.lineBuf[pos] == '\r' && eraseCount < state.lineBuf.size() && state.lineBuf[eraseCount] == '\n')
            ++eraseCount;
        state.lineBuf.erase(0, eraseCount);
        if (!segment.empty()) {
            PipeState temporary;
            temporary.lineBuf.swap(segment);
            HandleSegment(temporary, options, outcome);
        }
    }
    if (state.lineBuf.size() > (1u << 20)) {
        // Flush an overlong unterminated line in chunks.
        PipeState temporary;
        temporary.lineBuf.swap(state.lineBuf);
        HandleSegment(temporary, options, outcome);
    }
}

void AppendRaw(std::string& target, const char* data, size_t size) {
    if (target.size() >= kRawCap) return;
    size_t room = kRawCap - target.size();
    target.append(data, (std::min)(room, size));
}

bool DrainPipe(PipeState& state, std::string& raw, const ProcessOptions& options, ProcessOutcome& outcome) {
    if (!state.open) return false;
    bool got = false;
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(state.read, nullptr, 0, nullptr, &available, nullptr)) {
            DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                if (!state.lineBuf.empty()) {
                    PipeState temporary;
                    temporary.lineBuf.swap(state.lineBuf);
                    HandleSegment(temporary, options, outcome);
                }
                CloseHandle(state.read);
                state.read = nullptr;
                state.open = false;
                return got;
            }
            // Other errors (e.g. when the child has already exited) end the pipe.
            CloseHandle(state.read);
            state.read = nullptr;
            state.open = false;
            return got;
        }
        if (available == 0) break;
        char buffer[65536];
        DWORD want = std::min<DWORD>(available, sizeof(buffer));
        DWORD read = 0;
        if (!ReadFile(state.read, buffer, want, &read, nullptr) || read == 0) {
            CloseHandle(state.read);
            state.read = nullptr;
            state.open = false;
            break;
        }
        got = true;
        AppendRaw(raw, buffer, read);
        ConsumeBytes(state, buffer, read, options, outcome);
        if (read < want) break;
    }
    return got;
}

} // namespace

ProcessOutcome RunProcess(const ProcessOptions& options) {
    ProcessOutcome outcome;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE outRead = nullptr, outWrite = nullptr, errRead = nullptr, errWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0) || !CreatePipe(&errRead, &errWrite, &sa, 0)) {
        outcome.error = L"无法创建进程输出管道：" + LastErrorText();
        if (outRead) CloseHandle(outRead);
        if (outWrite) CloseHandle(outWrite);
        if (errRead) CloseHandle(errRead);
        if (errWrite) CloseHandle(errWrite);
        return outcome;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul == INVALID_HANDLE_VALUE ? nullptr : nul;
    si.hStdOutput = outWrite;
    si.hStdError = errWrite;

    std::vector<wchar_t> cmd(options.commandLine.begin(), options.commandLine.end());
    cmd.push_back(L'\0');
    PROCESS_INFORMATION pi{};
    std::wstring workDir = options.workDir;
    BOOL created = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                  nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi);
    DWORD createError = created ? 0 : GetLastError();
    CloseHandle(outWrite);
    CloseHandle(errWrite);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!created) {
        CloseHandle(outRead);
        CloseHandle(errRead);
        outcome.error = L"无法启动程序：" + Win32Error(createError);
        outcome.errorCode = createError;
        return outcome;
    }
    outcome.started = true;
    if (options.onStarted) options.onStarted(pi.dwProcessId);

    PipeState outState{outRead, true, {}};
    PipeState errState{errRead, true, {}};
    bool cancelled = false;
    DWORD exitCode = STILL_ACTIVE;
    for (;;) {
        if (outState.open) DrainPipe(outState, outcome.rawOut, options, outcome);
        if (errState.open) DrainPipe(errState, outcome.rawErr, options, outcome);
        GetExitCodeProcess(pi.hProcess, &exitCode);
        if (!cancelled && options.shouldCancel && options.shouldCancel()) {
            cancelled = true;
            outcome.cancelled = true;
            TerminateProcess(pi.hProcess, 1);
        }
        if (exitCode != STILL_ACTIVE && !outState.open && !errState.open) break;
        if (!outState.open && !errState.open && exitCode != STILL_ACTIVE) break;
        Sleep(static_cast<DWORD>((std::max)(1, options.pollIntervalMs)));
    }
    WaitForSingleObject(pi.hProcess, 5000);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    outState.lineBuf.clear();
    errState.lineBuf.clear();
    // Ensure handles are closed if a stream never reached EOF.
    if (outState.open) { CloseHandle(outState.read); outState.open = false; }
    if (errState.open) { CloseHandle(errState.read); errState.open = false; }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    outcome.exitCode = exitCode;
    outcome.cancelled = cancelled;
    return outcome;
}

bool SuspendProcess(DWORD pid, bool suspend) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    bool touched = false;
    if (Thread32First(snapshot, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
            if (!thread) continue;
            DWORD result = suspend ? SuspendThread(thread) : ResumeThread(thread);
            if (result != static_cast<DWORD>(-1)) touched = true;
            CloseHandle(thread);
        } while (Thread32Next(snapshot, &te));
    }
    CloseHandle(snapshot);
    return touched;
}

} // namespace util
