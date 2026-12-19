#include "model_maker/renderer.hpp"
#include "model_maker/color_contrast.hpp"
#include "model_maker/component_glyph.hpp"
#include "model_maker/opengl_render_backend.hpp"
#include "model_maker/reference_layer.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cwchar>
#include <map>
#include <string>
#include <tuple>

namespace mm {
namespace {
// GL secim vurgusu (0xRRGGBB) — GDI secim kalemiyle ayni yesil.
constexpr std::uint32_t kGpuSelectionHighlight = 0x5AFF91u;
// Track/guide renkleri tuval fonuna gore ZIT (color_contrast.hpp).
COLORREF rgbToColorRef(std::uint32_t rgb) noexcept {
    return RGB((rgb >> 16) & 0xFFu, (rgb >> 8) & 0xFFu, rgb & 0xFFu);
}
COLORREF trackGuideColor() noexcept { return rgbToColorRef(trackGuideRgb()); }
COLORREF guideAxisColor(OrthoAxis axis) noexcept {
    switch (axis) {
    case OrthoAxis::X: return rgbToColorRef(kGuideAxisXRgb);
    case OrthoAxis::Y: return rgbToColorRef(kGuideAxisYRgb);
    case OrthoAxis::Z: return rgbToColorRef(kGuideAxisZRgb);
    default: return trackGuideColor();
    }
}
void line(HDC dc, int x1, int y1, int x2, int y2) {
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
}

// Snap isaretcisi cizimi: TEK kaynak. Motion overlay ve normal drafting yolu ayni
// fonksiyonu cagirir; boyut `scale` carpaniyla olceklenir (taban yaricap 7 px).
// `scale` Application'in SnapSettings'inden (DPI olcekli) gelir — UI-6a'da
// derleme-zamani sabit (kSnapMarkerScale=2) kaldirildi, ayarlardan degistirilebilir.
void drawSnapMarkerShape(HDC dc, const POINT& p, SnapMarkerSymbol symbol, int scale) {
    const auto sm = [scale](int v) { return v * scale; };
    switch (symbol) {
    case SnapMarkerSymbol::Triangle: {
        POINT triangle[4]{{p.x, p.y - sm(7)}, {p.x - sm(7), p.y + sm(6)},
                          {p.x + sm(7), p.y + sm(6)}, {p.x, p.y - sm(7)}};
        Polyline(dc, triangle, 4);
        break;
    }
    case SnapMarkerSymbol::Circle:
        Ellipse(dc, p.x - sm(7), p.y - sm(7), p.x + sm(8), p.y + sm(8));
        break;
    case SnapMarkerSymbol::CircleCross:
        Ellipse(dc, p.x - sm(7), p.y - sm(7), p.x + sm(8), p.y + sm(8));
        line(dc, p.x - sm(4), p.y, p.x + sm(5), p.y);
        line(dc, p.x, p.y - sm(4), p.x, p.y + sm(5));
        break;
    case SnapMarkerSymbol::CrossedCircle:
        Ellipse(dc, p.x - sm(7), p.y - sm(7), p.x + sm(8), p.y + sm(8));
        line(dc, p.x - sm(6), p.y - sm(6), p.x + sm(7), p.y + sm(7));
        line(dc, p.x - sm(6), p.y + sm(6), p.x + sm(7), p.y - sm(7));
        break;
    case SnapMarkerSymbol::Diamond: {
        POINT diamond[5]{{p.x, p.y - sm(7)}, {p.x + sm(7), p.y}, {p.x, p.y + sm(7)},
                         {p.x - sm(7), p.y}, {p.x, p.y - sm(7)}};
        Polyline(dc, diamond, 5);
        break;
    }
    case SnapMarkerSymbol::Cross:
        line(dc, p.x - sm(6), p.y - sm(6), p.x + sm(7), p.y + sm(7));
        line(dc, p.x - sm(6), p.y + sm(6), p.x + sm(7), p.y - sm(7));
        break;
    case SnapMarkerSymbol::BoxedCross:
        Rectangle(dc, p.x - sm(7), p.y - sm(7), p.x + sm(8), p.y + sm(8));
        line(dc, p.x - sm(5), p.y - sm(5), p.x + sm(6), p.y + sm(6));
        line(dc, p.x - sm(5), p.y + sm(5), p.x + sm(6), p.y - sm(6));
        break;
    case SnapMarkerSymbol::ExtensionLine:
        line(dc, p.x - sm(9), p.y, p.x - sm(5), p.y);
        line(dc, p.x - sm(2), p.y, p.x + sm(3), p.y);
        line(dc, p.x + sm(6), p.y, p.x + sm(10), p.y);
        break;
    case SnapMarkerSymbol::LinkedSquares:
        Rectangle(dc, p.x - sm(7), p.y - sm(7), p.x + sm(2), p.y + sm(2));
        Rectangle(dc, p.x - sm(1), p.y - sm(1), p.x + sm(8), p.y + sm(8));
        break;
    case SnapMarkerSymbol::RightAngle:
        line(dc, p.x - sm(7), p.y + sm(7), p.x - sm(7), p.y - sm(5));
        line(dc, p.x - sm(7), p.y - sm(5), p.x + sm(6), p.y - sm(5));
        line(dc, p.x - sm(2), p.y - sm(5), p.x - sm(2), p.y + sm(1));
        line(dc, p.x - sm(2), p.y + sm(1), p.x + sm(4), p.y + sm(1));
        break;
    case SnapMarkerSymbol::TangentCircle:
        Ellipse(dc, p.x - sm(6), p.y - sm(6), p.x + sm(7), p.y + sm(7));
        line(dc, p.x - sm(8), p.y - sm(7), p.x + sm(9), p.y - sm(7));
        break;
    case SnapMarkerSymbol::Hourglass: {
        POINT hourglass[5]{{p.x - sm(7), p.y - sm(6)}, {p.x + sm(7), p.y - sm(6)},
                           {p.x - sm(7), p.y + sm(6)}, {p.x + sm(7), p.y + sm(6)},
                           {p.x - sm(7), p.y - sm(6)}};
        Polyline(dc, hourglass, 5);
        break;
    }
    case SnapMarkerSymbol::ParallelLines:
        line(dc, p.x - sm(8), p.y + sm(5), p.x, p.y - sm(5));
        line(dc, p.x, p.y + sm(5), p.x + sm(8), p.y - sm(5));
        break;
    case SnapMarkerSymbol::GridCross:
        line(dc, p.x - sm(7), p.y, p.x + sm(8), p.y);
        line(dc, p.x, p.y - sm(7), p.x, p.y + sm(8));
        Rectangle(dc, p.x - sm(3), p.y - sm(3), p.x + sm(4), p.y + sm(4));
        break;
    case SnapMarkerSymbol::Square:
        Rectangle(dc, p.x - sm(6), p.y - sm(6), p.x + sm(7), p.y + sm(7));
        break;
    case SnapMarkerSymbol::None:
        break;
    }
}

// H-6: soluk (silan) marker rengi — snap'in kendi rengi beyaza %55 yaklasir.
// COLORREF duzeni 0x00BBGGRR oldugu icin kanal kanal islenir.
unsigned long snapMarkerFadedRgb(unsigned long rgb) noexcept {
    const unsigned long r = rgb & 0xFF;
    const unsigned long g = (rgb >> 8) & 0xFF;
    const unsigned long b = (rgb >> 16) & 0xFF;
    const auto towardWhite = [](unsigned long c) {
        return c + static_cast<unsigned long>((255 - c) * 55 / 100);
    };
    return towardWhite(r) | (towardWhite(g) << 8) | (towardWhite(b) << 16);
}


// Profil uc tutamagi isareti: ic dolu daire; aktifse dis beyaz halka (vurgu).
void drawGripMarker(HDC dc, int x, int y, COLORREF color, bool active) {
    const int r = active ? 6 : 4;
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, active ? RGB(255, 255, 255) : color);
    const HGDIOBJ oldBrush = SelectObject(dc, brush);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    Ellipse(dc, x - r, y - r, x + r + 1, y + r + 1);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
    if (active) {
        HPEN ring = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        const HGDIOBJ oldRing = SelectObject(dc, ring);
        const HGDIOBJ oldRB = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, x - r - 3, y - r - 3, x + r + 4, y + r + 4);
        SelectObject(dc, oldRB);
        SelectObject(dc, oldRing);
        DeleteObject(ring);
    }
}

COLORREF nativeColor(std::uint32_t rgb) noexcept {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

COLORREF shadedFaceColor(std::uint32_t rgb) noexcept {
    // GDI yuzleri: GL ile ayni aydinlik ton (tek yonlu esdegeri ~0.81).
    // Eski 0.42 beyaz yuzleri 107 gri yapiyordu — koyu bloklar "gizli
    // cizgi" saniliyordu.
    constexpr double factor = 0.81;
    return RGB(static_cast<int>(((rgb >> 16) & 0xFF) * factor),
               static_cast<int>(((rgb >> 8) & 0xFF) * factor),
               static_cast<int>((rgb & 0xFF) * factor));
}

int lineWeightPixels(int hundredthsMillimeter) noexcept {
    if (hundredthsMillimeter <= 0) return 0;
    if (hundredthsMillimeter <= 25) return 2;
    if (hundredthsMillimeter <= 50) return 3;
    if (hundredthsMillimeter <= 100) return 5;
    if (hundredthsMillimeter <= 200) return 7;
    return 9;
}

HPEN createEntityPen(const EntityProperties& properties) {
    const COLORREF color = nativeColor(properties.effectiveColor);
    const int width = lineWeightPixels(properties.effectiveLineWeight);
    std::string type = properties.effectiveLineType;
    std::transform(type.begin(), type.end(), type.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    if (type == "CONTINUOUS" || type == "BYLAYER" || type == "BYBLOCK")
        return CreatePen(PS_SOLID, width, color);
    const double scale = std::clamp(properties.lineTypeScale, 0.1, 100.0);
    std::vector<DWORD> pattern;
    const auto scaled = [&](double value) {
        return static_cast<DWORD>(std::max(1.0, std::round(value * scale)));
    };
    if (type.find("CENTER") != std::string::npos) pattern = {scaled(12), scaled(4), scaled(2), scaled(4)};
    else if (type.find("DOT") != std::string::npos) pattern = {scaled(1), scaled(3)};
    else pattern = {scaled(8), scaled(4)};
    LOGBRUSH brush{BS_SOLID, color, 0};
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_USERSTYLE | PS_ENDCAP_FLAT | PS_JOIN_ROUND,
                            width, &brush, static_cast<DWORD>(pattern.size()), pattern.data());
    return pen ? pen : CreatePen(PS_SOLID, width, color);
}
}

RECT Renderer::canvasRect(const RECT& client) noexcept {
    return client;
}

Renderer::~Renderer() {
    if (backBufferDc_) {
        if (backBufferBitmap_) {
            SelectObject(backBufferDc_, backBufferDefaultBitmap_);
            DeleteObject(backBufferBitmap_);
        }
        DeleteDC(backBufferDc_);
    }
    if (motionBaseDc_) {
        if (motionBaseBitmap_) {
            SelectObject(motionBaseDc_, motionBaseDefaultBitmap_);
            DeleteObject(motionBaseBitmap_);
        }
        DeleteDC(motionBaseDc_);
    }
    if (rasterZoomScratchDc_) {
        if (rasterZoomScratchBitmap_) {
            SelectObject(rasterZoomScratchDc_, rasterZoomScratchDefaultBitmap_);
            DeleteObject(rasterZoomScratchBitmap_);
        }
        DeleteDC(rasterZoomScratchDc_);
    }
    // I5: onbelleklenmis GDI kalemleri + font burada silinir (kare icinde
    // silinmezler — Renderer omru boyunca yeniden kullanilirlar).
    for (const auto& [key, pen] : cachedEntityPens_) {
        (void)key;
        DeleteObject(pen);
    }
    cachedEntityPens_.clear();
    if (cachedFont_) { DeleteObject(cachedFont_); cachedFont_ = nullptr; }
}

void Renderer::ensureMotionBase(HDC target, int width, int height) const {
    if (motionBaseDc_ && motionBaseWidth_ == width && motionBaseHeight_ == height) return;
    if (motionBaseDc_) {
        if (motionBaseBitmap_) {
            SelectObject(motionBaseDc_, motionBaseDefaultBitmap_);
            DeleteObject(motionBaseBitmap_);
        }
        DeleteDC(motionBaseDc_);
    }
    motionBaseDc_ = CreateCompatibleDC(target);
    motionBaseBitmap_ = CreateCompatibleBitmap(target, width, height);
    motionBaseDefaultBitmap_ = SelectObject(motionBaseDc_, motionBaseBitmap_);
    motionBaseWidth_ = width;
    motionBaseHeight_ = height;
    motionBaseValid_ = false;
}

HDC Renderer::ensureBackBuffer(HDC target, int width, int height) const {
    if (!backBufferDc_) {
        backBufferDc_ = CreateCompatibleDC(target);
        if (!backBufferDc_) return nullptr;
        backBufferDefaultBitmap_ = GetCurrentObject(backBufferDc_, OBJ_BITMAP);
    }
    if (backBufferBitmap_ && width == backBufferWidth_ && height == backBufferHeight_)
        return backBufferDc_;

    HBITMAP replacement = CreateCompatibleBitmap(target, width, height);
    if (!replacement) return nullptr;
    SelectObject(backBufferDc_, replacement);
    if (backBufferBitmap_) DeleteObject(backBufferBitmap_);
    backBufferBitmap_ = replacement;
    backBufferWidth_ = width;
    backBufferHeight_ = height;
    return backBufferDc_;
}

HDC Renderer::ensureRasterZoomScratch(HDC target, int width, int height) const {
    if (rasterZoomScratchDc_ && rasterZoomScratchWidth_ == width && rasterZoomScratchHeight_ == height)
        return rasterZoomScratchDc_;
    if (rasterZoomScratchDc_) {
        if (rasterZoomScratchBitmap_) {
            SelectObject(rasterZoomScratchDc_, rasterZoomScratchDefaultBitmap_);
            DeleteObject(rasterZoomScratchBitmap_);
        }
        DeleteDC(rasterZoomScratchDc_);
        rasterZoomScratchDc_ = nullptr;
        rasterZoomScratchBitmap_ = nullptr;
        rasterZoomScratchDefaultBitmap_ = nullptr;
    }
    rasterZoomScratchDc_ = CreateCompatibleDC(target);
    if (!rasterZoomScratchDc_) return nullptr;
    rasterZoomScratchBitmap_ = CreateCompatibleBitmap(target, width, height);
    if (!rasterZoomScratchBitmap_) {
        DeleteDC(rasterZoomScratchDc_);
        rasterZoomScratchDc_ = nullptr;
        return nullptr;
    }
    rasterZoomScratchDefaultBitmap_ = SelectObject(rasterZoomScratchDc_, rasterZoomScratchBitmap_);
    rasterZoomScratchWidth_ = width;
    rasterZoomScratchHeight_ = height;
    return rasterZoomScratchDc_;
}

bool Renderer::presentRasterZoom(HDC target, int width, int height, Vec2 offset, double factor) const {
    if (!backBufferBitmap_ || backBufferWidth_ != width || backBufferHeight_ != height || factor <= 0.0)
        return false;
    // YIRTILMA onlemi: esneme dogrudan pencere DC'sine yazilmiyor (eski yol 4
    // FillRect + StretchBlt'i dogrudan hedefe yapiyor, ara kareler gorunup
    // yirtilma uretiyordu). Simdi full-size scratch DC'de toplanip TEK BitBlt
    // ile sunuluyor — normal akisin atomik sunumuyla ayni.
    // COZUNURLUK onlemi: COLORONCOLOR (en yakin komsu) buyuk zoom carpanlarinda
    // piksel bloklari uretiyordu; HALFTONE yumusak interpolasyon yapar (zoom
    // onizlemesinde CAD uygulamalarinin standart davranisi). SetBrushOrgEx
    // HALFTONE icin sart (kenarlarda siyah cerceve olusmasin).
    HDC scratch = ensureRasterZoomScratch(target, width, height);
    if (!scratch) return false;
    const int destinationX = static_cast<int>(std::lround(offset.x));
    const int destinationY = static_cast<int>(std::lround(offset.y));
    const int destinationWidth = std::max(1, static_cast<int>(std::lround(width * factor)));
    const int destinationHeight = std::max(1, static_cast<int>(std::lround(height * factor)));
    HBRUSH background = CreateSolidBrush(canvasBackgroundColor());
    RECT full{0, 0, width, height};
    FillRect(scratch, &full, background);
    DeleteObject(background);
    SetStretchBltMode(scratch, HALFTONE);
    SetBrushOrgEx(scratch, 0, 0, nullptr);
    StretchBlt(scratch, destinationX, destinationY, destinationWidth, destinationHeight,
               backBufferDc_, 0, 0, width, height, SRCCOPY);
    BitBlt(target, 0, 0, width, height, scratch, 0, 0, SRCCOPY);
    return true;
}

void Renderer::drawText(HDC dc, int x, int y, const wchar_t* text, COLORREF color) {
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, x, y, text, static_cast<int>(wcslen(text)));
}

void Renderer::draw(HDC target, const RECT& client, const Document& document, const Camera& camera,
                    EditMode mode, const DraftView& draft, IRenderBackend* backend) const {
    // Phase 1 GPU-retained rendering: detect OpenGL backend
    const bool useGpuLines = backend && backend->isHardwareAccelerated();
    auto* glBackend = useGpuLines ? static_cast<OpenGLRenderBackend*>(backend) : nullptr;
    const auto frameStart = std::chrono::steady_clock::now();
    const double frameIntervalSeconds = hasPreviousFrameTime_
        ? std::chrono::duration<double>(frameStart - previousFrameTime_).count() : 0.0;
    previousFrameTime_ = frameStart;
    hasPreviousFrameTime_ = true;
    FramePerformanceSample performance;
    performance.totalEntities = document.models().size();
    const auto finishPerformanceSample = [&](bool rasterPreview) {
        performance.rasterPreview = rasterPreview;
        performance.cpuFrameMilliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - frameStart).count();
        performanceTracker_.record(performance, frameIntervalSeconds);
    };
    const int width = std::max(1L, client.right - client.left);
    const int height = std::max(1L, client.bottom - client.top);
    if (draft.rasterZoomPreview &&
        presentRasterZoom(target, width, height, draft.rasterZoomOffset, draft.rasterZoomFactor)) {
        performance.drawCalls = 1;
        finishPerformanceSample(true);
        return;
    }
    HDC dc = draft.snapOnly ? target : ensureBackBuffer(target, width, height);
    if (!dc) return;

    {
    // Arka plan HER karede boyanir (snapOnly dahil). GRADIENT: ust acik
    // mavi -> alt beyaza kacan (kullanici talebi). GL kompoziti opak
    // oldugundan 3B'de GL clear rengi (ust ton) zemin olur; GDI
    // kenarlarinda ve 2B'de gradient gorunur.
    TRIVERTEX gradientVertices[2] = {
        {client.left, client.top, static_cast<COLOR16>(((kCanvasGradientTopRgb >> 16) & 0xFFu) << 8),
         static_cast<COLOR16>(((kCanvasGradientTopRgb >> 8) & 0xFFu) << 8),
         static_cast<COLOR16>((kCanvasGradientTopRgb & 0xFFu) << 8), 0xFF00},
        {client.right, client.bottom, static_cast<COLOR16>(((kCanvasGradientBottomRgb >> 16) & 0xFFu) << 8),
         static_cast<COLOR16>(((kCanvasGradientBottomRgb >> 8) & 0xFFu) << 8),
         static_cast<COLOR16>((kCanvasGradientBottomRgb & 0xFFu) << 8), 0xFF00},
    };
    GRADIENT_RECT gradientRect{0, 1};
    GradientFill(dc, gradientVertices, 2, &gradientRect, 1, GRADIENT_FILL_RECT_V);
    }
    // I5: font Renderer omru boyunca onbelleklenir — kare basina CreateFontW
    // + DeleteObject yapilmaz (cachedFont_).
    if (!cachedFont_) {
        cachedFont_ = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
    HFONT font = cachedFont_;
    HGDIOBJ oldFont = SelectObject(dc, font);
    const RECT canvas = canvasRect(client);
    const auto projectPoint = [&](const Vec3& point) {
        const auto projected = mode == EditMode::Draw2D
            ? camera.project2D(point, canvas.right - canvas.left, canvas.bottom - canvas.top)
            : camera.project(point, canvas.right - canvas.left, canvas.bottom - canvas.top);
        // SIMETRIK YUVARLAMA (once static_cast<LONG> = KESME idi). Kesme hatayi
        // hep ayni yone (sol-yukari) yigar: sabit referans katmani alt-piksel
        // hareket eden GL modeline karsi kayar/titrer. lround hatayi [-0.5,+0.5]
        // araligina indirir ve yanliligi kaldirir -> pan'da katmanlar modelle
        // ayni hizada kalir.
        return POINT{static_cast<LONG>(std::lround(projected.x + canvas.left)),
                     static_cast<LONG>(std::lround(projected.y + canvas.top))};
    };
    HGDIOBJ stockPen = GetCurrentObject(dc, OBJ_PEN);
    // YUVARLANMAMIS (double) projeksiyon. projectPoint POINT'e (tamsayi) oturtur;
    // tamsayiya oturmus degerleri bolerek EKRAN-OLCEKLI bir nicelik turetmek
    // (120/glyphPx, 0.30*span/ghostPx) zoom'da boyutu kare kare oynatir = flicker.
    // Olculdu (saf zoom, 240 kare): hayalet duzlem yarim-kenari tamsayi girdiyle
    // 180.00..182.49 px arasinda gidip geliyor ve 240 karenin 182'sinde YON
    // DEGISTIRIYOR; yuvarlanmamis projeksiyonla sapma 0.000 px. (Kesme -> lround
    // degisikligi bunu GIDERMEZ: lround ile de 183 yon degisimi olur.) Sabit
    // katmanin olcek turetmesi BUNDAN beslenmeli; POINT'e oturtulmus surum
    // yalnizca cizim icin.
    const auto projectPointPrecise = [&](const Vec3& point) {
        const auto projected = mode == EditMode::Draw2D
            ? camera.project2D(point, canvas.right - canvas.left, canvas.bottom - canvas.top)
            : camera.project(point, canvas.right - canvas.left, canvas.bottom - canvas.top);
        return Vec2{projected.x + static_cast<double>(canvas.left),
                    projected.y + static_cast<double>(canvas.top)};
    };
    // IKI NOKTALI GORUNUM YON SECIMI oku: verilen dunya noktasindan, verilen
    // birim yonde (normal) sabit EKRAN uzunluklu ok cizer (UCS glifi ile ayni
    // teknik — zoom'dan bagimsiz).
    const auto drawViewDirectionArrow = [&](const Vec3& at, const Vec3& normal, COLORREF color) {
        const Vec2 base = projectPointPrecise(at);
        const Vec2 tipW = projectPointPrecise({at.x + normal.x, at.y + normal.y, at.z + normal.z});
        const double dx = tipW.x - base.x, dy = tipW.y - base.y;
        const double len = std::hypot(dx, dy);
        if (len < 1e-9) return;
        const double scale = 46.0 / len; // sabit 46 px ok
        const POINT a{static_cast<LONG>(std::lround(base.x)),
                      static_cast<LONG>(std::lround(base.y))};
        const POINT b{static_cast<LONG>(std::lround(base.x + dx * scale)),
                      static_cast<LONG>(std::lround(base.y + dy * scale))};
        HPEN pen = CreatePen(PS_SOLID, 2, color);
        SelectObject(dc, pen);
        line(dc, a.x, a.y, b.x, b.y);
        const double ux = dx / len, uy = dy / len;
        const POINT h1{b.x - static_cast<LONG>(std::lround(ux * 8.0 - uy * 4.0)),
                       b.y - static_cast<LONG>(std::lround(uy * 8.0 + ux * 4.0))};
        const POINT h2{b.x - static_cast<LONG>(std::lround(ux * 8.0 + uy * 4.0)),
                       b.y - static_cast<LONG>(std::lround(uy * 8.0 - ux * 4.0))};
        line(dc, b.x, b.y, h1.x, h1.y);
        line(dc, b.x, b.y, h2.x, h2.y);
        SelectObject(dc, stockPen);
        DeleteObject(pen);
    };
    const auto drawGridAndAxes = [&](HDC targetDc) {
        // MILIMETRIK ADAPTIF GRID KALDIRILDI (kullanici istegi): eski AutoCAD
        // 1-2-5 adaptif grid cizilmez — sadece UCS ok glifi ve custom yapi
        // akslari kalir. Grid snap artik custom akslara gider (drafting).
        // (customUcsPlane/gridColor sadece milimetrik blokta kullanildigi
        //  icin kaldirildi; UCS ok renkleri sabit.)

        // UCS ok glifi: dunya duzleminde kisa (2m), ozel UCS seciliyken
        // grid adiminin ~4 kati — secilen duzlem net gorunsun (X/Y oklari
        // + Z). Grid zaten workPlane.fromPlane ile o duzlemde cizilir.
        const Vec2 glyphOriginPrecise = projectPointPrecise(draft.workPlane.origin);
        const Vec2 glyphUnitPrecise = projectPointPrecise(draft.workPlane.fromPlane({1.0, 0.0}));
        const double glyphPx = std::hypot(glyphUnitPrecise.x - glyphOriginPrecise.x,
                                          glyphUnitPrecise.y - glyphOriginPrecise.y);
        // EKRAN-OLCEKLI olmak ZORUNDA (bkz. reference_layer.hpp). ONCEKI kod
        // dunya biriminde bir ALT SINIR (60) tasiyordu: zoom arttikca glyphPx
        // buyur, 120/glyphPx 60'in altina duser, kelepce 60'a oturur ve cizilen
        // EKRAN uzunlugu 60*glyphPx olur — yani zoom ile DOGRUSAL buyur. Olcum
        // (48 detent = 231x, 1600x900 ISO): ok ekranda 120 px -> 758 px.
        const double glyphLen = referenceGlyphWorldLength(glyphPx, 120.0);
        const auto axisGlyph = workPlaneAxisGlyph(draft.workPlane, glyphLen);
        const POINT axisOrigin = projectPoint(axisGlyph.origin);
        const auto drawAxisArrow = [&](const POINT& originPx, const Vec3& worldEnd, COLORREF color,
                                       const wchar_t* label) {
            const POINT end = projectPoint(worldEnd);
            const double dx = static_cast<double>(end.x - originPx.x);
            const double dy = static_cast<double>(end.y - originPx.y);
            const double length = std::hypot(dx, dy);
            HPEN pen = CreatePen(PS_SOLID, 2, color);
            SelectObject(targetDc, pen);
            if (length >= 7.0) {
                line(targetDc, originPx.x, originPx.y, end.x, end.y);
                const double ux = dx / length;
                const double uy = dy / length;
                const POINT headA{static_cast<LONG>(std::lround(end.x - ux * 8.0 - uy * 4.0)),
                                  static_cast<LONG>(std::lround(end.y - uy * 8.0 + ux * 4.0))};
                const POINT headB{static_cast<LONG>(std::lround(end.x - ux * 8.0 + uy * 4.0)),
                                  static_cast<LONG>(std::lround(end.y - uy * 8.0 - ux * 4.0))};
                line(targetDc, end.x, end.y, headA.x, headA.y);
                line(targetDc, end.x, end.y, headB.x, headB.y);
                drawText(targetDc, end.x + static_cast<int>(std::lround(ux * 5.0)) - 4,
                         end.y + static_cast<int>(std::lround(uy * 5.0)) - 8, label, color);
            } else {
                HGDIOBJ oldBrush = SelectObject(targetDc, GetStockObject(NULL_BRUSH));
                Ellipse(targetDc, originPx.x - 5, originPx.y - 5,
                        originPx.x + 6, originPx.y + 6);
                SelectObject(targetDc, oldBrush);
                SetPixel(targetDc, originPx.x, originPx.y, color);
                drawText(targetDc, originPx.x + 7, originPx.y - 10, label, color);
            }
            SelectObject(targetDc, stockPen);
            DeleteObject(pen);
        };
        drawAxisArrow(axisOrigin, axisGlyph.x, RGB(235, 82, 96), L"X");
        drawAxisArrow(axisOrigin, axisGlyph.y, RGB(72, 211, 121), L"Y");
        drawAxisArrow(axisOrigin, axisGlyph.z, RGB(78, 148, 255), L"Z");

        HPEN basePointPen = CreatePen(PS_SOLID, 1, RGB(190, 194, 202));
        SelectObject(targetDc, basePointPen);
        HGDIOBJ oldBaseBrush = SelectObject(targetDc, GetStockObject(NULL_BRUSH));
        Ellipse(targetDc, axisOrigin.x - 3, axisOrigin.y - 3, axisOrigin.x + 4, axisOrigin.y + 4);
        SelectObject(targetDc, oldBaseBrush);
        SelectObject(targetDc, stockPen);
        DeleteObject(basePointPen);

        // TEKLA-TARZI YAPI GRIDI: grid bir 3B DUZLEMLER KOMPLEKSIDIR; bir
        // pencerede YALNIZCA gorunus duzlemini KESEN duzlemlerin kesisim
        // cizgileri cizilir (dokuman: "The grid is shown on the view plane
        // using dash-and-dot lines" / "...only shown in the view if any of the
        // grids' planes intersect with the view plane"). Gorunus duzlemine
        // PARALEL aile cizilmez → pencerenin duzlemine gore yalniz XY / XZ /
        // YZ gridi gorunur; "3B grid" OLUSMAZ.
        // Gorunus duzlemi KAMERADA KILITLI bakis yonunden gelir: yon gorunus
        // tabani kurulurken BIR KEZ saklanir (Camera::gridViewDirection —
        // reset/setView/setViewBasis). Yorunge donusu (rotate), pan ve zoom
        // bunu DEGISTIRMEZ -> "3B goruntuyu dondurmek grid cizimini
        // degistirmez" ve 45 derece esiklerinde aile SICRAMASI olmaz
        // (kullanici sarti: "bir kez tek duzlemde cizilir"). Canli R_
        // KULLANILMAZ.
        const GridViewPlane gridPlane = gridViewPlaneForDirection(camera.gridViewDirection());
        // Renk/yazi boyu GRID SPESIFIKASYONUNDAN gelir (Tekla grid property:
        // Grid color / Label font size and color). Her stilde cizilir
        // (referans katman) — Wireframe dahil.
        for (const auto& grid : document.grids()) {
            if (!grid.visible || !draft.displayFilter.isVisible(DisplayCategory::Grids)) continue;
            const auto rgbOf = [](unsigned int c) {
                return RGB((c >> 16) & 0xFFu, (c >> 8) & 0xFFu, c & 0xFFu);
            };
            const COLORREF axisColor = rgbOf(grid.color);
            const COLORREF labelColor = rgbOf(grid.labelColor);
            // Etiket yazi boyu (Tekla: "Label font size"). Negatif height =
            // karakter yuksekligi; 1..120 px araligina kelepcele.
            const int fontPx = std::clamp(grid.labelFontSize, 6, 120);
            HFONT labelFont = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HGDIOBJ oldFont = labelFont ? SelectObject(targetDc, labelFont) : nullptr;
            const int oldBkMode = SetBkMode(targetDc, TRANSPARENT);
            const std::vector<GridAxisLine> viewAxes = gridAxesForView(grid, gridPlane);
            // Kesikli kalem (Tekla: dash-and-dot). {5,3}: ~5px cizgi, ~3px bosluk.
            // KALEM DONGU DISINDA BIR KEZ: eskiden her aks icin ExtCreatePen +
            // DeleteObject yapiliyordu (her karede 8 GDI nesnesi yarat/yik).
            LOGBRUSH gridBrush{BS_SOLID, axisColor, 0};
            DWORD gridPattern[] = {5, 3};
            HPEN axisPen = ExtCreatePen(PS_GEOMETRIC | PS_USERSTYLE | PS_ENDCAP_FLAT,
                                        1, &gridBrush, 2, gridPattern);
            if (!axisPen) axisPen = CreatePen(PS_SOLID, 1, axisColor);
            HGDIOBJ oldAxisPen = SelectObject(targetDc, axisPen);
            // EKRAN-UZAYI KIRPMA SINIRI (bkz. reference_layer.hpp). Tuval + 64 px
            // pay: etiket/ofset kenarda kesilmesin, ama dev cizgiler yine kirpilsin.
            const double clipMargin = 64.0;
            const double clipL = canvas.left - clipMargin;
            const double clipT = canvas.top - clipMargin;
            const double clipR = canvas.right + clipMargin;
            const double clipB = canvas.bottom + clipMargin;
            for (const auto& axis : viewAxes) {
                const POINT from = projectPoint(axis.from);
                const POINT to = projectPoint(axis.to);
                // Referans katmani DUNYA geometrisidir ve dogrudan projeksiyonlanir;
                // KIRPMA OLMADAN derin zoom'da ayni cizgi ekranda dogrusal buyur.
                // Olcum (1600x900, ISO plan gridi, 48 detent = 231x): toplam cizilen
                // ekran uzunlugu 8.091 px -> 1.864.015 px, tek aks 1.093 -> 251.894 px.
                // Akslar PS_GEOMETRIC|PS_USERSTYLE kesikli kalemle cizilir; GDI
                // geometric pen desen fazini TUM hat boyunca hesaplar, yani maliyet
                // cizgi uzunluguyla buyur -> "zoom derinlestikce cok yavasliyor".
                // Kirpinca cizgi <= tuval kosegeni olur ve maliyet zoom'dan bagimsiz kalir.
                double x0 = from.x, y0 = from.y, x1 = to.x, y1 = to.y;
                if (clipSegmentToRect(x0, y0, x1, y1, clipL, clipT, clipR, clipB) &&
                    std::hypot(x1 - x0, y1 - y0) >= 0.5) {
                    MoveToEx(targetDc, static_cast<int>(std::lround(x0)),
                             static_cast<int>(std::lround(y0)), nullptr);
                    LineTo(targetDc, static_cast<int>(std::lround(x1)),
                           static_cast<int>(std::lround(y1)));
                }
                // Etiket: aks ucundan olcekli ofsetle, hat kesilmeden ayrilmis.
                // KIRPILMAMIS uctan hesaplanir — etiket yeri zoom'dan bagimsiz sabit.
                const double len = std::hypot(static_cast<double>(to.x - from.x),
                                              static_cast<double>(to.y - from.y));
                if (len > 1.0 && !axis.label.empty()) {
                    const double ux = (to.x - from.x) / len, uy = (to.y - from.y) / len;
                    const double labelXd = to.x + ux * 16.0;
                    const double labelYd = to.y + uy * 16.0;
                    if (labelXd >= clipL && labelXd <= clipR &&
                        labelYd >= clipT && labelYd <= clipB)
                        drawText(targetDc, static_cast<int>(std::lround(labelXd)),
                                 static_cast<int>(std::lround(labelYd)),
                                 std::wstring(axis.label.begin(), axis.label.end()).c_str(),
                                 labelColor);
                }
            }
            SelectObject(targetDc, oldAxisPen);
            DeleteObject(axisPen);
            SetBkMode(targetDc, oldBkMode);
            if (oldFont) SelectObject(targetDc, oldFont);
            if (labelFont) DeleteObject(labelFont);
        }
        // CALISMA DUZLEMI HAYALETI (ghost work plane): aktif is duzlemi HER
        // pencerede yari saydam bir duzlem yamasi olarak gosterilir. Yalnizca
        // cizimdir — secilemez ve snap'lenemez; hicbir belge nesnesi uretmez,
        // hicbir secim/snap yoluna dokunmaz. Ekran-olcekli: kamera zoom'unda da
        // her pencerede kullanilabilir kalir, model boyutlarini degistirmez.
        if (draft.workPlaneGhostVisible) {
            const Vec2 ghostOriginPrecise = projectPointPrecise(draft.workPlane.origin);
            const Vec2 ghostUnitPrecise = projectPointPrecise(draft.workPlane.fromPlane({1.0, 0.0}));
            const double ghostPixelPerUnit =
                std::hypot(ghostUnitPrecise.x - ghostOriginPrecise.x,
                           ghostUnitPrecise.y - ghostOriginPrecise.y);
            const double canvasSpan =
                static_cast<double>(std::min(canvas.right - canvas.left,
                                             canvas.bottom - canvas.top));
            const double ghostHalf = ghostPixelPerUnit > 1e-9
                ? std::clamp(0.30 * canvasSpan / ghostPixelPerUnit, 1e-3, 1e7)
                : 1.0;
            const auto ghostCorner = [&](double su, double sv) {
                return projectPoint(draft.workPlane.fromPlane({su * ghostHalf, sv * ghostHalf}));
            };
            const POINT ghostQuad[4] = {ghostCorner(-1.0, -1.0), ghostCorner(1.0, -1.0),
                                        ghostCorner(1.0, 1.0), ghostCorner(-1.0, 1.0)};
            // Yari saydam dolgu: ekran-kapi (hatch) deseni — ustune cizildigi
            // nesneyi kapatmaz, "hayalet" gorunur (GDI alpha yerine desen).
            HBRUSH ghostFill = CreateHatchBrush(HS_FDIAGONAL, RGB(126, 156, 186));
            HGDIOBJ ghostOldBrush = SelectObject(targetDc, ghostFill);
            // Desen fircasi (hatch) DC'nin FIRCA KAYNAGINA cakilir; varsayilan
            // cihaz kaynagi (0,0) iken duzlem pan/zoom'da kaydiginda doku
            // duzlemin ALTINDAN akar (crawling = flicker). Kaynagi duzlemin
            // ekran orijinine sabitle: doku duzlemle birlikte hareket eder,
            // yuzeye yapismis gibi sabit okunur. 8x8 desen periyoduna gore
            // normalize edilir (negatif modulo GDI'da tasma yapmasin).
            const auto brushPhase = [](double value) {
                const int v = static_cast<int>(std::lround(value)) % 8;
                return v < 0 ? v + 8 : v;
            };
            POINT ghostPrevBrushOrg{};
            SetBrushOrgEx(targetDc, brushPhase(ghostOriginPrecise.x),
                          brushPhase(ghostOriginPrecise.y), &ghostPrevBrushOrg);
            HGDIOBJ ghostOldPen = SelectObject(targetDc, GetStockObject(NULL_PEN));
            const int ghostOldBkMode = SetBkMode(targetDc, TRANSPARENT);
            Polygon(targetDc, ghostQuad, 4);
            // Firca kaynagini geri al (DC durumu paylasimli; digger cizimleri
            // etkilemesin).
            SetBrushOrgEx(targetDc, ghostPrevBrushOrg.x, ghostPrevBrushOrg.y, nullptr);
            SetBkMode(targetDc, ghostOldBkMode);
            SelectObject(targetDc, ghostOldPen);
            SelectObject(targetDc, ghostOldBrush);
            DeleteObject(ghostFill);
            // Ic mesh: seyrek ve soluk — duzlem hissi verir, dikkat cekmez.
            constexpr int ghostDivisions = 6;
            HPEN ghostMeshPen = CreatePen(PS_SOLID, 1, RGB(146, 176, 204));
            SelectObject(targetDc, ghostMeshPen);
            for (int i = 1; i < ghostDivisions; ++i) {
                const double t = -1.0 + 2.0 * i / ghostDivisions;
                const POINT alongU0 = ghostCorner(t, -1.0), alongU1 = ghostCorner(t, 1.0);
                line(targetDc, alongU0.x, alongU0.y, alongU1.x, alongU1.y);
                const POINT alongV0 = ghostCorner(-1.0, t), alongV1 = ghostCorner(1.0, t);
                line(targetDc, alongV0.x, alongV0.y, alongV1.x, alongV1.y);
            }
            SelectObject(targetDc, stockPen);
            DeleteObject(ghostMeshPen);
            // Cerceve: duzlem sinirini net gosteren ince kenar (kapali dortgen).
            HPEN ghostBorderPen = CreatePen(PS_SOLID, 2, RGB(74, 110, 152));
            SelectObject(targetDc, ghostBorderPen);
            for (int i = 0; i < 4; ++i) {
                const POINT& a = ghostQuad[i];
                const POINT& b = ghostQuad[(i + 1) % 4];
                line(targetDc, a.x, a.y, b.x, b.y);
            }
            SelectObject(targetDc, stockPen);
            DeleteObject(ghostBorderPen);
        }
        // CALISMA DUZLEMI ADAY ONIZLEMESI (yuz araci): aktif duzlem DEGISMEDEN
        // imlecin altindaki aday duzlem YESIL hayalet olarak gosterilir (Tekla
        // "work plane tool" hover onizlemesi). Cizim disi — secilemez/snap'lenemez.
        if (draft.workPlanePreview) {
            const WorkPlane& wp = *draft.workPlanePreview;
            const Vec2 pOrigin = projectPointPrecise(wp.origin);
            const Vec2 pUnit = projectPointPrecise(wp.fromPlane({1.0, 0.0}));
            const double ppu = std::hypot(pUnit.x - pOrigin.x, pUnit.y - pOrigin.y);
            const double span = static_cast<double>(std::min(canvas.right - canvas.left,
                                                             canvas.bottom - canvas.top));
            const double half = ppu > 1e-9 ? std::clamp(0.30 * span / ppu, 1e-3, 1e7) : 1.0;
            const auto corner = [&](double su, double sv) {
                return projectPoint(wp.fromPlane({su * half, sv * half}));
            };
            const POINT quad[4] = {corner(-1.0, -1.0), corner(1.0, -1.0),
                                   corner(1.0, 1.0), corner(-1.0, 1.0)};
            HBRUSH fill = CreateHatchBrush(HS_FDIAGONAL, RGB(80, 176, 96));
            HGDIOBJ oldBrush = SelectObject(targetDc, fill);
            HGDIOBJ oldPen = SelectObject(targetDc, GetStockObject(NULL_PEN));
            const int oldBk = SetBkMode(targetDc, TRANSPARENT);
            Polygon(targetDc, quad, 4);
            SetBkMode(targetDc, oldBk);
            SelectObject(targetDc, oldPen);
            SelectObject(targetDc, oldBrush);
            DeleteObject(fill);
            HPEN border = CreatePen(PS_SOLID, 2, RGB(44, 140, 64));
            SelectObject(targetDc, border);
            for (int i = 0; i < 4; ++i) {
                const POINT& a = quad[i];
                const POINT& b = quad[(i + 1) % 4];
                line(targetDc, a.x, a.y, b.x, b.y);
            }
            SelectObject(targetDc, stockPen);
            DeleteObject(border);
            // DINAMIK EKSEN OKLARI (kullanici istegi): aday duzlemin X (kirmizi),
            // Y (yesil) ve Z/normal (mavi) yonleri hover'da CANLI gosterilir;
            // uzunluk aktif UCS glifiyle ayni EKRAN olceginde (zoom'dan bagimsiz).
            // Yonler tiklama ile set edilir (Application::commitWorkPlanePoint).
            const double pvGlyphLen = referenceGlyphWorldLength(ppu, 120.0);
            const auto pvGlyph = workPlaneAxisGlyph(wp, pvGlyphLen);
            const POINT pvOriginPx = projectPoint(pvGlyph.origin);
            drawAxisArrow(pvOriginPx, pvGlyph.x, RGB(235, 82, 96), L"X");
            drawAxisArrow(pvOriginPx, pvGlyph.y, RGB(72, 211, 121), L"Y");
            drawAxisArrow(pvOriginPx, pvGlyph.z, RGB(78, 148, 255), L"Z");
        }
        // DONDURME MERKEZI (R tusu) isareti: ekran-olcekli capraz + halka.
        // Pivot donuslerde bu noktada SABIT kalir (Camera::rotateAbout), yani
        // isaret donme sirasinda kaymaz. Secilemez/snap'lenemez: hicbir belge
        // nesnesi uretmez, yalnizca referans katmanina cizilir.
        if (draft.orbitPivotVisible) {
            const Vec2 pivotPrecise = projectPointPrecise(draft.orbitPivot);
            const POINT pivotCenter{static_cast<LONG>(std::lround(pivotPrecise.x)),
                                    static_cast<LONG>(std::lround(pivotPrecise.y))};
            constexpr int pivotArm = 9;
            constexpr int pivotRing = 6;
            HPEN pivotPen = CreatePen(PS_SOLID, 2, RGB(176, 62, 196));
            SelectObject(targetDc, pivotPen);
            HGDIOBJ oldPivotBrush = SelectObject(targetDc, GetStockObject(NULL_BRUSH));
            line(targetDc, pivotCenter.x - pivotArm, pivotCenter.y,
                 pivotCenter.x + pivotArm, pivotCenter.y);
            line(targetDc, pivotCenter.x, pivotCenter.y - pivotArm,
                 pivotCenter.x, pivotCenter.y + pivotArm);
            Ellipse(targetDc, pivotCenter.x - pivotRing, pivotCenter.y - pivotRing,
                    pivotCenter.x + pivotRing + 1, pivotCenter.y + pivotRing + 1);
            SelectObject(targetDc, oldPivotBrush);
            SelectObject(targetDc, stockPen);
            DeleteObject(pivotPen);
        }
    }; // drawGridAndAxes (grid + eksenler: interaktif karelerde de çizilir)
    if (!useGpuLines) drawGridAndAxes(dc);

    std::vector<POINT> projectedChain;
    std::size_t interactiveModelStride = 1;
    const auto drawModel = [&](const WireframeModel& model, const Vec3& offset = Vec3{}) {
        const auto& vertices = model.vertices();
        const auto& edges = model.edges();
        const std::size_t stride = draft.interactiveNavigation
            ? std::max<std::size_t>(1, (vertices.size() + 120'000 - 1) / 120'000) : 1;
        bool chain = vertices.size() >= 2 &&
                     (edges.size() == vertices.size() - 1 || edges.size() == vertices.size());
        if (chain) {
            for (std::size_t i = 0; i + 1 < vertices.size(); ++i) {
                if (edges[i] != Edge{i, i + 1}) { chain = false; break; }
            }
            if (chain && edges.size() == vertices.size() &&
                edges.back() != Edge{vertices.size() - 1, 0}) chain = false;
        }
        if (chain) {
            const auto previousCapacity = projectedChain.capacity();
            projectedChain.clear();
            projectedChain.reserve(vertices.size() / stride + 2);
            if (projectedChain.capacity() > previousCapacity) ++performance.frameBufferGrowths;
            for (std::size_t index = 0; index < vertices.size(); index += stride)
                projectedChain.push_back(projectPoint(vertices[index] + offset));
            if ((vertices.size() - 1) % stride != 0)
                projectedChain.push_back(projectPoint(vertices.back() + offset));
            if (edges.size() == vertices.size()) projectedChain.push_back(projectedChain.front());
            constexpr std::size_t chunkSize = 8192;
            for (std::size_t begin = 0; begin + 1 < projectedChain.size(); begin += chunkSize - 1) {
                const std::size_t count = std::min(chunkSize, projectedChain.size() - begin);
                Polyline(dc, projectedChain.data() + begin, static_cast<int>(count));
                ++performance.drawCalls;
                performance.projectedVertices += count;
                if (begin + count == projectedChain.size()) break;
            }
            return;
        }
        // ZINCIR OLMAYAN MODELLER TEK PolyPolyline: kenar basina MoveToEx+LineTo
        // (2 GDI cagrisi) yerine N kenar tek PolyPolyline cagrisi. Buyuk 2B
        // cizimlerde GDI syscall sayisini ~2N'den ~N/4096'ya indirir (I2 perf).
        std::vector<POINT> edgePoints;
        std::vector<DWORD> edgeCounts;
        edgePoints.reserve(edges.size() * 2);
        edgeCounts.reserve(edges.size());
        for (std::size_t edgeIndex = 0; edgeIndex < edges.size(); edgeIndex += stride) {
            const auto& edge = edges[edgeIndex];
            edgePoints.push_back(projectPoint(vertices[edge.from] + offset));
            edgePoints.push_back(projectPoint(vertices[edge.to] + offset));
            edgeCounts.push_back(2);
        }
        constexpr std::size_t chunkPolys = 4096; // 8192 nokta (Polyline chunk guvenligi)
        for (std::size_t begin = 0; begin < edgeCounts.size(); begin += chunkPolys) {
            const std::size_t count = std::min(chunkPolys, edgeCounts.size() - begin);
            PolyPolyline(dc, edgePoints.data() + begin * 2, edgeCounts.data() + begin,
                         static_cast<DWORD>(count));
            ++performance.drawCalls;
            performance.projectedVertices += count * 2;
        }
    };
    if (selectedIndexSet_.assign(document.models().size(), draft.selectedModels))
        ++performance.frameBufferGrowths;
    // Ikincil gorunus: secim vurgusu yalniz dilimdeki nesneler icin.
    const auto inViewSlab = [&](std::size_t index) {
        if (!draft.viewSlab) return true;
        const auto& allBounds = document.modelBounds();
        return index < allBounds.size() && boundsInViewSlab(allBounds[index], *draft.viewSlab);
    };
    const auto isSelected = [&](std::size_t index) {
        return selectedIndexSet_.contains(index);
    };

    // KONSTRUKSIYON NESNELERI (P0): Point/Line/Plane ayri katmanda cizilir.
    // GDI taban dongusu, yuz dolgusu, kontur ve GL batch'inden DISLANIRLAR;
    // boylece yari saydam duzlem + sinir + yerel eksen TEK yerden cizilir.
    // BILINEN SINIRLAMA (P0): GL modunda derinlik-dogru degildir — duzlem 3B
    // modelin USTUNE cizilir (referans overlay), dogru z-sirasi yoktur.
    const auto drawConstruction = [&]() {
        const COLORREF kConstructionRgb = RGB(0, 190, 220);
        // I3: duzlem dolgusu icin tekrar kullanilabilir scratch (yuz dolgusu ile
        // ayni desen) — duzlem basina DC/bitmap tahsis etmek yerine tek tahsis,
        // yalniz daha buyuk duzlem gelince yeniden boyutlanir.
        HDC planeScratchDc = nullptr;
        HBITMAP planeScratchBmp = nullptr;
        HGDIOBJ planeScratchOldBmp = nullptr;
        int planeScratchW = 0, planeScratchH = 0;
        const auto ensurePlaneScratch = [&](int w, int h) -> HDC {
            if (planeScratchDc && w <= planeScratchW && h <= planeScratchH)
                return planeScratchDc;
            if (planeScratchDc) {
                SelectObject(planeScratchDc, planeScratchOldBmp);
                DeleteObject(planeScratchBmp);
                DeleteDC(planeScratchDc);
            }
            planeScratchW = std::max(planeScratchW, w);
            planeScratchH = std::max(planeScratchH, h);
            planeScratchDc = CreateCompatibleDC(dc);
            planeScratchBmp = CreateCompatibleBitmap(dc, planeScratchW, planeScratchH);
            planeScratchOldBmp = SelectObject(planeScratchDc, planeScratchBmp);
            return planeScratchDc;
        };
        for (std::size_t index = 0; index < document.models().size(); ++index) {
            const auto& model = document.models()[index];
            const auto kind = model.constructionKind();
            if (kind == ConstructionKind::None) continue;
            const auto& properties = document.effectiveProperties(index);
            if (!properties.visible) continue;
            const auto& vertices = model.vertices();
            if (vertices.empty()) continue;
            if (draft.viewSlab && index < document.modelBounds().size() &&
                !boundsInViewSlab(document.modelBounds()[index], *draft.viewSlab))
                continue;
            // Secim hintleri (P5): secili konstrüksiyon nesnesi parlak sari,
            // hover edileni beyaz vurgulanir (varsayilan camgobegi).
            const bool cSel = std::find(draft.selectedModels.begin(), draft.selectedModels.end(),
                                        index) != draft.selectedModels.end();
            const bool cHov = draft.hoverModel && *draft.hoverModel == index;
            const COLORREF cRgb = cSel ? RGB(255, 220, 60)
                                       : (cHov ? RGB(255, 255, 255) : kConstructionRgb);
            const int cWidth = cSel ? 3 : 1;
            if (kind == ConstructionKind::Plane) {
                const auto frame = constructionPlaneFrame(model);
                if (!frame || vertices.size() != 4) continue;
                const POINT quad[4] = {projectPoint(vertices[0]), projectPoint(vertices[1]),
                                       projectPoint(vertices[2]), projectPoint(vertices[3])};
                // P9: duzlem SADE cizilir — sinir + yerel eksenler; ic dolgu
                // yari saydam (taramasiz) doldurulur.
                // P10: SECILI duzlem sari, IDLE/HOVER duzlem mavi dolgu.
                // GDI AlphaBlend ile dusuk opaklikta doldurulur (face vurgusu
                // ile ayni desen); model arkada gorunur kalir.
                {
                    const COLORREF fillRgb = cSel ? RGB(255, 220, 60) : kConstructionRgb;
                    LONG fillLeft = quad[0].x, fillRight = quad[0].x;
                    LONG fillTop = quad[0].y, fillBottom = quad[0].y;
                    for (const POINT& p : quad) {
                        fillLeft = std::min(fillLeft, p.x); fillRight = std::max(fillRight, p.x);
                        fillTop = std::min(fillTop, p.y); fillBottom = std::max(fillBottom, p.y);
                    }
                    fillLeft = std::clamp<LONG>(fillLeft, 0, width);
                    fillRight = std::clamp<LONG>(fillRight, 0, width);
                    fillTop = std::clamp<LONG>(fillTop, 0, height);
                    fillBottom = std::clamp<LONG>(fillBottom, 0, height);
                    const int fillWidth = fillRight - fillLeft;
                    const int fillHeight = fillBottom - fillTop;
                    if (fillWidth > 0 && fillHeight > 0) {
                        HDC fillDc = ensurePlaneScratch(fillWidth, fillHeight);
                        BitBlt(fillDc, 0, 0, fillWidth, fillHeight, dc, fillLeft, fillTop, SRCCOPY);
                        std::vector<POINT> local = {quad[0], quad[1], quad[2], quad[3]};
                        for (auto& p : local) { p.x -= fillLeft; p.y -= fillTop; }
                        HBRUSH fillBrush = CreateSolidBrush(fillRgb);
                        HGDIOBJ oldFillBrush = SelectObject(fillDc, fillBrush);
                        HGDIOBJ oldFillPen = SelectObject(fillDc, GetStockObject(NULL_PEN));
                        Polygon(fillDc, local.data(), static_cast<int>(local.size()));
                        SelectObject(fillDc, oldFillPen);
                        SelectObject(fillDc, oldFillBrush);
                        BLENDFUNCTION fillBlend{AC_SRC_OVER, 0, 72, 0};
                        AlphaBlend(dc, fillLeft, fillTop, fillWidth, fillHeight,
                                   fillDc, 0, 0, fillWidth, fillHeight, fillBlend);
                        DeleteObject(fillBrush);
                    }
                }
                // Sinir (4 kenar) — duzlem sinirlari.
                HPEN border = CreatePen(PS_SOLID, cWidth, cRgb);
                SelectObject(dc, border);
                line(dc, quad[0].x, quad[0].y, quad[1].x, quad[1].y);
                line(dc, quad[1].x, quad[1].y, quad[2].x, quad[2].y);
                line(dc, quad[2].x, quad[2].y, quad[3].x, quad[3].y);
                line(dc, quad[3].x, quad[3].y, quad[0].x, quad[0].y);
                SelectObject(dc, stockPen);
                DeleteObject(border);
                // Yerel eksenler: U (yesil, kesikli) ve V (mavi, kesikli).
                const double half = std::hypot(vertices[1].x - vertices[0].x,
                                               vertices[1].y - vertices[0].y,
                                               vertices[1].z - vertices[0].z) * 0.5;
                const POINT o = projectPoint(frame->origin);
                const POINT ue = projectPoint(frame->origin + frame->u * half);
                const POINT ve = projectPoint(frame->origin + frame->v * half);
                HPEN axisU = CreatePen(PS_DASH, 1, RGB(0, 200, 80));
                SelectObject(dc, axisU);
                line(dc, o.x, o.y, ue.x, ue.y);
                SelectObject(dc, stockPen);
                DeleteObject(axisU);
                HPEN axisV = CreatePen(PS_DASH, 1, RGB(80, 120, 255));
                SelectObject(dc, axisV);
                line(dc, o.x, o.y, ve.x, ve.y);
                SelectObject(dc, stockPen);
                DeleteObject(axisV);
                ++performance.renderedEntities;
            } else if (kind == ConstructionKind::Line) {
                HPEN pen = CreatePen(cSel ? PS_SOLID : PS_DASH, cWidth, cRgb);
                SelectObject(dc, pen);
                for (const auto& edge : model.edges()) {
                    const POINT a = projectPoint(vertices[edge.from]);
                    const POINT b = projectPoint(vertices[edge.to]);
                    line(dc, a.x, a.y, b.x, b.y);
                }
                SelectObject(dc, stockPen);
                DeleteObject(pen);
                ++performance.renderedEntities;
            } else { // ConstructionKind::Point
                const POINT p = projectPoint(vertices.front());
                HPEN pen = CreatePen(PS_SOLID, cWidth, cRgb);
                SelectObject(dc, pen);
                constexpr int r = 4;
                line(dc, p.x - r, p.y - r, p.x + r, p.y + r);
                line(dc, p.x - r, p.y + r, p.x + r, p.y - r);
                SelectObject(dc, stockPen);
                DeleteObject(pen);
                ++performance.renderedEntities;
            }
        }
        if (planeScratchDc) {
            SelectObject(planeScratchDc, planeScratchOldBmp);
            DeleteObject(planeScratchBmp);
            DeleteDC(planeScratchDc);
        }
    };

    // KESME NESNELERI (P1): CutModifier duzlemleri (PlaneCut/Fitting) ayri
    // katmanda yari saydam cizilir — kesme objesi GORUNUR kalir. Hedef parca
    // boyutundan turetilen sonlu dikdortgen + normal yonu oku. BILINEN
    // SINIRLAMA: GL modunda derinlik-dogru degil (referans overlay).
    const auto drawCutPlanes = [&]() {
        if (!draft.displayFilter.isVisible(DisplayCategory::Cuts)) return;
        const COLORREF kCutRgb = RGB(255, 140, 40);
        for (std::size_t ci = 0; ci < document.cutModifiers().size(); ++ci) {
            const auto& raw = document.cutModifiers()[ci];
            if (!raw.enabled || raw.hidden) continue;
            // P6: kaynagi varsa GUNCEL geometriden cozumle (cizim/secim ayni kaynak).
            const CutModifier mod = resolveCutModifierSource(raw, document);
            // PolygonCut: cokgen siniri kesikli cizgiyle (kesme rengi).
            if (mod.kind == CutKind::PolygonCut) {
                const auto& poly = mod.polygon;
                if (poly.size() < 3) continue;
                HPEN polyPen = CreatePen(PS_DOT, 1, kCutRgb);
                SelectObject(dc, polyPen);
                for (std::size_t i = 0; i < poly.size(); ++i) {
                    const POINT a = projectPoint(poly[i]);
                    const POINT b = projectPoint(poly[(i + 1) % poly.size()]);
                    line(dc, a.x, a.y, b.x, b.y);
                }
                SelectObject(dc, stockPen);
                DeleteObject(polyPen);
                ++performance.renderedEntities;
                continue;
            }
            // LineCut: cizgi + kesme duzlemi normali oku.
            if (mod.kind == CutKind::LineCut) {
                const auto& poly = mod.polygon;
                if (poly.size() < 2) continue;
                HPEN linePen = CreatePen(PS_DOT, 1, kCutRgb);
                SelectObject(dc, linePen);
                const POINT a = projectPoint(poly[0]);
                const POINT b = projectPoint(poly[1]);
                line(dc, a.x, a.y, b.x, b.y);
                const auto ln = lineCutPlaneNormal(poly[0], poly[1], mod.planeNormal);
                if (ln) {
                    const POINT c = projectPoint(poly[0]);
                    const POINT d = projectPoint(poly[0] + *ln * 500.0);
                    line(dc, c.x, c.y, d.x, d.y);
                }
                SelectObject(dc, stockPen);
                DeleteObject(linePen);
                ++performance.renderedEntities;
                continue;
            }
            if (mod.kind != CutKind::PlaneCut && mod.kind != CutKind::Fitting) continue;
            // P6: kaynak konstrüksiyon duzlemi VARSA kopya (sari) duzlem CIZME —
            // mavi kaynak duzlem kesme duzleminin KENDISIDIR (tek duzlem; ekranda
            // ikinci bir sari duzlem olusmaz). Secim hinti yine de calisir.
            if (raw.source != kInvalidEntityId && document.indexOfEntity(raw.source)) continue;
            const double nl = std::hypot(mod.planeNormal.x, mod.planeNormal.y, mod.planeNormal.z);
            if (!(nl > 1e-9)) continue;
            const WorkPlane plane =
                WorkPlane::fromAxisAndPoint(mod.planeOrigin, mod.planeOrigin + mod.planeNormal);
            double half = 500.0;
            if (const auto t = document.indexOfEntity(mod.target)) {
                if (*t < document.modelBounds().size()) {
                    const Bounds3& b = document.modelBounds()[*t];
                    half = std::max({std::abs(b.maximum.x - b.minimum.x),
                                     std::abs(b.maximum.y - b.minimum.y),
                                     std::abs(b.maximum.z - b.minimum.z)}) * 0.75;
                }
            }
            if (!(half > 1.0)) half = 500.0;
            const POINT quad[4] = {projectPoint(plane.fromPlane({-half, -half})),
                                   projectPoint(plane.fromPlane({half, -half})),
                                   projectPoint(plane.fromPlane({half, half})),
                                   projectPoint(plane.fromPlane({-half, half}))};
            // P9: kesme duzlemi de SADE cizilir (seffaf, taramasiz) — yalniz
            // sinir + normal oku. Dolgu yok (kullanici: "seffaf taramasiz").
            HPEN border = CreatePen(PS_SOLID, 1, kCutRgb);
            SelectObject(dc, border);
            line(dc, quad[0].x, quad[0].y, quad[1].x, quad[1].y);
            line(dc, quad[1].x, quad[1].y, quad[2].x, quad[2].y);
            line(dc, quad[2].x, quad[2].y, quad[3].x, quad[3].y);
            line(dc, quad[3].x, quad[3].y, quad[0].x, quad[0].y);
            SelectObject(dc, stockPen);
            DeleteObject(border);
            // Normal yonu (kesme/keep yonu) oku.
            const POINT o = projectPoint(mod.planeOrigin);
            const POINT n = projectPoint(mod.planeOrigin + mod.planeNormal * half);
            HPEN arr = CreatePen(PS_SOLID, 1, kCutRgb);
            SelectObject(dc, arr);
            line(dc, o.x, o.y, n.x, n.y);
            SelectObject(dc, stockPen);
            DeleteObject(arr);
            ++performance.renderedEntities;
        }
    };

    // KESME NESNELERI SECIM HINTLERI (P5): secili kesme modifier'i parlak
    // sari, hover edileni beyaz kesikli konturla vurgulanir. Geometri
    // cutModifierPickGeometry'den gelir (drawCutPlanes ile AYNI kaynak).
    const auto drawCutSelectionHints = [&]() {
        if (!draft.displayFilter.isVisible(DisplayCategory::Cuts)) return;
        const COLORREF kSelRgb = RGB(255, 220, 60);
        const COLORREF kHovRgb = RGB(255, 255, 255);
        for (std::size_t ci = 0; ci < document.cutModifiers().size(); ++ci) {
            const auto& rawMod = document.cutModifiers()[ci];
            if (!rawMod.enabled || rawMod.hidden) continue;
            const bool sel = std::find(draft.selectedCutModifiers.begin(),
                                       draft.selectedCutModifiers.end(), ci) !=
                             draft.selectedCutModifiers.end();
            const bool hov = draft.hoverCutModifier && *draft.hoverCutModifier == ci;
            if (!sel && !hov) continue;
            // P6: kaynaktan GUNCEL geometriyi cozumle (tasinan duzlem/cizgi izlenir).
            const CutModifier mod = resolveCutModifierSource(rawMod, document);
            Bounds3 tb{};
            if (const auto t = document.indexOfEntity(mod.target)) {
                if (*t < document.modelBounds().size()) tb = document.modelBounds()[*t];
            }
            const auto geo = cutModifierPickGeometry(mod, tb);
            if (geo.polygon.empty()) continue;
            const COLORREF rgb = sel ? kSelRgb : kHovRgb;
            HPEN pen = CreatePen(sel ? PS_SOLID : PS_DOT, sel ? 3 : 2, rgb);
            SelectObject(dc, pen);
            if (geo.isSegment) {
                if (geo.polygon.size() == 2) {
                    const POINT a = projectPoint(geo.polygon[0]);
                    const POINT b = projectPoint(geo.polygon[1]);
                    line(dc, a.x, a.y, b.x, b.y);
                }
            } else {
                for (std::size_t k = 0; k < geo.polygon.size(); ++k) {
                    const POINT a = projectPoint(geo.polygon[k]);
                    const POINT b = projectPoint(geo.polygon[(k + 1) % geo.polygon.size()]);
                    line(dc, a.x, a.y, b.x, b.y);
                }
            }
            SelectObject(dc, stockPen);
            DeleteObject(pen);
        }
    };

    // COMPONENT SIMGELERI: End Plate gibi component'lerin levha merkezinde
    // ekran-olcekli 3B KURE. Renk component TIPINE gore degisir (farkli tipler
    // farkli renk); secili ise sari.
    const auto drawComponentGlyphs = [&]() {
        if (draft.componentGlyphs.empty()) return;
        constexpr COLORREF kGlyphSel = RGB(255, 206, 84); // sari (secili)
        // 0xRRGGBB (core) -> COLORREF (0x00BBGGRR).
        const auto typeRgb = [](const std::wstring& typeId) -> COLORREF {
            const std::uint32_t c = componentTypeColor(typeId);
            return RGB((c >> 16) & 0xFFu, (c >> 8) & 0xFFu, c & 0xFFu);
        };
        // Kanal bazinda aydinlatma (+delta) / koyulastirma (-delta).
        const auto shade = [](COLORREF c, int delta) -> COLORREF {
            const auto ch = [&](int v) { return std::max(0, std::min(255, v + delta)); };
            return RGB(ch(GetRValue(c)), ch(GetGValue(c)), ch(GetBValue(c)));
        };
        for (std::size_t gi = 0; gi < draft.componentGlyphs.size(); ++gi) {
            const POINT c = projectPoint(draft.componentGlyphs[gi]);
            bool sel = false;
            if (gi < draft.componentGlyphEntities.size()) {
                if (const auto idx = document.indexOfEntity(draft.componentGlyphEntities[gi]))
                    sel = std::find(draft.selectedModels.begin(), draft.selectedModels.end(),
                                    *idx) != draft.selectedModels.end();
            }
            std::wstring typeId;
            if (gi < draft.componentGlyphTypes.size()) typeId = draft.componentGlyphTypes[gi];
            const COLORREF rgb = sel ? kGlyphSel : typeRgb(typeId);
            // EKRAN-SABIT cap (zoom'dan bagimsiz standart, bkz. renderer.hpp).
            const int r = sel ? kComponentGlyphSelectedRadiusPx : kComponentGlyphRadiusPx;
            // 3B KURE: dolu daire (taban) + sol-ust vurgu + ince koyu kenar.
            HBRUSH ball = CreateSolidBrush(rgb);
            const HGDIOBJ oldBr = SelectObject(dc, ball);
            const HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, c.x - r, c.y - r, c.x + r + 1, c.y + r + 1);
            // Vurgu: sol-ustte kucuk, aydinlatilmis daire (kure parlakligi).
            const int hr = std::max(2, static_cast<int>(r * 0.45));
            const int hx = c.x - static_cast<int>(r * 0.35);
            const int hy = c.y - static_cast<int>(r * 0.35);
            HBRUSH hi = CreateSolidBrush(shade(rgb, 70));
            SelectObject(dc, hi);
            Ellipse(dc, hx - hr, hy - hr, hx + hr + 1, hy + hr + 1);
            DeleteObject(hi);
            // Kenar: 1px koyu cerceve (kureyi model/fondan ayirir).
            HPEN rim = CreatePen(PS_SOLID, 1, shade(rgb, -60));
            SelectObject(dc, rim);
            SelectObject(dc, GetStockObject(NULL_BRUSH));
            Ellipse(dc, c.x - r, c.y - r, c.x + r, c.y + r);
            DeleteObject(rim);
            SelectObject(dc, oldPen);
            SelectObject(dc, oldBr);
            DeleteObject(ball);
            ++performance.renderedEntities;
        }
    };
    // KAYNAK SIMGELERI: her weld.origin'de kucuk, secilebilir isaret. Gercek
    // OCC weld katisi uretilmedigi icin bu bir KONUM simgesidir (geometriyi
    // degistirmez). Fillet = ucgen, Butt = kisa kalin cizgi. Secili = sari.
    const auto drawWeldGlyphs = [&]() {
        const auto& welds = document.welds();
        if (welds.empty() || !draft.displayFilter.isVisible(DisplayCategory::Welds)) return;
        constexpr COLORREF kFilletRgb = RGB(255, 140, 0);   // turuncu (koseli)
        constexpr COLORREF kButtRgb   = RGB(90, 200, 120);  // yesil (alin)
        constexpr COLORREF kSelRgb    = RGB(255, 206, 84);  // sari (secili)
        for (std::size_t wi = 0; wi < welds.size(); ++wi) {
            const auto& w = welds[wi];
            // Konum: kayitli origin; HIC yazilmamissa (eski dosya / kati
            // uretilemeyen kaynak) parcalarin AABB'lerinden TEMAS noktasi
            // turetilir — boylece glif bosluga degil, kaynagin gercekten
            // bulundugu bolgeye cizilir.
            Vec3 weldOrigin = w.origin;
            if (w.origin.x == 0.0 && w.origin.y == 0.0 && w.origin.z == 0.0 &&
                w.direction.x == 1.0 && w.direction.y == 0.0 && w.direction.z == 0.0) {
                const auto ia = document.indexOfEntity(w.mainPart);
                const auto ib = document.indexOfEntity(w.secondaryPart);
                const auto& bounds = document.modelBounds();
                if (!ia || !ib || *ia >= bounds.size() || *ib >= bounds.size())
                    continue;  // parcalar yok -> konumlandirilamaz
                weldOrigin = weldContactOrigin(bounds[*ia].minimum, bounds[*ia].maximum,
                                               bounds[*ib].minimum, bounds[*ib].maximum);
            }
            // Gercek OCC katisi olan kaynaklar kati olarak gorunur; glif
            // yalnizca geometry unsupported kaynaklarda kalir (cift cizim yok).
            if (w.geometrySupported && w.displayEntityId != kInvalidEntityId) continue;
            const POINT c = projectPoint(weldOrigin);
            const bool sel = std::find(draft.selectedWelds.begin(),
                                       draft.selectedWelds.end(), wi) !=
                             draft.selectedWelds.end();
            const COLORREF base = (w.type == WeldType::Fillet) ? kFilletRgb : kButtRgb;
            const COLORREF rgb = sel ? kSelRgb : base;
            const int r = sel ? 9 : 7;
            HPEN pen = CreatePen(PS_SOLID, 2, rgb);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            HGDIOBJ oldBr = SelectObject(dc, GetStockObject(NULL_BRUSH));
            if (w.type == WeldType::Butt) {
                // Alin kaynagi: kisa kalin cizgi (ilerleme yonune dik de hisset,
                // ama basitlik icin yatay 2r px cizgi).
                line(dc, c.x - r, c.y, c.x + r, c.y);
            } else {
                // Koseli kaynak: yukari bakan ucgen (fillet kaynak isareti).
                const POINT t[3] = {{c.x, c.y - r}, {c.x - r, c.y + r},
                                    {c.x + r, c.y + r}};
                Polygon(dc, t, 3);
            }
            SelectObject(dc, oldBr);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            ++performance.renderedEntities;
        }
    };
    // DIS SINIR konturu ile vurgulanir. Tek tessellasyon ucgeni degil — bu
    // "ucgen yuz" goruntusunu giderir.
    const auto drawHoverFaceFill = [&]() {
        if (!draft.hoverFaceModel) return;
        const std::size_t mi = *draft.hoverFaceModel;
        if (mi >= document.models().size()) return;
        const auto& model = document.models()[mi];
        const auto& verts = model.vertices();
        if (draft.hoverFaceIndices.empty()) return;
        // Grup dis siniri = grupta yalniz BIR kez paylasilan kenar.
        std::map<std::pair<std::size_t, std::size_t>, int> edgeCount;
        std::vector<std::vector<POINT>> triPts;
        triPts.reserve(draft.hoverFaceIndices.size());
        LONG left = 1000000000L, right = -1000000000L;
        LONG top = 1000000000L, bottom = -1000000000L;
        for (const std::size_t fi : draft.hoverFaceIndices) {
            if (fi >= model.faces().size()) continue;
            const auto& face = model.faces()[fi];
            if (face.size() < 3) continue;
            std::vector<POINT> pts;
            pts.reserve(face.size());
            bool ok = true;
            for (const std::size_t vi : face) {
                if (vi >= verts.size()) { ok = false; break; }
                const POINT p = projectPoint(verts[vi]);
                pts.push_back(p);
                left = std::min(left, p.x); right = std::max(right, p.x);
                top = std::min(top, p.y); bottom = std::max(bottom, p.y);
            }
            if (!ok || pts.size() < 3) continue;
            for (std::size_t k = 0; k < face.size(); ++k) {
                std::size_t a = face[k], b = face[(k + 1) % face.size()];
                if (a > b) std::swap(a, b);
                ++edgeCount[{a, b}];
            }
            triPts.push_back(std::move(pts));
        }
        if (triPts.empty()) return;
        left = std::clamp<LONG>(left, 0, width);
        right = std::clamp<LONG>(right, 0, width);
        top = std::clamp<LONG>(top, 0, height);
        bottom = std::clamp<LONG>(bottom, 0, height);
        const int w = right - left, h = bottom - top;
        if (w > 0 && h > 0) {
            // TUM ucgenleri TEK bitmap'e ciz -> tek AlphaBlend (ucgen basina
            // cakisan alfa dolgusundan dogan dikiş cizgileri olusmaz).
            HDC fillDc = CreateCompatibleDC(dc);
            HBITMAP fillBmp = CreateCompatibleBitmap(dc, w, h);
            HGDIOBJ oldBmp = SelectObject(fillDc, fillBmp);
            BitBlt(fillDc, 0, 0, w, h, dc, left, top, SRCCOPY);
            HBRUSH brush = CreateSolidBrush(RGB(255, 180, 0));
            HGDIOBJ oldBrush = SelectObject(fillDc, brush);
            HGDIOBJ oldPen = SelectObject(fillDc, GetStockObject(NULL_PEN));
            for (auto& pts : triPts) {
                for (auto& p : pts) { p.x -= left; p.y -= top; }
                Polygon(fillDc, pts.data(), static_cast<int>(pts.size()));
            }
            SelectObject(fillDc, oldPen);
            SelectObject(fillDc, oldBrush);
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 96, 0};
            AlphaBlend(dc, left, top, w, h, fillDc, 0, 0, w, h, blend);
            SelectObject(fillDc, oldBmp);
            DeleteObject(brush);
            DeleteObject(fillBmp);
            DeleteDC(fillDc);
        }
        // Dis sinir konturu (yalniz bir kez paylasilan kenarlar — ic ucgen
        // kosegenleri cizilmez).
        HPEN outline = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        HGDIOBJ oldOutline = SelectObject(dc, outline);
        for (const auto& [edge, count] : edgeCount) {
            if (count != 1) continue;
            if (edge.first >= verts.size() || edge.second >= verts.size()) continue;
            const POINT a = projectPoint(verts[edge.first]);
            const POINT b = projectPoint(verts[edge.second]);
            line(dc, a.x, a.y, b.x, b.y);
        }
        SelectObject(dc, oldOutline);
        DeleteObject(outline);
        ++performance.renderedEntities;
    };

    // Hareket kareleri geri bildirim katmanı: seçim vurgusu, transform
    // izleyicisi/hayaletleri, trim/extend önizlemesi, çizim lastik bandı,
    // snap işareti ve dinamik giriş. Temel geometri motion tabanından gelir.
    const auto drawMotionFeedback = [&]() {
        // Konstrüksiyon katmani interaktif/hizli karelerde de gorunsun
        // (taban dongusunden dislandigi icin burada cizilir).
        drawConstruction();
        drawCutPlanes();
        drawCutSelectionHints();
        drawComponentGlyphs();
        drawWeldGlyphs();
        const bool motionDrafting = commandShowsSnapFeedback(
            draft.drawingActive, draft.workPlanePicking, draft.transformCommand,
            draft.transformPhase, draft.arrayItemCount.has_value(),
            draft.offsetDistance.has_value());
        // Hover modeli (verb-noun kesmede profil/duzlem) hareket karesinde
        // de vurgulansin — feedbackActive false kalirsa hover yalniz tam
        // karede (hareket durunca) cizilir ve gecikmeli gorunur.
        const bool feedbackActive = draft.transformCommand != TransformCommand::None ||
                                    !draft.selectedModels.empty() ||
                                    (draft.drawingActive && draft.anchor && draft.cursor) ||
                                    draft.hoverModel.has_value() ||
                                    draft.hoverFaceModel.has_value();
        if (feedbackActive) {
            // Statik secim hover'inda secili objeler tabana gomuludur — yeniden
            // cizme. Yalnizca: transform (hayalet), secim penceresi suruklemesi
            // ve tam/nav kareleri (tabanda gomulu olmayan) cizer.
            if (!draft.selectedModels.empty() && !useGpuLines &&
                (draft.transformCommand != TransformCommand::None ||
                 draft.selectionFirstCorner || !draft.snapPreviewActive ||
                 draft.rotating || draft.panning ||
                 draft.wheelNavigating || draft.viewCubeActive)) {
                // NOT (performans): GL modunda secim vurgusu GPU batch'inde renk
                // olarak tasinir; burada HER HAREKET KARESINDE tum secili
                // geometriyi 3px kalemle bastan cizmek orbit/pan/zoom'u ~5 kat
                // yavaslatiyordu. Bu pass yalniz saf-GDI modunda gerekli.
                HPEN selectedPen = CreatePen(PS_SOLID, 3, RGB(90, 255, 145));
                SelectObject(dc, selectedPen);
                for (const auto index : draft.selectedModels) {
                    if (index < document.models().size() && document.modelIsEditable(index) &&
                        inViewSlab(index) &&
                        document.models()[index].constructionKind() == ConstructionKind::None)
                        drawModel(document.models()[index]);
                }
                SelectObject(dc, stockPen);
                DeleteObject(selectedPen);
            }
            // HOVER (kati/profil): imlecin altindaki normal model beyaz
            // konturla vurgulanir — verb-noun kesmede profil adiminda
            // secilebilir hedefi gosterir.
            if (draft.hoverModel && *draft.hoverModel < document.models().size()) {
                const auto& hm = document.models()[*draft.hoverModel];
                if (hm.constructionKind() == ConstructionKind::None &&
                    !isSelected(*draft.hoverModel) && document.modelIsEditable(*draft.hoverModel) &&
                    inViewSlab(*draft.hoverModel) &&
                    document.effectiveProperties(*draft.hoverModel).visible &&
                    !hm.faces().empty()) {
                    HPEN hoverPen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
                    SelectObject(dc, hoverPen);
                    drawModel(hm);
                    SelectObject(dc, stockPen);
                    DeleteObject(hoverPen);
                }
            }
            drawHoverFaceFill();
            if (draft.transformCommand != TransformCommand::None &&
                draft.transformPhase == TransformPhase::Destination &&
                draft.transformBase && draft.cursor) {
                const POINT basePoint = projectPoint(*draft.transformBase);
                const POINT destinationPoint = projectPoint(*draft.cursor);
                const COLORREF trackerColor = guideAxisColor(draft.orthoAxis);
                HPEN trackerPen = CreatePen(PS_DOT, 1, trackerColor);
                SelectObject(dc, trackerPen);
                line(dc, basePoint.x, basePoint.y, destinationPoint.x, destinationPoint.y);
                SelectObject(dc, stockPen);
                DeleteObject(trackerPen);

                HPEN transformPreview = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
                SelectObject(dc, transformPreview);
                for (const auto index : draft.selectedModels) {
                    if (index >= document.models().size()) continue;
                    if (draft.transformCommand == TransformCommand::Mirror) {
                        const auto preview = mode == EditMode::View3D
                            ? mirrorModelOnPlane(document.models()[index], *draft.transformBase,
                                                 *draft.cursor, draft.workPlane)
                            : mirrorModel2D(document.models()[index], *draft.transformBase, *draft.cursor);
                        if (preview) drawModel(*preview);
                    } else if (draft.transformCommand == TransformCommand::LinearArray &&
                               draft.arrayItemCount) {
                        for (const auto& preview : linearArray2D(document.models()[index],
                                                                 *draft.arrayItemCount,
                                                                 *draft.cursor - *draft.transformBase))
                            drawModel(preview);
                    } else {
                        drawModel(document.models()[index], *draft.cursor - *draft.transformBase);
                    }
                }
                SelectObject(dc, stockPen);
                DeleteObject(transformPreview);
            }
            if (draft.transformCommand == TransformCommand::Offset &&
                draft.transformPhase == TransformPhase::Destination && draft.offsetDistance &&
                draft.cursor && draft.selectedModels.size() == 1 &&
                draft.selectedModels.front() < document.models().size()) {
                const auto preview = mode == EditMode::View3D
                    ? offsetModelOnPlane(document.models()[draft.selectedModels.front()],
                                         *draft.offsetDistance, *draft.cursor, draft.workPlane)
                    : offsetModel2D(document.models()[draft.selectedModels.front()],
                                    *draft.offsetDistance, *draft.cursor);
                if (preview) {
                    HPEN previewPen = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
                    SelectObject(dc, previewPen);
                    drawModel(*preview);
                    SelectObject(dc, stockPen);
                    DeleteObject(previewPen);
                }
            }
            if (draft.workPlanePicking) {
                HPEN pickPen = CreatePen(PS_DASH, 2, RGB(255, 206, 84));
                SelectObject(dc, pickPen);
                for (std::size_t index = 1; index < draft.workPlanePoints.size(); ++index) {
                    const POINT a = projectPoint(draft.workPlanePoints[index - 1]);
                    const POINT b = projectPoint(draft.workPlanePoints[index]);
                    line(dc, a.x, a.y, b.x, b.y);
                }
                if (!draft.workPlanePoints.empty() && draft.cursor) {
                    const POINT a = projectPoint(draft.workPlanePoints.back());
                    const POINT b = projectPoint(*draft.cursor);
                    line(dc, a.x, a.y, b.x, b.y);
                }
                SelectObject(dc, stockPen);
                DeleteObject(pickPen);
                // IKI NOKTALI GORUNUM YON SECIMI: iki noktanin ucunda, secilen
                // bakis yonunu gosteren ok. twoPointViewDirection = normal
                // (izleyiciye DOGRU); bakis yonu = -normal. Ok, gorunumun
                // BAKTIGI yonu gostermeli -> -normal cizilir.
                if (draft.twoPointViewDirectionActive && draft.workPlanePoints.size() >= 2) {
                    for (std::size_t i = 0; i < 2; ++i)
                        drawViewDirectionArrow(draft.workPlanePoints[i],
                                               draft.twoPointViewDirection * -1.0,
                                               RGB(80, 200, 255));
                }
            }
            if ((draft.transformCommand == TransformCommand::Trim ||
                 draft.transformCommand == TransformCommand::Extend) &&
                draft.transformPhase == TransformPhase::Destination &&
                !draft.modifierBoundaries.empty() && !draft.trimExtendPreviewSuppressed) {
                Vec3 pick{};
                std::optional<std::size_t> target;
                if (mode == EditMode::Draw2D) {
                    pick = camera.unproject2D({static_cast<double>(draft.cursorScreen.x),
                                               static_cast<double>(draft.cursorScreen.y)},
                                              width, height);
                    target = hitTestModel2D(pick, document, 10.0 / (60.0 * camera.zoom()));
                } else {
                    WorkPlane targetPlane = draft.workPlane;
                    if (!draft.modifierBoundaries.front().vertices().empty())
                        targetPlane.origin = draft.modifierBoundaries.front().vertices().front();
                    if (const auto projectedPick = camera.unprojectToPlane(
                            {static_cast<double>(draft.cursorScreen.x),
                             static_cast<double>(draft.cursorScreen.y)}, width, height, targetPlane))
                        pick = *projectedPick;
                    target = hitTestModel3D({static_cast<double>(draft.cursorScreen.x),
                                             static_cast<double>(draft.cursorScreen.y)},
                                            document, camera, width, height, 10.0);
                }
                if (target && *target < document.models().size()) {
                    HPEN previewPen = CreatePen(PS_DASH, 2, RGB(255, 206, 84));
                    SelectObject(dc, previewPen);
                    if (draft.transformCommand == TransformCommand::Trim) {
                        const auto result = mode == EditMode::View3D
                            ? trimLineOnPlane(document.models()[*target], draft.modifierBoundaries,
                                              pick, draft.workPlane)
                            : trimLine2D(document.models()[*target], draft.modifierBoundaries, pick);
                        if (result)
                            for (const auto& segment : *result) drawModel(segment);
                    } else {
                        const auto result = mode == EditMode::View3D
                            ? extendLineOnPlane(document.models()[*target], draft.modifierBoundaries,
                                                pick, draft.workPlane)
                            : extendLine2D(document.models()[*target], draft.modifierBoundaries, pick);
                        if (result) drawModel(*result);
                    }
                    SelectObject(dc, stockPen);
                    DeleteObject(previewPen);
                }
            }
            if (draft.drawingActive && draft.anchor && draft.cursor) {
                // Tam kare yolundaki cizim onizlemesinin BIREBIR aynasi:
                // ortho-eksen renkli track + arac ozel onizleme (dikdortgen,
                // daire, 3DFACE) — sadece sari duz cizgi degil.
                const POINT a = projectPoint(*draft.anchor);
                const POINT b = projectPoint(*draft.cursor);
                const COLORREF previewColor = guideAxisColor(draft.orthoAxis);
                HPEN preview = CreatePen(PS_DASH, 1, previewColor);
                SelectObject(dc, preview);
                const auto drawPreviewEdges = [&](const WireframeModel& model) {
                    for (const auto& edge : model.edges()) {
                        const POINT from = projectPoint(model.vertices()[edge.from]);
                        const POINT to = projectPoint(model.vertices()[edge.to]);
                        line(dc, from.x, from.y, to.x, to.y);
                    }
                };
                if (draft.tool == DrawTool::Face3D) {
                    for (std::size_t index = 1; index < draft.facePoints.size(); ++index) {
                        const POINT from = projectPoint(draft.facePoints[index - 1]);
                        const POINT to = projectPoint(draft.facePoints[index]);
                        line(dc, from.x, from.y, to.x, to.y);
                    }
                    const POINT from = projectPoint(draft.facePoints.empty() ? *draft.anchor
                                                                             : draft.facePoints.back());
                    line(dc, from.x, from.y, b.x, b.y);
                    if (draft.facePoints.size() == 3) {
                        const POINT first = projectPoint(draft.facePoints.front());
                        line(dc, b.x, b.y, first.x, first.y);
                    }
                } else if (draft.tool == DrawTool::Rectangle) {
                    if (mode == EditMode::View3D)
                        drawPreviewEdges(WireframeModel::rectangleOnPlane(draft.workPlane,
                            draft.workPlane.toPlane(*draft.anchor), draft.workPlane.toPlane(*draft.cursor)));
                    else drawPreviewEdges(WireframeModel::rectangle(*draft.anchor, *draft.cursor));
                } else if (draft.tool == DrawTool::Circle) {
                    double radius{};
                    if (mode == EditMode::View3D) {
                        const Vec2 center = draft.workPlane.toPlane(*draft.anchor);
                        const Vec2 edge = draft.workPlane.toPlane(*draft.cursor);
                        radius = std::hypot(edge.x - center.x, edge.y - center.y);
                        if (radius > 0.0)
                            drawPreviewEdges(WireframeModel::circleOnPlane(draft.workPlane, center, radius));
                    } else {
                        radius = std::hypot(draft.cursor->x - draft.anchor->x,
                                            draft.cursor->y - draft.anchor->y);
                        if (radius > 0.0) drawPreviewEdges(WireframeModel::circle(*draft.anchor, radius));
                    }
                } else {
                    line(dc, a.x, a.y, b.x, b.y);
                }
                SelectObject(dc, stockPen);
                DeleteObject(preview);
            }
   }
            const bool trimExtendTargetSelection =
                (draft.transformCommand == TransformCommand::Trim ||
                 draft.transformCommand == TransformCommand::Extend) &&
                draft.transformPhase == TransformPhase::Destination;
            const bool neutralSelection = draft.transformCommand == TransformCommand::None &&
                                          !draft.drawingActive;
            if ((neutralSelection ||
                 (draft.transformCommand != TransformCommand::None &&
                  (draft.transformPhase == TransformPhase::Selecting || trimExtendTargetSelection))) &&
                draft.selectionFirstCorner) {
                const POINT first = *draft.selectionFirstCorner;
                const POINT second = draft.cursorScreen;
                const bool crossing = second.x < first.x;
                RECT selection{std::min(first.x, second.x), std::min(first.y, second.y),
                               std::max(first.x, second.x), std::max(first.y, second.y)};
                const COLORREF color = crossing ? RGB(74, 188, 112) : RGB(54, 142, 224);
                const int selectionWidth = std::max(1L, selection.right - selection.left);
                const int selectionHeight = std::max(1L, selection.bottom - selection.top);
                HDC overlayDc = CreateCompatibleDC(dc);
                HBITMAP overlayBitmap = CreateCompatibleBitmap(dc, selectionWidth, selectionHeight);
                HGDIOBJ oldOverlayBitmap = SelectObject(overlayDc, overlayBitmap);
                RECT overlayRect{0, 0, selectionWidth, selectionHeight};
                HBRUSH overlayBrush = CreateSolidBrush(crossing ? RGB(34, 139, 74) : RGB(36, 104, 181));
                FillRect(overlayDc, &overlayRect, overlayBrush);
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 72, 0};
                AlphaBlend(dc, selection.left, selection.top, selectionWidth, selectionHeight,
                           overlayDc, 0, 0, selectionWidth, selectionHeight, blend);
                SelectObject(overlayDc, oldOverlayBitmap);
                DeleteObject(overlayBrush);
                DeleteObject(overlayBitmap);
                DeleteDC(overlayDc);
                HGDIOBJ oldSelectionBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
                HPEN border = CreatePen(crossing ? PS_DASH : PS_SOLID, 1, color);
                HGDIOBJ oldSelectionPen = SelectObject(dc, border);
                Rectangle(dc, selection.left, selection.top, selection.right, selection.bottom);
                SelectObject(dc, oldSelectionPen);
                SelectObject(dc, oldSelectionBrush);
                DeleteObject(border);
                drawText(dc, selection.left + 3, std::max(3L, selection.top - 19),
                         crossing ? L"CROSSING" : L"WINDOW", color);
            }
            if (draft.zoomWindowActive && draft.zoomWindowFirstCorner) {
                const POINT first = *draft.zoomWindowFirstCorner;
                const POINT second = draft.cursorScreen;
                RECT selection{std::min(first.x, second.x), std::min(first.y, second.y),
                               std::max(first.x, second.x), std::max(first.y, second.y)};
                const int selectionWidth = std::max(1L, selection.right - selection.left);
                const int selectionHeight = std::max(1L, selection.bottom - selection.top);
                HDC overlayDc = CreateCompatibleDC(dc);
                HBITMAP overlayBitmap = CreateCompatibleBitmap(dc, selectionWidth, selectionHeight);
                HGDIOBJ oldOverlayBitmap = SelectObject(overlayDc, overlayBitmap);
                RECT overlayRect{0, 0, selectionWidth, selectionHeight};
                HBRUSH overlayBrush = CreateSolidBrush(RGB(36, 104, 181));
                FillRect(overlayDc, &overlayRect, overlayBrush);
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 64, 0};
                AlphaBlend(dc, selection.left, selection.top, selectionWidth, selectionHeight,
                           overlayDc, 0, 0, selectionWidth, selectionHeight, blend);
                SelectObject(overlayDc, oldOverlayBitmap);
                DeleteObject(overlayBrush); DeleteObject(overlayBitmap); DeleteDC(overlayDc);
                HGDIOBJ oldSelectionBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
                HPEN border = CreatePen(PS_SOLID, 1, RGB(54, 142, 224));
                HGDIOBJ oldSelectionPen = SelectObject(dc, border);
                Rectangle(dc, selection.left, selection.top, selection.right, selection.bottom);
                SelectObject(dc, oldSelectionPen); SelectObject(dc, oldSelectionBrush); DeleteObject(border);
                drawText(dc, selection.left + 3, std::max(3L, selection.top - 19), L"ZOOM", RGB(54, 142, 224));
            }
     
        if ((motionDrafting || draft.gripMoveActive) && draft.cursor &&
            draft.snapType != SnapType::None) {
            const POINT p = projectPoint(*draft.cursor);
            // Snap turune ozel renk: tek yesil marker ayirt edilmiyordu.
            const unsigned long rgb = snapMarkerColorRgb(draft.snapType);
            HPEN snapPen = CreatePen(PS_SOLID, draft.snapMarkerPenWidth,
                RGB((rgb) & 0xFF, (rgb >> 8) & 0xFF, (rgb >> 16) & 0xFF));
            SelectObject(dc, snapPen);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            drawSnapMarkerShape(dc, p, snapMarkerSymbol(draft.snapType), draft.snapMarkerScale);
            SelectObject(dc, oldBrush);
            SelectObject(dc, stockPen);
            DeleteObject(snapPen);
            drawText(dc, p.x + 10 * draft.snapMarkerScale, p.y + 8 * draft.snapMarkerScale,
                     snapTypeLabel(draft.snapType), RGB(90, 255, 145));
        }
        // H-6: gecersizlesen tutulan snap'in SOLUK izi — yalniz gorsel,
        // etiketsiz ve ince kalemle; tiklama/hover sonucu DEGISMEZ (H-4).
        if ((motionDrafting || draft.gripMoveActive) && draft.fadingSnapPoint &&
            draft.fadingSnapType != SnapType::None) {
            const POINT fp = projectPoint(*draft.fadingSnapPoint);
            const unsigned long faded = snapMarkerFadedRgb(
                snapMarkerColorRgb(draft.fadingSnapType));
            HPEN fadePen = CreatePen(PS_SOLID, std::max(1, draft.snapMarkerPenWidth - 1),
                RGB((faded) & 0xFF, (faded >> 8) & 0xFF, (faded >> 16) & 0xFF));
            SelectObject(dc, fadePen);
            HGDIOBJ oldFadeBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            drawSnapMarkerShape(dc, fp, snapMarkerSymbol(draft.fadingSnapType),
                                draft.snapMarkerScale);
            SelectObject(dc, oldFadeBrush);
            SelectObject(dc, stockPen);
            DeleteObject(fadePen);
        }
        if (motionDrafting && draft.dynamicInputEnabled && draft.cursor &&
            !(draft.transformCommand != TransformCommand::None &&
              draft.transformPhase == TransformPhase::Selecting)) {
            wchar_t info[128]{};
            if (!draft.input.empty()) {
                std::swprintf(info, std::size(info), L"> %ls", draft.input.c_str());
            } else if (draft.anchor) {
                const double dx = draft.cursor->x - draft.anchor->x;
                const double dy = draft.cursor->y - draft.anchor->y;
                const double dz = draft.cursor->z - draft.anchor->z;
                const double angle = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
                std::swprintf(info, std::size(info), L"%.3f < %.1f°  dZ %.3f",
                              std::sqrt(dx * dx + dy * dy + dz * dz), angle, dz);
            } else {
                std::swprintf(info, std::size(info), L"X %.3f  Y %.3f  Z %.3f",
                              draft.cursor->x, draft.cursor->y, draft.cursor->z);
            }
            const int boxX = std::clamp(static_cast<int>(draft.cursorScreen.x + 18),
                                        static_cast<int>(canvas.left + 4),
                                        std::max(static_cast<int>(canvas.left + 4),
                                                 static_cast<int>(canvas.right - 190)));
            const int boxY = std::clamp(static_cast<int>(draft.cursorScreen.y + 18),
                                        static_cast<int>(canvas.top + 4),
                                        std::max(static_cast<int>(canvas.top + 4),
                                                 static_cast<int>(canvas.bottom - 30)));
            RECT inputBox{boxX, boxY, boxX + 184, boxY + 25};
            HBRUSH inputBrush = CreateSolidBrush(RGB(35, 43, 58));
            FillRect(dc, &inputBox, inputBrush); DeleteObject(inputBrush);
            FrameRect(dc, &inputBox, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
            drawText(dc, boxX + 7, boxY + 4, info,
                     draft.input.empty() ? RGB(221, 228, 241) : RGB(255, 216, 104));
        }

        // PROFIL TUTAMAGI MOVE track line: baz -> imlec (baslangic-bitis).
        if (draft.gripMoveActive) {
            const POINT from = projectPoint(draft.gripTrackFrom);
            const POINT to = projectPoint(draft.gripTrackTo);
            HPEN trackPen = CreatePen(PS_DOT, 1, trackGuideColor());
            SelectObject(dc, trackPen);
            line(dc, from.x, from.y, to.x, to.y);
            SelectObject(dc, stockPen);
            DeleteObject(trackPen);
        }
    };

    // Hızlı yol: geçerli motion tabanı VARSA ve kamera taban çekildiğinden beri
    // değişmediyse (parmak izi) temel geometriyi hiç yeniden çizme. motionOverlay
    // bayrağına güvenilmez: spurious navigasyon bayrakları (touchpad mikro
    // delta'lari vb.) hover karelerini fallback'e düşürüp FAST/FALLBACK karışımından
    // seçim vurgusunda flicker üretiyordu — karar artık gerçek kamera durumuna bağlı.
    // EK KAPI (flicker): pan/zoom/rotate SURERKEN hizli yola GIRILMEZ. Parmak izi
    // 4 noktayi TAMSAYI karsilastirir; yavas/yaklasan harekette kamera degistigi
    // halde iz ayni kalabilir ve BAYAT taban basılır -> sabit referans katmani
    // (grid/UCS/hayalet duzlem) bir kare eski konumda gorunup sonra ziplar.
    // Navigasyon kareleri artik TEK TIP (tam kare) olur.
    const POINT probe0 = projectPoint(Vec3{0.0, 0.0, 0.0});
    const POINT probe1 = projectPoint(Vec3{1.0, 0.0, 0.0});
    const POINT probe2 = projectPoint(Vec3{0.0, 1.0, 0.0});
    const POINT probe3 = projectPoint(Vec3{0.0, 0.0, 1.0});
    const bool cameraUnchanged =
        motionBaseProbe_[0].x == probe0.x && motionBaseProbe_[0].y == probe0.y &&
        motionBaseProbe_[1].x == probe1.x && motionBaseProbe_[1].y == probe1.y &&
        motionBaseProbe_[2].x == probe2.x && motionBaseProbe_[2].y == probe2.y &&
        motionBaseProbe_[3].x == probe3.x && motionBaseProbe_[3].y == probe3.y;
    if (draft.snapPreviewActive && !draft.snapOnly && !useGpuLines &&
        !draft.panning && !draft.rotating && !draft.wheelNavigating && !draft.viewCubeActive &&
        motionBaseValid_ && cameraUnchanged &&
        motionBaseWidth_ == width && motionBaseHeight_ == height) {
        if (lastMotionPath_ != 0) {
            lastMotionPath_ = 0;
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) { fprintf(diag, "FASTPATH\n"); fclose(diag); }
        }
        // Doğrudan hedefe: taban tek blit + geri bildirim — ara tampon ve
        // ikinci tam ekran kopyası gereksiz (taban zaten kırpışmasız zemin).
        BitBlt(target, 0, 0, width, height, motionBaseDc_, 0, 0, SRCCOPY);
        HDC overlayDc = dc;
        dc = target;
        drawMotionFeedback();
        dc = overlayDc;
        // GDI SINIRI DUZELTMESI: font satir 188'de yaratilip secilmisti; hizli
        // yol erken donuyordu ve font'u ne geri birakiyor ne de siliyordu ->
        // motion karesi basina 1 GDI nesnesi siziyor, ~10k kareden sonra
        // CreatePen NULL donup grid + cizgiler default SIYAH pen ile ciziliyordu
        // ("belli bir cizimden sonra kararma"). Font'u birak + sil.
        SelectObject(dc, oldFont);
        finishPerformanceSample(false);
        return;
    }

    std::vector<std::size_t> visibleModels;
    const auto spatialQueryStart = std::chrono::steady_clock::now();
    // F8: GL wireframe modunda CPU culling'i atla — 3B queryBounds yuklemi
    // HER modelin sinir kutusunu izdusurur (250k'da ~10-20ms/kare). GPU
    // off-screen cizgileri zaten klipsler. Solid/Saydam yuz stili aktifse
    // (GDI yuzleri cizer) sorgu dogruluk icin korunur.
    const bool glWireframeSkip = useGpuLines && visualStyleFaceAlpha(draft.visualStyle) == 0;
    if (glWireframeSkip) {
        visibleModels.clear();
        performance.visibleEntities = document.models().size();
    } else if (mode == EditMode::Draw2D) {
        const Vec3 topLeft = camera.unproject2D({0.0, 0.0}, width, height);
        const Vec3 bottomRight = camera.unproject2D({static_cast<double>(width),
                                                     static_cast<double>(height)}, width, height);
        visibleModels = document.query2D(
            {std::min(topLeft.x, bottomRight.x), std::min(topLeft.y, bottomRight.y), -1e100},
            {std::max(topLeft.x, bottomRight.x), std::max(topLeft.y, bottomRight.y), 1e100});
    } else {
        visibleModels = document.queryBounds([&](const Bounds3& bounds) {
            return projectedBoundsIntersectsViewport(bounds, camera, width, height);
        });
    }
    performance.spatialQueryMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - spatialQueryStart).count();
    performance.visibleEntities = glWireframeSkip
        ? document.models().size() : visibleModels.size();

    // IKI NOKTALI GORUNUS: derinlik dilimi disindakileri at (GDI yolu;
    // ikincil pencereler GL backend kullanmaz).
    if (draft.viewSlab && !glWireframeSkip) {
        const auto& allBounds = document.modelBounds();
        std::vector<std::size_t> inSlab;
        inSlab.reserve(visibleModels.size());
        for (const auto index : visibleModels)
            if (index < allBounds.size() && boundsInViewSlab(allBounds[index], *draft.viewSlab))
                inSlab.push_back(index);
        visibleModels = std::move(inSlab);
        performance.visibleEntities = visibleModels.size();
    }

    // Z-depth clipping: filter visible models to workplane range
    if (draft.depthClipEnabled && draft.resultsLoaded && draft.resultView > 0) {
        std::vector<std::size_t> clipped;
        clipped.reserve(visibleModels.size());
        for (const auto index : visibleModels) {
            if (index >= document.models().size()) continue;
            const auto& vertices = document.models()[index].vertices();
            if (vertices.size() < 2) { clipped.push_back(index); continue; }
            const Vec3 mid = (vertices.front() + vertices.back()) * 0.5;
            const Vec3 rel = mid - draft.workPlane.origin;
            const double signedDist = rel.x * draft.workPlane.normal.x +
                                      rel.y * draft.workPlane.normal.y +
                                      rel.z * draft.workPlane.normal.z;
            if (signedDist >= draft.depthClipZMin && signedDist <= draft.depthClipZMax)
                clipped.push_back(index);
        }
        visibleModels = std::move(clipped);
        performance.visibleEntities = visibleModels.size();
    }

    if (draft.interactiveNavigation) {
        if (lastMotionPath_ != 1) {
            lastMotionPath_ = 1;
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) {
                const char* reason = !motionBaseValid_ ? "NOBASE"
                    : (motionBaseWidth_ != width || motionBaseHeight_ != height)
                        ? "SIZE" : "OVERLAY";
                fprintf(diag, "FALLBACK %s %dx%d (taban %dx%d) %s%s%s%s\n", reason,
                        width, height, motionBaseWidth_, motionBaseHeight_,
                        draft.wheelNavigating ? "WHEEL " : "",
                        draft.rotating ? "ROT " : "",
                        draft.panning ? "PAN " : "",
                        draft.viewCubeActive ? "VCUBE " : "");
                fclose(diag);
            }
        }
        constexpr std::size_t interactiveModelBudget = 6'000;
        interactiveModelStride = std::max<std::size_t>(1,
            (document.models().size() + interactiveModelBudget - 1) / interactiveModelBudget);
    }
    struct ProjectedFace {
        std::vector<POINT> points;
        double depth{};
        COLORREF color{};
        COLORREF edgeColor{};
    };
    const unsigned char faceAlpha = visualStyleFaceAlpha(draft.visualStyle);
    // GL modunda yuzler GPU batch'inde cizilir (F8 mimarisi); GDI dolgusu
    // yalniz saf-GDI yolunda calisir — cift cizim ve DWM titremesi onlenir.
    if (!useGpuLines && !draft.snapOnly && faceAlpha != 0 && !draft.interactiveNavigation) {
        int gdiSolidFaceCount = 0;
        std::vector<ProjectedFace> projectedFaces;
        for (const auto index : visibleModels) {
            if (index >= document.models().size()) continue;
            const auto& model = document.models()[index];
            if (model.constructionKind() != ConstructionKind::None) continue;
            const auto& properties = document.effectiveProperties(index);
            if (!properties.visible) continue;
            for (const auto& face : model.faces()) {
                ProjectedFace projected;
                projected.points.reserve(face.size());
                for (const auto vertexIndex : face) {
                    const Vec3& vertex = model.vertices()[vertexIndex];
                    projected.points.push_back(projectPoint(vertex));
                    projected.depth += camera.viewTransform(vertex).z;
                }
                projected.depth /= static_cast<double>(face.size());
                projected.color = shadedFaceColor(properties.effectiveColor);
                projected.edgeColor = nativeColor(properties.effectiveColor);
                projectedFaces.push_back(std::move(projected));
            }
        }
        std::stable_sort(projectedFaces.begin(), projectedFaces.end(),
                         [](const ProjectedFace& left, const ProjectedFace& right) {
                             return left.depth < right.depth;
                         });
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        // I3: TEKRAR KULLANILABILIR SCRATCH — saydam yuz dolgusunda yuz basina
        // CreateCompatibleDC + CreateCompatibleBitmap + DeleteDC + DeleteObject
        // yerine kare basina TEK tahsis; yalniz daha buyuk yuz gelince yeniden
        // boyutlanir. BitBlt her yuzde guncel zemini kopyaladigindan bayat
        // icerik AlphaBlend'e girmez.
        HDC alphaScratchDc = nullptr;
        HBITMAP alphaScratchBmp = nullptr;
        HGDIOBJ alphaScratchOldBmp = nullptr;
        int alphaScratchW = 0, alphaScratchH = 0;
        const auto ensureAlphaScratch = [&](int w, int h) -> HDC {
            if (alphaScratchDc && w <= alphaScratchW && h <= alphaScratchH)
                return alphaScratchDc;
            if (alphaScratchDc) {
                SelectObject(alphaScratchDc, alphaScratchOldBmp);
                DeleteObject(alphaScratchBmp);
                DeleteDC(alphaScratchDc);
            }
            alphaScratchW = std::max(alphaScratchW, w);
            alphaScratchH = std::max(alphaScratchH, h);
            alphaScratchDc = CreateCompatibleDC(dc);
            alphaScratchBmp = CreateCompatibleBitmap(dc, alphaScratchW, alphaScratchH);
            alphaScratchOldBmp = SelectObject(alphaScratchDc, alphaScratchBmp);
            return alphaScratchDc;
        };
        for (const auto& face : projectedFaces) {
            if (face.points.size() < 3) continue;
            if (faceAlpha == 255) {
                // Yalniz dolgu: kenar kalemi ucgen sinirlarini cizer ve
                // duz yuzeylerde "mesh cizgileri" olarak gorunur (GDI
                // sorununun kok nedeni). NULL_PEN zaten secili.
                HBRUSH brush = CreateSolidBrush(face.color);
                HGDIOBJ oldBrush = SelectObject(dc, brush);
                Polygon(dc, face.points.data(), static_cast<int>(face.points.size()));
                ++performance.drawCalls;
                performance.projectedVertices += face.points.size();
                SelectObject(dc, oldBrush);
                DeleteObject(brush);
                gdiSolidFaceCount++;
                continue;
            }

            LONG left = face.points.front().x, right = left;
            LONG top = face.points.front().y, bottom = top;
            for (const auto& point : face.points) {
                left = std::min(left, point.x); right = std::max(right, point.x);
                top = std::min(top, point.y); bottom = std::max(bottom, point.y);
            }
            left = std::clamp<LONG>(left, 0, width);
            right = std::clamp<LONG>(right, 0, width);
            top = std::clamp<LONG>(top, 0, height);
            bottom = std::clamp<LONG>(bottom, 0, height);
            const int faceWidth = right - left;
            const int faceHeight = bottom - top;
            if (faceWidth <= 0 || faceHeight <= 0) continue;
            HDC overlayDc = ensureAlphaScratch(faceWidth, faceHeight);
            BitBlt(overlayDc, 0, 0, faceWidth, faceHeight, dc, left, top, SRCCOPY);
            std::vector<POINT> localPoints = face.points;
            for (auto& point : localPoints) { point.x -= left; point.y -= top; }
            HBRUSH brush = CreateSolidBrush(face.color);
            HGDIOBJ oldOverlayBrush = SelectObject(overlayDc, brush);
            HGDIOBJ oldOverlayPen = SelectObject(overlayDc, GetStockObject(NULL_PEN));
            Polygon(overlayDc, localPoints.data(), static_cast<int>(localPoints.size()));
            ++performance.drawCalls;
            performance.projectedVertices += localPoints.size();
            SelectObject(overlayDc, oldOverlayPen);
            SelectObject(overlayDc, oldOverlayBrush);
            BLENDFUNCTION blend{AC_SRC_OVER, 0, faceAlpha, 0};
            AlphaBlend(dc, left, top, faceWidth, faceHeight,
                       overlayDc, 0, 0, faceWidth, faceHeight, blend);
            DeleteObject(brush);
        }
        if (alphaScratchDc) {
            SelectObject(alphaScratchDc, alphaScratchOldBmp);
            DeleteObject(alphaScratchBmp);
            DeleteDC(alphaScratchDc);
        }
        SelectObject(dc, oldPen);
        // GDI SOLID KONTUR: GL'deki renderContourLines'in birebir GDA
        // portu — front/back yonlenme sayimiyla siluet kenarlari. GL'de
        // gorunen koyu kontur GDI'da yoktu ("ilki gdi... gdi da belirsiz").
        if (faceAlpha == 255 && gdiSolidFaceCount > 0) {
            // Sabit koyu kontur (GL ile ayni): varlik oranli koyulastirma
            // golgeli yuzlerde yetersiz kaliyordu.
            const auto darken = [](std::uint32_t, int) {
                return RGB(40, 40, 40);
            };
            for (const auto index : visibleModels) {
                if (index >= document.models().size()) continue;
                const auto& model = document.models()[index];
                if (model.constructionKind() != ConstructionKind::None) continue;
                const auto& modelProps = document.effectiveProperties(index);
                if (!modelProps.visible) continue;
                const auto& vertices = model.vertices();
                const auto& faces = model.faces();
                if (vertices.empty() || faces.empty()) continue;
                std::map<std::pair<std::size_t, std::size_t>, int> frontCount;
                std::map<std::pair<std::size_t, std::size_t>, int> backCount;
                for (const auto& face : faces) {
                    if (face.size() < 3) continue;
                    double faceReference = 0.0;
                    for (std::size_t i = 1; i + 1 < face.size(); ++i) {
                        const POINT p0 = projectPoint(vertices[face[0]]);
                        const POINT p1 = projectPoint(vertices[face[i]]);
                        const POINT p2 = projectPoint(vertices[face[i + 1]]);
                        const double area = (p1.x - p0.x) * (p2.y - p0.y) -
                                            (p1.y - p0.y) * (p2.x - p0.x);
                        if (faceReference == 0.0) faceReference = area > 0.0 ? 1.0 : -1.0;
                        const bool front = area * faceReference > 0.0;
                        const std::array<std::size_t, 3> triangle = {face[0], face[i], face[i + 1]};
                        for (std::size_t edge = 0; edge < 3; ++edge) {
                            std::size_t va = triangle[edge];
                            std::size_t vb = triangle[(edge + 1) % 3];
                            if (va > vb) std::swap(va, vb);
                            ++(front ? frontCount : backCount)[std::make_pair(va, vb)];
                        }
                    }
                }
                HPEN contourPen = CreatePen(PS_SOLID, 2,
                    darken(modelProps.effectiveColor, 45));
                HGDIOBJ oldContourPen = SelectObject(dc, contourPen);
                for (const auto& [key, count] : frontCount) {
                    if (count > 0 && backCount[key] > 0) {
                        const POINT a0 = projectPoint(vertices[key.first]);
                        const POINT b0 = projectPoint(vertices[key.second]);
                        MoveToEx(dc, a0.x, a0.y, nullptr);
                        LineTo(dc, b0.x, b0.y);
                        ++performance.drawCalls;
                    }
                }
                SelectObject(dc, oldContourPen);
                DeleteObject(contourPen);
            }
        }
    }

    // Phase 1 GPU-retained line rendering:
    // Collect models for GPU. Actual rendering happens AFTER GDI BitBlt
    // so lines appear on top of GDI-drawn background/grid/axis.
    // F8: GL batch'i onbelleklenir — kamera hareketinde (orbit/zoom/pan)
    // CPU O(n) model dolasimi YAPMAZ; yalniz document revizyonu, secim
    // kumesi veya model sayisi degistiginde yeniden kurulur. Culling yok:
    // off-screen cizgileri GPU klipsler (zaten GPU yolunun ana kazanimi).
    const std::vector<GpuModelRef>* gpuBatchPtr = nullptr;
    // SECIM IMI: batch'in GPU'ya YENIDEN YUKLENMESI icin gerekli. Eskiden yalniz
    // belge revizyonu anahtar idi; secim degisince CPU batch'i yesil renkle
    // yeniden kuruluyor ama arka uc ayni revizyonu gorup yuklemeyi atliyordu
    // (secim vurgusu gorunmuyordu, ancak bir islem revizyonu artirinca yesil
    // cikiyordu — kullanici geri bildirimi).
    std::size_t selectionSig = draft.selectedModels.size();
    for (const auto index : draft.selectedModels) {
        selectionSig ^= index * 2654435761u;
    }
    if (!draft.snapOnly && useGpuLines) {
        const std::uint64_t revision = document.revision();
        const std::size_t modelCount = document.models().size();
        const mm::WireframeModel* const dataPtr =
            modelCount ? document.models().data() : nullptr;
        if (!cachedGpuBatchValid_ || revision != cachedGpuRevision_ ||
            selectionSig != cachedGpuSelectionSig_ || modelCount != cachedGpuModelCount_ ||
            dataPtr != cachedGpuData_) {
            // PROFILLI KAYNAK CIZGILERI GIZLE: ayni eksende bir kati varsa
            // cizgi artik cizilmez (kati kendi eksenini tasir; cizgi yalniz
            // giris aracidir — eski dosyalardan kalan sarI "extra cizgiler").
            std::vector<std::pair<Vec3, Vec3>> solidAxes;
            for (std::size_t index = 0; index < modelCount; ++index) {
                const auto& m = document.models()[index];
                if (m.faces().empty() || m.properties().profileName.empty()) continue;
                solidAxes.emplace_back(
                    Vec3{m.properties().axisFromX, m.properties().axisFromY, m.properties().axisFromZ},
                    Vec3{m.properties().axisToX, m.properties().axisToY, m.properties().axisToZ});
            }
            const auto isHiddenSourceLine = [&](const mm::WireframeModel& m) {
                if (m.vertices().size() != 2 || m.edges().size() != 1 ||
                    m.properties().profileName.empty() || solidAxes.empty())
                    return false;
                const Vec3 lf = m.vertices()[0];
                const Vec3 lt = m.vertices()[1];
                for (const auto& [af, at] : solidAxes) {
                    const bool fwd = std::abs(lf.x - af.x) < 1e-6 && std::abs(lf.y - af.y) < 1e-6 &&
                        std::abs(lf.z - af.z) < 1e-6 && std::abs(lt.x - at.x) < 1e-6 &&
                        std::abs(lt.y - at.y) < 1e-6 && std::abs(lt.z - at.z) < 1e-6;
                    const bool rev = std::abs(lf.x - at.x) < 1e-6 && std::abs(lf.y - at.y) < 1e-6 &&
                        std::abs(lf.z - at.z) < 1e-6 && std::abs(lt.x - af.x) < 1e-6 &&
                        std::abs(lt.y - af.y) < 1e-6 && std::abs(lt.z - af.z) < 1e-6;
                    if (fwd || rev) return true;
                }
                return false;
            };
            cachedGpuBatch_.clear();
            cachedGpuBatch_.reserve(modelCount);
            for (std::size_t index = 0; index < modelCount; ++index) {
                const auto& model = document.models()[index];
                if (model.edges().empty()) continue;
                if (isHiddenSourceLine(model)) continue; // katinin eksen cizgisi
                // KONSTRUKSIYON NESNELERI GL batch'ine GIRMEZ — ayri GDI
                // overlay pass'inde cizilir (derinlik-dogru degil, P0 sinirlama).
                if (model.constructionKind() != ConstructionKind::None) continue;
                // Secili modeller artik GL batch'te YER ALIR: eskiden
                // dislandiklarindan Solid stilde yuzleri hicbir katmanda
                // cizilmiyor, secilen katı "kayboluyordu". Yesil secim
                // vurgusu GDI tarafinda uste cizilmeye devam eder.
                const auto properties = document.effectiveProperties(index);
                if (!properties.visible) continue;
                // SECIM VURGUSU GPU'da: secili modelin ETKIN rengi vurgu rengine
                // cevrilir. Eskiden her karede GDI ustune 3px kalin kalemle TUM
                // geometri yeniden ciziliyordu (secim varken cizim ~5 kat
                // yavasliyordu); artik GPU batch'i tasiyor, per-frame CPU maliyeti yok.
                const std::uint32_t batchColor =
                    isSelected(index) ? kGpuSelectionHighlight : properties.effectiveColor;
                cachedGpuBatch_.push_back(GpuModelRef{index, &model, batchColor});
            }
            cachedGpuRevision_ = revision;
            cachedGpuSelectionSig_ = selectionSig;
            cachedGpuModelCount_ = modelCount;
            cachedGpuData_ = dataPtr;
            cachedGpuBatchValid_ = true;
        }
        gpuBatchPtr = &cachedGpuBatch_;
    }

    // I5: kalemler Renderer omru boyunca onbelleklenir (cachedEntityPens_) —
    // kare basina yeniden CreatePen/DeleteObject yapilmaz.
    const auto entityPen = [&](const EntityProperties& properties) {
        const PenKey key{properties.effectiveColor, properties.effectiveLineWeight,
                         properties.effectiveLineType,
                         static_cast<int>(std::round(properties.lineTypeScale * 1000.0))};
        if (const auto found = cachedEntityPens_.find(key); found != cachedEntityPens_.end())
            return found->second;
        HPEN pen = createEntityPen(properties);
        cachedEntityPens_.emplace(key, pen);
        return pen;
    };
    if (!draft.snapOnly) {
    for (std::size_t visibleIndex = 0; visibleIndex < visibleModels.size(); ++visibleIndex) {
        const auto index = visibleModels[visibleIndex];
        // Statik secimde secili objeler tabana NORMAL renkte cizilir; vurgu
        // katmani ustlerine yesil cizer ve snapshot yesil halini tabana gomer
        // (hover kareleri saf blit olur). Transform aktifken secili objeler
        // tabana hic girmesin — hayalet onizleme kendi basina cizilir.
        if (index >= document.models().size() ||
            (isSelected(index) && draft.transformCommand != TransformCommand::None))
            continue;
        const auto& model = document.models()[index];
        // KONSTRUKSIYON NESNELERI ayri pass'te cizilir (yari saydam duzlem,
        // eksenler); taban dongusunde cift cizim olmasin.
        if (model.constructionKind() != ConstructionKind::None) continue;
        const auto& properties = document.effectiveProperties(index);
        if (!properties.visible) continue;
        // SOLID: kenarlar HICBIR backend'de cizilmez (GL yuz+siluet, GDI
        // yuz dolgusu). GDI'da drawModel butun tel kafesi (arka kenarlar
        // dahil) cizdigi icin "gizli cizgiler" ortaya cikiyordu — piksel
        // kaniti: 297k duz (51,103,206) GDI dolgusu + 15k tam renk cizgi.
        // HiddenLine kenarlari GL'de cizilir; GDI'da da cizilir (ucuz
        // fallback — derinlik ayiklamasi olmadan ama kenarli gorunum).
        if (draft.visualStyle == VisualStyle::Solid &&
            !draft.interactiveNavigation && !model.faces().empty()) continue;
        if (draft.visualStyle == VisualStyle::HiddenLine &&
            !draft.interactiveNavigation && !model.faces().empty() && useGpuLines) continue;
        // F7: GL modunda modeller yalniz GPU'da cizilir — GDI pass yalniz
        // arka plan/grid/eksen/feedback. Hizalama delta=0.0 ile kanitli,
        // siyah canvas gizli pencere ile cozuldu; skip guvenle geri doner.
        if (useGpuLines) continue;
        if (draft.interactiveNavigation) {
            const bool representative = index % interactiveModelStride == 0 ||
                                        model.vertices().size() >= 1'000;
            if (!representative) continue;
        }
        // Ekran-boyutu LOD: zoom-out'ta minik görünen objeler tek piksel
        // işaret olarak çizilir, görünmez boyuttakiler atlanır — büyük
        // çizimlerde tam kare maliyeti ekrandaki detaya bağlı kalır.
        if (!draft.interactiveNavigation && model.faces().empty() && !model.isPointEntity()) {
            const Bounds3& bounds = document.modelBounds()[index];
            const POINT cornerA = projectPoint(bounds.minimum);
            const POINT cornerB = projectPoint(bounds.maximum);
            const double screenSize = std::max(
                std::abs(static_cast<double>(cornerB.x - cornerA.x)),
                std::abs(static_cast<double>(cornerB.y - cornerA.y)));
            if (screenSize < 0.5) { ++performance.renderedEntities; continue; }
            if (screenSize < 1.5) {
                SetPixel(dc, (cornerA.x + cornerB.x) / 2, (cornerA.y + cornerB.y) / 2,
                         properties.effectiveColor);
                ++performance.renderedEntities;
                continue;
            }
        }
        SelectObject(dc, entityPen(properties));
        drawModel(model);
        ++performance.renderedEntities;
    }
    SelectObject(dc, stockPen);
    } // !draft.snapOnly

    // GL blend'i model gecisinin hemen sonrasina tasindi: buradan itibaren
    // cizilen her sey (secim vurgusu, transform hayaletleri, track line,
    // snap marker, dinamik giris) GL model katmaninin UZERINE biner —
    // aksi halde blend feedback'i orter ve OSNAP isaretleri kaybolurdu.
    if (useGpuLines) {
        glBackend->renderBatchToDc(
            gpuBatchPtr ? *gpuBatchPtr : emptyGpuBatch_, camera, width, height, dc,
            mode == EditMode::Draw2D, document.revision(), faceAlpha,
            draft.visualStyle == VisualStyle::HiddenLine, selectionSig);
        performance.drawCalls += glBackend->drawCallsPerFrame();
        // GL modunda grid + eksenler referans katmani olarak kompozitin
        // USTUNE cizilir. SOLID istisnasi: Tekla model gorunumunde grid
        // yoktur (alttan tagan cizgiler kafa karistirmasin); UCS eksen
        // oklari yine cizilir.
        drawGridAndAxes(dc);
        {
            static int gridTopDiag = 0;
            if (gridTopDiag++ < 3) {
                FILE* diag = fopen("model-maker-render.log", "a");
                if (diag) { fprintf(diag, "GRIDTOP drawn (GL ust katman)\n"); fclose(diag); }
            }
        }
    }

    // NOKTALAR: point objeleri (tek tepe, kenar yok) — GDI model loop'u GL
    // modunda atlar (F7), GL line batch'i de kenarsiz modelleri cizmez. Bu
    // pass her iki modda da GL kompozitinin USTUNE ekran-uzayi X isareti
    // cizer; boylece Divide/DXF point objeleri gorunur ve snap'lenebilir.
    if (!draft.snapOnly && !draft.interactiveNavigation) {
        for (std::size_t index = 0; index < document.models().size(); ++index) {
            const auto& model = document.models()[index];
            if (!model.isPointEntity() || model.vertices().empty()) continue;
            // KONSTRUKSIYON NOKTASI ayri pass'te cizilir (farkli renk).
            if (model.constructionKind() != ConstructionKind::None) continue;
            if (draft.viewSlab) {
                const Vec3 p = model.vertices().front();
                if (!boundsInViewSlab(Bounds3{p, p}, *draft.viewSlab)) continue;
            }
            const auto& properties = document.effectiveProperties(index);
            if (!properties.visible) continue;
            const POINT p = projectPoint(model.vertices().front());
            HPEN pen = createEntityPen(properties);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            constexpr int r = 4;
            line(dc, p.x - r, p.y - r, p.x + r, p.y + r);
            line(dc, p.x - r, p.y + r, p.x + r, p.y - r);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
            ++performance.renderedEntities;
        }
    }

    // KONSTRUKSIYON KATMANI: normal (interaktif olmayan) tam karede burada;
    // interaktif/hizli karelerde drawMotionFeedback icinden cizilir.
    if (!draft.snapOnly && !draft.interactiveNavigation) {
        drawConstruction();
        drawCutPlanes();
        drawComponentGlyphs();
        drawWeldGlyphs();
    }

    // RHINO TARZI GUMBALL: tasima tutamaclari — GL kompozitinin ustune,
    // ekran-olcekli. Oklar eksen boyunca, kareler duzlem icinde tasir.
    if (draft.gumballVisible && !draft.interactiveNavigation && draft.gumballWorldSize > 1e-9) {
        const Vec3 go = draft.gumballOrigin;
        const double gl = draft.gumballWorldSize;
        const POINT gc = projectPoint(go);
        const int hover = draft.gumballHover;
        const bool threeD = draft.gumball3D;
        const Vec3 gaxis[3] = {draft.gumballAxisX, draft.gumballAxisY, draft.gumballAxisZ};
        const COLORREF gcol[3] = {RGB(210, 40, 40), RGB(20, 140, 55), RGB(35, 90, 215)};
        const COLORREF ghot[3] = {RGB(235, 70, 70), RGB(35, 170, 75), RGB(65, 120, 240)};
        const COLORREF gfill[3] = {RGB(244, 157, 157), RGB(151, 218, 168), RGB(153, 190, 246)};
        const COLORREF gfillHot[3] = {RGB(255, 185, 185), RGB(180, 240, 195), RGB(181, 210, 255)};
        const int planeA[3] = {0, 1, 2}, planeB[3] = {1, 2, 0}, planeH[3] = {3, 4, 5};
        const int planeNormal[3] = {2, 0, 1}; // XY=Z blue, YZ=X red, ZX=Y green.
        const double gps = 0.32 * gl;
        for (int k = 0; k < (threeD ? 3 : 1); ++k) {
            const bool hot = (hover == planeH[k]);
            const POINT p1 = projectPoint(go + gaxis[planeA[k]] * gps);
            const POINT p2 = projectPoint(go + gaxis[planeA[k]] * gps + gaxis[planeB[k]] * gps);
            const POINT p3 = projectPoint(go + gaxis[planeB[k]] * gps);
            const int normal = planeNormal[k];
            HPEN border = CreatePen(PS_SOLID, hot ? 3 : 2, hot ? ghot[normal] : gcol[normal]);
            HBRUSH fill = CreateSolidBrush(hot ? gfillHot[normal] : gfill[normal]);
            HGDIOBJ oldB = SelectObject(dc, fill);
            HGDIOBJ oldP = SelectObject(dc, border);
            POINT quad[4] = {gc, p1, p2, p3};
            Polygon(dc, quad, 4);
            SelectObject(dc, oldP);
            SelectObject(dc, oldB);
            DeleteObject(border);
            DeleteObject(fill);
        }
        // DONUSME YAYLARI (rotasyon): eksene dik duzlemde ~0.80L yaricap.
        {
            const double rr = 0.80 * gl;
            constexpr int segs = 64;
            for (int i = 0; i < (threeD ? 3 : 2); ++i) {
                const bool hot = (hover == 7 + i);
                const Vec3 u = gaxis[(i + 1) % 3], v = gaxis[(i + 2) % 3];
                HPEN pen = CreatePen(PS_SOLID, hot ? 4 : 3, hot ? ghot[i] : gcol[i]);
                HGDIOBJ oldP = SelectObject(dc, pen);
                POINT pts[segs + 1];
                for (int s = 0; s < segs; ++s) {
                    const double a = 6.283185307179586 * s / segs;
                    pts[s] = projectPoint(go + u * (rr * std::cos(a)) + v * (rr * std::sin(a)));
                }
                pts[segs] = pts[0]; // Polyline does not close the last segment itself.
                Polyline(dc, pts, segs + 1);
                SelectObject(dc, oldP);
                DeleteObject(pen);
            }
        }
        for (int i = 0; i < (threeD ? 3 : 2); ++i) {
            const bool hot = (hover == i);
            HPEN pen = CreatePen(PS_SOLID, hot ? 5 : 3, hot ? ghot[i] : gcol[i]);
            HGDIOBJ oldP = SelectObject(dc, pen);
            const POINT tip = projectPoint(go + gaxis[i] * gl);
            line(dc, gc.x, gc.y, tip.x, tip.y);
            const double dx = static_cast<double>(tip.x - gc.x);
            const double dy = static_cast<double>(tip.y - gc.y);
            const double len = std::sqrt(dx * dx + dy * dy);
            if (len > 8.0) {
                const double ux = dx / len, uy = dy / len;
                const double ah = 12.0, aw = 6.0;
                const double bx = tip.x - ux * ah, by = tip.y - uy * ah;
                line(dc, tip.x, tip.y, static_cast<int>(bx - uy * aw), static_cast<int>(by + ux * aw));
                line(dc, tip.x, tip.y, static_cast<int>(bx + uy * aw), static_cast<int>(by - ux * aw));
            }
            SelectObject(dc, oldP);
            DeleteObject(pen);
        }
        // OLCEK tutamaclari: eksende 0.55L'de kucuk dolu kare (axis scale).
        {
            const double sd = 0.55 * gl;
            for (int i = 0; i < (threeD ? 3 : 2); ++i) {
                const bool hot = (hover == 10 + i);
                const POINT p = projectPoint(go + gaxis[i] * sd);
                HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
                HBRUSH br = CreateSolidBrush(hot ? ghot[i] : gcol[i]);
                HGDIOBJ oldB = SelectObject(dc, br);
                HGDIOBJ oldP = SelectObject(dc, pen);
                Rectangle(dc, p.x - 4, p.y - 4, p.x + 5, p.y + 5);
                SelectObject(dc, oldP);
                SelectObject(dc, oldB);
                DeleteObject(pen);
                DeleteObject(br);
            }
        }
        // MERKEZ: dis halka = serbest tasima (camera duzlemi), ic kare = tek
        // bicim olcekleme. Ikisi ayri tutamac (hit-test onceligi:Uniform sonra Center).
        {
            const bool hotCenter = (hover == 6);
            const bool hotUniform = (hover == 13);
            HPEN ringPen = CreatePen(PS_SOLID, hotCenter ? 4 : 3,
                                     hotCenter ? RGB(255, 190, 30) : RGB(90, 90, 90));
            HGDIOBJ oldP = SelectObject(dc, ringPen);
            HGDIOBJ oldB = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Ellipse(dc, gc.x - 11, gc.y - 11, gc.x + 12, gc.y + 12);
            SelectObject(dc, oldB);
            SelectObject(dc, oldP);
            DeleteObject(ringPen);
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            HBRUSH br = CreateSolidBrush(hotUniform ? RGB(255, 190, 30) : RGB(60, 60, 60));
            oldB = SelectObject(dc, br);
            oldP = SelectObject(dc, pen);
            Rectangle(dc, gc.x - 4, gc.y - 4, gc.x + 5, gc.y + 5);
            SelectObject(dc, oldP);
            SelectObject(dc, oldB);
            DeleteObject(pen);
            DeleteObject(br);
        }
        ++performance.drawCalls;
    }

    // COMPONENT GUMBALL: secili component sembolunde transform gumball YERINE
    // tek "duzenle" butonu (component parametre diyalogu acar). Glyph anchor'inin
    // sag-ustunde ekran-sabit offsetle cizilir; hover'da parlar.
    if (draft.componentGumballVisible && !draft.interactiveNavigation) {
        const POINT g0 = projectPoint(draft.componentGumballOrigin);
        const POINT c{g0.x + kComponentGumballOffsetX, g0.y + kComponentGumballOffsetY};
        const bool hot = draft.componentGumballHover;
        const int r = kComponentGumballRadiusPx;
        const COLORREF fill = hot ? RGB(255, 176, 48) : RGB(232, 140, 30);
        const COLORREF rimC = hot ? RGB(70, 44, 6) : RGB(120, 78, 12);
        HPEN border = CreatePen(PS_SOLID, hot ? 4 : 3, rimC);
        HBRUSH body = CreateSolidBrush(fill);
        const HGDIOBJ oldB = SelectObject(dc, body);
        const HGDIOBJ oldP = SelectObject(dc, border);
        Ellipse(dc, c.x - r, c.y - r, c.x + r + 1, c.y + r + 1);
        // Iç "dişli" işareti: beyaz göbek + 4 diş (tanınabilir "özellikler" butonu).
        HBRUSH hub = CreateSolidBrush(RGB(255, 255, 255));
        SelectObject(dc, hub);
        SelectObject(dc, GetStockObject(NULL_PEN));
        const int ir = std::max(3, r - 6);
        Ellipse(dc, c.x - ir, c.y - ir, c.x + ir + 1, c.y + ir + 1);
        const int ts = 3;
        Rectangle(dc, c.x - 1, c.y - r - 1, c.x + 2, c.y - r + ts); // üst diş
        Rectangle(dc, c.x - 1, c.y + r - ts, c.x + 2, c.y + r + 1); // alt diş
        Rectangle(dc, c.x - r - 1, c.y - 1, c.x - r + ts, c.y + 2); // sol diş
        Rectangle(dc, c.x + r - ts, c.y - 1, c.x + r + 1, c.y + 2); // sağ diş
        DeleteObject(hub);
        SelectObject(dc, oldP);
        SelectObject(dc, oldB);
        DeleteObject(border);
        DeleteObject(body);
        ++performance.drawCalls;
    }

    if (!draft.interactiveNavigation) {
        if (!draft.selectedModels.empty() && !useGpuLines) {
            // NOT (performans): GL modunda secim vurgusu GPU batch'inde RENK
            // olarak tasinir (kGpuSelectionHighlight). Bu GDI pass'i yalniz saf
            // GDI yolunda calisir — eskiden her karede secili geometri 3px
            // kalemle bastan ciziliyor, secim varken cizim ~5 kat yavasliyordu.
            // Secili profilli kaynak cizgileri gizle: ayni eksende kati varsa
            // yesil tel kafes "extra cizgi" olarak gorunmez.
            std::vector<std::pair<Vec3, Vec3>> selSolidAxes;
            for (const auto index : draft.selectedModels) {
                if (index >= document.models().size()) continue;
                const auto& m = document.models()[index];
                if (m.faces().empty() || m.properties().profileName.empty()) continue;
                selSolidAxes.emplace_back(
                    Vec3{m.properties().axisFromX, m.properties().axisFromY, m.properties().axisFromZ},
                    Vec3{m.properties().axisToX, m.properties().axisToY, m.properties().axisToZ});
            }
            const auto selHiddenSource = [&](std::size_t index) {
                if (index >= document.models().size() || selSolidAxes.empty()) return false;
                const auto& m = document.models()[index];
                if (m.vertices().size() != 2 || m.edges().size() != 1 ||
                    m.properties().profileName.empty())
                    return false;
                const Vec3 lf = m.vertices()[0];
                const Vec3 lt = m.vertices()[1];
                for (const auto& [af, at] : selSolidAxes) {
                    const bool fwd = std::abs(lf.x - af.x) < 1e-6 && std::abs(lf.y - af.y) < 1e-6 &&
                        std::abs(lf.z - af.z) < 1e-6 && std::abs(lt.x - at.x) < 1e-6 &&
                        std::abs(lt.y - at.y) < 1e-6 && std::abs(lt.z - at.z) < 1e-6;
                    const bool rev = std::abs(lf.x - at.x) < 1e-6 && std::abs(lf.y - at.y) < 1e-6 &&
                        std::abs(lf.z - at.z) < 1e-6 && std::abs(lt.x - af.x) < 1e-6 &&
                        std::abs(lt.y - af.y) < 1e-6 && std::abs(lt.z - af.z) < 1e-6;
                    if (fwd || rev) return true;
                }
                return false;
            };
            HPEN selectedPen = CreatePen(PS_SOLID, 3, RGB(90, 255, 145));
            SelectObject(dc, selectedPen);
            for (const auto index : draft.selectedModels) {
                if (document.modelIsEditable(index) && !selHiddenSource(index) && inViewSlab(index)) {
                    drawModel(document.models()[index]);
                    ++performance.renderedEntities;
                }
            }
            SelectObject(dc, stockPen);
            DeleteObject(selectedPen);
        }

        // HOVER (kati/profil): imlecin altindaki normal model beyaz konturla
        // vurgulanir — verb-noun kesmede profil adiminda secilebilir hedefi
        // gosterir. Konstrüksiyon hover'i drawConstruction icinde ele alinir.
        if (draft.hoverModel && *draft.hoverModel < document.models().size()) {
            const auto& hm = document.models()[*draft.hoverModel];
            if (hm.constructionKind() == ConstructionKind::None &&
                !isSelected(*draft.hoverModel) && document.modelIsEditable(*draft.hoverModel) &&
                inViewSlab(*draft.hoverModel) &&
                document.effectiveProperties(*draft.hoverModel).visible &&
                !hm.faces().empty()) {
                HPEN hoverPen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
                SelectObject(dc, hoverPen);
                drawModel(hm);
                SelectObject(dc, stockPen);
                DeleteObject(hoverPen);
                ++performance.renderedEntities;
            }
        }
        drawHoverFaceFill();

        // PROFIL UC TUTAMAKLARI (grip edit): yalniz SECILI profilli katilarin
        // iki ucuna sari (from) ve mor (to) tutamak cizilir (kullanici istegi:
        // noktalar sadece seciliyken gorunur). View3D'de; tabana gomulur.
        // GORUNUS DILIMI (plan / iki noktali gorunus) pencerelerinde de cizilir:
        // eskiden `!draft.viewSlab` kosulu bu pencerelerde tutamaklari TAMAMEN
        // gizliyordu ("plan gorunusunde tasima noktalari gozukmuyor"). Dilim
        // DISINDAKI secili katilar o pencerede gorunmedigi icin tutamaklari da
        // cizilmez (aksi halde bos alanda asili tutamaklar olusurdu).
        if (mode == EditMode::View3D && !draft.snapOnly) {
            const auto& gripBounds = document.modelBounds();
            for (const std::size_t gi : draft.selectedModels) {
                if (gi >= document.models().size()) continue;
                const auto& gm = document.models()[gi];
                if (gm.faces().empty() || gm.properties().profileName.empty()) continue;
                if (draft.viewSlab && (gi >= gripBounds.size() ||
                                       !boundsInViewSlab(gripBounds[gi], *draft.viewSlab)))
                    continue;
                const Vec3 gfrom{gm.properties().axisFromX, gm.properties().axisFromY,
                                  gm.properties().axisFromZ};
                const Vec3 gto{gm.properties().axisToX, gm.properties().axisToY,
                               gm.properties().axisToZ};
                // Tutamaklar KESIT MERKEZINDE (eksen ucu degil): Top/Bottom
                // ankrajli profilde eksen basligin ustunde kalir.
                const POINT pf = projectPoint(mm::memberEndCenter(gm, false));
                const POINT pt = projectPoint(mm::memberEndCenter(gm, true));
                const bool isActive =
                    draft.activeGripSolid && *draft.activeGripSolid == gi;
                // COKLU SECIM: secili noktalar YESIL ve buyuk cizilir; hangi
                // noktalarin toplu tasinacagi bir bakista gorunur.
                const bool fromSelected = gripIsSelected(draft.selectedGrips, GripRef{gi, false});
                const bool toSelected = gripIsSelected(draft.selectedGrips, GripRef{gi, true});
                drawGripMarker(dc, pf.x, pf.y,
                               fromSelected ? RGB(60, 220, 110) : RGB(255, 206, 84),
                               (isActive && !draft.activeGripEndIsTo) || fromSelected);
                drawGripMarker(dc, pt.x, pt.y,
                               toSelected ? RGB(60, 220, 110) : RGB(170, 90, 220),
                               (isActive && draft.activeGripEndIsTo) || toSelected);
            }
        }

        // Snapshot vurgudan SONRA: statik secim yesil haliyle tabana gomulur —
        // hover motion kareleri taban blit + yalniz imlec katmani olur, secili
        // objeler her karede yeniden cizilmez (per-frame maliyet ve flicker yok).
        if (!draft.snapOnly && !useGpuLines) {
            ensureMotionBase(target, width, height);
            BitBlt(motionBaseDc_, 0, 0, width, height, dc, 0, 0, SRCCOPY);
            motionBaseValid_ = true;
            // Kamera parmak izi: taban yalniz bu kamera altinda kullanilabilir.
            motionBaseProbe_[0] = projectPoint(Vec3{0.0, 0.0, 0.0});
            motionBaseProbe_[1] = projectPoint(Vec3{1.0, 0.0, 0.0});
            motionBaseProbe_[2] = projectPoint(Vec3{0.0, 1.0, 0.0});
            motionBaseProbe_[3] = projectPoint(Vec3{0.0, 0.0, 1.0});
        }

        const bool trimExtendTargetSelection =
        (draft.transformCommand == TransformCommand::Trim ||
         draft.transformCommand == TransformCommand::Extend) &&
        draft.transformPhase == TransformPhase::Destination;
    const bool neutralSelection = draft.transformCommand == TransformCommand::None &&
                                  !draft.drawingActive;
    if ((neutralSelection ||
         (draft.transformCommand != TransformCommand::None &&
          (draft.transformPhase == TransformPhase::Selecting || trimExtendTargetSelection))) &&
        draft.selectionFirstCorner) {
        const POINT first = *draft.selectionFirstCorner;
        const POINT second = draft.cursorScreen;
        const bool crossing = second.x < first.x;
        RECT selection{std::min(first.x, second.x), std::min(first.y, second.y),
                       std::max(first.x, second.x), std::max(first.y, second.y)};
        const COLORREF color = crossing ? RGB(74, 188, 112) : RGB(54, 142, 224);
        const int selectionWidth = std::max(1L, selection.right - selection.left);
        const int selectionHeight = std::max(1L, selection.bottom - selection.top);
        HDC overlayDc = CreateCompatibleDC(dc);
        HBITMAP overlayBitmap = CreateCompatibleBitmap(dc, selectionWidth, selectionHeight);
        HGDIOBJ oldOverlayBitmap = SelectObject(overlayDc, overlayBitmap);
        RECT overlayRect{0, 0, selectionWidth, selectionHeight};
        HBRUSH overlayBrush = CreateSolidBrush(crossing ? RGB(34, 139, 74) : RGB(36, 104, 181));
        FillRect(overlayDc, &overlayRect, overlayBrush);
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 72, 0};
        AlphaBlend(dc, selection.left, selection.top, selectionWidth, selectionHeight,
                   overlayDc, 0, 0, selectionWidth, selectionHeight, blend);
        SelectObject(overlayDc, oldOverlayBitmap);
        DeleteObject(overlayBrush);
        DeleteObject(overlayBitmap);
        DeleteDC(overlayDc);
        HGDIOBJ oldSelectionBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        HPEN border = CreatePen(crossing ? PS_DASH : PS_SOLID, 1, color);
        HGDIOBJ oldSelectionPen = SelectObject(dc, border);
        Rectangle(dc, selection.left, selection.top, selection.right, selection.bottom);
        SelectObject(dc, oldSelectionPen);
        SelectObject(dc, oldSelectionBrush);
        DeleteObject(border);
        drawText(dc, selection.left + 3, std::max(3L, selection.top - 19),
                 crossing ? L"CROSSING" : L"WINDOW", color);
    }

    // KONTROL NOKTASI PENCERE SECIMI (Alt+surukleme): model secim penceresinden
    // ayri renk (yesil) — kullanici nokta secimi mi nesne secimi mi yaptigini
    // karistirmasin.
    if (draft.gripSelectionFirstCorner) {
        const POINT first = *draft.gripSelectionFirstCorner;
        const POINT second = draft.cursorScreen;
        RECT sel{std::min(first.x, second.x), std::min(first.y, second.y),
                 std::max(first.x, second.x), std::max(first.y, second.y)};
        HPEN border = CreatePen(PS_DASH, 1, RGB(40, 200, 100));
        HGDIOBJ oldPen = SelectObject(dc, border);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, sel.left, sel.top, sel.right, sel.bottom);
        SelectObject(dc, oldPen); SelectObject(dc, oldBrush);
        DeleteObject(border);
        drawText(dc, sel.left + 3, std::max(3L, sel.top - 19), L"KONTROL NOKTASI",
                 RGB(40, 200, 100));
    }

    // Draw node window selection rectangle
    if (draft.nodeConstraintsVisible && draft.nodeSelectionFirstCorner) {
        const POINT first = *draft.nodeSelectionFirstCorner;
        const POINT second = draft.cursorScreen;
        RECT sel{std::min(first.x, second.x), std::min(first.y, second.y),
                 std::max(first.x, second.x), std::max(first.y, second.y)};
        HPEN border = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
        HGDIOBJ oldPen = SelectObject(dc, border);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, sel.left, sel.top, sel.right, sel.bottom);
        SelectObject(dc, oldPen); SelectObject(dc, oldBrush);
        DeleteObject(border);
    }

    if (draft.zoomWindowActive && draft.zoomWindowFirstCorner) {
        const POINT first = *draft.zoomWindowFirstCorner;
        const POINT second = draft.cursorScreen;
        RECT selection{std::min(first.x, second.x), std::min(first.y, second.y),
                       std::max(first.x, second.x), std::max(first.y, second.y)};
        const int selectionWidth = std::max(1L, selection.right - selection.left);
        const int selectionHeight = std::max(1L, selection.bottom - selection.top);
        HDC overlayDc = CreateCompatibleDC(dc);
        HBITMAP overlayBitmap = CreateCompatibleBitmap(dc, selectionWidth, selectionHeight);
        HGDIOBJ oldOverlayBitmap = SelectObject(overlayDc, overlayBitmap);
        RECT overlayRect{0, 0, selectionWidth, selectionHeight};
        HBRUSH overlayBrush = CreateSolidBrush(RGB(36, 104, 181));
        FillRect(overlayDc, &overlayRect, overlayBrush);
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 64, 0};
        AlphaBlend(dc, selection.left, selection.top, selectionWidth, selectionHeight,
                   overlayDc, 0, 0, selectionWidth, selectionHeight, blend);
        SelectObject(overlayDc, oldOverlayBitmap);
        DeleteObject(overlayBrush); DeleteObject(overlayBitmap); DeleteDC(overlayDc);
        HGDIOBJ oldSelectionBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        HPEN border = CreatePen(PS_SOLID, 1, RGB(54, 142, 224));
        HGDIOBJ oldSelectionPen = SelectObject(dc, border);
        Rectangle(dc, selection.left, selection.top, selection.right, selection.bottom);
        SelectObject(dc, oldSelectionPen); SelectObject(dc, oldSelectionBrush); DeleteObject(border);
        drawText(dc, selection.left + 3, std::max(3L, selection.top - 19),
                 L"ZOOM WINDOW", RGB(54, 142, 224));
    }

    // PROFIL TUTAMAGI MOVE track line (tam kare): baz -> imlec (baslangic-bitis).
    if (draft.gripMoveActive) {
        const POINT gripFrom = projectPoint(draft.gripTrackFrom);
        const POINT gripTo = projectPoint(draft.gripTrackTo);
        HPEN gripTrackPen = CreatePen(PS_DOT, 1, trackGuideColor());
        SelectObject(dc, gripTrackPen);
        line(dc, gripFrom.x, gripFrom.y, gripTo.x, gripTo.y);
        SelectObject(dc, stockPen);
        DeleteObject(gripTrackPen);
    }

    if (draft.transformCommand != TransformCommand::None &&
        draft.transformPhase == TransformPhase::Destination && draft.transformBase && draft.cursor) {
        const POINT basePoint = projectPoint(*draft.transformBase);
        const POINT destinationPoint = projectPoint(*draft.cursor);
        const COLORREF trackerColor = guideAxisColor(draft.orthoAxis);
        HPEN trackerPen = CreatePen(PS_DOT, 1, trackerColor);
        SelectObject(dc, trackerPen);
        line(dc, basePoint.x, basePoint.y, destinationPoint.x, destinationPoint.y);
        SelectObject(dc, stockPen);
        DeleteObject(trackerPen);

        HPEN transformPreview = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
        SelectObject(dc, transformPreview);
        for (const auto index : draft.selectedModels) {
            if (index >= document.models().size()) continue;
            if (draft.transformCommand == TransformCommand::Mirror) {
                const auto preview = mode == EditMode::View3D
                    ? mirrorModelOnPlane(document.models()[index], *draft.transformBase,
                                         *draft.cursor, draft.workPlane)
                    : mirrorModel2D(document.models()[index], *draft.transformBase, *draft.cursor);
                if (preview) drawModel(*preview);
            } else if (draft.transformCommand == TransformCommand::LinearArray && draft.arrayItemCount) {
                for (const auto& preview : linearArray2D(document.models()[index], *draft.arrayItemCount,
                                                         *draft.cursor - *draft.transformBase))
                    drawModel(preview);
            } else if (draft.transformCommand == TransformCommand::Rotate) {
                constexpr double pi = 3.14159265358979323846;
                const double angleDeg = std::atan2(draft.cursor->y - draft.transformBase->y,
                                                   draft.cursor->x - draft.transformBase->x) * 180.0 / pi;
                const auto preview = mode == EditMode::View3D
                    ? rotateModelOnPlane(document.models()[index], *draft.transformBase, angleDeg, draft.workPlane)
                    : rotateModel2D(document.models()[index], *draft.transformBase, angleDeg);
                if (preview) drawModel(*preview);
            } else if (draft.transformCommand == TransformCommand::Rotate3D && draft.rotateAxis) {
                constexpr double pi = 3.14159265358979323846;
                const Vec3 axisDir = *draft.rotateAxis - *draft.transformBase;
                if (axisDir.x * axisDir.x + axisDir.y * axisDir.y + axisDir.z * axisDir.z > 1e-12) {
                    const double angleDeg = std::atan2(draft.cursor->y - draft.transformBase->y,
                                                       draft.cursor->x - draft.transformBase->x) * 180.0 / pi;
                    const auto preview = rotateModelAroundAxis(document.models()[index],
                                                               *draft.transformBase, axisDir, angleDeg);
                    if (preview) drawModel(*preview);
                }
            } else {
                drawModel(document.models()[index], *draft.cursor - *draft.transformBase);
            }
        }
        SelectObject(dc, stockPen);
        DeleteObject(transformPreview);
    }

    // Draw node constraints — always visible when they exist
    if (draft.nodeConstraints && !draft.nodeConstraints->empty() &&
        draft.displayFilter.isVisible(DisplayCategory::Supports)) {
        for (const auto& [key, constraint] : *draft.nodeConstraints) {
            Vec3 pt{};
            if (std::sscanf(key.c_str(), "%lf,%lf,%lf", &pt.x, &pt.y, &pt.z) != 3) continue;
            const auto projected = projectPoint(pt);
            const int px = projected.x;
            const int py = projected.y;
            if (px < 0 || px > client.right || py < 0 || py > client.bottom) continue;
            const bool selected = draft.selectedNodeKeys && draft.selectedNodeKeys->count(key);
            COLORREF color;
            int radius;
            if (selected) { color = RGB(255, 206, 84); radius = 7; }
            else if (constraint.isFixed()) { color = RGB(235, 82, 96); radius = 6; }
            else if (constraint.isPinned()) { color = RGB(72, 211, 121); radius = 5; }
            else { color = RGB(78, 148, 255); radius = 4; }
            HPEN nodePen = CreatePen(PS_SOLID, selected ? 3 : 2, color);
            HBRUSH nodeBrush = selected ? (HBRUSH)GetStockObject(NULL_BRUSH) : CreateSolidBrush(color);
            const HGDIOBJ oldNodePen = SelectObject(dc, nodePen);
            const HGDIOBJ oldNodeBrush = SelectObject(dc, nodeBrush);
            Ellipse(dc, px - radius, py - radius, px + radius, py + radius);
            // Once eski nesneleri geri sec, SONRA sil — DC'ye secili nesne
            // silinirse DeleteObject sessizce basarisiz olur ve GDI nesnesi
            // sizar (node basina frame basina 1 pen + 1 brush).
            SelectObject(dc, oldNodeBrush);
            SelectObject(dc, oldNodePen);
            DeleteObject(nodePen);
            if (!selected) DeleteObject(nodeBrush);
        }
    }

    // Draw beam load arrows
    if (draft.beamLoads && !draft.beamLoads->empty() &&
        draft.displayFilter.isVisible(DisplayCategory::Loads)) {
        for (const auto& [entityId, load] : *draft.beamLoads) {
            if (load.wY == 0.0 && load.wZ == 0.0) continue;
            // Kimlik -> guncel indeks (indeks KALICI degildir).
            const auto loadIndex = document.indexOfEntity(entityId);
            if (!loadIndex || *loadIndex >= document.models().size()) continue;
            const auto& m = document.models()[*loadIndex];
            if (m.vertices().size() != 2) continue;
            const POINT p1 = projectPoint(m.vertices()[0]);
            const POINT p2 = projectPoint(m.vertices()[1]);
            const double len = std::hypot(p2.x - p1.x, p2.y - p1.y);
            if (len < 1.0) continue;
            const int steps = std::max(1, static_cast<int>(len / 25.0));
            const double w = load.wY + load.wZ; // total load magnitude for arrow size
            const double arrowLen = std::clamp(std::abs(w) * 3.0, 6.0, 20.0);
            HPEN loadPen = CreatePen(PS_SOLID, 2, w > 0 ? RGB(235, 82, 96) : RGB(72, 211, 121));
            const HGDIOBJ oldLoadPen = SelectObject(dc, loadPen);
            for (int i = 0; i <= steps; ++i) {
                const double t = (steps == 0) ? 0.5 : static_cast<double>(i) / steps;
                const int cx = static_cast<int>(p1.x + (p2.x - p1.x) * t);
                const int cy = static_cast<int>(p1.y + (p2.y - p1.y) * t);
                MoveToEx(dc, cx, cy, NULL);
                LineTo(dc, cx, cy + static_cast<int>(arrowLen));
            }
            SelectObject(dc, oldLoadPen);
            DeleteObject(loadPen);
        }
    }

    if (draft.transformCommand == TransformCommand::PolarArray &&
        draft.transformPhase == TransformPhase::BasePoint && draft.arrayItemCount && draft.cursor) {
        HPEN previewPen = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
        SelectObject(dc, previewPen);
        for (const auto index : draft.selectedModels) {
            if (index >= document.models().size()) continue;
            const auto previews = mode == EditMode::View3D
                ? polarArrayOnPlane(document.models()[index], *draft.arrayItemCount,
                                    *draft.cursor, draft.workPlane)
                : polarArray2D(document.models()[index], *draft.arrayItemCount, *draft.cursor);
            for (const auto& preview : previews)
                drawModel(preview);
        }
        SelectObject(dc, stockPen);
        DeleteObject(previewPen);
    }

    if ((draft.transformCommand == TransformCommand::Trim ||
         draft.transformCommand == TransformCommand::Extend) &&
        draft.transformPhase == TransformPhase::Destination && !draft.modifierBoundaries.empty() &&
        !draft.trimExtendPreviewSuppressed) {
        // Sınır çizgileri yeşil vurgu ile üstten çizilmez: vurgu, kesilen
        // bölgeden geçtiği için sonuç "eski çizgi hâlâ duruyor" gibi
        // okunuyordu. Sınırlar zaten temel geçişte kendi rengiyle çiziliyor.

        Vec3 pick{};
        std::optional<std::size_t> target;
        if (mode == EditMode::Draw2D) {
            pick = camera.unproject2D({static_cast<double>(draft.cursorScreen.x),
                                       static_cast<double>(draft.cursorScreen.y)}, width, height);
            target = hitTestModel2D(pick, document, 10.0 / (60.0 * camera.zoom()));
        } else {
            WorkPlane targetPlane = draft.workPlane;
            if (!draft.modifierBoundaries.front().vertices().empty())
                targetPlane.origin = draft.modifierBoundaries.front().vertices().front();
            if (const auto projectedPick = camera.unprojectToPlane(
                    {static_cast<double>(draft.cursorScreen.x), static_cast<double>(draft.cursorScreen.y)},
                    width, height, targetPlane))
                pick = *projectedPick;
            target = hitTestModel3D({static_cast<double>(draft.cursorScreen.x),
                                     static_cast<double>(draft.cursorScreen.y)},
                                    document, camera, width, height, 10.0);
        }
        if (target && *target < document.models().size()) {
            HPEN previewPen = CreatePen(PS_DASH, 2, RGB(255, 206, 84));
            SelectObject(dc, previewPen);
            if (draft.transformCommand == TransformCommand::Trim) {
                const auto result = mode == EditMode::View3D
                    ? trimLineOnPlane(document.models()[*target], draft.modifierBoundaries,
                                      pick, draft.workPlane)
                    : trimLine2D(document.models()[*target], draft.modifierBoundaries, pick);
                if (result)
                    for (const auto& segment : *result) drawModel(segment);
            } else {
                const auto result = mode == EditMode::View3D
                    ? extendLineOnPlane(document.models()[*target], draft.modifierBoundaries,
                                        pick, draft.workPlane)
                    : extendLine2D(document.models()[*target], draft.modifierBoundaries, pick);
                if (result) drawModel(*result);
            }
            SelectObject(dc, stockPen);
            DeleteObject(previewPen);
        }
    }

    if (draft.transformCommand == TransformCommand::Fillet && draft.filletFirstPick &&
        draft.selectedModels.size() == 1 && draft.selectedModels.front() < document.models().size()) {
        std::optional<Vec3> pick;
        std::optional<std::size_t> target;
        if (mode == EditMode::Draw2D) {
            pick = camera.unproject2D({static_cast<double>(draft.cursorScreen.x),
                                       static_cast<double>(draft.cursorScreen.y)}, width, height);
            target = hitTestModel2D(*pick, document, 10.0 / (60.0 * camera.zoom()));
        } else {
            pick = camera.unprojectToPlane({static_cast<double>(draft.cursorScreen.x),
                                            static_cast<double>(draft.cursorScreen.y)},
                                           width, height, draft.workPlane);
            target = hitTestModel3D({static_cast<double>(draft.cursorScreen.x),
                                     static_cast<double>(draft.cursorScreen.y)},
                                    document, camera, width, height, 10.0);
        }
        if (pick && target && *target != draft.selectedModels.front() &&
            *target < document.models().size()) {
            const auto result = filletLinesOnPlane(
                document.models()[draft.selectedModels.front()], *draft.filletFirstPick,
                document.models()[*target], *pick, draft.filletRadius, draft.workPlane);
            if (result) {
                HPEN previewPen = CreatePen(PS_DASH, 2, RGB(255, 206, 84));
                SelectObject(dc, previewPen);
                drawModel(result->first);
                drawModel(result->second);
                drawModel(result->arc);
                SelectObject(dc, stockPen);
                DeleteObject(previewPen);
            }
        }
    }

    if (draft.transformCommand == TransformCommand::Offset &&
        draft.transformPhase == TransformPhase::Destination && draft.offsetDistance && draft.cursor &&
        draft.selectedModels.size() == 1 && draft.selectedModels.front() < document.models().size()) {
        const auto preview = mode == EditMode::View3D
            ? offsetModelOnPlane(document.models()[draft.selectedModels.front()],
                                 *draft.offsetDistance, *draft.cursor, draft.workPlane)
            : offsetModel2D(document.models()[draft.selectedModels.front()],
                            *draft.offsetDistance, *draft.cursor);
        if (preview) {
            HPEN previewPen = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
            SelectObject(dc, previewPen);
            drawModel(*preview);
            SelectObject(dc, stockPen);
            DeleteObject(previewPen);
        }
    }

    if (draft.workPlanePicking) {
        HPEN pickPen = CreatePen(PS_DASH, 2, RGB(255, 206, 84));
        SelectObject(dc, pickPen);
        for (std::size_t index = 1; index < draft.workPlanePoints.size(); ++index) {
            const POINT a = projectPoint(draft.workPlanePoints[index - 1]);
            const POINT b = projectPoint(draft.workPlanePoints[index]);
            line(dc, a.x, a.y, b.x, b.y);
        }
        if (!draft.workPlanePoints.empty() && draft.cursor) {
            const POINT a = projectPoint(draft.workPlanePoints.back());
            const POINT b = projectPoint(*draft.cursor);
            line(dc, a.x, a.y, b.x, b.y);
        }
        SelectObject(dc, stockPen);
        DeleteObject(pickPen);
        if (draft.twoPointViewDirectionActive && draft.workPlanePoints.size() >= 2) {
            for (std::size_t i = 0; i < 2; ++i)
                drawViewDirectionArrow(draft.workPlanePoints[i],
                                       draft.twoPointViewDirection * -1.0,
                                       RGB(80, 200, 255));
        }
        for (std::size_t index = 0; index < draft.workPlanePoints.size(); ++index) {
            const POINT point = projectPoint(draft.workPlanePoints[index]);
            HBRUSH marker = CreateSolidBrush(RGB(255, 206, 84));
            HGDIOBJ oldMarker = SelectObject(dc, marker);
            Ellipse(dc, point.x - 5, point.y - 5, point.x + 6, point.y + 6);
            SelectObject(dc, oldMarker);
            DeleteObject(marker);
            const std::wstring label = std::to_wstring(index + 1);
            drawText(dc, point.x + 8, point.y - 14, label.c_str(), RGB(255, 206, 84));
        }
    }

    const bool drafting = commandShowsSnapFeedback(
        draft.drawingActive, draft.workPlanePicking, draft.transformCommand, draft.transformPhase,
        draft.arrayItemCount.has_value(), draft.offsetDistance.has_value());

    if ((drafting || draft.gripMoveActive) && draft.polarTrackingEnabled &&
        !draft.temporaryTrackingPoints.empty()) {
        const COLORREF trackingColor = trackGuideColor();
        HPEN trackingPen = CreatePen(PS_DOT, 1, trackingColor);
        SelectObject(dc, trackingPen);
        for (const auto& guide : draft.temporaryTrackingGuides) {
            const POINT from = projectPoint(guide.from);
            const POINT to = projectPoint(guide.to);
            line(dc, from.x, from.y, to.x, to.y);
        }
        SelectObject(dc, stockPen);
        DeleteObject(trackingPen);

        HPEN tempPen = CreatePen(PS_SOLID, 2, RGB(255, 110, 220));
        SelectObject(dc, tempPen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        for (std::size_t index = 0; index < draft.temporaryTrackingPoints.size(); ++index) {
            const POINT point = projectPoint(draft.temporaryTrackingPoints[index]);
            line(dc, point.x - 5, point.y - 5, point.x + 5, point.y + 5);
            line(dc, point.x - 5, point.y + 5, point.x + 5, point.y - 5);
            Ellipse(dc, point.x - 7, point.y - 7, point.x + 8, point.y + 8);
            const std::wstring label = L"TP" + std::to_wstring(index + 1);
            drawText(dc, point.x + 9, point.y - 18, label.c_str(), RGB(255, 110, 220));
        }
        SelectObject(dc, oldBrush);
        SelectObject(dc, stockPen);
        DeleteObject(tempPen);

        HPEN derivedPen = CreatePen(PS_SOLID, 1, trackingColor);
        SelectObject(dc, derivedPen);
        for (const auto& derived : draft.temporaryDerivedPoints) {
            const POINT point = projectPoint(derived);
            POINT diamond[5]{{point.x, point.y - 5}, {point.x + 5, point.y},
                             {point.x, point.y + 5}, {point.x - 5, point.y},
                             {point.x, point.y - 5}};
            Polyline(dc, diamond, 5);
        }
        SelectObject(dc, stockPen);
        DeleteObject(derivedPen);

        // DIKME ayagi: iki izleme noktasinin tanimladigi dogruya imlecin dikme
        // ayagi. Snap isaretiyle ayni renk (camgobegi) + sag aci glifi, boylece
        // "dik nokta" oldugu bir bakista anlasilir.
        if (!draft.temporaryPerpendicularPoints.empty()) {
            const COLORREF perpendicularColor = RGB(44, 225, 225);
            HPEN perpendicularPen = CreatePen(PS_SOLID, 2, perpendicularColor);
            SelectObject(dc, perpendicularPen);
            HGDIOBJ oldPerpendicularBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            for (const auto& foot : draft.temporaryPerpendicularPoints) {
                const POINT point = projectPoint(foot);
                line(dc, point.x - 8, point.y + 8, point.x - 8, point.y);
                line(dc, point.x - 8, point.y, point.x + 8, point.y);
                line(dc, point.x - 8, point.y + 8, point.x + 8, point.y + 8);
                line(dc, point.x + 8, point.y + 8, point.x + 8, point.y);
                drawText(dc, point.x + 11, point.y + 2, L"PERP", perpendicularColor);
            }
            SelectObject(dc, oldPerpendicularBrush);
            SelectObject(dc, stockPen);
            DeleteObject(perpendicularPen);
        }
    }

    if (draft.polarTrackingEnabled && draft.polarTrackingLocked &&
        !draft.temporaryTrackingLocked && draft.cursor) {
        std::optional<Vec3> polarAnchor = draft.transformPhase == TransformPhase::Destination
            ? draft.transformBase : draft.anchor;
        if (!polarAnchor && draft.workPlanePicking && !draft.workPlanePoints.empty())
            polarAnchor = draft.workPlanePoints.back();
        if (draft.gripMoveActive) polarAnchor = draft.gripTrackFrom;
        if (polarAnchor) {
            const POINT from = projectPoint(*polarAnchor);
            const POINT through = projectPoint(*draft.cursor);
            const double dx = static_cast<double>(through.x - from.x);
            const double dy = static_cast<double>(through.y - from.y);
            const double length = std::hypot(dx, dy);
            if (length > 0.5) {
                const double extension = static_cast<double>(std::max(width, height));
                const POINT to{through.x + static_cast<LONG>(dx * extension / length),
                               through.y + static_cast<LONG>(dy * extension / length)};
                HPEN polarPen = CreatePen(PS_DOT, 1, trackGuideColor());
                SelectObject(dc, polarPen);
                line(dc, from.x, from.y, to.x, to.y);
                SelectObject(dc, stockPen);
                DeleteObject(polarPen);
                drawText(dc, through.x + 12, through.y - 22, L"POLAR 90°", trackGuideColor());
            }
        }
    }

    // 3B ORTHO: dunya X/Y/Z eksen guide'lari — aktif eksen dolu cizgi,
    // digerleri noktali. Renkler: X=kirmizi, Y=yesil, Z=mavi.
    if (draft.orthoEnabled && mode == EditMode::View3D &&
        (draft.anchor || draft.gripMoveActive) && draft.cursor) {
        const Vec3 guideOrigin = draft.gripMoveActive ? draft.gripTrackFrom : *draft.anchor;
        const POINT origin = projectPoint(guideOrigin);
        const auto axisGuideDir = [&](const Vec3& axis) {
            const POINT end = projectPoint(guideOrigin + axis);
            double dx = static_cast<double>(end.x - origin.x);
            double dy = static_cast<double>(end.y - origin.y);
            const double len = std::hypot(dx, dy);
            if (len < 1e-6) return POINT{0, 0};
            dx /= len; dy /= len;
            return POINT{static_cast<LONG>(dx * 100000.0), static_cast<LONG>(dy * 100000.0)};
        };
        const auto drawAxisGuide = [&](const Vec3& axis, COLORREF color, bool active) {
            const POINT dir = axisGuideDir(axis);
            if (dir.x == 0 && dir.y == 0) return; // eksen ekranda bir nokta
            HPEN guidePen = CreatePen(active ? PS_SOLID : PS_DOT, active ? 2 : 1, color);
            SelectObject(dc, guidePen);
            line(dc, origin.x - dir.x, origin.y - dir.y, origin.x + dir.x, origin.y + dir.y);
            SelectObject(dc, stockPen);
            DeleteObject(guidePen);
        };
        drawAxisGuide({1.0, 0.0, 0.0}, guideAxisColor(OrthoAxis::X), draft.orthoAxis == OrthoAxis::X);
        drawAxisGuide({0.0, 1.0, 0.0}, guideAxisColor(OrthoAxis::Y), draft.orthoAxis == OrthoAxis::Y);
        drawAxisGuide({0.0, 0.0, 1.0}, guideAxisColor(OrthoAxis::Z), draft.orthoAxis == OrthoAxis::Z);
    }

    // Ortho acik ama henuz eksen kilitlenmemisken sari onizleme cizme —
    // guide'lar uc ekseni gosterir, renk yalniz kilitli eksenin rengidir.
    const bool orthoGuideUnlocked = draft.orthoEnabled && draft.orthoAxis == OrthoAxis::None;
    if (drafting && draft.anchor && draft.cursor && !orthoGuideUnlocked) {
        const POINT a = projectPoint(*draft.anchor);
        const POINT b = projectPoint(*draft.cursor);
        const COLORREF previewColor = guideAxisColor(draft.orthoAxis);
        HPEN preview = CreatePen(PS_DASH, 1, previewColor);
        SelectObject(dc, preview);
        const auto drawPreviewModel = [&](const WireframeModel& model) {
            for (const auto& edge : model.edges()) {
                const POINT from = projectPoint(model.vertices()[edge.from]);
                const POINT to = projectPoint(model.vertices()[edge.to]);
                line(dc, from.x, from.y, to.x, to.y);
            }
        };
        if (draft.tool == DrawTool::Face3D) {
            for (std::size_t index = 1; index < draft.facePoints.size(); ++index) {
                const POINT from = projectPoint(draft.facePoints[index - 1]);
                const POINT to = projectPoint(draft.facePoints[index]);
                line(dc, from.x, from.y, to.x, to.y);
            }
            const POINT from = projectPoint(draft.facePoints.empty() ? *draft.anchor
                                                                     : draft.facePoints.back());
            line(dc, from.x, from.y, b.x, b.y);
            if (draft.facePoints.size() == 3) {
                const POINT first = projectPoint(draft.facePoints.front());
                line(dc, b.x, b.y, first.x, first.y);
            }
        } else if (draft.tool == DrawTool::Rectangle) {
            if (mode == EditMode::View3D)
                drawPreviewModel(WireframeModel::rectangleOnPlane(draft.workPlane,
                    draft.workPlane.toPlane(*draft.anchor), draft.workPlane.toPlane(*draft.cursor)));
            else drawPreviewModel(WireframeModel::rectangle(*draft.anchor, *draft.cursor));
        } else if (draft.tool == DrawTool::Circle) {
            double radius{};
            if (mode == EditMode::View3D) {
                const Vec2 center = draft.workPlane.toPlane(*draft.anchor);
                const Vec2 edge = draft.workPlane.toPlane(*draft.cursor);
                radius = std::hypot(edge.x - center.x, edge.y - center.y);
                if (radius > 0.0)
                    drawPreviewModel(WireframeModel::circleOnPlane(draft.workPlane, center, radius));
            } else {
                radius = std::hypot(draft.cursor->x - draft.anchor->x,
                                    draft.cursor->y - draft.anchor->y);
                if (radius > 0.0) drawPreviewModel(WireframeModel::circle(*draft.anchor, radius));
            }
        } else {
            line(dc, a.x, a.y, b.x, b.y);
        }
        SelectObject(dc, stockPen);
        DeleteObject(preview);
    }

    if (drafting && draft.cursor && draft.snapType != SnapType::None) {
        const POINT p = projectPoint(*draft.cursor);
        HPEN snapPen = CreatePen(PS_SOLID, draft.snapMarkerPenWidth, RGB(90, 255, 145));
        SelectObject(dc, snapPen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        drawSnapMarkerShape(dc, p, snapMarkerSymbol(draft.snapType), draft.snapMarkerScale);
        SelectObject(dc, oldBrush);
        SelectObject(dc, stockPen);
        DeleteObject(snapPen);
        drawText(dc, p.x + 10 * draft.snapMarkerScale, p.y + 8 * draft.snapMarkerScale,
                 snapTypeLabel(draft.snapType), RGB(90, 255, 145));
    }

    if (!draft.snapOnly) {

    if (drafting && draft.dynamicInputEnabled && draft.cursor &&
        !(draft.transformCommand != TransformCommand::None && draft.transformPhase == TransformPhase::Selecting)) {
        wchar_t info[128]{};
        if (!draft.input.empty()) {
            std::swprintf(info, std::size(info), L"> %ls", draft.input.c_str());
        } else if (draft.anchor) {
            const double dx = draft.cursor->x - draft.anchor->x;
            const double dy = draft.cursor->y - draft.anchor->y;
            const double dz = draft.cursor->z - draft.anchor->z;
            const double angle = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
            std::swprintf(info, std::size(info), L"%.3f < %.1f°  dZ %.3f",
                          std::sqrt(dx * dx + dy * dy + dz * dz), angle, dz);
        } else {
            std::swprintf(info, std::size(info), L"X %.3f  Y %.3f  Z %.3f",
                          draft.cursor->x, draft.cursor->y, draft.cursor->z);
        }
        const int boxX = std::clamp(static_cast<int>(draft.cursorScreen.x + 18), static_cast<int>(canvas.left + 4),
                                    std::max(static_cast<int>(canvas.left + 4), static_cast<int>(canvas.right - 190)));
        const int boxY = std::clamp(static_cast<int>(draft.cursorScreen.y + 18), static_cast<int>(canvas.top + 4),
                                    std::max(static_cast<int>(canvas.top + 4), static_cast<int>(canvas.bottom - 30)));
        RECT inputBox{boxX, boxY, boxX + 184, boxY + 25};
        HBRUSH inputBrush = CreateSolidBrush(RGB(35, 43, 58));
        FillRect(dc, &inputBox, inputBrush); DeleteObject(inputBrush);
        FrameRect(dc, &inputBox, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        drawText(dc, boxX + 7, boxY + 4, info, draft.input.empty() ? RGB(221, 228, 241) : RGB(255, 216, 104));
    }


    if (draft.resultsLoaded && draft.resultView > 0 && draft.nodeDisplacements && draft.elementForces &&
        draft.nodeDisplacements->size() > 0 && draft.resultView <= 6) {
        const auto& nodeDisp = *draft.nodeDisplacements;
        const auto& elemForce = *draft.elementForces;
        const double userScale = draft.resultScale;

        // Determine force type index: 1=Deformed, 2=My, 3=Mz, 4=N, 5=Vy, 6=Vz
        int forceOffset = 0; // 0=N, 1=Vy, 2=Vz, 4=Mz, 5=My (localForce order)
        if (draft.resultView == 2) forceOffset = 5; // My
        else if (draft.resultView == 3) forceOffset = 4; // Mz
        else if (draft.resultView == 4) forceOffset = 0; // N
        else if (draft.resultView == 5) forceOffset = 1; // Vy
        else if (draft.resultView == 6) forceOffset = 2; // Vz

        // First pass: find max absolute value for normalization
        double maxVal = 0.0;
        std::vector<std::pair<double,double>> elemValues;
        elemValues.reserve(visibleModels.size());
        std::vector<POINT> elemScreen[2]; // just reuse later
        for (const auto index : visibleModels) {
            if (index >= document.models().size()) { elemValues.push_back({0,0}); continue; }
            const auto& model = document.models()[index];
            const auto& vertices = model.vertices();
            if (vertices.size() != 2 || draft.resultView == 1) { elemValues.push_back({0,0}); continue; }
            const std::size_t fi = index < elemForce.size() / 12 ? index * 12 : static_cast<std::size_t>(-1);
            if (fi >= elemForce.size()) { elemValues.push_back({0,0}); continue; }
            double f1 = elemForce[fi + forceOffset];
            double f2 = elemForce[fi + forceOffset + 6];
            elemValues.push_back({f1, f2});
            maxVal = std::max(maxVal, std::max(std::abs(f1), std::abs(f2)));
        }
        if (maxVal < 1e-30) {
            // no significant forces — skip drawing (no SelectObject needed since we haven't selected)
        } else {
            const COLORREF baseColor =
                draft.resultView == 1 ? RGB(90,255,145) :
                draft.resultView == 2 || draft.resultView == 3 ? RGB(235,82,96) :
                draft.resultView == 4 ? RGB(78,148,255) :
                RGB(255,206,84);
            const COLORREF fillColor =
                draft.resultView == 1 ? RGB(36,102,58) :
                draft.resultView == 2 || draft.resultView == 3 ? RGB(94,33,38) :
                draft.resultView == 4 ? RGB(31,59,102) :
                RGB(102,82,34);
            HPEN resultPen = CreatePen(PS_SOLID, 2, baseColor);
            SelectObject(dc, resultPen);
            // Scale factor: normalize so max = ~40 pixels offset
            const double pixelScale = 40.0 / maxVal * userScale;

            for (std::size_t vi = 0; vi < visibleModels.size(); ++vi) {
                const auto index = visibleModels[vi];
                if (index >= document.models().size()) continue;
                const auto& model = document.models()[index];
                const auto& vertices = model.vertices();
                if (vertices.size() < 2) continue;

                // Z-depth clipping relative to workplane
                if (draft.depthClipEnabled) {
                    const Vec3 mid = (vertices.front() + vertices.back()) * 0.5;
                    const Vec3 rel = mid - draft.workPlane.origin;
                    const double signedDist = rel.x * draft.workPlane.normal.x +
                                              rel.y * draft.workPlane.normal.y +
                                              rel.z * draft.workPlane.normal.z;
                    if (signedDist < draft.depthClipZMin || signedDist > draft.depthClipZMax)
                        continue;
                }

                if (draft.resultView == 1) {
                    // Deformed shape — still line-based for clarity
                    Vec3 pt0 = vertices[0];
                    if (vi < nodeDisp.size()) pt0 = pt0 + nodeDisp[vi] * (userScale * 100.0);
                    const POINT from = projectPoint(pt0);
                    for (std::size_t vi2 = 1; vi2 < vertices.size(); ++vi2) {
                        Vec3 pt = vertices[vi2];
                        if (vi2 < nodeDisp.size()) pt = pt + nodeDisp[vi2] * (userScale * 100.0);
                        const POINT to = projectPoint(pt);
                        line(dc, from.x, from.y, to.x, to.y);
                    }
                    continue;
                }

                const auto [f1, f2] = vi < elemValues.size() ? elemValues[vi] : std::pair{0.0, 0.0};
                if (vertices.size() != 2) continue;

                const POINT p1 = projectPoint(vertices[0]);
                const POINT p2 = projectPoint(vertices[1]);
                const double lenX = static_cast<double>(p2.x - p1.x);
                const double lenY = static_cast<double>(p2.y - p1.y);
                const double length = std::hypot(lenX, lenY);
                if (length < 2.0) continue;
                const double ux = lenX / length, uy = lenY / length;
                const double px = -uy, py = ux; // perpendicular

                const double off1 = f1 * pixelScale;
                const double off2 = f2 * pixelScale;
                const POINT q1{static_cast<LONG>(p1.x + px * off1), static_cast<LONG>(p1.y + py * off1)};
                const POINT q2{static_cast<LONG>(p2.x + px * off2), static_cast<LONG>(p2.y + py * off2)};

                // filled polygon: original line + diagram line
                POINT poly[4] = {p1, p2, q2, q1};
                HBRUSH fillBrush = CreateSolidBrush(fillColor);
                HGDIOBJ oldBrush = SelectObject(dc, fillBrush);
                Polygon(dc, poly, 4);
                SelectObject(dc, oldBrush);
                DeleteObject(fillBrush);
                // border on diagram side only
                line(dc, q1.x, q1.y, q2.x, q2.y);
            }
            SelectObject(dc, stockPen);
            DeleteObject(resultPen);
        }
    }

    if (draft.performanceOverlayEnabled) {
        const auto& stats = performanceTracker_.latest();
        RECT panel{12, 12, 302, 222};
        HBRUSH panelBrush = CreateSolidBrush(RGB(20, 27, 37));
        FillRect(dc, &panel, panelBrush);
        DeleteObject(panelBrush);
        HPEN panelPen = CreatePen(PS_SOLID, 1, RGB(74, 91, 112));
        HGDIOBJ oldPanelPen = SelectObject(dc, panelPen);
        HGDIOBJ oldPanelBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, panel.left, panel.top, panel.right, panel.bottom);
        SelectObject(dc, oldPanelBrush);
        SelectObject(dc, oldPanelPen);
        DeleteObject(panelPen);

        drawText(dc, 24, 22, L"PERFORMANCE  [F11]", RGB(90, 205, 255));
        wchar_t value[128]{};
        int y = 46;
        const auto metric = [&](const wchar_t* format, auto... arguments) {
            std::swprintf(value, std::size(value), format, arguments...);
            drawText(dc, 24, y, value, RGB(225, 232, 241));
            y += 19;
        };
        metric(L"Paint FPS: %.1f", stats.framesPerSecond);
        metric(L"CPU Frame: %.3f ms", stats.cpuFrameMilliseconds);
        metric(L"Spatial Query: %.3f ms", stats.spatialQueryMilliseconds);
        metric(L"Entities: %zu total / %zu visible", stats.totalEntities, stats.visibleEntities);
        metric(L"Rendered: %zu   Culled: %zu", stats.renderedEntities, stats.culledEntities);
        metric(L"GDI Geometry Calls: %zu", stats.drawCalls);
        metric(L"Projected Vertices: %zu", stats.projectedVertices);
        metric(L"Tracked Buffer Growths: %zu", stats.frameBufferGrowths);
        if (glBackend && glBackend->isHardwareAccelerated()) {
            metric(L"GL Draw Calls: %zu   Lines: %zu", glBackend->drawCallsPerFrame(),
                   glBackend->renderedLineCount());
            metric(L"GL Upload: %zu KB   Rebuilds: %zu",
                   glBackend->bufferUploadBytes() / 1024,
                   glBackend->bufferRebuildCount());
        } else {
            drawText(dc, 24, y, L"GPU Frame / Upload: N/A (GDI)", RGB(160, 174, 191));
        }
    }
    }
    } // !draft.snapOnly (dynamic input + perf overlay)

    // İnteraktif karelerde komut geri bildirimi: büyük çizimlerde temel
    // geometri seyrek/kaba çizilirken seçim vurgusu, trim/extend önizlemesi
    // ve çizim lastik bandı yine de görünür — akıcılık + canlı geri bildirim.
    if (draft.interactiveNavigation && !draft.snapOnly) {
        drawMotionFeedback();
        /* Eski satır içi geri bildirim bloğu lambda'ya taşındı — bu kalan
           kısım ölü kod; derleyiciyi sessiz tutmak için koşul false. */
        if (false) {
        const bool feedbackActive = draft.transformCommand != TransformCommand::None ||
                                    !draft.selectedModels.empty() ||
                                    (draft.drawingActive && draft.anchor && draft.cursor);
        if (feedbackActive) {
            if (!draft.selectedModels.empty()) {
                // Kaynak eksen cizgileri (profilli + ayni eksende kati) gizle.
                std::vector<std::pair<Vec3, Vec3>> fbAxes;
                for (std::size_t i = 0; i < document.models().size(); ++i) {
                    const auto& m = document.models()[i];
                    if (m.faces().empty() || m.properties().profileName.empty()) continue;
                    fbAxes.emplace_back(
                        Vec3{m.properties().axisFromX, m.properties().axisFromY, m.properties().axisFromZ},
                        Vec3{m.properties().axisToX, m.properties().axisToY, m.properties().axisToZ});
                }
                const auto fbHidden = [&](std::size_t index) {
                    if (index >= document.models().size() || fbAxes.empty()) return false;
                    const auto& m = document.models()[index];
                    if (m.vertices().size() != 2 || m.edges().size() != 1 ||
                        m.properties().profileName.empty()) return false;
                    const Vec3 lf = m.vertices()[0];
                    const Vec3 lt = m.vertices()[1];
                    for (const auto& [af, at] : fbAxes) {
                        const bool fwd = std::abs(lf.x - af.x) < 1e-6 && std::abs(lf.y - af.y) < 1e-6 &&
                            std::abs(lf.z - af.z) < 1e-6 && std::abs(lt.x - at.x) < 1e-6 &&
                            std::abs(lt.y - at.y) < 1e-6 && std::abs(lt.z - at.z) < 1e-6;
                        const bool rev = std::abs(lf.x - at.x) < 1e-6 && std::abs(lf.y - at.y) < 1e-6 &&
                            std::abs(lf.z - at.z) < 1e-6 && std::abs(lt.x - af.x) < 1e-6 &&
                            std::abs(lt.y - af.y) < 1e-6 && std::abs(lt.z - af.z) < 1e-6;
                        if (fwd || rev) return true;
                    }
                    return false;
                };
                HPEN selectedPen = CreatePen(PS_SOLID, 3, RGB(90, 255, 145));
                SelectObject(dc, selectedPen);
                for (const auto index : draft.selectedModels) {
                    if (index < document.models().size() && document.modelIsEditable(index) &&
                        !fbHidden(index) && inViewSlab(index))
                        drawModel(document.models()[index]);
                }
                SelectObject(dc, stockPen);
                DeleteObject(selectedPen);
            }
            if (draft.transformCommand != TransformCommand::None &&
                draft.transformPhase == TransformPhase::Destination &&
                draft.transformBase && draft.cursor) {
                const POINT basePoint = projectPoint(*draft.transformBase);
                const POINT destinationPoint = projectPoint(*draft.cursor);
                const COLORREF trackerColor = guideAxisColor(draft.orthoAxis);
                HPEN trackerPen = CreatePen(PS_DOT, 1, trackerColor);
                SelectObject(dc, trackerPen);
                line(dc, basePoint.x, basePoint.y, destinationPoint.x, destinationPoint.y);
                SelectObject(dc, stockPen);
                DeleteObject(trackerPen);

                HPEN transformPreview = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
                SelectObject(dc, transformPreview);
                for (const auto index : draft.selectedModels) {
                    if (index >= document.models().size()) continue;
                    if (draft.transformCommand == TransformCommand::Mirror) {
                        const auto preview = mode == EditMode::View3D
                            ? mirrorModelOnPlane(document.models()[index], *draft.transformBase,
                                                 *draft.cursor, draft.workPlane)
                            : mirrorModel2D(document.models()[index], *draft.transformBase, *draft.cursor);
                        if (preview) drawModel(*preview);
                    } else if (draft.transformCommand == TransformCommand::LinearArray &&
                               draft.arrayItemCount) {
                        for (const auto& preview : linearArray2D(document.models()[index],
                                                                 *draft.arrayItemCount,
                                                                 *draft.cursor - *draft.transformBase))
                            drawModel(preview);
                    } else {
                        drawModel(document.models()[index], *draft.cursor - *draft.transformBase);
                    }
                }
                SelectObject(dc, stockPen);
                DeleteObject(transformPreview);
            }
            if ((draft.transformCommand == TransformCommand::Trim ||
                 draft.transformCommand == TransformCommand::Extend) &&
                draft.transformPhase == TransformPhase::Destination &&
                !draft.modifierBoundaries.empty() && !draft.trimExtendPreviewSuppressed) {
                Vec3 pick{};
                std::optional<std::size_t> target;
                if (mode == EditMode::Draw2D) {
                    pick = camera.unproject2D({static_cast<double>(draft.cursorScreen.x),
                                               static_cast<double>(draft.cursorScreen.y)},
                                              width, height);
                    target = hitTestModel2D(pick, document, 10.0 / (60.0 * camera.zoom()));
                } else {
                    WorkPlane targetPlane = draft.workPlane;
                    if (!draft.modifierBoundaries.front().vertices().empty())
                        targetPlane.origin = draft.modifierBoundaries.front().vertices().front();
                    if (const auto projectedPick = camera.unprojectToPlane(
                            {static_cast<double>(draft.cursorScreen.x),
                             static_cast<double>(draft.cursorScreen.y)}, width, height, targetPlane))
                        pick = *projectedPick;
                    target = hitTestModel3D({static_cast<double>(draft.cursorScreen.x),
                                             static_cast<double>(draft.cursorScreen.y)},
                                            document, camera, width, height, 10.0);
                }
                if (target && *target < document.models().size()) {
                    HPEN previewPen = CreatePen(PS_DASH, 2, RGB(255, 206, 84));
                    SelectObject(dc, previewPen);
                    if (draft.transformCommand == TransformCommand::Trim) {
                        const auto result = mode == EditMode::View3D
                            ? trimLineOnPlane(document.models()[*target], draft.modifierBoundaries,
                                              pick, draft.workPlane)
                            : trimLine2D(document.models()[*target], draft.modifierBoundaries, pick);
                        if (result)
                            for (const auto& segment : *result) drawModel(segment);
                    } else {
                        const auto result = mode == EditMode::View3D
                            ? extendLineOnPlane(document.models()[*target], draft.modifierBoundaries,
                                                pick, draft.workPlane)
                            : extendLine2D(document.models()[*target], draft.modifierBoundaries, pick);
                        if (result) drawModel(*result);
                    }
                    SelectObject(dc, stockPen);
                    DeleteObject(previewPen);
                }
            }
            if (draft.drawingActive && draft.anchor && draft.cursor) {
                const POINT a = projectPoint(*draft.anchor);
                const POINT b = projectPoint(*draft.cursor);
                HPEN preview = CreatePen(PS_DASH, 1, RGB(255, 206, 84));
                SelectObject(dc, preview);
                line(dc, a.x, a.y, b.x, b.y);
                SelectObject(dc, stockPen);
                DeleteObject(preview);
            }
        }
        }
    }

    SelectObject(dc, oldFont);

    // GPU cizgileri offscreen FBO'da cizer, sonucu GDI AlphaBlend ile
    // BACKBUFFER'a kompozite eder — pencereye TEK BitBlt gider. Iki-fazli
    // sunum (once present, sonra GL blend) ara durumda model katmaninin
    // kaybolmasina neden oluyordu: zoom/orbit karelerinde "silinip tekrar
    // cizilme" hissi.
    if (!draft.snapOnly)
        BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);

    // View cube vb. Qt overlay'leri en ust katman: tek sunumdan sonra dogrudan
    // pencereye cizilir (kucuk alan, sabit icerik — flicker riski yok).
    if (useGpuLines && guiOverlay_) guiOverlay_();

    finishPerformanceSample(false);
}

const FramePerformanceSample& Renderer::performanceStats() const noexcept {
    return performanceTracker_.latest();
}

} // namespace mm
