#pragma once

#include "model_maker/camera.hpp"
#include "model_maker/document.hpp"
#include "model_maker/drafting.hpp"
#include "model_maker/grip_selection.hpp"
#include "model_maker/performance.hpp"
#include "model_maker/render_backend.hpp"
#include "model_maker/view_definition.hpp"

#include <windows.h>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace mm {

enum class VisualStyle { Wireframe, Solid, Transparent, HiddenLine };

// ADAPTIF GRID ADIMI (AutoCAD 1-2-5): ekran araligi ~50px olacak sekilde
// kademeli adim; mm cinsinden taban 10mm. Snap ve cizim AYNI adimi
// kullanir — grid nereye cizilirse snap oraya yapisir.
constexpr double kMinGridStepMm = 10.0;

// KREM arka plan (kullanici talebi — Tekla model-view zemin tonu).
// Tek kaynak: GDI dolgulari, GL clear, ViewCube, saf-GDI backend.
constexpr unsigned long kCanvasBgRgb = 246u * 65536u + 224u * 256u + 198u; // ust acik mavi (198,224,246)

// COMPONENT GUMBALL (duzenle butonu): secili component sembolunde transform
// gumball YERINE cizilen tek buton; tik -> component parametre diyalogu.
// Buton, glyph anchor'inin EKRAN-SABIT piksel offsetiyle sag-ustune cizilir;
// hit-test ve cizim AYNI sabitleri kullanir (application.cpp + renderer.cpp).
inline constexpr int kComponentGumballOffsetX = 22;  // glyph anchor'dan saga (ekran px)
inline constexpr int kComponentGumballOffsetY = -22; // ve yukari
inline constexpr int kComponentGumballRadiusPx = 10; // cizim yaricapi
inline constexpr int kComponentGumballHitPx = 13;    // hit-test yaricapi

// COMPONENT KURE SEMBOL BOYUT STANDARDI — EKRAN-SABIT, zoom'dan BAGIMSIZ.
// Sembol dunya uzayinda buyumez; her zoom seviyesinde bu piksel capini korur
// (boyut cizimde ve tik hedefinde AYNI standarttan turer). Bu, "zoom
// buyuyunce sembol de buyumesin" sartinin tek kaynagidir.
inline constexpr int kComponentGlyphRadiusPx = 11;          // secili degil (cizim)
inline constexpr int kComponentGlyphSelectedRadiusPx = 13;  // secili (cizim)
inline constexpr int kComponentGlyphHitRadiusPx = 18;       // tik hedefi (hit-test)
inline COLORREF canvasBackgroundColor() noexcept { return static_cast<COLORREF>(kCanvasBgRgb); }
inline double niceGridStep(double pixelsPerUnit) noexcept {
    if (pixelsPerUnit <= 1e-9) return kMinGridStepMm;
    const double raw = 50.0 / pixelsPerUnit; // hedef ~50 piksel
    double scale = 1.0; // 10^n tabani (log10/floor yerine dongu)
    if (raw >= 1.0) { while (raw / scale >= 10.0) scale *= 10.0; }
    else { while (raw / scale < 1.0) scale /= 10.0; }
    const double norm = raw / scale; // 1..10 araligina normalize
    const double nice = norm <= 1.0 ? 1.0 : norm <= 2.0 ? 2.0 : norm <= 5.0 ? 5.0 : 10.0;
    const double step = nice * scale;
    return step < kMinGridStepMm ? kMinGridStepMm : step;
}

constexpr unsigned char visualStyleFaceAlpha(VisualStyle style) noexcept {
    switch (style) {
    case VisualStyle::Wireframe: return 0;
    case VisualStyle::Solid: return 255;
    case VisualStyle::Transparent: return 96;
    case VisualStyle::HiddenLine: return 255; // cizgiler gorunur, yuzler dolu ama
                                              // cizgiler uzerine cizilir (GDI/GL ayni)
    }
    return 0;
}

// CALISMA DUZLEMI HAYALETI kill-switch (TEK KAYNAK).
// Kullanici istegi: hayalet duzlem goruntusu GECICI OLARAK devre disi.
// Varsayilan KAPALI. application.hpp bayragi ve DraftView alani AYNI
// sabitten turer; ikinci bir varsayilan literal YAZILMAZ (yoksa ikisi
// zamanla ayrisir ve hayalet kendiliginden geri gelir).
// F7 / Gorunum menusu hala acip kapatabilir (geri donusu kolay olsun diye).
inline constexpr bool kWorkPlaneGhostDefaultVisible = false;

enum class EditMode { Draw2D, View3D };
enum class TransformCommand {
    None, Move, Copy, Offset, Mirror, Delete, LinearArray, PolarArray, Trim, Extend, Fillet, Rotate, Rotate3D,
    // DOGRUSAL (X/Y/Z mesafeli) kopya/tasima: secim + iki nokta; hedef adiminda
    // "dx,dy,dz" yazilirsa RELATIF oteleme olarak uygulanir (kullanici istegi).
    CopyLinear, MoveLinear
};
enum class TransformPhase { Selecting, BasePoint, RotateAxis, Destination };
// Kopya/tasima ailesi (dogrusal varyantlar dahil) — ayni faz akisini paylasir.
constexpr bool isCopyTransform(TransformCommand c) noexcept {
    return c == TransformCommand::Copy || c == TransformCommand::CopyLinear;
}
constexpr bool isMoveTransform(TransformCommand c) noexcept {
    return c == TransformCommand::Move || c == TransformCommand::MoveLinear;
}
enum class ModifierPreselectionAction {
    SelectEntities, BasePoint, DeleteEntities, PickTargets, PickSecondFilletEntity
};

constexpr ModifierPreselectionAction modifierPreselectionAction(
    TransformCommand command, std::size_t selectedCount) noexcept {
    if (selectedCount == 0 || command == TransformCommand::None)
        return ModifierPreselectionAction::SelectEntities;
    switch (command) {
    case TransformCommand::Delete:
        return ModifierPreselectionAction::DeleteEntities;
    case TransformCommand::Trim:
    case TransformCommand::Extend:
        return ModifierPreselectionAction::PickTargets;
    case TransformCommand::Fillet:
        return ModifierPreselectionAction::PickSecondFilletEntity;
    case TransformCommand::Rotate:
    case TransformCommand::Rotate3D:
        return ModifierPreselectionAction::BasePoint;
    case TransformCommand::Offset:
        return selectedCount == 1 ? ModifierPreselectionAction::BasePoint
                                  : ModifierPreselectionAction::SelectEntities;
    case TransformCommand::Move:
    case TransformCommand::Copy:
    case TransformCommand::MoveLinear:
    case TransformCommand::CopyLinear:
    case TransformCommand::Mirror:
    case TransformCommand::LinearArray:
    case TransformCommand::PolarArray:
        return ModifierPreselectionAction::BasePoint;
    case TransformCommand::None:
        return ModifierPreselectionAction::SelectEntities;
    }
    return ModifierPreselectionAction::SelectEntities;
}

constexpr bool modifierUsesPointCursor(TransformCommand command, TransformPhase phase,
                                       bool arrayItemCountReady = false,
                                       bool offsetDistanceReady = false) noexcept {
    if (command == TransformCommand::None || phase == TransformPhase::Selecting ||
        command == TransformCommand::Delete || command == TransformCommand::Trim ||
        command == TransformCommand::Extend || command == TransformCommand::Fillet)
        return false;
    if (command == TransformCommand::Offset)
        return phase == TransformPhase::Destination && offsetDistanceReady;
    if (command == TransformCommand::LinearArray || command == TransformCommand::PolarArray)
        return arrayItemCountReady;
    if (command == TransformCommand::Rotate3D)
        return phase == TransformPhase::BasePoint || phase == TransformPhase::RotateAxis ||
               phase == TransformPhase::Destination;
    return phase == TransformPhase::BasePoint || phase == TransformPhase::Destination;
}

constexpr bool modifierCompletesAfterCommit(TransformCommand command) noexcept {
    return command != TransformCommand::None && command != TransformCommand::Trim &&
           command != TransformCommand::Extend;
}

constexpr bool modifierRequires2DView(TransformCommand) noexcept {
    return false;
}

constexpr bool commandAllowsSnapping(bool drawingCommandActive, TransformCommand command,
                                     TransformPhase phase, bool arrayItemCountReady = false,
                                     bool offsetDistanceReady = false) noexcept {
    return drawingCommandActive ||
           modifierUsesPointCursor(command, phase, arrayItemCountReady, offsetDistanceReady);
}

constexpr bool commandShowsSnapFeedback(bool drawingCommandActive, bool workPlanePicking,
                                        TransformCommand command, TransformPhase phase,
                                        bool arrayItemCountReady = false,
                                        bool offsetDistanceReady = false) noexcept {
    return drawingCommandActive || workPlanePicking ||
           modifierUsesPointCursor(command, phase, arrayItemCountReady, offsetDistanceReady);
}

constexpr bool shouldRepeatLastModifierOnEnter(bool drawingCommandActive, bool inputPending,
                                                bool otherModalInteractionActive) noexcept {
    return !drawingCommandActive && !inputPending && !otherModalInteractionActive;
}

struct WorkPlaneAxisGlyph {
    Vec3 origin{};
    Vec3 x{};
    Vec3 y{};
    Vec3 z{};
};

inline WorkPlaneAxisGlyph workPlaneAxisGlyph(const WorkPlane& plane, double length) noexcept {
    return {plane.origin, plane.origin + plane.u * length,
            plane.origin + plane.v * length, plane.origin + plane.normal * length};
}

// RHINO TARZI GUMBALL: tutamac kimlikleri (DraftView + Application ortak).
enum class GumballHandle : int {
    None = -1, AxisX = 0, AxisY = 1, AxisZ = 2,
    PlaneXY = 3, PlaneYZ = 4, PlaneZX = 5, Center = 6,
    RotX = 7, RotY = 8, RotZ = 9,
    ScaleX = 10, ScaleY = 11, ScaleZ = 12, ScaleUniform = 13
};
constexpr bool gumballIsAxis(GumballHandle h) noexcept {
    return h == GumballHandle::AxisX || h == GumballHandle::AxisY || h == GumballHandle::AxisZ;
}
constexpr bool gumballIsPlane(GumballHandle h) noexcept {
    return h == GumballHandle::PlaneXY || h == GumballHandle::PlaneYZ || h == GumballHandle::PlaneZX;
}
constexpr bool gumballIsRotate(GumballHandle h) noexcept {
    return h == GumballHandle::RotX || h == GumballHandle::RotY || h == GumballHandle::RotZ;
}
constexpr bool gumballIsScaleAxis(GumballHandle h) noexcept {
    return h == GumballHandle::ScaleX || h == GumballHandle::ScaleY || h == GumballHandle::ScaleZ;
}
// Eksen yonu (0=X,1=Y,2=Z) ya da -1 (eksen-disi tutamac).
constexpr int gumballAxisIndex(GumballHandle h) noexcept {
    return (h == GumballHandle::AxisX || h == GumballHandle::ScaleX || h == GumballHandle::RotX) ? 0
         : (h == GumballHandle::AxisY || h == GumballHandle::ScaleY || h == GumballHandle::RotY) ? 1
         : (h == GumballHandle::AxisZ || h == GumballHandle::ScaleZ || h == GumballHandle::RotZ) ? 2
         : -1;
}

struct DraftView {
    DrawTool tool{DrawTool::Line};
    VisualStyle visualStyle{VisualStyle::Wireframe};
    std::optional<Vec3> anchor;
    std::vector<Vec3> facePoints;
    std::optional<Vec3> cursor;
    SnapType snapType{SnapType::None};
    // H-6: histerezis disina cikinca GECERSIZLESEN tutulan snap'in soluk
    // gorsel izi (holdTimeMs boyunca yalniz cizilir; tiklama/hover sonucu
    // DEGISMEZ — H-4 kurali korunur).
    std::optional<Vec3> fadingSnapPoint;
    SnapType fadingSnapType{SnapType::None};
    OrthoAxis orthoAxis{OrthoAxis::None};
    bool orthoEnabled{false}; // F8: 3B ortho'da X/Y/Z eksen guide'lari icin
    bool drawingActive{true};
    bool snapEnabled{true};
    bool gridSnapEnabled{true};
    bool polarTrackingEnabled{};
    bool polarTrackingLocked{};
    bool temporaryTrackingLocked{};
    std::vector<Vec3> temporaryTrackingPoints;
    std::vector<TrackingGuide> temporaryTrackingGuides;
    std::vector<Vec3> temporaryDerivedPoints;
    std::vector<Vec3> temporaryPerpendicularPoints;
    bool dynamicInputEnabled{true};
    double workPlaneZ{};
    WorkPlane workPlane{};
    bool workPlanePicking{};
    std::vector<Vec3> workPlanePoints;
    // IKI NOKTALI GORUNUM YON SECIMI: iki nokta secildikten sonra bakis yonu
    // oku (P1 ve P2 ucunda). twoPointViewDirection = birim normal (izleyiciye
    // dogru); imlecin tarafina gore guncellenir. NOT: renderer ok'u bu
    // vektorun TERSINE (-normal = bakis yonu) cizer — gorunum BAKTIGI yone
    // gostermesi icin.
    bool twoPointViewDirectionActive{};
    Vec3 twoPointViewDirection{0.0, -1.0, 0.0};
    // CALISMA DUZLEMI HAYALETI: aktif is duzlemi HER pencerede yari saydam
    // duzlem yamasi olarak gosterilir. Yalnizca cizimdir — secilemez,
    // snap'lenemez, hicbir belge nesnesi/olayi uretmez.
    // Varsayilan kWorkPlaneGhostDefaultVisible (su an: KAPALI).
    bool workPlaneGhostVisible{kWorkPlaneGhostDefaultVisible};
    // YUZ ARACI ADAY DUZLEM ONIZLEMESI: work plane yuz aracinda imlecin
    // altindaki aday duzlem (tiklaninca aktif olur). Yesil tonla cizilir;
    // aktif duzlem (workPlane) DEGISMEDEN yalnizca onizleme olarak gosterilir.
    std::optional<WorkPlane> workPlanePreview;
    // DONDURME MERKEZI (R tusu) isareti: pivot dunya noktasi. Renderer
    // gecerli kamerasiyla projekte eder (pasif pencerede KENDI kamerasi),
    // ekran-olcekli capraz + halka cizer; secilemez/snap'lenemez.
    bool orbitPivotVisible{false};
    Vec3 orbitPivot{};
    std::wstring input;
    POINT cursorScreen{};
    TransformCommand transformCommand{TransformCommand::None};
    TransformPhase transformPhase{TransformPhase::Selecting};
    std::vector<std::size_t> selectedModels;
    std::optional<POINT> selectionFirstCorner;
    // KESME NESNELERI SECIMI (P5): secili kesme modifier'larinin indeksleri
    // (document.cutModifiers()). Modellerden AYRI bir secim kumesidir; Delete
    // bunlari kaldirir + hedefi yeniden hesaplar.
    std::vector<std::size_t> selectedCutModifiers;
    // Secim hintleri: imlecin altindaki secilebilir nesne. Kesme modifier'i
    // ONCELIKLIDIR (modellerin ustunde cizilir); yoksa model indeksi.
    std::optional<std::size_t> hoverModel;
    std::optional<std::size_t> hoverCutModifier;
    // Bolt yuz secim adiminda hover edilen YUZ (model + AYNI duzlemsel yuzun
    // TUM ucgen indeksleri). Tek tessellasyon ucgeni degil, yuzun tamami yari
    // saydam dolgu + kontur ile vurgulanir (kullanici hangi yuzu sececegini
    // gorur; "ucgen yuz" goruntusu kalkar).
    std::optional<std::size_t> hoverFaceModel;
    std::vector<std::size_t> hoverFaceIndices;
    // PROFIL UC TUTAMAKLARI (grip edit): secili profilli katilarin iki ucuna
    // sari (from) ve mor (to) tutamak cizilir. Bu alan yalniz secilen (aktif)
    // tutamagin vurgusunu tasir.
    std::optional<std::size_t> activeGripSolid; // aktif (secili) tutamagin katisi
    bool activeGripEndIsTo{false};              // false=from(sari), true=to(mor)
    // COKLU KONTROL NOKTASI SECIMI: isaretli tutamaklar YESIL halka ile cizilir.
    std::vector<GripRef> selectedGrips;
    // Alt + surukleme ile acilan kontrol noktasi pencere secimi (canli lastik
    // dikdortgen); model secim penceresinden (selectionFirstCorner) AYRIDIR.
    std::optional<POINT> gripSelectionFirstCorner;
    // Move modunda baz -> imlec track line (baslangic-bitis).
    bool gripMoveActive{false};
    Vec3 gripTrackFrom{};
    Vec3 gripTrackTo{};
    std::optional<Vec3> transformBase;
    std::optional<Vec3> rotateAxis;
    std::optional<double> offsetDistance;
    double filletRadius{1.0};
    std::optional<Vec3> filletFirstPick;
    std::optional<std::size_t> arrayItemCount;
    std::vector<WireframeModel> modifierBoundaries;
    bool trimExtendPreviewSuppressed{false};
    bool zoomWindowActive{};
    std::optional<POINT> zoomWindowFirstCorner;
    bool interactiveNavigation{};
    // Fare hover hareketi sırasında: temel geometri önbellekli tampondan
    // basılır (kamera sabit), yalnızca geri bildirim katmanı yeniden çizilir.
    bool motionOverlay{};
    // Ham motion sinyali (nav bayraklarindan bagimsiz): fast path yalnizca
    // gercek motion karelerinde calisir; tam kareler tabani yenilemeye devam
    // eder (yeni cizilen obje eski tabanda kaybolmasin).
    bool snapPreviewActive{};
    // Hangisi motion overlay'i kapatti (teshis icin)
    bool wheelNavigating{};
    bool rotating{};
    bool panning{};
    bool viewCubeActive{};
    bool rasterZoomPreview{};
    bool performanceOverlayEnabled{};
    double rasterZoomFactor{1.0};
    const std::unordered_map<std::string, NodeConstraint>* nodeConstraints{};
    const std::unordered_set<std::string>* selectedNodeKeys{};
    bool nodeConstraintsVisible{};
    std::optional<POINT> nodeSelectionFirstCorner;
    // Kiris yukleri: KARARLI KIMLIK (EntityId) anahtarli (bkz. document.hpp).
    // Cizim, kimligi guncel indekse document.indexOfEntity ile cozer.
    const std::unordered_map<EntityId, BeamLoad>* beamLoads{};
    Vec2 rasterZoomOffset{};
    // Lightweight repaint: only snap markers, skip model rendering
    bool snapOnly{};
    // OpenSees result visualization
    int resultView{0}; // 0=None, 1=Deformed, 2=My, 3=Mz, 4=N, 5=Vy, 6=Vz
    double resultScale{1.0};
    const std::vector<Vec3>* nodeDisplacements{nullptr};
    const std::vector<double>* elementForces{nullptr};
    bool resultsLoaded{false};
    // Z-depth clipping relative to workplane
    bool depthClipEnabled{true};
    double depthClipZMin{-1e100};
    double depthClipZMax{1e100};
    // --- RHINO TARZI GUMBALL (tasima tutamaclari) ---
    bool gumballVisible{false};
    bool gumball3D{true};          // false -> 2B (yalniz X/Y oklari + XY duzlemi)
    Vec3 gumballOrigin{};
    double gumballWorldSize{1.0};  // ok uzunlugu (dunya birimi)
    int gumballHover{-1};          // vurgulu tutamac (GumballHandle int degeri)
    bool gumballDragging{false};
    // YEREL eksenler (object-local): oklar/kareler/yaylar bu uclu uzerinde.
    Vec3 gumballAxisX{1, 0, 0};
    Vec3 gumballAxisY{0, 1, 0};
    Vec3 gumballAxisZ{0, 0, 1};
    // COMPONENT GUMBALL: secili component sembolunde transform gumball yerine
    // tek "duzenle" butonu (parametre diyalogu acar). Origin = glyph anchor.
    bool componentGumballVisible{false};
    Vec3 componentGumballOrigin{};
    bool componentGumballHover{false};
    // IKI NOKTALI GORUNUS penceresi: yalniz bu derinlik dilimindeki modeller
    // cizilir (nullptr = filtre yok — ana gorunus).
    const ViewDefinition* viewSlab{nullptr};
    // GORUNUM AYARLARI (bos alana cift tik): model disi katmanlarin (aks,
    // kaynak/kesme/bilesen simgeleri, yuk, mesnet) tur bazli gorunurlugu.
    // Modeller Document::effectiveProperties uzerinden zaten filtrelenir.
    DisplayFilter displayFilter{};
    // COMPONENT SIMGELERI: End Plate gibi component'lerin buyuk tiklama
    // isaretleri. Dunya koordinatinda levha merkezleri; renderer ekran-olcekli
    // buyuk simge cizer, hit-test bu simgeyi levha modeline esler.
    std::vector<Vec3> componentGlyphs;
    // componentGlyphs ile BIREBIR: her simgenin karsi levha EntityId'si
    // (renderer secim vurgusu icin model indeksine cozer).
    std::vector<EntityId> componentGlyphEntities;
    // componentGlyphs ile BIREBIR: her simgenin component TIPI (renk kaynagi).
    // Bos = bilinmiyor -> varsayilan renk.
    std::vector<std::wstring> componentGlyphTypes;
    // KAYNAK SIMGELERI: document.welds() sirasiyla secili kaynaklarin INDEKSLERI.
    // Renderer her weld.origin'de kucuk, secilebilir bir fillet/butt simgesi
    // cizer; bu listedeki indeksler vurgulanir. (Gercek OCC weld katisi yok —
    // yalniz konum simgesi; entity + metadata Document'ta kalicidir.)
    std::vector<std::size_t> selectedWelds;
    // SNAP MARKER GORUNURLUK AYARLARI (UI-6a): Application, SnapSettings'ten
    // DPI olcekli DEGERLERI buraya yazar; renderer yalniz bunlari okur (tek
    // kaynak). markerScale = geometri carpani (taban yaricap 7 px),
    // markerPenWidth = kalem kalinligi (px). Varsayilanlar SnapSettings ile
    // ayni (markerScale=3, pen=3).
    int snapMarkerScale{3};
    int snapMarkerPenWidth{3};
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    void draw(HDC target, const RECT& client, const Document& document, const Camera& camera,
              EditMode mode, const DraftView& draft, IRenderBackend* backend = nullptr) const;
    void setGuiOverlay(std::function<void()> callback) { guiOverlay_ = std::move(callback); }
    const FramePerformanceSample& performanceStats() const noexcept;

private:
    HDC ensureBackBuffer(HDC target, int width, int height) const;
    void ensureMotionBase(HDC target, int width, int height) const;
    bool presentRasterZoom(HDC target, int width, int height, Vec2 offset, double factor) const;
    HDC ensureRasterZoomScratch(HDC target, int width, int height) const;
    static RECT canvasRect(const RECT& client) noexcept;
    static void drawText(HDC dc, int x, int y, const wchar_t* text, COLORREF color);

    mutable HDC backBufferDc_{};
    mutable HBITMAP backBufferBitmap_{};
    mutable HGDIOBJ backBufferDefaultBitmap_{};
    mutable int backBufferWidth_{};
    mutable int backBufferHeight_{};
    mutable HDC motionBaseDc_{};
    mutable HBITMAP motionBaseBitmap_{};
    mutable HGDIOBJ motionBaseDefaultBitmap_{};
    mutable int motionBaseWidth_{};
    mutable int motionBaseHeight_{};
    mutable bool motionBaseValid_{};
    mutable HDC rasterZoomScratchDc_{};
    mutable HBITMAP rasterZoomScratchBitmap_{};
    mutable HGDIOBJ rasterZoomScratchDefaultBitmap_{};
    mutable int rasterZoomScratchWidth_{};
    mutable int rasterZoomScratchHeight_{};
    mutable POINT motionBaseProbe_[4]{}; // taban cekildigindeki kamera parmak izi
    mutable int fastPathSequence_{};
    mutable int lastMotionPath_{-1}; // 0=FAST 1=FALLBACK — gecis logu icin
    mutable int fallbackSequence_{};
    mutable FramePerformanceTracker performanceTracker_{};
    // I5: GDI nesne onbellegi — kalem ve font kare basina CreatePen/CreateFontW
    // + DeleteObject yerine Renderer omru boyunca tutulur (yikicida silinir).
    // PenKey = (renk, kalinlik, cizgi tipi, olcek*1000); ayni stil ayni kalemi
    // paylasir, kare sonunda DeleteObject edilmez.
    using PenKey = std::tuple<std::uint32_t, int, std::string, int>;
    mutable std::map<PenKey, HPEN> cachedEntityPens_{};
    mutable HFONT cachedFont_{};
public:
    // Otomatik benchmark icin: kare sayaci (paint tamamlanma tespiti) ve
    // son ornek (frame ms / FPS).
    std::uint64_t performanceFrameNumber() const noexcept {
        return performanceTracker_.latest().frameNumber;
    }
    FramePerformanceSample latestPerformanceSample() const noexcept {
        return performanceTracker_.latest();
    }
    mutable FrameIndexStampSet selectedIndexSet_{};
    // F8: GL batch onbellegi — kameradan bagimsiz (GPU klipsler); yalniz
    // document revizyonu / secim kumesi / model sayisi / model vektoru adresi
    // degisince yeniden kurulur. Girdiler MODEL KOPYASI TUTMAZ (GpuModelRef:
    // isaretci + etkin renk) — eskiden her revizyonda tum geometri kopyalaniyor,
    // her islem ve secim degisimi bu maliyeti tekrarliyordu.
    mutable std::vector<GpuModelRef> cachedGpuBatch_{};
    mutable std::uint64_t cachedGpuRevision_{0};
    mutable std::size_t cachedGpuSelectionSig_{0};
    mutable std::size_t cachedGpuModelCount_{0};
    mutable const WireframeModel* cachedGpuData_{nullptr};
    mutable bool cachedGpuBatchValid_{false};
    mutable std::vector<GpuModelRef> emptyGpuBatch_{};
    mutable std::function<void()> guiOverlay_{};
    mutable std::chrono::steady_clock::time_point previousFrameTime_{};
    mutable bool hasPreviousFrameTime_{};
};

} // namespace mm
