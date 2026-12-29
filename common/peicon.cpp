#include "peicon.h"

#include "resource_ids.h"
#include "util.h"

#include <cstring>
#include <windows.h>

namespace packed {

namespace {

#pragma pack(push, 1)
struct IcoHeader {
    uint16_t reserved;
    uint16_t type;
    uint16_t count;
};
struct IcoEntry {
    uint8_t width;
    uint8_t height;
    uint8_t colors;
    uint8_t reserved;
    uint16_t planes;
    uint16_t bitCount;
    uint32_t bytes;
    uint32_t offset;
};
struct GroupEntry {
    uint8_t width;
    uint8_t height;
    uint8_t colors;
    uint8_t reserved;
    uint16_t planes;
    uint16_t bitCount;
    uint32_t bytes;
    uint16_t id;
};
#pragma pack(pop)

uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct GroupInfo {
    std::vector<uint16_t> ids;
    std::vector<LANGID> languages;
};

BOOL CALLBACK GroupLangProc(HMODULE, LPCWSTR, LPCWSTR, WORD lang, LONG_PTR param) {
    reinterpret_cast<GroupInfo*>(param)->languages.push_back(static_cast<LANGID>(lang));
    return TRUE;
}

BOOL CALLBACK IconLangProc(HMODULE, LPCWSTR, LPCWSTR, WORD lang, LONG_PTR param) {
    reinterpret_cast<std::vector<LANGID>*>(param)->push_back(static_cast<LANGID>(lang));
    return TRUE;
}

} // namespace

bool ValidateIco(const std::vector<uint8_t>& bytes, std::wstring& error) {
    if (bytes.size() < sizeof(IcoHeader)) {
        error = L"图标文件过小或已损坏";
        return false;
    }
    IcoHeader header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.reserved != 0 || header.type != 1 || header.count == 0 || header.count > 64) {
        error = L"不是有效的 .ico 图标文件";
        return false;
    }
    if (bytes.size() < sizeof(IcoHeader) + static_cast<size_t>(header.count) * sizeof(IcoEntry)) {
        error = L"图标目录不完整";
        return false;
    }
    for (uint16_t i = 0; i < header.count; ++i) {
        IcoEntry entry{};
        std::memcpy(&entry, bytes.data() + sizeof(IcoHeader) + static_cast<size_t>(i) * sizeof(IcoEntry), sizeof(entry));
        if (entry.bytes == 0 || static_cast<uint64_t>(entry.offset) + entry.bytes > bytes.size()) {
            error = L"图标图像数据超出文件范围";
            return false;
        }
    }
    return true;
}

bool WrapPngAsIco(const std::vector<uint8_t>& png, std::vector<uint8_t>& ico, std::wstring& error) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (png.size() < 33 || std::memcmp(png.data(), sig, 8) != 0 || std::memcmp(png.data() + 12, "IHDR", 4) != 0) {
        error = L"无效的 PNG 图片";
        return false;
    }
    uint32_t width = (static_cast<uint32_t>(png[16]) << 24) | (static_cast<uint32_t>(png[17]) << 16) |
                     (static_cast<uint32_t>(png[18]) << 8) | png[19];
    uint32_t height = (static_cast<uint32_t>(png[20]) << 24) | (static_cast<uint32_t>(png[21]) << 16) |
                      (static_cast<uint32_t>(png[22]) << 8) | png[23];
    if (width == 0 || height == 0 || width > 256 || height > 256) {
        error = L"作为图标的 PNG 尺寸必须在 256×256 以内";
        return false;
    }
    ico.clear();
    IcoHeader header{0, 1, 1};
    IcoEntry entry{};
    entry.width = static_cast<uint8_t>(width == 256 ? 0 : width);
    entry.height = static_cast<uint8_t>(height == 256 ? 0 : height);
    entry.colors = 0;
    entry.reserved = 0;
    entry.planes = 1;
    entry.bitCount = 32;
    entry.bytes = static_cast<uint32_t>(png.size());
    entry.offset = sizeof(IcoHeader) + sizeof(IcoEntry);
    const auto* hp = reinterpret_cast<const uint8_t*>(&header);
    const auto* ep = reinterpret_cast<const uint8_t*>(&entry);
    ico.insert(ico.end(), hp, hp + sizeof(header));
    ico.insert(ico.end(), ep, ep + sizeof(entry));
    ico.insert(ico.end(), png.begin(), png.end());
    return ValidateIco(ico, error);
}

bool ApplyIconToExecutable(const std::wstring& exePath, const std::vector<uint8_t>& ico, std::wstring& error) {
    if (!ValidateIco(ico, error)) return false;
    IcoHeader icoHeader{};
    std::memcpy(&icoHeader, ico.data(), sizeof(icoHeader));

    HMODULE module = LoadLibraryExW(exePath.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) {
        error = L"无法读取自解压模板资源：" + util::LastErrorText();
        return false;
    }
    GroupInfo original;
    EnumResourceLanguagesW(module, RT_GROUP_ICON, MAKEINTRESOURCEW(PACKED_IDI_SFX_ICON), GroupLangProc,
                           reinterpret_cast<LONG_PTR>(&original));
    HRSRC groupRes = FindResourceW(module, MAKEINTRESOURCEW(PACKED_IDI_SFX_ICON), RT_GROUP_ICON);
    if (groupRes) {
        DWORD groupSize = SizeofResource(module, groupRes);
        HGLOBAL h = LoadResource(module, groupRes);
        const uint8_t* data = h ? static_cast<const uint8_t*>(LockResource(h)) : nullptr;
        if (data && groupSize >= 6) {
            uint16_t count = static_cast<uint16_t>(data[4] | (data[5] << 8));
            if (groupSize >= 6 + static_cast<DWORD>(count) * 14) {
                for (uint16_t i = 0; i < count; ++i) {
                    const uint8_t* e = data + 6 + static_cast<size_t>(i) * 14;
                    original.ids.push_back(static_cast<uint16_t>(e[12] | (e[13] << 8)));
                }
            }
        }
    }
    LANGID language = original.languages.empty() ? static_cast<LANGID>(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US))
                                                  : original.languages[0];
    FreeLibrary(module);
    if (original.ids.empty()) {
        error = L"自解压模板中缺少默认图标资源";
        return false;
    }

    HANDLE update = BeginUpdateResourceW(exePath.c_str(), FALSE);
    if (!update) {
        error = L"无法更新自解压程序图标：" + util::LastErrorText();
        return false;
    }
    bool ok = true;
    for (uint16_t id : original.ids) {
        if (!UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(id), language, nullptr, 0)) ok = false;
    }
    const uint16_t firstId = 100;
    std::vector<uint8_t> group;
    group.resize(6 + static_cast<size_t>(icoHeader.count) * sizeof(GroupEntry));
    group[0] = 0;
    group[1] = 0;
    group[2] = 1;
    group[3] = 0;
    group[4] = static_cast<uint8_t>(icoHeader.count & 0xFF);
    group[5] = static_cast<uint8_t>((icoHeader.count >> 8) & 0xFF);
    for (uint16_t i = 0; i < icoHeader.count && ok; ++i) {
        IcoEntry entry{};
        std::memcpy(&entry, ico.data() + sizeof(IcoHeader) + static_cast<size_t>(i) * sizeof(IcoEntry), sizeof(entry));
        if (entry.width > 0 && (entry.width < 16 || entry.height < 16)) {
            // Keep small icons anyway; Windows accepts them.
        }
        uint16_t id = static_cast<uint16_t>(firstId + i);
        if (!UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(id), language,
                             const_cast<uint8_t*>(ico.data()) + entry.offset, entry.bytes)) {
            ok = false;
            break;
        }
        GroupEntry ge{};
        ge.width = entry.width;
        ge.height = entry.height;
        ge.colors = entry.colors;
        ge.reserved = 0;
        ge.planes = entry.planes;
        ge.bitCount = entry.bitCount;
        ge.bytes = entry.bytes;
        ge.id = id;
        std::memcpy(group.data() + 6 + static_cast<size_t>(i) * sizeof(GroupEntry), &ge, sizeof(ge));
    }
    if (ok && !UpdateResourceW(update, RT_GROUP_ICON, MAKEINTRESOURCEW(PACKED_IDI_SFX_ICON), language,
                               group.data(), static_cast<DWORD>(group.size()))) {
        ok = false;
    }
    if (!EndUpdateResourceW(update, FALSE)) ok = false;
    if (!ok) {
        error = L"写入自解压程序图标失败：" + util::LastErrorText();
        return false;
    }
    return true;
}

} // namespace packed
