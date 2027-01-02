#include "config.h"

#include "json.h"
#include "util.h"

#include <cstring>

namespace packed {

using json::Value;

void SfxConfig::SetDefaults() {
    oneWindow = false;
    steps[0].title = L"解压";
    steps[0].body = L"点击“开始”，将文件解压到下面的目录。";
    steps[1].title = L"解压界面";
    steps[1].body = L"正在解压，请稍候……";
    steps[2].title = L"解压完成";
    steps[2].body = L"文件已成功解压。";
    allowPathSelect = true;
    showProgress = true;
    showLog = false;
    imageFileName.clear();
    imageBytes.clear();
    images = {};
    optimizeImages = false;
    imageCompressLevel = 1;
    soundFileName.clear();
    soundBytes.clear();
    openDirAfter = false;
    soundReminder = false;
    popupReminder = false;
    autoExit = false;
    duplicateMode = 0;
    encrypted = false;
    encryptHeaders = false;
    runProgram.clear();
    triggers.clear();
    shortcuts.clear();
    volumes.clear();
    totalPayloadSize = 0;
    payloadCrc = 0;
}

static Value BytesValue(const std::vector<uint8_t>& bytes, const std::wstring& name) {
    Value v = Value::object();
    v.set("name", util::WideToUtf8(name));
    v.set("data", util::Base64Encode(bytes));
    return v;
}

std::string SerializeSfxConfig(const SfxConfig& config) {
    Value root = Value::object();
    root.set("schema", 1);
    root.set("oneWindow", config.oneWindow);
    Value steps = Value::array();
    for (const auto& step : config.steps) {
        Value s = Value::object();
        s.set("title", util::WideToUtf8(step.title));
        s.set("body", util::WideToUtf8(step.body));
        steps.push(std::move(s));
    }
    root.set("steps", std::move(steps));
    root.set("allowPathSelect", config.allowPathSelect);
    root.set("showProgress", config.showProgress);
    root.set("showLog", config.showLog);
    root.set("image", BytesValue(config.imageBytes, config.imageFileName));
    root.set("optimizeImages", config.optimizeImages);
    root.set("imageCompressLevel", config.imageCompressLevel);
    Value images = Value::array();
    for (const auto& slot : config.images) {
        Value image = Value::object();
        image.set("enabled", slot.enabled);
        image.set("name", util::WideToUtf8(slot.fileName));
        image.set("data", util::Base64Encode(slot.imageBytes));
        if (!slot.originalBytes.empty() &&
            (slot.originalBytes != slot.imageBytes || slot.originalBytes.size() != slot.imageBytes.size())) {
            image.set("original", util::Base64Encode(slot.originalBytes));
        }
        if (!slot.sourcePath.empty()) image.set("source", util::WideToUtf8(slot.sourcePath));
        images.push(std::move(image));
    }
    root.set("images", std::move(images));
    root.set("sound", BytesValue(config.soundBytes, config.soundFileName));

    Value completion = Value::object();
    completion.set("openDirectory", config.openDirAfter);
    completion.set("soundReminder", config.soundReminder);
    completion.set("popupReminder", config.popupReminder);
    completion.set("autoExit", config.autoExit);
    root.set("completion", std::move(completion));
    root.set("duplicateMode", config.duplicateMode);
    root.set("encrypted", config.encrypted);
    root.set("encryptHeaders", config.encryptHeaders);
    root.set("runProgram", util::WideToUtf8(config.runProgram));

    Value triggers = Value::array();
    for (const auto& trigger : config.triggers) {
        Value t = Value::object();
        t.set("stage", util::WideToUtf8(trigger.stage));
        t.set("command", util::WideToUtf8(trigger.command));
        triggers.push(std::move(t));
    }
    root.set("triggers", std::move(triggers));

    Value shortcuts = Value::array();
    for (const auto& shortcut : config.shortcuts) {
        Value s = Value::object();
        s.set("name", util::WideToUtf8(shortcut.name));
        s.set("target", util::WideToUtf8(shortcut.target));
        shortcuts.push(std::move(s));
    }
    root.set("shortcuts", std::move(shortcuts));

    Value volumes = Value::array();
    for (const auto& name : config.volumes) volumes.push(Value(util::WideToUtf8(name)));
    root.set("volumes", std::move(volumes));
    root.set("payloadSize", static_cast<unsigned long long>(config.totalPayloadSize));
    root.set("payloadCrc", static_cast<unsigned long long>(config.payloadCrc));

    return root.dump(2);
}

static void ReadBytesValue(const Value* v, std::wstring& name, std::vector<uint8_t>& bytes) {
    name.clear();
    bytes.clear();
    if (!v || !v->isObject()) return;
    name = util::Utf8ToWide(v->getString("name"));
    bytes = util::Base64Decode(v->getString("data"));
}

bool ParseSfxConfig(const std::string& text, SfxConfig& config, std::wstring* error) {
    Value root;
    std::string parseError;
    if (!Value::parse(text, root, &parseError) || !root.isObject()) {
        if (error) *error = L"内嵌配置不是有效的 JSON：" + util::Utf8ToWide(parseError);
        return false;
    }
    if (root.getInt("schema") != 1) {
        if (error) *error = L"不支持的配置版本";
        return false;
    }
    SfxConfig out;
    out.SetDefaults();
    out.oneWindow = root.getBool("oneWindow", out.oneWindow);
    if (const Value* steps = root.find("steps"); steps && steps->isArray()) {
        size_t count = steps->items().size();
        for (size_t i = 0; i < 3 && i < count; ++i) {
            const Value& s = steps->items()[i];
            if (!s.isObject()) continue;
            out.steps[i].title = util::Utf8ToWide(s.getString("title"));
            out.steps[i].body = util::Utf8ToWide(s.getString("body"));
        }
    }
    out.allowPathSelect = root.getBool("allowPathSelect", out.allowPathSelect);
    out.showProgress = root.getBool("showProgress", out.showProgress);
    out.showLog = root.getBool("showLog", out.showLog);
    ReadBytesValue(root.find("image"), out.imageFileName, out.imageBytes);
    if (!out.imageBytes.empty()) {
        auto& top = out.images[0];
        top.enabled = true;
        top.fileName = out.imageFileName;
        top.imageBytes = out.imageBytes;
        top.originalBytes = out.imageBytes;
        // One canonical in-memory representation: the directional list.  New
        // packages do not emit the old single-image fields.
        out.imageBytes.clear();
        out.imageFileName.clear();
    }
    out.optimizeImages = root.getBool("optimizeImages", false);
    out.imageCompressLevel = std::max(0, std::min(2, root.getInt("imageCompressLevel", 1)));
    if (const Value* images = root.find("images"); images && images->isArray()) {
        for (size_t i = 0; i < 4; ++i) out.images[i] = SfxImageSlot{};
        const auto& items = images->items();
        for (size_t i = 0; i < 4 && i < items.size(); ++i) {
            const Value& image = items[i];
            if (!image.isObject()) continue;
            auto& slot = out.images[i];
            slot.enabled = image.getBool("enabled", false);
            slot.fileName = util::Utf8ToWide(image.getString("name"));
            slot.sourcePath = util::Utf8ToWide(image.getString("source"));
            slot.imageBytes = util::Base64Decode(image.getString("data"));
            const std::string original = image.getString("original");
            slot.originalBytes = original.empty() ? slot.imageBytes : util::Base64Decode(original);
        }
    }
    ReadBytesValue(root.find("sound"), out.soundFileName, out.soundBytes);

    if (const Value* completion = root.find("completion"); completion && completion->isObject()) {
        out.openDirAfter = completion->getBool("openDirectory", out.openDirAfter);
        out.soundReminder = completion->getBool("soundReminder", out.soundReminder);
        out.popupReminder = completion->getBool("popupReminder", out.popupReminder);
        out.autoExit = completion->getBool("autoExit", out.autoExit);
    }
    out.duplicateMode = root.getInt("duplicateMode", 0);
    if (out.duplicateMode < 0 || out.duplicateMode > 2) out.duplicateMode = 0;
    out.encrypted = root.getBool("encrypted", false);
    out.encryptHeaders = root.getBool("encryptHeaders", false);
    out.runProgram = util::Utf8ToWide(root.getString("runProgram"));

    if (const Value* triggers = root.find("triggers"); triggers && triggers->isArray()) {
        for (const auto& t : triggers->items()) {
            if (!t.isObject()) continue;
            SfxTrigger trigger;
            trigger.stage = util::Utf8ToWide(t.getString("stage", "after"));
            if (trigger.stage != L"before" && trigger.stage != L"after") trigger.stage = L"after";
            trigger.command = util::Utf8ToWide(t.getString("command"));
            if (!trigger.command.empty()) out.triggers.push_back(std::move(trigger));
        }
    }
    if (const Value* shortcuts = root.find("shortcuts"); shortcuts && shortcuts->isArray()) {
        for (const auto& s : shortcuts->items()) {
            if (!s.isObject()) continue;
            SfxShortcut shortcut;
            shortcut.name = util::Utf8ToWide(s.getString("name"));
            shortcut.target = util::Utf8ToWide(s.getString("target"));
            if (!shortcut.name.empty() && !shortcut.target.empty()) out.shortcuts.push_back(std::move(shortcut));
        }
    }
    if (const Value* volumes = root.find("volumes"); volumes && volumes->isArray()) {
        for (const auto& v : volumes->items()) {
            if (v.isString()) out.volumes.push_back(util::Utf8ToWide(v.asString()));
        }
    }
    out.totalPayloadSize = static_cast<uint64_t>(root.getInt64("payloadSize", 0));
    out.payloadCrc = static_cast<uint32_t>(root.getInt64("payloadCrc", 0));
    config = std::move(out);
    return true;
}

bool ReadFooterFromFile(const std::wstring& path, SfxFooter& footer, std::wstring* error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error) *error = L"无法打开自解压文件：" + util::LastErrorText();
        return false;
    }
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) != 0 && size.QuadPart >= static_cast<LONGLONG>(sizeof(SfxFooter));
    if (ok) {
        LARGE_INTEGER pos{};
        pos.QuadPart = size.QuadPart - static_cast<LONGLONG>(sizeof(SfxFooter));
        ok = SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) != 0;
        DWORD read = 0;
        ok = ok && ReadFile(h, &footer, sizeof(footer), &read, nullptr) && read == sizeof(footer);
    }
    CloseHandle(h);
    if (!ok) {
        if (error) *error = L"自解压文件不完整，缺少配置信息";
        return false;
    }
    if (std::memcmp(footer.magic, kFooterMagic, 8) != 0) {
        if (error) *error = L"该文件不是由 Packed 生成的自解压程序";
        return false;
    }
    if (footer.version != kFormatVersion) {
        if (error) *error = L"不支持的自解压格式版本";
        return false;
    }
    return true;
}

bool WriteFooterBytes(std::vector<uint8_t>& target, const SfxFooter& footer) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&footer);
    target.insert(target.end(), bytes, bytes + sizeof(footer));
    return true;
}

} // namespace packed
