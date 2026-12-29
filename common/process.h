#pragma once
#include <windows.h>
#include <functional>
#include <string>

namespace util {

struct ProcessOptions {
    std::wstring commandLine;
    std::wstring workDir;
    std::function<void(const std::wstring&)> onLine;
    std::function<void(int)> onPercent;       // 0..100, parsed from 7-Zip progress output
    std::function<bool()> shouldCancel;        // polled; returning true terminates the child
    std::function<void(DWORD)> onStarted;      // called once, right after CreateProcess succeeds
    int pollIntervalMs = 10;
};

struct ProcessOutcome {
    bool started = false;
    bool cancelled = false;
    DWORD exitCode = 0;
    DWORD errorCode = 0;
    std::wstring error;
    std::string rawOut; // UTF-8 bytes emitted by the child (capped)
    std::string rawErr;
};

ProcessOutcome RunProcess(const ProcessOptions& options);

// True when at least one thread of the process was suspended/resumed.
bool SuspendProcess(DWORD pid, bool suspend);

} // namespace util
