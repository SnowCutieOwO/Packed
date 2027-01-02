#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace packed {

// Validates and re-encodes an image without copying EXIF/XMP/ICC metadata.
// JPEG inputs stay JPEG; all other supported inputs become PNG so alpha and
// palette transparency survive.  level: 0 small, 1 balanced, 2 strong.
bool OptimizeImageBytes(const std::vector<uint8_t>& input, const std::wstring& fileName,
                        int level, std::vector<uint8_t>& output,
                        int& width, int& height, std::wstring& error);
bool ValidateImageBytes(const std::vector<uint8_t>& input);
bool ImageDimensions(const std::vector<uint8_t>& input, int& width, int& height);

// Draws a decoded image with aspect-fit (contain) into a control's HDC.  If
// bytes are empty or decoding fails, paints a neutral hatched placeholder
// with a short caption instead.  Used by both the builder preview and SFX.
void DrawImagePanel(HDC dc, const RECT& rect, const std::vector<uint8_t>& bytes,
                    const std::wstring& caption, HFONT font);

} // namespace packed
