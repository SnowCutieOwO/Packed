#include "packer.h"

#include "peicon.h"
#include "process.h"
#include "util.h"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <map>
#include <memory>
#include <sstream>

namespace fs = std::filesystem;

namespace packed {

namespace {

struct Logger {
    BuildCallbacks callbacks;
    BuildResult* result = nullptr;

    void operator()(const std::wstring& line) {
        if (!result || line.empty()) return;
        result->log += line;
        result->log += L"\r\n";
        if (callbacks.log) callbacks.log(line);
    }
    void progress(int p) {
        if (callbacks.progress) callbacks.progress(p);
    }
    bool cancelled() const {
        return callbacks.shouldCancel && callbacks.shouldCancel();
    }
};

struct TempGuard {
    std::wstring path;
    ~TempGuard() {
        if (!path.empty()) util::RemoveTree(path);
    }
};

bool EqualsNoCase(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    if (s.size() < suffix.size()) return false;
    return _wcsicmp(s.c_str() + s.size() - suffix.size(), suffix.c_str()) == 0;
}

std::wstring TrimTrailingSeparators(std::wstring path) {
    while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) {
        if (path.size() == 3 && path[1] == L':') break;
        path.pop_back();
    }
    return path;
}

std::wstring LastOutputLines(const std::string& out, const std::string& err, size_t maxLines = 5) {
    std::string combined = out;
    if (!combined.empty()) combined.push_back('\n');
    combined += err;
    std::vector<std::wstring> lines;
    std::wstring current;
    for (char c : combined) {
        if (c == '\r' || c == '\n') {
            if (!current.empty()) { lines.push_back(util::Trim(current)); current.clear(); }
        } else {
            current.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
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
    if (result.size() > 1200) result = result.substr(result.size() - 1200);
    return result;
}

bool IsInvalidNameChar(wchar_t c) {
    return c < 32 || wcschr(L"<>:\"/\\|?*", c) != nullptr;
}

bool ValidateBaseName(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") return false;
    if (name.back() == L'.' || name.back() == L' ') return false;
    for (wchar_t c : name) {
        if (IsInvalidNameChar(c)) return false;
    }
    return true;
}

struct ArchiveGroup {
    std::wstring archive;
    std::wstring password;
    std::wstring extractDir;
    std::vector<std::wstring> entries;
    std::vector<std::wstring> stagedPaths;
};

bool IsRangeInDirectory(const std::wstring& rel, const std::wstring& dir) {
    if (rel.size() < dir.size()) return false;
    if (_wcsnicmp(rel.c_str(), dir.c_str(), dir.size()) != 0) return false;
    return rel.size() == dir.size() || rel[dir.size()] == L'\\';
}

std::wstring UniqueLeafPath(const std::wstring& rel, const std::wstring& stageRoot) {
    size_t slash = rel.find_last_of(L'\\');
    std::wstring parent = slash == std::wstring::npos ? L"" : rel.substr(0, slash);
    std::wstring leaf = slash == std::wstring::npos ? rel : rel.substr(slash + 1);
    std::wstring stem = leaf;
    std::wstring ext;
    size_t dot = leaf.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) {
        stem = leaf.substr(0, dot);
        ext = leaf.substr(dot);
    }
    for (int i = 2; i < 10000; ++i) {
        std::wstring candidate = stem + L" (" + std::to_wstring(i) + L")" + ext;
        std::wstring full = parent.empty() ? candidate : parent + L"\\" + candidate;
        if (!util::PathExists(util::PathJoin(stageRoot, full))) return full;
    }
    return rel + L" (copy)";
}

bool CopyIntoTree(const std::wstring& stageRoot, std::wstring rel, const std::wstring& src, bool isDir,
                  Logger& log, std::wstring& error) {
    std::wstring dest = util::PathJoin(stageRoot, rel);
    if (util::PathExists(dest)) {
        if (isDir && util::IsDirectory(src) && util::IsDirectory(dest)) {
            // Merge two directories, resolving leaf collisions individually.
        } else {
            std::wstring unique = UniqueLeafPath(rel, stageRoot);
            log(L"[重名] " + rel + L" 已存在，改名为 " + unique);
            rel = unique;
            dest = util::PathJoin(stageRoot, rel);
        }
    }
    if (isDir) {
        if (!util::IsDirectory(src)) {
            error = L"源文件夹已不存在：" + src;
            return false;
        }
        if (!util::EnsureDirectory(dest)) {
            error = L"无法创建目录：" + dest + L"（" + util::LastErrorText() + L"）";
            return false;
        }
        std::error_code ec;
        fs::directory_iterator it(fs::path(src), fs::directory_options::skip_permission_denied, ec);
        if (ec) {
            error = L"无法读取目录 " + src + L"：" + util::Utf8ToWide(ec.message());
            return false;
        }
        for (; it != fs::directory_iterator(); it.increment(ec)) {
            if (ec) {
                error = L"无法读取目录 " + src + L"：" + util::Utf8ToWide(ec.message());
                return false;
            }
            std::wstring childName = it->path().filename().wstring();
            std::wstring childSrc = util::PathJoin(src, childName);
            std::error_code typeEc;
            bool childIsDir = it->is_directory(typeEc);
            if (!CopyIntoTree(stageRoot, rel + L"\\" + childName, childSrc, childIsDir, log, error)) return false;
        }
        if (ec) {
            error = L"遍历目录失败：" + util::Utf8ToWide(ec.message());
            return false;
        }
        return true;
    }
    if (!util::EnsureDirectory(fs::path(dest).parent_path().wstring())) {
        error = L"无法创建目录：" + fs::path(dest).parent_path().wstring() + L"（" + util::LastErrorText() + L"）";
        return false;
    }
    if (!CopyFileW(src.c_str(), dest.c_str(), FALSE)) {
        error = L"复制文件失败：" + src + L" → " + dest + L"（" + util::LastErrorText() + L"）";
        return false;
    }
    return true;
}

std::wstring Build7zAddCommand(const BuildRequest& request, const std::wstring& archivePath,
                               const std::wstring& listPath) {
    std::vector<std::wstring> args;
    args.push_back(L"a");
    args.push_back(L"-t7z");
    args.push_back(L"-y");
    args.push_back(L"-sccUTF-8");
    args.push_back(L"-scsUTF-8");
    args.push_back(L"-bsp1");
    args.push_back(L"-bso1");
    args.push_back(L"-bse1");
    args.push_back(L"-bb1");
    const CompressionOptions& c = request.compression;
    args.push_back(L"-mx=" + std::to_wstring(std::max(0, std::min(9, c.level))));
    std::wstring method = c.method;
    // Normalize the method names we accept for comparisons.
    std::wstring methodLower = method;
    std::transform(methodLower.begin(), methodLower.end(), methodLower.begin(), [](wchar_t ch) { return (wchar_t)towlower(ch); });
    bool lzma = methodLower == L"lzma" || methodLower == L"lzma2";
    std::wstring canonical = method;
    if (methodLower == L"lzma2") canonical = L"LZMA2";
    else if (methodLower == L"lzma") canonical = L"LZMA";
    else if (methodLower == L"ppmd") canonical = L"PPMd";
    else if (methodLower == L"bzip2") canonical = L"BZip2";
    else if (methodLower == L"deflate") canonical = L"Deflate";
    else if (methodLower == L"copy") canonical = L"Copy";
    args.push_back(L"-m0=" + canonical);
    if (lzma && !c.dictionary.empty() && c.level != 0) args.push_back(L"-md=" + c.dictionary);
    if (lzma && c.wordSize >= 5 && c.wordSize <= 273 && c.level != 0) args.push_back(L"-mfb=" + std::to_wstring(c.wordSize));
    if (methodLower != L"copy") args.push_back(c.solid ? L"-ms=on" : L"-ms=off");
    if (!c.password.empty()) {
        args.push_back(L"-p" + c.password);
        args.push_back(L"-mhe=" + std::wstring(c.encryptHeaders ? L"on" : L"off"));
    }
    args.push_back(archivePath);
    args.push_back(L"@" + listPath);
    std::wstring line;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) line.push_back(L' ');
        line += util::QuoteArg(args[i]);
    }
    return line;
}

bool ComputeFileCrc(const std::wstring& path, uint32_t& crc, uint64_t& size, std::wstring& error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = L"无法读取压缩数据：" + util::LastErrorText();
        return false;
    }
    uint32_t state = util::Crc32Start();
    size = 0;
    std::vector<uint8_t> buffer(1u << 20);
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(h, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
            error = L"读取压缩数据失败：" + util::LastErrorText();
            CloseHandle(h);
            return false;
        }
        if (read == 0) break;
        state = util::Crc32Update(state, buffer.data(), read);
        size += read;
    }
    CloseHandle(h);
    crc = util::Crc32End(state);
    return true;
}

bool CopyFileRange(HANDLE source, uint64_t offset, uint64_t size, HANDLE target, std::vector<uint8_t>& buffer,
                   std::wstring& error) {
    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(source, pos, nullptr, FILE_BEGIN)) {
        error = L"无法定位压缩数据：" + util::LastErrorText();
        return false;
    }
    uint64_t remaining = size;
    while (remaining > 0) {
        DWORD want = static_cast<DWORD>(std::min<uint64_t>(remaining, buffer.size()));
        DWORD read = 0;
        if (!ReadFile(source, buffer.data(), want, &read, nullptr) || read != want) {
            error = L"读取压缩数据失败：" + util::LastErrorText();
            return false;
        }
        if (!WriteFile(target, buffer.data(), read, &read, nullptr) || read != want) {
            error = L"写入输出文件失败：" + util::LastErrorText();
            return false;
        }
        remaining -= want;
    }
    return true;
}

} // namespace

std::wstring NormalizeRelativeEntry(const std::wstring& raw) {
    if (raw.empty()) return {};
    std::wstring normalized;
    normalized.reserve(raw.size());
    for (wchar_t c : raw) normalized.push_back(c == L'/' ? L'\\' : c);
    if (normalized[0] == L'\\') return {};
    if (normalized.size() >= 2 && normalized[1] == L':') return {};
    std::wstring out;
    size_t pos = 0;
    while (pos < normalized.size()) {
        size_t next = normalized.find(L'\\', pos);
        if (next == std::wstring::npos) next = normalized.size();
        std::wstring part = normalized.substr(pos, next - pos);
        pos = next + 1;
        if (part.empty() || part == L".") continue;
        if (part == L"..") return {};
        if (part.find(L':') != std::wstring::npos) return {};
        if (!out.empty()) out.push_back(L'\\');
        out += part;
    }
    return out;
}

bool ListArchiveEntries(const std::wstring& sevenZipExe, const std::wstring& archive,
                        std::vector<ArchiveEntry>& entries, std::wstring& error,
                        const std::wstring& password, bool* containsEncrypted) {
    entries.clear();
    if (containsEncrypted) *containsEncrypted = false;
    std::wstring cmd = util::QuoteArg(sevenZipExe) + L" l -slt -sccUTF-8 -y " + util::QuoteArg(archive);
    if (!password.empty()) cmd += L" " + util::QuoteArg(L"-p" + password);
    util::ProcessOptions options;
    options.commandLine = cmd;
    options.workDir = util::GetTempRoot();
    options.pollIntervalMs = 4;
    util::ProcessOutcome outcome = util::RunProcess(options);
    if (!outcome.started) {
        error = outcome.error;
        return false;
    }
    if (outcome.exitCode != 0) {
        std::wstring detail = LastOutputLines(outcome.rawOut, outcome.rawErr);
        error = L"无法读取压缩包（" + std::to_wstring(outcome.exitCode) + L"）：" + detail;
        return false;
    }
    bool inEntries = false;
    bool havePath = false;
    std::wstring path;
    bool isDir = false;
    uint64_t size = 0;
    bool encrypted = false;
    auto flush = [&]() {
        if (havePath) {
            std::wstring normalized = NormalizeRelativeEntry(path);
            if (!normalized.empty()) {
                ArchiveEntry e;
                e.path = normalized;
                e.isDirectory = isDir;
                e.size = size;
                e.encrypted = encrypted;
                if (encrypted && containsEncrypted) *containsEncrypted = true;
                entries.push_back(std::move(e));
            }
        }
        havePath = false;
        path.clear();
        isDir = false;
        size = 0;
        encrypted = false;
    };
    size_t pos = 0;
    const std::string& out = outcome.rawOut;
    while (pos <= out.size()) {
        size_t end = out.find('\n', pos);
        if (end == std::string::npos) end = out.size();
        std::string raw = out.substr(pos, end - pos);
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        pos = end + 1;
        std::wstring line = util::Utf8ToWide(raw);
        if (!inEntries) {
            if (util::Trim(line) == L"----------") inEntries = true;
            if (end == out.size()) break;
            continue;
        }
        if (util::Trim(line).empty()) {
            flush();
            if (end == out.size()) break;
            continue;
        }
        size_t eq = line.find(L" = ");
        if (eq != std::wstring::npos) {
            std::wstring key = line.substr(0, eq);
            std::wstring value = line.substr(eq + 3);
            if (key == L"Path") { path = value; havePath = true; }
            else if (key == L"Folder") { isDir = (value == L"+"); }
            else if (key == L"Size") { size = _wcstoui64(value.c_str(), nullptr, 10); }
            else if (key == L"Encrypted") { encrypted = (value == L"+"); }
            else if (key == L"Attributes") { if (!value.empty() && value[0] == L'D') isDir = true; }
        }
        if (end == out.size()) break;
    }
    flush();
    return true;
}

bool VerifyArchivePassword(const std::wstring& sevenZipExe, const std::wstring& archive,
                           const std::wstring& password, std::wstring& error) {
    if (password.empty()) return false;
    std::wstring cmd = util::QuoteArg(sevenZipExe) + L" t -y -sccUTF-8 -bso0 -bsp0 -p" +
                       util::QuoteArg(password) + L" " + util::QuoteArg(archive);
    util::ProcessOptions options;
    options.commandLine = cmd;
    options.workDir = util::GetTempRoot();
    options.pollIntervalMs = 4;
    util::ProcessOutcome outcome = util::RunProcess(options);
    if (outcome.started && outcome.exitCode == 0) return true;
    error = LastOutputLines(outcome.rawOut, outcome.rawErr);
    return false;
}

bool ExtractArchiveEntries(const std::wstring& sevenZipExe, const std::wstring& archive,
                           const std::vector<std::wstring>& entries, const std::wstring& destination,
                           std::wstring& error, const std::wstring& password) {
    if (entries.empty()) {
        error = L"未选择要提取的压缩包条目";
        return false;
    }
    if (!util::EnsureDirectory(destination)) {
        error = L"无法创建临时解包目录：" + destination;
        return false;
    }
    std::wstring prefix = util::QuoteArg(sevenZipExe) + L" x -y -sccUTF-8 -spd -scsUTF-8 " +
                          util::QuoteArg(L"-o" + destination) + L" " + util::QuoteArg(archive);
    if (!password.empty()) prefix += L" " + util::QuoteArg(L"-p" + password);
    size_t argvChars = 0;
    for (const auto& e : entries) argvChars += e.size() + 4;
    std::wstring cmd;
    std::wstring listFile;
    if (argvChars < 24000) {
        cmd = prefix + L" --";
        for (const auto& e : entries) cmd += L" " + util::QuoteArg(e);
    } else {
        listFile = util::PathJoin(util::GetTempRoot(), L"packed_list_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                                                           std::to_wstring(GetTickCount64()) + L".txt");
        std::string content("\xEF\xBB\xBF");
        for (const auto& e : entries) {
            std::string utf8 = util::WideToUtf8(e);
            content.append(utf8);
            content.append("\r\n");
        }
        if (!util::WriteFileBytes(listFile, content.data(), content.size(), true)) {
            error = L"无法写入临时列表文件";
            return false;
        }
        cmd = prefix + L" " + util::QuoteArg(L"@" + listFile);
    }
    util::ProcessOptions options;
    options.commandLine = cmd;
    options.workDir = util::GetTempRoot();
    options.pollIntervalMs = 4;
    util::ProcessOutcome outcome = util::RunProcess(options);
    if (!listFile.empty()) DeleteFileW(listFile.c_str());
    if (!outcome.started) {
        error = outcome.error;
        return false;
    }
    if (outcome.exitCode != 0) {
        error = L"解包所选压缩包条目失败（" + std::to_wstring(outcome.exitCode) + L"）：" +
                LastOutputLines(outcome.rawOut, outcome.rawErr);
        return false;
    }
    return true;
}

VolumeLayout PlanVolumes(uint64_t payloadSize, const std::wstring& baseName, uint64_t requestedSize,
                         int requestedCount, VolumeNaming naming, const std::wstring& namePattern) {
    VolumeLayout layout;
    if (payloadSize == 0) return layout;
    uint64_t perVolume = 0;
    if (requestedSize > 0) {
        perVolume = requestedSize;
    } else if (requestedCount > 1) {
        perVolume = (payloadSize + static_cast<uint64_t>(requestedCount) - 1) / static_cast<uint64_t>(requestedCount);
    } else {
        perVolume = payloadSize;
    }
    if (perVolume == 0) perVolume = payloadSize;
    uint64_t count = (payloadSize + perVolume - 1) / perVolume;
    if (count > 9999) return layout;
    layout.count = static_cast<int>(count);
    layout.perVolume = perVolume;
    uint64_t offset = 0;
    int digits = static_cast<int>(std::to_wstring(layout.count).size());
    int width = std::max(3, digits);
    auto pad = [&](int number) {
        std::wstring s = std::to_wstring(number);
        while (static_cast<int>(s.size()) < width) s.insert(s.begin(), L'0');
        return s;
    };
    const std::wstring customPattern = util::Trim(namePattern);
    const bool useCustomPattern = !customPattern.empty();
    std::wstring pattern = customPattern;
    if (useCustomPattern && pattern.find(L"{num}") == std::wstring::npos) {
        if (naming == VolumeNaming::Suffix) {
            // Suffix form: the padded number is appended after the typed text
            // verbatim (for example "release.sfx" -> "release.sfx001").
            pattern += L"{num}";
        } else {
            // File-name form: keep the typed extension and put the padded
            // number into the stem (for example "release.sfx" ->
            // "release_part001.sfx").
            const size_t dot = pattern.find_last_of(L'.');
            if (dot != std::wstring::npos && dot > 0)
                pattern.insert(dot, L"_part{num}");
            else
                pattern += L"_part{num}";
        }
    }
    for (int i = 1; i <= layout.count; ++i) {
        uint64_t size = std::min(perVolume, payloadSize - offset);
        layout.offsets.push_back(offset);
        layout.sizes.push_back(size);
        offset += size;
        std::wstring name;
        if (!useCustomPattern) {
            if (layout.count == 1) name = baseName + L".exe";
            else if (naming == VolumeNaming::Suffix)
                name = (i == 1) ? baseName + L".exe" : baseName + L".sfx" + pad(i);
            else
                name = baseName + L"_part" + pad(i) + (i == 1 ? L".exe" : L".sfx");
        } else {
            // Expand every literal {num}.  The counter is zero-padded to the
            // same width as the previous default (at least 3 digits).
            const std::wstring number = pad(i);
            size_t pos = 0;
            for (;;) {
                const size_t hit = pattern.find(L"{num}", pos);
                if (hit == std::wstring::npos) {
                    name.append(pattern, pos, std::wstring::npos);
                    break;
                }
                name.append(pattern, pos, hit - pos);
                name += number;
                pos = hit + 5;
            }
            // Only the first volume is the self-extracting launcher.  A
            // user-supplied pattern such as "压缩包.sfx{num}" stays literal
            // for later parts; make the launcher executable by appending
            // .exe when the pattern did not already provide it.
            auto endsExe = [](const std::wstring& s) {
                if (s.size() < 4) return false;
                return _wcsicmp(s.c_str() + s.size() - 4, L".exe") == 0;
            };
            if (i == 1 && !endsExe(name)) name += L".exe";
            if (name.empty() || name == L"." || name == L".." || name.size() > 240 ||
                name.back() == L'.' || name.back() == L' ') return VolumeLayout{};
            for (wchar_t ch : name) {
                if (ch < 32 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
                    ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|')
                    return VolumeLayout{};
            }
            for (const auto& previous : layout.names) {
                if (_wcsicmp(previous.c_str(), name.c_str()) == 0) return VolumeLayout{};
            }
        }
        layout.names.push_back(std::move(name));
    }
    return layout;
}

bool LoadIconFileForImport(const std::wstring& path, const std::vector<uint8_t>& fileBytes,
                           std::vector<uint8_t>& icoBytes, std::wstring& error) {
    if (fileBytes.size() >= 6 && fileBytes[0] == 0 && fileBytes[1] == 0 && fileBytes[2] == 1 && fileBytes[3] == 0) {
        if (!ValidateIco(fileBytes, error)) return false;
        icoBytes = fileBytes;
        return true;
    }
    if (fileBytes.size() >= 8 && fileBytes[0] == 0x89 && fileBytes[1] == 'P' && fileBytes[2] == 'N' && fileBytes[3] == 'G') {
        return WrapPngAsIco(fileBytes, icoBytes, error);
    }
    (void)path;
    error = L"请选择 .ico 图标，或不超过 256×256 的 .png 图标";
    return false;
}

BuildResult BuildSfxPackage(const BuildRequest& request, const BuildTools& tools, const BuildCallbacks& callbacks) {
    BuildResult result;
    Logger log;
    log.callbacks = callbacks;
    log.result = &result;

    auto fail = [&](const std::wstring& message) {
        result.error = message;
        return result;
    };
    const std::wstring kCancelled = L"已取消打包。";

    std::wstring baseName = util::Trim(request.baseName);
    if (EndsWithNoCase(baseName, L".exe")) baseName.resize(baseName.size() - 4);
    if (!ValidateBaseName(baseName)) return fail(L"输出文件名无效：不能为空，且不能包含 \\ / : * ? \" < > | 或以点、空格结尾");
    if (request.outputDir.empty()) return fail(L"请选择输出路径");
    std::wstring outputDir = util::NormalizePath(request.outputDir);
    if (!util::EnsureDirectory(outputDir)) return fail(L"无法创建输出目录：" + outputDir);
    if (!util::PathExists(tools.sevenZipExe) || util::IsDirectory(tools.sevenZipExe))
        return fail(L"缺少可用的 7-Zip 压缩引擎：" + tools.sevenZipExe);
    if (!util::PathExists(tools.sfxTemplate) || util::IsDirectory(tools.sfxTemplate))
        return fail(L"缺少自解压模板：" + tools.sfxTemplate);
    if (request.sources.empty()) return fail(L"请先添加要打包的文件、文件夹或压缩包内容");

    const CompressionOptions& comp = request.compression;
    if (comp.level < 0 || comp.level > 9) return fail(L"压缩等级必须在 0 到 9 之间");
    std::wstring methodLower = comp.method;
    std::transform(methodLower.begin(), methodLower.end(), methodLower.begin(), [](wchar_t ch) { return (wchar_t)towlower(ch); });
    const bool lzma = methodLower == L"lzma" || methodLower == L"lzma2";
    if (!lzma && methodLower != L"ppmd" && methodLower != L"bzip2" && methodLower != L"deflate" && methodLower != L"copy")
        return fail(L"不支持的压缩方法：" + comp.method);
    if (lzma && comp.level != 0) {
        if (comp.dictionary.empty()) return fail(L"请选择字典大小");
        if (comp.wordSize < 5 || comp.wordSize > 273) return fail(L"单词大小（fast bytes）必须在 5 到 273 之间");
    }
    for (wchar_t c : comp.password) {
        if (c == L'\r' || c == L'\n' || c == L'\0') return fail(L"压缩密码不能包含换行符");
    }
    if (request.volumeCount < 1 || request.volumeCount > 9999) return fail(L"分卷数量必须在 1 到 9999 之间");
    if (!request.customIcon.empty()) {
        std::wstring iconError;
        if (!ValidateIco(request.customIcon, iconError)) return fail(iconError);
    }

    bool customTemplate = util::NormalizePath(tools.sfxTemplate) != util::NormalizePath(tools.sfxTemplate);
    (void)customTemplate;
    if (!request.sfx.volumes.empty()) {
        // volumes are generated below
    }
    SfxConfig config = request.sfx;
    config.volumes.clear();
    config.encrypted = !comp.password.empty();
    config.encryptHeaders = config.encrypted && comp.encryptHeaders;
    config.totalPayloadSize = 0;
    config.payloadCrc = 0;

    TempGuard temp;
    if (!util::CreateUniqueTempDir(L"build", temp.path)) {
        // A locked-down machine may deny every profile/system temp location.
        // The chosen output folder is writable by definition, so keep the
        // work directory beside the result and remove it afterwards.
        if (!util::CreateUniqueTempDirIn(request.outputDir, L".packed-work", temp.path)) {
            return fail(L"无法创建临时工作目录，请确认输出目录可写：" + util::LastErrorText());
        }
    }
    const std::wstring work = temp.path;
    const std::wstring stageRoot = util::PathJoin(work, L"payload");
    const std::wstring outRoot = util::PathJoin(work, L"out");
    if (!util::EnsureDirectory(stageRoot) || !util::EnsureDirectory(outRoot)) return fail(L"无法创建临时目录");

    // ---- stage all sources into one mirror directory --------------------
    for (const auto& src : request.sources) {
        if (src.path.empty()) return fail(L"文件来源为空");
        if (src.kind == SourceSpec::Kind::ArchiveEntry) {
            if (NormalizeRelativeEntry(src.entry).empty()) return fail(L"压缩包条目路径无效：" + src.entry);
        } else if (src.kind == SourceSpec::Kind::MappedFile || src.kind == SourceSpec::Kind::MappedFolder) {
            if (!util::PathExists(src.path)) return fail(L"文件或文件夹不存在：" + src.path);
            if (NormalizeRelativeEntry(src.entry).empty()) return fail(L"目标路径无效：" + src.entry);
        } else if (!util::PathExists(src.path)) {
            return fail(L"文件或文件夹不存在：" + src.path);
        }
    }

    std::vector<ArchiveGroup> groups;
    for (const auto& src : request.sources) {
        if (log.cancelled()) return fail(kCancelled);
        if (src.kind != SourceSpec::Kind::ArchiveEntry) continue;
        ArchiveGroup* group = nullptr;
        for (auto& g : groups) {
            if (EqualsNoCase(g.archive, src.path)) { group = &g; break; }
        }
        if (!group) {
            groups.emplace_back();
            group = &groups.back();
            group->archive = src.path;
            group->extractDir = util::PathJoin(work, L"arc" + std::to_wstring(groups.size()));
        }
        if (group->password.empty() && !src.password.empty()) group->password = src.password;
        std::wstring rel = NormalizeRelativeEntry(src.entry);
        if (std::find(group->entries.begin(), group->entries.end(), rel) == group->entries.end())
            group->entries.push_back(rel);
    }
    for (auto& group : groups) {
        if (log.cancelled()) return fail(kCancelled);
        log(L"提取压缩包内容：" + group.archive);
        std::wstring extractError;
        if (!ExtractArchiveEntries(tools.sevenZipExe, group.archive, group.entries, group.extractDir, extractError,
                                   group.password)) {
            return fail(extractError);
        }
    }

    for (const auto& src : request.sources) {
        if (log.cancelled()) return fail(kCancelled);
        if (src.kind == SourceSpec::Kind::File) {
            if (util::IsDirectory(src.path)) return fail(L"不是文件：" + src.path);
            std::wstring rel = util::FileName(src.path);
            if (NormalizeRelativeEntry(rel).empty()) return fail(L"文件名无效：" + src.path);
            log(L"添加文件：" + src.path + L" → " + rel);
            std::wstring copyError;
            if (!CopyIntoTree(stageRoot, rel, src.path, false, log, copyError)) return fail(copyError);
        } else if (src.kind == SourceSpec::Kind::Folder) {
            std::wstring folder = TrimTrailingSeparators(src.path);
            if (!util::IsDirectory(folder)) return fail(L"不是文件夹：" + src.path);
            std::wstring rel = util::FileName(folder);
            if (rel.empty() || NormalizeRelativeEntry(rel).empty()) return fail(L"不能直接添加磁盘根目录，请选择其中的文件夹");
            log(L"添加文件夹：" + folder + L" → " + rel);
            std::wstring copyError;
            if (!CopyIntoTree(stageRoot, rel, folder, true, log, copyError)) return fail(copyError);
        } else if (src.kind == SourceSpec::Kind::MappedFile) {
            if (util::IsDirectory(src.path)) return fail(L"不是文件：" + src.path);
            std::wstring rel = NormalizeRelativeEntry(src.entry);
            log(L"添加文件：" + src.path + L" → " + rel);
            std::wstring copyError;
            if (!CopyIntoTree(stageRoot, rel, src.path, false, log, copyError)) return fail(copyError);
        } else if (src.kind == SourceSpec::Kind::MappedFolder) {
            if (!util::IsDirectory(src.path)) return fail(L"不是文件夹：" + src.path);
            std::wstring rel = NormalizeRelativeEntry(src.entry);
            log(L"添加文件夹：" + src.path + L" → " + rel);
            std::wstring copyError;
            if (!CopyIntoTree(stageRoot, rel, src.path, true, log, copyError)) return fail(copyError);
        } else {
            std::wstring rel = NormalizeRelativeEntry(src.entry);
            ArchiveGroup* group = nullptr;
            for (auto& g : groups) {
                if (EqualsNoCase(g.archive, src.path)) { group = &g; break; }
            }
            if (!group) return fail(L"内部错误：找不到已提取的压缩包分组");
            bool alreadyCovered = false;
            for (const auto& staged : group->stagedPaths) {
                if (EqualsNoCase(staged, rel) || IsRangeInDirectory(rel, staged)) { alreadyCovered = true; break; }
            }
            if (alreadyCovered) continue;
            std::wstring extracted = util::PathJoin(group->extractDir, rel);
            if (!util::PathExists(extracted)) return fail(L"提取后找不到条目：" + src.entry);
            bool isDir = util::IsDirectory(extracted);
            log(L"添加压缩包内容：" + util::FileName(group->archive) + L" › " + rel);
            std::wstring copyError;
            if (!CopyIntoTree(stageRoot, rel, extracted, isDir, log, copyError)) return fail(copyError);
            group->stagedPaths.push_back(rel);
        }
    }

    std::vector<std::wstring> topLevel;
    {
        std::error_code ec;
        fs::directory_iterator it(fs::path(stageRoot), ec);
        if (ec) return fail(L"无法读取打包暂存目录：" + util::Utf8ToWide(ec.message()));
        for (; it != fs::directory_iterator(); it.increment(ec)) {
            if (ec) return fail(L"读取打包暂存目录失败");
            topLevel.push_back(it->path().filename().wstring());
        }
    }
    if (topLevel.empty()) return fail(L"没有可打包的内容");
    std::sort(topLevel.begin(), topLevel.end());

    // ---- create the 7z payload -----------------------------------------
    const std::wstring archivePath = util::PathJoin(work, L"payload.7z");
    const std::wstring listPath = util::PathJoin(work, L"files.txt");
    {
        std::string listBytes("\xEF\xBB\xBF");
        for (const auto& name : topLevel) {
            listBytes += util::WideToUtf8(name);
            listBytes += "\r\n";
        }
        if (!util::WriteFileBytes(listPath, listBytes.data(), listBytes.size(), true))
            return fail(L"无法写入 7-Zip 文件列表");
    }
    log(L"开始压缩 " + std::to_wstring(topLevel.size()) + L" 个顶层项目（" + comp.method + L"，等级 " +
        std::to_wstring(comp.level) + L"）" + (comp.password.empty() ? L"" : L"，已启用密码保护"));
    if (log.cancelled()) return fail(kCancelled);

    util::ProcessOptions proc;
    proc.commandLine = util::QuoteArg(tools.sevenZipExe) + L" " +
                       Build7zAddCommand(request, archivePath, listPath);
    proc.workDir = stageRoot;
    proc.pollIntervalMs = 8;
    proc.shouldCancel = callbacks.shouldCancel;
    proc.onPercent = [&](int percent) { log.progress(percent); };
    proc.onLine = [&](const std::wstring& line) { log(line); };
    util::ProcessOutcome outcome = util::RunProcess(proc);
    if (!outcome.started) return fail(outcome.error);
    if (outcome.cancelled || log.cancelled()) return fail(kCancelled);
    if (outcome.exitCode != 0 && outcome.exitCode != 1) {
        return fail(L"压缩失败（7-Zip 退出码 " + std::to_wstring(outcome.exitCode) + L"）：" +
                    LastOutputLines(outcome.rawOut, outcome.rawErr));
    }
    uint64_t payloadSize = 0;
    bool sizeOk = false;
    payloadSize = util::FileSize(archivePath, &sizeOk);
    if (!sizeOk || payloadSize == 0) {
        return fail(L"压缩失败：未生成有效的 7z 数据。" + LastOutputLines(outcome.rawOut, outcome.rawErr));
    }
    if (outcome.exitCode == 1) log(L"7-Zip 报告了非致命警告（退出码 1），请确认压缩包内容完整。");
    log(L"压缩完成，压缩包大小 " + util::FormatSize(payloadSize));
    log.progress(100);

    // ---- payload checksum ----------------------------------------------
    if (log.cancelled()) return fail(kCancelled);
    uint32_t payloadCrc = 0;
    uint64_t checkedSize = 0;
    std::wstring crcError;
    if (!ComputeFileCrc(archivePath, payloadCrc, checkedSize, crcError)) return fail(crcError);
    if (checkedSize != payloadSize) return fail(L"压缩数据长度发生变化，无法继续打包");

    VolumeLayout layout = PlanVolumes(payloadSize, baseName, request.volumeSize, request.volumeCount, request.naming,
                                      request.volumePattern);
    if (layout.count <= 0 || layout.count > 9999 || static_cast<int>(layout.names.size()) != layout.count) {
        return fail(L"分卷参数无效：请检查每卷大小、分卷数量及分卷命名（文件名不能含路径分隔符或 \\ / : * ? \" < > |）");
    }
    config.volumes = layout.names;
    config.totalPayloadSize = payloadSize;
    config.payloadCrc = payloadCrc;
    const std::string configJson = SerializeSfxConfig(config);
    if (configJson.size() > static_cast<size_t>(UINT32_MAX)) return fail(L"内嵌配置过大");

    // ---- write volume files in the temp directory ----------------------
    HANDLE payload = CreateFileW(archivePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (payload == INVALID_HANDLE_VALUE) return fail(L"无法打开临时压缩包：" + util::LastErrorText());
    std::vector<uint8_t> ioBuffer(1u << 20);
    std::wstring writeError;
    bool writeOk = true;
    uint64_t stubSize = 0;
    for (int i = 0; i < layout.count && writeOk; ++i) {
        if (log.cancelled()) {
            writeOk = false;
            writeError = kCancelled;
            break;
        }
        std::wstring tempOut = util::PathJoin(outRoot, L"vol_" + std::to_wstring(i + 1) + L".bin");
        if (i == 0) {
            if (!util::CopyFileSimple(tools.sfxTemplate, tempOut, true)) {
                writeOk = false;
                writeError = L"无法复制自解压模板：" + util::LastErrorText();
                break;
            }
            if (!request.customIcon.empty()) {
                std::wstring iconError;
                if (!ApplyIconToExecutable(tempOut, request.customIcon, iconError)) {
                    writeOk = false;
                    writeError = iconError;
                    break;
                }
            }
            stubSize = util::FileSize(tempOut, &sizeOk);
            if (!sizeOk || stubSize == 0) { writeOk = false; writeError = L"自解压模板无效"; break; }
            log(L"自解压引导程序大小：" + util::FormatSize(stubSize));
        }
        HANDLE out = CreateFileW(tempOut.c_str(), GENERIC_WRITE, 0, nullptr, i == 0 ? OPEN_EXISTING : CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            writeOk = false;
            writeError = L"无法创建输出文件：" + util::LastErrorText();
            break;
        }
        if (i == 0) {
            LARGE_INTEGER end{};
            if (!SetFilePointerEx(out, end, nullptr, FILE_END)) { writeOk = false; writeError = L"无法写入自解压程序：" + util::LastErrorText(); }
        }
        if (writeOk) {
            writeOk = CopyFileRange(payload, layout.offsets[i], layout.sizes[i], out, ioBuffer, writeError);
        }
        if (writeOk && i == 0) {
            DWORD written = 0;
            if (!WriteFile(out, configJson.data(), static_cast<DWORD>(configJson.size()), &written, nullptr) ||
                written != configJson.size()) {
                writeOk = false;
                writeError = L"写入内嵌配置失败：" + util::LastErrorText();
            } else {
                SfxFooter footer{};
                std::memcpy(footer.magic, kFooterMagic, 8);
                footer.version = kFormatVersion;
                footer.flags = 0;
                footer.stubSize = stubSize;
                footer.configOffset = stubSize + layout.sizes[0];
                footer.configSize = static_cast<uint32_t>(configJson.size());
                footer.configCrc = util::Crc32(configJson.data(), configJson.size());
                footer.totalPayloadSize = payloadSize;
                footer.payloadCrc = payloadCrc;
                footer.reserved = 0;
                if (!WriteFile(out, &footer, sizeof(footer), &written, nullptr) || written != sizeof(footer)) {
                    writeOk = false;
                    writeError = L"写入配置尾记录失败：" + util::LastErrorText();
                }
            }
        }
        if (writeOk && !FlushFileBuffers(out)) {
            writeOk = false;
            writeError = L"刷新输出文件失败：" + util::LastErrorText();
        }
        CloseHandle(out);
    }
    CloseHandle(payload);
    if (!writeOk) return fail(writeError);
    if (log.cancelled()) return fail(kCancelled);

    // ---- publish the generated volumes ---------------------------------
    std::vector<std::wstring> moved;
    for (int i = 0; i < layout.count; ++i) {
        std::wstring tempOut = util::PathJoin(outRoot, L"vol_" + std::to_wstring(i + 1) + L".bin");
        std::wstring finalPath = util::PathJoin(outputDir, layout.names[i]);
        if (!MoveFileExW(tempOut.c_str(), finalPath.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) {
            return fail(L"无法写入输出文件 " + finalPath + L"：" + util::LastErrorText());
        }
        result.outputs.push_back(finalPath);
        moved.push_back(finalPath);
        log(L"已生成：" + finalPath + L"（" + util::FormatSize(util::FileSize(finalPath)) + L"）");
    }

    // Remove stale volumes from an older build that used the same base name
    // and naming style but more parts. Only our generated numeric names match.
    if (layout.count > 1 && util::Trim(request.volumePattern).empty()) {
        int width = std::max(3, static_cast<int>(std::to_wstring(layout.count).size()));
        auto pad = [&](int n) {
            std::wstring s = std::to_wstring(n);
            while (static_cast<int>(s.size()) < width) s.insert(s.begin(), L'0');
            return s;
        };
        for (int i = layout.count + 1; i <= 9999; ++i) {
            std::wstring stale = (request.naming == VolumeNaming::Suffix)
                                     ? baseName + L".sfx" + pad(i)
                                     : baseName + L"_part" + pad(i) + L".sfx";
            std::wstring stalePath = util::PathJoin(outputDir, stale);
            DWORD attrs = GetFileAttributesW(stalePath.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(stalePath.c_str());
        }
    }

    result.ok = true;
    return result;
}

} // namespace packed
