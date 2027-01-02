#include "image.h"

#include <windows.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace packed {
namespace {

struct StreamCloser {
    IStream* stream = nullptr;
    ~StreamCloser() { if (stream) stream->Release(); }
};

bool EncoderClsid(const wchar_t* mime, CLSID& clsid) {
    UINT count = 0, bytes = 0;
    if (Gdiplus::GetImageEncodersSize(&count, &bytes) != Gdiplus::Ok || !bytes) return false;
    std::vector<uint8_t> storage(bytes);
    auto* info = reinterpret_cast<Gdiplus::ImageCodecInfo*>(storage.data());
    if (Gdiplus::GetImageEncoders(count, bytes, info) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < count; ++i) {
        if (info[i].MimeType && _wcsicmp(info[i].MimeType, mime) == 0) {
            clsid = info[i].Clsid;
            return true;
        }
    }
    return false;
}

bool Decode(const std::vector<uint8_t>& input, std::unique_ptr<Gdiplus::Bitmap>& bitmap) {
    if (input.empty()) return false;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, input.size());
    if (!memory) return false;
    void* target = GlobalLock(memory);
    if (!target) { GlobalFree(memory); return false; }
    std::memcpy(target, input.data(), input.size());
    GlobalUnlock(memory);
    StreamCloser scoped;
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &scoped.stream)) || !scoped.stream) {
        GlobalFree(memory);
        return false;
    }
    bitmap.reset(Gdiplus::Bitmap::FromStream(scoped.stream, FALSE));
    return bitmap && bitmap->GetLastStatus() == Gdiplus::Ok && bitmap->GetWidth() > 0 && bitmap->GetHeight() > 0;
}

bool Encode(Gdiplus::Bitmap& bitmap, const CLSID& clsid, const Gdiplus::EncoderParameters* params,
            std::vector<uint8_t>& output) {
    StreamCloser stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream.stream)) || !stream.stream) return false;
    if (bitmap.Save(stream.stream, &clsid, params) != Gdiplus::Ok) return false;
    HGLOBAL memory = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.stream, &memory)) || !memory) return false;
    const SIZE_T size = GlobalSize(memory);
    if (!size) return false;
    const void* data = GlobalLock(memory);
    if (!data) return false;
    output.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    GlobalUnlock(memory);
    return true;
}

bool EndsWith(const std::wstring& s, const wchar_t* suffix) {
    const size_t n = wcslen(suffix);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, suffix) == 0;
}

} // namespace

bool ValidateImageBytes(const std::vector<uint8_t>& input) {
    std::unique_ptr<Gdiplus::Bitmap> bitmap;
    return Decode(input, bitmap);
}

bool ImageDimensions(const std::vector<uint8_t>& input, int& width, int& height) {
    width = height = 0;
    std::unique_ptr<Gdiplus::Bitmap> bitmap;
    if (!Decode(input, bitmap)) return false;
    width = static_cast<int>(bitmap->GetWidth());
    height = static_cast<int>(bitmap->GetHeight());
    return width > 0 && height > 0;
}

bool OptimizeImageBytes(const std::vector<uint8_t>& input, const std::wstring& fileName,
                        int level, std::vector<uint8_t>& output,
                        int& width, int& height, std::wstring& error) {
    output.clear();
    width = height = 0;
    error.clear();
    std::unique_ptr<Gdiplus::Bitmap> source;
    if (!Decode(input, source)) {
        error = L"无法识别图片。";
        return false;
    }
    level = std::max(0, std::min(2, level));
    static const int kMaxSide[3] = {2560, 1920, 1440};
    static const int kQuality[3] = {90, 82, 72};
    const int sourceW = static_cast<int>(source->GetWidth());
    const int sourceH = static_cast<int>(source->GetHeight());
    const double ratio = std::min(1.0, static_cast<double>(kMaxSide[level]) / std::max(sourceW, sourceH));
    width = std::max(1, static_cast<int>(std::lround(sourceW * ratio)));
    height = std::max(1, static_cast<int>(std::lround(sourceH * ratio)));

    const bool jpeg = EndsWith(fileName, L".jpg") || EndsWith(fileName, L".jpeg");
    const CLSID clsid = [&]() {
        CLSID id{};
        EncoderClsid(jpeg ? L"image/jpeg" : L"image/png", id);
        return id;
    }();
    std::unique_ptr<Gdiplus::Bitmap> canvas(new Gdiplus::Bitmap(
        width, height, jpeg ? PixelFormat24bppRGB : PixelFormat32bppARGB));
    if (!canvas || canvas->GetLastStatus() != Gdiplus::Ok) {
        error = L"无法创建优化后的图片。";
        return false;
    }
    {
        Gdiplus::Graphics graphics(canvas.get());
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        if (jpeg) {
            Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
            graphics.FillRectangle(&white, 0, 0, width, height);
        } else {
            graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
        }
        graphics.DrawImage(source.get(), 0, 0, width, height);
    }
    if (jpeg) {
        ULONG quality = static_cast<ULONG>(kQuality[level]);
        Gdiplus::EncoderParameters params{};
        params.Count = 1;
        params.Parameter[0].Guid = Gdiplus::EncoderQuality;
        params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        params.Parameter[0].NumberOfValues = 1;
        params.Parameter[0].Value = &quality;
        if (!Encode(*canvas, clsid, &params, output)) {
            error = L"JPEG 重新编码失败。";
            return false;
        }
    } else if (!Encode(*canvas, clsid, nullptr, output)) {
        error = L"PNG 重新编码失败。";
        return false;
    }
    return !output.empty();
}

void DrawImagePanel(HDC dc, const RECT& rect, const std::vector<uint8_t>& bytes,
                    const std::wstring& caption, HFONT font) {
    if (!dc || rect.right <= rect.left || rect.bottom <= rect.top) return;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    SaveDC(dc);
    IntersectClipRect(dc, rect.left, rect.top, rect.right, rect.bottom);

    std::unique_ptr<Gdiplus::Bitmap> bitmap;
    const bool decoded = Decode(bytes, bitmap);
    if (decoded) {
        HBRUSH white = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        FillRect(dc, &rect, white);
        const double scale = std::min(static_cast<double>(width) / bitmap->GetWidth(),
                                      static_cast<double>(height) / bitmap->GetHeight());
        const int drawW = std::max(1, static_cast<int>(std::lround(bitmap->GetWidth() * scale)));
        const int drawH = std::max(1, static_cast<int>(std::lround(bitmap->GetHeight() * scale)));
        const int drawX = rect.left + (width - drawW) / 2;
        const int drawY = rect.top + (height - drawH) / 2;
        Gdiplus::Graphics graphics(dc);
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.DrawImage(bitmap.get(), drawX, drawY, drawW, drawH);
    } else {
        // Neutral, theme-independent placeholder matching the builder's
        // thumbnail cards.  Hatch lines are clipped to this panel only.
        HBRUSH background = CreateSolidBrush(RGB(247, 247, 249));
        if (background) {
            FillRect(dc, &rect, background);
            DeleteObject(background);
        }
        HPEN hatch = CreatePen(PS_SOLID, 1, RGB(229, 232, 237));
        if (hatch) {
            HGDIOBJ oldPen = SelectObject(dc, hatch);
            for (int offset = -height; offset < width; offset += 9) {
                MoveToEx(dc, rect.left + offset, rect.bottom - 1, nullptr);
                LineTo(dc, rect.left + offset + height, rect.top);
            }
            SelectObject(dc, oldPen);
            DeleteObject(hatch);
        }
        const int iconW = std::min(width - 8, std::max(20, width / 3));
        const int iconH = std::max(14, iconW * 2 / 3);
        const int iconX = rect.left + (width - iconW) / 2;
        const int iconY = rect.top + std::max(4, (height - iconH - 18) / 2);
        HPEN iconPen = CreatePen(PS_SOLID, 2, RGB(111, 139, 164));
        HGDIOBJ oldPen = SelectObject(dc, iconPen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, iconX, iconY, iconX + iconW, iconY + iconH);
        MoveToEx(dc, iconX + 2, iconY + iconH - 3, nullptr);
        LineTo(dc, iconX + iconW * 3 / 10, iconY + iconH * 5 / 10);
        LineTo(dc, iconX + iconW * 1 / 2, iconY + iconH * 7 / 10);
        LineTo(dc, iconX + iconW * 7 / 10, iconY + iconH * 2 / 10);
        LineTo(dc, iconX + iconW - 2, iconY + iconH - 3);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(iconPen);
        if (!caption.empty()) {
            HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
            RECT measured{0, 0, 0, 0};
            DrawTextW(dc, caption.c_str(), -1, &measured,
                      DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            const int textW = measured.right - measured.left;
            const int textH = measured.bottom - measured.top;
            const int padX = std::max(5, width / 24);
            const int padY = std::max(2, height / 48);
            const int boxW = std::min(width - 4, textW + padX * 2);
            const int boxH = std::min(height - 4, textH + padY * 2);
            RECT plate{rect.left + (width - boxW) / 2, rect.bottom - 5 - boxH,
                       rect.left + (width + boxW) / 2, rect.bottom - 5};
            HBRUSH plateBrush = CreateSolidBrush(RGB(231, 236, 244));
            if (plateBrush) {
                FillRect(dc, &plate, plateBrush);
                DeleteObject(plateBrush);
            }
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(83, 98, 116));
            RECT textRect = plate;
            DrawTextW(dc, caption.c_str(), -1, &textRect,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (oldFont) SelectObject(dc, oldFont);
        }
    }

    HPEN border = CreatePen(PS_SOLID, 1, RGB(177, 184, 194));
    if (border) {
        HGDIOBJ oldPen = SelectObject(dc, border);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, rect.left, rect.top, rect.right, rect.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(border);
    }
    RestoreDC(dc, -1);
}

} // namespace packed
