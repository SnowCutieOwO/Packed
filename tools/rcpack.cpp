// Build-time resource packer. Packs an input file as:
//   "PKR1" | uint32 originalSize | XPRESS (RtlCompressBuffer format 3) stream
// The builder and SFX stub unpack these resources with LoadPackedResourceBytes.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using GetWorkSpaceSizeFn = LONG(WINAPI*)(USHORT, PULONG, PULONG);
using CompressFn = LONG(WINAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, ULONG, PULONG, PVOID);

bool ReadAll(const wchar_t* path, std::vector<uint8_t>& data) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 64ll * 1024 * 1024) {
        CloseHandle(file);
        return false;
    }
    data.resize(static_cast<size_t>(size.QuadPart));
    DWORD done = 0;
    bool ok = true;
    while (done < data.size()) {
        DWORD read = 0;
        const DWORD chunk = static_cast<DWORD>(data.size() - done);
        if (!ReadFile(file, data.data() + done, chunk, &read, nullptr) || read == 0) {
            ok = false;
            break;
        }
        done += read;
    }
    CloseHandle(file);
    return ok && done == data.size();
}

bool WriteAll(const wchar_t* path, const void* bytes, size_t size) {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto* data = static_cast<const uint8_t*>(bytes);
    DWORD done = 0;
    bool ok = true;
    while (done < size) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(size - done);
        if (!WriteFile(file, data + done, chunk, &written, nullptr) || written != chunk) {
            ok = false;
            break;
        }
        done += written;
    }
    CloseHandle(file);
    return ok;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) {
        std::fwprintf(stderr, L"usage: rcpack <input> <output.pkr>\n");
        return 2;
    }
    std::vector<uint8_t> input;
    if (!ReadAll(argv[1], input)) {
        std::fwprintf(stderr, L"rcpack: cannot read %ls\n", argv[1]);
        return 3;
    }
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto getWorkSpace = ntdll ? reinterpret_cast<GetWorkSpaceSizeFn>(
                                    GetProcAddress(ntdll, "RtlGetCompressionWorkSpaceSize"))
                              : nullptr;
    auto compressBuffer = ntdll ? reinterpret_cast<CompressFn>(
                                     GetProcAddress(ntdll, "RtlCompressBuffer"))
                                : nullptr;
    if (!getWorkSpace || !compressBuffer) {
        std::fwprintf(stderr, L"rcpack: Windows compression API unavailable\n");
        return 4;
    }

    constexpr USHORT kFormatXpress = 3;
    ULONG workspaceSize = 0;
    ULONG fragmentSize = 0;
    if (getWorkSpace(kFormatXpress, &workspaceSize, &fragmentSize) < 0 || workspaceSize == 0) {
        std::fwprintf(stderr, L"rcpack: RtlGetCompressionWorkSpaceSize failed\n");
        return 5;
    }
    std::vector<uint8_t> output(8 + input.size());
    std::vector<uint8_t> workspace(workspaceSize);
    ULONG compressedSize = 0;
    LONG status = compressBuffer(kFormatXpress, input.data(), static_cast<ULONG>(input.size()),
                                 output.data() + 8, static_cast<ULONG>(input.size()), 4096,
                                 &compressedSize, workspace.data());
    if (status < 0 || compressedSize == 0 || compressedSize + 8 >= input.size()) {
        std::fwprintf(stderr, L"rcpack: compression failed for %ls (status 0x%08lx)\n", argv[1],
                      static_cast<unsigned long>(status));
        return 6;
    }
    const uint8_t magic[4] = {'P', 'K', 'R', '1'};
    std::memcpy(output.data(), magic, 4);
    const uint32_t originalSize = static_cast<uint32_t>(input.size());
    std::memcpy(output.data() + 4, &originalSize, sizeof(originalSize));
    if (!WriteAll(argv[2], output.data(), 8 + compressedSize)) {
        std::fwprintf(stderr, L"rcpack: cannot write %ls\n", argv[2]);
        return 7;
    }
    std::wprintf(L"rcpack: %ls  %u -> %u bytes (%.1f%%)\n", argv[1],
                 static_cast<unsigned>(input.size()), static_cast<unsigned>(compressedSize + 8),
                 100.0 * static_cast<double>(compressedSize + 8) / static_cast<double>(input.size()));
    return 0;
}
