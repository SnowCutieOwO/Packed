#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace packed {

// Replaces the icon group of a PE file on disk using the Win32 resource update
// API. `icoBytes` must be a complete .ico file. The target must not be running.
bool ApplyIconToExecutable(const std::wstring& exePath, const std::vector<uint8_t>& icoBytes, std::wstring& error);

// Wraps a PNG (<= 256x256) into a single-entry ICO container. Windows Vista and
// later support PNG-compressed icon entries.
bool WrapPngAsIco(const std::vector<uint8_t>& pngBytes, std::vector<uint8_t>& icoBytes, std::wstring& error);

// Sanity-check an ICO container; returns false with a readable error otherwise.
bool ValidateIco(const std::vector<uint8_t>& icoBytes, std::wstring& error);

} // namespace packed
