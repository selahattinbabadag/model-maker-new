#include "model_maker/application.hpp"
#include "model_maker/command_catalog.hpp"
#include "model_maker/component_input_builder.hpp"
#include "model_maker/reload_mesh_guard.hpp"
#include "model_maker/linear_delta.hpp"
#include "model_maker/dxf.hpp"
#include "model_maker/bridge_package.hpp"
#include "model_maker/bridge_native_mapper.hpp"
#ifdef MM_HAS_SPACEMOUSE
#include "model_maker/spacemouse.hpp"
#endif
#ifdef MM_HAS_OCC
#include "model_maker/occ_geometry.hpp"
#include "model_maker/occ_solid_store.hpp"
#include "model_maker/component_recompute.hpp"
#include "model_maker/bolt_geometry.hpp"
#include "model_maker/end_plate_geometry.hpp"
#include "model_maker/occ_contact_resolver.hpp"
#include "model_maker/component_materializer.hpp"
#include "model_maker/component_framework.hpp"
#include "model_maker/bridge_occ_adapter.hpp"
#include "model_maker/weld_geometry.hpp"
#endif
#ifdef MM_HAS_OCC
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>
#include <TopExp_Explorer.hxx>
#include <TopAbs.hxx>
#endif
#include "model_maker/view_cube.hpp"
#include "model_maker/contact_resolver.hpp"
#include "model_maker/component_rebind.hpp"
#include "model_maker/axis_delta.hpp"
#include "model_maker/component_glyph.hpp"
#include "model_maker/component_dialog.hpp"
#include "model_maker/component_codec.hpp"
#include "model_maker/component_package.hpp"

#include <QComboBox>

#include <commdlg.h>
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <exception>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <variant>

namespace mm {
namespace {
constexpr int ribbonHeight = RibbonLayout::height;
constexpr int statusHeight = 27;
constexpr wchar_t className[] = L"ModelMakerWindow";
constexpr wchar_t canvasClassName[] = L"ModelMakerCanvas";
// KONSTRUKSIYON DUZLEMI varsayilan boyutu (mm, kose kenari). Tekla duzlemleri
// sonsuzdur; biz sonlu dikdortgenle temsil ederiz. Modelden bagimsiz sabit bir
// varsayilan kullanilir (model sinirlari bos/devasa/değişken olabilir) —
// ileride ozellik panelinden duzenlenebilir hale getirilecek.
constexpr double kDefaultConstructionPlaneSize = 500.0;

enum CommandId {
    CmdNew = 100, CmdOpen, CmdSave, CmdImportDxf, CmdExportDxf,
    CmdLine = 200, CmdPolyline, CmdRectangle, CmdCircle, CmdFace3D, CmdColumn,
    CmdCube = 300, CmdPyramid, CmdCylinder, CmdResetView, CmdView3D, CmdWorkPlane, CmdZoomExtents, CmdZoomWindow,
    CmdVisualStyle, CmdStandardView, CmdWireframe = 310, CmdSolid, CmdTransparent,
    CmdViewFront = 320, CmdViewBack, CmdViewLeft, CmdViewRight, CmdViewIsometric,
    CmdViewTop, CmdViewBottom,
    CmdOsnap = 400, CmdGridSnap, CmdDynamicInput, CmdSnapSettings, CmdPolarTracking,
    CmdMove = 500, CmdCopy, CmdCopyLinear, CmdMoveLinear, CmdOffset, CmdMirror, CmdDelete, CmdLinearArray, CmdPolarArray,
    CmdTrim, CmdExtend, CmdNeutral, CmdFillet,
    CmdTabFile = 600, CmdTabDrawing, CmdTabModify, CmdTabView, CmdTabAids,
    CmdDxfProgress = 700, CmdSnapTypeFirst = 720,
    CmdLayerCombo = 800, CmdColorCombo, CmdLineTypeCombo, CmdProfileCombo,
    CmdProfileButton, CmdProfilePopup,
    CmdProperties = 820, CmdPropsSearch = 821, CmdPropsList = 822, CmdPropsFilter = 823,
    CmdFilterPopup = 824, CmdFilterFind = 825, CmdFilterSelect = 826,
};

constexpr std::array<SnapChoice, 15> snapChoices{{
    {SnapType::Endpoint, L"Endpoint"}, {SnapType::Midpoint, L"Midpoint"},
    {SnapType::Center, L"Center"}, {SnapType::GeometricCenter, L"Geometric Center"},
    {SnapType::Node, L"Node"}, {SnapType::Quadrant, L"Quadrant"},
    {SnapType::Intersection, L"Intersection"},
    {SnapType::ApparentIntersection, L"Apparent Intersection"},
    {SnapType::Extension, L"Extension"}, {SnapType::Insertion, L"Insertion"},
    {SnapType::Perpendicular, L"Perpendicular"}, {SnapType::Tangent, L"Tangent"},
    {SnapType::Nearest, L"Nearest"}, {SnapType::Parallel, L"Parallel"},
    {SnapType::ProfileCenter, L"Profile Center"}
}};
// TEK KAYNAK KILIDI: onay kutusu dizisi ile tur listesi ayni sayida olmali.
// Bir tarafa tur eklenip digeri unutulursa DERLEME HATA verir (sessiz tasma yok).
static_assert(snapChoices.size() == Application::kSnapChoiceCount,
              "snapChoices ile snapTypeCheckboxes_ sayisi ayni olmali");

struct ColorChoice { const wchar_t* label; std::optional<std::uint32_t> color; };
constexpr std::array<ColorChoice, 8> colorChoices{{
    {L"ByLayer", std::nullopt}, {L"White", 0xFFFFFFu}, {L"Red", 0xFF4040u},
    {L"Yellow", 0xFFFF00u}, {L"Green", 0x40FF40u}, {L"Cyan", 0x68CAFFu},
    {L"Blue", 0x4080FFu}, {L"Magenta", 0xFF40FFu}
}};
struct LineTypeChoice { const wchar_t* label; const char* value; };
constexpr std::array<LineTypeChoice, 5> lineTypeChoices{{
    {L"ByLayer", "BYLAYER"}, {L"Continuous", "CONTINUOUS"}, {L"Dashed", "DASHED"},
    {L"Center", "CENTER"}, {L"Dotted", "DOTTED"}
}};

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) return std::wstring(text.begin(), text.end());
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::string wideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return std::string(text.begin(), text.end());
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), size, nullptr, nullptr);
    return result;
}

HCURSOR createSquarePickboxCursor(HINSTANCE instance) {
    constexpr int cursorSize = 32;
    constexpr int bytesPerRow = cursorSize / 8;
    BYTE andMask[cursorSize * bytesPerRow];
    BYTE xorMask[cursorSize * bytesPerRow]{};
    std::fill(std::begin(andMask), std::end(andMask), static_cast<BYTE>(0xFF));

    const auto setPixel = [&](int x, int y) {
        xorMask[y * bytesPerRow + x / 8] |= static_cast<BYTE>(0x80u >> (x % 8));
    };
    constexpr int left = 10;
    constexpr int right = 20;
    constexpr int top = 10;
    constexpr int bottom = 20;
    for (int x = left; x <= right; ++x) {
        setPixel(x, top);
        setPixel(x, bottom);
    }
    for (int y = top + 1; y < bottom; ++y) {
        setPixel(left, y);
        setPixel(right, y);
    }
    return CreateCursor(instance, 15, 15, cursorSize, cursorSize, andMask, xorMask);
}
}

namespace {
// GL ACILIS KORUMASI: acilista GL init/ilk kare surucu duzeyinde donarsa veya
// cokerse kullanici bir daha hic acamaz hale gelmesin diye exe yanina bir
// "guard" dosyasi yazilir; ilk GL karesi basariyla cizilince silinir. Dosya
// bir sonraki acilista hala duruyorsa onceki GL denemesi yarida kalmistir ->
// bu acilis GDI ile yapilir (F6 ile elle GL denenebilir).
std::filesystem::path startupGpuGuardPath() {
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return L"model-maker-gl-startup.guard";
    return std::filesystem::path(buffer).parent_path() / L"model-maker-gl-startup.guard";
}

bool forceGdiRequested() {
    wchar_t value[8]{};
    const DWORD length = GetEnvironmentVariableW(L"MM_FORCE_GDI", value, 8);
    return length > 0 && length < 8 && value[0] != L'0';
}
} // namespace

// UI-6a: Qt snap menusu ve Win32 paneli ayni listeden beslenir (tek kaynak).
// Anonim namespace DISINDA tanimlanmali: uye fonksiyonu anonim namespace icinde
// tanimlamak "not in namespace enclosing Application" hatasi verir.
const std::array<SnapChoice, Application::kSnapChoiceCount>&
Application::snapTypeChoices() noexcept {
    return snapChoices;
}

Application::Application(HINSTANCE instance, HWND /*parentCanvas*/) : instance_(instance) {
    enabledSnapTypes_.fill(true);
    // UNIVERSAL COMPONENT KATALOGU (Phase P1): yerlesik component tipleri
    // (fin_plate, end_plate) REGISTRY'ye kaydedilir. Bu olmadan MMW8 acilista
    // component instance'lari orphan (bilinmeyen typeId) isaretlenir ve Fin
    // Plate uretilemez. Idempotent (registerType tekrarli typeId reddeder).
    mm::registerBuiltInComponents(mm::ComponentRegistry::instance());
    // UNIVERSAL COMPONENT DIALOG katalogu: sematik cizim + parametre editörü
    // (fin_plate, end_plate) dialog registry'sine kaydedilir. Idempotent.
    mm::registerBuiltInDialogs(mm::ComponentDialogRegistry::instance());
    // KULLANICI COMPONENT KATALOGU: kalici derived sablonlari yukler ve
    // registry/dialog'e kaydeder. Bu, built-in katalogdan SONRA olmali ki
    // family generator'lar (sourceTypeId) cozumlenebilsin.
    loadUserCatalog();
    // MM-5: KULLANICI KOMPONENT PAKETLERI (%APPDATA%\ModelMaker\components).
    // Yerlesik + kullanici katalogundan SONRA yuklenir: paket, kayitli bir
    // typeId ile cakisirsa REDDEDILIR (yerlesik tip paketle EZILMEZ).
    loadComponentPackagesFrom(mm::defaultUserComponentPackagesDir());
    // UI-6a: snap ayarlarini yukle (marker olcegi, kalem, tutma suresi,
    // tolerans carpani). Dosya yoksa varsayilanlar korunur.
    loadOptions();
#ifdef MM_HAS_OCC
    // BELGE-SAHIPLI B-Rep magazasi: OCC-acik derlemede GERCEK OCCT store'unu
    // Document'a ENJEKTE eder (constructor injection). Saglayici secimi LINK
    // SIRASINA bagli DEGILDIR — OCC'sizken Document no-op store'la kurulur.
    document_.setOccStore(mm::makeOccSolidStore());
#endif
}

Application::~Application() {
    // Qt kabugu tuvalleri Application'dan SONRA yok eder; gec gelen
    // WM_DESTROY vb. olu nesneye ulasmasin.
    const auto detachWindow = [](HWND h) {
        if (h && IsWindow(h)) SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    };
    detachWindow(canvas_);
    for (const auto& view : views_) if (view) detachWindow(view->canvas);
    detachWindow(window_);
    clearStartupGpuGuard(); // temiz kapanis: GL acilisi sorunsuz sayilir
    if (dxfImportThread_.joinable()) {
        dxfImportThread_.request_stop();
        dxfImportThread_.join();
    }
    if (modifyCursor_) DestroyCursor(modifyCursor_);
    if (uiFont_) DeleteObject(uiFont_);
    if (titleFont_) DeleteObject(titleFont_);
    if (iconFont_) DeleteObject(iconFont_);
    if (windowBrush_) DeleteObject(windowBrush_);
    if (panelBrush_) DeleteObject(panelBrush_);
    if (statusBrush_) DeleteObject(statusBrush_);
}

int Application::run(int showCommand, std::optional<std::filesystem::path> startupDxf) {
    createMainWindow(showCommand);
    // VARSAYILAN BASLANGIC (kullanici talebi): 3B + Solid + GL (guvenli yol).
    applyStartupDefaults3D();
    ensureSpaceMouseStarted();
    if (startupDxf && startupDxf->extension() == L".dxf") beginDxfImport(*startupDxf);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

void Application::createMainWindow(int showCommand) {
    draftingCursor_ = LoadCursorW(nullptr, IDC_CROSS);
    modifyCursor_ = createSquarePickboxCursor(instance_);
    neutralCursor_ = LoadCursorW(nullptr, IDC_ARROW);
    if (!draftingCursor_ || !modifyCursor_ || !neutralCursor_)
        throw std::runtime_error("Drawing cursors could not be created");

    windowBrush_ = CreateSolidBrush(RGB(31, 38, 48));
    panelBrush_ = CreateSolidBrush(RGB(57, 68, 84));
    statusBrush_ = CreateSolidBrush(RGB(29, 36, 46));
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = windowProc;
    windowClass.hInstance = instance_;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hbrBackground = windowBrush_;
    windowClass.lpszClassName = className;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("Main window class could not be registered");

    WNDCLASSEXW canvasClass{};
    canvasClass.cbSize = sizeof(canvasClass);
    canvasClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    canvasClass.lpfnWndProc = canvasProc;
    canvasClass.hInstance = instance_;
    canvasClass.hCursor = draftingCursor_;
    canvasClass.hbrBackground = nullptr;
    canvasClass.lpszClassName = canvasClassName;
    if (!RegisterClassExW(&canvasClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("Drawing canvas class could not be registered");

    window_ = CreateWindowExW(0, className, L"Model Maker — Professional Wireframe CAD",
                              WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                              1280, 820, nullptr, nullptr, instance_, this);
    if (!window_) throw std::runtime_error("Main window could not be created");

    createControlPanel();
    RECT client{};
    GetClientRect(window_, &client);
    layoutChildren(client.right, client.bottom);
    updateControls();
    ShowWindow(window_, showCommand);
    UpdateWindow(window_);
    // MM-5: ctor'da biriken paket mesajini pencere hazir olunca goster.
    flushStartupMessage();
    SetFocus(canvas_);
}

void Application::createControlPanel() {
    INITCOMMONCONTROLSEX commonControls{sizeof(commonControls), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&commonControls);
    uiFont_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    titleFont_ = CreateFontW(-18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    iconFont_ = CreateFontW(-18, 0, 0, 0, FW_LIGHT, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI Symbol");

    const auto addTab = [&](const wchar_t* text, int id, DWORD extra = 0) {
        HWND tab = createButton(text, id, 0, 0, 42, 17,
                                BS_AUTORADIOBUTTON | BS_PUSHLIKE | extra);
        ribbonTabButtons_.push_back(tab);
        return tab;
    };
    addTab(L"M", CmdTabFile, WS_GROUP);
    addTab(L"Çizim", CmdTabDrawing);
    addTab(L"Düzenle", CmdTabModify);
    addTab(L"Görünüm", CmdTabView);
    addTab(L"Yardımcılar", CmdTabAids);

    const auto addCommand = [&](const wchar_t* text, int id, DWORD style = BS_PUSHBUTTON) {
        HWND button = createButton(text, id, 0, 0, 40, 40, style | BS_MULTILINE);
        ribbonCommandButtons_.push_back(button);
        return button;
    };

    addCommand(L"＋", CmdNew);
    addCommand(L"▣", CmdOpen);
    addCommand(L"▤", CmdSave);
    addCommand(L"⇩", CmdImportDxf);
    addCommand(L"⇧", CmdExportDxf);

    lineButton_ = addCommand(L"╱", CmdLine, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    polylineButton_ = addCommand(L"⌁", CmdPolyline, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    rectangleButton_ = addCommand(L"□", CmdRectangle, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    circleButton_ = addCommand(L"○", CmdCircle, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    face3DButton_ = addCommand(L"▱", CmdFace3D, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    columnButton_ = addCommand(L"▮", CmdColumn, BS_AUTOCHECKBOX | BS_PUSHLIKE);

    addCommand(L"◇", CmdCube);
    addCommand(L"△", CmdPyramid);
    addCommand(L"⬤", CmdCylinder);
    addCommand(L"⌂", CmdResetView);
    view3DButton_ = addCommand(L"3B", CmdView3D, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    workPlaneButton_ = addCommand(L"▱", CmdWorkPlane, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    addCommand(L"⤢", CmdZoomExtents);
    zoomWindowButton_ = addCommand(L"⌗", CmdZoomWindow, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    visualStyleButton_ = addCommand(L"◇", CmdVisualStyle);
    standardViewButton_ = addCommand(L"▦", CmdStandardView);
    addCommand(L"📋", CmdProperties, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    addCommand(L"🔍", CmdFilterPopup, BS_PUSHBUTTON);

    snapButton_ = addCommand(L"◎", CmdOsnap, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    gridSnapButton_ = addCommand(L"#", CmdGridSnap, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    dynamicInputButton_ = addCommand(L"123", CmdDynamicInput, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    snapSettingsButton_ = addCommand(L"☑", CmdSnapSettings, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    polarTrackingButton_ = addCommand(L"∠", CmdPolarTracking, BS_AUTOCHECKBOX | BS_PUSHLIKE);

    neutralButton_ = addCommand(L"↖", CmdNeutral, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    moveButton_ = addCommand(L"↔", CmdMove, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    copyButton_ = addCommand(L"⧉", CmdCopy, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    copyLinearButton_ = addCommand(L"⧉Δ", CmdCopyLinear, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    moveLinearButton_ = addCommand(L"⇥Δ", CmdMoveLinear, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    offsetButton_ = addCommand(L"⇶", CmdOffset, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    mirrorButton_ = addCommand(L"◁│▷", CmdMirror, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    deleteButton_ = addCommand(L"✕", CmdDelete, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    linearArrayButton_ = addCommand(L"▦", CmdLinearArray, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    polarArrayButton_ = addCommand(L"◌", CmdPolarArray, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    trimButton_ = addCommand(L"✂", CmdTrim, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    extendButton_ = addCommand(L"↗", CmdExtend, BS_AUTOCHECKBOX | BS_PUSHLIKE);
    filletButton_ = addCommand(L"⌒", CmdFillet, BS_AUTOCHECKBOX | BS_PUSHLIKE);

    canvas_ = CreateWindowExW(WS_EX_CLIENTEDGE, canvasClassName, nullptr,
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                              0, ribbonHeight, 800, 600, window_, nullptr, instance_, this);
    status_ = CreateWindowExW(0, L"STATIC", nullptr,
                              WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SS_LEFT | SS_CENTERIMAGE,
                              0, 700, 1000, statusHeight, window_, nullptr, instance_, nullptr);
    SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    // Tooltip control for all ribbon buttons
    tooltipWnd_ = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr,
                                   WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                   CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                   window_, nullptr, instance_, nullptr);
    if (tooltipWnd_) {
        SendMessageW(tooltipWnd_, TTM_SETMAXTIPWIDTH, 0, 300);
        // Register every ribbon button with the tooltip
        std::vector<std::pair<HWND, std::wstring>> tooltips;
        auto regTT = [&](HWND btn, const wchar_t* tip) {
            if (btn) tooltips.push_back({btn, tip});
        };
        regTT(GetDlgItem(window_, CmdNew), L"Yeni");
        regTT(GetDlgItem(window_, CmdOpen), L"Aç");
        regTT(GetDlgItem(window_, CmdSave), L"Kaydet");
        regTT(GetDlgItem(window_, CmdImportDxf), L"DXF Aç");
        regTT(GetDlgItem(window_, CmdExportDxf), L"DXF Yaz");
        regTT(GetDlgItem(window_, CmdLine), L"Çizgi");
        regTT(GetDlgItem(window_, CmdPolyline), L"Polyline");
        regTT(GetDlgItem(window_, CmdRectangle), L"Dikdörtgen");
        regTT(GetDlgItem(window_, CmdCircle), L"Daire");
        regTT(GetDlgItem(window_, CmdFace3D), L"3DFACE");
        regTT(GetDlgItem(window_, CmdCube), L"Küp");
        regTT(GetDlgItem(window_, CmdPyramid), L"Piramit");
        regTT(GetDlgItem(window_, CmdCylinder), L"Silindir");
        regTT(GetDlgItem(window_, CmdResetView), L"Sıfırla");
        regTT(GetDlgItem(window_, CmdView3D), L"2B / 3B");
        regTT(GetDlgItem(window_, CmdWorkPlane), L"Düzlem");
        regTT(GetDlgItem(window_, CmdZoomExtents), L"Extents");
        regTT(GetDlgItem(window_, CmdZoomWindow), L"Pencere");
        regTT(GetDlgItem(window_, CmdVisualStyle), L"Wireframe");
        regTT(GetDlgItem(window_, CmdStandardView), L"Görünüş");
        regTT(GetDlgItem(window_, CmdProperties), L"Özellikler");
        regTT(GetDlgItem(window_, CmdFilterPopup), L"Filtrele");
        regTT(GetDlgItem(window_, CmdOsnap), L"OSNAP F3");
        regTT(GetDlgItem(window_, CmdGridSnap), L"Grid F9");
        regTT(GetDlgItem(window_, CmdDynamicInput), L"Dinamik");
        regTT(GetDlgItem(window_, CmdSnapSettings), L"Snap Türleri");
        regTT(GetDlgItem(window_, CmdPolarTracking), L"Polar F10");
        regTT(GetDlgItem(window_, CmdNeutral), L"Pasif");
        regTT(GetDlgItem(window_, CmdMove), L"Taşı");
        regTT(GetDlgItem(window_, CmdCopy), L"Kopyala");
        regTT(GetDlgItem(window_, CmdCopyLinear), L"Doğrusal kopyala: secim + iki nokta; hedef adiminda \"dx,dy,dz\" yazilirsa X/Y/Z mesafesiyle kopyalar (coklu)");
        regTT(GetDlgItem(window_, CmdMoveLinear), L"Doğrusal taşı: secim + iki nokta; hedef adiminda \"dx,dy,dz\" yazilirsa X/Y/Z mesafesiyle taşır");
        regTT(GetDlgItem(window_, CmdOffset), L"Ofset");
        regTT(GetDlgItem(window_, CmdMirror), L"Ayna");
        regTT(GetDlgItem(window_, CmdDelete), L"Sil");
        regTT(GetDlgItem(window_, CmdLinearArray), L"Doğrusal");
        regTT(GetDlgItem(window_, CmdPolarArray), L"Dairesel");
        regTT(GetDlgItem(window_, CmdTrim), L"Trim");
        regTT(GetDlgItem(window_, CmdExtend), L"Extend");
        regTT(GetDlgItem(window_, CmdFillet), L"Fillet");
        for (const auto& [btn, tip] : tooltips) {
            TOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = window_;
            ti.uId = reinterpret_cast<UINT_PTR>(btn);
            ti.lpszText = const_cast<wchar_t*>(tip.c_str());
            SendMessageW(tooltipWnd_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        }
    }
    dxfProgressBar_ = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
                                      WS_CHILD | WS_CLIPSIBLINGS | PBS_SMOOTH,
                                      0, 0, 280, statusHeight - 6, window_,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdDxfProgress)), instance_, nullptr);
    SendMessageW(dxfProgressBar_, PBM_SETRANGE32, 0, 100);
    snapPanel_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"  Aktif Nesne Yakalamaları",
                                 WS_CHILD | WS_CLIPSIBLINGS | SS_LEFT,
                                 0, 0, 365, 250, window_, nullptr, instance_, nullptr);
    SendMessageW(snapPanel_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    for (std::size_t i = 0; i < snapChoices.size(); ++i) {
        snapTypeCheckboxes_[i] = CreateWindowExW(0, L"BUTTON", snapChoices[i].label,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            0, 0, 170, 27, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdSnapTypeFirst + static_cast<int>(i))),
            instance_, nullptr);
        SendMessageW(snapTypeCheckboxes_[i], WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        SendMessageW(snapTypeCheckboxes_[i], BM_SETCHECK, BST_CHECKED, 0);
        ShowWindow(snapTypeCheckboxes_[i], SW_HIDE);
    }
    const auto createStyleLabel = [&](const wchar_t* text) {
        HWND label = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                     0, 0, 120, 17, window_, nullptr, instance_, nullptr);
        SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        return label;
    };
    const auto createCombo = [&](int id, int width) {
        HWND combo = CreateWindowExW(WS_EX_CLIENTEDGE, WC_COMBOBOXW, nullptr,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_HASSTRINGS,
            0, 0, width, 220, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            instance_, nullptr);
        SendMessageW(combo, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        return combo;
    };
    styleLabels_[0] = createStyleLabel(L"Layer");
    styleLabels_[1] = createStyleLabel(L"Line Color");
    styleLabels_[2] = createStyleLabel(L"Line Type");
    layerCombo_ = createCombo(CmdLayerCombo, 150);
    colorCombo_ = createCombo(CmdColorCombo, 120);
    lineTypeCombo_ = createCombo(CmdLineTypeCombo, 130);
    profileCombo_ = createCombo(CmdProfileCombo, 150);
    styleLabels_[3] = createStyleLabel(L"Profil");
    profileButton_ = CreateWindowExW(0, L"BUTTON", L"Profil: KKR30*3",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 150, 24, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdProfileButton)),
        instance_, nullptr);
    if (profileButton_) {
        SendMessageW(profileButton_, WM_SETFONT,
                     reinterpret_cast<WPARAM>(uiFont_), TRUE);
    }
    // Popup liste: WS_POPUP — ribbon boyasinin altinda kalma ihtimali yok.
    profilePopup_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"LISTBOX", nullptr,
        WS_POPUP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        0, 0, 240, 420, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdProfilePopup)),
        instance_, nullptr);
    if (profilePopup_) {
        SendMessageW(profilePopup_, WM_SETFONT,
                     reinterpret_cast<WPARAM>(uiFont_), TRUE);
    }
    // Z-order: profil combosu ustte kalsin (ozel boyalı ribbonun altinda
    // kalma ihtimaline karsi).
    if (profileCombo_) SetWindowPos(profileCombo_, HWND_TOP, 0, 0, 0, 0,
                                    SWP_NOMOVE | SWP_NOSIZE);
    // Ebeveyn pencere cocuklarin uzerine boyamasin (WS_CLIPCHILDREN).
    SetWindowLongPtrW(window_, GWL_STYLE,
                      GetWindowLongPtrW(window_, GWL_STYLE) | WS_CLIPCHILDREN);
    for (const auto& choice : colorChoices)
        SendMessageW(colorCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label));
    for (const auto& choice : lineTypeChoices)
        SendMessageW(lineTypeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label));
    SendMessageW(colorCombo_, CB_SETCURSEL, 0, 0);
    SendMessageW(lineTypeCombo_, CB_SETCURSEL, 0, 0);
    refreshLayerCombo();
    refreshProfileCombo();

    // Properties panel (floating popup window with filter toggle)
    propsPanel_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Ozellikler",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        100, 100, 320, 400, window_, nullptr, instance_, nullptr);
    propsSearch_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        8, 8, 288, 25, propsPanel_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdPropsSearch)), instance_, nullptr);
    SendMessageW(propsSearch_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    SendMessageW(propsSearch_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Ozellik ara..."));
    ShowWindow(propsSearch_, SW_HIDE); // hidden until filter toggled
    propsList_ = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        8, 8, 288, 300, propsPanel_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdPropsList)), instance_, nullptr);
    SendMessageW(propsList_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    ListView_SetExtendedListViewStyle(propsList_, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    ListView_SetBkColor(propsList_, RGB(57, 68, 84));
    ListView_SetTextBkColor(propsList_, RGB(57, 68, 84));
    ListView_SetTextColor(propsList_, RGB(235, 240, 247));
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = const_cast<wchar_t*>(L"Ozellik");
    col.cx = 135;
    ListView_InsertColumn(propsList_, 0, &col);
    col.pszText = const_cast<wchar_t*>(L"Deger");
    col.cx = 135;
    ListView_InsertColumn(propsList_, 1, &col);
    // Toolbar: filter toggle + close buttons at top of client area
    propsClose_ = CreateWindowExW(0, L"BUTTON", L"\u00d7",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        252, 8, 28, 25, propsPanel_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdProperties)), instance_, nullptr);
    SendMessageW(propsClose_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    propsFilterBtn_ = CreateWindowExW(0, L"BUTTON", L"\U0001f50d",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        220, 8, 28, 25, propsPanel_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdPropsFilter)), instance_, nullptr);
    SendMessageW(propsFilterBtn_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    // Subclass popup to hide on close instead of destroy
    SetWindowLongPtrW(propsPanel_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetWindowLongPtrW(propsPanel_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(propsWndProc));

    // Filter popup (separate window for entity property filtering)
    filterPopup_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Filtrele",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        150, 150, 300, 230, window_, nullptr, instance_, nullptr);
    SetWindowLongPtrW(filterPopup_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetWindowLongPtrW(filterPopup_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(propsWndProc));
    // Labels
    auto makeLabel = [&](const wchar_t* text, int x, int y, int w, int h) {
        HWND lbl = CreateWindowExW(0, L"STATIC", text,
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            x, y, w, h, filterPopup_, nullptr, instance_, nullptr);
        SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        return lbl;
    };
    makeLabel(L"Katman:", 10, 12, 60, 25);
    makeLabel(L"Renk:", 10, 50, 60, 25);
    makeLabel(L"Uzunluk:", 10, 88, 60, 25);
    // Edit boxes
    filterLayerEdit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        75, 12, 180, 25, filterPopup_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdFilterPopup+1)), instance_, nullptr);
    SendMessageW(filterLayerEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    filterColorEdit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        75, 50, 180, 25, filterPopup_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdFilterPopup+2)), instance_, nullptr);
    SendMessageW(filterColorEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    filterLengthEdit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        75, 88, 180, 25, filterPopup_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdFilterPopup+3)), instance_, nullptr);
    SendMessageW(filterLengthEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    // Buttons
    filterBtnFind_ = CreateWindowExW(0, L"BUTTON", L"Bul",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        30, 140, 100, 32, filterPopup_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdFilterFind)), instance_, nullptr);
    SendMessageW(filterBtnFind_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    filterBtnSelect_ = CreateWindowExW(0, L"BUTTON", L"Sec",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        145, 140, 100, 32, filterPopup_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CmdFilterSelect)), instance_, nullptr);
    SendMessageW(filterBtnSelect_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    ShowWindow(filterPopup_, SW_HIDE);

    activateRibbonTab(RibbonTab::Drawing);
}

HWND Application::createButton(const wchar_t* text, int id, int x, int y, int width, int height, DWORD style) {
    const DWORD ownerDrawStyle = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
    HWND button = CreateWindowExW(0, L"BUTTON", text,
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | ownerDrawStyle,
                                   x, y, width, height, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   instance_, nullptr);
    SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    return button;
}

void Application::layoutChildren(int width, int height) {
    const HWND mainCanvasWindow = mainCanvas();
    if (!mainCanvasWindow || !status_) return;
    const int contentHeight = std::max(ribbonHeight + 1, height - statusHeight);
    MoveWindow(mainCanvasWindow, 0, ribbonHeight, std::max(1, width),
               std::max(1, contentHeight - ribbonHeight), TRUE);
    const bool showProgress = dxfImportInProgress_ && dxfProgressBar_;
    const int progressWidth = std::min(300, std::max(180, width / 4));
    MoveWindow(status_, 0, contentHeight, showProgress ? std::max(1, width - progressWidth - 6) : width,
               statusHeight, TRUE);
    if (dxfProgressBar_) {
        MoveWindow(dxfProgressBar_, std::max(0, width - progressWidth), contentHeight + 3,
                   progressWidth - 4, statusHeight - 6, TRUE);
        ShowWindow(dxfProgressBar_, showProgress ? SW_SHOW : SW_HIDE);
    }
    if (snapPanel_) {
        const int panelX = std::max(8, width - 375);
        const int panelY = ribbonHeight + 8;
        MoveWindow(snapPanel_, panelX, panelY, 365, 250, TRUE);
        for (std::size_t i = 0; i < snapTypeCheckboxes_.size(); ++i) {
            const int column = static_cast<int>(i / 7);
            const int row = static_cast<int>(i % 7);
            MoveWindow(snapTypeCheckboxes_[i], panelX + 10 + column * 176,
                       panelY + 27 + row * 29, 170, 27, TRUE);
        }
        updateSnapPanelVisibility();
    }

    int tabX = 8;
    for (std::size_t i = 0; i < ribbonTabButtons_.size(); ++i) {
        wchar_t label[64]{};
        GetWindowTextW(ribbonTabButtons_[i], label, 63);
        HDC dc = GetDC(ribbonTabButtons_[i]);
        HGDIOBJ old = SelectObject(dc, uiFont_);
        SIZE sz{};
        GetTextExtentPoint32W(dc, label, static_cast<int>(wcslen(label)), &sz);
        SelectObject(dc, old);
        ReleaseDC(ribbonTabButtons_[i], dc);
        const int tabW = sz.cx + 24; // text width + generous padding
        const int tabH = sz.cy + 12;
        MoveWindow(ribbonTabButtons_[i], tabX, 4, tabW, tabH, TRUE);
        tabX += tabW + 4;
    }
    const auto geometry = RibbonLayout::layout(activeRibbonTab_, width);
    for (const auto& item : geometry.commandButtons) {
        if (HWND button = GetDlgItem(window_, item.commandId)) {
            const auto& r = item.rect;
            MoveWindow(button, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
        }
    }
    const int commandsRight = geometry.commandButtons.empty() ? 350 : geometry.commandButtons.back().rect.right;
    // 4. sutun (Profil) icin sag bosluk buyutuldu — dar pencerelerde
    // combo ekran disina tasiyordu (gorunmez dropdown hatasi).
    const int styleX = std::min(std::max(commandsRight + 24, 365), std::max(365, width - 570));
    const std::array<int, 4> xPositions{{styleX, styleX + 148, styleX + 268, styleX + 388}};
    const std::array<int, 4> widths{{140, 110, 110, 150}};
    for (std::size_t i = 0; i < styleLabels_.size(); ++i) {
        if (styleLabels_[i]) MoveWindow(styleLabels_[i], xPositions[i], 65, widths[i], 17, TRUE);
    }
    if (layerCombo_) MoveWindow(layerCombo_, xPositions[0], 83, widths[0], 220, TRUE);
    if (colorCombo_) MoveWindow(colorCombo_, xPositions[1], 83, widths[1], 220, TRUE);
    if (lineTypeCombo_) MoveWindow(lineTypeCombo_, xPositions[2], 83, widths[2], 220, TRUE);
    if (profileCombo_) MoveWindow(profileCombo_, xPositions[3], 83, widths[3], 220, TRUE);
    if (profileButton_) MoveWindow(profileButton_, xPositions[3], 81, widths[3], 25, TRUE);

#ifndef NDEBUG
    // --- Overlap validation rule ---
    // Collect all ribbon child rects and verify no two intersect.
    // This catches layout bugs at window resize / tab switch.
    auto rectsOverlap = [](RECT a, RECT b) -> bool {
        return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
    };
    std::vector<std::pair<HWND, RECT>> ribbonRects;
    auto addRect = [&](HWND hwnd, POINT offset) {
        if (!hwnd) return;
        RECT r{};
        if (GetWindowRect(hwnd, &r)) {
            MapWindowPoints(HWND_DESKTOP, window_, reinterpret_cast<POINT*>(&r), 2);
            r.left += offset.x; r.right += offset.x;
            r.top += offset.y; r.bottom += offset.y;
            ribbonRects.push_back({hwnd, r});
        }
    };
    POINT zero{};
    for (HWND btn : ribbonTabButtons_) addRect(btn, zero);
    for (const auto& item : geometry.commandButtons) {
        if (HWND btn = GetDlgItem(window_, item.commandId)) addRect(btn, zero);
    }
    for (std::size_t i = 0; i < styleLabels_.size(); ++i) addRect(styleLabels_[i], zero);
    addRect(layerCombo_, zero);
    addRect(colorCombo_, zero);
    addRect(lineTypeCombo_, zero);
    for (std::size_t i = 0; i < ribbonRects.size(); ++i) {
        for (std::size_t j = i + 1; j < ribbonRects.size(); ++j) {
            if (rectsOverlap(ribbonRects[i].second, ribbonRects[j].second)) {
                wchar_t buf[256]{};
                swprintf(buf, 255, L"OVERLAP: %p vs %p at (%d,%d,%d,%d) & (%d,%d,%d,%d)\n",
                         ribbonRects[i].first, ribbonRects[j].first,
                         ribbonRects[i].second.left, ribbonRects[i].second.top,
                         ribbonRects[i].second.right, ribbonRects[i].second.bottom,
                         ribbonRects[j].second.left, ribbonRects[j].second.top,
                         ribbonRects[j].second.right, ribbonRects[j].second.bottom);
                OutputDebugStringW(buf);
            }
        }
    }
    // Command buttons must not extend below ribbon height
    for (const auto& item : geometry.commandButtons) {
        if (item.rect.bottom > RibbonLayout::height) {
            wchar_t buf[128]{};
            swprintf(buf, 127, L"OVERFLOW: cmd %d bottom %d > ribbon %d\n",
                     item.commandId, item.rect.bottom, RibbonLayout::height);
            OutputDebugStringW(buf);
        }
    }
#endif

}

void Application::updateSnapPanelVisibility() {
    if (snapPanel_) ShowWindow(snapPanel_, snapPanelOpen_ ? SW_SHOW : SW_HIDE);
    for (HWND checkbox : snapTypeCheckboxes_)
        if (checkbox) ShowWindow(checkbox, snapPanelOpen_ ? SW_SHOW : SW_HIDE);
    if (snapPanelOpen_) {
        SetWindowPos(snapPanel_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        for (HWND checkbox : snapTypeCheckboxes_)
            if (checkbox) SetWindowPos(checkbox, HWND_TOP, 0, 0, 0, 0,
                                       SWP_NOMOVE | SWP_NOSIZE);
    }
}

void Application::updatePropertiesPanel() {
    if (!propsPanel_) return;
    if (propsPanelOpen_) {
        ShowWindow(propsPanel_, SW_SHOW);
        SetWindowPos(propsPanel_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(propsPanel_, SW_HIDE);
        return;
    }

    if (!propsPanelOpen_ || !propsList_) return;
    // Layout: list starts at top if filter hidden, or below filter box if shown
    const bool filterVisible = IsWindowVisible(propsSearch_);
    const int listTop = filterVisible ? 38 : 8;
    RECT rc; GetClientRect(propsPanel_, &rc);
    if (filterVisible) MoveWindow(propsSearch_, 8, 8, std::max(1, static_cast<int>(rc.right) - 16), 25, TRUE);
    MoveWindow(propsList_, 8, listTop, std::max(1, static_cast<int>(rc.right) - 16), std::max(1, static_cast<int>(rc.bottom) - listTop - 8), TRUE);

    ListView_DeleteAllItems(propsList_);

    // If nothing selected, show a hint
    if (selectedModels_.empty()) {
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.pszText = const_cast<wchar_t*>(L"Secili obje yok");
        item.iItem = 0;
        ListView_InsertItem(propsList_, &item);
        return;
    }

    // Gather properties from first selected entity
    const auto& model = document_.models()[selectedModels_.front()];
    const auto& props = model.properties();
    const auto& verts = model.vertices();

    struct Prop { std::wstring name; std::wstring value; };
    std::vector<Prop> properties;

    // Entity type
    if (model.isFace3D()) properties.push_back({L"Tip", L"3DFACE"});
    else if (model.isPointEntity()) properties.push_back({L"Tip", L"NOKTA"});
    else properties.push_back({L"Tip", L"CIZGI"});

    // Basic properties
    properties.push_back({L"Katman", utf8ToWide(props.layer)});
    properties.push_back({L"Renk indeksi", std::to_wstring(props.colorIndex)});
    properties.push_back({L"Cizgi tipi", utf8ToWide(props.lineType)});
    properties.push_back({L"Cizgi kalinligi", std::to_wstring(props.lineWeight)});
    if (props.trueColor)
        properties.push_back({L"Gercek renk", std::to_wstring(*props.trueColor)});

    // Geometry
    if (verts.size() >= 2) {
        auto fmt = [](const Vec3& v) {
            return std::to_wstring(v.x) + L", " + std::to_wstring(v.y) + L", " + std::to_wstring(v.z);
        };
        properties.push_back({L"Baslangic", fmt(verts.front())});
        properties.push_back({L"Bitis", fmt(verts.back())});
        if (verts.size() == 2) {
            double dx = verts[1].x - verts[0].x;
            double dy = verts[1].y - verts[0].y;
            double dz = verts[1].z - verts[0].z;
            double len = std::sqrt(dx*dx + dy*dy + dz*dz);
            properties.push_back({L"Uzunluk", std::to_wstring(len)});
        }
    }

    // UNIVERSAL COMPONENT: secili alt nesne (levha/bulon display) bir parametrik
    // component'a aitse tip + TUM parametreleri goster. Bu, levha seciliyken
    // baglantinin tek bir component olarak yonetildigini kullaniciya gosterir;
    // duzenleme cift tik diyaloguyla (setSelectedComponentParams) yapilir.
    {
        ComponentInstanceRecord comp;
        if (selectedComponentInstance(comp)) {
            const ComponentType* type = ComponentRegistry::instance().findType(comp.typeId);
            properties.push_back({L"Bilesen", type ? type->displayName : comp.typeId});
            properties.push_back({L"Bilesen tipi", comp.typeId});
            properties.push_back({L"Bilesen Id", std::to_wstring(comp.id)});
            if (type) {
                const auto aligned = alignParamsToSpecs(type->params, comp.params);
                for (const auto& spec : type->params) {
                    const CompParam* p = findParam(aligned, spec.name);
                    if (!p) continue;
                    std::wstring text;
                    std::visit([&](const auto& v) {
                        using T = std::decay_t<decltype(v)>;
                        if constexpr (std::is_same_v<T, std::wstring>) text = v;
                        else if constexpr (std::is_same_v<T, bool>) text = v ? L"true" : L"false";
                        else if constexpr (std::is_same_v<T, EntityId>) text = std::to_wstring(v);
                        else text = std::to_wstring(v);
                    }, p->value);
                    if (!spec.unit.empty()) text += L" " + spec.unit;
                    properties.push_back({spec.name, text});
                }
            }
        }
    }

    // Filter: search across ALL models and select matching ones
    wchar_t filter[256]{};
    if (propsSearch_) GetWindowTextW(propsSearch_, filter, 256);
    std::wstring filterStr(filter);
    
    if (!filterStr.empty()) {
        // Search all entities for matching properties
        std::wstring lowerFilter = filterStr;
        for (auto& c : lowerFilter) c = std::towlower(c);
        
        std::vector<std::size_t> matched;
        for (std::size_t idx = 0; idx < document_.models().size(); ++idx) {
            const auto& m = document_.models()[idx];
            const auto& p = m.properties();
            // Check layer name
            std::wstring layer = utf8ToWide(p.layer);
            for (auto& c : layer) c = std::towlower(c);
            if (layer.find(lowerFilter) != std::wstring::npos) {
                matched.push_back(idx); continue;
            }
            // Check color index
            if (std::to_wstring(p.colorIndex).find(lowerFilter) != std::wstring::npos) {
                matched.push_back(idx); continue;
            }
            // Check line type
            std::wstring ltype = utf8ToWide(p.lineType);
            for (auto& c : ltype) c = std::towlower(c);
            if (ltype.find(lowerFilter) != std::wstring::npos) {
                matched.push_back(idx); continue;
            }
            // Check length for 2-vertex models
            const auto& v = m.vertices();
            if (v.size() == 2) {
                double dx = v[1].x - v[0].x, dy = v[1].y - v[0].y, dz = v[1].z - v[0].z;
                double len = std::sqrt(dx*dx + dy*dy + dz*dz);
                std::wstring lenStr = std::to_wstring(len);
                // Truncate for matching
                if (lenStr.find(lowerFilter) != std::wstring::npos) {
                    matched.push_back(idx); continue;
                }
            }
            // Also check coordinates
            for (const auto& vert : v) {
                std::wstring coord = std::to_wstring(vert.x) + L"," + std::to_wstring(vert.y);
                if (coord.find(lowerFilter) != std::wstring::npos) {
                    matched.push_back(idx); goto next_model;
                }
            }
            next_model:;
        }
        selectedModels_ = matched;
        
        // Show match count and first entity details
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.pszText = const_cast<wchar_t*>(L"Eslesen obje");
        item.iItem = 0;
        ListView_InsertItem(propsList_, &item);
        ListView_SetItemText(propsList_, 0, 1, const_cast<wchar_t*>(std::to_wstring(matched.size()).c_str()));
        
        if (!matched.empty()) {
            // Append first matched entity's properties
            goto show_properties;
        }
        return;
    }
    
    show_properties:
    int row = ListView_GetItemCount(propsList_);
    for (const auto& prop : properties) {
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = row;
        item.iSubItem = 0;
        item.pszText = const_cast<wchar_t*>(prop.name.c_str());
        ListView_InsertItem(propsList_, &item);
        ListView_SetItemText(propsList_, row, 1, const_cast<wchar_t*>(prop.value.c_str()));
        ++row;
    }
}

void Application::activateRibbonTab(RibbonTab tab) {
    activeRibbonTab_ = tab;
    for (HWND button : ribbonCommandButtons_) ShowWindow(button, SW_HIDE);
    const bool showProperties = tab == RibbonTab::Drawing || tab == RibbonTab::Modify;
    for (std::size_t i = 0; i < styleLabels_.size(); ++i)
        if (styleLabels_[i]) ShowWindow(styleLabels_[i],
            showProperties || i == 3 ? SW_SHOW : SW_HIDE);
    if (layerCombo_) ShowWindow(layerCombo_, showProperties ? SW_SHOW : SW_HIDE);
    if (colorCombo_) ShowWindow(colorCombo_, showProperties ? SW_SHOW : SW_HIDE);
    if (lineTypeCombo_) ShowWindow(lineTypeCombo_, showProperties ? SW_SHOW : SW_HIDE);
    // Native controls remain as a standalone fallback. The shipped Qt shell
    // uses its own always-visible profile toolbar.
    if (profileCombo_) ShowWindow(profileCombo_, SW_SHOW);
    if (profileButton_) ShowWindow(profileButton_, SW_SHOW);
    const auto geometry = RibbonLayout::layout(tab, window_ ? [] (HWND window) {
        RECT client{}; GetClientRect(window, &client); return std::max(1L, client.right);
    }(window_) : 1280);
    for (const auto& item : geometry.commandButtons) {
        if (HWND button = GetDlgItem(window_, item.commandId)) {
            const auto& r = item.rect;
            MoveWindow(button, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
            ShowWindow(button, SW_SHOW);
        }
    }
    for (std::size_t i = 0; i < ribbonTabButtons_.size(); ++i)
        SendMessageW(ribbonTabButtons_[i], BM_SETCHECK,
                     i == static_cast<std::size_t>(tab) ? BST_CHECKED : BST_UNCHECKED, 0);
    if (window_) InvalidateRect(window_, nullptr, TRUE);
}

void Application::paintRibbon() {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window_, &paint);
    RECT client{};
    GetClientRect(window_, &client);
    HBRUSH titleBrush = CreateSolidBrush(RGB(31, 38, 48));
    HBRUSH commandBrush = CreateSolidBrush(RGB(58, 69, 85));
    HBRUSH dividerBrush = CreateSolidBrush(RGB(76, 89, 108));
    RECT ribbon{0, 0, client.right, ribbonHeight};
    FillRect(dc, &ribbon, titleBrush);
    RECT commandBand{0, 34, client.right, ribbonHeight};
    FillRect(dc, &commandBand, commandBrush);
    RECT bandLine{0, 33, client.right, 34};
    FillRect(dc, &bandLine, dividerBrush);

    const auto geometry = RibbonLayout::layout(activeRibbonTab_, std::max(1L, client.right));
    const auto oldFont = SelectObject(dc, uiFont_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(225, 232, 241));
    RECT title{160, 3, client.right - 160, 30};
    DrawTextW(dc, L"MODEL MAKER — PROFESSIONAL CAD", -1, &title,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SetTextColor(dc, RGB(220, 227, 236));
    for (const auto& group : geometry.groups) {
        RECT divider{group.rect.right - 1, group.rect.top + 3,
                     group.rect.right, group.rect.bottom - 4};
        FillRect(dc, &divider, dividerBrush);
        RECT caption{group.rect.left, group.rect.bottom - 21,
                     group.rect.right - 2, group.rect.bottom - 2};
        DrawTextW(dc, group.label.c_str(), -1, &caption,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    SelectObject(dc, oldFont);
    DeleteObject(dividerBrush);
    DeleteObject(commandBrush);
    DeleteObject(titleBrush);
    EndPaint(window_, &paint);
}

void Application::drawOwnerButton(const DRAWITEMSTRUCT& item) {
    const int id = GetDlgCtrlID(item.hwndItem);
    const bool appButton = id == CmdTabFile;
    const bool tabButton = id >= CmdTabFile && id <= CmdTabAids;
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const bool checked = SendMessageW(item.hwndItem, BM_GETCHECK, 0, 0) == BST_CHECKED;
    COLORREF background = tabButton ? RGB(31, 38, 48) : RGB(58, 69, 85);
    if (appButton) background = selected ? RGB(230, 36, 86) : RGB(215, 24, 75);
    else if (selected) background = RGB(77, 92, 113);
    else if (checked) background = RGB(54, 101, 139);
    HBRUSH backgroundBrush = CreateSolidBrush(background);
    FillRect(item.hDC, &item.rcItem, backgroundBrush);
    DeleteObject(backgroundBrush);

    RECT content = item.rcItem;
    if (selected) OffsetRect(&content, 1, 1);
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, (item.itemState & ODS_DISABLED)
        ? RGB(135, 145, 158) : RGB(231, 237, 245));
    wchar_t label[128]{};
    GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
    const std::wstring text(label);
    if (appButton) {
        HGDIOBJ old = SelectObject(item.hDC, titleFont_);
        DrawTextW(item.hDC, text.c_str(), -1, &content,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(item.hDC, old);
    } else if (tabButton) {
        HGDIOBJ old = SelectObject(item.hDC, uiFont_);
        DrawTextW(item.hDC, text.c_str(), -1, &content,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(item.hDC, old);
        if (checked) {
            HBRUSH accent = CreateSolidBrush(RGB(71, 174, 227));
            RECT underline{item.rcItem.left + 7, item.rcItem.bottom - 2,
                           item.rcItem.right - 7, item.rcItem.bottom};
            FillRect(item.hDC, &underline, accent);
            DeleteObject(accent);
        }
    } else {
        // Icon-only button: center the text in the full button rect
        HGDIOBJ old = SelectObject(item.hDC, iconFont_);
        DrawTextW(item.hDC, text.c_str(), -1, &content,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(item.hDC, old);
        if (checked || selected) {
            HBRUSH borderBrush = CreateSolidBrush(checked ? RGB(99, 181, 225) : RGB(110, 127, 150));
            FrameRect(item.hDC, &item.rcItem, borderBrush);
            DeleteObject(borderBrush);
        }
    }
    if (item.itemState & ODS_FOCUS) {
        RECT focus = item.rcItem;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(item.hDC, &focus);
    }
}


static void trimExtendLog(const std::wstring& message) noexcept {
    try {
        std::ofstream log("model-maker-trim.log", std::ios::app);
        log << "[" << GetTickCount() << "] " << wideToUtf8(message) << "\n";
    } catch (...) {
    }
}

LRESULT CALLBACK Application::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    Application* app = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<Application*>(create->lpCreateParams);
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    } else {
        app = reinterpret_cast<Application*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    }
    return app ? app->handleMessage(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK Application::canvasProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    Application* app = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<Application*>(create->lpCreateParams);
        // Ikincil viewport olusturulurken aktif canvas_ EZILMEZ.
        if (!app->creatingViewportCanvas_) app->canvas_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    } else {
        app = reinterpret_cast<Application*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    }
    if (!app) return DefWindowProcW(window, message, wParam, lParam);
    return app->routeCanvasMessage(window, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// COKLU VIEWPORT. Tum tuvaller ayni Application'i paylasir; gorunuse ozgu
// alanlar (canvas_, camera_, mode_, renderer_, workPlane_, viewDef_) AKTIF
// viewport'tadir. Bir tuvale girdi gelince o viewport aktif edilir ve mesaj
// ana isleyiciye (handleCanvasMessage) aynen gider -> tum komutlar/kisayollar/
// snap/gumball/secim her pencerede BIREBIR ayni calisir. Pasif tuvallerin
// WM_PAINT'i alanlari gecici takasla kendi kamerasiyla cizilir.
// ---------------------------------------------------------------------------
void Application::ensureViewRegistry() {
    if (!views_.empty()) return;
    views_.push_back(std::make_unique<ViewportState>()); // [0] ana; alanlar uyelerde
    activeView_ = 0;
}

std::optional<std::size_t> Application::viewIndexOf(HWND canvas) const {
    if (!canvas) return std::nullopt;
    if (views_.empty()) return canvas == canvas_ ? std::optional<std::size_t>{0} : std::nullopt;
    for (std::size_t i = 0; i < views_.size(); ++i) {
        const HWND h = (i == activeView_) ? canvas_ : views_[i]->canvas;
        if (h == canvas) return i;
    }
    return std::nullopt;
}

void Application::swapViewFields(ViewportState& slot) {
    std::swap(canvas_, slot.canvas);
    std::swap(camera_, slot.camera);
    std::swap(mode_, slot.mode);
    std::swap(renderer_, slot.renderer);
    std::swap(workPlane_, slot.workPlane);
    std::swap(viewDef_, slot.viewDef);
    std::swap(visualStyle_, slot.visualStyle); // stil de pencereye ozgu
}

void Application::applyPickFilter() {
    if (viewDef_) {
        const ViewDefinition slab = *viewDef_;
        document_.setPickFilter([slab](const Bounds3& b) { return boundsInViewSlab(b, slab); });
    } else {
        document_.setPickFilter({});
    }
}

void Application::activateViewport(std::size_t index) {
    ensureViewRegistry();
    if (index >= views_.size() || index == activeView_) return;
    // Yarim kalan gorunuse-ozgu etkilesimler (ekran koordinatli) eski
    // pencerede kalir: kamera surukleme / pencere secimi / zoom penceresi.
    if (rotating_ || panning2D_ || viewCubeManipulating_ || ctrlRotatePending_) ReleaseCapture();
    rotating_ = panning2D_ = viewCubeManipulating_ = false;
    ctrlRotatePending_ = false;
    viewCubePressedView_.reset();
    selectionFirstCorner_.reset();
    zoomWindowFirstCorner_.reset();
    // ViewCube gecis animasyonu da pencereye ozgu: takasda iptal.
    viewCubeAnimActive_ = false;
    viewCubeAnimTarget_.reset();
    viewCubeHoverValid_ = false;
    KillTimer(window_, 9);
    wheelNavigating_ = false;
    snapPreviewActive_ = false;
    hover_.reset();
    if (gumballDrag_ != GumballHandle::None) gumballCancelDrag();
    const HWND oldCanvas = canvas_;
    swapViewFields(*views_[activeView_]); // eski aktifin alanlarini yuvasina koy
    activeView_ = index;
    swapViewFields(*views_[activeView_]); // yeni aktifin alanlarini uyelere al
    applyPickFilter();
    if (oldCanvas) InvalidateRect(oldCanvas, nullptr, FALSE); // eski hover/izleri sil
    updateControls();
}

LRESULT Application::routeCanvasMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    const auto index = viewIndexOf(window);
    if (!index) return DefWindowProcW(window, message, wParam, lParam);
    if (*index != activeView_) {
        switch (message) {
        case WM_PAINT: paintPassiveViewport(*index); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (*index == 0 && renderBackend_) renderBackend_->resize(LOWORD(lParam), HIWORD(lParam));
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_SETCURSOR:
        case WM_NCHITTEST:
        case WM_NCDESTROY:
        case WM_CAPTURECHANGED:
            return DefWindowProcW(window, message, wParam, lParam);
        case WM_DESTROY:
            removeViewport(*index);
            return 0;
        default:
            // Kullanici girdisi / odak: bu viewport aktif olur, mesaj ana
            // isleyiciye aynen gider.
            if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
                (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
                message == WM_SETFOCUS || message == WM_MOUSEWHEEL) {
                // Fare yakalamasi baska tuvaldeyse (surukleme) gecis yapma.
                const HWND capture = GetCapture();
                if (message == WM_MOUSEMOVE && capture && capture != window) return 0;
                activateViewport(*index);
                // Odak bizim tuvallerimizden birindeyse imlecin altindakine
                // tasi (klavye komutlari/koordinat girisi o pencerede devam).
                if (message == WM_MOUSEMOVE && viewIndexOf(GetFocus())) SetFocus(window);
                break;
            }
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }
    if (message == WM_DESTROY && *index != 0) {
        removeViewport(*index);
        return 0;
    }
    const LRESULT result = handleCanvasMessage(message, wParam, lParam);
    if (message != WM_PAINT) syncPassiveViewports();
    return result;
}

void Application::syncPassiveViewports() {
    // Belge / secim / stil degistiyse diger pencereleri tazele (ucuz imza;
    // her fare hareketinde tum pencereleri yeniden cizmez).
    if (views_.size() < 2) return;
    std::uint64_t signature = document_.revision() * 1000003ull;
    signature ^= static_cast<std::uint64_t>(selectedModels_.size()) * 0x9E3779B97F4A7C15ull;
    for (const auto index : selectedModels_) signature = signature * 31u + index + 1u;
    // Gorsel stil ARTIK VIEWPORT BASINA (Alt+1..4 yalniz aktif pencereyi
    // degistirir): imzaya yalniz PASIF pencerelerin kendi stilleri girer —
    // aktif pencerenin stilini degistirmek digerlerini tazelemez.
    for (std::size_t i = 0; i < views_.size(); ++i) {
        if (i == activeView_) continue; // aktif yuvada yer tutucu durur
        signature = signature * 1000003ull + static_cast<std::uint64_t>(views_[i]->visualStyle) + 11u;
    }
    if (signature == passiveSignature_) return;
    passiveSignature_ = signature;
    invalidateOtherViewports();
}

void Application::invalidateOtherViewports() {
    for (std::size_t i = 0; i < views_.size(); ++i) {
        if (i == activeView_) continue;
        if (views_[i]->canvas) InvalidateRect(views_[i]->canvas, nullptr, FALSE);
    }
}

void Application::paintPassiveViewport(std::size_t index) {
    // Gecici takas: pasif pencere kendi kamera/renderer'iyla, ortak belge ve
    // ortak secimle cizilir; komut onizlemeleri (imlec konumu aktif
    // pencereye ait) gizlenir. GL kullanilmaz (saf GDI).
    ViewportState& slot = *views_[index];
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(slot.canvas, &paint);
    if (!dc) return;
    RECT client{};
    GetClientRect(slot.canvas, &client);
    if (client.right > 0 && client.bottom > 0 && slot.renderer) {
        DraftView view = draftView(); // ortak durum (secim, komut)
        view.visualStyle = slot.visualStyle; // stil bu pencereye ait, aktifin degil
        // Donus merkezi de bu pencerenin KENDI kamerasindan gelir (aktifin
        // degil): pivot kamerayla birlikte viewport takasinda tasinir.
        view.orbitPivotVisible = slot.camera.hasOrbitPivot();
        if (const auto& pivot = slot.camera.orbitPivot()) view.orbitPivot = *pivot;
        view.cursor.reset();
        view.hoverModel.reset();
        view.hoverCutModifier.reset();
        view.hoverFaceModel.reset();
        view.hoverFaceIndices.clear();
        view.snapType = SnapType::None;
        view.anchor.reset();
        view.facePoints.clear();
        view.selectionFirstCorner.reset();
        view.zoomWindowFirstCorner.reset();
        view.temporaryTrackingGuides.clear();
        view.temporaryDerivedPoints.clear();
        view.temporaryPerpendicularPoints.clear();
        view.transformCommand = TransformCommand::None; // hayalet onizleme yok
        view.drawingActive = false;
        view.workPlanePicking = false;
        view.gumballVisible = false;
        view.gripMoveActive = false;
        view.interactiveNavigation = false;
        view.wheelNavigating = false;
        view.rotating = false;
        view.panning = false;
        view.viewCubeActive = false;
        view.motionOverlay = false;
        view.snapPreviewActive = false;
        view.rasterZoomPreview = false;
        view.snapOnly = false;
        view.viewSlab = slot.viewDef ? &*slot.viewDef : nullptr;
        view.workPlane = slot.workPlane;
        // Ana gorunus pasifken de GL ile cizilir (gorunum stili degismesin);
        // GL baglami gizli pencerede, tuvalden bagimsiz. 2B'de de GL aktiftir
        // (I1 perf iyilestirmesi): opak FBO zemini eski AlphaBlend flicker'ini
        // giderdiginden 2B cizimler de GPU hattina girer.
        IRenderBackend* backend = (index == 0 && renderBackend_ && gpuLinesEnabled_)
                                      ? renderBackend_.get() : nullptr;
        try {
            slot.renderer->draw(dc, client, document_, slot.camera, slot.mode, view, backend);
        } catch (...) {
            // Pasif pencerede cizim hatasi uygulamayi dusurmesin.
        }
    }
    EndPaint(slot.canvas, &paint);
}

HWND Application::createViewport(HWND parent, const ViewDefinition& definition) {
    if (!parent || !IsWindow(parent)) return nullptr;
    ensureViewRegistry();
    auto slot = std::make_unique<ViewportState>();
    slot->renderer = std::make_unique<Renderer>();
    slot->mode = EditMode::View3D;
    slot->viewDef = definition;
    slot->visualStyle = visualStyle_; // yeni pencere acildigi andaki stille baslar
    slot->workPlane = viewWorkPlane(definition); // cizim/snap gorunus duzleminde
    slot->camera.setViewBasis(definition.right, definition.up, definition.origin);
    RECT rc{}; GetClientRect(parent, &rc);
    creatingViewportCanvas_ = true;
    const HWND canvas = CreateWindowExW(0, canvasClassName, nullptr,
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                                        0, 0, std::max(1L, rc.right), std::max(1L, rc.bottom),
                                        parent, nullptr, instance_, this);
    creatingViewportCanvas_ = false;
    if (!canvas) return nullptr;
    slot->canvas = canvas;
    {
        RECT cr{}; GetClientRect(canvas, &cr);
        const Bounds3 box = viewFitBounds(document_.modelBounds(), definition);
        slot->camera.fit3D(box.minimum, box.maximum, std::max(1L, cr.right),
                           std::max(1L, cr.bottom), 40.0);
    }
    views_.push_back(std::move(slot));
    return canvas;
}

void Application::removeViewport(std::size_t index) {
    if (index == 0 || index >= views_.size()) return; // ana gorunus kaldirilmaz
    if (index == activeView_) activateViewport(0);    // alanlari geri al
    views_.erase(views_.begin() + static_cast<std::ptrdiff_t>(index));
    if (activeView_ > index) --activeView_;
    invalidateCanvas();
}

void Application::destroyViewport(HWND canvas) {
    const auto index = viewIndexOf(canvas);
    if (!index || *index == 0) return;
    // Once kayittan cikar (alanlar ana gorunuse doner), sonra pencereyi yok et.
    removeViewport(*index);
    if (IsWindow(canvas)) {
        SetWindowLongPtrW(canvas, GWLP_USERDATA, 0); // gec gelen mesajlar uygulamaya ulasmasin
        DestroyWindow(canvas);
    }
}

std::optional<ViewDefinition> Application::viewportDefinition(HWND canvas) const {
    const auto index = viewIndexOf(canvas);
    if (!index) return std::nullopt;
    return *index == activeView_ ? viewDef_ : views_[*index]->viewDef;
}

std::vector<Mmw8View> Application::openViewsSnapshot() const {
    std::vector<Mmw8View> out;
    out.reserve(views_.size());
    for (std::size_t i = 1; i < views_.size(); ++i) {
        const auto& def = (i == activeView_) ? viewDef_ : views_[i]->viewDef;
        if (def) out.push_back(toMmw8View(*def));
    }
    return out;
}

void Application::setViewportDepth(HWND canvas, double front, double back) {
    const auto index = viewIndexOf(canvas);
    if (!index || *index == 0) return;
    auto& def = (*index == activeView_) ? viewDef_ : views_[*index]->viewDef;
    if (!def) return;
    if (std::isfinite(front) && front >= 0.0) def->depthFront = front;
    if (std::isfinite(back) && back >= 0.0) def->depthBack = back;
    if (*index == activeView_) applyPickFilter();
    InvalidateRect(canvas, nullptr, FALSE);
}

void Application::fitViewport(HWND canvas) {
    const auto index = viewIndexOf(canvas);
    if (!index) return;
    if (*index != activeView_) activateViewport(*index);
    if (!viewDef_) { zoomExtents2D(); return; }
    RECT rc{}; GetClientRect(canvas_, &rc);
    const Bounds3 box = viewFitBounds(document_.modelBounds(), *viewDef_);
    camera_.setViewBasis(viewDef_->right, viewDef_->up, viewDef_->origin);
    camera_.fit3D(box.minimum, box.maximum, std::max(1L, rc.right), std::max(1L, rc.bottom), 40.0);
    updateHover(cursorScreen_.x, cursorScreen_.y);
    invalidateCanvas();
}

// Bir gorunum penceresini AKTIF DURUMUNU DEGISTIRMEDEN kendi kamerasiyla
// sigdirir. resize sirasinda kullanilir: boyut degisince pasif pencerenin
// kamerasi eski (kucuk) canvas'a gore fit edilmis kalmasin diye yeniden
// sigdirilir; aktif view degistirilmez (fitViewport aktiflestirir — resize'da
// yanlis). Aktif gorunum icin de ayni isi, aktifligi koruyarak yapar.
void Application::fitViewportPassive(HWND canvas) {
    const auto index = viewIndexOf(canvas);
    if (!index) return;
    if (*index == activeView_) {
        if (!viewDef_) { zoomExtents2D(); return; }
        RECT rc{}; GetClientRect(canvas_, &rc);
        if (rc.right <= 0 || rc.bottom <= 0) return;
        const Bounds3 box = viewFitBounds(document_.modelBounds(), *viewDef_);
        camera_.setViewBasis(viewDef_->right, viewDef_->up, viewDef_->origin);
        camera_.fit3D(box.minimum, box.maximum, std::max(1L, rc.right),
                      std::max(1L, rc.bottom), 40.0);
        invalidateCanvas();
        return;
    }
    auto& slot = *views_[*index];
    if (!slot.viewDef) return;
    RECT rc{}; GetClientRect(slot.canvas, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    const Bounds3 box = viewFitBounds(document_.modelBounds(), *slot.viewDef);
    slot.camera.setViewBasis(slot.viewDef->right, slot.viewDef->up, slot.viewDef->origin);
    slot.camera.fit3D(box.minimum, box.maximum, std::max(1L, rc.right),
                      std::max(1L, rc.bottom), 40.0);
    InvalidateRect(slot.canvas, nullptr, FALSE);
}

LRESULT CALLBACK Application::propsWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<Application*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_CLOSE) {
        if (app) {
            if (window == app->filterPopup_) {
                app->filterPopupOpen_ = false;
                ShowWindow(app->filterPopup_, SW_HIDE);
            } else {
                app->propsPanelOpen_ = false;
                app->updatePropertiesPanel();
            }
        }
        return 0;
    }
    if (message == WM_COMMAND && app) {
        return SendMessageW(app->window_, WM_COMMAND, wParam, lParam);
    }
    if (message == WM_CTLCOLORBTN || message == WM_CTLCOLOREDIT || message == WM_CTLCOLORSTATIC) {
        // Forward to main window for dark theme handling
        HWND target = app ? app->window_ : GetParent(window);
        return SendMessageW(target, message, wParam, lParam);
    }
    if (message == WM_CTLCOLORSTATIC) {
        // Dark background for popup static controls
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(226, 233, 241));
        SetBkColor(dc, RGB(44, 53, 67));
        return reinterpret_cast<LRESULT>(app ? app->panelBrush_ : GetStockObject(DC_BRUSH));
    }
    if (message == WM_ERASEBKGND) {
        // Dark background for popup window
        HDC dc = reinterpret_cast<HDC>(wParam);
        RECT rc; GetClientRect(window, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(44, 53, 67));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        return TRUE;
    }
    if (message == WM_SIZE && app && app->propsList_) {
        RECT rc; GetClientRect(window, &rc);
        const int cw = std::max(1L, static_cast<long>(rc.right));
        // Reposition toolbar buttons
        if (app->propsClose_) MoveWindow(app->propsClose_, cw - 36, 4, 28, 25, TRUE);
        if (app->propsFilterBtn_) MoveWindow(app->propsFilterBtn_, cw - 68, 4, 28, 25, TRUE);
        // Reposition search and list
        const bool filterVisible = IsWindowVisible(app->propsSearch_);
        const int listTop = filterVisible ? 38 : 34;
        if (filterVisible) MoveWindow(app->propsSearch_, 8, 8, std::max(1, cw - 16), 25, TRUE);
        MoveWindow(app->propsList_, 8, listTop, std::max(1, cw - 16), std::max(1L, static_cast<long>(rc.bottom) - listTop - 4), TRUE);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT Application::handleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT:
        paintRibbon();
        return 0;
    case WM_DRAWITEM:
        if (const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            item && item->CtlType == ODT_BUTTON) {
            drawOwnerButton(*item);
            return TRUE;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(226, 233, 241));
        SetBkColor(dc, reinterpret_cast<HWND>(lParam) == status_
            ? RGB(29, 36, 46) : RGB(57, 68, 84));
        return reinterpret_cast<LRESULT>(reinterpret_cast<HWND>(lParam) == status_
            ? statusBrush_ : panelBrush_);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(232, 238, 246));
        SetBkColor(dc, RGB(44, 53, 67));
        return reinterpret_cast<LRESULT>(panelBrush_);
    }
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(226, 233, 241));
        SetBkColor(dc, RGB(31, 38, 48));
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_COMMAND:
        // Handle the profile button before the generic BN_CLICKED path. The
        // old ordering swallowed this command in executeCommand(), so even a
        // visible native fallback button could never open its picker.
        if (HIWORD(wParam) == BN_CLICKED && LOWORD(wParam) == CmdProfileButton) {
            if (profilePickerCallback_) profilePickerCallback_();
            else toggleProfilePopup();
            return 0;
        }
        if (HIWORD(wParam) == BN_CLICKED) executeCommand(LOWORD(wParam));
        else if (HIWORD(wParam) == EN_CHANGE && LOWORD(wParam) == CmdPropsSearch) {
            if (propsPanelOpen_) updatePropertiesPanel();
        }
        else if (LOWORD(wParam) == CmdProfilePopup) {
            if (HIWORD(wParam) == LBN_SELCHANGE || HIWORD(wParam) == LBN_DBLCLK) {
                applyProfilePopupSelection();
                SetFocus(canvas_);
            }
            return 0;
        }
        else if (HIWORD(wParam) == CBN_SELCHANGE && LOWORD(wParam) == CmdProfileCombo) {
            const int selection = static_cast<int>(
                SendMessageW(profileCombo_, CB_GETCURSEL, 0, 0));
            if (selection >= 0 && selection < static_cast<int>(profileCatalog_.size()))
                assignProfileToSelection(profileCatalog_[static_cast<std::size_t>(selection)].name);
            SetFocus(canvas_);
        }
        else if (HIWORD(wParam) == CBN_SELCHANGE &&
                 (LOWORD(wParam) == CmdLayerCombo || LOWORD(wParam) == CmdColorCombo ||
                  LOWORD(wParam) == CmdLineTypeCombo)) {
            updateStatus();
            SetFocus(canvas_);
        }
        return 0;
    case WM_APP + 2:
        finishDxfImport();
        return 0;
    case WM_TIMER:
        if (wParam == 6) {
            KillTimer(window_, 6);
            invalidateCanvas();
            return 0;
        }
        // Timer 5 (eski 450 ms TP dwell) KALDIRILDI: TP artik TAB tusuyla
        // kaydedilir (kullanici sarti). Bkz. acquireTemporaryTrackingPoint().
        if (wParam == 4) {
            KillTimer(window_, 4);
            if (!snapPreviewActive_) invalidateCanvas();
            return 0;
        }
        if (wParam == 3) {
            KillTimer(window_, 3);
            snapPreviewTimerArmed_ = false;
            if (snapPreviewActive_) invalidateCanvas();
            return 0;
        }
        if (wParam == 7) {
            KillTimer(window_, 7);
            runRenderBenchmark();
            return 0;
        }
        if (wParam == 8) {
            // H-6: soluk snap izinin holdTimeMs suresi doldu — izi sil,
            // tuvali yenile (imlec hareket etmese de marker kaybolur).
            KillTimer(window_, 8);
            snapFadeTimerArmed_ = false;
            fadingSnap_.reset();
            invalidateCanvas();
            return 0;
        }
        if (wParam == 9) {
            // VIEWCUBE gecis animasyonu karesi (16 ms). Yumusak baslangic/bitis
            // icin smoothstep; hedefe varinca kesin apply + kilit.
            if (!viewCubeAnimActive_) {
                KillTimer(window_, 9);
                return 0;
            }
            viewCubeAnimT_ += 0.09;
            const double t = std::clamp(viewCubeAnimT_, 0.0, 1.0);
            const double eased = t * t * (3.0 - 2.0 * t);
            camera_.setRotationMatrix(
                viewCubeSlerpRotation(viewCubeAnimFrom_, viewCubeAnimTo_, eased));
            if (t >= 1.0) {
                finishViewCubeAnimation();
            } else {
                invalidateCanvas();
            }
            return 0;
        }
        if (wParam == 2) {
            KillTimer(window_, 2);
            wheelNavigating_ = false;
            if (wheelPendingFactor_ != 1.0) {
                // Momentum burst'unden kalan birikmis zoom artigi: tek seferde
                // uygula (120ms hiz limiti disinda kalan adimlar kaybolmaz).
                RECT wc{}; GetClientRect(canvas_, &wc);
                const double applied = wheelPendingFactor_;
                wheelPendingFactor_ = 1.0;
                lastWheelApplyMs_ = GetTickCount64();
                if (mode_ == EditMode::Draw2D)
                    camera_.zoom2DAt({static_cast<double>(cursorScreen_.x), static_cast<double>(cursorScreen_.y)},
                                     applied, std::max(1L, wc.right), std::max(1L, wc.bottom));
                else
                    camera_.zoom3DAt({static_cast<double>(cursorScreen_.x), static_cast<double>(cursorScreen_.y)},
                                     applied, std::max(1L, wc.right), std::max(1L, wc.bottom));
            }
            updateHover(cursorScreen_.x, cursorScreen_.y);
            invalidateCanvas();
            return 0;
        }
        if (wParam == 1 && dxfImportInProgress_) {
            const auto total = dxfTotalBytes_.load();
            const auto completed = dxfBytesRead_.load();
            const auto percent = total ? std::min<std::uint64_t>(100, completed * 100 / total) : 0;
            if (dxfProgressBar_) SendMessageW(dxfProgressBar_, PBM_SETPOS, percent, 0);
            updateStatus();
        }
        return 0;
    case WM_SIZE:
        layoutChildren(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_SETFOCUS:
        if (canvas_) SetFocus(canvas_);
        return 0;
    case WM_KEYDOWN:
        // UI-2: tus -> komut cozumlemesi TEK KAYNAKTAN (komut kaydi).
        // Canvas odakli degilken (or. serit dugmesi aktif) tus buraya duser.
        // TAB tek basina TP kaydi; Ctrl+Tab/Ctrl+Shift+Tab ise view.next/
        // view.previous (dispatchKeyChord kayittan cozer).
        if (wParam == VK_TAB && !(GetKeyState(VK_CONTROL) & 0x8000)) {
            acquireTemporaryTrackingPoint();
            return 0;
        }
        dispatchKeyChord(static_cast<unsigned int>(wParam));
        return 0;
    case WM_SYSKEYDOWN:
        // F10 SISTEM TUSU: odak dis pencerede olsa da WM_SYSKEYDOWN gelir.
        // Polar tracking'in kayitli tusu F10 — menuye kaptirmadan yakala.
        if (wParam == VK_F10 && (GetKeyState(VK_MENU) & 0x8000) == 0) {
            dispatchKeyChord(static_cast<unsigned int>(wParam));
            return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_DESTROY:
        if (renderBackend_) { renderBackend_->shutdown(); renderBackend_.reset(); }
        if (dxfImportThread_.joinable()) dxfImportThread_.request_stop();
        saveOptions();  // UI-6a: snap ayarlarini oturumlar arasi kalici yap
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window_, message, wParam, lParam);
    }
}

LRESULT Application::handleCanvasMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_APP + 1: return reinterpret_cast<LRESULT>(GetCursor()); // GUI smoke-test probe.
    case WM_APP + 2: return hover_.has_value() ? TRUE : FALSE; // Effective-snap smoke-test probe.
    case WM_APP + 3: return hover_ ? static_cast<LRESULT>(hover_->type) : 0; // Snap-type probe.
    case WM_APP + 4: { // First model/vertex projection probe for native 3D snap verification.
        if (document_.models().empty() || document_.models().front().vertices().empty()) return 0;
        RECT rect{};
        GetClientRect(canvas_, &rect);
        const auto& vertices = document_.models().front().vertices();
        const std::size_t index = std::min<std::size_t>(static_cast<std::size_t>(wParam),
                                                        vertices.size() - 1);
        const Vec2 point = mode_ == EditMode::Draw2D
            ? camera_.project2D(vertices[index], rect.right, rect.bottom)
            : camera_.project(vertices[index], rect.right, rect.bottom);
        return MAKELPARAM(static_cast<short>(std::lround(point.x)),
                          static_cast<short>(std::lround(point.y)));
    }
    case WM_APP + 10: {
        const std::size_t modelIndex = static_cast<std::size_t>(wParam);
        const std::size_t vertexIndex = static_cast<std::size_t>(lParam);
        if (modelIndex >= document_.models().size() ||
            vertexIndex >= document_.models()[modelIndex].vertices().size()) return 0;
        RECT rect{};
        GetClientRect(canvas_, &rect);
        const Vec3 point3D = document_.models()[modelIndex].vertices()[vertexIndex];
        const Vec2 point = mode_ == EditMode::Draw2D
            ? camera_.project2D(point3D, rect.right, rect.bottom)
            : camera_.project(point3D, rect.right, rect.bottom);
        return MAKELPARAM(static_cast<short>(std::lround(point.x)),
                          static_cast<short>(std::lround(point.y)));
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(currentCanvasCursor());
            return TRUE;
        }
        return DefWindowProcW(canvas_, message, wParam, lParam);
    case WM_PAINT: onCanvasPaint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: SetFocus(canvas_); onLeftButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)); return 0;
    case WM_RBUTTONDOWN:
        SetFocus(canvas_);
        if (pendingCutKind_) {
            // Verb-noun kesme: sag tik komutu isletir (profil + duzlem seciliyse).
            executePendingCutCommand();
            updateControls(); invalidateCanvas(); return 0;
        }
        if (pendingBolt_) {
            // Verb-noun bolt: sag tik komutu isletir (2 parca seciliyse).
            executePendingBoltCommand();
            updateControls(); invalidateCanvas(); return 0;
        }
        if (pendingEndPlate_) {
            // Verb-noun end plate: sag tik komutu isletir (kolon + kiris seciliyse).
            executePendingEndPlateCommand();
            updateControls(); invalidateCanvas(); return 0;
        }
        if (pendingFinPlate_) {
            // Verb-noun fin plate: sag tik komutu isletir (kolon + kiris seciliyse).
            executePendingFinPlateCommand();
            updateControls(); invalidateCanvas(); return 0;
        }
        if (componentCommandActive()) {
            // Generic katalog komutu: sag tik komutu isletir (parcalar seciliyse).
            executePendingComponentCommand();
            updateControls(); invalidateCanvas(); return 0;
        }
        // SNAP OVERRIDE POPUP (Selahattin 2026-10-31): tasima/kopyalama/cizim
        // komutunda nokta secilirken sag tik snap turlerini acip kapatir;
        // komut iptal edilmez, ayni adimda kalinir.
        if (snapOverrideAvailable()) {
            showSnapOverrideMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            updateControls(); invalidateCanvas(); return 0;
        }
        // BOLT SAG-TIK MENUSU: bos modda bir BOLT display'i uzerinde sag tik
        // -> Ortala X / Ortala Y popup menusu. Bulon degilse false doner ve
        // asagidaki normal sag-tik akisina dusulur.
        if (mode_ == EditMode::View3D && transformCommand_ == TransformCommand::None &&
            !drawingActive_ && !zoomWindowActive_ && !workPlanePicking_ && !profileGrip_) {
            if (showBoltContextMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)))
                return 0;
            // HIZLI SECIM: komut yok + tek profil seciliyken sag tik
            // -> "Ayni profilleri sec" popup. Profil degilse false, akis devam.
            if (showProfileContextMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)))
                return 0;
        }
        if (zoomWindowActive_) cancelZoomWindow2D();
        else if (workPlanePicking_) cancelWorkPlaneCommand();
        else if (isCopyTransform(transformCommand_)) {
            if (transformPhase_ == TransformPhase::Selecting && !selectedModels_.empty())
                onCharacter(L'\r');      // seçim bitti -> baz noktasına geç
            else
                cancelTransformCommand(); // Destination'da sağ tık -> komut biter
        }
        else if (transformCommand_ != TransformCommand::None) onCharacter(L'\r');
        else cancelDrawing();
        if (mode_ == EditMode::View3D) drawingActive_ = false;
        updateControls(); invalidateCanvas(); return 0;
    case WM_MBUTTONDOWN:
        SetFocus(canvas_);
        // 3B: orta tus surukleme = turntable orbit; SHIFT + orta tus = pan.
        // 2B: orta tus surukleme = pan.
        // Gorunus penceresi: yon sabit -> orta tus = PAN (Tekla).
        if (mode_ == EditMode::View3D && !viewRotationLocked() && !(GetKeyState(VK_SHIFT) & 0x8000)) {
            rotating_ = true;
            // AKILLI YORUNGE PIVOTU: jest basinda BIR KEZ cozulur ve jest
            // boyunca sabit kalir. Oncelik: imlec alti 3B isabet -> secim
            // merkezi -> kayitli pivot -> model kutusu merkezi. R-tusu kalici
            // pivotu AYRI yoldur (Ctrl+sol tus); MMB ona dokunmaz, kendi
            // jest pivotunu kullanir.
            orbitGesturePivot_ = resolveOrbitPivot(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        } else {
            panning2D_ = true;
            pan2DPreviewOffset_ = {}; // I4: yeni pan jesti -> ofset sifirla
        }
        lastMouse_ = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        SetCapture(canvas_);
        return 0;
    case WM_LBUTTONUP: onLeftButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)); return 0;
    case WM_MBUTTONUP:
        rotating_ = false;
        panning2D_ = false;
        pan2DPreviewOffset_ = {}; // I4: pan bitti -> tam kare
        orbitGesturePivot_.reset();
        ReleaseCapture();
        updateHover(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        invalidateCanvas();
        return 0;
    case WM_CAPTURECHANGED:
        rotating_ = false;
        panning2D_ = false;
        pan2DPreviewOffset_ = {}; // I4: yakalama kaybi -> tam kare
        orbitGesturePivot_.reset();
        ctrlRotatePending_ = false;
        if (reinterpret_cast<HWND>(lParam) != canvas_) {
            viewCubeManipulating_ = false;
            viewCubePressedView_.reset();
        }
        return 0;
    case WM_MOUSEMOVE: onMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), wParam); return 0;
    case WM_MOUSEWHEEL:
        {
        POINT zoomCursor{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(canvas_, &zoomCursor);
        cursorScreen_ = zoomCursor;
        const int wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
        {
            // Serseri tekerlek olaylarinin desenini yakala (ilk 60 olay):
            // delta degeri + zaman damgasi — filtre tasarimi bu veriden.
            static int wheelLogCount = 0;
            if (wheelLogCount < 60) {
                ++wheelLogCount;
                FILE* diag = fopen("model-maker-render.log", "a");
                if (diag) {
                    fprintf(diag, "WHEEL-EVT n=%d delta=%d t=%llu\n",
                            wheelLogCount, wheelDelta,
                            static_cast<unsigned long long>(GetTickCount64()));
                    fclose(diag);
                }
            }
        }
        // Touchpad/gevsemis tekerlek mikro delta'lari (|delta| < WHEEL_DELTA/4)
        // gercek zoom sayilmaz: her biri %18 zoom + 350ms wheelNavigating_ acip
        // motion overlay'i kapatir, hover kareleri fallback'e duser -> flicker.
        if (wheelDelta == 0 || (wheelDelta > 0 ? wheelDelta : -wheelDelta) < WHEEL_DELTA / 4)
            return 0;
        RECT zoomClient{}; GetClientRect(canvas_, &zoomClient);
        const double factor = wheelDelta > 0 ? 1.18 : 1.0 / 1.18;
        // ANİ ZOOM: sönümlemeli animasyon kaldirildi — tekerlek dogrudan,
        // tek seferde uygulanir (her detent %18, gecikme yok). Imleç capasi
        // sabit: zoomXAt imlec altindaki noktaya kilitli.
        const Vec2 anchor{static_cast<double>(zoomCursor.x), static_cast<double>(zoomCursor.y)};
        if (mode_ == EditMode::Draw2D)
            camera_.zoom2DAt(anchor, factor,
                             std::max(1L, zoomClient.right), std::max(1L, zoomClient.bottom));
        else
            camera_.zoom3DAt(anchor, factor,
                             std::max(1L, zoomClient.right), std::max(1L, zoomClient.bottom));
        wheelNavigating_ = true;
        // ~120ms sessizlik sonrasi navigasyon kapanir (hover/snap geri gelir).
        KillTimer(window_, 2);
        SetTimer(window_, 2, 120, nullptr);
        if (mode_ == EditMode::Draw2D || drawingActive_ || workPlanePicking_ ||
            (transformCommand_ != TransformCommand::None && transformPhase_ != TransformPhase::Selecting))
            updateHover(cursorScreen_.x, cursorScreen_.y);
        else hover_.reset();
        invalidateCanvas();
        }
        return 0;
    case WM_CHAR: onCharacter(static_cast<wchar_t>(wParam)); return 0;
    case WM_GETDLGCODE:
        // TAB'i biz isleriz (TP kaydi) — odak degistirme zincirine birakma.
        return DLGC_WANTTAB;
    case WM_SYSKEYDOWN: {
        // Alt+1..4 (gorsel stil) ve F10 (polar) SISTEM TUSLARIDIR: Windows
        // bunlari WM_KEYDOWN ile GONDERMEZ. Hepsi komut KAYDINDA tanimli —
        // burada ikinci bir tus tablosu YOK (tek kaynak).
        if (dispatchKeyChord(static_cast<unsigned int>(wParam))) return 0;
        // Alt+harf vb. diger sistem tuslari (menu hizlandiricilari, Alt+Tab)
        // DefWindowProc'a birakilir; aksi halde bu dal switch'ten cikip fonksiyon
        // sonuna duserdi ve LRESULT dondurmeden biterdi (-Wreturn-type).
        return DefWindowProcW(canvas_, message, wParam, lParam);
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (profilePopup_ && IsWindowVisible(profilePopup_)) {
                ShowWindow(profilePopup_, SW_HIDE);
                SetFocus(canvas_);
                return 0;
            }
            // Gumball drag aktifse: iptal (geometri drag oncesi haline doner).
            if (gumballDrag_ != GumballHandle::None) {
                gumballCancelDrag();
                return 0;
            }
            // Esc TP'leri SIFIRLAR (kullanici sarti) — komut iptalinden bagimsiz
            // olarak her Esc'te gecici izleme noktalari/kilavuzlari temizlenir.
            clearTemporaryTracking();
            input_.clear();
            // Esc aktif navigasyonu da iptal eder (MMB orbit / Shift+MMB pan
            // suruklemesi): bayraklari temizle, yakalamayi birak.
            if (rotating_ || panning2D_) {
                rotating_ = panning2D_ = false;
                orbitGesturePivot_.reset();
                ReleaseCapture();
                invalidateCanvas();
                return 0;
            }
            if (ctrlRotatePending_) {
                // Yarim kalan Ctrl+sol tus jesti (henuz rotasyona terfi
                // etmedi): iptal, secim degismez.
                ctrlRotatePending_ = false;
                ReleaseCapture();
            }
            if (profileGrip_) cancelProfileGrip();
            else if (zoomWindowActive_) cancelZoomWindow2D();
            else if (workPlanePicking_) cancelWorkPlaneCommand();
            else if (pendingCutKind_) cancelPendingCutCommand();
            else if (pendingBolt_) cancelPendingBoltCommand();
            else if (pendingEndPlate_) cancelPendingEndPlateCommand();
            else if (pendingFinPlate_) cancelPendingFinPlateCommand();
            else if (pendingWeld_) cancelPendingWeldCommand();
            else if (!selectedWelds_.empty()) { clearWeldSelection(); invalidateCanvas(); }
            // KONTROL NOKTASI SECIMI: aktif komut yokken Esc kumeyi birakir.
            else if (!selectedGrips_.empty()) {
                clearSelectedGrips();
                updateStatus();
                invalidateCanvas();
            }
            else if (componentCommandActive()) cancelPendingComponentCommand();
            else if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
            else cancelDrawing();
            if (mode_ == EditMode::View3D) drawingActive_ = false;
        } else if (wParam == VK_TAB && !(GetKeyState(VK_CONTROL) & 0x8000)) {
            // TAB = gecici izleme noktasi (TP) kaydet (polar tracking).
            acquireTemporaryTrackingPoint();
            return 0;  // Tab odak degistirmesin; WM_CHAR'\t' de yok sayilir.
        } else {
            // UI-2: TUM komut tuslari (harf, F-tusu, Ctrl+Shift+..., Ctrl+Tab)
            // TEK KAYNAKTAN cozulur. Eski 30+ dalli if/else zinciri KALDIRILDI:
            // 'G' hem Kolon hem Fillet'e bagliydi ve Fillet dali OLU kaliyordu.
            dispatchKeyChord(static_cast<unsigned int>(wParam));
        }
        updateHover(cursorScreen_.x, cursorScreen_.y); updateControls(); invalidateCanvas();
        return 0;
    case WM_SIZE:
        // GL baglamasi ana gorunuse aittir; ikincil pencereler saf GDI cizer
        // (FBO'yu baska bir tuvalin olcusune gore boyutlamayalim).
        if (renderBackend_ && !viewDef_) renderBackend_->resize(LOWORD(lParam), HIWORD(lParam));
        invalidateCanvas(); return 0;
    case WM_DPICHANGED:
    case WM_DPICHANGED_AFTERPARENT:
        // Per-Monitor-V2: tuval Qt kabuguna reparent edilip farkli DPI'li
        // monitore tasininca DPI degisir. Fiziksel boyut SetWindowPos ile Qt
        // tarafindan zaten dogru ayarlanir; burada yalniz yeniden cizerek DPI
        // degisimini yansit (suggested rect uygulanmaz — boyutun TEK sahibi
        // Qt host'tur). (invalidateCanvas yalniz repaint tetikler; font/olcek
        // guncellemesi yapmaz — DPI'ya duyarli olcekler kullanan kod yok.)
        invalidateCanvas(); return 0;
    default: return DefWindowProcW(canvas_, message, wParam, lParam);
    }
}

void Application::onCanvasPaint() {
    if (transformCommand_ == TransformCommand::Trim ||
        transformCommand_ == TransformCommand::Extend)
        trimExtendLog(L"WM_PAINT models=" + std::to_wstring(document_.models().size()));
    if (paintSequence_ < 10) {
        trimExtendLog(L"PAINT-ENTER " + std::to_wstring(paintSequence_) +
                      L" models=" + std::to_wstring(document_.models().size()));
        ++paintSequence_;
    }
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(canvas_, &paint);
    RECT client{};
    GetClientRect(canvas_, &client);
    const bool wasSnapPreview = snapPreviewActive_;
    // F1: GPU hatti — backend YALNIZ F9 ile GL acilinca uretilir; GDI
    // varsayilanda canvas'a hicbir GL dokunmaz (ilk boyamada init edilen GL
    // context'i GDI cizimini bozup "cizgiler kayboldu" hatasi uretiyordu).
    // 2B'de GL artik AKTIF (I1 perf iyilestirmesi): eskiden FBO+AlphaBlend
    // kompoziti DWM tarafinda "gradient" flicker uretiyordu; opak FBO zemini
    // (glClearColor alpha=1.0) bu flicker'i giderdi. Buyuk paftalarda GPU
    // hatti GDI'nin per-line maliyetini ortadan kaldirir. Not: GL zemini duz
    // acik-mavi oldugundan 2B'de gradient yerine duz zemin gorunur.
    // Ikincil gorunusler (viewDef_) GL kullanmaz: tek GL baglami ana
    // gorunusun FBO boyutuna bagli; saf GDI ile surucu riski de yok.
    IRenderBackend* activeBackend =
        (renderBackend_ && gpuLinesEnabled_ && !viewDef_)
            ? renderBackend_.get() : nullptr;
    {
        // Kosulsuz oturum isareti: log yolunun calistigini ve bu build'in
        // aktif oldugunu kanitlar (teshis icin).
        static bool sessionLogged = false;
        if (!sessionLogged) {
            sessionLogged = true;
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) { fprintf(diag, "SESSION-START built=" __DATE__ " " __TIME__ "\n"); fclose(diag); }
        }
    }
    {
        // F8 dogrulamasi tamamlandi (benchmark tablosu render.log'da) —
        // otomatik tetikleyici kaldirildi; benchmark artik yalniz F5 veya
        // Gorunum > Benchmark menu ogesiyle calisir.
    }
    const auto paintStart = std::chrono::steady_clock::now();
    renderer_->draw(dc, client, document_, camera_, mode_, draftView(), activeBackend);
    // MODERN VIEWCUBE: kameraya kilitli kup + 26 tiklanabilir yon. GL
    // kompozitinden SONRA ayni DC'ye cizilir (kup her zaman en ustte) ve
    // yalnizca KENDI panel dikdortgenine dokunur. Iki noktali gorunus
    // pencerelerinde yon tanimli oldugu icin kup cizilmez.
    if (mode_ == EditMode::View3D && !viewDef_)
        viewCubeRenderer_.draw(dc, client, cursorScreen_, camera_);
    // Ilk GERCEK GL karesi (model varken) donmadan/cokmeden bitti -> acilis
    // korumasini kaldir. Bos belgede GL cizmez; o durumda temiz kapanis siler.
    if (startupGpuGuardArmed_ && activeBackend && !document_.models().empty())
        clearStartupGpuGuard();
    if (paintSequence_ <= 10 && paintSequence_ > 0)
        trimExtendLog(L"PAINT-EXIT " + std::to_wstring(paintSequence_ - 1));
    const double paintMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - paintStart).count();
    if (paintMs > 5.0 && document_.models().size() > 5'000)
        trimExtendLog(L"PAINT ms=" + std::to_wstring(paintMs) +
                      L" interactive=" + std::to_wstring(wasSnapPreview ? 1 : 0) +
                      L" models=" + std::to_wstring(document_.models().size()));
    snapPreviewActive_ = false;
    if (wasSnapPreview) SetTimer(window_, 4, 150, nullptr);
    EndPaint(canvas_, &paint);
}

void Application::onLeftButtonDown(int x, int y) {
    RECT client{};
    GetClientRect(canvas_, &client);
    if (zoomWindowActive_) {
        if (zoomWindowFirstCorner_) completeZoomWindow2D(x, y);
        else zoomWindowFirstCorner_ = POINT{x, y};
        updateControls(); invalidateCanvas(); return;
    }
    if (mode_ == EditMode::View3D && !viewDef_) { // gorunus pencerelerinde kup yok (sabit yon)
        if (ViewCube::containsWidget(x, y, client.right)) {
            // Kup tutamacina basildi: kosan gecis animasyonu iptal (yoksa
            // surukleme ile animasyon birbirini ezer).
            if (viewCubeAnimActive_) {
                viewCubeAnimActive_ = false;
                viewCubeAnimTarget_.reset();
                KillTimer(window_, 9);
            }
            viewCubeManipulating_ = true;
            viewCubeDragged_ = false;
            viewCubePressedView_ = ViewCube::hitTest(x, y, client.right, camera_);
            lastMouse_ = {x, y};
            rotating_ = false;
            SetCapture(canvas_);
            return;
        }
    }
    // ALT + SOL TIK = COMPONENT'I AC. Secili parcanin gumball'u component sembolunun
    // (glyph) uzerine denk gelip tiklamayi yutuyordu; Alt+tik gumball'dan ONCE
    // islenir. Sembol, levha veya bulon display'ine Alt+tik -> parametre diyalogu.
    // (Alt+tik kesme-yonu cevirme / profil-uc-grip: component'e isabet YOKSA calisir.)
    if ((GetKeyState(VK_MENU) & 0x8000) != 0 && transformCommand_ == TransformCommand::None &&
        !drawingActive_ && !workPlanePicking_ && !zoomWindowActive_ && !profileGrip_ &&
        !pendingEndPlate_ && !pendingFinPlate_ && !componentCommandActive() &&
        gumballDrag_ == GumballHandle::None) {
        if (const auto hit = modelIndexAt(x, y)) {
            if (*hit < document_.models().size()) {
                const EntityId id = document_.modelId(*hit);
                for (const auto& rec : document_.componentInstances()) {
                    bool owned = std::find(rec.ownedPlateIds.begin(), rec.ownedPlateIds.end(),
                                           id) != rec.ownedPlateIds.end();
                    if (!owned) {
                        for (const EntityId bg : rec.ownedBoltGroupIds) {
                            const auto bi = document_.indexOfBoltGroup(bg);
                            if (bi && document_.boltGroups()[*bi].displayEntityId == id) {
                                owned = true;
                                break;
                            }
                        }
                    }
                    if (!owned) continue;
                    selectedModels_.clear();
                    selectedModels_.push_back(*hit);
                    updateControls(); updateStatus(); invalidateCanvas();
                    if (componentEditRequest_) componentEditRequest_(rec);
                    return;
                }
            }
        }
    }
    // RHINO TARZI GUMBALL: tutamaca basildiysa tasima suruklemesini baslat
    // (normal secim/transform'a dusmez).
    if (gumballVisible_) {
        updateGumball();
        const auto gumballHit = gumballHitTest(x, y);
        if (gumballHit != GumballHandle::None) {
            // GUMBALL CIFT TIK: UCS'ye hizala <-> yerel eksenlere hizala (toggle).
            const DWORD now = GetMessageTime();
            const bool dbl =
                (now - lastLeftClickTime_ <= static_cast<DWORD>(GetDoubleClickTime())) &&
                std::abs(x - lastLeftClickPos_.x) <= 4 &&
                std::abs(y - lastLeftClickPos_.y) <= 4;
            lastLeftClickTime_ = now;
            lastLeftClickPos_ = {x, y};
            if (dbl) {
                gumballAlignedToUcs_ = !gumballAlignedToUcs_;
                gumballUpdateFrame();
                publishStatus(gumballAlignedToUcs_
                                  ? L"Gumball: UCS'ye hizalandı (tekrar çift tık = yerel)"
                                  : L"Gumball: yerel eksenlere hizalandı (tekrar çift tık = UCS)");
                invalidateCanvas();
                return;
            }
            gumballBeginDrag(x, y, gumballHit);
            return;
        }
    }
    // COMPONENT GUMBALL: secili component sembolunde tek "duzenle" butonu.
    // Tik -> parametre diyalogu (tasima/donme/olcekleme YOKTUR).
    if (componentGumball_ && componentGumballHitTest(x, y)) {
        if (openComponentDialogForSelected())
            publishStatus(L"Bileşen düzenleme diyaloğu açıldı");
        else
            MessageBeep(MB_ICONWARNING);
        updateControls();
        invalidateCanvas();
        return;
    }
    if (workPlanePicking_) {
        if (pointPickPurpose_ == PointPickPurpose::ViewToSurface) {
            // YUZ -> GORUNUS: tiklanan yuzun duzlemine dik yeni gorunus acilir.
            // TANI (H-1): tiklama komuta ulasti mi, yuz bulundu mu, callback
            // var mi -> model-maker-trim.log. Kullanici makinasi raporu icin.
            trimExtendLog(L"VIEW-TO-SURFACE-CLICK x=" + std::to_wstring(x) +
                          L" y=" + std::to_wstring(y));
            const auto faceHit = pickSceneFaceAt(x, y);
            if (faceHit) {
                trimExtendLog(L"VIEW-TO-SURFACE-FACE model=" +
                              std::to_wstring(faceHit->model) +
                              L" normal=" + std::to_wstring(faceHit->hit.normal.x) +
                              L"," + std::to_wstring(faceHit->hit.normal.y) +
                              L"," + std::to_wstring(faceHit->hit.normal.z));
                Vec3 memberAxis{1.0, 0.0, 0.0};
                if (faceHit->model < document_.models().size()) {
                    const auto& props = document_.models()[faceHit->model].properties();
                    memberAxis = Vec3{props.axisToX - props.axisFromX,
                                      props.axisToY - props.axisFromY,
                                      props.axisToZ - props.axisFromZ};
                }
                const ViewDefinition def = viewFromFace(faceHit->hit.point,
                                                        faceHit->hit.normal, memberAxis);
                cancelWorkPlaneCommand();
                if (!twoPointViewCallback_) {
                    MessageBeep(MB_ICONWARNING);
                    trimExtendLog(L"VIEW-TO-SURFACE-NO-CALLBACK (MDI bagli degil)");
                    publishStatus(L"Yüzeye göre görünüş: görünüş penceresi açılamadı (MDI bağlı değil)");
                } else {
                    twoPointViewCallback_(def);
                    publishStatus(L"Yüzeye göre görünüş oluşturuldu — derinlik 100/100 mm");
                }
            } else {
                MessageBeep(MB_ICONWARNING);
                trimExtendLog(L"VIEW-TO-SURFACE-NO-FACE");
                publishStatus(L"Yüzeye göre görünüş: imlecin altında yüz yok — parça yüzüne tıklayın");
            }
            updateControls(); invalidateCanvas(); return;
        }
        if (pointPickPurpose_ == PointPickPurpose::WorkPlaneFace) {
            // YUZ ARACI: nokta snap'i DEGIL, imlec altindaki YUZ isabeti.
            const auto faceHit = pickSceneFaceAt(x, y);
            if (faceHit) {
                // fromPlaneAndNormal normali iceride normalize eder + dejenere
                // normalde guvenli dunya cercevesine duser.
                // UYE EKSENI: X'i kiris boyunca hizala (dunya eksenine degil).
                Vec3 memberAxis{1.0, 0.0, 0.0};
                if (faceHit->model < document_.models().size()) {
                    const auto& props = document_.models()[faceHit->model].properties();
                    memberAxis = Vec3{props.axisToX - props.axisFromX,
                                      props.axisToY - props.axisFromY,
                                      props.axisToZ - props.axisFromZ};
                }
                workPlane_ = Ucs::fromFaceAndMemberAxis(faceHit->hit.point,
                                                         faceHit->hit.normal, memberAxis)
                                 .toWorkPlane();
                // TESHIY (kullanici: "ucs aleti ucs'yi set etmiyor sanki"): yuz
                // aracinin SONUC temelini durum cubuguna yaz — U/V/N yuzle ayni mi
                // (yoksa world mu kaldi) tek bakista gorunur.
                {
                    auto fv = [](const Vec3& v) {
                        wchar_t b[96]{};
                        std::swprintf(b, std::size(b), L"(%.2f %.2f %.2f)", v.x, v.y, v.z);
                        return std::wstring(b);
                    };
                    publishStatus(L"Çalışma düzlemi — U" + fv(workPlane_.u) + L"  V" +
                                  fv(workPlane_.v) + L"  N" + fv(workPlane_.normal));
                }
                cancelWorkPlaneCommand();
            } else {
                MessageBeep(MB_ICONWARNING);
                publishStatus(L"Çalışma düzlemi aracı: imlecin altında yüz yok — parça yüzüne tıklayın");
            }
            updateControls(); invalidateCanvas(); return;
        }
        updateHover(x, y);
        if (hover_) {
            const Vec3 point = hover_->point;
            clearTemporaryTracking();
            commitWorkPlanePoint(point);
        } else if (pointPickPurpose_ == PointPickPurpose::RotateCenter) {
            // Sessiz no-op kullaniciyi sasirtir: merkez secimi bir noktaya
            // (tercihen snap noktasina) tiklamayi gerektirir.
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Dönüş merkezi: imleçte geçerli nokta yok — bir noktaya tıklayın");
        }
        updateControls(); invalidateCanvas(); return;
    }
    // VERB-NOUN KESME (P11): Fitting/Plane Cut komutu bekliyorsa sol tik
    // profil/duzlem secimi yapar (once profil, sonra duzlem; sag tik uygular).
    if (pendingCutKind_) {
        pickPendingCutAt(x, y);
        return;
    }
    // VERB-NOUN BOLT (Phase B1): sol tik baglanacak parcayi ekler/cikarir.
    if (pendingBolt_) {
        pickPendingBoltAt(x, y);
        return;
    }
    // VERB-NOUN END PLATE (Phase C1 GUI): sol tik kolon/kiris secer.
    if (pendingEndPlate_) {
        pickPendingEndPlateAt(x, y);
        return;
    }
    // VERB-NOUN FIN PLATE (Phase P1): sol tik kolon/kiris secer.
    if (pendingFinPlate_) {
        pickPendingFinPlateAt(x, y);
        return;
    }
    // GENERIC CATALOG COMMAND (C7): sol tik parca secer.
    if (componentCommandActive()) {
        pickPendingComponentAt(x, y);
        return;
    }
    // BOLT TOOL PENCERESI (Phase B1): bolt display modeline cift tik -> duzenleme
    // diyalogu acilir (callback). Tek tik normal secim akisina duser.
    {
        const bool altD = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (!altD && transformCommand_ == TransformCommand::None && !drawingActive_ &&
            !workPlanePicking_ && !zoomWindowActive_ && !profileGrip_) {
            const DWORD now = GetMessageTime();
            const bool dbl =
                (now - lastLeftClickTime_ <= static_cast<DWORD>(GetDoubleClickTime())) &&
                std::abs(x - lastLeftClickPos_.x) <= 4 &&
                std::abs(y - lastLeftClickPos_.y) <= 4;
            lastLeftClickTime_ = now;
            lastLeftClickPos_ = {x, y};
            if (dbl) {
                if (const auto hit = modelIndexAt(x, y)) {
                    if (*hit < document_.models().size()) {
                        const EntityId id = document_.modelId(*hit);
                        for (const auto& bg : document_.boltGroups())
                            if (bg.displayEntityId == id) {
                                selectedModels_.clear();
                                selectedModels_.push_back(*hit);
                                updateControls(); updateStatus(); invalidateCanvas();
                                if (boltEditRequest_) boltEditRequest_(bg);
                                return;
                            }
                        // END PLATE PARAMETRELERI (faz D1): levha veya bulon display'e
                        // cift tik -> duzenleme diyalogu (endPlateEditRequest_).
                        for (const auto& c : document_.endPlateConnections())
                            if (c.plateEntityId == id || c.bolts.displayEntityId == id) {
                                selectedModels_.clear();
                                selectedModels_.push_back(*hit);
                                updateControls(); updateStatus(); invalidateCanvas();
                                if (endPlateEditRequest_) endPlateEditRequest_(c);
                                return;
                            }
                        // UNIVERSAL COMPONENT (Fin Plate vb.): sahip olunan levha
                        // veya bulon display'e cift tik -> parametre diyalogu.
                        // Duzenleme, component'in KENDI (parent) parametre kaydina
                        // gider; levha bir alt nesne olarak secili kalir.
                        for (const auto& rec : document_.componentInstances()) {
                            bool owned = std::find(rec.ownedPlateIds.begin(),
                                                   rec.ownedPlateIds.end(), id) !=
                                         rec.ownedPlateIds.end();
                            if (!owned) {
                                for (const EntityId bg : rec.ownedBoltGroupIds) {
                                    const auto bi = document_.indexOfBoltGroup(bg);
                                    if (bi && document_.boltGroups()[*bi].displayEntityId == id) {
                                        owned = true;
                                        break;
                                    }
                                }
                            }
                            if (!owned) continue;
                            selectedModels_.clear();
                            selectedModels_.push_back(*hit);
                            updateControls(); updateStatus(); invalidateCanvas();
                            if (componentEditRequest_) componentEditRequest_(rec);
                            return;
                        }
                    }
                }
                // GORUNUM AYARLARI (Tekla "Display" gibi): BOS ALANA cift tik ->
                // hangi nesne turlerinin ekranda gorunecegini belirleyen pencere.
                // Bos = model / kesme / kaynak / bilesen simgesi isabeti yok.
                // Ilk tik bos alanda secim penceresi baslatmis olabilir; iptal
                // edilir (aksi halde ikinci tik pencereyi kapatip secimi bozar).
                else if (!hitTestCutModifierAt(x, y) && !componentGlyphModelAt(x, y) &&
                         !weldGlyphHitAt(x, y) && !pendingWeld_ && !componentCommandActive()) {
                    selectionFirstCorner_.reset();
                    lastLeftClickTime_ = 0; // ucuncu tik yeni cift tik sayilmasin
                    updateStatus();
                    invalidateCanvas();
                    if (displaySettingsRequest_) displaySettingsRequest_();
                    return;
                }
            }
        }
    }
    // PROFIL UC TUTAMAKLARI (grip edit): Alt+tik tutamaga basinca move modu
    // aktif olur; 1. tik tasima baslangici (baz), 2. tik destinasyondur —
    // normal Move komutu gibi.
    const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
    if (altDown && transformCommand_ == TransformCommand::None && !drawingActive_ &&
        !workPlanePicking_ && !zoomWindowActive_ && !profileGrip_) {
        // P8: Alt+sol tik kesme nesnesi uzerinde -> kesme yonunu tersine
        // cevirir (invertSide). Isabet yoksa asagidaki profil-uc-grip
        // Alt davranisina dusulur.
        if (const auto cutHit = hitTestCutModifierAt(x, y)) {
            flipCutDirection(*cutHit);
            return;
        }
    }
    if (altDown && mode_ == EditMode::View3D) {
        const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (const auto grip = profileGripAt(x, y)) {
            const mm::GripRef ref{grip->first, grip->second};
            // COKLU SECIM: tutamaga Alt+tik noktayi secime ekler (Shift ile
            // eskiler korunur). Kume 1'den fazla nokta iceriyorsa 1. tik baz,
            // 2. tik hedef olur ve delta TUM secili noktalara uygulanir.
            if (!mm::gripIsSelected(selectedGrips_, ref)) {
                if (!shiftDown) selectedGrips_.clear();
                selectedGrips_.push_back(ref);
            }
            profileGrip_ = ProfileGrip{};
            profileGrip_->solidIndex = grip->first;
            profileGrip_->endIsTo = grip->second;
            profileGrip_->basePicked = false;
            profileGrip_->deltaMovesSelection = selectedGrips_.size() > 1;
            // Diger secili profiller KORUNUR: kume icindeki noktalar gorunur
            // kalsin (eskiden assign(1,..) diger profillerin secimini siliyordu).
            if (std::find(selectedModels_.begin(), selectedModels_.end(), grip->first) ==
                selectedModels_.end())
                selectedModels_.push_back(grip->first);
            const auto& m = document_.models()[grip->first];
            const Vec3 from{m.properties().axisFromX, m.properties().axisFromY,
                            m.properties().axisFromZ};
            const Vec3 to{m.properties().axisToX, m.properties().axisToY,
                          m.properties().axisToZ};
            profileGrip_->fixedPoint = grip->second ? from : to;
            profileGrip_->trackFrom = grip->second ? to : from;
            profileGrip_->cursorPoint = profileGrip_->trackFrom;
            // ALT+TIK = MOD BASLATMA (Selahattin 2026-10-31): "alt+tik tan sonra
            // baslangic ve bitis noktasi belirleyecegiz". Alt+tik sadece ucu
            // kavrar; ardindan 1. tik BASLANGIC, 2. tik BITIS noktasidir.
            profileGrip_->basePicked = false;
            clearTemporaryTracking();
            if (profileGrip_->deltaMovesSelection) {
                publishStatus(L"Kontrol noktası (" + std::to_wstring(selectedGrips_.size()) +
                              L" seçili): başlangıç noktasını seçin (1. tık) — delta tümüne uygulanır");
            } else {
                publishStatus(L"Ucu tasima: baslangic noktasini secin (1. tik)");
            }
        } else {
            profileGrip_.reset();
            // ALT + SURUKLEME = KONTROL NOKTASI PENCERE SECIMI (Selahattin
            // 2026-10-31): "alt a basiliyken window selection demek onceki
            // secili kontrol point varsa birak, window icinde kalan noktalari
            // sec; shift + window selection eskileri koru yenilerini ekle".
            // Yalniz SECILI profillerin tutamaklari aday oldugu icin secim
            // yoksa pencere baslatilmaz.
            if (!selectedModels_.empty()) {
                gripSelectionFirstCorner_ = POINT{x, y};
                gripSelectionAdditive_ = shiftDown;
                gripSelectionDragging_ = false;
                lastMouse_ = {x, y};
                SetCapture(canvas_);
                publishStatus(shiftDown
                    ? L"Kontrol noktası: pencere içindekiler MEVCUT seçime eklenecek (Shift+Alt)"
                    : L"Kontrol noktası: pencere içindekiler seçilecek (önceki seçim bırakılır)");
            }
        }
        updateControls(); updateStatus(); invalidateCanvas();
        return;
    }
    if (profileGrip_ && mode_ == EditMode::View3D) {
        // Move akisi: 1. tik baz, 2. tik destinasyon.
        profileGripClick(x, y);
        return;
    }
    if (GetKeyState(VK_CONTROL) < 0) {
        // Ctrl+sol tus (kullanici sarti): SURUKLEME = ekrani kayitli donus
        // merkezi etrafinda dondur. TIK (esik asilmadi) = eski Ctrl+tik
        // secimi. Karar BIRAKMADA verilir; boylece Ctrl+tik ile coklu
        // secim davranisi bozulmaz.
        if (mode_ == EditMode::View3D && !viewRotationLocked() && !drawingActive_ &&
            transformCommand_ == TransformCommand::None && !workPlanePicking_ &&
            !zoomWindowActive_ && !profileGrip_) {
            ctrlRotatePending_ = true;
            ctrlRotateStart_ = POINT{x, y};
            lastMouse_ = {x, y};
            SetCapture(canvas_);
            return;
        }
        // Ctrl+tiklama: bos modda nesne secimi (profil atama icin).
        updateHover(x, y);
        if (selectionMode_ == SelectionMode::Assembly) {
            if (!selectAtAssemblyMode(x, y, /*additive*/ true))
                { selectedModels_.clear(); selectedCutModifiers_.clear(); }
        } else if (!toggleWeldSelectionAt(x, y)) {
            if (!toggleModelSelection(x, y)) { selectedModels_.clear(); selectedCutModifiers_.clear(); }
        }
        // updateStatus publishes to both the hidden Win32 fallback status and
        // the visible Qt status bar; direct SetWindowTextW only reached the
        // hidden host.
        updateStatus();
        invalidateCanvas();
        return;
    }
    bool documentHasSolids = false;
    for (std::size_t i = 0; i < document_.models().size(); ++i) {
        if (!document_.models()[i].faces().empty() &&
            !document_.models()[i].properties().profileName.empty()) {
            documentHasSolids = true;
            break;
        }
    }
    if (transformCommand_ == TransformCommand::Trim && documentHasSolids) {
        // 3B kati trim (yalniz dokumanda profil katisi varken devrede):
        // kati -> kesim cizgisi -> kalacak taraf. Kati yokken normal 2B
        // cizgi trim akisi (asagidaki genel dal) oldugu gibi calisir.
        const auto hit = trimSolidPhase_ == 0 ? solidTrimTargetAt(x, y)
                : trimSolidPhase_ == 1 ? trimLineTargetAt(x, y)
                                       : trimExtendTargetAt(x, y);
        if (trimSolidPhase_ == 0) {
            if (hit && *hit < document_.models().size() &&
                !document_.models()[*hit].faces().empty()) {
                trimSolidIndex_ = *hit;
                trimSolidPhase_ = 1;
                selectedModels_.assign(1, *hit);
                publishStatus(L"Kesim çizgisini seçin (katiyi kesecek çizgi)");
                updateControls();
                invalidateCanvas();
            }
            FILE* phaseLog = fopen("model-maker-render.log", "a");
            if (phaseLog) {
                fprintf(phaseLog, "TRIM-PHASE0 hit=%d hasFaces=%d\n",
                        hit ? static_cast<int>(*hit) : -1,
                        (hit && *hit < document_.models().size() &&
                         !document_.models()[*hit].faces().empty()) ? 1 : 0);
                fclose(phaseLog);
            }
            if (hit && *hit < document_.models().size() &&
                document_.models()[*hit].faces().empty() &&
                document_.models()[*hit].vertices().size() == 2 &&
                document_.models()[*hit].properties().profileName.empty()) {
                trimLineIndex_ = *hit;
                trimSolidPhase_ = 3;
                selectedModels_.assign(1, *hit);
                publishStatus(L"Kesilecek katiya tıklayın");
                updateControls();
                invalidateCanvas();
                return;
            }
            return;
        }
        if (trimSolidPhase_ == 3) {
            if (const auto solid = solidTrimTargetAt(x, y)) {
                trimSolidIndex_ = *solid;
                selectedModels_.push_back(*solid);
                updateControls();
                invalidateCanvas();
                performSolidTrimByLine(trimLineIndex_);
            }
            return;
        }
        if (trimSolidPhase_ == 1) {
            RECT viewport{}; GetClientRect(canvas_, &viewport);
            std::optional<Vec3> pickPoint;
            if (mode_ == EditMode::Draw2D) {
                pickPoint = screenTo2D(x, y);
            } else {
                pickPoint = camera_.unprojectToPlane(
                    {static_cast<double>(x), static_cast<double>(y)},
                    std::max(1L, viewport.right), std::max(1L, viewport.bottom), workPlane_);
            }
            if (pickPoint) {
                double bestDistance = 1e18;
                std::optional<std::size_t> bestLine;
                for (std::size_t i = 0; i < document_.models().size(); ++i) {
                    const auto& candidate = document_.models()[i];
                    if (!candidate.faces().empty() || candidate.vertices().size() != 2) continue;
                    // Profil atanmis eksen cizgisi (kirisin olustugu cizgi)
                    // kesim cizgisi OLAMAZ — onunla kesim boruyu boyuna yarar.
                    if (!candidate.properties().profileName.empty()) continue;
                    const Vec3 a = candidate.vertices()[0];
                    const Vec3 b = candidate.vertices()[1];
                    const double abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
                    const double lengthSq = abx * abx + aby * aby + abz * abz;
                    double t = 0.0;
                    if (lengthSq > 1e-12) {
                        t = std::clamp(((pickPoint->x - a.x) * abx +
                                        (pickPoint->y - a.y) * aby +
                                        (pickPoint->z - a.z) * abz) / lengthSq, 0.0, 1.0);
                    }
                    const double dx = pickPoint->x - (a.x + t * abx);
                    const double dy = pickPoint->y - (a.y + t * aby);
                    const double dz = pickPoint->z - (a.z + t * abz);
                    const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (distance < bestDistance) {
                        bestDistance = distance;
                        bestLine = i;
                    }
                }
                if (!bestLine) {
                    publishStatus(L"Yakin cizgi bulunamadi — once bir cizgi cizin");
                } else {
                    selectedModels_.push_back(*bestLine);
                    updateControls();
                    invalidateCanvas();
                    performSolidTrimByLine(*bestLine);
                }
            }
            return;
        }

    }
    if (transformCommand_ != TransformCommand::None) {
        if (transformCommand_ == TransformCommand::Trim ||
            transformCommand_ == TransformCommand::Extend) {
            trimExtendLog(L"DOWN x=" + std::to_wstring(x) + L" y=" + std::to_wstring(y) +
                          L" phase=" + std::to_wstring(static_cast<int>(transformPhase_)) +
                          L" models=" + std::to_wstring(document_.models().size()));
        }
        if (transformCommand_ == TransformCommand::Fillet &&
            transformPhase_ == TransformPhase::Selecting) {
            const auto hit = trimExtendTargetAt(x, y);
            std::optional<Vec3> pick;
            if (mode_ == EditMode::Draw2D) pick = screenTo2D(x, y);
            else {
                RECT viewport{}; GetClientRect(canvas_, &viewport);
                pick = camera_.unprojectToPlane({static_cast<double>(x), static_cast<double>(y)},
                    std::max(1L, viewport.right), std::max(1L, viewport.bottom), workPlane_);
            }
            if (!hit || !pick || *hit >= document_.models().size()) {
                MessageBeep(MB_ICONWARNING);
            } else if (selectedModels_.empty()) {
                selectedModels_.push_back(*hit);
                filletFirstPick_ = *pick;
            } else if (*hit == selectedModels_.front() || !filletFirstPick_) {
                MessageBeep(MB_ICONWARNING);
            } else {
                const std::size_t firstIndex = selectedModels_.front();
                const auto result = filletLinesOnPlane(
                    document_.models()[firstIndex], *filletFirstPick_,
                    document_.models()[*hit], *pick, filletRadius_, workPlane_);
                if (!result) {
                    MessageBeep(MB_ICONWARNING);
                } else {
                    std::vector<WireframeModel> firstReplacement;
                    firstReplacement.push_back(result->first);
                    std::vector<WireframeModel> secondReplacement;
                    secondReplacement.push_back(result->second);
                    pushUndoSnapshot();
                    document_.replaceModel(firstIndex, std::move(firstReplacement));
                    document_.replaceModel(*hit, std::move(secondReplacement));
                    document_.addModel(result->arc);
                    cancelTransformCommand();
                }
            }
        } else if (transformPhase_ == TransformPhase::Selecting) {
            if (selectionFirstCorner_) completeWindowSelection(x, y);
            else if (!toggleModelSelection(x, y)) selectionFirstCorner_ = POINT{x, y};
        } else {
            if (transformCommand_ == TransformCommand::Trim ||
                transformCommand_ == TransformCommand::Extend) {
                if (transformPhase_ == TransformPhase::Destination) {
                    cursorScreen_ = {x, y};
                    if (selectionFirstCorner_) {
                        completeTrimExtendTargetSelection(x, y);
                    } else if (const auto target = trimExtendTargetAt(x, y)) {
                        bool applied = false;
                        if (mode_ == EditMode::Draw2D) {
                            applied = applyTrimExtendTarget(*target, screenTo2D(x, y));
                        } else {
                        RECT viewport{}; GetClientRect(canvas_, &viewport);
                        WorkPlane targetPlane = workPlane_;
                        if (!modifierBoundaries_.empty() && !modifierBoundaries_.front().vertices().empty())
                            targetPlane.origin = modifierBoundaries_.front().vertices().front();
                        if (const auto point = camera_.unprojectToPlane(
                                {static_cast<double>(x), static_cast<double>(y)},
                                std::max(1L, viewport.right), std::max(1L, viewport.bottom), targetPlane))
                                applied = applyTrimExtendTarget(*target, *point);
                        }
                        if (!applied) MessageBeep(MB_ICONWARNING);
                    } else {
                        selectionFirstCorner_ = POINT{x, y};
                    }
                } else MessageBeep(MB_ICONWARNING);
            } else {
                updateHover(x, y);
                if (hover_) {
                    const Vec3 point = hover_->point;
                    clearTemporaryTracking();
                    commitTransformPoint(point);
                }
            }
        }
        if (transformCommand_ == TransformCommand::Trim ||
            transformCommand_ == TransformCommand::Extend)
            trimExtendPreviewSuppressed_ = true;
        updateControls(); updateStatus(); invalidateCanvas();
        // Trim/Extend: WM_PAINT kuyruğu Qt gömme ortamında gecikebiliyor ve
        // sonuç ancak bir sonraki fare hareketinde görünüyor. Kuyruktan
        // bağımsız olarak sonucu eşzamanlı çiz (sonraki WM_PAINT aynı
        // durumu tekrar boyar, zararsız).
        if ((transformCommand_ == TransformCommand::Trim ||
             transformCommand_ == TransformCommand::Extend) &&
            !trimRegionRefreshed_) {
            trimExtendLog(L"SYNC DRAW baslıyor");
            if (HDC dc = GetDC(canvas_)) {
                RECT client{};
                GetClientRect(canvas_, &client);
                renderer_->draw(dc, client, document_, camera_, mode_, draftView());
                ReleaseDC(canvas_, dc);
                trimExtendLog(L"SYNC DRAW tamam client=" +
                              std::to_wstring(client.right) + L"x" +
                              std::to_wstring(client.bottom));
            } else {
                trimExtendLog(L"SYNC DRAW GetDC BASARISIZ");
            }
            // Parent/üst pencere boyamaları canvas'ı ezebiliyor; 80ms sonra
            // bir kez daha yeniden çiz (kısa gecikmeli garantili kare).
            SetTimer(window_, 6, 80, nullptr);
        }
        trimRegionRefreshed_ = false;
        return;
    }
    if (drawingActive_) {
        updateHover(x, y);
        if (hover_) {
            const Vec3 point = hover_->point;
            clearTemporaryTracking();
            commitPoint(point);
        }
    } else if (mode_ == EditMode::Draw2D && transformCommand_ == TransformCommand::None) {
        // Neutral selection: single click toggle, drag for window
        if (selectionFirstCorner_) {
            completeWindowSelection(x, y);
            trimExtendLog(L"SECIM-PENCERE sel=" + std::to_wstring(selectedModels_.size()));
        } else if (pendingWeld_) {
            // KAYNAK KOMUTU: parca sec; 2 parca olunca kaynagi otomatik olustur.
            std::optional<std::size_t> hit =
                hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
            if (hit) {
                if (std::find(selectedModels_.begin(), selectedModels_.end(), *hit) == selectedModels_.end())
                    selectedModels_.push_back(*hit);
                if (selectedModels_.size() >= 2) {
                    weldSelectedParts(pendingWeldType_, pendingWeldSize_, pendingWeldLength_, pendingWeldClass_);
                    cancelPendingWeldCommand();
                }
            } else {
                MessageBeep(MB_ICONWARNING);
            }
            selectionFirstCorner_.reset();
        } else if (selectionMode_ == SelectionMode::Assembly) {
            if (!selectAtAssemblyMode(x, y, /*additive*/ false))
                selectionFirstCorner_ = POINT{x, y};
        } else if (!toggleWeldSelectionAt(x, y)) {
            const bool toggled = toggleModelSelection(x, y);
            if (!toggled) selectionFirstCorner_ = POINT{x, y};
        }
        updateHover(x, y);
    } else if (mode_ == EditMode::View3D) {
        // 3B'de sol surukleme kamerayi dondurmez — 2B'deki gibi notr secim
        // penceresi cizer (rotate yalniz orta tusta; Alt+orta tus pan).
        if (selectionFirstCorner_) {
            completeWindowSelection(x, y);
            trimExtendLog(L"SECIM-PENCERE3D sel=" + std::to_wstring(selectedModels_.size()));
        } else if (pendingWeld_) {
            std::optional<std::size_t> hit;
            RECT client{}; GetClientRect(canvas_, &client);
            hit = hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                                 std::max(1L, client.right), std::max(1L, client.bottom), 10.0);
            if (hit) {
                if (std::find(selectedModels_.begin(), selectedModels_.end(), *hit) == selectedModels_.end())
                    selectedModels_.push_back(*hit);
                if (selectedModels_.size() >= 2) {
                    weldSelectedParts(pendingWeldType_, pendingWeldSize_, pendingWeldLength_, pendingWeldClass_);
                    cancelPendingWeldCommand();
                }
            } else {
                MessageBeep(MB_ICONWARNING);
            }
            selectionFirstCorner_.reset();
        } else if (selectionMode_ == SelectionMode::Assembly) {
            if (!selectAtAssemblyMode(x, y, /*additive*/ false))
                selectionFirstCorner_ = POINT{x, y};
        } else if (!toggleWeldSelectionAt(x, y)) {
            const bool toggled = toggleModelSelection(x, y);
            if (!toggled) selectionFirstCorner_ = POINT{x, y};
        }
        updateHover(x, y);
    }
    updateStatus(); updateControls(); invalidateCanvas();
}

void Application::onLeftButtonUp(int x, int y) {
    // KONTROL NOKTASI PENCERE SECIMI tamamlama (Alt basiliyken baslayan
    // surukleme): surukleme -> pencere secimi, tik -> secimi birak.
    if (gripSelectionFirstCorner_) {
        const POINT first = *gripSelectionFirstCorner_;
        const bool dragged = std::max(std::abs(x - first.x), std::abs(y - first.y)) >= 4;
        const bool additive = gripSelectionAdditive_;
        gripSelectionFirstCorner_.reset();
        gripSelectionAdditive_ = false;
        gripSelectionDragging_ = false;
        ReleaseCapture();
        if (dragged) {
            completeGripWindowSelection(first, POINT{x, y}, additive);
        } else if (!additive && !selectedGrips_.empty()) {
            // Alt+tik (bos alan): nokta secimini birak; NESNE secimi korunur.
            clearSelectedGrips();
            publishStatus(L"Kontrol noktası seçimi temizlendi");
            updateControls();
            updateStatus();
        }
        updateHover(x, y);
        invalidateCanvas();
        return;
    }
    if (gumballDrag_ != GumballHandle::None) {
        if (gumballNumericActive_) return;
        gumballDragMove(x, y); // include final pointer position before release
        if (!gumballPointerMoved_) {
            // Merkez tutamaci: tek tik sayisal kutu ACMAZ — cift tik UCS/yerel
            // hizalama icin ayrilmistir. Eksen/duzlem/olcek tutamaclari eskisi
            // gibi sayisal giris kutusu acar (yazilarak hassas deger girilir).
            if (gumballDrag_ == GumballHandle::Center) gumballEndDrag();
            else gumballRequestNumeric();
        }
        else gumballEndDrag();
        return;
    }
    if (viewCubeManipulating_) {
        RECT client{};
        GetClientRect(canvas_, &client);
        if (!viewCubeDragged_ && viewCubePressedView_) {
            const auto releasedView = ViewCube::hitTest(x, y, client.right, camera_);
            // Basma ve birakma AYNI hedefte: animasyonlu gecisi baslat.
            if (releasedView == viewCubePressedView_) applyViewCubeTarget(*viewCubePressedView_);
        }
        viewCubeManipulating_ = false;
        viewCubePressedView_.reset();
        ReleaseCapture();
        updateHover(x, y);
        invalidateCanvas();
        return;
    }
    if (ctrlRotatePending_) {
        // Esik asilmadi: bu bir Ctrl+TIK'tir -> eski secim davranisi
        // (bos alanda secim temizlenir). Ctrl+tik coklu secim KORUNUR.
        ctrlRotatePending_ = false;
        ReleaseCapture();
        updateHover(x, y);
        if (!toggleModelSelection(x, y)) { selectedModels_.clear(); selectedCutModifiers_.clear(); }
        updateStatus();
        updateControls();
        invalidateCanvas();
        return;
    }
    const bool wasRotating = rotating_;
    rotating_ = false;
    ReleaseCapture();
    if (wasRotating) updateHover(x, y);
    invalidateCanvas();
}

void Application::onMouseMove(int x, int y, WPARAM buttons) {
    cursorScreen_ = {x, y};
    trimExtendPreviewSuppressed_ = false;
    // KONTROL NOKTASI PENCERE SECIMI (Alt+surukleme): canli lastik dikdortgen.
    // Esik asildiginda surukleme sayilir; birakmada tamamlanir.
    if (gripSelectionFirstCorner_) {
        if (!gripSelectionDragging_ &&
            std::abs(x - gripSelectionFirstCorner_->x) +
                    std::abs(y - gripSelectionFirstCorner_->y) > 3)
            gripSelectionDragging_ = true;
        invalidateCanvas();
        return;
    }
    if (gumballDrag_ != GumballHandle::None) {
        gumballDragMove(x, y);
        return;
    }
    if (ctrlRotatePending_) {
        // Ctrl+sol tus: esik asilinca rotasyona terfi et (ayni karede
        // asagidaki rotating_ dali devralir; lastMouse_ basma noktasinda
        // oldugu icin sicrama olmaz).
        if (std::abs(x - ctrlRotateStart_.x) + std::abs(y - ctrlRotateStart_.y) >
            kCtrlRotateDragThresholdPx) {
            ctrlRotatePending_ = false;
            rotating_ = true;
        }
    }
    bool redraw = false;
    bool snapRedraw = false;
    // VIEWCUBE HOVER: kup uzerindeki hedef (yuz/kenar/kose/ISO) degistiginde
    // kareyi tazele — vurgu ancak cizimle gorunur. Kup uzerindeyken normal
    // snap/hover hatti calismaz (kup tuvalin en ustunde).
    if (mode_ == EditMode::View3D && !viewDef_ && !viewCubeManipulating_) {
        RECT cubeClient{};
        GetClientRect(canvas_, &cubeClient);
        if (ViewCube::containsWidget(x, y, cubeClient.right)) {
            const auto hovered = ViewCube::hitTest(x, y, cubeClient.right, camera_);
            if (!viewCubeHoverValid_ || !(hovered == viewCubeHover_)) {
                viewCubeHover_ = hovered;
                viewCubeHoverValid_ = true;
                invalidateCanvas();
            }
            return;
        }
        viewCubeHoverValid_ = false;
    }
    if (profileGrip_ && mode_ == EditMode::View3D) {
        // Move modunda track line + snap + tracking guide'lar: updateHover
        // tam snap/tracking/ortho/polar hattini calistirir (hover_ + cursorPoint).
        updateHover(x, y);
        KillTimer(window_, 4);
        snapPreviewActive_ = true;
        invalidateCanvas();
        return;
    }
    if (viewCubeManipulating_ && (buttons & MK_LBUTTON) && mode_ == EditMode::View3D) {
        const int dx = x - lastMouse_.x;
        const int dy = y - lastMouse_.y;
        if (dx != 0 || dy != 0) {
            camera_.rotate(-dx * 0.008, dy * 0.008);
            viewCubeDragged_ = true;
            lastMouse_ = {x, y};
            if (drawingActive_) updateHover(x, y);
            redraw = true;
        }
    } else if (rotating_ && (buttons & (MK_LBUTTON | MK_MBUTTON)) && mode_ == EditMode::View3D) {
        const int dx = x - lastMouse_.x;
        const int dy = y - lastMouse_.y;
        if (dx != 0 || dy != 0) {
            // TURNTABLE ORBIT, DOGRUDAN tepki (yumusatma/inertia YOK). Yatay =
            // yaw (dunya Z), dikey = pitch (kamera X), ±89° sinirli (Camera
            // icinde). Jest pivotu varsa onun etrafinda, yoksa R-tusu pivottu/
            // merkez etrafinda doner.
            const double yawDelta = dx * Camera::kOrbitRadiansPerPixel;
            const double pitchDelta = dy * Camera::kOrbitRadiansPerPixel;
            if (orbitGesturePivot_) camera_.rotateAbout(*orbitGesturePivot_, yawDelta, pitchDelta);
            else camera_.rotate(yawDelta, pitchDelta);
            lastMouse_ = {x, y};
            if (drawingActive_) updateHover(x, y);
            redraw = true;
        }
    } else if (panning2D_ && (buttons & MK_MBUTTON)) {
        if (mode_ == EditMode::Draw2D) {
            camera_.pan2DByPixels(x - lastMouse_.x, y - lastMouse_.y);
            // I4: 2B pan raster onizlemesi — son tam kareyi biriken piksel
            // otelemesiyle kaydir (renderer StretchBlt); fare birakilinca tam kare.
            pan2DPreviewOffset_.x += (x - lastMouse_.x);
            pan2DPreviewOffset_.y += (y - lastMouse_.y);
        } else {
            camera_.pan3DByPixels(x - lastMouse_.x, y - lastMouse_.y);
        }
        lastMouse_ = {x, y};
        updateHover(x, y);
        redraw = true;
    } else if (workPlanePicking_ && (pointPickPurpose_ == PointPickPurpose::WorkPlaneFace ||
                                     pointPickPurpose_ == PointPickPurpose::ViewToSurface)) {
        // YUZ ARACI HOVER: imlecin altindaki yuzu vurgula + aday calisma duzlemini
        // yesil hayalet + X/Y/Z oklariyla CANLI onizle. Bu modda snap hatti
        // (updateHover) DEGIL yuz raycast'i (refreshHoverCandidate) calisir; aksi
        // halde ne onizleme duzlemi ne de yuz vurgusu gorunur.
        // YUZEYE GORE GORUNUS ayni vurguyu kullanir (hayalet duzlem cizilmez).
        refreshHoverCandidate(x, y);
        redraw = true;
    } else if (pendingCutKind_ || pendingBolt_ || pendingFinPlate_ || componentCommandActive()) {
        // Verb-noun kesme/bolt/fin-plate bekleme modunda imlecin altindaki
        // secilebilir profil/duzlem/parcayi vurgula (hover highlight). Idle moddaki
        // refreshHoverCandidate bu modda cagrilmadigi icin burada tazelenir.
        refreshHoverCandidate(x, y);
        redraw = true;
    } else if (zoomWindowActive_ ||
               (transformCommand_ != TransformCommand::None && transformPhase_ == TransformPhase::Selecting) ||
               workPlanePicking_ || mode_ == EditMode::Draw2D || drawingActive_ ||
               (mode_ == EditMode::View3D && selectionFirstCorner_) ||
               (transformCommand_ != TransformCommand::None && transformPhase_ != TransformPhase::Selecting)) {
        {
            const auto hoverStart = std::chrono::steady_clock::now();
            updateHover(x, y);
            const double hoverMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - hoverStart).count();
            if (hoverMs > 2.0)
                trimExtendLog(L"HOVER ms=" + std::to_wstring(hoverMs) +
                              L" models=" + std::to_wstring(document_.models().size()));
        }
        redraw = true;
        snapRedraw = commandAllowsSnapping(drawingActive_, transformCommand_, transformPhase_,
                                           arrayItemCount_.has_value(), offsetDistance_.has_value());
    }
    if (snapRedraw) updateStatus();
    if (redraw) {
        // Motion overlay her boyutta: tam kare temiz tabanı motion buffer'a
        // yazar; hareket kareleri yalnızca taban + geri bildirim çizer.
        // HER hareket anında bir kare tetikler; timer-3 son çare yenileme,
        // timer-4 ise hareket durduktan sonraki tam karedir.
        KillTimer(window_, 4);
        snapPreviewActive_ = true;
        KillTimer(window_, 3);
        SetTimer(window_, 3, 50, nullptr);
        snapPreviewTimerArmed_ = true;
        invalidateCanvas();
    }
}

void Application::onCharacter(wchar_t character) {
    // TAB: TP kaydi WM_KEYDOWN'da yapilir (acquireTemporaryTrackingPoint);
    // TranslateMessage bunun WM_CHAR kopyasini da kuyruga koyar — yok say.
    if (character == L'\t') return;
    // GUMBALL drag surerken NUMERIK GIRIS: rakam/nokta/isaret -> input_;
    // Enter -> tam deger (mesafe mm / aci derece / olcek faktor) uygulanir.
    if (gumballDrag_ != GumballHandle::None) {
        if (character == L'\r') {
            if (!input_.empty()) {
                try {
                    const double value = std::stod(input_);
                    input_.clear();
                    applyGumballNumeric(value);
                    gumballEndDrag();
                    return;
                } catch (...) {
                    input_.clear();
                    MessageBeep(MB_ICONWARNING);
                }
            }
            updateStatus();
            invalidateCanvas();
            return;
        }
        if (character == L'\b') {
            if (!input_.empty()) input_.pop_back();
            updateStatus();
            invalidateCanvas();
            return;
        }
        if ((character >= L'0' && character <= L'9') || character == L'.' ||
            character == L',' || character == L'-') {
            input_.push_back(character == L',' ? L'.' : character);
            updateStatus();
            invalidateCanvas();
        }
        return;
    }
    if (profileAssignmentActive_) {
        if (character == L'\r') { commitProfileAssignment(); return; }
        if (character == 27) { // Esc
            profileAssignmentActive_ = false;
            profileInput_.clear();
            updateStatus(); invalidateCanvas();
            return;
        }
        if (character == L'\b') {
            if (!profileInput_.empty()) profileInput_.pop_back();
        } else if (iswalnum(character) || character == L'*' || character == L'-' ||
                   character == L'.' || character == L' ') {
            profileInput_ += static_cast<wchar_t>(towupper(character));
        } else {
            return;
        }
        std::wstring prompt = L"Profil adı: " + profileInput_;
        SetWindowTextW(status_, prompt.c_str());
        return;
    }
    if (character == L'\r' && transformCommand_ == TransformCommand::None &&
        lastTransformCommand_ != TransformCommand::None &&
        shouldRepeatLastModifierOnEnter(drawingActive_, !input_.empty(),
                                        zoomWindowActive_ || workPlanePicking_)) {
        startTransformCommand(lastTransformCommand_);
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    const bool transforming = transformCommand_ != TransformCommand::None;
    if (!transforming && !workPlanePicking_ &&
        ((mode_ != EditMode::Draw2D && !drawingActive_) || !dynamicInputEnabled_)) return;
    if (character == L'\r') {
        if (transformCommand_ == TransformCommand::Fillet &&
            transformPhase_ == TransformPhase::Selecting && !input_.empty()) {
            try {
                std::size_t used{};
                const double radius = std::stod(input_, &used);
                if (used != input_.size() || !std::isfinite(radius) || radius <= 0.0)
                    throw std::invalid_argument("fillet radius");
                filletRadius_ = radius;
                input_.clear();
            } catch (...) {
                MessageBeep(MB_ICONWARNING);
            }
        } else if (transformCommand_ == TransformCommand::Fillet &&
                   transformPhase_ == TransformPhase::Selecting) {
            cancelTransformCommand();
        } else if (transforming && transformPhase_ == TransformPhase::Selecting) {
            if (selectionFirstCorner_) selectionFirstCorner_.reset();
            else if (!selectedModels_.empty() &&
                     (transformCommand_ != TransformCommand::Offset || selectedModels_.size() == 1)) {
                if (transformCommand_ == TransformCommand::Delete) {
                    pushUndoSnapshot();
                    const auto affected [[maybe_unused]] = document_.deleteModels(selectedModels_);
#ifdef MM_HAS_OCC
                    // P6: silinen varlik kesme KAYNAGI/ARACI ise kaskad kaldirilan
                    // modifier'larin hedeflerini yeniden hesapla (kesme geri alinir).
                    for (const EntityId target : affected) recomputeCutTarget(target);
#endif
                    cancelTransformCommand();
                } else if (transformCommand_ == TransformCommand::Trim ||
                           transformCommand_ == TransformCommand::Extend) {
                    modifierBoundaries_.clear();
                    modifierBoundaries_.reserve(selectedModels_.size());
                    for (const auto index : selectedModels_)
                        if (index < document_.models().size())
                            modifierBoundaries_.push_back(document_.models()[index]);
                    selectedModels_.clear();
                    transformPhase_ = TransformPhase::Destination;
                } else if (transformCommand_ == TransformCommand::Offset && offsetDistance_) {
                    transformPhase_ = TransformPhase::Destination;
                } else if ((transformCommand_ == TransformCommand::CopyLinear ||
                            transformCommand_ == TransformCommand::MoveLinear) && linearDeltaRequest_) {
                    // DOGRUSAL KOPYA/TASIMA: secim tamamlandi -> taban noktasi
                    // yerine delta paneli (X/Y/Z) ya da iki-nokta modu.
                    requestLinearDeltaPanel();
                } else transformPhase_ = TransformPhase::BasePoint;
            }
            else MessageBeep(MB_ICONWARNING);
        } else if ((transformCommand_ == TransformCommand::LinearArray ||
                    transformCommand_ == TransformCommand::PolarArray) &&
                   transformPhase_ == TransformPhase::BasePoint && !arrayItemCount_ && !input_.empty()) {
            try {
                std::size_t used{};
                const auto count = std::stoull(input_, &used);
                if (used != input_.size() || count < 2 || count > 1000)
                    throw std::invalid_argument("array count");
                arrayItemCount_ = static_cast<std::size_t>(count);
                input_.clear();
            } catch (...) {
                MessageBeep(MB_ICONWARNING);
            }
        } else if (transformCommand_ == TransformCommand::Offset &&
                   transformPhase_ == TransformPhase::BasePoint && !input_.empty()) {
            try {
                std::size_t used{};
                const double distance = std::stod(input_, &used);
                if (used != input_.size() || !std::isfinite(distance) || distance <= 0.0)
                    throw std::invalid_argument("offset distance");
                offsetDistance_ = distance;
                transformPhase_ = TransformPhase::Destination;
                input_.clear();
            } catch (...) {
                MessageBeep(MB_ICONWARNING);
            }
        } else if (transforming && transformPhase_ == TransformPhase::Destination && input_.empty() &&
                   (isCopyTransform(transformCommand_) ||
                    transformCommand_ == TransformCommand::Trim ||
                    transformCommand_ == TransformCommand::Extend)) {
            cancelTransformCommand();
        } else if (transforming && transformPhase_ == TransformPhase::Destination && !input_.empty() &&
                   (transformCommand_ == TransformCommand::CopyLinear ||
                    transformCommand_ == TransformCommand::MoveLinear) &&
                   transformBase_) {
            // DOGRUSAL KOPYA/TASIMA: hedef adiminda "dx,dy,dz" (veya "dx,dy", ya da
            // tek sayi = baz noktasindan imlec yonunde mesafe) X/Y/Z RELATIF
            // oteleme olarak uygulanir. Nokta tiklamak da ayni sonucu verir.
            const auto delta = mm::parseAxisDeltaText(input_,
                transformBase_ ? std::optional<Vec3>{*transformBase_} : std::nullopt,
                hover_ ? std::optional<Vec3>{hover_->point} : std::nullopt);
            if (!delta) {
                MessageBeep(MB_ICONWARNING);
            } else {
                input_.clear();
                clearTemporaryTracking();
                // Panel/klavye deltalari IS DUZLEMI eksenlerindedir -> dunyaya cevir.
                const Vec3 wd = mm::workPlaneDeltaToWorld(workPlane_, *delta);
                commitTransformPoint(*transformBase_ + wd);   // KOPYA aktif kalir
            }
        } else
        if (!input_.empty()) {
            const auto origin = workPlanePicking_ && !workPlanePoints_.empty()
                ? std::optional<Vec3>{workPlanePoints_.back()}
                : (transforming ? transformBase_ : anchor_);
            if (const auto point = parseDynamicPoint(input_, origin, hover_ ? std::optional<Vec3>{hover_->point}
                                                                             : std::nullopt)) {
                clearTemporaryTracking();
                if (workPlanePicking_) commitWorkPlanePoint(*point);
                else if (transforming) commitTransformPoint(*point);
                else commitPoint(*point);
                input_.clear();
            }
            else MessageBeep(MB_ICONWARNING);
        } else if (tool_ == DrawTool::Polyline || tool_ == DrawTool::Face3D) cancelDrawing();
    } else if (character == L'\b') {
        if (!input_.empty()) input_.pop_back();
    } else if ((character >= L'0' && character <= L'9') || character == L'-' || character == L'+' ||
               character == L'.' || character == L',' || character == L'<' || character == L'@')
        input_.push_back(character);
    SetCursor(currentCanvasCursor());
    updateStatus(); invalidateCanvas();
}

void Application::commitPoint(const Vec3& point) {
    // DIVIDE 1-NOKTA MODU: iki point objesi seciliyken ilk tik, verilen noktayi
    // degil secili iki noktanin ORTASINA tek nokta yerlestirir (komut 2 nokta
    // yerine 1 nokta kabul eder). Klasik 2-tik bolme yalniz 2 point secili
    // degilken calisir.
    if (tool_ == DrawTool::Divide && !anchor_) {
        if (const auto mid = selectedTwoPointMidpoint()) {
            pushUndoSnapshot();
            auto pt = WireframeModel::point(*mid);
            EntityProperties props = currentEntityProperties();
            props.trueColor = 0xFF0000u;     // kirmizi
            props.effectiveColor = 0xFF0000u;
            pt.setProperties(props);
            document_.addModel(std::move(pt));
            publishStatus(L"Bölme: seçili iki noktanın ortasına 1 nokta yerleştirildi");
            return;
        }
    }
    // KOLON: tek tıkla tıklanan noktaya dik kolon (props profil+malzeme+top/bottom).
    if (tool_ == DrawTool::Column) {
        placeColumn(point);
        anchor_.reset();
        return;
    }
    if (tool_ == DrawTool::Face3D) {
        if (!facePoints_.empty() && point == facePoints_.back()) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        facePoints_.push_back(point);
        anchor_ = point;
        if (facePoints_.size() == 4) {
            addStyledModel(WireframeModel::face3D(
                {facePoints_[0], facePoints_[1], facePoints_[2], facePoints_[3]}));
            facePoints_.clear();
            anchor_.reset();
        }
        return;
    }
    if (!anchor_) { anchor_ = point; return; }
    const Vec3 start = *anchor_;
    switch (tool_) {
    case DrawTool::Line:
        if (point != start) {
            // B6: CIZGI her zaman DUZ cizgi uretir — paneldeki aktif profil
            // (pendingProfileName_) YALNIZ Kolon/Kiris komutlarinda kullanilir.
            // IS-DUZLEMI referansi: sonradan profil atandiginda kesit
            // egik duzleme oturur (world UCS'ine donmez).
            WireframeModel line = WireframeModel::line(start, point);
            auto lineProps = line.properties();
            const Vec3 planeN = workPlane_.normal;
            if (std::isfinite(planeN.x) && std::isfinite(planeN.y) &&
                std::isfinite(planeN.z) &&
                (std::fabs(planeN.x) > 1e-9 || std::fabs(planeN.y) > 1e-9 ||
                 std::fabs(planeN.z) > 1e-9)) {
                lineProps.sectionNormalX = planeN.x;
                lineProps.sectionNormalY = planeN.y;
                lineProps.sectionNormalZ = planeN.z;
                line.setProperties(std::move(lineProps));
            }
            addStyledModel(std::move(line));
        }
        anchor_.reset();
        break;
    case DrawTool::Beam:
        // KIRIS: profil ZORUNLU. Qt komut kapisi (draw.beam) profilsiz
        // baslatmaz; burada savunma olarak profilsiz kullanim hicbir sey
        // uretmez, kullaniciya soylenir.
        if (point != start) {
            if (!pendingProfileName_.empty())
                assignProfileToLine(start, point, pendingProfileName_);
            else
                publishStatus(L"Kiriş: profil zorunlu (Özellikler panelinden seçin)");
        }
        anchor_.reset();
        break;
    case DrawTool::Polyline:
        if (point != start) {
            if (polylineModelIndex_ && *polylineModelIndex_ < document_.models().size()) {
                // Mevcut polyline'i tek obje olarak uzat.
                const auto& existing = document_.models()[*polylineModelIndex_];
                std::vector<Vec3> vertices = existing.vertices();
                vertices.push_back(point);
                WireframeModel extended = WireframeModel::polyline(vertices);
                extended.setProperties(existing.properties());
                document_.replaceModel(*polylineModelIndex_,
                                       std::vector<WireframeModel>{std::move(extended)});
            } else {
                pushUndoSnapshot();
                addStyledModel(WireframeModel::polyline(std::vector<Vec3>{start, point}));
                polylineModelIndex_ = document_.models().size() - 1;
            }
        }
        anchor_ = point;
        break;
    case DrawTool::Rectangle:
        if (point != start) {
            if (mode_ == EditMode::View3D)
                addStyledModel(WireframeModel::rectangleOnPlane(workPlane_, workPlane_.toPlane(start),
                                                                 workPlane_.toPlane(point)));
            else addStyledModel(WireframeModel::rectangle(start, point));
        }
        anchor_.reset();
        break;
    case DrawTool::Circle: {
        double radius{};
        if (mode_ == EditMode::View3D) {
            const Vec2 center = workPlane_.toPlane(start);
            const Vec2 edge = workPlane_.toPlane(point);
            radius = std::hypot(edge.x - center.x, edge.y - center.y);
            if (radius > 0.0) addStyledModel(WireframeModel::circleOnPlane(workPlane_, center, radius));
        } else {
            radius = std::hypot(point.x - start.x, point.y - start.y);
            if (radius > 0.0) addStyledModel(WireframeModel::circle(start, radius));
        }
        anchor_.reset(); break;
    }
    case DrawTool::Face3D:
        break;
    case DrawTool::Divide: {
        // DIVIDE: iki nokta arasina, girilen ADET kadar point objesi atar
        // (esit aralikli; uclar haric). N adet -> t = 1/(N+1) .. N/(N+1).
        if (point != start) {
            pushUndoSnapshot();
            std::size_t placed = 0;
            for (std::size_t i = 1; i <= divideCount_; ++i) {
                const double t = static_cast<double>(i) / static_cast<double>(divideCount_ + 1);
                auto pt = WireframeModel::point(start + (point - start) * t);
                EntityProperties props = currentEntityProperties();
                // trueColor SART: BYLAYER (colorIndex 256) + trueColor yoksa
                // Document effectiveColor'i KATMAN renginden yeniden hesaplar
                // (resolveEffectiveProperties) ve entity'nin kendi rengini ezer.
                props.trueColor = 0xFF0000u;     // kirmizi
                props.effectiveColor = 0xFF0000u;
                pt.setProperties(props);
                document_.addModel(std::move(pt));
                ++placed;
            }
            publishStatus(L"Bölme: " + std::to_wstring(placed) + L" nokta yerleştirildi (" +
                          std::to_wstring(divideCount_) + L" adet)");
        }
        anchor_.reset();
        break;
    }
    default:
        // DrawTool::Column buraya gelmez: yukarida erken doner (placeColumn).
        // default -Wswitch uyarisini bilincli olarak susturur.
        break;
    }
}

void Application::clearTemporaryTracking() {
    // Timer 5 (eski 450 ms dwell) artik kurulmuyor; yine de kalinti olmasin.
    if (window_) KillTimer(window_, 5);
    temporaryAcquireCandidate_.reset();
    temporaryTrackingPoints_.clear();
    temporaryTrackingGuides_.clear();
    temporaryDerivedPoints_.clear();
    temporaryPerpendicularPoints_.clear();
    polarTrackingLocked_ = false;
    temporaryTrackingLocked_ = false;
}

// TP (gecici izleme noktasi) KAYDI — TAB tusu. Eskiden nokta 450 ms BEKLEME
// (dwell) ile OTOMATIK kaydediliyordu; kullanici sarti: "TP noktalarini tab
// tusu ile koyalim, esc tp leri sifirlar". Boylece nokta kullanicinin istedigi
// anda ve istedigi snap noktasina konur (bekleme sirasinda kacirma yok).
//
// HAM snap adayi kullanilir (temporaryAcquireCandidate_), hover_->point DEGIL:
// hover_ polar/ortho kisitiyla DEGISMIS olabilir, TP gercek snap noktasina
// oturmali. Aday updateHover'da tazelenir (polar acik + obje snap'i varken).
void Application::acquireTemporaryTrackingPoint() {
    if (!polarTrackingEnabled_) {
        publishStatus(L"TP: polar tracking kapali (F10 ile ac)");
        MessageBeep(MB_ICONWARNING);
        return;
    }
    if (!temporaryAcquireCandidate_) {
        publishStatus(L"TP: imlecte snap noktasi yok");
        MessageBeep(MB_ICONWARNING);
        return;
    }
    const Vec3 point = temporaryAcquireCandidate_->point;
    if (std::find(temporaryTrackingPoints_.begin(), temporaryTrackingPoints_.end(), point) !=
        temporaryTrackingPoints_.end()) {
        publishStatus(L"TP: bu nokta zaten kayitli");
        return;
    }
    if (temporaryTrackingPoints_.size() >= 8) temporaryTrackingPoints_.erase(temporaryTrackingPoints_.begin());
    temporaryTrackingPoints_.push_back(point);
    publishStatus(L"TP" + std::to_wstring(temporaryTrackingPoints_.size()) +
                  L" kaydedildi (TAB) — Esc hepsini temizler");
    // Yeni TP ile turetilmis noktalar (orta/dikme/kose) hemen hesaplansin.
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateStatus();
    invalidateCanvas();
}

void Application::cancelDrawing() {
    polylineModelIndex_.reset();
    anchor_.reset();
    facePoints_.clear();
    input_.clear();
    clearTemporaryTracking();
    drawingActive_ = false;
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    // KESME NESNELERI SECIMI (P5): kesme secimi + hover hinti de sifirlanir.
    selectedCutModifiers_.clear();
    hoverModel_.reset();
    hoverCutModifier_.reset();
}

void Application::startTransformCommand(TransformCommand command) {
    cancelPendingCutCommand();
    cancelPendingFinPlateCommand();
    cancelPendingComponentCommand();
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    // cancelDrawing seçimi de temizler; noun-verb akışı için koru.
    trimExtendLog(L"STARTCMD cmd=" + std::to_wstring(static_cast<int>(command)) +
                  L" sel-giris=" + std::to_wstring(selectedModels_.size()));
    auto preservedSelection = std::move(selectedModels_);
    auto preservedCuts = std::move(selectedCutModifiers_);
    cancelDrawing();
    selectedModels_ = std::move(preservedSelection);
    selectedCutModifiers_ = std::move(preservedCuts);
    trimExtendLog(L"STARTCMD cancel-sonrasi sel=" + std::to_wstring(selectedModels_.size()));

    // Noun-verb: boş ekranda seçilmiş modeller/kesmeler komutun verisidir.
    if (command == TransformCommand::Delete &&
        (!selectedModels_.empty() || !selectedCutModifiers_.empty())) {
        if (!selectedModels_.empty()) {
            pushUndoSnapshot();
            const auto affected [[maybe_unused]] = document_.deleteModels(selectedModels_);
            selectedModels_.clear();
#ifdef MM_HAS_OCC
            // P6: silinen varlik kesme KAYNAGI/ARACI ise kaskad kaldirilan
            // modifier'larin hedeflerini yeniden hesapla (kesme geri alinir).
            for (const EntityId target : affected) recomputeCutTarget(target);
#endif
        }
        deleteSelectedCutModifiers();
        cancelTransformCommand();
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }

    // PARAMETRELI KOMUTLAR: edit box (Qt QInputDialog) ile parametreyi iste.
    transformBase_.reset();
    filletFirstPick_.reset();
    offsetDistance_.reset();
    arrayItemCount_.reset();
    if (command == TransformCommand::Offset) {
        const auto distance = requestDoubleParameter(L"Ofset mesafesi", L"");
        if (!distance) { updateStatus(); return; }
        offsetDistance_ = *distance;
    } else if (command == TransformCommand::Fillet) {
        const auto radius = requestDoubleParameter(L"Fillet yarıçapı", L"1.0");
        if (!radius) { updateStatus(); return; }
        filletRadius_ = *radius;
    } else if (command == TransformCommand::LinearArray ||
               command == TransformCommand::PolarArray) {
        const auto count = requestCountParameter(L"Dizi öğe sayısı (2-1000)", L"2");
        if (!count) { updateStatus(); return; }
        arrayItemCount_ = *count;
    }

    lastTransformCommand_ = command;
    transformCommand_ = command;
    pendingCopySelection_.clear();   // yeni komut: onceki kopya secimi gecersiz
    linearPickMode_ = false;         // yeni komut: iki-nokta modu kapali
    if (command == TransformCommand::Trim || command == TransformCommand::Extend) {
        if (!selectedModels_.empty()) {
            // Seçili modeller sınır (kesici) olur; doğrudan hedef seçimine geç.
            modifierBoundaries_.clear();
            modifierBoundaries_.reserve(selectedModels_.size());
            for (const auto index : selectedModels_)
                if (index < document_.models().size())
                    modifierBoundaries_.push_back(document_.models()[index]);
            selectedModels_.clear();
            transformPhase_ = TransformPhase::Destination;
        } else {
            modifierBoundaries_.clear();
            transformPhase_ = TransformPhase::Selecting;
        }
    } else if (command == TransformCommand::Offset && selectedModels_.size() != 1) {
        selectedModels_.clear();
        transformPhase_ = TransformPhase::Selecting;
    } else if (command == TransformCommand::Offset && offsetDistance_) {
        // Mesafe onceden girildi (edit box): dogrudan yan taraf secimine gec.
        transformPhase_ = TransformPhase::Destination;
    } else if (!selectedModels_.empty()) {
        transformPhase_ = TransformPhase::BasePoint;
    } else {
        transformPhase_ = TransformPhase::Selecting;
    }
    selectionFirstCorner_.reset();
    lastTrimExtendStatus_.clear();
    drawingActive_ = false;
    hover_.reset();
    SetCursor(currentCanvasCursor());
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    // DOGRUSAL KOPYA/TASIMA GIRDI PANELI (kullanici talebi): secim hazirsa
    // (onceden secilmis ya da noun-verb) taban noktasi tiklamasi ISTEME, once
    // X/Y/Z delta panelini ac. Panelde "Iki Nokta Sec" secilirse delta iki
    // tiklamayla belirlenir. Callback bagli degilse (portable testler) eski
    // akis — taban + hedef noktasi — aynen gecerlidir.
    if ((command == TransformCommand::CopyLinear || command == TransformCommand::MoveLinear) &&
        !selectedModels_.empty() && linearDeltaRequest_)
        requestLinearDeltaPanel();
    // KONTROL NOKTASI KUMESI: noktalar seciliyken tasima komutu NOKTALARI
    // tasir (model degil); kullanici hangi kumeyi tasidigini bilsin.
    if (isMoveTransform(command) && !selectedGrips_.empty())
        publishStatus(L"Kontrol noktası taşıma: " + std::to_wstring(selectedGrips_.size()) +
                      L" nokta seçili — delta tümüne uygulanacak");
    trimExtendLog(L"APP BASLADI build=" __DATE__ " " __TIME__);
}

void Application::applyStartupDefaults() {
    // TAM NO-OP — kilitlenme teşhisi.
    // 3165c04 (no-op): donma yok (teyit). 962720b (grid otomatik olusunca):
    // donma. O halde donmayi YAPAN grid'in acilista otomatik olusmasi —
    // GL degil (0050b1c'de GL kapatilip grid birakilinca da dondu).
    // Grid'i menuden elle ekleyince test et; acilista otomatik ekleme kapali.
    // (Kullanici "Yapı Gridi Oluştur" ile zaten grid ekleyebilir — 32cf62d.)
}

void Application::applyStartupDefaults3D() {
    // VARSAYILAN BASLANGIC (kullanici talebi): 3B + Solid + GL.
    // Grid otomatik OLUSTURULMAZ (2562b57: acilista grid donmaya yol acti).
    // Kamera/zoom extents cagrilmaz (0x0 canvas'ta fit kamerayi bozabilir).
    if (mode_ != EditMode::View3D) toggle3DView();
    setVisualStyle(VisualStyle::Solid);
    tryEnableStartupGpu(); // canvas henuz 0x0 ise ilk gecerli resize'da tekrar denenir
}

void Application::tryEnableStartupGpu() {
    if (gpuLinesEnabled_ || !startupGpuEnabled_) return; // zaten GL / istek yok / denendi
    if (!canvas_ || !IsWindow(canvas_)) return;           // canvas henuz yok
    RECT rc{};
    if (!GetClientRect(canvas_, &rc) || rc.right <= 0 || rc.bottom <= 0) return; // 0x0: ertele
    startupGpuEnabled_ = false; // TEK deneme

    std::error_code ec;
    const auto guard = startupGpuGuardPath();
    if (forceGdiRequested()) {
        startupNotice_ = L"GDI (MM_FORCE_GDI)";
        updateStatus();
        return;
    }
    if (std::filesystem::exists(guard, ec)) {
        // Onceki acilista GL yarida kaldi (donma/cokme) -> bu sefer GDI.
        std::filesystem::remove(guard, ec);
        startupNotice_ = L"Önceki açılışta GL yanıt vermedi — GDI ile başlatıldı (F6 = GL)";
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) { fprintf(diag, "STARTUP-GL skipped (stale guard)\n"); fclose(diag); }
        updateStatus();
        return;
    }
    {
        std::ofstream marker(guard, std::ios::trunc);
        marker << "GL startup in progress\n";
        startupGpuGuardArmed_ = static_cast<bool>(marker);
    }
    toggleGpuLines();
    const bool glActive = gpuLinesEnabled_ && renderBackend_ && renderBackend_->isHardwareAccelerated();
    if (!glActive) {
        // GL baglami kurulamadi (eski surucu / RDP / GL 3.3 yok): GDI'de kal.
        if (gpuLinesEnabled_) gpuLinesEnabled_ = false;
        clearStartupGpuGuard();
        startupNotice_ = L"GL başlatılamadı — GDI kullanılıyor";
        updateStatus();
        invalidateCanvas();
    }
}

void Application::clearStartupGpuGuard() {
    if (!startupGpuGuardArmed_) return;
    startupGpuGuardArmed_ = false;
    std::error_code ec;
    std::filesystem::remove(startupGpuGuardPath(), ec);
}

std::size_t Application::createModelGrid(GridDefinition grid) {
    // TEKLA TARZI GRID: kaynak SPESIFIKASYONDUR (xCoords/yCoords/zCoords +
    // etiketler + uzanti + orijin); cizim geometrisi buradan TUREtilir.
    if (grid.name.empty()) grid.name = "GRID";
    // Etiketler: liste doluysa eksikler otomatik tamamlanir; liste tamamen
    // bos birakilirsa etiketsiz kalir (Tekla: etiket kutusu bos olabilir).
    ensureGridLabels(grid);
    rebuildGridAxes(grid);

    pushUndoSnapshot();
    // Document::addGrid KENDI undo op'unu (GridAdd) kaydeder — burada ikinci
    // kez kaydetme (cift geri alma adimi olur).
    const std::size_t index = document_.addGrid(std::move(grid));
    updateControls();
    invalidateCanvas();
    return index;
}

bool Application::updateModelGrid(std::size_t index, GridDefinition grid) {
    if (index >= document_.grids().size()) return false;
    ensureGridLabels(grid);
    pushUndoSnapshot();
    if (!document_.setGrid(index, std::move(grid))) return false;
    updateControls();
    invalidateCanvas();
    return true;
}

bool Application::removeModelGrid(std::size_t index) {
    if (index >= document_.grids().size()) return false;
    pushUndoSnapshot();
    document_.removeGrid(index);
    updateControls();
    invalidateCanvas();
    return true;
}

bool Application::setModelGridVisible(std::size_t index, bool visible) {
    const bool ok = document_.setGridVisible(index, visible);
    if (ok) {
        updateControls();
        invalidateCanvas();
    }
    return ok;
}

void Application::toggle3DView() {
    if (viewDef_) {
        // Gorunus penceresi her zaman 3B (sabit duzlem); 2B plan yok.
        // V = gorunusu ilk yonune dondur ve sigdir (Tekla "redraw view").
        fitViewport(canvas_);
        publishStatus(L"Görünüş penceresi 2B plana geçmez — görünüş yeniden sığdırıldı");
        return;
    }
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    const bool entering3D = mode_ != EditMode::View3D;
    mode_ = mode_ == EditMode::View3D ? EditMode::Draw2D : EditMode::View3D;
    drawingActive_ = mode_ == EditMode::Draw2D;
    // 3D'ye gecince kamerayi izometrik konuma al: XY duzlemi yere paralel
    // (yatay), Z dikey yukari — Tekla/AutoCAD model gorunumu. 2B'ye donuste
    // kamera ayarina dokunma (plan bakisi Draw2D projeksiyonundan gelir).
    if (entering3D) camera_.setView(StandardView::Isometric);
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
#ifdef MM_HAS_SPACEMOUSE
    // SpaceMouse her 3B girisinde (yeniden) baslatilir; 2B'ye donunce durur.
    if (mode_ == EditMode::View3D) {
        ensureSpaceMouseStarted();
    } else {
        if (spaceMouse_ && spaceMouse_->running()) {
            spaceMouse_->stop();
        }
    }
#endif
}

void Application::ensureSpaceMouseStarted() {
#ifdef MM_HAS_SPACEMOUSE
    if (mode_ != EditMode::View3D) return;
    if (!spaceMouse_) {
        spaceMouse_ = std::make_unique<SpaceMouseNav>(camera_, document_);
        spaceMouse_->setViewChangedCallback([this]() {
            // Navlib kendi thread'inden cagirir — boyama ana thread'de.
            InvalidateRect(canvas_, nullptr, FALSE);
        });
    }
    if (!spaceMouse_->running()) {
        const bool started = spaceMouse_->start();
        publishStatus(started ? L"SpaceMouse etkin (3Dconnexion Navlib)"
                              : L"SpaceMouse kurulamadi (surucu/navlib.dll yok)");
    }
#endif
}

void Application::toggleSnapType(SnapType type) noexcept {
    auto idx = static_cast<std::size_t>(type);
    if (idx < enabledSnapTypes_.size()) enabledSnapTypes_[idx] = !enabledSnapTypes_[idx];
}

void Application::setCurrentLayer(const std::string& layer) {
    currentLayer_ = layer;
    // Secili nesneler varsa katman dogrudan atanir (AutoCAD davranisi).
    if (!selectedModels_.empty()) {
        document_.setModelLayer(selectedModels_, layer);
        updateControls();
        invalidateCanvas();
    }
}

void Application::setCurrentColorChoice(int index) noexcept {
    if (index < 0 || index >= static_cast<int>(colorChoices.size())) return;
    currentColorChoice_ = index;
    // Secili nesne varsa renk dogrudan atanir (AutoCAD davranisi);
    // yoksa renk sonraki cizimlerin rengi olur.
    if (selectedModels_.empty()) return;
    const auto choice = colorChoices[static_cast<std::size_t>(index)];
    // KULLANICI: "props taki ozellikler secili elemana saglikli uygulanmiyor".
    // Eskiden ByLayer secildiginde erken return ediliyordu: yani listeden
    // "ByLayer" secmek secili elemanin rengini DEGISTIRMIYORDU (onceki
    // override rengi kaliyordu). Artik ByLayer override'i TEMIZLER
    // (trueColor = nullopt, colorIndex = 256) — katman rengine doner.
    document_.setModelColor(selectedModels_, choice.color);
    updateControls();
    invalidateCanvas();
}

void Application::setCurrentLineTypeChoice(int index) noexcept {
    if (index < 0 || index >= static_cast<int>(lineTypeChoices.size())) return;
    currentLineTypeChoice_ = index;
    if (selectedModels_.empty()) return;
    const auto& choice = lineTypeChoices[static_cast<std::size_t>(index)];
    document_.setModelLineType(selectedModels_, choice.value);
    updateControls();
    invalidateCanvas();
}

void Application::refreshLayerList() { refreshLayerCombo(); }

std::vector<std::string> Application::layerNames() const {
    return document_.layerNames();
}

bool Application::createLayer(std::string name) {
    bool ok = document_.createLayer(std::move(name));
    if (ok) refreshLayerList();
    return ok;
}

bool Application::deleteLayer(const std::string& name) {
    if (name == "0") return false; // cannot delete default layer
    bool ok = document_.deleteLayer(name);
    if (ok) refreshLayerList();
    return ok;
}

bool Application::renameLayer(const std::string& oldName, std::string newName) {
    if (oldName == "0") return false; // cannot rename default layer
    bool ok = document_.renameLayer(oldName, std::move(newName));
    if (ok) refreshLayerList();
    return ok;
}

const std::unordered_map<std::string, EntityProperties>&
Application::layerProperties() const {
    return document_.layers();
}

const std::vector<std::string>&
Application::lineTypePalette() {
    static std::vector<std::string> values;
    if (values.empty()) {
        values.reserve(lineTypeChoices.size());
        for (const auto& choice : lineTypeChoices)
            values.push_back(choice.value);
    }
    return values;
}

const std::vector<std::pair<const wchar_t*, std::optional<std::uint32_t>>>&
Application::colorPalette() {
    static const std::vector<std::pair<const wchar_t*, std::optional<std::uint32_t>>> palette = []() {
        std::vector<std::pair<const wchar_t*, std::optional<std::uint32_t>>> p;
        for (const auto& c : colorChoices)
            p.emplace_back(c.label, c.color);
        return p;
    }();
    return palette;
}

void Application::setStandardView(StandardView view) {
    // Gorunus penceresi: yon iki noktayla tanimli — standart gorunus yonu
    // DEGISTIRMEZ; dilim normali sabit kalsin diye yalnizca yeniden sigdirir.
    if (viewRotationLocked()) {
        fitViewport(canvas_);
        publishStatus(L"Görünüş yönü iki noktayla tanımlı — sığdırıldı");
        return;
    }
    cancelZoomWindow2D();
    // Kosan bir ViewCube animasyonu varsa iptal et: kullanici baska bir
    // gorunus istedi, iki animasyon ustuste binmesin.
    if (viewCubeAnimActive_) {
        viewCubeAnimActive_ = false;
        viewCubeAnimTarget_.reset();
        KillTimer(window_, 9);
    }
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    profileGrip_.reset();
    hover_.reset();
    camera_.setView(view);
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    ensureSpaceMouseStarted();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

// --- MODERN VIEWCUBE (26 yon) ------------------------------------------------
// Gecis animasyonu: mevcut rotasyon ile hedef rotasyon arasinda quaternion
// slerp. Ara kareler setRotationMatrix ile yazilir — donus merkezi ve GRID
// KILIDI dokunulmaz (yoksa animasyon sirasinda grid ailesi sicrar). Son
// karede hedefe KESIN oturulur ve kilit/pivot normal apply ile kurulur.
void Application::applyViewCubeTarget(const ViewCubeTarget& target) {
    // Iki noktali gorunus penceresi: yon tanimli — yalniz yeniden sigdir.
    if (viewRotationLocked()) {
        fitViewport(canvas_);
        publishStatus(L"Görünüş yönü iki noktayla tanımlı — sığdırıldı");
        return;
    }
    cancelZoomWindow2D();
    // B5: kup tiklamasi yalniz KAMERA degistirir — secim ve aktif komut
    // KORUNUR. cancelTransformCommand/cancelDrawing (selectedModels_.clear)
    // ve drawingActive_=false burada OLMAMALI; aksi halde komut ortasinda
    // (or. Tasi, ilk nokta alindi) kupa tiklamak komutu iptal edip secimi
    // silerdi. Gecis animasyonu yalniz rotasyonu yazar.
    hover_.reset();

    viewCubeAnimTarget_ = target;
    viewCubeAnimFrom_ = camera_.rotationMatrix();
    viewCubeAnimTo_ = viewCubeTargetRotation(target);
    viewCubeAnimT_ = 0.0;
    viewCubeAnimActive_ = true;
    mode_ = EditMode::View3D;
    ensureSpaceMouseStarted();
    // 16 ms kare: ~0.09 adim -> ~11 kare ~180 ms yumusak gecis.
    SetTimer(window_, 9, 16, nullptr);
    invalidateCanvas();
}

void Application::finishViewCubeAnimation() {
    KillTimer(window_, 9);
    viewCubeAnimActive_ = false;
    viewCubeAnimT_ = 1.0;
    if (viewCubeAnimTarget_) {
        const ViewCubeTarget target = *viewCubeAnimTarget_;
        viewCubeAnimTarget_.reset();
        if (target.kind == ViewCubeTargetKind::Home) {
            // ISO'nun roll'u turntable ailesinde YOK — standart gorunusten al.
            camera_.setView(StandardView::Isometric);
        } else if (target.kind == ViewCubeTargetKind::Face) {
            camera_.setView(target.face); // Ctrl+1..7 ile AYNI yol (tek kaynak)
        } else {
            // Kenar/kose: hedef rotasyonun ekran-saga/ekran-yukari satirlari.
            const auto rotation = viewCubeTargetRotation(target);
            camera_.setViewBasis({rotation[0], rotation[1], rotation[2]},
                                 {rotation[3], rotation[4], rotation[5]},
                                 camera_.center3D());
        }
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::zoomExtents2D() {
    cancelZoomWindow2D();
    if (viewDef_ && canvas_) { fitViewport(canvas_); return; } // gorunus: dilime sigdir
    RECT client{}; GetClientRect(canvas_, &client);
    const auto bounds = document_.bounds();
    if (!bounds) camera_.reset();
    else if (mode_ == EditMode::View3D)
        camera_.fit3D(bounds->minimum, bounds->maximum, std::max(1L, client.right),
                      std::max(1L, client.bottom), 50.0);
    else
        camera_.fit2D(bounds->minimum, bounds->maximum, std::max(1L, client.right),
                      std::max(1L, client.bottom), 50.0);
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::focusOnSelection() {
    // F: secime odaklan (3B navigasyon). Secili geometrinin kutusunu
    // cercevele, bakis yonu KORUNUR (fit3D yonu degistirmez), orbit pivotu
    // odak merkezine guncellenir. Secim yoksa tum gorunur model cercevelenir.
    // Bos model -> kamera sifirla.
    RECT client{}; GetClientRect(canvas_, &client);
    const int vw = std::max(1L, client.right), vh = std::max(1L, client.bottom);
    std::optional<Bounds3> target;
    const auto& mb = document_.modelBounds();
    if (!selectedModels_.empty()) {
        for (const std::size_t i : selectedModels_) {
            if (i >= mb.size()) continue;
            if (!target) {
                target = mb[i];
                continue;
            }
            target->minimum.x = std::min(target->minimum.x, mb[i].minimum.x);
            target->minimum.y = std::min(target->minimum.y, mb[i].minimum.y);
            target->minimum.z = std::min(target->minimum.z, mb[i].minimum.z);
            target->maximum.x = std::max(target->maximum.x, mb[i].maximum.x);
            target->maximum.y = std::max(target->maximum.y, mb[i].maximum.y);
            target->maximum.z = std::max(target->maximum.z, mb[i].maximum.z);
        }
    }
    if (!target) target = document_.bounds();
    if (!target) { camera_.reset(); invalidateCanvas(); return; }
    if (mode_ == EditMode::View3D) {
        camera_.fit3D(target->minimum, target->maximum, vw, vh, 50.0);
        camera_.setOrbitPivot(Vec3{(target->minimum.x + target->maximum.x) * 0.5,
                                   (target->minimum.y + target->maximum.y) * 0.5,
                                   (target->minimum.z + target->maximum.z) * 0.5});
    } else {
        camera_.fit2D(target->minimum, target->maximum, vw, vh, 50.0);
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

std::optional<Vec3> Application::resolveOrbitPivot(int x, int y) const {
    // Akilli orbit pivotu onceligi (MMB jesti basinda BIR KEZ cozulur):
    //   1) imlec altindaki modelin kutu merkezi (3B isabet)
    //   2) secili geometrinin kutu merkezi
    //   3) kayitli orbit pivotu (R-tusu / focus)
    //   4) tum modelin kutu merkezi
    // Hicbiri yoksa nullopt -> kamera mevcut center3D etrafinda doner.
    const auto& mb = document_.modelBounds();
    if (mode_ == EditMode::View3D) {
        const auto hit = modelIndexAt(x, y);
        if (hit && *hit < mb.size()) {
            const auto& b = mb[*hit];
            return Vec3{(b.minimum.x + b.maximum.x) * 0.5,
                        (b.minimum.y + b.maximum.y) * 0.5,
                        (b.minimum.z + b.maximum.z) * 0.5};
        }
    }
    if (!selectedModels_.empty()) {
        std::optional<Bounds3> u;
        for (const std::size_t i : selectedModels_) {
            if (i >= mb.size()) continue;
            if (!u) {
                u = mb[i];
                continue;
            }
            u->minimum.x = std::min(u->minimum.x, mb[i].minimum.x);
            u->minimum.y = std::min(u->minimum.y, mb[i].minimum.y);
            u->minimum.z = std::min(u->minimum.z, mb[i].minimum.z);
            u->maximum.x = std::max(u->maximum.x, mb[i].maximum.x);
            u->maximum.y = std::max(u->maximum.y, mb[i].maximum.y);
            u->maximum.z = std::max(u->maximum.z, mb[i].maximum.z);
        }
        if (u) return Vec3{(u->minimum.x + u->maximum.x) * 0.5,
                           (u->minimum.y + u->maximum.y) * 0.5,
                           (u->minimum.z + u->maximum.z) * 0.5};
    }
    if (camera_.hasOrbitPivot()) return *camera_.orbitPivot();
    if (const auto b = document_.bounds())
        return Vec3{(b->minimum.x + b->maximum.x) * 0.5,
                    (b->minimum.y + b->maximum.y) * 0.5,
                    (b->minimum.z + b->maximum.z) * 0.5};
    return std::nullopt;
}

void Application::startZoomWindow2D() {
    cancelPendingComponentCommand();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    drawingActive_ = false;
    zoomWindowActive_ = true;
    zoomWindowFirstCorner_.reset();
    hover_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelZoomWindow2D() {
    zoomWindowActive_ = false;
    zoomWindowFirstCorner_.reset();
    if (mode_ == EditMode::Draw2D) drawingActive_ = true;
}

void Application::completeZoomWindow2D(int x, int y) {
    if (!zoomWindowFirstCorner_) return;
    const POINT first = *zoomWindowFirstCorner_;
    RECT client{}; GetClientRect(canvas_, &client);
    if (std::abs(x - first.x) >= 4 && std::abs(y - first.y) >= 4) {
        if (mode_ == EditMode::View3D) {
            const double factor = std::min(static_cast<double>(std::max(1L, client.right)) /
                                               static_cast<double>(std::abs(x - first.x)),
                                           static_cast<double>(std::max(1L, client.bottom)) /
                                               static_cast<double>(std::abs(y - first.y)));
            camera_.zoom3DAt({0.5 * (first.x + x), 0.5 * (first.y + y)}, factor,
                             std::max(1L, client.right), std::max(1L, client.bottom));
        } else {
            const Vec3 a = screenTo2D(first.x, first.y);
            const Vec3 b = screenTo2D(x, y);
            camera_.fit2D({std::min(a.x, b.x), std::min(a.y, b.y), 0.0},
                          {std::max(a.x, b.x), std::max(a.y, b.y), 0.0},
                          std::max(1L, client.right), std::max(1L, client.bottom), 0.0);
        }
    }
    cancelZoomWindow2D();
    drawingActive_ = mode_ == EditMode::Draw2D;
    updateHover(x, y);
}

void Application::startWorkPlaneCommand() {
    cancelPendingComponentCommand();
    cancelZoomWindow2D();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    workPlanePicking_ = true;
    workPlanePoints_.clear();
    hover_.reset();
    // Qt menü/ribbon dogrudan cagirdiginda kendi kendini yenile (5 yontem kurali)
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startWorkPlaneOnePointCommand() {
    // TEKLA "work plane using one point": duzlem yonelimini (u/v/normal)
    // KORUR, yalniz origin tiklanan noktaya tasinir.
    startWorkPlaneCommand(); // ayni secim akisi: snap + track + onizleme
    pointPickPurpose_ = PointPickPurpose::WorkPlaneOnePoint;
    updateStatus();
}

void Application::startWorkPlaneTwoPointCommand() {
    // TEKLA "work plane using two points": ilk nokta origin, ikincisi X yonu;
    // Y yonu ONCEKI calisma duzleminin Y'si kalir (Ucs::fromOriginAndXKeepY).
    startWorkPlaneCommand();
    pointPickPurpose_ = PointPickPurpose::WorkPlaneTwoPoints;
    updateStatus();
}

void Application::startViewToSurfaceCommand() {
    // TEKLA "view to surface": imlecin altindaki parca yuzu vurgulanir (hover),
    // tiklama o yuzun duzlemine DIK yeni bir gorunus acar. Calisma duzlemi
    // aracindan fark: UCS DEGISMEZ, ViewDefinition uretilip MDI'ya eklenir.
    // Derinlik varsayilani 100/100 mm (viewFromFace -> kDefaultFaceViewDepth).
    cancelPendingComponentCommand();
    cancelZoomWindow2D();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    cancelDrawing();
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    workPlanePicking_ = true;
    workPlanePoints_.clear();
    workPlanePreview_.reset();
    pointPickPurpose_ = PointPickPurpose::ViewToSurface;
    // TANI (H-1): komutun baslatildigi kanit (kullanici makinasi raporu icin).
    trimExtendLog(L"VIEW-TO-SURFACE-START");
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    hover_.reset();
    // Araç başlar başlamaz imlecin altındaki yüzü vurgula (fare hareket etmeden de).
    refreshHoverCandidate(cursorScreen_.x, cursorScreen_.y);
    publishStatus(L"Yüzeye göre görünüş: bir parça yüzüne tıklayın (derinlik 100/100 mm)");
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startWorkPlaneFaceToolCommand() {
    // TEKLA "work plane tool" (set to any part plane): imlecin altindaki parca
    // yuzune tiklama -> o yuzun duzlemi calisma duzlemi olur. Hover'da aday
    // duzlem yesil hayalet olarak onizlenir + yuz vurgulanir.
    cancelPendingComponentCommand();
    cancelZoomWindow2D();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    workPlanePicking_ = true;
    workPlanePoints_.clear();
    workPlanePreview_.reset();
    pointPickPurpose_ = PointPickPurpose::WorkPlaneFace;
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    hover_.reset();
    // Yuz araci baslar baslamaz imlecin altindaki yuzu + aday duzlemi onizle
    // (snap hatti degil yuz raycast'i; fare ilk kez hareket etmeden de gorunur).
    refreshHoverCandidate(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::setWorkPlaneToViewCommand() {
    // TEKLA "parallel to view plane": calisma duzlemi mevcut kameranin gorus
    // duzlemine paralel yapilir; origin kameranin merkezine oturtulur.
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    profileGrip_.reset();
    hover_.reset();
    const Vec3 viewDir = camera_.gridViewDirection();
    const std::array<double, 9> R = camera_.rotationMatrix();
    const Vec3 viewUp{R[3], R[4], R[5]};
    workPlane_ = WorkPlane::fromCurrentView(camera_.center3D(), viewDir, viewUp);
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::setWorkPlaneParallelXYZ(int which, double depth) {
    // TEKLA "parallel to XYZ plane": global XY/XZ/YZ duzlemlerinden biri,
    // global orijinden 'depth' (ucuncu eksen) mesafesinde. Orjin GLOBAL orijin
    // uzerine kurulur (eski setGlobalWorkPlane mevcut orjini korurdu — bu
    // modun Tekla semantigi derinlikle yeni orjin kurar).
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    profileGrip_.reset();
    hover_.reset();
    switch (which) {
    case 1: workPlane_ = Ucs::planeXZ({0.0, depth, 0.0}).toWorkPlane(); break;
    case 2: workPlane_ = Ucs::planeYZ({depth, 0.0, 0.0}).toWorkPlane(); break;
    default: workPlane_ = Ucs::planeXY({0.0, 0.0, depth}).toWorkPlane(); break;
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startConstructionPlaneCommand() {
    // KONSTRUKSIYON DUZLEMI (P0, Tekla construction plane): ayni 3-nokta
    // secim akisini (snap + track + kesik onizleme + Esc/sag tik iptal)
    // paylasir; ucuncu noktada Document'e ConstructionPlane modeli eklenir.
    // Calisma duzlemi (workPlane_) DEGISMEZ — ikisi ayri kavram.
    startWorkPlaneCommand();
    pointPickPurpose_ = PointPickPurpose::ConstructionPlane;
    updateStatus();
}

void Application::startConstructionPlaneTwoPointCommand() {
    // KONSTRUKSIYON DUZLEMI (2 NOKTA): iki nokta secilir, ucuncu nokta
    // CALISMA DUZLEMININ Z EKSENI olur. Sonuc: iki noktadan gecen, is
    // duzlemine DIK (\"dusey\") bir konstrüksiyon duzlemi. Klasik kesit/kestirme
    // duzlemi — ustten (XY) bakista iki nokta tikla -> dik duzlem.
    startWorkPlaneCommand();
    pointPickPurpose_ = PointPickPurpose::ConstructionPlaneTwoPoints;
    updateStatus();
}

void Application::toggleConstructionVisibility() {
    // Tek kaynak: menu. Tum ConstructionKind nesnelerinin gorunurlugunu
    // tek bayrakla degistirir. Undo KAPSAMINDA DEGIL (setModelColor/setModelLayer
    // gibi mevcut ozellik degistiricilerle ayni davranis; F7 hayalet duzlemi
    // gibi bir gorunum toggledir, belge geometrisini degistirmez).
    constructionVisible_ = !constructionVisible_;
    document_.setConstructionVisible(constructionVisible_);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::applyCutFromSelection(CutKind kind) {
    // Noun-verb (P1): secili kume icinde profiller + BIR konstrüksiyon
    // duzlemi aranir. P12: TEK duzlem birden cok profili keser — tum secili
    // profiller hedef olur. Target = profileName dolu normal model; plane
    // cercevesi constructionPlaneFrame()'ten alinir.
    std::vector<std::size_t> targets;
    std::optional<std::size_t> planeIdx;
    for (const auto index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        const auto& model = document_.models()[index];
        if (model.constructionKind() == ConstructionKind::Plane && !planeIdx) planeIdx = index;
        else if (model.constructionKind() == ConstructionKind::None &&
                 !model.properties().profileName.empty())
            targets.push_back(index);
    }
    if (targets.empty() || !planeIdx) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Fitting/Plane Cut: en az bir profil hedefi VE bir konstrüksiyon düzlemi seçin");
        return;
    }
    applyCutFromTargets(kind, targets, *planeIdx);
}

void Application::applyCutFromPair(CutKind kind, std::size_t targetIdx, std::size_t planeIdx) {
    // Tek hedef + tek duzlem: coklu-hedef yolunun tek elemanli ozel hali.
    applyCutFromTargets(kind, {targetIdx}, planeIdx);
}

bool Application::applyPlaneCutForTest(std::size_t targetIndex, std::size_t planeIndex) {
    // GT-1 (P-2/3): kullanici "Duzlem Kesme" yolunun AYNI cekirdegi.
    if (targetIndex >= document_.models().size() || planeIndex >= document_.models().size())
        return false;
    applyCutFromTargets(CutKind::PlaneCut, {targetIndex}, planeIndex);
    // Kesme gercekten kuruldu mu? (gecersiz duzlem/parca sessiz kalmasin)
    for (const auto& m : document_.cutModifiers())
        if (m.kind == CutKind::PlaneCut && m.target == document_.modelId(targetIndex)) return true;
    return false;
}

void Application::applyCutFromTargets(CutKind kind, const std::vector<std::size_t>& targets,
                                      std::size_t planeIdx) {
    // P12: TEK duzlem birden cok profili keser. Her hedefe ayni kaynak duzlemle
    // AYRI CutModifier kurulur (Tekla semantigi: ayni hedefte ayni turden
    // mevcut modifier EZILIR — bir uca bir fitting). Hepsini TEK undo aninda
    // yapar. Hem noun-verb (applyCutFromSelection) hem verb-noun
    // (executePendingCutCommand) yolu buraya duser.
    if (targets.empty() || planeIdx >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Fitting/Plane Cut: gecersiz secim — yeniden secin");
        return;
    }
    for (const std::size_t targetIdx : targets) {
        if (targetIdx >= document_.models().size()) {
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Fitting/Plane Cut: gecersiz secim — yeniden secin");
            return;
        }
    }
    const auto frame = constructionPlaneFrame(document_.models()[planeIdx]);
    if (!frame) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Fitting/Plane Cut: konstrüksiyon düzlemi bozuk — yeniden oluşturun");
        return;
    }
    // P6: duzlemi KOPYALAMA — kaynak konstrüksiyon duzlemini referans al.
    // Kesme, duzlemin GUNCEL geometrisinden cozumlenir; duzlem tasininca izler,
    // silinince kaskad kaldirilir, ayri kopya kesme objesi cizilmez.
    const EntityId planeId = document_.modelId(planeIdx);
    pushUndoSnapshot();
    for (const std::size_t targetIdx : targets) {
        CutModifier modifier;
        modifier.kind = kind;
        modifier.target = document_.modelId(targetIdx);
        modifier.source = planeId;
        modifier.planeOrigin = frame->origin;
        modifier.planeNormal = frame->normal;
        modifier.keepPositive = true;  // Fitting: otomatik taraf (bu alan yok sayilir)
        modifier.enabled = true;
        modifier.name = kind == CutKind::Fitting ? "Fitting" : "Plane Cut";
        // Tekla semantigi: ayni hedefte ayni turden mevcut modifier EZILIR.
        std::optional<std::size_t> existing;
        for (std::size_t ci = 0; ci < document_.cutModifiers().size(); ++ci) {
            const auto& m = document_.cutModifiers()[ci];
            if (m.kind == kind && m.target == modifier.target) { existing = ci; break; }
        }
        if (existing) document_.setCutModifier(*existing, modifier);
        else document_.addCutModifier(modifier);
#ifdef MM_HAS_OCC
        recomputeCutTarget(modifier.target);
#endif
    }
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startFittingCommand() { enterPendingCutCommand(CutKind::Fitting); }

void Application::startPlaneCutCommand() { enterPendingCutCommand(CutKind::PlaneCut); }

void Application::enterPendingCutCommand(CutKind kind) {
    // Verb-noun: komut girilince aktif cizim/transform/secim kapatilir, kesme
    // komutu BEKLEMEDE kalir; profil ve duzlem sirasiyla secilir, sag tik
    // uygular, Esc iptal.
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    cancelPendingBoltCommand();
    cancelPendingEndPlateCommand();
    cancelPendingFinPlateCommand();
    cancelPendingComponentCommand();
    pendingCutKind_ = kind;
    pendingCutTargets_.clear();
    pendingCutPlane_.reset();
    const wchar_t* name = kind == CutKind::Fitting ? L"Fitting" : L"Plane Cut";
    publishStatus(std::wstring(name) + L": profili seçin (sol tık, birden çok), sonra düzlemi seçin");
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelPendingCutCommand() {
    // Beklemede kesme yoksa HICBIR SEY yapmaz (secime dokunmaz) — boylece
    // startTransformCommand/selectTool/deactivateAllCommands basinda noun-verb
    // secimini silmeden güvenle cagrilabilir.
    if (!pendingCutKind_) return;
    pendingCutKind_.reset();
    pendingCutTargets_.clear();
    pendingCutPlane_.reset();
    hoverModel_.reset();
    hoverCutModifier_.reset();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::executePendingCutCommand() {
    if (!pendingCutKind_) return;
    if (pendingCutTargets_.empty() || !pendingCutPlane_) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Önce en az bir profili ve düzlemi seçin (sağ tık uygular)");
        return;
    }
    const CutKind kind = *pendingCutKind_;
    const std::vector<std::size_t> targets = pendingCutTargets_;
    const std::size_t plane = *pendingCutPlane_;
    // Bekleme durumu once temizlenir; applyCutFromTargets secimi de temizler.
    pendingCutKind_.reset();
    pendingCutTargets_.clear();
    pendingCutPlane_.reset();
    hoverModel_.reset();
    hoverCutModifier_.reset();
    applyCutFromTargets(kind, targets, plane);
}

bool Application::pickPendingCutAt(int x, int y) {
    if (!pendingCutKind_) return false;
    const auto hit = modelIndexAt(x, y);
    if (!hit || *hit >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(pendingCutTargets_.empty() ? L"Bir profil hedefi seçin"
                                                 : L"Bir konstrüksiyon düzlemi seçin");
        return true;
    }
    const auto& model = document_.models()[*hit];
    if (model.constructionKind() == ConstructionKind::None &&
        !model.properties().profileName.empty()) {
        // P12: profil tiklamasi hedef listesine EKLE/CIKAR (toggle) — tek duzlem
        // birden cok profili kesebilir.
        const auto it = std::find(pendingCutTargets_.begin(), pendingCutTargets_.end(), *hit);
        if (it == pendingCutTargets_.end()) pendingCutTargets_.push_back(*hit);
        else pendingCutTargets_.erase(it);
    } else if (model.constructionKind() == ConstructionKind::Plane) {
        pendingCutPlane_ = *hit;
    } else {
        MessageBeep(MB_ICONWARNING);
        publishStatus(pendingCutTargets_.empty() ? L"Bir profil hedefi seçin"
                                                 : L"Bir konstrüksiyon düzlemi seçin");
        updateControls(); updateStatus(); invalidateCanvas();
        return true;
    }
    // Secim, secilen profil(ler) + duzlem grubunu gosterecek sekilde kurulur.
    selectedModels_.clear();
    for (const std::size_t t : pendingCutTargets_) selectedModels_.push_back(t);
    if (pendingCutPlane_) selectedModels_.push_back(*pendingCutPlane_);
    if (!pendingCutTargets_.empty() && pendingCutPlane_)
        publishStatus(L"Hazır — sağ tık ile uygula (" +
                      std::to_wstring(pendingCutTargets_.size()) + L" profil, Esc iptal)");
    else if (!pendingCutTargets_.empty())
        publishStatus(std::to_wstring(pendingCutTargets_.size()) +
                      L" profil seçildi — düzlemi seçin");
    else if (pendingCutPlane_)
        publishStatus(L"Düzlem seçildi — profili seçin");
    else
        publishStatus(L"Profili seçin (sol tık, birden çok)");
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

std::optional<std::size_t> Application::modelIndexAt(int x, int y) const {
    // COMPONENT SIMGESI: buyuk tiklama isareti normal model hit'ten once denenir
    // (levha ince oldugu icin dogrudan isabet zordur).
    if (const auto glyph = componentGlyphModelAt(x, y)) return glyph;
    // Imlecin altindaki modeli isabet-testi (2B/3B ortak esik; secim yoluyla
    // ayni). Profil/düzlem seciminde kullanilir.
    if (mode_ == EditMode::Draw2D)
        return hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
    RECT client{};
    GetClientRect(canvas_, &client);
    return hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                          std::max(1L, client.right), std::max(1L, client.bottom), 10.0);
}

std::optional<std::size_t> Application::componentGlyphModelAt(int x, int y) const {
    // ALL COMPONENT SEMBOLLERI (End Plate + universal parametrik Fin Plate vb.)
    // icin ortak liste: renderer ile AYNI kaynak (collectComponentGlyphs).
    // Ekran-olcekli yaricap kullanilir — simge gercek levhadan buyuktur.
    // Cap, cizim standardiyla AYNI kaynaktan turer (renderer.hpp).
    // Birden fazla sembol yaricap icine duserse EN YAKIN olan secilir.
    if (!document_.displayFilter().isVisible(DisplayCategory::ComponentSymbols)) return std::nullopt;
    const double kGlyphRadiusPx = static_cast<double>(kComponentGlyphHitRadiusPx);
    RECT client{};
    GetClientRect(canvas_, &client);
    const int vw = std::max(1L, client.right);
    const int vh = std::max(1L, client.bottom);
    std::optional<std::size_t> best;
    double bestDist2 = kGlyphRadiusPx * kGlyphRadiusPx;
    for (const ComponentGlyph& glyph : collectComponentGlyphs(document_)) {
        const Vec2 s = (mode_ == EditMode::Draw2D)
                           ? camera_.project2D(glyph.anchor, vw, vh)
                           : camera_.project(glyph.anchor, vw, vh);
        const double dx = s.x - static_cast<double>(x);
        const double dy = s.y - static_cast<double>(y);
        const double dist2 = dx * dx + dy * dy;
        if (dist2 > bestDist2) continue;
        const auto index = document_.indexOfEntity(glyph.entityId);
        if (!index) continue;
        bestDist2 = dist2;
        best = index;
    }
    return best;
}

void Application::applyBoundaryCutFromSelection(CutKind kind) {
    // Noun-verb (P2): secili kume icinde BIR profil hedefi + BIR sinir objesi
    // aranir. LineCut: 2 koseli cizgi modeli (polygon = {bas,son}, planeNormal =
    // aktif is duzlemi normali). PolygonCut: face3D modeli (polygon = koseler).
    std::optional<std::size_t> targetIdx;
    std::optional<std::size_t> boundaryIdx;
    // Iki ayri gecis (sira BAGIMSIZ): once profil hedefi, sonra sinir objesi.
    for (const auto index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        const auto& model = document_.models()[index];
        if (!targetIdx && model.constructionKind() == ConstructionKind::None &&
            !model.properties().profileName.empty())
            targetIdx = index;
    }
    for (const auto index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        if (targetIdx && index == *targetIdx) continue;
        const auto& model = document_.models()[index];
        if (kind == CutKind::PolygonCut) {
            if (model.isFace3D() && model.vertices().size() >= 3) { boundaryIdx = index; break; }
        } else {
            if (model.vertices().size() == 2 && !model.isFace3D()) { boundaryIdx = index; break; }
        }
    }
    if (!targetIdx || !boundaryIdx) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(kind == CutKind::PolygonCut
                          ? L"Polygon Cut: bir profil hedefi VE bir 3DFACE (4 köşe) seçin"
                          : L"Line Cut: bir profil hedefi VE bir çizgi (2 nokta) seçin");
        return;
    }
    const auto& boundary = document_.models()[*boundaryIdx];
    CutModifier modifier;
    modifier.kind = kind;
    modifier.target = document_.modelId(*targetIdx);
    // P6: sinir objesini (cizgi/3DFACE) referans al — tasininca izler, silinince
    // kaskad kaldirilir.
    modifier.source = document_.modelId(*boundaryIdx);
    modifier.enabled = true;
    if (kind == CutKind::PolygonCut) {
        modifier.polygon = boundary.vertices();
        if (modifier.polygon.size() < 3) { MessageBeep(MB_ICONWARNING); return; }
        modifier.name = "Polygon Cut";
    } else {
        const auto& v = boundary.vertices();
        if (v.size() < 2) { MessageBeep(MB_ICONWARNING); return; }
        modifier.polygon = {v[0], v[1]};
        modifier.planeOrigin = v[0];
        modifier.planeNormal = workPlane_.normal;  // cizginin cizildigi duzlem
        modifier.keepPositive = true;              // taraf secimi sonraki faz
        modifier.name = "Line Cut";
    }
    // Tekla semantigi: Line/Polygon cut COKLUDUR (bir parcada birden fazla
    // kesme olabilir) -> her zaman YENI modifier eklenir; Fitting/PlaneCut'in
    // "bir uce bir kesme" ezme kuralindan FARKLI. Kesme objesi ayri silinebilir
    // bir kayittir (kesme objesi silme = modifier kaydini sil).
    pushUndoSnapshot();
    document_.addCutModifier(modifier);
#ifdef MM_HAS_OCC
    recomputeCutTarget(modifier.target);
#endif
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startLineCutCommand() { applyBoundaryCutFromSelection(CutKind::LineCut); }

void Application::startPolygonCutCommand() { applyBoundaryCutFromSelection(CutKind::PolygonCut); }

void Application::applyPartCutFromSelection() {
    // Noun-verb (P3): secili kume icinde TAM 2 model — hedef (ilk secilen) +
    // kesici parca (ikinci secilen). Tekla: once hedef, sonra kesici secilir.
    // Ikisi de normal (konstrüksiyon olmayan) model olmali.
    if (selectedModels_.size() != 2) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Part Cut: hedef parcayi VE kesici parcayi secin (tam 2 secim)");
        return;
    }
    const std::size_t targetIdx = selectedModels_[0];
    const std::size_t toolIdx = selectedModels_[1];
    if (targetIdx >= document_.models().size() || toolIdx >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    const auto& targetModel = document_.models()[targetIdx];
    const auto& toolModel = document_.models()[toolIdx];
    if (targetModel.constructionKind() != ConstructionKind::None ||
        toolModel.constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Part Cut: hedef ve kesici parca normal model olmali (konstrüksiyon degil)");
        return;
    }
    CutModifier modifier;
    modifier.kind = CutKind::BooleanCut;
    modifier.target = document_.modelId(targetIdx);
    modifier.tool = document_.modelId(toolIdx);
    modifier.enabled = true;
    modifier.name = "Part Cut";
    // Part Cut da COKLUDUR (bir parcada birden fazla kesici olabilir) -> ekle.
    pushUndoSnapshot();
    document_.addCutModifier(modifier);
#ifdef MM_HAS_OCC
    recomputeCutTarget(modifier.target);
#endif
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startPartCutCommand() { applyPartCutFromSelection(); }

void Application::applyBoltFromParts(const std::vector<std::size_t>& parts,
                                     std::optional<Vec3> axisOpt) {
    // Ortak yol (Phase B1): verilen TAM 2 model = baglanacak iki celik parca.
    if (parts.size() != 2) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Bolt: baglanacak IKI parcayi secin (tam 2 secim)");
        return;
    }
    const std::size_t aIdx = parts[0];
    const std::size_t bIdx = parts[1];
    if (aIdx >= document_.models().size() || bIdx >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    if (document_.models()[aIdx].constructionKind() != ConstructionKind::None ||
        document_.models()[bIdx].constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Bolt: baglanacak parcalar normal model olmali (konstrüksiyon degil)");
        return;
    }
    // Bulon origin = iki parcanin birlesik sinir kutusunun ortasi.
    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    for (const std::size_t idx : {aIdx, bIdx}) {
        if (idx >= document_.modelBounds().size()) { MessageBeep(MB_ICONWARNING); return; }
        const auto& b = document_.modelBounds()[idx];
        lo.x = std::min(lo.x, b.minimum.x); lo.y = std::min(lo.y, b.minimum.y);
        lo.z = std::min(lo.z, b.minimum.z);
        hi.x = std::max(hi.x, b.maximum.x); hi.y = std::max(hi.y, b.maximum.y);
        hi.z = std::max(hi.z, b.maximum.z);
    }
    const Vec3 origin = (lo + hi) * 0.5;
    // Eksen: secili yuz normali verildiyse o (hassas); yoksa birlestik
    // kutunun EN INCE boyutu (iki levha icin = levha kalinligi yonu = bulon
    // ekseni — yuz secimi basarisiz olsa bile dogru yonde deler). Ince yon
    // bulunamazsa is duzlemi normali, o da dejenereyse dunya Z.
    Vec3 axis;
    if (axisOpt) {
        axis = *axisOpt;
    } else {
        const double dx = hi.x - lo.x, dy = hi.y - lo.y, dz = hi.z - lo.z;
        if (dx <= dy && dx <= dz) axis = {1.0, 0.0, 0.0};
        else if (dy <= dx && dy <= dz) axis = {0.0, 1.0, 0.0};
        else axis = {0.0, 0.0, 1.0};
        // Yon: bulon basi is duzlemi normaliyle ayni tarafa baksin.
        const double dot = workPlane_.normal.x * axis.x + workPlane_.normal.y * axis.y +
                           workPlane_.normal.z * axis.z;
        if (dot < 0.0) axis = {-axis.x, -axis.y, -axis.z};
    }
    const double axLen = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
    if (axLen < 1e-12) axis = {0.0, 0.0, 1.0};

    BoltGroup bolt;
    bolt.parts = {document_.modelId(aIdx), document_.modelId(bIdx)};
    bolt.origin = origin;
    bolt.axis = axis;
    bolt.params.nominalDiameter = 20.0;
    bolt.params.holeDiameter = 22.0;
    bolt.params.grade = "8.8";

    pushUndoSnapshot();
#ifdef MM_HAS_OCC
    const double grip = document_.boltGripLength(bolt);
    const TopoDS_Shape assembly = mm::buildBoltGroupAssemblyShape(bolt, grip);
    WireframeModel displayModel =
        assembly.IsNull() ? WireframeModel::cube(20.0)
                          : mm::shapeToWireframeWithFaces(assembly, 0.15);
#else
    WireframeModel displayModel = WireframeModel::cube(20.0);  // OCC'siz fallback
#endif
    // Civata (bolon) montaji kahverengi: RGB(139, 89, 42) = 0x8B592A.
    {
        auto boltProps = displayModel.properties();
        boltProps.trueColor = 0x8B592A;
        boltProps.effectiveColor = 0x8B592A;
        displayModel.setProperties(std::move(boltProps));
    }
    const std::size_t bi = document_.addBoltGroup(bolt, std::move(displayModel));
    const BoltGroup& created = document_.boltGroups()[bi];
#ifdef MM_HAS_OCC
    if (!assembly.IsNull()) {
        if (const auto di = document_.indexOfEntity(created.displayEntityId))
            putOccSolid(*di, assembly);
        for (const EntityId part : created.parts) recomputeCutTarget(part);
    }
#endif
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::applyBoltFromSelection() { applyBoltFromParts(selectedModels_); }

void Application::startBoltCommand() {
    // Verb-noun (Phase B1): komut girilince iki parca SONRADAN secilir.
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    cancelPendingCutCommand();
    cancelPendingEndPlateCommand();
    cancelPendingFinPlateCommand();
    cancelPendingComponentCommand();
    pendingBolt_ = true;
    pendingBoltParts_.clear();
    pendingBoltAxis_.reset();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    publishStatus(L"Bolt: baglanacak IKI parcayi secin (sol tık, toggle), sağ tık uygular");
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelPendingBoltCommand() {
    if (!pendingBolt_) return;
    pendingBolt_ = false;
    pendingBoltParts_.clear();
    pendingBoltAxis_.reset();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::executePendingBoltCommand() {
    if (!pendingBolt_) return;
    if (pendingBoltParts_.size() != 2) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Bolt: baglanacak TAM IKI parca secin (su an " +
                      std::to_wstring(pendingBoltParts_.size()) + L" secili)");
        return;
    }
    if (!pendingBoltAxis_) {
        // Yuz secimi OPSIYONEL: yuz bulunamadiysa bile bulon, parcalarin
        // en ince boyutu (levha kalinligi yonu) ekseninde olusturulur.
        publishStatus(L"Yuz secilmedi — eksen parcalarin en ince boyutundan turetilir");
    }
    const std::vector<std::size_t> parts = pendingBoltParts_;
    const std::optional<Vec3> axis = pendingBoltAxis_;
    pendingBolt_ = false;
    pendingBoltParts_.clear();
    pendingBoltAxis_.reset();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    applyBoltFromParts(parts, axis);
}

std::optional<Application::PendingFaceHit> Application::pendingBoltFaceHit(int x, int y) const {
    if (pendingBoltParts_.empty()) return std::nullopt;
    RECT client{};
    GetClientRect(canvas_, &client);
    if (client.right <= 0 || client.bottom <= 0 || camera_.zoom() <= 0.0) return std::nullopt;
    const double scale = camera_.pixelsPerUnit() * camera_.zoom();
    const double camX = (x - client.right * 0.5) / scale;
    const double camY = (client.bottom * 0.5 - y) / scale;
    const std::array<double, 9> R = camera_.rotationMatrix();
    const Vec3 c = camera_.center3D();
    // ORTOGRAFIK projeksiyonda derinlik kirpma YOKTUR: parcalar merkez duzleminin
    // "arkasinda" (kameraZ > 0) bile ekranda gorunur. Eski isin kokeni kameraZ=-1
    // (merkezin 1 birim onu) + t>=0 yalniz merkezin ONUNU supuruyordu → parcalar
    // izleyici tarafinda kalinca isin hepsini iskaliyordu (tam isabet: parcalar
    // kameraZ=+4471'de, koken kameraZ=-1'de). Cozum: kokeni izleyici tarafina
    // (kameraZ=+D, D=secili parcalarin merkeze en uzak kose mesafesi) koy, ekran
    // icine at → isin TUM gorunur geometriyi supurur, "en yakin" = izleyiciye
    // en yakin yuz.
    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    for (const std::size_t p : pendingBoltParts_) {
        if (p >= document_.modelBounds().size()) continue;
        const auto& b = document_.modelBounds()[p];
        lo.x = std::min(lo.x, b.minimum.x); lo.y = std::min(lo.y, b.minimum.y);
        lo.z = std::min(lo.z, b.minimum.z);
        hi.x = std::max(hi.x, b.maximum.x); hi.y = std::max(hi.y, b.maximum.y);
        hi.z = std::max(hi.z, b.maximum.z);
    }
    double D = 1.0;
    for (int k = 0; k < 8; ++k) {
        const double px = (k & 1) ? hi.x : lo.x;
        const double py = (k & 2) ? hi.y : lo.y;
        const double pz = (k & 4) ? hi.z : lo.z;
        const double dx = px - c.x, dy = py - c.y, dz = pz - c.z;
        D = std::max(D, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    const double big = D + 1.0;
    const Vec3 origin{c.x + R[0] * camX + R[3] * camY + R[6] * big,
                      c.y + R[1] * camX + R[4] * camY + R[7] * big,
                      c.z + R[2] * camX + R[5] * camY + R[8] * big};
    const Vec3 direction{-R[6], -R[7], -R[8]};
    std::optional<PendingFaceHit> best;
    for (const std::size_t p : pendingBoltParts_) {
        if (p >= document_.models().size()) continue;
        // 1) Goruntu mesh'i (faceIndex ile vurgu da calisir).
        const auto h = raycastMesh(document_.models()[p], origin, direction);
        if (h) {
            if (!best || h->distance < best->hit.distance)
                best = PendingFaceHit{p, *h};
            continue;
        }
#ifdef MM_HAS_OCC
        // 2) GERCEK B-Rep yuzey isabeti (fallback): mesh yuzleri bos/bayat olsa
        // bile OCCT'nin asil B-Rep'i her zaman mevcuttur. Bu, kullanicinin
        // onerdigi "OCCT face selection" yaklasimidir — ucgen yaklasimi degil,
        // tam yuzey kesisimi. faceIndex yok (mesh yok) → yuz vurgusu cizilmez
        // ama eksen normali dogru alinir.
        if (const TopoDS_Shape* solid = findOccSolid(p)) {
            Vec3 hitPoint, hitNormal;
            double dist = 0.0;
            if (raycastBrepFace(*solid, origin, direction, hitPoint, hitNormal, dist)) {
                const MeshRayHit brepHit{hitPoint, hitNormal, dist, std::size_t(-1)};
                if (!best || dist < best->hit.distance)
                    best = PendingFaceHit{p, brepHit};
            }
        }
#endif
    }
    return best;
}

std::optional<Application::PendingFaceHit> Application::pickSceneFaceAt(int x, int y) const {
    RECT client{};
    GetClientRect(canvas_, &client);
    if (client.right <= 0 || client.bottom <= 0 || camera_.zoom() <= 0.0) return std::nullopt;
    const double scale = camera_.pixelsPerUnit() * camera_.zoom();
    const double camX = (x - client.right * 0.5) / scale;
    const double camY = (client.bottom * 0.5 - y) / scale;
    const std::array<double, 9> R = camera_.rotationMatrix();
    const Vec3 c = camera_.center3D();
    // Orto projeksiyonda isin kokenini izleyici tarafina koy (bkz.
    // pendingBoltFaceHit yorumu); D = sahnenin merkeze en uzak kose mesafesi.
    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    for (const auto& b : document_.modelBounds()) {
        lo.x = std::min(lo.x, b.minimum.x); lo.y = std::min(lo.y, b.minimum.y);
        lo.z = std::min(lo.z, b.minimum.z);
        hi.x = std::max(hi.x, b.maximum.x); hi.y = std::max(hi.y, b.maximum.y);
        hi.z = std::max(hi.z, b.maximum.z);
    }
    double D = 1.0;
    for (int k = 0; k < 8; ++k) {
        const double px = (k & 1) ? hi.x : lo.x;
        const double py = (k & 2) ? hi.y : lo.y;
        const double pz = (k & 4) ? hi.z : lo.z;
        const double dx = px - c.x, dy = py - c.y, dz = pz - c.z;
        D = std::max(D, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    const double big = D + 1.0;
    const Vec3 origin{c.x + R[0] * camX + R[3] * camY + R[6] * big,
                      c.y + R[1] * camX + R[4] * camY + R[7] * big,
                      c.z + R[2] * camX + R[5] * camY + R[8] * big};
    const Vec3 direction{-R[6], -R[7], -R[8]};
    // HIZLI AABB ELENIMI: isin delmedigi sinir kutusunu atla. Yuz aleti her fare
    // hareketinde TUM modelleri tarayinca yavasti (kullanici: "cok yavas");
    // kutu testi model basina O(1) olup buyuk modellerde yuzlerce kat hizlandirir.
    // Yon birimdir (rotasyon matrisi sutunu). Kucuk guvenlik payi: bayat/sikisik
    // kutu kenardaki yuzeyi atlamasin diye kutuyu %0.01 genisletir.
    const auto rayHitsBox = [](const Vec3& o, const Vec3& d, Vec3 mn, Vec3 mx) {
        const double diag = std::sqrt((mx.x - mn.x) * (mx.x - mn.x) +
                                      (mx.y - mn.y) * (mx.y - mn.y) +
                                      (mx.z - mn.z) * (mx.z - mn.z));
        const double eps = 1e-4 * std::max(diag, 1.0);
        mn.x -= eps; mn.y -= eps; mn.z -= eps;
        mx.x += eps; mx.y += eps; mx.z += eps;
        double t0 = 0.0, t1 = 1e100;
        if (std::abs(d.x) < 1e-12) {
            if (o.x < mn.x || o.x > mx.x) return false;
        } else {
            double a = (mn.x - o.x) / d.x, b = (mx.x - o.x) / d.x;
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 > t1) return false;
        }
        if (std::abs(d.y) < 1e-12) {
            if (o.y < mn.y || o.y > mx.y) return false;
        } else {
            double a = (mn.y - o.y) / d.y, b = (mx.y - o.y) / d.y;
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 > t1) return false;
        }
        if (std::abs(d.z) < 1e-12) {
            if (o.z < mn.z || o.z > mx.z) return false;
        } else {
            double a = (mn.z - o.z) / d.z, b = (mx.z - o.z) / d.z;
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 > t1) return false;
        }
        return t1 >= 0.0;
    };
    std::optional<PendingFaceHit> best;
    for (std::size_t p = 0; p < document_.models().size(); ++p) {
        // Kutu testi: isin kutuyu delmiyorsa kati da delmez -> mesh + B-Rep
        // isabetini birden atla (OCC fallback'i de cagirmadan).
        if (p < document_.modelBounds().size()) {
            const auto& b = document_.modelBounds()[p];
            if (!rayHitsBox(origin, direction, b.minimum, b.maximum)) continue;
        }
        // 1) Goruntu mesh'i (faceIndex ile vurgu da calisir).
        if (const auto h = raycastMesh(document_.models()[p], origin, direction)) {
            if (!best || h->distance < best->hit.distance) best = PendingFaceHit{p, *h};
            continue;
        }
#ifdef MM_HAS_OCC
        // 2) GERCEK B-Rep yuzey isabeti (mesh yok/bos olsa bile).
        if (const TopoDS_Shape* solid = findOccSolid(p)) {
            Vec3 hitPoint, hitNormal;
            double dist = 0.0;
            if (raycastBrepFace(*solid, origin, direction, hitPoint, hitNormal, dist)) {
                const MeshRayHit brepHit{hitPoint, hitNormal, dist, std::size_t(-1)};
                if (!best || dist < best->hit.distance) best = PendingFaceHit{p, brepHit};
            }
        }
#endif
    }
    return best;
}

bool Application::pickPendingBoltAt(int x, int y) {
    if (!pendingBolt_) return false;
    // 2 parca zaten seciliyse: bu tik bir YUZ secimidir (bulon ekseni = yuz
    // normali). Isin imlec altindaki en yakin yuzun normalini yakalar.
    if (pendingBoltParts_.size() >= 2) {
        const auto faceHit = pendingBoltFaceHit(x, y);
        if (!faceHit) {
            // Tanı: (a) yüz verisi (faces) sayısını gösteren, gözden kaçmayan
            // MessageBox; (b) otomatik fallback eksen (en ince bbox boyutu) ile
            // kullanıcı bloklanmaz — sağ tık yine de bulon oluşturur.
            std::size_t totalFaces = 0;
            for (const std::size_t p : pendingBoltParts_)
                if (p < document_.models().size())
                    totalFaces += document_.models()[p].faces().size();
            Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
            for (const std::size_t p : pendingBoltParts_) {
                if (p >= document_.modelBounds().size()) continue;
                const auto& b = document_.modelBounds()[p];
                lo.x = std::min(lo.x, b.minimum.x); lo.y = std::min(lo.y, b.minimum.y);
                lo.z = std::min(lo.z, b.minimum.z);
                hi.x = std::max(hi.x, b.maximum.x); hi.y = std::max(hi.y, b.maximum.y);
                hi.z = std::max(hi.z, b.maximum.z);
            }
            const double dx = hi.x - lo.x, dy = hi.y - lo.y, dz = hi.z - lo.z;
            Vec3 axis;
            if (dx <= dy && dx <= dz) axis = {1.0, 0.0, 0.0};
            else if (dy <= dx && dy <= dz) axis = {0.0, 1.0, 0.0};
            else axis = {0.0, 0.0, 1.0};
            const double dot = workPlane_.normal.x * axis.x + workPlane_.normal.y * axis.y +
                               workPlane_.normal.z * axis.z;
            if (dot < 0.0) axis = {-axis.x, -axis.y, -axis.z};
            pendingBoltAxis_ = axis;

            // KAPSAMLI TANI: isin ve kamera durumunu, isinin parcalarin kutusunu
            // kesip kesmedigini ve B-Rep kati mevcudiyetini goster. Boylece
            // "isin yanlis" mi "raycast yanlis" mi tek ekranda ayrilir.
            RECT client{};
            GetClientRect(canvas_, &client);
            const double scale = camera_.pixelsPerUnit() * camera_.zoom();
            const double camX = (x - client.right * 0.5) / scale;
            const double camY = (client.bottom * 0.5 - y) / scale;
            const std::array<double, 9> R = camera_.rotationMatrix();
            const Vec3 c = camera_.center3D();
            // TANI isini da DUZELTILMIS kokenle kur (parcalar kameraZ>0'da olsa
            // bile isabet eder): izleyici tarafina +big.
            double tD = 1.0;
            for (int tk = 0; tk < 8; ++tk) {
                const double px = (tk & 1) ? hi.x : lo.x;
                const double py = (tk & 2) ? hi.y : lo.y;
                const double pz = (tk & 4) ? hi.z : lo.z;
                const double tdx = px - c.x, tdy = py - c.y, tdz = pz - c.z;
                tD = std::max(tD, std::sqrt(tdx * tdx + tdy * tdy + tdz * tdz));
            }
            const double tBig = tD + 1.0;
            const Vec3 origin{c.x + R[0] * camX + R[3] * camY + R[6] * tBig,
                              c.y + R[1] * camX + R[4] * camY + R[7] * tBig,
                              c.z + R[2] * camX + R[5] * camY + R[8] * tBig};
            const Vec3 dir{-R[6], -R[7], -R[8]};
            bool boxHit = true;
            double tmin = 0.0, tmax = 1e18;
            {
                const double oa[3]{origin.x, origin.y, origin.z};
                const double da[3]{dir.x, dir.y, dir.z};
                const double la[3]{lo.x, lo.y, lo.z};
                const double ha[3]{hi.x, hi.y, hi.z};
                for (int i = 0; i < 3; ++i) {
                    if (std::abs(da[i]) < 1e-12) {
                        if (oa[i] < la[i] || oa[i] > ha[i]) { boxHit = false; break; }
                    } else {
                        double t1 = (la[i] - oa[i]) / da[i];
                        double t2 = (ha[i] - oa[i]) / da[i];
                        if (t1 > t2) std::swap(t1, t2);
                        tmin = std::max(tmin, t1);
                        tmax = std::min(tmax, t2);
                        if (tmin > tmax) { boxHit = false; break; }
                    }
                }
            }
            int brepFound = 0;
#ifdef MM_HAS_OCC
            for (const std::size_t p : pendingBoltParts_)
                if (findOccSolid(p)) ++brepFound;
#endif
            wchar_t msg[1024]{};
            std::swprintf(msg, std::size(msg),
                L"Yuz algilanamadi.\n\n"
                L"faces: %llu  |  isin bbox kesiyor: %ls  |  B-Rep kati: %d/2\n\n"
                L"Kamera: merkez=(%.1f, %.1f, %.1f)  zoom=%.4f\n"
                L"Tiklama: (%d,%d)  tuval=(%ld,%ld)  scale=%.4f\n\n"
                L"isin kok=(%.1f, %.1f, %.1f)\n"
                L"isin yon=(%.4f, %.4f, %.4f)\n\n"
                L"BBox: (%0.1f..%.1f, %.1f..%.1f, %.1f..%.1f)\n\n"
                L"Eksen en ince boyuttan turetildi — sag tik uygular.\n"
                L"NOT: hash GUNCEL degilse (bayat exe) sorun surer.",
                static_cast<unsigned long long>(totalFaces),
                boxHit ? L"EVET" : L"HAYIR", brepFound,
                c.x, c.y, c.z, camera_.zoom(),
                x, y, client.right, client.bottom, scale,
                origin.x, origin.y, origin.z,
                dir.x, dir.y, dir.z,
                lo.x, hi.x, lo.y, hi.y, lo.z, hi.z);
            MessageBoxW(canvas_, msg, L"Bolt — yuz secimi (TANI)", MB_OK | MB_ICONINFORMATION);
            publishStatus(L"Yuz bulunamadi — eksen en ince boyuttan turetildi (sag tik uygula)");
            return true;
        }
        pendingBoltAxis_ = faceHit->hit.normal;
        hoverFaceModel_.reset();
        hoverFaceIndices_.clear();
        publishStatus(L"Yuz secildi — sağ tık ile uygula (eksen = yuz normali, Esc iptal)");
        updateControls();
        updateStatus();
        invalidateCanvas();
        return true;
    }
    const auto hit = modelIndexAt(x, y);
    if (!hit || *hit >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Bolt: baglanacak bir parcaya tiklayin (normal model)");
        return true;
    }
    const auto& model = document_.models()[*hit];
    if (model.constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Bolt: baglanacak parcalar normal model olmali (konstrüksiyon degil)");
        return true;
    }
    const auto it = std::find(pendingBoltParts_.begin(), pendingBoltParts_.end(), *hit);
    if (it == pendingBoltParts_.end()) {
        if (pendingBoltParts_.size() >= 2) {
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Bolt: zaten 2 parca secili (Esc iptal, sağ tık uygula)");
            return true;
        }
        pendingBoltParts_.push_back(*hit);
    } else {
        pendingBoltParts_.erase(it);
    }
    selectedModels_.clear();
    for (const std::size_t p : pendingBoltParts_) selectedModels_.push_back(p);
    if (pendingBoltParts_.size() == 2)
        publishStatus(L"2 parca secildi — simdi bir YUZ secin (bulon ekseni = yuz normali)");
    else
        publishStatus(std::to_wstring(pendingBoltParts_.size()) +
                      L" parca secildi — ikinci parcayi secin (sağ tık uygular, Esc iptal)");
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

// --- ALIN LEVHASI BAGLANTISI (Phase C1 GUI) ---------------------------------

void Application::startEndPlateCommand() {
    // Verb-noun: once MAIN (kolon), sonra SECONDARY (kiris) SONRADAN secilir.
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    cancelPendingCutCommand();
    cancelPendingBoltCommand();
    cancelPendingFinPlateCommand();
    cancelPendingComponentCommand();
    pendingEndPlate_ = true;
    pendingEndPlateParts_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    publishStatus(L"End Plate: once KOLONU (main), sonra KIRISI (secondary) secin — sag tik uygular");
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelPendingEndPlateCommand() {
    if (!pendingEndPlate_) return;
    pendingEndPlate_ = false;
    pendingEndPlateParts_.clear();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::executePendingEndPlateCommand() {
    if (!pendingEndPlate_) return;
    if (pendingEndPlateParts_.size() != 2) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"End Plate: KOLON ve KIRISI secin (su an " +
                      std::to_wstring(pendingEndPlateParts_.size()) + L" secili)");
        return;
    }
    const std::vector<std::size_t> parts = pendingEndPlateParts_;
    pendingEndPlate_ = false;
    pendingEndPlateParts_.clear();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    applyEndPlateFromParts(parts);
}

bool Application::pickPendingEndPlateAt(int x, int y) {
    if (!pendingEndPlate_) return false;
    const auto hit = modelIndexAt(x, y);
    if (!hit || *hit >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"End Plate: bir parcaya tiklayin (normal model)");
        return true;
    }
    const auto& model = document_.models()[*hit];
    if (model.constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"End Plate: parcalar normal model olmali (konstruksiyon degil)");
        return true;
    }
    const auto it = std::find(pendingEndPlateParts_.begin(), pendingEndPlateParts_.end(), *hit);
    if (it == pendingEndPlateParts_.end()) {
        if (pendingEndPlateParts_.size() >= 2) {
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"End Plate: zaten 2 parca secili (Esc iptal, sag tik uygula)");
            return true;
        }
        pendingEndPlateParts_.push_back(*hit);
    } else {
        pendingEndPlateParts_.erase(it);
    }
    selectedModels_.clear();
    for (const std::size_t p : pendingEndPlateParts_) selectedModels_.push_back(p);
    if (pendingEndPlateParts_.size() == 1)
        publishStatus(L"Kolon secildi — simdi KIRISI (secondary) secin");
    else if (pendingEndPlateParts_.size() == 2)
        publishStatus(L"Kolon + kiris secildi — sag tik uygular (Esc iptal)");
    else
        publishStatus(L"End Plate: kolon secin");
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

// --- UNIVERSAL COMPONENT (Phase P1): Fin Plate production ----------------------

void Application::startFinPlateCommand() {
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    cancelPendingCutCommand();
    cancelPendingBoltCommand();
    cancelPendingEndPlateCommand();
    cancelPendingComponentCommand();
    pendingFinPlate_ = true;
    pendingFinPlateParts_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    publishStatus(L"Fin Plate: once KOLONU (main), sonra KIRISI (secondary) secin — sag tik uygular");
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelPendingFinPlateCommand() {
    if (!pendingFinPlate_) return;
    pendingFinPlate_ = false;
    pendingFinPlateParts_.clear();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::executePendingFinPlateCommand() {
    if (!pendingFinPlate_) return;
    if (pendingFinPlateParts_.size() != 2) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Fin Plate: KOLON ve KIRISI secin (su an " +
                      std::to_wstring(pendingFinPlateParts_.size()) + L" secili)");
        return;
    }
    const std::vector<std::size_t> parts = pendingFinPlateParts_;
    pendingFinPlate_ = false;
    pendingFinPlateParts_.clear();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    applyFinPlateFromParts(parts);
}

bool Application::pickPendingFinPlateAt(int x, int y) {
    if (!pendingFinPlate_) return false;
    const auto hit = modelIndexAt(x, y);
    if (!hit || *hit >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Fin Plate: bir parcaya tiklayin (normal model)");
        return true;
    }
    const auto& model = document_.models()[*hit];
    if (model.constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Fin Plate: parcalar normal model olmali (konstruksiyon degil)");
        return true;
    }
    const auto it = std::find(pendingFinPlateParts_.begin(), pendingFinPlateParts_.end(), *hit);
    if (it == pendingFinPlateParts_.end()) {
        if (pendingFinPlateParts_.size() >= 2) {
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Fin Plate: zaten 2 parca secili (Esc iptal, sag tik uygula)");
            return true;
        }
        pendingFinPlateParts_.push_back(*hit);
    } else {
        pendingFinPlateParts_.erase(it);
    }
    selectedModels_.clear();
    for (const std::size_t p : pendingFinPlateParts_) selectedModels_.push_back(p);
    if (pendingFinPlateParts_.size() == 1)
        publishStatus(L"Kolon secildi — simdi KIRISI (secondary) secin");
    else if (pendingFinPlateParts_.size() == 2)
        publishStatus(L"Kolon + kiris secildi — sag tik uygular (Esc iptal)");
    else
        publishStatus(L"Fin Plate: kolon secin");
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

void Application::applyEndPlateFromParts(const std::vector<std::size_t>& parts) {
    // Ortak yol (Phase C1 GUI): [0]=main (kolon), [1]=secondary (kiris).
    if (parts.size() != 2) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"End Plate: kolon ve kiris secin (tam 2 secim)");
        return;
    }
    const std::size_t mainIdx = parts[0];
    const std::size_t secIdx = parts[1];
    if (mainIdx >= document_.models().size() || secIdx >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    if (document_.models()[mainIdx].constructionKind() != ConstructionKind::None ||
        document_.models()[secIdx].constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"End Plate: parcalar normal model olmali (konstruksiyon degil)");
        return;
    }
    // Faz D1: parametreler uygulama-anı diyalogdan (pendingEndPlateParams_) gelir;
    // diyalog yoksa EndPlateParams varsayılanları kullanılır.
    EndPlateParams params = pendingEndPlateParams_;  // M20/22, 12 mm levha, 2x2 bulon (varsayilan)
    EndPlatePlacement placement;
    std::wstring err;
    EndPlateTrimInfo trim;
    if (!resolveEndPlatePlacement(mainIdx, secIdx, params, placement, err, &trim)) {
        MessageBoxW(canvas_, err.empty() ? L"End Plate yerlesimi cozulemedi." : err.c_str(),
                    L"End Plate — temas cozulemedi", MB_OK | MB_ICONWARNING);
        return;
    }

    // TEKLA "fit part end": kiriş kolonu GECTIYSE, kiriş ucunu LEVHANIN ARKA
    // YUZUNE fitting'le kes (levha kolon ile kiriş arasindadir: kolon yuzu →
    // [gap] → levha kalinligi t → kiriş; kiriş levhaya kaynakli oturur). Eksen
    // ucunu bu kesim noktasina guncelle, sonra levhayi yeni uca oturt. Mutasyon
    // levhayla AYNI undo kaydinda (asagidaki tek pushUndoSnapshot) — tek Ctrl+Z
    // hem kesmeyi hem levhayi alir.
    pushUndoSnapshot();
#ifdef MM_HAS_OCC
    if (trim.needed) {
        ensureProfileCatalog();
        const auto& sp = document_.models()[secIdx].properties();
        // Kirişin oturacagi nokta: levhanin kiris tarafindaki arka yuzu.
        // entryNormal kolondan kirise dogru bakar; levha kolon yuzunden
        // (gap + t) kadar kirise dogru uzanir.
        const Vec3 beamEnd = trim.entryPoint
                           + trim.entryNormal * (params.gap + params.plateThickness);
        if (const SteelProfile* prof = findProfile(profileCatalog_, sp.profileName)) {
            // (1) Ekseni levha arka yuzune kisalt + katı yeniden uret (kullanıcı
            // şartı: "kiris eksen ucunu kesim noktasina guncelle"). Sabit ucu
            // trim.fixedEnd (DISARI) olarak koru; swap sonrasi beamFrom,
            // sp.axisFrom DEGIL — kiriş içeriden dışarıya çizildiyse sp.axisFrom
            // içeride kalır ve yanlış ucu sabitlerdi.
            const TopoDS_Shape shortSolid = extrudeProfileSolid(
                *prof, trim.fixedEnd,
                beamEnd, sp.profileRotation,
                Vec3{sp.sectionNormalX, sp.sectionNormalY, sp.sectionNormalZ},
                sp.sectionAnchor);
            if (!shortSolid.IsNull()) {
                auto shortModel = shapeToWireframeWithFaces(shortSolid, 0.15);
                auto shortProps = sp;
                shortProps.axisFromX = trim.fixedEnd.x;
                shortProps.axisFromY = trim.fixedEnd.y;
                shortProps.axisFromZ = trim.fixedEnd.z;
                shortProps.axisToX = beamEnd.x;
                shortProps.axisToY = beamEnd.y;
                shortProps.axisToZ = beamEnd.z;
                shortModel.setProperties(std::move(shortProps));
                document_.replaceModel(secIdx, {std::move(shortModel)});
                putOccSolid(secIdx, shortSolid);
            }
        }
        // (2) Fitting: ucu levha arka yuzune KOPLANAR oturt — egik kolon/diyagonal
        // kiriş icin eksene dik kapağı levha duzlemiyle ayni hizaya keser.
        CutModifier fit;
        fit.kind = CutKind::Fitting;
        fit.target = document_.modelId(secIdx);
        fit.planeOrigin = beamEnd;
        fit.planeNormal = trim.entryNormal;
        fit.keepPositive = true;
        fit.enabled = true;
        fit.hidden = true;   // component ic motor elemani — cizilmez/secilmez
        fit.name = "Fitting";
        document_.addCutModifier(fit);
        // (3) Zinciri yeniden uygula (fitting egik takozu keser, mesh yenilenir).
        recomputeCutTarget(document_.modelId(secIdx));
    }
#endif

    EndPlateConnection conn;
    conn.mainPart = document_.modelId(mainIdx);
    conn.secondaryPart = document_.modelId(secIdx);
    conn.params = params;
    conn.bolts = placement.bolts;
    conn.enabled = true;

    WireframeModel plateModel;
    WireframeModel boltDisplay;
#ifdef MM_HAS_OCC
    const TopoDS_Shape plateSolid = buildEndPlateFromPlacement(placement);
    plateModel = plateSolid.IsNull()
                     ? WireframeModel::rectangle({-100.0, -100.0, 0.0}, {100.0, 100.0, 0.0})
                     : shapeToWireframeWithFaces(plateSolid, 0.15);
    // Bulon kavrama uzunlugu: levha + gap + kolon flansi (resolveEndPlatePlacement
    // icinde hesaplanir; 0 ise eski tahmini davranisa dus).
    const double grip = placement.boltGripLength > 0.0
                            ? placement.boltGripLength
                            : placement.plateThickness + 15.0;
    // YALNIZ bulon montaji (bas/somun/saft) — levha AYRI model olarak zaten
    // ekleniyor; levhayi ikinci kez cizmek icin buildEndPlateAssemblyShape
    // KULLANMA (cift levha = daginik goruntu).
    const TopoDS_Shape boltSolid = buildBoltGroupAssemblyShape(placement.bolts, grip);
    boltDisplay = boltSolid.IsNull() ? WireframeModel::cube(10.0)
                                     : shapeToWireframeWithFaces(boltSolid, 0.15);
    {
        auto bp = boltDisplay.properties();
        bp.trueColor = 0x8B592A;
        bp.effectiveColor = 0x8B592A;
        boltDisplay.setProperties(std::move(bp));
    }
#else
    plateModel = WireframeModel::rectangle({-100.0, -100.0, 0.0}, {100.0, 100.0, 0.0});
    boltDisplay = WireframeModel::cube(10.0);
#endif
    const std::size_t ci = document_.addEndPlateConnection(std::move(conn),
                                                            std::move(plateModel),
                                                            std::move(boltDisplay));
    const EndPlateConnection& created = document_.endPlateConnections()[ci];
#ifdef MM_HAS_OCC
    if (!plateSolid.IsNull()) {
        if (const auto pi = document_.indexOfEntity(created.plateEntityId))
            putOccSolid(*pi, plateSolid);
    }
    if (!boltSolid.IsNull()) {
        if (const auto di = document_.indexOfEntity(created.bolts.displayEntityId))
            putOccSolid(*di, boltSolid);
    }
    // Delikler (CutKind::Hole) kolon + levhayi deler -> yeniden hesapla.
    if (created.mainPart != kInvalidEntityId) recomputeCutTarget(created.mainPart);
    if (created.plateEntityId != kInvalidEntityId) recomputeCutTarget(created.plateEntityId);
#endif
    // Kalici onay: updateStatus bu mesaji ezer (pendingEndPlate_ kapandi),
    // solidStatusMessage_ ise durum cubugunda kalir.
    solidStatusMessage_ = L"End Plate bağlantısı oluşturuldu (levha + bulonlar)";
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

// --- UNIVERSAL COMPONENT (Phase P1): Fin Plate production body ---------------

// Bir model indeksinden generator icin MemberGeometry kurar (axis + kesit bbox).
// Profil katalogundan secWidth/secHeight; yoksa varsayilan 200x300 mm.
// DOGRUSAL KOPYA/TASIMA (X/Y/Z mesafeli) icin sayisal oteleme cozumleyici.
// Kabul: "dx,dy,dz" | "dx,dy" | "d". Ayirici: virgul, noktali virgul veya bosluk.
// Tek sayi = baz noktasindan imleç yonunde mesafe; yon yoksa +X.
// Gecersiz/bos girdi -> nullopt (cagiran uyari verir, komut devam eder).
static mm::MemberGeometry memberGeometryFor(const mm::Document& doc,
                                            const std::vector<mm::SteelProfile>& catalog,
                                            std::size_t index) {
    // TEK KAYNAK (component_input_builder.hpp): GUI ve "modelden kurulan" altin
    // testleri AYNI yolu kullanir. Burada yalniz Document id'si atanir; kesit
    // katalogu/ankraj/kanonik cerceve mantigi tasinabilir cekirdekte.
    mm::MemberGeometry g = mm::memberGeometryFromEntityProperties(
        doc.models()[index].properties(), catalog);
    g.id = doc.modelId(index);
    return g;
}

std::optional<ComponentInput> Application::componentPreviewInput(EntityId compId) {
    const auto i=document_.indexOfComponentInstance(compId);
    if(!i)return std::nullopt;
    ensureProfileCatalog();
    const ComponentInstanceRecord& rec=document_.componentInstances()[*i];
    const auto mainIndex=document_.indexOfEntity(rec.mainPart);
    if(!mainIndex)return std::nullopt;
    // ST-4 GUI (1): onizleme girdisi ComponentInstanceRecord'un mainPart /
    // secondaryParts'indan MemberGeometry olarak kurulur. KATALOGDA OLMAYAN
    // profiller onizlemeyi BOS BIRAKIR (uydurma 200x300 kesit gostermemek
    // icin — f3bc942). NOT: "modelde kayitli kesit olcusu" yolu henuz yok;
    // EntityProperties secWidth/secHeight tasimiyor (d83fb3a bu yarim kalmis
    // erisimi eklemisti, derlemeyi kiriyordu).
    const auto hasSection=[&](std::size_t idx) {
        return findProfile(profileCatalog_, document_.models()[idx].properties().profileName) != nullptr;
    };
    if(!hasSection(*mainIndex))return std::nullopt;
    ComponentInput in;
    in.main=memberGeometryFor(document_,profileCatalog_,*mainIndex);
    for(EntityId sid:rec.secondaryParts) {
        const auto memberIndex=document_.indexOfEntity(sid);
        if(!memberIndex || !hasSection(*memberIndex))continue;
        // E / secenek C: baglanti ucu GEOMETRIDEN (Studio OCCT ile ayni kural).
        // Belirsizse (iki uc esit uzaklik) onizlemede ATLA (yikici degil).
        std::wstring e2;
        auto g=mm::memberGeometryFromEntityPropertiesAsSecondary(
            document_.models()[*memberIndex].properties(),profileCatalog_,in.main,&e2);
        if(!g)continue;
        g->id=document_.modelId(*memberIndex);
        in.secondary.push_back(*g);
    }
    // Ikincil uye ZORUNLU DEGIL: taban levhasi gibi tek parcali tipler de
    // onizleme cizebilsin (eksik ikincil -> generatorun kendi hatasi gosterilir).
    in.params=rec.params;
    return in;
}

namespace {
// MM-REGRESYON (End Plate paketi sessiz basarisizligi): bilesen komut yolundaki
// (katalog -> sec -> sag tik) HER basarisiz dal kullaniciya GORUNUR olmali ve
// model-maker-startup.log'a satir yazmali. Eskiden plan.ok=false gibi bir hata
// durum cubuguna dusuyor ama beep/log yoktu — kullanici "paket hicbir sey
// yapmiyor" diyordu. Bu yardimcilar her dali tek cagriyla gurultulu yapar.
void componentCommandWarn(Application& app, const std::wstring& msg) {
    app.appendStartupLog(L"[component] " + msg);
    MessageBeep(MB_ICONWARNING);
    app.publishStatus(msg);
}
void componentCommandInfo(Application& app, const std::wstring& msg) {
    app.appendStartupLog(L"[component] " + msg);
    app.publishStatus(msg);
}
} // namespace

std::optional<mm::ComponentInput> Application::componentInputForParts(
    const std::vector<std::size_t>& parts) {
#ifndef MM_HAS_OCC
    (void)parts;
    return std::nullopt;
#else
    ensureProfileCatalog();
    if (parts.empty()) return std::nullopt;
    mm::ComponentInput input;
    input.main = memberGeometryFor(document_, profileCatalog_, parts[0]);
    input.secondary.reserve(parts.size() - 1);
    for (std::size_t i = 1; i < parts.size(); ++i) {
        // E / secenek C: baglanti ucu GEOMETRIDEN (Studio OCCT ile ayni kural).
        // Belirsizse (iki uc esit uzaklik) ACIK ret — tahmin yok.
        std::wstring e2;
        auto g = mm::memberGeometryFromEntityPropertiesAsSecondary(
            document_.models()[parts[i]].properties(), profileCatalog_, input.main, &e2);
        if (!g) {
            componentCommandWarn(*this, L"baglanti ucu belirsiz: " + e2);
            return std::nullopt;
        }
        g->id = document_.modelId(parts[i]);
        input.secondary.push_back(*g);
    }
    // Dejenere eksen / eksik kesit -> nullopt (cagiran uyariyi verir).
    if (!mm::memberGeometryUsable(input.main)) return std::nullopt;
    for (const auto& s : input.secondary)
        if (!mm::memberGeometryUsable(s)) return std::nullopt;
    return input;
#endif
}

bool Application::applyComponentFromParts(const std::wstring& typeId,
                                          const std::vector<std::size_t>& parts,
                                          const std::vector<CompParam>& params,
                                          bool shareOpenRecord) {
    // GENERIC uretim (C7): herhangi bir registry tipi icin ortak yol. Fin Plate
    // ile AYNI zincir: registry.generate -> componentPlan -> materializer.
    const mm::ComponentType* type = mm::ComponentRegistry::instance().findType(typeId);
    const std::wstring display = type ? type->displayName : typeId;
    const int pickCount = (type && type->catalog.pickCount > 0) ? type->catalog.pickCount : 2;

    if (parts.size() != static_cast<std::size_t>(pickCount)) {
        componentCommandWarn(*this, display + L": tam " + std::to_wstring(pickCount) +
                             L" parca secin (su an " + std::to_wstring(parts.size()) + L" secili)");
        return false;
    }
    std::size_t mainIdx = parts[0];
    for (const std::size_t p : parts) {
        if (p >= document_.models().size()) {
            componentCommandWarn(*this, display + L": parca indeksi gecersiz (" +
                                 std::to_wstring(p) + L" >= " +
                                 std::to_wstring(document_.models().size()) + L")");
            return false;
        }
        if (document_.models()[p].constructionKind() != ConstructionKind::None) {
            componentCommandWarn(*this, display + L": parcalar normal model olmali (konstruksiyon degil)");
            return false;
        }
    }

#ifdef MM_HAS_OCC
    ensureProfileCatalog();

    // 1. Generator girdisi: main (parts[0]) + secondary (parts[1..]). pickCount
    // metadata'si ile tutarli: 1 main + (pickCount-1) secondary.
    mm::ComponentInput input;
    input.main = memberGeometryFor(document_, profileCatalog_, mainIdx);
    std::vector<std::size_t> secIdx(parts.begin() + 1, parts.end());
    input.secondary.reserve(secIdx.size());
    for (std::size_t i : secIdx)
        input.secondary.push_back(memberGeometryFor(document_, profileCatalog_, i));

    // H-2: ROL COZUMU (fail-closed). Kiriş-kolon bağlantılarında main=KOLON,
    // secondary=KIRIS geometriden (dikeylik) çözülür; ters seçim düzeltilir,
    // belirsizse açık red. Karar, cap-gap kaydırmasından VE kayıttan ÖNCE
    // verilir ki kolon doğru kaydırılsın ve mainPart/secondaryParts geometriyle
    // tutarlı olsun.
    const mm::ComponentRoleResolution roles = mm::componentRolesFromGeometry(input);
    if (roles.checked && roles.determinable && roles.swap) {
        std::swap(input.main, input.secondary[0]);
        std::swap(mainIdx, secIdx[0]);
        appendStartupLog(L"[H-2] roller geometriden düzeltildi: kolon=main, "
                         L"kiriş=secondary (seçim sırası tersti)");
    } else if (roles.checked && !roles.determinable) {
        componentCommandWarn(*this, display + L" uygulanmadi: " + roles.reason);
        return false;
    }

    // H-10: CAP LEVHASI BOSLUGU (topPlateGap) KOLON BOYUNU DEGISTIRIR.
    // Kullanici istegi (2026-11-09): "kolon cap yeri degisince kolon ustune gore
    // uzayip kisalmali". Motor levha konumunu degistirmez; kolonun ust ucu gap
    // kadar kaydirilir, cap levhasi YENI tepeye oturur (levha havada kalmaz).
    // Parametre semaya SIMDIDEN hizalanir, sonra kolon kaydirilir ve tum
    // geometri yeni tepeye gore uretilir. Undo kaydi BURADA acilir; commit ayni
    // kayda yazar (openOwnRecord=false) -> tek geri-alma adimi.
    const std::vector<mm::CompParam> effParams =
        (typeId == L"tekla_haunch_40" && type)
            ? mm::alignParamsToSpecs(type->params, params) : params;
    bool ownsRecord = false;
    bool columnShifted = false;
    {
        const double capGap = mm::paramAsDouble(effParams, L"topPlateGap", 0.0);
        if (std::abs(capGap) > 1e-9) {
            // Kopya/dizi/ayna komutu ZATEN acik kayit actiysa IKINCI snapshot
            // acmayiz (tek Undo); kaydi geri alma sorumlulugu cagirandadir.
            if (!shareOpenRecord) {
                pushUndoSnapshot();
                ownsRecord = true;
            }
            columnShifted = shiftColumnTopNoUndo(document_.modelId(mainIdx), capGap);
            if (!columnShifted) {
                // Dikey olmayan ana parca / uretilemeyen kati: bosluk uygulanamaz,
                // baglanti yine kurulur (levha kolon tepesine oturur). Sessiz
                // gecis yok — durum cubuguna yazilir.
                if (ownsRecord) document_.rollbackOpenRecord();
                ownsRecord = false;
                publishStatus(display + L": cap levhasi boslugu uygulanamadi "
                              L"(ana parca dikey profilli degil); levha kolon "
                              L"tepesine oturdu");
            } else {
                // Kolon kaydırıldı: input.main geometrisi bayat — yeniden kur
                // (H-2 düzeltmesiyle main=kolon; kaydırma sonrası geometri).
                input.main = memberGeometryFor(document_, profileCatalog_, mainIdx);
            }
        }
    }

    // Kayıt için ikincil id'leri (kiriş; kaydırmadan etkilenmez).
    std::vector<EntityId> secondaryIds;
    secondaryIds.reserve(input.secondary.size());
    for (const auto& s : input.secondary) secondaryIds.push_back(s.id);
    // GIRDI DOGRULAMA (fail-loud): dejenere eksen / eksik kesit girdi kurulumu
    // sirasinda yakalanir — hangi parca, neden yazilir (sessiz gecis yok).
    if (!mm::memberGeometryUsable(input.main)) {
        if (ownsRecord) document_.rollbackOpenRecord();
        componentCommandWarn(*this, display + L": ana parcanin ekseni/kestiti gecersiz (sifir uzunluk veya eksik kesit)");
        return false;
    }
    for (const auto& s : input.secondary) {
        if (!mm::memberGeometryUsable(s)) {
            if (ownsRecord) document_.rollbackOpenRecord();
            componentCommandWarn(*this, display + L": ikincil parcanin ekseni/kestiti gecersiz (sifir uzunluk veya eksik kesit)");
            return false;
        }
    }
    // TEMAS DENETIMI (H-9, fail-closed): uyeler 3B'de birbirine degmiyorsa
    // baglanti KURULMAZ. Aksi halde alin levhasi kolondan uzakta "havada"
    // uretilir, dugmeye basan kullanici basarili sanir (CUMALI KOC.mmw:
    // mertek Y=0, kolon Y=-250 -> levha 155 mm havada). Kontrol YALNIZ yeni
    // kurulumda; dosyadan gelen kayitlarin regeneration'i etkilenmez.
    const mm::ComponentContact contact = mm::componentContactCheck(input);
    if (contact.checked && !contact.inContact) {
        if (ownsRecord) document_.rollbackOpenRecord();
        componentCommandWarn(*this, display + L" uygulanmadi: " + contact.message);
        return false;
    }
    // New Haunch40 instances must persist complete editable defaults at the
    // first commit, not only once the Properties panel is opened.
    // (H-10: parametreler yukarida hizalandi; kolon boyu bu degerlere gore
    // ayarlandi — AYNI vektor kullanilir ki kayit ile geometri ayrisimasin.)
    input.params = effParams;

    // 2. Registry -> generator -> GenerationPlan.
    const mm::GenerationPlan gp = mm::ComponentRegistry::instance().generate(typeId, input);
    if (!gp.ok) {
        // Durum cubugu + log (fail-loud) HER redde yazilir (sessiz yok).
        componentCommandWarn(*this, display + L" uretilemedi: " +
                             (gp.error.empty() ? L"gecersiz girdi" : gp.error));
        // MM-7 item 2: red bir CHECK ihlaliyse (parametreyle duzeltilebilir)
        // diyalog acilir; kullanici degeri duzeltince onizleme yesil + OK acilir.
        // Geometrik redler (egik kiris, parca hatasi) diyalogla duzeltilemez —
        // yalniz uyari kalir.
        bool hasFailingCheck = false;
        for (const auto& c : gp.checks)
            if (!c.pass) { hasFailingCheck = true; break; }
        // H-10: kolon kaydirildiysa red ONCESI duruma don (aksi halde kullanici
        // "uygulanmadi" mesajini gorurken kolon sessizce uzamis olurdu).
        if (ownsRecord) document_.rollbackOpenRecord();
        if (hasFailingCheck && componentRejectDialogRequest_) {
            componentRejectDialogRequest_(typeId, parts, params);
        }
        return false;
    }

    // 3. GenerationPlan -> roleKey koruyan ComponentPlan.
    const mm::ComponentPlan plan = mm::componentPlanFromGenerationPlan(gp);
    if (!plan.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        componentCommandWarn(*this, display + L" plani olusturulamadi: " + plan.error);
        return false;
    }

    // 4. Ortak materializer: prepare (pure) + commit (tek undo kaydi).
    mm::ComponentMaterializer mat(document_);
    const mm::ComponentMaterializer::Prepared prep =
        mat.prepare(plan, input.main.id, secondaryIds);
    if (!prep.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        componentCommandWarn(*this, display + L" hazirlanamadi: " + prep.error);
        return false;
    }
    mm::ComponentInstanceRecord rec;
    rec.typeId = typeId;
    rec.schemaVersion = type ? type->schemaVersion : 1;
    // P-1/6: kayit, UYGULANDIGI paket iceriginin ozetini tasir (.mmw'ye yazilir;
    // acilista paket degistiyse yeniden uretim tetikler). Yerlesik tip -> bos.
    rec.packageChecksum = type ? type->packageChecksum : std::string();
    rec.mainPart = input.main.id;
    rec.secondaryParts = secondaryIds;
    rec.params = input.params;
    // H-10: kolon kaydirildiysa undo kaydi ZATEN acik — commit ayni kayda yazar.
    const mm::ComponentMaterializer::CommitResult res =
        mat.commit(prep, rec, /*openOwnRecord=*/!ownsRecord && !shareOpenRecord);
    if (!res.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        componentCommandWarn(*this, display + L" uygulanamadi: " + res.error);
        return false;
    }
    if (columnShifted) {
        appendStartupLog(L"[H-10] cap levhasi boslugu: kolon ust ucu " +
                         std::to_wstring(static_cast<int>(std::lround(
                             mm::paramAsDouble(input.params, L"topPlateGap", 0.0)))) +
                         L" mm kaydirildi");
    }
    // KAYNAK TESHIS: bilesenin urettigi weld kayitlarini ozetle. Kaynak kati
    // uretilemediyse NEDENINI durum cubuguna yaz — kullanici "weld atmiyor"
    // derken teshis edilebilir bilgi olsun (sessiz basarisizlik yok).
    int weldOk = 0, weldBad = 0;
    std::wstring weldReason;
    for (const auto& kv : res.roleToEntity) {
        if (kv.first.rfind("weld_", 0) != 0) continue;
        const auto wi = document_.indexOfWeld(kv.second);
        if (!wi) continue;
        const Weld& w = document_.welds()[*wi];
        if (w.geometrySupported) ++weldOk;
        else {
            ++weldBad;
            if (weldReason.empty())
                weldReason = std::wstring(w.unsupportedReason.begin(),
                                          w.unsupportedReason.end());
        }
    }
    if (weldOk > 0) {
        solidStatusMessage_ = display + L" olusturuldu — kaynak: " +
                              std::to_wstring(weldOk) + L" kati uretildi";
    } else if (weldBad > 0) {
        solidStatusMessage_ = display + L" olusturuldu — KAYNAK KATISI YOK: " +
                              (weldReason.empty() ? L"bilinmeyen neden" : weldReason);
    } else {
        solidStatusMessage_ = display + L" olusturuldu — kaynak specleri yok"
                              L" (createWelds kapali?)";
    }
    // BASARI LOGU: komut yolu calisti ve instance commit edildi (startup log'da
    // gorunur; kaynak ozetiyle birlikte).
    componentCommandInfo(*this, display + L" olusturuldu — " +
                         std::to_wstring(res.roleToEntity.size()) + L" varlik");
#else
    (void)mainIdx;
    (void)params;
    componentCommandWarn(*this, display + L": OCC devre disi — gercek geometri uretilemedi");
#endif
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

void Application::applyFinPlateFromParts(const std::vector<std::size_t>& parts) {
    // Fin Plate uretim davranisi DEGISMEZ: generic katalog yoluna delege eder
    // (ayni generator, ayni materializer, ayni parametre kaynagi).
    applyComponentFromParts(L"fin_plate", parts, pendingFinPlateParams_);
}

// --- GENERIC COMPONENT CATALOG COMMAND (C7) -----------------------------------

void Application::startComponentCommand(const std::wstring& typeId) {
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    cancelPendingCutCommand();
    cancelPendingBoltCommand();
    cancelPendingEndPlateCommand();
    cancelPendingFinPlateCommand();
    pendingComponentType_ = typeId;
    pendingComponentParts_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();

    const mm::ComponentType* type = mm::ComponentRegistry::instance().findType(typeId);
    const std::wstring display = type ? type->displayName : typeId;
    if (!type) {
        componentCommandWarn(*this, display + L": bilinmeyen component tipi, katalogdan cikti ama registry'de yok");
        cancelPendingComponentCommand();
        return;
    }
    // P-1/4: secim istemleri manifestten (primaryMemberType/secondaryMemberType).
    // pickCount=1 (orn. taban levhasi) TEK uye ister: ikinci uyeyi bekleyip
    // kullaniciyi kilitlemek yok.
    const int pendingPick = type->catalog.pickCount > 0 ? type->catalog.pickCount : 2;
    std::wstring hint = L"once MAIN, sonra SECONDARY secin — sag tik uygular";
    if (pendingPick == 1) {
        hint = (type->catalog.primaryMemberType.empty() ? std::wstring(L"uyeyi")
                                                       : type->catalog.primaryMemberType) +
               L" secin — sag tik uygular";
    } else if (!type->catalog.primaryMemberType.empty() &&
               !type->catalog.secondaryMemberType.empty()) {
        hint = L"once " + type->catalog.primaryMemberType + L" (main), sonra " +
               type->catalog.secondaryMemberType + L" (secondary) secin — sag tik uygular";
    }
    componentCommandInfo(*this, display + L": komut basladi (pickCount=" +
                         std::to_wstring(type->catalog.pickCount > 0 ? type->catalog.pickCount : 2) +
                         L") — " + hint);
    publishStatus(display + L": " + hint);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelPendingComponentCommand() {
    if (!componentCommandActive()) return;
    pendingComponentType_.clear();
    pendingComponentParts_.clear();
    pendingComponentParams_.clear();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::executePendingComponentCommand() {
    if (!componentCommandActive()) return;
    const mm::ComponentType* type = mm::ComponentRegistry::instance().findType(pendingComponentType_);
    const std::wstring display = type ? type->displayName : pendingComponentType_;
    const int pickCount = (type && type->catalog.pickCount > 0) ? type->catalog.pickCount : 2;
    if (pendingComponentParts_.size() != static_cast<std::size_t>(pickCount)) {
        componentCommandWarn(*this, display + L": tam " + std::to_wstring(pickCount) +
                             L" parca secin (su an " + std::to_wstring(pendingComponentParts_.size()) + L" secili)");
        return;
    }
    const std::vector<std::size_t> parts = pendingComponentParts_;
    const std::wstring typeId = pendingComponentType_;
    const std::vector<CompParam> params = pendingComponentParams_;
    pendingComponentType_.clear();
    pendingComponentParts_.clear();
    pendingComponentParams_.clear();
    hoverModel_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    applyComponentFromParts(typeId, parts, params);
}

bool Application::pickPendingComponentAt(int x, int y) {
    if (!componentCommandActive()) return false;
    const mm::ComponentType* type = mm::ComponentRegistry::instance().findType(pendingComponentType_);
    const std::wstring display = type ? type->displayName : pendingComponentType_;
    const int pickCount = (type && type->catalog.pickCount > 0) ? type->catalog.pickCount : 2;

    const auto hit = modelIndexAt(x, y);
    if (!hit || *hit >= document_.models().size()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(display + L": bir parcaya tiklayin (normal model)");
        return true;
    }
    const auto& model = document_.models()[*hit];
    if (model.constructionKind() != ConstructionKind::None) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(display + L": parcalar normal model olmali (konstruksiyon degil)");
        return true;
    }
    const auto it = std::find(pendingComponentParts_.begin(), pendingComponentParts_.end(), *hit);
    if (it == pendingComponentParts_.end()) {
        if (pendingComponentParts_.size() >= static_cast<std::size_t>(pickCount)) {
            MessageBeep(MB_ICONWARNING);
            publishStatus(display + L": zaten " + std::to_wstring(pickCount) +
                          L" parca secili (Esc iptal, sag tik uygula)");
            return true;
        }
        pendingComponentParts_.push_back(*hit);
    } else {
        pendingComponentParts_.erase(it);
    }
    selectedModels_.clear();
    for (const std::size_t p : pendingComponentParts_) selectedModels_.push_back(p);
    if (pendingComponentParts_.size() == 1)
        publishStatus(display + L": 1 parca secildi — digerini secin");
    else if (pendingComponentParts_.size() == static_cast<std::size_t>(pickCount))
        publishStatus(display + L": parcalar secildi — sag tik uygular (Esc iptal)");
    else
        publishStatus(display + L": parca secin");
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

// TESHIS YARDIMCILARI (End Plate yerlestirme hata ayiklama). MM_ENDPLATE_DIAG
// set'liyken resolveEndPlatePlacement tum ara degerleri tek blok olarak
// model-maker-endplate-diag.log'a yazar; kullanici bu dosyayi paylasir.
namespace {
const char* epAnchorName(SectionAnchor a) noexcept {
    switch (a) {
    case SectionAnchor::Top: return "Top";
    case SectionAnchor::Center: return "Center";
    case SectionAnchor::Bottom: return "Bottom";
    }
    return "?";
}
const char* epRoleName(SemanticFaceRole r) noexcept {
    switch (r) {
    case SemanticFaceRole::FlangeOuterPositive: return "FlangeOuterPositive";
    case SemanticFaceRole::FlangeOuterNegative: return "FlangeOuterNegative";
    case SemanticFaceRole::WebPositive: return "WebPositive";
    case SemanticFaceRole::WebNegative: return "WebNegative";
    case SemanticFaceRole::FlangeEdgePositive: return "FlangeEdgePositive";
    case SemanticFaceRole::FlangeEdgeNegative: return "FlangeEdgeNegative";
    case SemanticFaceRole::MemberStart: return "MemberStart";
    case SemanticFaceRole::MemberEnd: return "MemberEnd";
    default: return "None";
    }
}
const char* epStatusName(ResolutionStatus s) noexcept {
    switch (s) {
    case ResolutionStatus::Resolved: return "Resolved";
    case ResolutionStatus::NoContact: return "NoContact";
    case ResolutionStatus::ParallelAxis: return "ParallelAxis";
    case ResolutionStatus::OutsideFace: return "OutsideFace";
    case ResolutionStatus::AmbiguousFace: return "AmbiguousFace";
    case ResolutionStatus::Unresolved: return "Unresolved";
    }
    return "?";
}
std::string epVec(const Vec3& v) {
    std::ostringstream os;
    os << "(" << v.x << ", " << v.y << ", " << v.z << ")";
    return os.str();
}
} // namespace

bool Application::resolveEndPlatePlacement(std::size_t mainIdx, std::size_t secIdx,
                                           const EndPlateParams& params,
                                           EndPlatePlacement& placement, std::wstring& err,
                                           EndPlateTrimInfo* trim) {
    if (trim) *trim = EndPlateTrimInfo{};
    if (mainIdx >= document_.models().size() || secIdx >= document_.models().size()) {
        err = L"End Plate: kolon veya kiris bulunamadi.";
        return false;
    }
    // Kiris ekseni + ucu. Once kalici eksen; yoksa cizginin 2 kosesinden turet.
    const auto& sp = document_.models()[secIdx].properties();
    Vec3 beamFrom{sp.axisFromX, sp.axisFromY, sp.axisFromZ};
    Vec3 beamTo{sp.axisToX, sp.axisToY, sp.axisToZ};
    Vec3 beamAxis{beamTo.x - beamFrom.x, beamTo.y - beamFrom.y, beamTo.z - beamFrom.z};
    if (beamAxis.x * beamAxis.x + beamAxis.y * beamAxis.y + beamAxis.z * beamAxis.z < 1e-12) {
        const auto& vs = document_.models()[secIdx].vertices();
        if (vs.size() >= 2) {
            beamFrom = vs[0];
            beamTo = vs.back();
        }
        beamAxis = Vec3{beamTo.x - beamFrom.x, beamTo.y - beamFrom.y, beamTo.z - beamFrom.z};
    }
    // Uyenin EKSTRUZYON yonunu (swap ONCESI) sakla: kesit cercevesi bundan
    // turetilir. Asagidaki baglanti-ucu secimi ekseni ters cevirir; kesit
    // yukseklik yonu DEGISMEMELI (dusey uyede height = axis x fallback-width,
    // eksen isaretine BAGLI — ters cevirince anchor ofseti yanlis tarafa kayar).
    const Vec3 memberDir{beamAxis.x, beamAxis.y, beamAxis.z};
    // Kolon sinir kutusu merkezi; kirisin bu merkeze en yakin ucu baglanti ucu.
    Vec3 colCenter{};
    if (mainIdx < document_.modelBounds().size()) {
        const auto& b = document_.modelBounds()[mainIdx];
        colCenter = Vec3{0.5 * (b.minimum.x + b.maximum.x), 0.5 * (b.minimum.y + b.maximum.y),
                         0.5 * (b.minimum.z + b.maximum.z)};
    }
    const auto dist2 = [&](const Vec3& p) {
        const double dx = p.x - colCenter.x, dy = p.y - colCenter.y, dz = p.z - colCenter.z;
        return dx * dx + dy * dy + dz * dz;
    };
    if (dist2(beamFrom) < dist2(beamTo)) {
        std::swap(beamFrom, beamTo);
        beamAxis = Vec3{-beamAxis.x, -beamAxis.y, -beamAxis.z};
    }
    const double beamAxisLen =
        std::sqrt(beamAxis.x * beamAxis.x + beamAxis.y * beamAxis.y + beamAxis.z * beamAxis.z);
    if (beamAxisLen < 1e-6) {
        err = L"Kirişin ekseni belirlenemedi (sıfır uzunluk).";
        return false;
    }
    // Kesit bbox: profil katalogundan (yoksa 200x300 mm varsayilan).
    double secWidth = 200.0, secHeight = 300.0;
    double secWebThickness = 0.0;  // govde kalinligi (varsayilan gauge govde acikligi)
    double secFlangeThickness = 0.0;  // baslik kalinligi (varsayilan dikey yerlesim acikligi)
    // SectionAnchor kaymasi: kesit MERKEZININ kiris eksenine gore isaretli
    // ofseti (Top -> -h/2, Center -> 0, Bottom -> +h/2). Profil bilinmiyorsa
    // I-kesit kurali ±h/2 kullanilir (secHeight zaten varsayilan dolu).
    double anchorOffset = 0.0;
    if (const SteelProfile* prof = findProfile(profileCatalog_, sp.profileName)) {
        secWidth = prof->width;
        secHeight = prof->height;
        secWebThickness = prof->plateThickness;
        secFlangeThickness = prof->flangeThickness;
        anchorOffset = profileSectionAnchorOffset(*prof, sp.sectionAnchor);
    } else {
        switch (sp.sectionAnchor) {
        case SectionAnchor::Top: anchorOffset = -0.5 * secHeight; break;
        case SectionAnchor::Bottom: anchorOffset = 0.5 * secHeight; break;
        case SectionAnchor::Center: anchorOffset = 0.0; break;
        }
    }
    // Kiris kesit cercevesi (u=genislik, v=yukseklik, w=eksen) — kayitli
    // referans normalinden. EKSTRUZYON yonunden (memberDir, swap oncesi)
    // turetilir; anchor ofseti v (yukseklik) yonunde uygulanir.
    const Vec3 beamSecNormal{sp.sectionNormalX, sp.sectionNormalY, sp.sectionNormalZ};
    const double memberDirLen =
        std::sqrt(memberDir.x * memberDir.x + memberDir.y * memberDir.y + memberDir.z * memberDir.z);
    const ProfileSectionFrame beamSection = profileSectionFrame(
        Vec3{memberDir.x / memberDirLen, memberDir.y / memberDirLen, memberDir.z / memberDirLen},
        beamSecNormal);
    // PROFILE ROTATION (Tekla Test D): kesit genislik/yukseklik eksenleri uye
    // ekseni etrafinda profileRotation kadar doner (extrudeProfileSolid ile
    // AYNI kural). Donmus kiriste levha cercevesi + anchor ofseti gercek kesit
    // yonune oturmali. Donme: w' = w*ca + h*sa, h' = h*ca - w*sa.
    Vec3 sectionWidthDir = beamSection.width;
    Vec3 sectionHeightDir = beamSection.height;
    if (std::abs(sp.profileRotation) > 1e-9) {
        const double a = sp.profileRotation * 0.017453292519943295;
        const double ca = std::cos(a), sa = std::sin(a);
        const Vec3 w = beamSection.width, h = beamSection.height;
        sectionWidthDir = Vec3{w.x * ca + h.x * sa, w.y * ca + h.y * sa, w.z * ca + h.z * sa};
        sectionHeightDir = Vec3{h.x * ca - w.x * sa, h.y * ca - w.y * sa, h.z * ca - w.z * sa};
    }
    // Kolonun GERCEK temas yuzunu + temas NOKTASINI coz (MemberLocalFrame +
    // kesit boyutlari). Bbox yolu yalnizca ACIK fallback olarak kalir.
    ReferencePlane face;
    bool faceResolved = false;
    // Teshis izleme (MM_ENDPLATE_DIAG): resolver durumu + temas noktasi/normali.
    ResolutionStatus contactStatus{ResolutionStatus::Unresolved};
    SemanticFaceRole contactRole{SemanticFaceRole::None};
    bool usedFallback{false};
    Vec3 diagContactPoint{};
    Vec3 diagContactNormal{0.0, 0.0, 1.0};
    const auto& mprop = document_.models()[mainIdx].properties();
    const Vec3 colFrom{mprop.axisFromX, mprop.axisFromY, mprop.axisFromZ};
    const Vec3 colTo{mprop.axisToX, mprop.axisToY, mprop.axisToZ};
    const Vec3 colAxis{colTo.x - colFrom.x, colTo.y - colFrom.y, colTo.z - colFrom.z};
    const double colLen = std::sqrt(colAxis.x * colAxis.x + colAxis.y * colAxis.y +
                                    colAxis.z * colAxis.z);
    // Kolon flans genisligi (bulon deligi kapsama kontrolu icin; profil yoksa
    // varsayilan 300 mm). Delik silindiri bu genisligin icinde kalmali.
    double colFlangeWidth = 300.0;
    double colFlangeThickness = 15.0; // bulon kavrama (levha+gap+flans) icin
    if (colLen > 1e-6) {
        const Vec3 colDir{colAxis.x / colLen, colAxis.y / colLen, colAxis.z / colLen};
        const Vec3 secNormal{mprop.sectionNormalX, mprop.sectionNormalY, mprop.sectionNormalZ};
        const ProfileSectionFrame colSection = profileSectionFrame(colDir, secNormal);
        const MemberLocalFrame colFrame = makeMemberLocalFrame(colSection, colFrom);
        SectionDims colDims{300.0, 300.0, 11.0, 19.0};
        if (const SteelProfile* cprof = findProfile(profileCatalog_, mprop.profileName)) {
            colDims.h = cprof->height;
            colDims.b = cprof->width;
            colDims.tw = cprof->plateThickness;
            colDims.tf = cprof->flangeThickness;
        }
        colFlangeWidth = colDims.b;
        colFlangeThickness = colDims.tf;
        const Vec3 beamDir{beamAxis.x / beamAxisLen, beamAxis.y / beamAxisLen,
                           beamAxis.z / beamAxisLen};
        ContactPlacement contact;
        bool haveContact = false;
#ifdef MM_HAS_OCC
        if (const TopoDS_Shape* solid = findOccSolid(mainIdx)) {
            contact = resolveOcctContact(*solid, colFrame, colDims, colLen, beamTo, beamDir,
                                         SemanticFaceRole::None);
            haveContact = true;
        }
#endif
        if (!haveContact || contact.status == ResolutionStatus::Unresolved) {
            contact = resolveContactPlacement(colFrame, colDims, colLen, beamTo, beamDir,
                                              SemanticFaceRole::None);
        }
        contactStatus = contact.status;
        contactRole = contact.semanticFaceRole;
        if (contact.status == ResolutionStatus::Resolved) {
            face.origin = contact.contactPoint;
            face.normal = contact.outwardNormal;
            diagContactPoint = contact.contactPoint;
            diagContactNormal = contact.outwardNormal;
            faceResolved = true;
            // Kiriş kolona DEĞİYORSA (geçmiyorsa) bile levha araya girer: kolon
            // yuzu -> [gap] -> levha (t) -> kiriş. Kiriş levhanın ARKA yuzune
            // oturmalı; temas noktası kolon yuzundeyken kiriş gap+t kadar geriye
            // cekilmeli. (Pass-through degil; ışın kolona dogru atılır ve giriş
            // yuzu normali kolondan dışarı/kirişe bakar.) Sabit uç = kolona en
            // uzak uç (swap sonrası beamFrom).
            if (trim) {
                trim->needed = true;
                trim->entryPoint = contact.contactPoint;
                trim->entryNormal = contact.outwardNormal;
                trim->fixedEnd = beamFrom;
            }
        } else if (contact.status != ResolutionStatus::Unresolved) {
            // Kiris kolonu GECTIYSE (kiris ucu kolonun icinde), temas yuzu kirisin
            // ARKASINDA kalir ve resolver NoContact/OutsideFace/Ambiguous doner.
            // Giris yuzunu kirisin UZAK ucundan (beamFrom) kolona dogru isin atarak
            // coz: isabet noktasi kiris ucundan ONCE ise (dist < eksen uzunlugu)
            // kiris kolonu geciyor demektir. Bu durumda fitting uygulanmali; levha
            // giris yuzune oturur. (Ray-cast normali isin cikisina/beamFrom'a
            // bakacak sekilde yonlenir = giris yuzunun dis normali.)
            Vec3 entryPoint{}, entryNormal{0.0, 0.0, 1.0};
            Vec3 fixedEnd = beamTo;  // varsayilan: kolona en yakin uc
            bool passThrough = false;
#ifdef MM_HAS_OCC
            if (const TopoDS_Shape* solid = findOccSolid(mainIdx)) {
                double entryDist = 0.0;
                // Korunacak ucu belirle: kolon DISINDA kalan uc.
                //  - beamTo kolon ICINDEYSE (kiris ucu kolona girmis): fixedEnd
                //    = beamFrom (dışarıdaki uc); aksi halde kiris iceriden
                //    dis yuze yeniden uretilip "hala kolona giriyor" gorunurdu.
                //  - beamTo DISARIDAYSA (tam gecis): fixedEnd = beamTo (kolona
                //    en yakin = kisa taraf, korunacak baglanti tarafi).
                fixedEnd = pointInSolid(*solid, beamTo) ? beamFrom : beamTo;
                // Ray-cast fixedEnd'ten kolon MERKEZINE dogru -> girisin yuzu
                // (kirisin geldigi taraf). Kolon merkezine dogru isin, kolonun
                // fixedEnd tarafindaki DIS yuzune carpar; boylece hem "uc
                // iceride" hem "tam gecis" dogru yuzu bulur.
                const Vec3 toColCenter{colCenter.x - fixedEnd.x, colCenter.y - fixedEnd.y,
                                       colCenter.z - fixedEnd.z};
                if (raycastBrepFace(*solid, fixedEnd, toColCenter, entryPoint, entryNormal,
                                    entryDist) &&
                    entryDist < beamAxisLen - 1e-6) {
                    passThrough = true;
                }
            }
#endif
            if (passThrough) {
                face.origin = entryPoint;
                face.normal = entryNormal;
                diagContactPoint = entryPoint;
                diagContactNormal = entryNormal;
                faceResolved = true;
                if (trim) {
                    trim->needed = true;
                    trim->entryPoint = entryPoint;
                    trim->entryNormal = entryNormal;
                    trim->fixedEnd = fixedEnd;
                }
            } else {
                // ACIK HATA (fail-closed): RASTGELE yerlestirme YOK. Mesaj nedeni
                // SOYLER: hangi kiris ucu, kolondaki aday yuzler + uzakliklari,
                // en yakin yuz ve somut oneri. Turkce karakterler dogru yazilir.
                const auto mm1 = [](double v) {
                    return std::to_wstring(static_cast<long long>(std::llround(v)));
                };
                std::wstring why;
                switch (contact.status) {
                    case ResolutionStatus::ParallelAxis:
                        why = L"kiriş ekseni kolon yüzeyine paralel (temas yönü yok)";
                        break;
                    case ResolutionStatus::OutsideFace:
                        why = L"temas noktası kolonun sonlu yüzeyinin dışında";
                        break;
                    case ResolutionStatus::NoContact:
                        why = L"kiriş ucu kolon yüzeyine değmiyor";
                        break;
                    case ResolutionStatus::AmbiguousFace:
                        why = L"temas yüzeyi belirsiz (birden çok yüz eşit uzaklıkta)";
                        break;
                    default:
                        why = L"temas yüzeyi çözülemedi (geometri eksik ya da dejenere)";
                        break;
                }
                std::wstring msg = L"End Plate yerleştirilemedi: " + why + L".";
                msg += L"\nKiriş ucu: (" + mm1(beamTo.x) + L", " + mm1(beamTo.y) + L", " +
                       mm1(beamTo.z) + L") mm";
                if (mainIdx < document_.modelBounds().size()) {
                    const auto& cb = document_.modelBounds()[mainIdx];
                    // 6 yuz: aday yuzun adi + kiris ucundan uzakligi (mm).
                    struct Cand { const wchar_t* name; double d; bool vertical; };
                    const auto gap = [](double v) { return std::max(0.0, v); };
                    const Cand cands[6] = {
                        {L"X−", gap(beamTo.x - cb.minimum.x), false},
                        {L"X+", gap(cb.maximum.x - beamTo.x), false},
                        {L"Y−", gap(beamTo.y - cb.minimum.y), false},
                        {L"Y+", gap(cb.maximum.y - beamTo.y), false},
                        {L"Z−", gap(beamTo.z - cb.minimum.z), true},
                        {L"Z+", gap(cb.maximum.z - beamTo.z), true},
                    };
                    std::wstring candLine = L"\nKolondaki aday yüzler (uzaklık): ";
                    int best = 0;
                    for (int i = 0; i < 6; ++i) {
                        if (i) candLine += L" | ";
                        candLine += std::wstring(cands[i].name) + L" " + mm1(cands[i].d) + L" mm";
                        if (cands[i].d < cands[best].d) best = i;
                    }
                    msg += candLine;
                    msg += L"\nEn yakın yüz: " + std::wstring(cands[best].name) + L" (" +
                           mm1(cands[best].d) + L" mm)";
                    if (cands[best].vertical) {
                        msg += (best == 5)
                                   ? L" — kiriş ucu kolonun TEPESİNE oturuyor; "
                                     L"yan başlığa temas yok."
                                   : L" — kiriş ucu kolonun ALTINA oturuyor; "
                                     L"yan başlığa temas yok.";
                        msg += L"\nÖneri: köşe düğümü için Haunch (40) kullanın.";
                    } else {
                        msg += L"\nÖneri: kiriş ucunu kolonun yan başlığına değecek şekilde "
                               L"taşıyın; bağlantı yine kurulamazsa Haunch (40) deneyin.";
                    }
                }
                err = msg;
                return false;
            }
        }
    }
    if (!faceResolved) {
        // ACIK fallback: bbox sinir duzlemi (kolon ekseni/profili cozulemediginde).
        usedFallback = true;
        if (mainIdx < document_.modelBounds().size()) {
            const auto& cb = document_.modelBounds()[mainIdx];
            const Vec3 outward{-beamAxis.x, -beamAxis.y, -beamAxis.z};
            face = resolveBoundaryPlaneFacing(cb.minimum, cb.maximum, outward);
        }
    }
    placement = computeEndPlatePlacementOnFace(face, params.gap, secWidth, secHeight, params,
                                               sectionHeightDir, anchorOffset, sectionWidthDir,
                                               secWebThickness, secFlangeThickness);
    // MM-7 item 1 devam: varsayilan bulon yerlesimi kurulamadiysa ACIK ret.
    if (!placement.boltPlacementOk) {
        err = placement.boltPlacementError.empty()
                  ? std::wstring(L"bu kesit icin varsayilan bulon yerlesimi yok")
                  : placement.boltPlacementError;
        return false;
    }

    // BULON DELIGI FLANS KENARINA TAKILMASIN: levha kiris kesitine gore
    // (plateExtra ile) buyutuldugu icin, dar kolonlarda (ornegin HEB260 kolon +
    // HEB260 kiris) en dis bulon deligi kolon flansinin kenarini 1 mm kadar deler.
    // Bu yari-teget kesim OCC boolean'ini dejenere edip Windows'ta
    // Extrema_ExtCC segfault'u uretiyordu. Flans genisligi yonundeki bulon
    // acikligini, delik + kenar payi (3 mm) flans genisligi ICINDE kalacak
    // sekilde kucult (desen levha merkezinde ortali kalir).
    const int boltNX = placement.bolts.countX > 1 ? placement.bolts.countX : 1;
    const double boltHalfU = (boltNX - 1) * 0.5 * placement.bolts.spacingX;
    const double holeRadius = params.holeDiameter * 0.5;
    const double flangeHalfW = colFlangeWidth * 0.5;
    constexpr double kFlangeClearance = 3.0;
    const double maxHalfU = flangeHalfW - holeRadius - kFlangeClearance;
    if (boltHalfU > maxHalfU && maxHalfU > 0.0 && boltNX > 1) {
        const double shift = boltHalfU - maxHalfU;
        placement.bolts.spacingX = 2.0 * maxHalfU / static_cast<double>(boltNX - 1);
        // Origin'i +xDir (levha genislik yonu) boyunca kaydir ki desen ortali kalsin.
        placement.bolts.origin.x += placement.bolts.xDir.x * shift;
        placement.bolts.origin.y += placement.bolts.xDir.y * shift;
        placement.bolts.origin.z += placement.bolts.xDir.z * shift;
    }

    // BULON KAVRAMA + YUZ YERI: bolon levha + gap + kolon flansini KENETLER.
    // Bas kolon flansinin uzak (ic) yuzunde, somun levhanin kiris tarafinda
    // oturur. Saft yiginin [flans uzak yuz .. levha kiris yuzu] araligini
    // doldurur; saft simetri merkezi yigin merkezine cekilir (plateCenter,
    // yigin merkezine gore -(gap+tf)/2 kayik). Delik through-cut oldugundan
    // origin'in eksen yonundeki bu kaymasi delik geometrisini DEGISTIRMEZ.
    // BULON KAVRAMA + YUZ YERI: TEK KAYNAK — generator ile AYNI fonksiyon
    // (applyEndPlateBoltStack). Grip = levha + gap + flans(lar) + boy artisi;
    // saft origin'i yigin merkezine kayar; delik derinligi cut-length moduna bagli.
    applyEndPlateBoltStack(params, placement.axis, colFlangeThickness, placement);

    // TESHIS (kisa yontem): Windows'ta `set MM_ENDPLATE_DIAG=1` sonra uygulamayi
    // calistirip End Plate olusturunca exe yanindaki
    // model-maker-endplate-diag.log'a tum ara degerler yazilir; bu dosyayi paylas.
    if (std::getenv("MM_ENDPLATE_DIAG") != nullptr) {
        // Kesit MERKEZININ temas duzlemi uzerindeki gercek konumu (anchor ofsetli).
        const Vec3 sectionCenter{face.origin.x + sectionHeightDir.x * anchorOffset,
                                 face.origin.y + sectionHeightDir.y * anchorOffset,
                                 face.origin.z + sectionHeightDir.z * anchorOffset};
        const Vec3 d{placement.plateCenter.x - sectionCenter.x,
                     placement.plateCenter.y - sectionCenter.y,
                     placement.plateCenter.z - sectionCenter.z};
        const double du = d.x * placement.u.x + d.y * placement.u.y + d.z * placement.u.z;
        const double dv = d.x * placement.v.x + d.y * placement.v.y + d.z * placement.v.z;
        const double dn = d.x * placement.axis.x + d.y * placement.axis.y + d.z * placement.axis.z;
        FILE* diag = fopen("model-maker-endplate-diag.log", "a");
        if (diag) {
            fprintf(diag,
                    "=== ENDPLATE-DIAG ===\n"
                    "main=%llu profile=%s anchor=%s\n"
                    "secondary=%llu profile=%s anchor=%s\n"
                    "beamAxisFrom=%s beamAxisTo=%s\n"
                    "beamLocal u=%s v=%s w=%s\n"
                    "beamSectionCentroidAtFace=%s\n"
                    "resolver=%s role=%s fallback=%s\n"
                    "contactPoint=%s\n"
                    "contactNormal=%s\n"
                    "faceOrigin=%s faceNormal=%s\n"
                    "plateCenter=%s\n"
                    "plate u=%s v=%s normal=%s\n"
                    "gap=%.3f plateToColumnSignedDist=%.3f\n"
                    "beamCenterToPlateLocalOffset=(u=%.3f v=%.3f n=%.3f)\n",
                    (unsigned long long)document_.modelId(mainIdx), mprop.profileName.c_str(),
                    epAnchorName(mprop.sectionAnchor),
                    (unsigned long long)document_.modelId(secIdx), sp.profileName.c_str(),
                    epAnchorName(sp.sectionAnchor),
                    epVec(beamFrom).c_str(), epVec(beamTo).c_str(),
                    epVec(beamSection.width).c_str(), epVec(beamSection.height).c_str(),
                    epVec(beamSection.axis).c_str(),
                    epVec(sectionCenter).c_str(),
                    epStatusName(contactStatus), epRoleName(contactRole),
                    usedFallback ? "yes" : "no",
                    epVec(diagContactPoint).c_str(), epVec(diagContactNormal).c_str(),
                    epVec(face.origin).c_str(), epVec(face.normal).c_str(),
                    epVec(placement.plateCenter).c_str(),
                    epVec(placement.u).c_str(), epVec(placement.v).c_str(),
                    epVec(placement.axis).c_str(),
                    params.gap, dn, du, dv, dn);
            fclose(diag);
        }
    }
    return true;
}

#ifdef MM_HAS_OCC
// SLICE 2d-2c P0: PREPARE (pure) — bir End Plate baglantisinin yeni yerlesimini
// coz + levha/bulon/tel kafesi GECICI uret. Hicbir belge mutasyonu YOKTUR;
// basarisizlikta nullopt ve belge DEGISMEZ. (Eski rebuildEndPlateConnection'in
// "coz + uret" yarisi; "uygula" yarisi commitEndPlateConnection'a tasindi.)
std::optional<Application::PreparedEndPlate>
Application::prepareEndPlateConnection(std::size_t index, const EndPlateParams* paramsOverride) {
    if (index >= document_.endPlateConnections().size()) return std::nullopt;
    const EndPlateConnection conn = document_.endPlateConnections()[index];
    const auto mainIdxOpt = document_.indexOfEntity(conn.mainPart);
    const auto secIdxOpt = document_.indexOfEntity(conn.secondaryPart);
    if (!mainIdxOpt || !secIdxOpt) return std::nullopt;  // parca kayboldu

    // Faz D1: parametre geçersiz kılınırsa (sonradan düzenleme) onu kullan,
    // yoksa kayıttaki mevcut parametreler.
    const EndPlateParams& effParams = paramsOverride ? *paramsOverride : conn.params;

    EndPlatePlacement placement;
    std::wstring err;
    if (!resolveEndPlatePlacement(*mainIdxOpt, *secIdxOpt, effParams, placement, err))
        return std::nullopt;  // cozulemedi

    PreparedEndPlate p;
    p.index = index;
    p.secIdx = *secIdxOpt;
    p.placement = placement;
    p.updated = conn;
    p.updated.params = effParams;          // yeni parametreler kayda yazılır
    p.updated.bolts = placement.bolts;  // yeni origin/pattern; kimlikler commit'te korunur
    p.plateSolid = buildEndPlateFromPlacement(placement);
    const double grip = placement.boltGripLength > 0.0
                            ? placement.boltGripLength
                            : placement.plateThickness + 15.0;
    p.boltSolid = buildBoltGroupAssemblyShape(placement.bolts, grip);
    if (p.plateSolid.IsNull() || p.boltSolid.IsNull()) return std::nullopt;  // geometri hatasi
    p.plateModel = shapeToWireframeWithFaces(p.plateSolid, 0.15);
    p.boltDisplay = shapeToWireframeWithFaces(p.boltSolid, 0.15);
    {
        // Levha malzemesi (Tekla Plates: Material). Bos degilse levha modelinin
        // material alanina yaz (kalici; MMW8'e de serilestirildi).
        auto pp = p.plateModel.properties();
        pp.material = effParams.plateMaterial;
        pp.name = effParams.plateName;
        pp.finish = effParams.plateFinish;
        p.plateModel.setProperties(std::move(pp));
    }
    {
        auto bp = p.boltDisplay.properties();
        bp.trueColor = 0x8B592A;
        bp.effectiveColor = 0x8B592A;
        p.boltDisplay.setProperties(std::move(bp));
    }
    return p;
}

// SLICE 2d-2c P0: COMMIT (infallible) — hazirlanan baglantiyi ACIK undo kaydina
// uygular (kararli kimlikler: setEndPlateConnection + putOccSolid + kesme).
// Tum fallible isler prepare'da bitti; burada yalnizca document yazimi var.
bool Application::commitEndPlateConnection(std::size_t index, const PreparedEndPlate& p) {
    // setEndPlateConnection EndPlateReplace + BoltReplace + CutReplace + model
    // Replace op'larini ACIK kayda ekler; kimlikler (levha/bulon/display) sabit.
    if (!document_.setEndPlateConnection(index, p.updated,
                                         WireframeModel{p.plateModel},
                                         WireframeModel{p.boltDisplay}))
        return false;

    const EndPlateConnection& after = document_.endPlateConnections()[index];
    if (const auto pi = document_.indexOfEntity(after.plateEntityId)) {
        putOccSolid(*pi, p.plateSolid);
        // Levha base surumunu YENI katiya esitle. recomputeCutTarget kesmeyi
        // base surumden uygular; base bayat kalirsa (eski kalinlik/genislik)
        // delik kesme levhayi eski geometriye geri tesselatlar. Bulonlar bu
        // yoldan gecmedigi icin dogru kalirdi -> "bulonlar oteleliyor ama levha
        // kalinlasmiyor" kullanici raporunun kok nedeni budur.
        if (auto* store = occSolidStore()) {
            const VersionId v = store->activeVersion(after.plateEntityId);
            if (v != kInvalidVersionId) {
                const VersionId oldBase = store->baseVersion(after.plateEntityId);
                store->setBaseVersion(after.plateEntityId, v);
                if (oldBase != v)
                    document_.recordBaseVersionDelta(after.plateEntityId, oldBase, v);
            }
        }
    }
    if (const auto di = document_.indexOfEntity(after.bolts.displayEntityId))
        putOccSolid(*di, p.boltSolid);
    // Delikler (CutKind::Hole) kolon + levhayi deler -> yeniden hesapla.
    if (after.mainPart != kInvalidEntityId) recomputeCutTarget(after.mainPart);
    if (after.plateEntityId != kInvalidEntityId) recomputeCutTarget(after.plateEntityId);
    // EDIT/DUZENLEME: kirisi levhanin ARKA yuzune yeniden fit et (kalinlik/gap
    // degisti). Levha kalinlastiginda/gap buyudugunde kiris eski kesim
    // noktasinda kalirsa levhanin eklenen kalinligi kirisin icinde gizlenir ve
    // kullanici "kalinlik degismiyor" gorur. Kirisi yeni arka yuzeye cek.
    if (p.secIdx < document_.models().size() && after.secondaryPart != kInvalidEntityId) {
        ensureProfileCatalog();
        const auto& sp = document_.models()[p.secIdx].properties();
        const double halfT = p.placement.plateThickness * 0.5;
        const Vec3 farEnd{sp.axisFromX, sp.axisFromY, sp.axisFromZ};
        // Levha arka yuzu plateCenter (kesit MERKEZI) + axis*halfT'dedir. Ama
        // kiris EKSENI anchor cizgisindedir (Top anchor'da kesit merkezinden
        // h/2 yukarida). plateCenter'i dogrudan beamEnd yaparsak kirisi h/2
        // asagi indiririz. Bu yuzden farEnd'in anchor konumunu KORU ve kirisi
        // SADECE eksen boyunca levha arka yuzune izdusur (kisalt).
        const Vec3 axis = p.placement.axis;
        const Vec3 backFace{p.placement.plateCenter.x + axis.x * halfT,
                            p.placement.plateCenter.y + axis.y * halfT,
                            p.placement.plateCenter.z + axis.z * halfT};
        const double axLen2 = axis.x * axis.x + axis.y * axis.y + axis.z * axis.z;
        const double proj = axLen2 > 1e-12
            ? ((backFace.x - farEnd.x) * axis.x + (backFace.y - farEnd.y) * axis.y +
               (backFace.z - farEnd.z) * axis.z) / axLen2
            : 0.0;
        const Vec3 beamEnd{farEnd.x + axis.x * proj,
                           farEnd.y + axis.y * proj,
                           farEnd.z + axis.z * proj};
        if (const SteelProfile* prof = findProfile(profileCatalog_, sp.profileName)) {
            const TopoDS_Shape shortSolid = extrudeProfileSolid(
                *prof, farEnd, beamEnd, sp.profileRotation,
                Vec3{sp.sectionNormalX, sp.sectionNormalY, sp.sectionNormalZ},
                sp.sectionAnchor);
            if (!shortSolid.IsNull()) {
                auto shortModel = shapeToWireframeWithFaces(shortSolid, 0.15);
                auto shortProps = sp;
                shortProps.axisToX = beamEnd.x;
                shortProps.axisToY = beamEnd.y;
                shortProps.axisToZ = beamEnd.z;
                shortModel.setProperties(std::move(shortProps));
                document_.replaceModel(p.secIdx, {std::move(shortModel)});
                putOccSolid(p.secIdx, shortSolid);
                // Bu baglantiya ait gizli fitting'i yeni arka yuzeye tasi.
                for (std::size_t mi = 0; mi < document_.cutModifiers().size(); ++mi) {
                    const auto& m = document_.cutModifiers()[mi];
                    if (m.kind == CutKind::Fitting && m.hidden &&
                        m.target == after.secondaryPart) {
                        CutModifier updated = m;
                        updated.planeOrigin = beamEnd;
                        updated.planeNormal = p.placement.axis;
                        document_.setCutModifier(mi, updated);
                        break;
                    }
                }
                recomputeCutTarget(after.secondaryPart);
            }
        }
    }
    return true;
}

// --- END PLATE PARAMETRELERI (faz D1) ----------------------------------------
// Secili model bir End Plate LEVHASI veya BULON DISPLAY'i ise baglanti indeksi.
std::optional<std::size_t> Application::selectedEndPlateConnectionIndex() const {
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return std::nullopt;
    const EntityId id = document_.modelId(selectedModels_.front());
    for (std::size_t i = 0; i < document_.endPlateConnections().size(); ++i) {
        const auto& c = document_.endPlateConnections()[i];
        if (c.plateEntityId == id || c.bolts.displayEntityId == id) return i;
    }
    return std::nullopt;
}

bool Application::selectedEndPlateConnection(EndPlateConnection& out) const {
    const auto idx = selectedEndPlateConnectionIndex();
    if (!idx) return false;
    out = document_.endPlateConnections()[*idx];
    return true;
}


// GT-1 (P-2/7): kullanici "Tasi" akisinin ayni cekirdegi — secili modelleri
// oteler, kesim kaynaklari/hedefleri, bulon senkronu ve bagli komponentleri
// yeniden uretir. Senaryo kosumu bu public kancayi kullanir; ikinci bir uretim
// yolu ACILMAZ.
bool Application::translateModelsAndRecompute(const std::vector<std::size_t>& indices,
                                              const Vec3& displacement) {
    if (indices.empty()) return false;
    for (const std::size_t i : indices)
        if (i >= document_.models().size()) return false;
    pushUndoSnapshot();
    const std::vector<std::size_t> moving = transformIndicesWithAttachedCutSources(indices);
    document_.moveModels(moving, displacement);
#ifdef MM_HAS_OCC
    recomputeTargetsForMovedModels(moving);
    syncBoltGroupsForMoved(moving, displacement);
    std::vector<EntityId> movedIds;
    movedIds.reserve(moving.size());
    for (const std::size_t idx : moving) movedIds.push_back(document_.modelId(idx));
    if (recomputeEndPlateConnectionsFor(movedIds)) recomputeComponentInstancesFor(movedIds);
#endif
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

bool Application::recomputeComponentInstancesFor(const std::vector<EntityId>& changedParts) {
    if (changedParts.empty()) return true;
#ifdef MM_HAS_OCC
    // End Plate baglantilari AYRI kalir (mevcut production yolu). Bu fonksiyon
    // yalnizca parametrik ComponentInstanceRecord'larini (Fin Plate vb.) yeniden
    // uretir. Ayni ComponentDependencyGraph + atomicRecompute cekirdegi kullanilir.
    ensureProfileCatalog();
    ComponentDependencyGraph graph;
    graph.build(document_.componentInstances());
    const std::vector<EntityId> affected = graph.dependentsOf(changedParts);
    if (affected.empty()) {
        // TESHIS (Selahattin 2026-10-31: "bagli eleman hareket edince component
        // kendini yenilemiyor"): neden yenilenmedigini durum cubugunda goster.
        solidStatusMessage_ = L"Component etkilenmedi: bu parcaya bagli component yok";
        updateStatus();
        return true;
    }

    // Etkilenen ana parcalarin B-Rep tabanini BIR KEZ tazele (tasima/donme/profil
    // degisimi sonrasi findOccSolid bayat kalmasin). End Plate recompute'taki
    // rebuildCutBaseSolid ile AYNI kural: materializer bulon kesmelerini ESKI
    // baseVersion uzerinden yeniden uygulayip geometriyi eski konuma dondurmesin.
    for (EntityId part : changedParts) rebuildCutBaseSolid(part);

    const auto indexOf = [&](EntityId cid) -> std::optional<std::size_t> {
        return document_.indexOfComponentInstance(cid);
    };

    // PREPARE: guncel MemberGeometry + kayitli parametrelerle generator cagir.
    // `prepWhy`: hazirligin neden dustugu (uretim hatasi metni dahil) — geri
    // alma mesajina eklenir; kullanici "hazirlik hatasi" yerine GERCEK nedeni
    // (or. paketin check mesaji) gorur.
    std::wstring prepWhy;
    const auto prepare = [&](EntityId cid) -> std::optional<ComponentMaterializer::Prepared> {
        const auto idx = indexOf(cid);
        if (!idx) return std::nullopt;
        const ComponentInstanceRecord& rec = document_.componentInstances()[*idx];
        if (rec.orphan) return std::nullopt;  // bilinmeyen typeId — cozulemez
        const ComponentType* type = ComponentRegistry::instance().findType(rec.typeId);
        if (!type) return std::nullopt;

        // TESHIS (Bulgu b): hazirlik neden dustu — surekli log (yalniz hata
        // dalinda). Durum cubugu tek satir; kok nedeni buradan okunur.
        prepWhy.clear();
        const auto prepFail = [&](const char* why) -> std::optional<ComponentMaterializer::Prepared> {
            prepWhy = utf8ToWide(why);
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) {
                fprintf(diag, "CR-PREP-FAIL id=%llu why=%s type=%s\n",
                        static_cast<unsigned long long>(cid), why,
                        utf8FromWide(rec.typeId).c_str());
                fclose(diag);
            }
            return std::nullopt;
        };
        ComponentInput input;
        if (const auto mi = document_.indexOfEntity(rec.mainPart))
            input.main = memberGeometryFor(document_, profileCatalog_, *mi);
        else
            return prepFail("ana-parca-yok");
        for (const EntityId sid : rec.secondaryParts) {
            if (const auto si = document_.indexOfEntity(sid))
                input.secondary.push_back(memberGeometryFor(document_, profileCatalog_, *si));
            else
                return prepFail("yan-parca-yok");
        }
        input.params = rec.params;

        const GenerationPlan gp = ComponentRegistry::instance().generate(rec.typeId, input);
        if (!gp.ok) {
            prepWhy = gp.error;   // paketin KENDI Turkce mesaji (or. check ihlali)
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) {
                fprintf(diag, "CR-PREP-FAIL id=%llu why=uretim type=%s err=%s\n",
                        static_cast<unsigned long long>(cid),
                        utf8FromWide(rec.typeId).c_str(),
                        utf8FromWide(gp.error).c_str());
                fclose(diag);
            }
            return std::nullopt;
        }
        const ComponentPlan plan = componentPlanFromGenerationPlan(gp);
        if (!plan.ok) return prepFail("plan-donusumu");
        ComponentMaterializer mat(document_);
        std::optional<ComponentMaterializer::Prepared> prepared =
            mat.prepare(plan, rec.mainPart, rec.secondaryParts);
        if (!prepared) return prepFail("malzeme-hazirlik");
        return prepared;
    };

    // COMMIT: materializer.recompute ayni kimlikleri korur (roleKey->EntityId).
    // openOwnRecord=false: move/reprofile ZATEN pushUndoSnapshot acti — materializer
    // AYNI acik kayda yazar (ikinci kayit acmaz); basarisizlikta asagidaki
    // rollbackOpenRecord move + tum recompute'u TEK atomik adimda geri alir
    // (End Plate'in commitEndPlateConnection deseniyle ayni).
    const auto commit = [&](EntityId cid, const ComponentMaterializer::Prepared& p) -> bool {
        const auto idx = indexOf(cid);
        if (!idx) return false;
        ComponentMaterializer mat(document_);
        ComponentInstanceRecord updated = document_.componentInstances()[*idx];
        const auto res = mat.recompute(p, document_.componentInstances()[*idx], updated,
                                       /*openOwnRecord=*/false);
        return res.ok;
    };

    const auto res = atomicRecompute<ComponentMaterializer::Prepared>(affected, prepare, commit);
    if (res.allPrepared && !res.commitFailed) {
        // Basari: durum cubugunda gorunur geri bildirim + tuval tazeleme.
        solidStatusMessage_ = L"Component otomatik yenilendi (" +
                              std::to_wstring(affected.size()) + L" baglanti)";
        updateStatus();
        invalidateCanvas();
        return true;
    }
    // Basarisizlik: acik geri-alma kaydini (move/reprofile/kot degisimi kendi
    // pushUndoSnapshot'i ile ACTI) geri al — TUM islem atomik geri doner.
    const bool rolled = document_.rollbackOpenRecord();
    std::wstring msg = L"Component recompute basarisiz";
    if (!prepWhy.empty()) msg += L" (" + prepWhy + L")";
    if (!res.error.empty()) { msg += L": "; msg += res.error; }
    msg += rolled ? L" — islem geri alindi."
                  : L" — rollback BASARISIZ (belge tutarsiz olabilir)";
    publishStatus(msg);
    return false;
#else
    (void)changedParts;
    return true;
#endif
}

#endif  // MM_HAS_OCC — ARA KAPATMA: asagidaki rebind fonksiyonu OCC KAPALI derlemede
        // de gereklidir (kopya yolu OCC'den bagimsiz). Blok, fonksiyondan sonra yeniden acilir.
std::size_t Application::rebindCopiedComponents(std::size_t firstNewInstance,
                                               const std::vector<EntityId>& copiedModels) {
    // TEKLA DAVRANISI (kullanici istegi 2026-10-28): "component tek basina bile
    // kopyalansa, kopyalandigi koordinatta ana ve ara objeler varsa kendisi
    // otomatik baglantiyi kurmali". Kopya instance'in parca referansi kopya
    // degilse (parcalar secilmemis) yeni konumdaki uyeler aranip baglanir.
    if (firstNewInstance >= document_.componentInstances().size()) return 0;
    ensureProfileCatalog();

    std::unordered_set<EntityId> copied(copiedModels.begin(), copiedModels.end());
    // Sahip olunan alt nesneler aday olamaz (component kendi levhasina baglanmasin).
    std::unordered_set<EntityId> owned;
    for (const ComponentInstanceRecord& r : document_.componentInstances()) {
        for (const EntityId id : r.ownedPlateIds) owned.insert(id);
        for (const EntityId id : r.ownedBoltGroupIds) owned.insert(id);
        for (const ComponentChildRecord& c : r.children)
            if (c.entityId != kInvalidEntityId) owned.insert(c.entityId);
    }
    std::vector<RebindCandidate> candidates;
    for (std::size_t i = 0; i < document_.models().size(); ++i) {
        const WireframeModel& m = document_.models()[i];
        if (m.constructionKind() != ConstructionKind::None) continue;
        const auto& p = m.properties();
        if (p.profileName.empty()) continue;   // yalniz yapisal uyeler
        const EntityId id = document_.modelId(i);
        if (owned.count(id)) continue;
        const MemberGeometry g = memberGeometryFor(document_, profileCatalog_, i);
        RebindCandidate c;
        c.id = id;
        c.axisFrom = {p.axisFromX, p.axisFromY, p.axisFromZ};
        c.axisTo = {p.axisToX, p.axisToY, p.axisToZ};
        c.secWidth = g.secWidth;
        c.secHeight = g.secHeight;
        candidates.push_back(c);
    }
    if (candidates.empty()) return 0;

    const auto axisDirOf = [&](EntityId partId) -> Vec3 {
        const auto idx = document_.indexOfEntity(partId);
        if (!idx) return Vec3{};
        const auto& p = document_.models()[*idx].properties();
        const Vec3 d{p.axisToX - p.axisFromX, p.axisToY - p.axisFromY, p.axisToZ - p.axisFromZ};
        const double len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (len <= 1e-12) return Vec3{};
        return {d.x / len, d.y / len, d.z / len};
    };

    std::size_t rebound = 0;
    std::vector<EntityId> recomputeParts;
    const std::size_t instCount = document_.componentInstances().size();
    for (std::size_t idx = firstNewInstance; idx < instCount; ++idx) {
        ComponentInstanceRecord rec = document_.componentInstances()[idx];
        // Parcalar kopya olarak geldiyse baglanti zaten dogru — rebind YAPILMAZ.
        if (rec.mainPart != kInvalidEntityId && copied.count(rec.mainPart)) continue;
        // CAPA: sahip olunan levhalarin sinir kutusu merkezi (yoksa cerceve origin).
        Vec3 anchor = rec.frame.frame.origin;
        {
            const std::vector<Bounds3>& mb = document_.modelBounds();
            Bounds3 acc{};
            bool any = false;
            for (const EntityId pid : rec.ownedPlateIds) {
                const auto pi = document_.indexOfEntity(pid);
                if (!pi || *pi >= mb.size()) continue;
                const Bounds3& b = mb[*pi];
                if (!any) { acc = b; any = true; continue; }
                acc.minimum = {std::min(acc.minimum.x, b.minimum.x), std::min(acc.minimum.y, b.minimum.y),
                               std::min(acc.minimum.z, b.minimum.z)};
                acc.maximum = {std::max(acc.maximum.x, b.maximum.x), std::max(acc.maximum.y, b.maximum.y),
                               std::max(acc.maximum.z, b.maximum.z)};
            }
            if (any)
                anchor = {(acc.minimum.x + acc.maximum.x) * 0.5, (acc.minimum.y + acc.maximum.y) * 0.5,
                          (acc.minimum.z + acc.maximum.z) * 0.5};
        }
        // Rol ipuclari ORIJINAL parcalardan (kopyalanmadigi icin hala duruyorlar).
        const Vec3 mainHint = axisDirOf(rec.mainPart);
        std::vector<Vec3> secHints;
        for (const EntityId sid : rec.secondaryParts) secHints.push_back(axisDirOf(sid));
        const std::size_t needSecondary = rec.secondaryParts.empty() ? 1 : rec.secondaryParts.size();
        // 750 mm: birlesim bolgesi yaricapi (levha bunun icinde kalir); kesit
        // yaricapi findRebindParts icinde aday basina eklenir.
        const RebindResult res = findRebindParts(candidates, anchor, mainHint, secHints, needSecondary, 750.0);
        if (!res.ok || res.secondary.size() < needSecondary) continue;
        if (res.main == rec.mainPart && res.secondary == rec.secondaryParts) continue;
        rec.mainPart = res.main;
        rec.secondaryParts = res.secondary;
        rec.dirty = true;
        if (!document_.setComponentInstance(idx, rec)) continue;
        ++rebound;
        recomputeParts.push_back(res.main);
        for (const EntityId sid : res.secondary) recomputeParts.push_back(sid);
    }
#ifdef MM_HAS_OCC
    // Yeni parcalara gore levha/bulon geometrisini yeniden uret (aynı kimlikler
    // roleKey ile korunur; basarisizlikta atomik rollback).
    if (!recomputeParts.empty()) recomputeComponentInstancesFor(recomputeParts);
#else
    (void)recomputeParts;
#endif
    return rebound;
}

#ifdef MM_HAS_OCC   // ara kapatmanin devami (bkz. yukaridaki #endif)


#ifdef MM_HAS_OCC
bool Application::setSelectedEndPlateConnection(EntityId connId, const EndPlateParams& newParams) {
    const auto idxOpt = document_.indexOfEndPlateConnection(connId);
    if (!idxOpt) {
        if (std::getenv("MM_ENDPLATE_DIAG") != nullptr) {
            FILE* d = fopen("model-maker-endplate-diag.log", "a");
            if (d) { fprintf(d, "EDIT conn=%llu -> INDEX BULUNAMADI\n", (unsigned long long)connId); fclose(d); }
        }
        return false;
    }
    const std::size_t index = *idxOpt;
    if (std::getenv("MM_ENDPLATE_DIAG") != nullptr) {
        FILE* d = fopen("model-maker-endplate-diag.log", "a");
        if (d) {
            fprintf(d, "EDIT conn=%llu idx=%zu newThickness=%.3f oldThickness=%.3f\n",
                    (unsigned long long)connId, index, newParams.plateThickness,
                    document_.endPlateConnections()[index].params.plateThickness);
            fclose(d);
        }
    }
    // PURE hazirlik: yeni parametrelerle yeniden coz + uret (belge DEGISMEZ).
    const auto prepared = prepareEndPlateConnection(index, &newParams);
    if (!prepared) {
        publishStatus(L"End Plate yeniden uretilemedi (parametreler gecersiz)");
        return false;
    }
    pushUndoSnapshot();
    if (!commitEndPlateConnection(index, *prepared)) {
        document_.rollbackOpenRecord();
        publishStatus(L"End Plate guncelleme basarisiz");
        return false;
    }
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}
#endif

// SLICE 2d-2c P0/P1: GERCEK ATOMIK + GENERIC recompute.
//
// P1 (generic): gercek EndPlateConnection kayitlari ORTAK ComponentRefs
// adapter'i uzerinden ComponentDependencyGraph'a baglanir — Document icinde
// component tipine OZEL recompute yolu YOKTUR; gelecekte Base Plate/Fin Plate/
// Gusset/Splice ayni grafigi ve ayni atomicRecompute hattini kullanir.
//
// P0 (atomik): etkilenen baglantilar ONCE tamamen hazirlanir (prepare — yeni
// geometri + modifier sonuclari gecici uretilir, belge DEGISMEZ); yalnizca
// HEPSI basariliysa TEK transaction'da uygulanir (commit). Bir prepare bile
// basarisizsa HICBIR commit calismaz (atomicRecompute) ve ACIK transaction
// ROLLBACK edilir (document_.rollbackOpenRecord) — kolon profili/konumu +
// levhalar + bulonlar + delikler + geometry version + undo/redo gecmisi ESKI
// duruma doner; kismi belge degisikligi KALMAZ.
bool Application::recomputeEndPlateConnectionsFor(const std::vector<EntityId>& changedParts) {
    if (changedParts.empty()) return true;

    std::vector<ComponentRefs> refs;
    refs.reserve(document_.endPlateConnections().size());
    for (const EndPlateConnection& c : document_.endPlateConnections())
        refs.push_back(componentRefs(c));
    ComponentDependencyGraph graph;
    graph.build(refs);
    const std::vector<EntityId> affected = graph.dependentsOf(changedParts);
    if (affected.empty()) return true;

    // Etkilenen ana parcalarin B-Rep tabanini BIR KEZ tazele (tasima/donme/profil
    // degisimi sonrasi findOccSolid bayat kalmasin). Transaction mutasyonudur;
    // asagida basarisizlikta rollback ile geri alinir.
    for (EntityId part : changedParts) rebuildCutBaseSolid(part);

    // Component EntityId -> kayit indeksi (deterministik).
    const auto indexOf = [&](EntityId cid) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < document_.endPlateConnections().size(); ++i)
            if (document_.endPlateConnections()[i].id == cid) return i;
        return std::nullopt;
    };

    const auto prepare = [&](EntityId cid) -> std::optional<PreparedEndPlate> {
        const auto idx = indexOf(cid);
        if (!idx) return std::nullopt;
        return prepareEndPlateConnection(*idx);
    };
    const auto commit = [&](EntityId cid, const PreparedEndPlate& p) -> bool {
        const auto idx = indexOf(cid);
        if (!idx) return false;
        return commitEndPlateConnection(*idx, p);
    };

    const auto res = atomicRecompute<PreparedEndPlate>(affected, prepare, commit);
    if (!res.allPrepared || res.commitFailed) {
    // GERCEK ROLLBACK (P0): basarisiz islem belgeyi tutarsiz birakamaz.
    // Tabani/aktif surumleri/op'lari/redo gecmisini geri getirir.
    const bool rolled = document_.rollbackOpenRecord();
    std::wstring msg = L"Component recompute basarisiz";
    if (!res.error.empty()) {
        msg += L": ";
        msg += res.error;
    }
    msg += rolled ? L" — islem geri alindi."
                  : L" — rollback BASARISIZ (belge tutarsiz olabilir)";
    publishStatus(msg);
    appendStartupLog(L"[H-8] " + msg);
    return false;
    }
    return true;
}

void Application::rebuildBoltDisplay(const BoltGroup& bolt) {
    OccSolidStore* store = occSolidStore();
    if (!store) return;
    const auto di = document_.indexOfEntity(bolt.displayEntityId);
    if (!di) return;
    const double grip = document_.boltGripLength(bolt);
    const TopoDS_Shape assembly = mm::buildBoltGroupAssemblyShape(bolt, grip);
    if (assembly.IsNull()) return;
    putOccSolid(*di, assembly);
    auto wire = mm::shapeToWireframeWithFaces(assembly, 0.15);
    auto props = document_.models()[*di].properties();
    wire.setProperties(std::move(props));
    document_.replaceModel(*di, {std::move(wire)});
}

void Application::syncBoltGroupsForMoved(const std::vector<std::size_t>& indices,
                                         const Vec3& displacement) {
    if (std::abs(displacement.x) + std::abs(displacement.y) +
            std::abs(displacement.z) < 1e-12)
        return;
    for (const std::size_t index : indices) {
        if (index >= document_.models().size()) continue;
        const EntityId id = document_.modelId(index);
        std::optional<std::size_t> bi;
        for (std::size_t k = 0; k < document_.boltGroups().size(); ++k)
            if (document_.boltGroups()[k].displayEntityId == id) { bi = k; break; }
        if (!bi) continue;
        BoltGroup bolt = document_.boltGroups()[*bi];
        bolt.origin = bolt.origin + displacement;
        document_.setBoltGroup(*bi, std::move(bolt));
        const BoltGroup& updated = document_.boltGroups()[*bi];
        rebuildBoltDisplay(updated);
        for (const EntityId part : updated.parts) recomputeCutTarget(part);
    }
}
#endif

// --- UNIVERSAL COMPONENT (Phase P1): selection + param edit (portable) -----
// OCC-siz derlemede de link gerekir; OCC blogunun DISINDA tanimlanir.
// --- UNIVERSAL COMPONENT (Phase P1): recompute + selection --------------------

bool Application::selectedComponentInstance(ComponentInstanceRecord& out) const {
    // Secili model bir component'in SAHIP OLDUGU alt nesne (levha veya bulon
    // display) ise o instance'i dondurur.
    for (const std::size_t idx : selectedModels_) {
        if (idx >= document_.models().size()) continue;
        const EntityId id = document_.modelId(idx);
        for (const auto& rec : document_.componentInstances()) {
            if (std::find(rec.ownedPlateIds.begin(), rec.ownedPlateIds.end(), id) !=
                rec.ownedPlateIds.end()) {
                out = rec;
                return true;
            }
            for (const EntityId bg : rec.ownedBoltGroupIds) {
                const auto bi = document_.indexOfBoltGroup(bg);
                if (bi && document_.boltGroups()[*bi].displayEntityId == id) {
                    out = rec;
                    return true;
                }
            }
        }
    }
    return false;
}

std::vector<ComponentInstanceRecord> Application::selectedComponentInstances(
    const std::wstring& typeId) const {
    std::vector<ComponentInstanceRecord> out;
    const auto add = [&](const ComponentInstanceRecord& rec) {
        if (!typeId.empty() && rec.typeId != typeId) return;
        for (const auto& o : out)
            if (o.id == rec.id) return;
        out.push_back(rec);
    };
    for (const std::size_t idx : selectedModels_) {
        if (idx >= document_.models().size()) continue;
        const EntityId id = document_.modelId(idx);
        for (const auto& rec : document_.componentInstances()) {
            if (std::find(rec.ownedPlateIds.begin(), rec.ownedPlateIds.end(), id) !=
                rec.ownedPlateIds.end()) {
                add(rec);
                continue;
            }
            for (const EntityId bg : rec.ownedBoltGroupIds) {
                const auto bi = document_.indexOfBoltGroup(bg);
                if (bi && document_.boltGroups()[*bi].displayEntityId == id) {
                    add(rec);
                    break;
                }
            }
        }
    }
    return out;
}

bool Application::setSelectedComponentParams(EntityId compId,
                                             const std::vector<CompParam>& newParams) {
#ifdef MM_HAS_OCC
    const auto idx = document_.indexOfComponentInstance(compId);
    if (!idx) return false;
    const ComponentType* type =
        ComponentRegistry::instance().findType(document_.componentInstances()[*idx].typeId);
    if (!type) return false;
    // P-1/6: PAKET EKSIKSE DUZENLEME KILITLI. Kayit (params/geometri) korunur
    // ama recipe olmadigi icin uretim yapilamaz; sessiz false yerine nedenini
    // yaz (aksi halde "degerleri girdim, hicbir sey olmadi" ile karsilasilir).
    if (document_.componentInstances()[*idx].orphan) {
        solidStatusMessage_ =
            L"Paket eksik: " + document_.componentInstances()[*idx].typeId +
            L" — düzenleme kilitli (önce paketi içe aktarın)";
        updateStatus();
        return false;
    }

    // Parametreleri semaya hizala (migration), ardindan yeniden uret.
    ComponentInstanceRecord updated = document_.componentInstances()[*idx];
    // P-1/6: parametre duzenlemesi kaydi GUNCEL paket ozetine damgalar (aksi
    // halde her acilista "paket degisti" sanilip gereksiz yeniden uretim olur).
    updated.packageChecksum = type->packageChecksum;
    const ComponentInstanceRecord existing = updated;      // child/owned id tablosu
    const std::vector<CompParam> oldParams = updated.params;  // H-10: eski gap
    updated.params = alignParamsToSpecs(type->params, newParams);

    // H-10: CAP LEVHASI BOSLUGU KOLON BOYUNU DEGISTIRIR (delta = yeni - eski).
    // Fark uygulanir (mutlak degil) -> parametre 0'a donunce kolon ESKI boyuna
    // doner, tekrar tekrar kaymaz. Undo kaydi burada acilir; recompute ayni
    // kayda yazar (openOwnRecord=false) -> tek geri-alma adimi.
    bool ownsRecord = false;
    bool columnShifted = false;
    {
        const double gapOld = paramAsDouble(oldParams, L"topPlateGap", 0.0);
        const double gapNew = paramAsDouble(updated.params, L"topPlateGap", 0.0);
        if (std::abs(gapNew - gapOld) > 1e-9) {
            pushUndoSnapshot();
            ownsRecord = true;
            columnShifted = shiftColumnTopNoUndo(updated.mainPart, gapNew - gapOld);
            if (!columnShifted) {
                // Ana parca dikey degil / kati uretilemedi: bosluk uygulanmaz,
                // parametre kaydi yine de yazilir (levha kolon tepesinde kalir).
                document_.rollbackOpenRecord();
                ownsRecord = false;
                appendStartupLog(L"[H-10] cap levhasi boslugu uygulanamadi "
                                 L"(ana parca dikey profilli degil)");
            }
        }
    }

    // Guncel MemberGeometry + yeni parametrelerle generator -> plan.
    // (H-10: kolon kaydirildiktan SONRA okunur — geometri yeni tepeye gore.)
    ensureProfileCatalog();
    ComponentInput input;
    if (const auto mi = document_.indexOfEntity(updated.mainPart))
        input.main = memberGeometryFor(document_, profileCatalog_, *mi);
    else {
        if (ownsRecord) document_.rollbackOpenRecord();
        return false;
    }
    for (const EntityId sid : updated.secondaryParts) {
        if (const auto si = document_.indexOfEntity(sid))
            input.secondary.push_back(memberGeometryFor(document_, profileCatalog_, *si));
        else {
            if (ownsRecord) document_.rollbackOpenRecord();
            return false;
        }
    }
    input.params = updated.params;

    // KOPYA / ACILMIS BELGE B-REP GARANTISI (kullanici bug raporu 2026-10-28:
    // "kopyalanan componentlarda dialog parametreleri degistirildiginde
    // birlestirmede degisiklik yapmiyor"). Kopya parcalarin OCC magazasinda
    // katisi YOKTUR; materializer'in kaynak adimi store_->find(part) null
    // donunce "Weld parcasi B-Rep yok" diyip TUM degisikligi atomik geri alir
    // (parametre uygulanmis gorunur, birlesim ayni kalir). Kalici profilden
    // lazy uret (P7/P11 kurali) — uretilemeyen ilkel katilarda no-op.
    ensureCutSolid(updated.mainPart);
    for (const EntityId sid : updated.secondaryParts) ensureCutSolid(sid);

    const GenerationPlan gp = ComponentRegistry::instance().generate(updated.typeId, input);
    if (!gp.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        // P-1/5: RECIPE 'check' HATASI SESSIZ KALMAZ. Paketlerin butun
        // dogrulamalari 'check' adimlaridir ve Turkce mesajlari
        // GenerationPlan.error'dadir; eskiden bu dal sessizce false donuyordu
        // (kullanici "Uygula" der, hicbir sey olmaz, sebebi gorunmez).
        solidStatusMessage_ = type->displayName + L" — UYGULANAMADI" +
            (gp.error.empty() ? std::wstring() : (L": " + gp.error));
        updateStatus();
        invalidateCanvas();
        return false;
    }
    const ComponentPlan plan = componentPlanFromGenerationPlan(gp);
    if (!plan.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        solidStatusMessage_ = type->displayName + L" — UYGULANAMADI" +
            (plan.error.empty() ? std::wstring() : (L": " + plan.error));
        updateStatus();
        invalidateCanvas();
        return false;
    }

    ComponentMaterializer mat(document_);
    const ComponentMaterializer::Prepared prep =
        mat.prepare(plan, updated.mainPart, updated.secondaryParts);
    if (!prep.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        solidStatusMessage_ = type->displayName + L" — UYGULANAMADI" +
            (prep.error.empty() ? std::wstring() : (L": " + prep.error));
        updateStatus();
        invalidateCanvas();
        return false;
    }

    // Materializer.recompute kendi undo kaydini acar ve basarisizlikta kendini
    // geri alir — burada pushUndoSnapshot ACILMAZ (cift kayit olur).
    // H-10: kolon boyu bu metotta kaydirildiysa kayit ZATEN acik; recompute ayni
    // kayda yazar (openOwnRecord=false) ve basarisizlikta cagiran rollback eder.
    const auto res = mat.recompute(prep, existing, updated, /*openOwnRecord=*/!ownsRecord);
    if (!res.ok) {
        if (ownsRecord) document_.rollbackOpenRecord();
        // SESSIZ BASARISIZLIK YOK: nedenini durum cubuguna yaz. Kullanici aksi
        // halde "degerleri girdim, Uygula'ya bastim, birlesim degismedi" der ve
        // sebebi hicbir yerde goremez.
        solidStatusMessage_ = type->displayName + L" — UYGULANAMADI" +
            (res.error.empty() ? std::wstring() : (L": " + res.error));
        updateStatus();
        invalidateCanvas();
        return false;
    }
    if (columnShifted) {
        appendStartupLog(L"[H-10] cap levhasi boslugu: kolon ust ucu " +
                         std::to_wstring(static_cast<int>(std::lround(
                             paramAsDouble(updated.params, L"topPlateGap", 0.0) -
                             paramAsDouble(oldParams, L"topPlateGap", 0.0)))) +
                         L" mm kaydirildi");
    }

    // KAYNAK TESHISI (diyalog OK yolu): kaynak kati uretilmediyse NEDENINI
    // durum cubuguna yaz. Aksi halde kullanici "weld atmiyor" der ama sebep
    // gorunmez (sessiz basarisizlik).
    int weldOk = 0, weldBad = 0;
    std::wstring weldReason;
    for (const auto& kv : res.roleToEntity) {
        if (kv.first.rfind("weld_", 0) != 0) continue;
        const auto wi = document_.indexOfWeld(kv.second);
        if (!wi) continue;
        const Weld& w = document_.welds()[*wi];
        if (w.geometrySupported) ++weldOk;
        else {
            ++weldBad;
            if (weldReason.empty())
                weldReason = std::wstring(w.unsupportedReason.begin(),
                                          w.unsupportedReason.end());
        }
    }
    if (weldOk > 0)
        solidStatusMessage_ = type->displayName + L" — kaynak: " +
                              std::to_wstring(weldOk) + L" kati uretildi";
    else if (weldBad > 0)
        solidStatusMessage_ = type->displayName + L" — KAYNAK KATISI YOK: " +
                              (weldReason.empty() ? L"bilinmeyen neden" : weldReason);
    invalidateCanvas();
    updateStatus();
    return true;
#else
    (void)compId;
    (void)newParams;
    return false;
#endif
}

bool Application::selectedBoltProperties(double& nominalDiameter, double& holeDiameter,
                                         std::string& grade) const {
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return false;
    const EntityId id = document_.modelId(selectedModels_.front());
    for (const auto& bg : document_.boltGroups())
        if (bg.displayEntityId == id) {
            nominalDiameter = bg.params.nominalDiameter;
            holeDiameter = bg.params.holeDiameter;
            grade = bg.params.grade;
            return true;
        }
    return false;
}

void Application::setSelectedBoltProperties(double nominalDiameter, double holeDiameter,
                                            const std::string& grade) {
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return;
    const EntityId id = document_.modelId(selectedModels_.front());
    std::optional<std::size_t> bi;
    for (std::size_t k = 0; k < document_.boltGroups().size(); ++k)
        if (document_.boltGroups()[k].displayEntityId == id) { bi = k; break; }
    if (!bi) return;
    if (nominalDiameter <= 0.0 || holeDiameter <= 0.0) return;
    pushUndoSnapshot();
    BoltGroup bolt = document_.boltGroups()[*bi];
    bolt.params.nominalDiameter = nominalDiameter;
    bolt.params.holeDiameter = holeDiameter;
    bolt.params.grade = grade;
    document_.setBoltGroup(*bi, std::move(bolt));
#ifdef MM_HAS_OCC
    const BoltGroup& updated = document_.boltGroups()[*bi];
    rebuildBoltDisplay(updated);
    for (const EntityId part : updated.parts) recomputeCutTarget(part);
#endif
    updateControls();
    updateStatus();
    invalidateCanvas();
}

bool Application::selectedBoltGroup(BoltGroup& out) const {
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return false;
    const EntityId id = document_.modelId(selectedModels_.front());
    for (const auto& bg : document_.boltGroups())
        if (bg.displayEntityId == id) { out = bg; return true; }
    return false;
}

void Application::setSelectedBoltGroup(const BoltGroup& bolt) {
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return;
    const EntityId id = document_.modelId(selectedModels_.front());
    std::optional<std::size_t> bi;
    for (std::size_t k = 0; k < document_.boltGroups().size(); ++k)
        if (document_.boltGroups()[k].displayEntityId == id) { bi = k; break; }
    if (!bi) return;
    if (bolt.params.nominalDiameter <= 0.0 || bolt.params.holeDiameter <= 0.0) return;
    pushUndoSnapshot();
    BoltGroup updated = bolt;
    updated.id = document_.boltGroups()[*bi].id;             // kimlik korunur
    updated.displayEntityId = document_.boltGroups()[*bi].displayEntityId;
    document_.setBoltGroup(*bi, std::move(updated));
#ifdef MM_HAS_OCC
    const BoltGroup& ng = document_.boltGroups()[*bi];
    rebuildBoltDisplay(ng);
    for (const EntityId part : ng.parts) recomputeCutTarget(part);
#endif
    updateControls();
    updateStatus();
    invalidateCanvas();
}

bool Application::showBoltContextMenu(int x, int y) {
    constexpr int kCtxBoltCenterX = 1;
    constexpr int kCtxBoltCenterY = 2;
    const auto hit = modelIndexAt(x, y);
    if (!hit || *hit >= document_.models().size()) return false;
    const EntityId id = document_.modelId(*hit);
    std::optional<std::size_t> bi;
    for (std::size_t k = 0; k < document_.boltGroups().size(); ++k)
        if (document_.boltGroups()[k].displayEntityId == id) { bi = k; break; }
    if (!bi) return false;
    // Secimi bu bulona getir (menu hedefi + gorsel tutarlilik).
    selectedModels_.clear();
    selectedModels_.push_back(*hit);
    selectedCutModifiers_.clear();
    updateControls(); updateStatus(); invalidateCanvas();

    HMENU menu = CreatePopupMenu();
    if (!menu) return true;
    AppendMenuW(menu, MF_STRING, kCtxBoltCenterX, L"Ortala X");
    AppendMenuW(menu, MF_STRING, kCtxBoltCenterY, L"Ortala Y");
    POINT pt{x, y};
    ClientToScreen(canvas_, &pt);
    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY,
                                   pt.x, pt.y, 0, canvas_, nullptr);
    DestroyMenu(menu);
    if (cmd == kCtxBoltCenterX) centerSelectedBolt(true, false);
    else if (cmd == kCtxBoltCenterY) centerSelectedBolt(false, true);
    return true;
}

bool Application::showProfileContextMenu(int x, int y) {
    // Tek profil secili olmali (komut yok garantisi cagirandadir).
    if (selectedModels_.size() != 1) return false;
    const std::size_t sel = selectedModels_.front();
    if (sel >= document_.models().size()) return false;
    const std::string profile = document_.models()[sel].properties().profileName;
    if (profile.empty()) return false;   // profilsiz (cizgi/nokta/3D face)

    const std::vector<std::size_t> matches = document_.modelsWithSameProfile(sel);
    if (matches.empty()) return false;

    constexpr UINT kSelectSame = 1;
    HMENU menu = CreatePopupMenu();
    if (!menu) return true;
    const std::wstring header = L"Profil: " + utf8ToWide(profile);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, header.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const std::wstring label =
        L"Aynı profilleri seç (" + std::to_wstring(matches.size()) + L")";
    AppendMenuW(menu, MF_STRING, kSelectSame, label.c_str());

    POINT pt{x, y};
    ClientToScreen(canvas_, &pt);
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY,
                                    pt.x, pt.y, 0, canvas_, nullptr);
    DestroyMenu(menu);
    if (cmd == kSelectSame) selectModels(matches);
    return true;
}

bool Application::snapOverrideAvailable() const {
    // Nokta secimi (snap) asamasinda miyiz? Tasima/kopyalama ara noktasi,
    // profil ucu tasima, is duzlemi/olcum secimi ve cizim komutlari.
    if (profileGrip_) return true;
    if (workPlanePicking_) return true;
    if (drawingActive_) return true;
    return transformCommand_ != TransformCommand::None &&
           transformPhase_ != TransformPhase::Selecting;
}

void Application::showSnapOverrideMenu(int x, int y) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    constexpr UINT kBase = 0x9200;
    constexpr UINT kSnapOn = kBase + 100;
    constexpr UINT kGridOn = kBase + 101;
    constexpr UINT kAllOn = kBase + 102;
    constexpr UINT kAllOff = kBase + 103;
    constexpr UINT kContinue = kBase + 104;

    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Snap override (tikla: ac/kapat)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (std::size_t i = 0; i < snapChoices.size(); ++i) {
        const auto idx = static_cast<std::size_t>(snapChoices[i].type);
        const bool on = idx < enabledSnapTypes_.size() && enabledSnapTypes_[idx];
        AppendMenuW(menu, MF_STRING | (on ? MF_CHECKED : 0),
                    kBase + static_cast<UINT>(i), snapChoices[i].label);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (snapEnabled_ ? MF_CHECKED : 0), kSnapOn,
                L"Obje snap (F3)");
    AppendMenuW(menu, MF_STRING | (gridSnapEnabled_ ? MF_CHECKED : 0), kGridOn,
                L"Grid snap (F9)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kAllOn, L"Tumunu ac");
    AppendMenuW(menu, MF_STRING, kAllOff, L"Tumunu kapat");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kContinue, L"Devam (Enter)");

    POINT pt{x, y};
    ClientToScreen(canvas_, &pt);
    const UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                         pt.x, pt.y, 0, canvas_, nullptr);
    DestroyMenu(menu);
    if (selected == 0) return;   // menu kapandi: komut aynen devam

    if (selected == kSnapOn) {
        snapEnabled_ = !snapEnabled_;
    } else if (selected == kGridOn) {
        gridSnapEnabled_ = !gridSnapEnabled_;
    } else if (selected == kAllOn) {
        enabledSnapTypes_.fill(true);
        snapEnabled_ = true;
        gridSnapEnabled_ = true;
    } else if (selected == kAllOff) {
        enabledSnapTypes_.fill(false);
        snapEnabled_ = false;
    } else if (selected == kContinue) {
        onCharacter(L'\r');
        updateControls();
        invalidateCanvas();
        return;
    } else if (selected >= kBase && selected < kBase + snapChoices.size()) {
        toggleSnapType(snapChoices[selected - kBase].type);
    }

    // Ayni adimda kal: imlec altindaki snap'i yeni maskeyle yeniden coz.
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::centerSelectedBolt(bool centerX, bool centerY) {
    if (!(centerX || centerY)) return;
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return;
    const EntityId id = document_.modelId(selectedModels_.front());
    std::optional<std::size_t> bi;
    for (std::size_t k = 0; k < document_.boltGroups().size(); ++k)
        if (document_.boltGroups()[k].displayEntityId == id) { bi = k; break; }
    if (!bi) return;
    const BoltGroup& bg = document_.boltGroups()[*bi];
    // Bagli parcalarin birlesik sinir kutusu merkezi = "yuzey" ayak izi merkezi
    // (levha icin birebir yuzey kutusu; profil icin parca kutusu yaklasimi).
    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    bool any = false;
    for (const EntityId part : bg.parts) {
        const auto idx = document_.indexOfEntity(part);
        if (!idx || *idx >= document_.modelBounds().size()) continue;
        const auto& b = document_.modelBounds()[*idx];
        lo.x = std::min(lo.x, b.minimum.x); lo.y = std::min(lo.y, b.minimum.y);
        lo.z = std::min(lo.z, b.minimum.z);
        hi.x = std::max(hi.x, b.maximum.x); hi.y = std::max(hi.y, b.maximum.y);
        hi.z = std::max(hi.z, b.maximum.z);
        any = true;
    }
    if (!any) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Ortala: bulonun bagli parcasi yok / kutu hesaplanamadi");
        return;
    }
    const Vec3 center = (lo + hi) * 0.5;
    pushUndoSnapshot();
    BoltGroup bolt = bg;
    bolt.origin = mm::boltGroupCenteredOrigin(bolt, center, centerX, centerY);
    document_.setBoltGroup(*bi, std::move(bolt));
#ifdef MM_HAS_OCC
    const BoltGroup& updated = document_.boltGroups()[*bi];
    rebuildBoltDisplay(updated);
    for (const EntityId part : updated.parts) recomputeCutTarget(part);
#endif
    publishStatus(centerX && centerY ? L"Bulon ortalandı (X ve Y)"
                  : centerX        ? L"Bulon ortalandı (X)"
                                   : L"Bulon ortalandı (Y)");
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startTwoPointViewCommand() {
    startWorkPlaneCommand(); // ayni secim akisi: snap + track + kesik onizleme
    pointPickPurpose_ = PointPickPurpose::TwoPointView;
    updateStatus();
}

void Application::startPlanViewCommand() {
    // PLAN GORUNUSU: nokta secmeye gerek YOK — tek parametre Z kotudur.
    // Kot edit box ile alinir (0/negatif olabilir); iptal = komut baslamaz.
    if (!twoPointViewCallback_) { MessageBeep(MB_ICONWARNING); return; }
    // Yarim kalmis nokta secimi varsa temizle (aksi halde arka planda kalir).
    if (workPlanePicking_) cancelWorkPlaneCommand();
    const auto level = requestLevelParameter(L"Plan görünüşü Z kotu (mm)", L"0");
    if (!level) { // iptal veya gecersiz
        publishStatus(L"Plan görünüşü: geçerli bir Z kotu girilmedi");
        return;
    }
    const auto view = viewFromPlanLevel(*level);
    if (!view) { MessageBeep(MB_ICONWARNING); return; }
    twoPointViewCallback_(*view);
}

void Application::startThreePointViewCommand() {
    // 3 NOKTALI GORUNUS: origin + X + Y (snap/track aktif). Ayni secim akisi;
    // ucuncu noktada ViewDefinition uretilir, yeni MDI penceresi acilir.
    if (!twoPointViewCallback_) { MessageBeep(MB_ICONWARNING); return; }
    startWorkPlaneCommand(); // ayni secim akisi: snap + track + kesik onizleme
    pointPickPurpose_ = PointPickPurpose::ThreePointView;
    updateStatus();
}

void Application::startViewOnWorkPlaneCommand() {
    // CALISMA DUZLEMINDE GORUNUS (yeni pencere): secim yok, mevcut work plane
    // dogrudan gorunus duzlemidir.
    if (!twoPointViewCallback_) { MessageBeep(MB_ICONWARNING); return; }
    if (workPlanePicking_) cancelWorkPlaneCommand();
    const Ucs ucs = Ucs::fromWorkPlane(workPlane_);
    const UcsView basis = viewFromUcs(ucs);
    ViewDefinition view;
    view.origin = workPlane_.origin;
    view.right = basis.right;
    view.up = basis.up;
    view.normal = basis.normal;
    view.length = 0.0;
    view.depthFront = kDefaultViewDepth;
    view.depthBack = kDefaultViewDepth;
    twoPointViewCallback_(view);
}

// Secili TEK parcanin (profil uyesi) eksen cercevesini ve eksen orijinini
// dondurur. Secim tam olarak bir profil uyesi degilse nullopt.
std::optional<Ucs> Application::selectedPartFrame(Vec3& axisOrigin) const {
    if (selectedModels_.size() != 1) return std::nullopt;
    const std::size_t index = selectedModels_.front();
    if (index >= document_.models().size()) return std::nullopt;
    const auto& model = document_.models()[index];
    const EntityProperties& props = model.properties();
    if (props.profileName.empty()) return std::nullopt; // parca degil (cizgi vb.)
    const Vec3 from{props.axisFromX, props.axisFromY, props.axisFromZ};
    const Vec3 to{props.axisToX, props.axisToY, props.axisToZ};
    const Vec3 axis{to.x - from.x, to.y - from.y, to.z - from.z};
    if (!(std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z) > 1e-9))
        return std::nullopt; // ekseni tanimsiz
    axisOrigin = from;
    const Vec3 refNormal{props.sectionNormalX, props.sectionNormalY, props.sectionNormalZ};
    return Ucs::fromPartFrame(from, axis, refNormal);
}

void Application::startPartPlaneViewCommand(PartPlane plane) {
    if (!twoPointViewCallback_) { MessageBeep(MB_ICONWARNING); return; }
    if (workPlanePicking_) cancelWorkPlaneCommand();
    Vec3 origin{};
    const auto frame = selectedPartFrame(origin);
    if (!frame) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Parça görünüşü: tam olarak bir profil üyesi seçin");
        return;
    }
    twoPointViewCallback_(viewFromPartPlane(*frame, plane, origin));
}

void Application::startPartDefaultViewsCommand() {
    if (!twoPointViewCallback_) { MessageBeep(MB_ICONWARNING); return; }
    if (workPlanePicking_) cancelWorkPlaneCommand();
    Vec3 origin{};
    const auto frame = selectedPartFrame(origin);
    if (!frame) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Parça görünüşleri: tam olarak bir profil üyesi seçin");
        return;
    }
    // Tekla "default views of part": front, top, end (3B ana pencerede zaten
    // parcaya sigdirilir).
    twoPointViewCallback_(viewFromPartPlane(*frame, PartPlane::Front, origin));
    twoPointViewCallback_(viewFromPartPlane(*frame, PartPlane::Top, origin));
    twoPointViewCallback_(viewFromPartPlane(*frame, PartPlane::End, origin));
}

void Application::startPart3DViewCommand() {
    // 3B GORUNUMDE PARCAYA SIGDIR: secili parcanin sinir kutusuna 3B kamerayi
    // sigdirir (yeni pencere DEGIL — Tekla'daki "3D view of part" davranisinin
    // karsiligi; parca ana 3B gorunumde ortalanir).
    if (selectedModels_.size() != 1) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Parça 3B: tam olarak bir parça seçin");
        return;
    }
    const std::size_t index = selectedModels_.front();
    const auto bounds = document_.modelBounds();
    if (index >= bounds.size()) return;
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    RECT client{}; GetClientRect(canvas_, &client);
    if (viewRotationLocked()) { // gorunus penceresi: aktiflestirmeden sigdir
        fitViewport(canvas_);
        return;
    }
    camera_.setView(StandardView::Isometric);
    camera_.fit3D(bounds[index].minimum, bounds[index].maximum,
                  std::max(1L, client.right), std::max(1L, client.bottom), 50.0);
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::startGridViewsCommand() {
    if (!twoPointViewCallback_) { MessageBeep(MB_ICONWARNING); return; }
    if (workPlanePicking_) cancelWorkPlaneCommand();
    const auto& grids = document_.grids();
    if (grids.empty()) {
        MessageBeep(MB_ICONWARNING);
        publishStatus(L"Grid görünüşleri: modelde yapı gridi yok");
        return;
    }
    std::size_t count = 0;
    for (const auto& grid : grids) {
        for (const ViewDefinition& view : viewsAlongGridLines(grid)) {
            twoPointViewCallback_(view);
            ++count;
        }
    }
    publishStatus(L"Grid görünüşleri: " + std::to_wstring(count) + L" pencere açıldı");
}

void Application::startRotateCenterCommand() {
    // Gorunus penceresinde yon sabit (kilitli): R = YENIDEN SIGDIR (eski tus
    // dalinin davranisi; UI-2'de tus dali kalktigi icin komut govdesine
    // tasindi — davranis degismedi).
    if (viewRotationLocked()) {
        resetView();
        return;
    }
    // Nokta secme akisini paylas (snap + track + Esc/sag tik iptal aynen
    // calisir); tek nokta yeter, bu yuzden lastik onizleme gorunmez
    // (workPlanePoints_ bos kalir).
    startWorkPlaneCommand();
    pointPickPurpose_ = PointPickPurpose::RotateCenter;
    updateStatus();
}

void Application::clearRotateCenter() {
    camera_.clearOrbitPivot();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::resetView() {
    // TEK KAYNAK: eskiden R tusunun yaptigi is. Gorunus penceresinde yon
    // kilitli oldugu icin yalnizca yeniden sigdirilir.
    if (viewRotationLocked()) {
        fitViewport(canvas_);
    } else if (mode_ == EditMode::View3D) {
        camera_.reset();
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::cancelWorkPlaneCommand() {
    workPlanePicking_ = false;
    pointPickPurpose_ = PointPickPurpose::WorkPlane;
    workPlanePoints_.clear();
    workPlanePreview_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    hover_.reset();
    clearTemporaryTracking();
}

void Application::resetWorkPlane() {
    cancelWorkPlaneCommand();
    workPlane_ = WorkPlane::world();
    hover_.reset();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

// --- P1 UCS/VIEW (UI baglantisi) -------------------------------------------

void Application::setViewToWorkPlane() {
    // Gorunus penceresi: yon iki noktayla tanimli — yalniz yeniden sigdir.
    if (viewRotationLocked()) {
        fitViewport(canvas_);
        publishStatus(L"Görünüş yönü iki noktayla tanımlı — sığdırıldı");
        return;
    }
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    profileGrip_.reset();
    hover_.reset();
    const Ucs ucs = Ucs::fromWorkPlane(workPlane_);
    const UcsView view = viewFromUcs(ucs);
    camera_.setViewBasis(view.right, view.up, camera_.center3D());
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    ensureSpaceMouseStarted();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::setGlobalWorkPlane(int which) {
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    profileGrip_.reset();
    hover_.reset();
    const Vec3 origin = workPlane_.origin;
    switch (which) {
    case 1: workPlane_ = Ucs::planeXZ(origin).toWorkPlane(); break;
    case 2: workPlane_ = Ucs::planeYZ(origin).toWorkPlane(); break;
    default: workPlane_ = Ucs::planeXY(origin).toWorkPlane(); break;
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

bool Application::saveNamedView(const std::wstring& name) {
    if (name.empty()) return false;
    const auto R = camera_.rotationMatrix(); // row-major world->camera
    Ucs ucs;
    ucs.origin = camera_.center3D();
    ucs.xAxis = {R[0], R[1], R[2]}; // ekran saga (dunya)
    ucs.yAxis = {R[3], R[4], R[5]}; // ekran yukari (dunya)
    ucs.zAxis = {R[6], R[7], R[8]}; // izleyiciye dogru (dunya)
    NamedView view;
    view.name = name;
    view.ucs = ucs;
    view.origin = ucs.origin;
    return namedViews_.add(std::move(view));
}

bool Application::applyNamedView(const std::wstring& name) {
    const NamedView* view = namedViews_.find(name);
    if (!view) return false;
    // Gorunus penceresi: yon iki noktayla tanimli — yalniz yeniden sigdir.
    if (viewRotationLocked()) {
        fitViewport(canvas_);
        publishStatus(L"Görünüş yönü iki noktayla tanımlı — sığdırıldı");
        return true;
    }
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    cancelDrawing();
    profileGrip_.reset();
    hover_.reset();
    const UcsView basis = viewFromUcs(view->ucs);
    camera_.setViewBasis(basis.right, basis.up, view->origin);
    mode_ = EditMode::View3D;
    drawingActive_ = false;
    ensureSpaceMouseStarted();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    return true;
}

std::vector<std::wstring> Application::namedViewNames() const {
    return namedViews_.names();
}

bool Application::removeNamedView(const std::wstring& name) {
    return namedViews_.remove(name);
}

// --- PARAMETRE GIRISI (edit box) -------------------------------------------
// Parametreli komutlar sayisal degeri Qt QInputDialog (edit box) ile ister.

std::optional<double> Application::requestDoubleParameter(const std::wstring& prompt,
                                                         const std::wstring& initial) {
    if (!parameterRequest_) return std::nullopt;
    std::wstring out = initial;
    if (!parameterRequest_(prompt, initial, out)) return std::nullopt; // iptal
    try {
        std::size_t used{};
        const double value = std::stod(out, &used);
        if (used != out.size() || !std::isfinite(value) || value <= 0.0) return std::nullopt;
        return value;
    } catch (...) { return std::nullopt; }
}

std::optional<std::size_t> Application::requestCountParameter(const std::wstring& prompt,
                                                              const std::wstring& initial) {
    if (!parameterRequest_) return std::nullopt;
    std::wstring out = initial;
    if (!parameterRequest_(prompt, initial, out)) return std::nullopt; // iptal
    try {
        std::size_t used{};
        const long value = std::stol(out, &used);
        if (used != out.size() || value < 2 || value > 1000) return std::nullopt;
        return static_cast<std::size_t>(value);
    } catch (...) { return std::nullopt; }
}

std::optional<double> Application::requestLevelParameter(const std::wstring& prompt,
                                                        const std::wstring& initial) {
    if (!parameterRequest_) return std::nullopt;
    std::wstring out = initial;
    if (!parameterRequest_(prompt, initial, out)) return std::nullopt; // iptal
    try {
        std::size_t used{};
        const double value = std::stod(out, &used);
        // Kot 0 ya da NEGATIF olabilir; yalniz sonlu olmasi sart.
        if (used != out.size() || !std::isfinite(value)) return std::nullopt;
        return value;
    } catch (...) { return std::nullopt; }
}

void Application::activateDivide() {
    // 1-NOKTA MODU: iki point objesi seciliyse nokta sayisi sormadan araca gec;
    // tek tik secili iki noktanin ortasina nokta koyar (commitPoint 1-nokta modu).
    // Degilse klasik 2-tik bolme icin sayi sor.
    if (!selectedTwoPointMidpoint()) {
        const auto count = requestCountParameter(L"Nokta sayısı (2-1000)",
                                                 std::to_wstring(divideCount_));
        if (!count) return; // iptal
        divideCount_ = *count;
    }
    selectTool(DrawTool::Divide);
}

std::optional<Vec3> Application::selectedTwoPointMidpoint() const {
    std::vector<Vec3> pts;
    pts.reserve(2);
    for (const std::size_t i : selectedModels_) {
        if (i >= document_.models().size()) continue;
        const auto& m = document_.models()[i];
        if (!m.isPointEntity() || m.vertices().empty()) continue;
        pts.push_back(m.vertices()[0]);
        if (pts.size() > 2) return std::nullopt; // ikiden fazla nokta secili
    }
    if (pts.size() != 2) return std::nullopt;
    return Vec3{(pts[0].x + pts[1].x) * 0.5,
                (pts[0].y + pts[1].y) * 0.5,
                (pts[0].z + pts[1].z) * 0.5};
}

void Application::commitWorkPlanePoint(const Vec3& point) {
    if (pointPickPurpose_ == PointPickPurpose::RotateCenter) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        // Ekran donus merkezi: pivot DUNYA noktasi olarak saklanir, goruntu
        // ZIPLAMAZ (kamera pivot etrafinda doner, pivot pikselde sabit kalir).
        camera_.setOrbitPivot(point);
        cancelWorkPlaneCommand();
        updateControls();
        updateStatus();   // durum cubugu "DÖNÜŞ MERKEZİ — Ctrl+sol tuş" yazar
        invalidateCanvas();
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::TwoPointView) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        workPlanePoints_.push_back(point);
        if (workPlanePoints_.size() < 2) return;
        const auto view = viewFromTwoPoints(workPlanePoints_[0], workPlanePoints_[1]);
        if (!view) {
            // Ayni nokta / dusey cift: yon tanimsiz -> 2. noktayi yeniden iste.
            workPlanePoints_.pop_back();
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Görünüş: iki nokta XY düzleminde farklı olmalı — 2. noktayı yeniden seçin");
            return;
        }
        // TEKLA AKISI: iki nokta tamam, simdi BAKIS YONU secilir. P1-P2
        // cizgisi ekran-saga dogru sabitlenir (right); izleyici ya +normal ya
        // -normal tarafinda olur. Imlec cizginin hangi tarafindaysa normal o
        // tarafa cevrilir (ok onizlemesi); tik yonu onaylar.
        pointPickPurpose_ = PointPickPurpose::TwoPointViewDirection;
        twoPointViewNormal_ = view->normal;
        updateStatus();
        invalidateCanvas();
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::TwoPointViewDirection) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        // Tik noktasi hangi taraftaysa normal oraya cevrilir; sonra view
        // uretilir ve iki noktali gorunum penceresi acilir. Normal, bakis
        // yonudur; diger taraf secildiyse gorunum AYNALANIR (Tekla davranisi:
        // duzlemin arkasindan bakinca sag/sol yer degistirir). Tutarlilik icin
        // normal = right x up korunur -> right da terslenir.
        const auto base = viewFromTwoPoints(workPlanePoints_[0], workPlanePoints_[1]);
        if (!base) {
            cancelWorkPlaneCommand();
            return;
        }
        ViewDefinition view = *base;
        view.normal = twoPointViewNormal_;
        const bool flipped = view.normal.x * base->normal.x + view.normal.y * base->normal.y +
                                 view.normal.z * base->normal.z < 0.0;
        if (flipped) {
            view.right = {-view.right.x, -view.right.y, -view.right.z};
        }
        cancelWorkPlaneCommand();
        if (twoPointViewCallback_) twoPointViewCallback_(view);
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::ThreePointView) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        workPlanePoints_.push_back(point);
        if (workPlanePoints_.size() < 3) return;
        // Origin + X + Y -> Ucs -> ViewDefinition -> yeni MDI penceresi.
        const auto ucs = Ucs::fromThreePoints(workPlanePoints_[0], workPlanePoints_[1],
                                              workPlanePoints_[2]);
        if (!ucs) {
            workPlanePoints_.pop_back();
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"3 noktalı görünüş: noktalar doğrusal/çakışık — 3. noktayı yeniden seçin");
            return;
        }
        const UcsView basis = viewFromUcs(*ucs);
        ViewDefinition view;
        view.origin = workPlanePoints_[0];
        view.right = basis.right;
        view.up = basis.up;
        view.normal = basis.normal;
        view.length = 0.0;
        view.depthFront = kDefaultViewDepth;
        view.depthBack = kDefaultViewDepth;
        cancelWorkPlaneCommand();
        if (twoPointViewCallback_) twoPointViewCallback_(view);
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::ConstructionPlane) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        workPlanePoints_.push_back(point);
        if (workPlanePoints_.size() < 3) return;
        const auto plane = WorkPlane::fromThreePoints(workPlanePoints_[0], workPlanePoints_[1],
                                                      workPlanePoints_[2]);
        if (!plane) {
            workPlanePoints_.pop_back();
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Konstrüksiyon düzlemi: noktalar doğrusal/çakışık — 3. noktayı yeniden seçin");
            return;
        }
        // Tek undo adimi: duzlem eklenir; is-duzlemi (workPlane_) DEGISMEZ.
        pushUndoSnapshot();
        document_.addConstructionPlane(*plane, kDefaultConstructionPlaneSize);
        cancelWorkPlaneCommand();
        updateHover(cursorScreen_.x, cursorScreen_.y);
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::ConstructionPlaneTwoPoints) {
        // 2 nokta + ucuncu nokta = CALISMA DUZLEMININ Z EKSENI. Sonuc duzlem
        // iki noktadan gecer ve is-duzlemine DIK durur (normal = u x workPlaneZ).
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        workPlanePoints_.push_back(point);
        if (workPlanePoints_.size() < 2) return;
        const Vec3 third = workPlanePoints_[0] + workPlane_.normal;
        const auto plane = WorkPlane::fromThreePoints(workPlanePoints_[0], workPlanePoints_[1],
                                                      third);
        if (!plane) {
            workPlanePoints_.pop_back();
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Konstrüksiyon düzlemi (2 nokta): noktalar çakışık veya çizgi çalışma düzleminin Z'sine paralel — 2. noktayı yeniden seçin");
            return;
        }
        // Tek undo adimi: duzlem eklenir; is-duzlemi (workPlane_) DEGISMEZ.
        pushUndoSnapshot();
        document_.addConstructionPlane(*plane, kDefaultConstructionPlaneSize);
        cancelWorkPlaneCommand();
        updateHover(cursorScreen_.x, cursorScreen_.y);
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::WorkPlaneOnePoint) {
        // TEKLA "1 nokta": duzlem yonelimini korur, origin tiklanan noktaya.
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        workPlane_.origin = point;
        cancelWorkPlaneCommand();
        updateHover(cursorScreen_.x, cursorScreen_.y);
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    if (pointPickPurpose_ == PointPickPurpose::WorkPlaneTwoPoints) {
        // TEKLA "2 nokta": origin + X yonu; Y onceki duzlemin Y'si kalir.
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        workPlanePoints_.push_back(point);
        if (workPlanePoints_.size() < 2) return;
        const auto ucs = Ucs::fromOriginAndXKeepY(workPlanePoints_[0], workPlanePoints_[1],
                                                  workPlane_.v);
        if (!ucs) {
            workPlanePoints_.pop_back();
            MessageBeep(MB_ICONWARNING);
            publishStatus(L"Çalışma düzlemi (2 nokta): noktalar çakışık — 2. noktayı yeniden seçin");
            return;
        }
        workPlane_ = ucs->toWorkPlane();
        cancelWorkPlaneCommand();
        updateHover(cursorScreen_.x, cursorScreen_.y);
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    workPlanePoints_.push_back(point);
    if (workPlanePoints_.size() < 3) return;
    if (const auto plane = WorkPlane::fromThreePoints(workPlanePoints_[0], workPlanePoints_[1],
                                                       workPlanePoints_[2])) {
        workPlane_ = *plane;
        cancelWorkPlaneCommand();
    } else {
        workPlanePoints_.pop_back();
        MessageBeep(MB_ICONWARNING);
    }
}

void Application::cancelTransformCommand() {
    const bool wasCopy = isCopyTransform(transformCommand_);
    transformCommand_ = TransformCommand::None;
    transformPhase_ = TransformPhase::Selecting;
    linearPickMode_ = false;   // iki-nokta modu yalniz aktif komut boyunca
    linearDeltaFromPick_ = false;
    trimSolidPhase_ = 0;
    trimSolidIndex_ = 0;
    selectedModels_.clear();
    // KOPYADAN SONRA SECIM KOPYALARA GECER (kullanici geri bildirimi: "kopyalama
    // yapildiginda kopya kaynagi elemanlar yesil kaliyor"). Kaynak yesil kalmak
    // yerine uretilen kopyalar secili olur; boylece devam eden islem kopyalar
    // uzerinde calisir ve hangi nesnelerin yeni oldugu gorunur.
    if (wasCopy && !pendingCopySelection_.empty()) {
        for (const std::size_t index : pendingCopySelection_)
            if (index < document_.models().size()) selectedModels_.push_back(index);
    }
    pendingCopySelection_.clear();
    selectionFirstCorner_.reset();
    transformBase_.reset();
    offsetDistance_.reset();
    filletFirstPick_.reset();
    arrayItemCount_.reset();
    modifierBoundaries_.clear();
    input_.clear();
    drawingActive_ = false;
    clearTemporaryTracking();
    SetCursor(currentCanvasCursor());
}

bool Application::toggleModelSelection(int x, int y) {
    // KESME NESNELERI SECIMI (P5): kesme modifier'i modelin USTUNDE cizilir,
    // once o denenir. Isabet varsa (bos modda) model secimi temizlenir ve
    // modifier toggle'lanir; model isabetinde kesme secimi temizlenir.
    std::optional<std::size_t> cutHit;
    if (mode_ == EditMode::Draw2D) {
        cutHit = hitTestCutModifier2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
    } else {
        RECT client{}; GetClientRect(canvas_, &client);
        cutHit = hitTestCutModifier3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                                      std::max(1L, client.right), std::max(1L, client.bottom), 10.0);
    }
    if (cutHit && transformCommand_ == TransformCommand::None) {
        selectedModels_.clear();
        selectionFirstCorner_.reset();
        const auto existing = std::find(selectedCutModifiers_.begin(), selectedCutModifiers_.end(), *cutHit);
        if (existing == selectedCutModifiers_.end()) selectedCutModifiers_.push_back(*cutHit);
        else selectedCutModifiers_.erase(existing);
        return true;
    }
    // COMPONENT SIMGESI: buyuk isaret normal model hit'ten once denenir.
    if (const auto glyph = componentGlyphModelAt(x, y)) {
        selectedCutModifiers_.clear();
        if (transformCommand_ == TransformCommand::Offset) {
            selectedModels_.assign(1, *glyph);
            selectionFirstCorner_.reset();
            return true;
        }
        const auto existing = std::find(selectedModels_.begin(), selectedModels_.end(), *glyph);
        if (existing == selectedModels_.end()) selectedModels_.push_back(*glyph);
        else selectedModels_.erase(existing);
        return true;
    }
    std::optional<std::size_t> hit;
    if (mode_ == EditMode::Draw2D) {
        hit = hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
    } else {
        RECT client{}; GetClientRect(canvas_, &client);
        hit = hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                             std::max(1L, client.right), std::max(1L, client.bottom), 10.0);
    }
    if (!hit) return false;
    // Model secildi: kesme modifier secimi temizlenir (iki secim ayri).
    selectedCutModifiers_.clear();
    if (transformCommand_ == TransformCommand::Offset) {
        selectedModels_.assign(1, *hit);
        selectionFirstCorner_.reset();
        return true;
    }
    const auto existing = std::find(selectedModels_.begin(), selectedModels_.end(), *hit);
    if (existing == selectedModels_.end()) selectedModels_.push_back(*hit);
    else selectedModels_.erase(existing);
    return true;
}

void Application::refreshHoverCandidate(int x, int y) {
    // Yalniz VERB-NOUN KESME bekleme modunda hover vurgusu; bos (gezinme)
    // modda vurgu yok (kullanici istegi).
    hoverModel_.reset();
    hoverCutModifier_.reset();
    hoverFaceModel_.reset();
    hoverFaceIndices_.clear();
    // WORK PLANE YUZ ARACI: imlecin altindaki yuzu vurgula + aday duzlemi
    // yesil hayalet olarak onizle (Tekla "work plane tool" hover onizlemesi).
    if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::WorkPlaneFace) {
        const auto faceHit = pickSceneFaceAt(x, y);
        if (faceHit) {
            hoverFaceModel_ = faceHit->model;
            if (faceHit->hit.faceIndex != std::size_t(-1))
                hoverFaceIndices_ = planarFaceTriangleGroup(
                    document_.models()[faceHit->model], faceHit->hit.faceIndex);
            Vec3 memberAxis{1.0, 0.0, 0.0};
            if (faceHit->model < document_.models().size()) {
                const auto& props = document_.models()[faceHit->model].properties();
                memberAxis = Vec3{props.axisToX - props.axisFromX,
                                  props.axisToY - props.axisFromY,
                                  props.axisToZ - props.axisFromZ};
            }
            workPlanePreview_ = Ucs::fromFaceAndMemberAxis(
                faceHit->hit.point, faceHit->hit.normal, memberAxis).toWorkPlane();
        } else {
            workPlanePreview_.reset();
        }
        return;
    }
    // YUZEYE GORE GORUNUS: ayni yuz vurgusu, farkli sonuc (UCS degil, gorunus).
    if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::ViewToSurface) {
        const auto faceHit = pickSceneFaceAt(x, y);
        if (faceHit) {
            hoverFaceModel_ = faceHit->model;
            if (faceHit->hit.faceIndex != std::size_t(-1))
                hoverFaceIndices_ = planarFaceTriangleGroup(
                    document_.models()[faceHit->model], faceHit->hit.faceIndex);
        }
        return;
    }
    workPlanePreview_.reset();
    if (!pendingCutKind_ && !pendingBolt_ && !pendingFinPlate_ && !componentCommandActive()) return;
    // VERB-NOUN BOLT beklemede: yalnizca normal parcalar (konstrüksiyon
    // olmayan) vurgulanir. Tam 2 parca seciliyse YUZ secim adimidir: imlecin
    // altindaki yuz raycast ile bulunup vurgulanir (tiklaninca secilen yuz).
    if (pendingBolt_) {
        if (pendingBoltParts_.size() >= 2) {
            const auto faceHit = pendingBoltFaceHit(x, y);
            if (faceHit) {
                hoverFaceModel_ = faceHit->model;
                hoverFaceIndices_ = planarFaceTriangleGroup(
                    document_.models()[faceHit->model], faceHit->hit.faceIndex);
            }
            return;
        }
        const auto matchesRequired = [&](std::size_t index) {
            if (index >= document_.models().size()) return false;
            return document_.models()[index].constructionKind() == ConstructionKind::None;
        };
        std::optional<std::size_t> hit;
        if (mode_ == EditMode::Draw2D)
            hit = hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
        else {
            RECT client{}; GetClientRect(canvas_, &client);
            hit = hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_,
                                 camera_, std::max(1L, client.right), std::max(1L, client.bottom),
                                 10.0);
        }
        if (hit && matchesRequired(*hit)) hoverModel_ = hit;
        return;
    }
    // VERB-NOUN FIN PLATE / GENERIC CATALOG beklemede: main/secondary icin
    // yalnizca normal parcalar (konstrüksiyon olmayan) vurgulanir — Bolt'un
    // parca-secim faziyla ayni kural.
    if (pendingFinPlate_ || componentCommandActive()) {
        const auto matchesRequired = [&](std::size_t index) {
            if (index >= document_.models().size()) return false;
            return document_.models()[index].constructionKind() == ConstructionKind::None;
        };
        std::optional<std::size_t> hit;
        if (mode_ == EditMode::Draw2D)
            hit = hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
        else {
            RECT client{}; GetClientRect(canvas_, &client);
            hit = hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_,
                                 camera_, std::max(1L, client.right), std::max(1L, client.bottom),
                                 10.0);
        }
        if (hit && matchesRequired(*hit)) hoverModel_ = hit;
        return;
    }
    // VERB-NOUN KESME beklemede: yalnizca gerekli tur vurgulanir. P12 (coklu
    // hedef): once profiller (en az biri gerekli), sonra duzlem; ikisi de
    // tamamlaninca vurgu yok (hazir). Kesme modifier'lari bu modda vurgulanmaz.
    const bool needProfiles = pendingCutTargets_.empty();
    const bool needPlane = !pendingCutPlane_.has_value();
    if (!needProfiles && !needPlane) return;
    const auto matchesRequired = [&](std::size_t index) {
        if (index >= document_.models().size()) return false;
        const auto& m = document_.models()[index];
        if (needProfiles)
            return m.constructionKind() == ConstructionKind::None &&
                   !m.properties().profileName.empty();
        return m.constructionKind() == ConstructionKind::Plane;
    };
    std::optional<std::size_t> hit;
    if (mode_ == EditMode::Draw2D)
        hit = hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
    else {
        RECT client{}; GetClientRect(canvas_, &client);
        hit = hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_,
                             camera_, std::max(1L, client.right), std::max(1L, client.bottom),
                             10.0);
    }
    if (hit && matchesRequired(*hit)) hoverModel_ = hit;
}

void Application::deleteSelectedCutModifiers() {
    if (selectedCutModifiers_.empty()) return;
    pushUndoSnapshot();
    // Indeksler AZALAN sirada silinir (onceki silme sonraki indeksleri kaydirmasin).
    std::sort(selectedCutModifiers_.begin(), selectedCutModifiers_.end(), std::greater<std::size_t>());
    std::vector<EntityId> targets;
    for (const std::size_t ci : selectedCutModifiers_) {
        if (ci < document_.cutModifiers().size()) {
            targets.push_back(document_.cutModifiers()[ci].target);
            document_.removeCutModifier(ci);
        }
    }
    selectedCutModifiers_.clear();
#ifdef MM_HAS_OCC
    // Hedefleri KALAN modifier'larla yeniden hesapla (silinen kesme geri alinir).
    for (const EntityId target : targets) recomputeCutTarget(target);
#endif
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateStatus();
    invalidateCanvas();
}

std::optional<std::size_t> Application::hitTestCutModifierAt(int x, int y) const {
    // Kesme modifier'i isabet testi icin 2B/3B ortak yol (P8 Alt+sol tik +
    // P5 secim/hint ile ayni esikler).
    if (mode_ == EditMode::Draw2D)
        return hitTestCutModifier2D(screenTo2D(x, y), document_,
                                    10.0 / (60.0 * camera_.zoom()), true);
    RECT client{};
    GetClientRect(canvas_, &client);
    return hitTestCutModifier3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                                std::max(1L, client.right), std::max(1L, client.bottom), 10.0, true);
}

void Application::flipCutDirection(std::size_t index) {
    // P8: kesme nesnesi uzerinde Alt+sol tik -> yonu tersine cevir.
    if (index >= document_.cutModifiers().size()) return;
    CutModifier mod = document_.cutModifiers()[index];
    switch (mod.kind) {
    case CutKind::PlaneCut:
    case CutKind::Fitting:
    case CutKind::LineCut:
        mod.invertSide = !mod.invertSide;
        break;
    default:  // PolygonCut / BooleanCut: yonsuz through-cut / boolean.
        MessageBeep(MB_ICONINFORMATION);
        publishStatus(L"Bu kesme türünün yönü yok (through-cut / boolean)");
        return;
    }
    pushUndoSnapshot();
    document_.setCutModifier(index, mod);
#ifdef MM_HAS_OCC
    recomputeCutTarget(mod.target);
#endif
    publishStatus(L"Kesme yönü tersine çevrildi");
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::completeWindowSelection(int x, int y) {
    if (!selectionFirstCorner_) return;
    const POINT first = *selectionFirstCorner_;
    selectionFirstCorner_.reset();
    if (first.x == x || first.y == y) return;
    const bool crossing = x < first.x;
    std::vector<std::size_t> hits;
    if (mode_ == EditMode::Draw2D) {
        hits = selectModelsInRect2D(screenTo2D(first.x, first.y), screenTo2D(x, y), document_, crossing);
    } else {
        RECT client{}; GetClientRect(canvas_, &client);
        hits = selectModelsInRect3D({static_cast<double>(first.x), static_cast<double>(first.y)},
                                    {static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                                    std::max(1L, client.right), std::max(1L, client.bottom), crossing);
    }
    for (const auto index : hits) {
        if (std::find(selectedModels_.begin(), selectedModels_.end(), index) == selectedModels_.end())
            selectedModels_.push_back(index);
    }
}

std::optional<std::size_t> Application::solidTrimTargetAt(int x, int y) const {
    // Yalniz kati modeller (yuzu olanlar) icin isabet testi: kesim cizgisi
    // katinin ustunde duruyorsa bile kati oncelikli secilir.
    std::vector<std::size_t> solids;
    for (std::size_t i = 0; i < document_.models().size(); ++i)
        if (!document_.models()[i].faces().empty()) solids.push_back(i);
    if (solids.empty()) return std::nullopt;
    if (mode_ == EditMode::Draw2D)
        return hitTestModelCandidates2D(screenTo2D(x, y), document_,
                                        10.0 / (60.0 * camera_.zoom()), solids);
    RECT viewport{};
    GetClientRect(canvas_, &viewport);
    return hitTestModelCandidates3D({static_cast<double>(x), static_cast<double>(y)}, document_,
                                    camera_, std::max(1L, viewport.right),
                                    std::max(1L, viewport.bottom), 10.0, solids);
}

std::optional<std::size_t> Application::trimLineTargetAt(int x, int y) const {
    // Kesim cizgisi secimi: yalniz yuzsuz (cizgi/egri) modeller — katinin
    // dolgulu yuzu cizginin uzerindeyse bile cizgiyi calamasin.
    std::vector<std::size_t> lines;
    for (std::size_t i = 0; i < document_.models().size(); ++i)
        if (document_.models()[i].faces().empty() &&
            document_.models()[i].properties().profileName.empty())
            lines.push_back(i);
    if (lines.empty()) return std::nullopt;
    if (mode_ == EditMode::Draw2D)
        return hitTestModelCandidates2D(screenTo2D(x, y), document_,
                                        10.0 / (60.0 * camera_.zoom()), lines);
    RECT viewport{};
    GetClientRect(canvas_, &viewport);
    return hitTestModelCandidates3D({static_cast<double>(x), static_cast<double>(y)}, document_,
                                    camera_, std::max(1L, viewport.right),
                                    std::max(1L, viewport.bottom), 10.0, lines);
}

#ifdef MM_HAS_OCC
void Application::performSolidTrimByLine(std::size_t lineIndex) {
    if (lineIndex >= document_.models().size()) return;
    const auto& cutLine = document_.models()[lineIndex];
    if (cutLine.vertices().size() != 2) return;
    const Vec3 a = cutLine.vertices()[0];
    const Vec3 b = cutLine.vertices()[1];
    Vec3 direction{b.x - a.x, b.y - a.y, b.z - a.z};
    const double length = std::sqrt(direction.x * direction.x +
                                    direction.y * direction.y +
                                    direction.z * direction.z);
    if (length <= 1e-9) return;
    direction = {direction.x / length, direction.y / length, direction.z / length};
    const Vec3& n = workPlane_.normal;
    Vec3 planeNormal{direction.y * n.z - direction.z * n.y,
                     direction.z * n.x - direction.x * n.z,
                     direction.x * n.y - direction.y * n.x};
    const double normalLength = std::sqrt(planeNormal.x * planeNormal.x +
                                          planeNormal.y * planeNormal.y +
                                          planeNormal.z * planeNormal.z);
    if (normalLength <= 1e-9) return;
    planeNormal = {planeNormal.x / normalLength, planeNormal.y / normalLength,
                   planeNormal.z / normalLength};
    trimPlanePoint_ = a;
    trimPlaneNormal_ = planeNormal;
    const auto& solidModel = document_.models()[trimSolidIndex_];
    Vec3 center{0.0, 0.0, 0.0};
    for (const auto& vertex : solidModel.vertices()) {
        center.x += vertex.x;
        center.y += vertex.y;
        center.z += vertex.z;
    }
    const double count =
        static_cast<double>(std::max<std::size_t>(1, solidModel.vertices().size()));
    center = {center.x / count, center.y / count, center.z / count};
    const double side = (center.x - a.x) * planeNormal.x +
                        (center.y - a.y) * planeNormal.y +
                        (center.z - a.z) * planeNormal.z;
    executeSolidTrim(side >= 0.0);
    trimSolidPhase_ = 0;
    trimSolidIndex_ = 0;
    trimLineIndex_ = 0;
    cancelTransformCommand();
}
#endif

std::optional<std::size_t> Application::trimExtendTargetAt(int x, int y) const {
    if (mode_ == EditMode::Draw2D)
        return hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
    RECT viewport{};
    GetClientRect(canvas_, &viewport);
    return hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                          std::max(1L, viewport.right), std::max(1L, viewport.bottom), 10.0);
}

bool Application::applyTrimExtendTarget(std::size_t target, const Vec3& pickPoint) {
    if (target >= document_.models().size() || modifierBoundaries_.empty()) return false;
    if (transformCommand_ == TransformCommand::Trim) {
        auto result = mode_ == EditMode::View3D
            ? trimLineOnPlane(document_.models()[target], modifierBoundaries_, pickPoint, workPlane_)
            : trimLine2D(document_.models()[target], modifierBoundaries_, pickPoint);
        if (!result) return false;
        lastTrimExtendStatus_ = L"Trim: " + std::to_wstring(result->size()) +
                                (result->size() == 1 ? L" parça" : L" parça");

        // Bölgesel yenileme: eski model + yeni parçaların ekran kapsama
        // alanını hesapla, yalnızca o bölgeyi eşzamanlı boya. Büyük
        // modellerde tam kare maliyeti olmadan kesim anında görünür.
        RECT client{};
        GetClientRect(canvas_, &client);
        const int canvasW = std::max(1L, client.right);
        const int canvasH = std::max(1L, client.bottom);
        RECT refreshRect{};
        bool haveRefresh = false;
        const auto includeWorldBounds = [&](const Bounds3& bounds) {
            const std::array<Vec3, 8> corners = {{
                {bounds.minimum.x, bounds.minimum.y, bounds.minimum.z},
                {bounds.maximum.x, bounds.minimum.y, bounds.minimum.z},
                {bounds.minimum.x, bounds.maximum.y, bounds.minimum.z},
                {bounds.maximum.x, bounds.maximum.y, bounds.minimum.z},
                {bounds.minimum.x, bounds.minimum.y, bounds.maximum.z},
                {bounds.maximum.x, bounds.minimum.y, bounds.maximum.z},
                {bounds.minimum.x, bounds.maximum.y, bounds.maximum.z},
                {bounds.maximum.x, bounds.maximum.y, bounds.maximum.z}}};
            for (const auto& corner : corners) {
                const Vec2 projected = mode_ == EditMode::Draw2D
                    ? camera_.project2D(corner, canvasW, canvasH)
                    : camera_.project(corner, canvasW, canvasH);
                const LONG px = static_cast<LONG>(std::lround(projected.x));
                const LONG py = static_cast<LONG>(std::lround(projected.y));
                if (!haveRefresh) {
                    refreshRect = {px, py, px, py};
                    haveRefresh = true;
                } else {
                    refreshRect.left = std::min(refreshRect.left, px);
                    refreshRect.top = std::min(refreshRect.top, py);
                    refreshRect.right = std::max(refreshRect.right, px);
                    refreshRect.bottom = std::max(refreshRect.bottom, py);
                }
            }
        };
        const auto pieceBounds = [](const WireframeModel& piece) -> std::optional<Bounds3> {
            if (piece.vertices().empty()) return std::nullopt;
            Bounds3 bounds{piece.vertices().front(), piece.vertices().front()};
            for (const auto& vertex : piece.vertices()) {
                bounds.minimum.x = std::min(bounds.minimum.x, vertex.x);
                bounds.minimum.y = std::min(bounds.minimum.y, vertex.y);
                bounds.minimum.z = std::min(bounds.minimum.z, vertex.z);
                bounds.maximum.x = std::max(bounds.maximum.x, vertex.x);
                bounds.maximum.y = std::max(bounds.maximum.y, vertex.y);
                bounds.maximum.z = std::max(bounds.maximum.z, vertex.z);
            }
            return bounds;
        };
        if (target < document_.modelBounds().size())
            includeWorldBounds(document_.modelBounds()[target]);
        for (const auto& piece : *result)
            if (const auto bounds = pieceBounds(piece)) includeWorldBounds(*bounds);

        document_.replaceModel(target, std::move(*result));

        pushUndoSnapshot();
        if (haveRefresh) {
            snapPreviewActive_ = false; // tıklama boyaması tam kare olmalı
            constexpr LONG inflate = 24;
            refreshRect.left -= inflate;
            refreshRect.top -= inflate;
            refreshRect.right += inflate;
            refreshRect.bottom += inflate;
            InvalidateRect(canvas_, &refreshRect, FALSE);
            UpdateWindow(canvas_);
            trimRegionRefreshed_ = true;
        }
        trimExtendLog(L"APPLY OK target=" + std::to_wstring(target) +
                      L" models=" + std::to_wstring(document_.models().size()) +
                      (haveRefresh ? L" region_refresh=OK" : L" region_refresh=YOK"));
        return true;
    }
    if (transformCommand_ == TransformCommand::Extend) {
        auto result = mode_ == EditMode::View3D
            ? extendLineOnPlane(document_.models()[target], modifierBoundaries_, pickPoint, workPlane_)
            : extendLine2D(document_.models()[target], modifierBoundaries_, pickPoint);
        if (!result) return false;
        lastTrimExtendStatus_ = L"Extend: uygulandı";
        pushUndoSnapshot();
        std::vector<WireframeModel> replacement;
        replacement.push_back(std::move(*result));
        document_.replaceModel(target, std::move(replacement));
        return true;
    }
    return false;
}

void Application::completeTrimExtendTargetSelection(int x, int y) {
    if (!selectionFirstCorner_) return;
    const POINT first = *selectionFirstCorner_;
    selectionFirstCorner_.reset();
    if (first.x == x || first.y == y) return;
    const bool crossing = x < first.x;
    std::vector<std::pair<std::size_t, Vec3>> targets;
    if (mode_ == EditMode::Draw2D) {
        const Vec3 firstWorld = screenTo2D(first.x, first.y);
        const Vec3 secondWorld = screenTo2D(x, y);
        const auto hits = selectModelsInRect2D(firstWorld, secondWorld, document_, crossing);
        for (const auto index : hits) {
            if (index >= document_.models().size()) continue;
            if (const auto pick = crossingSelectionPickPoint2D(document_.models()[index],
                                                                firstWorld, secondWorld))
                targets.emplace_back(index, *pick);
        }
    } else {
        RECT viewport{}; GetClientRect(canvas_, &viewport);
        const Vec2 firstScreen{static_cast<double>(first.x), static_cast<double>(first.y)};
        const Vec2 secondScreen{static_cast<double>(x), static_cast<double>(y)};
        const auto hits = selectModelsInRect3D(firstScreen, secondScreen, document_, camera_,
                                               std::max(1L, viewport.right),
                                               std::max(1L, viewport.bottom), crossing);
        for (const auto index : hits) {
            if (index >= document_.models().size()) continue;
            if (const auto pick = crossingSelectionPickPoint3D(
                    document_.models()[index], firstScreen, secondScreen, camera_,
                    std::max(1L, viewport.right), std::max(1L, viewport.bottom)))
                targets.emplace_back(index, *pick);
        }
    }
    std::sort(targets.begin(), targets.end(), [](const auto& left, const auto& right) {
        return left.first > right.first;
    });
    bool changed = false;
    for (const auto& [index, pick] : targets)
        changed = applyTrimExtendTarget(index, pick) || changed;
    if (!changed) MessageBeep(MB_ICONWARNING);
}

// DOGRUSAL KOPYA/TASIMA GIRDI PANELI ----------------------------------------
// Kullanici geri bildirimi: "serbest obje secildikten sonra ya da onceden
// secilip bu komutlara basildiginda ekranda X/Y/Z offsetleri gorunecek,
// kullanici yazacak ve o kadar oteye kopyalama/tasima yapilacak; bir de
// iki tiklamayla delta secen dugme olacak". Eski akis (taban noktasi + hedef)
// korunur, ama artik yalniz "Iki Nokta Sec" secildiginde calisir.
bool Application::requestLinearDeltaPanel() {
    if (!linearDeltaRequest_) return false;
    if (selectedModels_.empty()) return false;
    LinearDeltaInput input;
    input.delta = lastLinearDelta_;
    input.count = lastLinearCount_;
    input.fromPickedPoints = linearDeltaFromPick_;
    input.allowCount = transformCommand_ == TransformCommand::CopyLinear;
    if (!linearDeltaRequest_(input)) {                              // Iptal
        linearDeltaFromPick_ = false;
        cancelTransformCommand();
        SetCursor(currentCanvasCursor());
        updateControls();
        updateStatus();
        invalidateCanvas();
        return false;
    }
    linearDeltaFromPick_ = false;
    if (input.pickTwoPoints) {
        // Delta iki tiklamayla OLCULUR; olcum panele yazilir, islem Uygula'da.
        linearPickMode_ = true;
        transformBase_.reset();
        transformPhase_ = TransformPhase::BasePoint;
        SetCursor(currentCanvasCursor());
        updateControls();
        updateStatus();
        invalidateCanvas();
        return true;
    }
    applyLinearDelta(input.delta, input.count);
    return true;
}

void Application::applyLinearDelta(const Vec3& delta, int count) {
    if (transformCommand_ != TransformCommand::CopyLinear &&
        transformCommand_ != TransformCommand::MoveLinear)
        return;
    if (selectedModels_.empty()) return;
    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z)) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    // IS-DUZLEMI (UCS) DELTASI (Selahattin 2026-10-31): panelin X/Y/Z alanlari
    // IS DUZLEMI eksenleridir; kopyalama/tasima hep global eksende calisiyordu
    // ("copy/move calisma duzlemi uzerinde calismiyor"). Panel degeri UCS'te
    // tutulur, uygulama icin dunya vektorune cevrilir.
    lastLinearDelta_ = delta;
    const Vec3 worldDelta = mm::workPlaneDeltaToWorld(workPlane_, delta);
    const bool copying = transformCommand_ == TransformCommand::CopyLinear;
    int copies = 1;
    if (copying) {
        copies = count < 1 ? 1 : (count > mm::kLinearCopyMaxCount ? mm::kLinearCopyMaxCount : count);
    }
    lastLinearCount_ = copies;
    if (worldDelta.x == 0.0 && worldDelta.y == 0.0 && worldDelta.z == 0.0) {
        // Sifir delta: sessiz kopya yigini uretme, komutu bitir.
        MessageBeep(MB_ICONWARNING);
        cancelTransformCommand();
        SetCursor(currentCanvasCursor());
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    // KONTROL NOKTASI KUMESI (Selahattin 2026-10-31): "noktalar secildikten
    // sonra move delta komutu noktalari tasimak icin ayrica calissin". Nokta
    // seciliyken MOVE DELTA modeli degil secili noktalari tasir; panelin
    // X/Y/Z'si is duzlemi bilesenleridir (dunya vektorune cevrilir).
    if (!copying && !selectedGrips_.empty()) {
        const auto keptModels = selectedModels_;
        moveSelectedGripsBy(worldDelta);
        cancelTransformCommand();
        selectedModels_ = keptModels;
        SetCursor(currentCanvasCursor());
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    if (copying) {
        // ADET: kopyalar delta, 2*delta, ... N*delta ofsetleriyle uretilir
        // (AutoCAD "Array" mantigi; tek undo adimi).
        const auto offsets = mm::linearCopyOffsets(worldDelta, copies);
        pushUndoSnapshot();
        CopyStepInfo total;
        for (const Vec3& offset : offsets) {
            const CopyStepInfo step = copySelectionBy(offset);
            total.models += step.models;
            total.instances += step.instances;
            total.bolts += step.bolts;
            total.rebound += step.rebound;
        }
        publishCopyStatus(total, copies);
    } else {
        // TASIMA: adet yok; mevcut hedef fazi (displacement = nokta - taban)
        // kullanilir — govde tek kaynakta kalir.
        transformBase_ = Vec3{0.0, 0.0, 0.0};
        transformPhase_ = TransformPhase::Destination;
        commitTransformPoint(worldDelta);
    }
    // Panel tek seferliktir: kopya coklu modda acik kalsa da komut biter
    // (cancelTransformCommand secimi uretilen kopyalara gecirir).
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    SetCursor(currentCanvasCursor());
    updateControls();
    updateStatus();
    invalidateCanvas();
}

// TEK KOPYA ADIMI: geometri + component/bulon klonu + rebind. Undo kaydi
// cagiranda acilir (adet>1'de N adim tek undo olur).
Application::CopyStepInfo Application::copySelectionBy(const Vec3& displacement) {
    CopyStepInfo info;
    const std::size_t modelsBefore = document_.models().size();
    const std::size_t instBefore = document_.componentInstances().size();
    const std::size_t boltBefore = document_.boltGroups().size();
    const std::size_t cutsBefore = document_.cutModifiers().size();
    document_.copyModels(selectedModels_, displacement);
    // Kopya komutu bitince bu indeksler secilecek (kaynak yesil kalmasin).
    pendingCopySelection_.clear();
    for (std::size_t k = modelsBefore; k < document_.models().size(); ++k)
        pendingCopySelection_.push_back(k);
    // TEKLA DAVRANISI: component tek basina kopyalandiysa yeni konumdaki
    // ana/ara parcalara OTOMATIK baglanir (bkz. rebindCopiedComponents).
    std::vector<EntityId> copiedModels;
    for (std::size_t k = modelsBefore; k < document_.models().size(); ++k)
        copiedModels.push_back(document_.modelId(k));
    info.models = document_.models().size() - modelsBefore;
    info.instances = document_.componentInstances().size() - instBefore;
    info.bolts = document_.boltGroups().size() - boltBefore;
    info.rebound = rebindCopiedComponents(instBefore, copiedModels);
#ifdef MM_HAS_OCC
    // KOPYA B-REP (kok neden): kopya modeller yalniz WIREFRAME olarak gelir;
    // OCC magazasinda katilari yoktur. Bu yuzden kopya component uzerinde
    // yapilan her parametre degisikligi materializer'da "B-Rep yok" ile
    // atomik geri aliniyordu. Kopyanin katisi KALICI profil ozelliklerinden
    // yeniden uretilir (rebuildCutBaseSolid: etkin + taban surum; profilsiz
    // ilkel katilarda no-op) — boylece kesme/kaynak ve parametre duzenlemesi
    // dogru B-Rep ile calisir.
    for (std::size_t k = modelsBefore; k < document_.models().size(); ++k)
        rebuildCutBaseSolid(document_.modelId(k));
    // P-2/3 (INBOX B8): kopya KESIM DUZLEMI tasiyorsa hedef parca yeniden
    // kesilir — kopyalanan nesne "etkisini uygular". Yeni modifier'lar
    // copyModels icinde kuruldu; yalniz onlarin hedefleri tazelenir.
    for (std::size_t ci = cutsBefore; ci < document_.cutModifiers().size(); ++ci)
        recomputeCutTarget(document_.cutModifiers()[ci].target);
#endif
    return info;
}

std::size_t Application::recreateComponentsOnCopies(
    const std::unordered_map<EntityId, EntityId>& remap, std::size_t* failedOut) {
    // KOPYA KOMUTLARI (ayna / dizi / ofset): kopyalanan uyelere BAGLI
    // component'ler yeni konumda YENIDEN URETILIR. Kullanici geri bildirimi
    // (2026-11-18): "ucunda component bagli obje tum kopyalama komutlariyla
    // beraber kopyalanmasi lazim — objeler kopyalaniyor ama component
    // kopyalanmiyor". Olculdu: `edit.copy`/`appCopyModels` zaten klonluyor
    // (copyModels -> cloneDependentsForCopies), fakat ayna/dizi/ofset yollari
    // `addModel` ile ham geometri kopyasi uretiyordu -> component yok.
    //
    // Levhalari KOPYALAMAYIZ: aynalanan/dondurulen kopyada levha da aynalanmali;
    // levha geometrisi uye cercevesinden uretildigi icin dogru sonucu generator
    // verir. Bu yuzden ayni tip + ayni parametrelerle YENI instance kurulur.
    // remap icinde ana/ikincil parcalarin TAMAMI varsa kurulum yapilir; yarim
    // kopyada (yalniz ana parca) instance ACILMAZ.
    if (failedOut) *failedOut = 0;
    if (remap.empty()) return 0;
#ifdef MM_HAS_OCC
    const std::size_t instCount = document_.componentInstances().size();
    std::size_t created = 0;
    std::size_t failed = 0;
    for (std::size_t i = 0; i < instCount; ++i) {
        const ComponentInstanceRecord rec = document_.componentInstances()[i];
        if (rec.mainPart == kInvalidEntityId) continue;
        const auto mainHit = remap.find(rec.mainPart);
        if (mainHit == remap.end()) continue;
        std::vector<EntityId> secIds;
        bool complete = true;
        for (const EntityId id : rec.secondaryParts) {
            const auto hit = remap.find(id);
            if (hit == remap.end()) { complete = false; break; }
            secIds.push_back(hit->second);
        }
        if (!complete || secIds.empty()) continue;
        const auto mainIdx = document_.indexOfEntity(mainHit->second);
        if (!mainIdx) continue;
        std::vector<std::size_t> parts{*mainIdx};
        bool partsOk = true;
        for (const EntityId id : secIds) {
            const auto idx = document_.indexOfEntity(id);
            if (!idx) { partsOk = false; break; }
            parts.push_back(*idx);
        }
        if (!partsOk) continue;
        // Document ZATEN klonladi mi? copyModels yolu, sahip olunan TUM canli
        // cocuklar (levha/bulon/child) kopyalandiysa instance'i kendisi klonlar
        // (kullanicinin duzenledigi levha geometrisi korunur). O durumda ikinci
        // kez instance ACMAYIZ — cift kayit olurdu.
        {
            bool anyOwned = false, allOwnedCopied = true;
            const auto ownCheck = [&](EntityId id, bool live) {
                if (id == kInvalidEntityId || !live) return;
                anyOwned = true;
                if (!remap.count(id)) allOwnedCopied = false;
            };
            for (const EntityId id : rec.ownedPlateIds)
                ownCheck(id, document_.indexOfEntity(id).has_value());
            for (const EntityId id : rec.ownedBoltGroupIds)
                ownCheck(id, document_.indexOfBoltGroup(id).has_value());
            for (const ComponentChildRecord& c : rec.children)
                ownCheck(c.entityId, document_.indexOfEntity(c.entityId).has_value() ||
                                         document_.indexOfBoltGroup(c.entityId).has_value());
            if (anyOwned && allOwnedCopied) continue;
        }
        // Parametrelerdeki EntityId referanslari da kopyaya cevrilir (ayni
        // esleme; yok ise orijinalde kalir).
        std::vector<CompParam> params = rec.params;
        for (CompParam& p : params) {
            if (auto* e = std::get_if<EntityId>(&p.value)) {
                const auto hit = remap.find(*e);
                if (hit != remap.end()) *e = hit->second;
            }
        }
        // Cagiran ZATEN pushUndoSnapshot yapti: ayni kayda yaz (tek Undo) ve
        // basarisizlikta kaydi cagiran geri alir (fail-closed).
        if (!applyComponentFromParts(rec.typeId, parts, params, /*shareOpenRecord=*/true)) {
            // Bu bilesen kopyalanamadi (or. egik ayna ekseni -> kiris kolona dik
            // gelmiyor). KOMUT GERI ALINMAZ: kopya geometri kalir, bilesen
            // atlanir ve neden durum cubuguna yazilir (sessiz kayip yok).
            ++failed;
            continue;
        }
        ++created;
    }
    if (failedOut) *failedOut = failed;
    return created;
#else
    (void)failedOut;
    return 0;
#endif
}

std::size_t Application::mirrorSelection(const Vec3& first, const Vec3& second) {
    std::vector<WireframeModel> copies;
    std::vector<EntityId> sources;
    copies.reserve(selectedModels_.size());
    sources.reserve(selectedModels_.size());
    // Ayna duzlemi: aktif is duzlemi (UCS). Eksen o duzlemde DEJENERE ise
    // (or. on/yan gorunuste dusey ayna ekseni — is duzlemi hala global XY)
    // kamera gorus duzlemine dusulur; boylece ayna her gorunuste calisir.
    // (Selahattin 2026-11-18: "aynalama profilleri kopyalamiyor" — on
    // gorunuste dusey eksen XY'de tek noktaya inip ayna sessizce iptal
    // oluyordu.)
    WorkPlane mirrorPlane = workPlane_;
    if (mode_ == EditMode::View3D) {
        const Vec2 a2 = workPlane_.toPlane(first);
        const Vec2 b2 = workPlane_.toPlane(second);
        const double dx = b2.x - a2.x;
        const double dy = b2.y - a2.y;
        if (dx * dx + dy * dy < 1e-9) {
            const Vec3 viewDir = camera_.gridViewDirection();
            const std::array<double, 9> R = camera_.rotationMatrix();
            const Vec3 viewUp{R[3], R[4], R[5]};
            mirrorPlane = WorkPlane::fromCurrentView(camera_.center3D(), viewDir, viewUp);
        }
    }
    for (const auto index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        const auto model = mode_ == EditMode::View3D
            ? mirrorModelOnPlane(document_.models()[index], first, second, mirrorPlane)
            : mirrorModel2D(document_.models()[index], first, second);
        if (!model) return 0;   // kismi uretim yok
        sources.push_back(document_.modelId(index));
        copies.push_back(std::move(*model));
    }
    if (copies.empty()) return 0;
    pushUndoSnapshot();
    std::unordered_map<EntityId, EntityId> remap;
    for (std::size_t k = 0; k < copies.size(); ++k) {
        document_.addModel(std::move(copies[k]));
        const EntityId copyId = document_.modelId(document_.models().size() - 1);
        remap[sources[k]] = copyId;
#ifdef MM_HAS_OCC
        // Katı taban ONCE: component bulon deligini Boolean ile acar.
        rebuildCutBaseSolid(copyId);
#endif
    }
    std::size_t skipped = 0;
    const std::size_t recreated = recreateComponentsOnCopies(remap, &skipped);
    if (skipped > 0)
        publishStatus(L"Ayna yapildi — " + std::to_wstring(skipped) +
                      L" bagli component kopyalanamadi (uretim reddi); uyeler aynalandi");
    else if (recreated > 0)
        publishStatus(L"Ayna yapildi — " + std::to_wstring(recreated) +
                      L" bagli component yeni konumda yeniden uretildi");
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    return copies.size();
}

std::size_t Application::arraySelection(std::size_t count, const Vec3& deltaOrCenter,
                                        bool polar) {
    if (count < 2 || count > 1000) return 0;
    // Her kaynak uye icin uretilen kopyalar ITEM SIRASINI KORUR (item j = j.
    // dizi elemani). Component kurulumu ITEM BAZINDA yapilir: ayni item'in
    // kolon+kiris kopyalari ayni esleme haritasinda olmali, yoksa yarim kopya
    // gorunur ve instance acilmaz.
    std::vector<std::vector<WireframeModel>> generated;
    std::vector<EntityId> sources;
    std::size_t items = 0;
    for (const auto index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        auto copiesFor = polar
            ? (mode_ == EditMode::View3D
                   ? polarArrayOnPlane(document_.models()[index], count, deltaOrCenter, workPlane_)
                   : polarArray2D(document_.models()[index], count, deltaOrCenter))
            : linearArray2D(document_.models()[index], count, deltaOrCenter);
        if (copiesFor.empty()) continue;
        items = std::max(items, copiesFor.size());
        generated.push_back(std::move(copiesFor));
        sources.push_back(document_.modelId(index));
    }
    if (generated.empty() || items == 0) return 0;
    pushUndoSnapshot();
    std::size_t added = 0;
    std::size_t skippedTotal = 0;
    for (std::size_t j = 0; j < items; ++j) {
        std::unordered_map<EntityId, EntityId> one;
        for (std::size_t s = 0; s < generated.size(); ++s) {
            if (j >= generated[s].size()) continue;
            document_.addModel(std::move(generated[s][j]));
            const EntityId copyId = document_.modelId(document_.models().size() - 1);
            one[sources[s]] = copyId;
#ifdef MM_HAS_OCC
            rebuildCutBaseSolid(copyId);
#endif
            ++added;
        }
        if (one.empty()) continue;
        std::size_t skipped = 0;
        (void)recreateComponentsOnCopies(one, &skipped);
        skippedTotal += skipped;
    }
    if (skippedTotal > 0)
        publishStatus(L"Dizi olusturuldu — " + std::to_wstring(skippedTotal) +
                      L" bagli component kopyalanamadi (uretim reddi); uyeler dizildi");
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    return added;
}

std::size_t Application::offsetSelection(double distance, const Vec3& point) {
    if (selectedModels_.size() != 1) return 0;
    const std::size_t index = selectedModels_.front();
    if (index >= document_.models().size()) return 0;
    const auto offset = mode_ == EditMode::View3D
        ? offsetModelOnPlane(document_.models()[index], distance, point, workPlane_)
        : offsetModel2D(document_.models()[index], distance, point);
    if (!offset) return 0;
    const EntityId src = document_.modelId(index);
    pushUndoSnapshot();
    document_.addModel(*offset);
    const EntityId copyId = document_.modelId(document_.models().size() - 1);
#ifdef MM_HAS_OCC
    rebuildCutBaseSolid(copyId);
#endif
    const std::unordered_map<EntityId, EntityId> remap{{src, copyId}};
    std::size_t skipped = 0;
    (void)recreateComponentsOnCopies(remap, &skipped);
    if (skipped > 0)
        publishStatus(L"Ofset olusturuldu — bagli component kopyalanamadi (uretim reddi)");
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    return 1;
}

std::size_t Application::copyModelsAndRecompute(const std::vector<std::size_t>& indices,
                                               const Vec3& displacement) {
    // GT-1 (P-2/3): kullanici "Kopyala" akisinin AYNI cekirdegi.
    if (indices.empty()) return 0;
    for (const std::size_t index : indices)
        if (index >= document_.models().size()) return 0;
    pushUndoSnapshot();
    const std::size_t before = document_.models().size();
    const std::size_t cutsBefore = document_.cutModifiers().size();
    document_.copyModels(indices, displacement);
    const std::size_t copied = document_.models().size() - before;
#ifdef MM_HAS_OCC
    // KATI TABANI ONCE kurulur: component uretimi bulon deliklerini Boolean ile
    // acar (applyCutsFor); taban yoksa "bulon deligi uygulanamadi" ile reddedilir.
    for (std::size_t k = before; k < document_.models().size(); ++k)
        rebuildCutBaseSolid(document_.modelId(k));
#endif
    // KOPYA + COMPONENT (kullanici 2026-11-18): document_.copyModels yalnizca
    // secili geometriyi kopyalar; secimde bilesenin levhalari YOKSA instance
    // klonlanmaz (yarim kopya). Bu durumda bagli component kopyalanan uyeler
    // uzerinde YENIDEN URETILIR — ayna/dizi ile ayni yol.
    {
        std::unordered_map<EntityId, EntityId> remap;
        for (std::size_t k = 0; k < copied && k < indices.size(); ++k)
            remap[document_.modelId(indices[k])] = document_.modelId(before + k);
        std::size_t skipped = 0;
        const std::size_t recreated = recreateComponentsOnCopies(remap, &skipped);
        if (skipped > 0)
            publishStatus(L"Kopyalandi — " + std::to_wstring(skipped) +
                          L" bagli component kopyalanamadi (uretim reddi)");
        else if (recreated > 0)
            publishStatus(L"Kopyalandi — " + std::to_wstring(recreated) +
                          L" bagli component yeni konumda yeniden uretildi");
    }
#ifdef MM_HAS_OCC
    for (std::size_t ci = cutsBefore; ci < document_.cutModifiers().size(); ++ci)
        recomputeCutTarget(document_.cutModifiers()[ci].target);
#endif
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
    return copied;
}

// KOPYA TESHISI: "component olarak kopyalanmiyor" geri bildirimi icin gorunur
// kanit — sessiz basarisizlik kalmasin.
void Application::publishCopyStatus(const CopyStepInfo& info, int copies) {
    std::wstring msg = L"Kopya: " + std::to_wstring(selectedModels_.size()) + L" eleman";
    if (copies > 1) msg += L" × " + std::to_wstring(copies) + L" adet";
    if (info.instances > 0) {
        msg += L", " + std::to_wstring(info.instances) + L" component, " +
               std::to_wstring(info.bolts) + L" bulon grubu";
        if (info.rebound > 0)
            msg += L", " + std::to_wstring(info.rebound) + L" yeni konumdaki parcalara baglandi";
        else
            msg += L" (yeni konumda uygun parca bulunamadi — baglanti orijinal parcalarda)";
    } else {
        msg += L" (component kopyalanmadi: secimde bilesenin TUM levha+bulon nesneleri yok)";
    }
    publishStatus(std::move(msg));
}

void Application::commitTransformPoint(const Vec3& point) {
    if (transformCommand_ == TransformCommand::Trim ||
        transformCommand_ == TransformCommand::Extend) {
        if (transformPhase_ != TransformPhase::Destination || modifierBoundaries_.empty()) return;
        std::optional<std::size_t> target;
        if (mode_ == EditMode::Draw2D)
            target = hitTestModel2D(point, document_, 10.0 / (60.0 * camera_.zoom()));
        else {
            RECT viewport{}; GetClientRect(canvas_, &viewport);
            target = hitTestModel3D({static_cast<double>(cursorScreen_.x),
                                     static_cast<double>(cursorScreen_.y)},
                                    document_, camera_, std::max(1L, viewport.right),
                                    std::max(1L, viewport.bottom), 10.0);
        }
        if (!target || *target >= document_.models().size()) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        if (!applyTrimExtendTarget(*target, point)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        if (modifierCompletesAfterCommit(transformCommand_)) cancelTransformCommand();
        return;
    }
    if (transformCommand_ == TransformCommand::Offset) {
        if (transformPhase_ != TransformPhase::Destination || !offsetDistance_ ||
            selectedModels_.size() != 1 || selectedModels_.front() >= document_.models().size()) return;
        if (offsetSelection(*offsetDistance_, point) > 0) cancelTransformCommand();
        else MessageBeep(MB_ICONWARNING);
        return;
    }
    if (transformCommand_ == TransformCommand::PolarArray) {
        if (transformPhase_ != TransformPhase::BasePoint || !arrayItemCount_) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        if (arraySelection(*arrayItemCount_, point, /*polar=*/true) == 0) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        cancelTransformCommand();
        return;
    }
    if (transformPhase_ == TransformPhase::BasePoint) {
        if (transformCommand_ == TransformCommand::LinearArray && !arrayItemCount_) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        transformBase_ = point;
        transformPhase_ = TransformPhase::Destination;
        SetCursor(currentCanvasCursor());
        return;
    }
    if (transformPhase_ != TransformPhase::Destination || !transformBase_) return;
    if (transformCommand_ == TransformCommand::Mirror) {
        if (mirrorSelection(*transformBase_, point) == 0) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        cancelTransformCommand();
        return;
    }
    const Vec3 displacement = point - *transformBase_;
    // IKI NOKTA SECIMI SADECE OLCUDUR (kullanici talebi): "iki nokta secmek
    // sadece diyalog kutusuna delta olculerini getirir, sonra Uygula deyince
    // kopyalama/tasima yapilir". Bu yuzden burada islem YAPILMAZ; olculen delta
    // panele yazilir ve panel yeniden acilir (Uygula -> applyLinearDelta).
    if (linearPickMode_ && (transformCommand_ == TransformCommand::CopyLinear ||
                            transformCommand_ == TransformCommand::MoveLinear)) {
        // Panelde IS DUZLEMI bilesenleri gosterilir (uygulama tersini yapar).
        lastLinearDelta_ = mm::worldDeltaToWorkPlane(workPlane_, displacement);
        linearPickMode_ = false;
        linearDeltaFromPick_ = true;
        transformBase_.reset();
        transformPhase_ = TransformPhase::Selecting;
        requestLinearDeltaPanel();
        return;
    }
    if (transformCommand_ == TransformCommand::LinearArray) {
        if (arraySelection(*arrayItemCount_, displacement, /*polar=*/false) == 0) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        cancelTransformCommand();
        return;
    }
    if (isMoveTransform(transformCommand_)) {
        // KONTROL NOKTASI KUMESI (Selahattin 2026-10-31): noktalar seciliyken
        // Move / Move Delta modeli degil SECILI NOKTALARI tasir. Delta her
        // noktaya ayni uygulanir (toplu yer degistirme); secim korunur ki
        // tutamaklar gorunur kalsin.
        if (!selectedGrips_.empty()) {
            const auto keptModels = selectedModels_;
            moveSelectedGripsBy(displacement);
            cancelTransformCommand();
            selectedModels_ = keptModels;
            updateControls();
            updateStatus();
            invalidateCanvas();
            return;
        }
        pushUndoSnapshot();
        // P9: kesme hedefi tasinirsa kaynak duzlem/cizgi/3DFACE onunla birlikte
        // tasinir; bagli kaynaklar secime eklenip tek hamlede donusturulur.
        const std::vector<std::size_t> moving = transformIndicesWithAttachedCutSources(selectedModels_);
        document_.moveModels(moving, displacement);
#ifdef MM_HAS_OCC
        // P6+P9: tasinan varlik bir kesme KAYNAGI/ARACI veya HEDEFI ise bagli
        // hedefleri yeniden hesapla (hedef tasindiginda taban da yeniden uretilir).
        recomputeTargetsForMovedModels(moving);
        // B1: tasinan bir BOLT DISPLAY'i varsa bulon origin'ini otele + delik +
        // display yeniden hesapla.
        syncBoltGroupsForMoved(moving, displacement);
        // 2d-2b: tasinan kolon/kirise bagli End Plate baglantilarini yeniden hesapla.
        {
            std::vector<EntityId> movedIds;
            movedIds.reserve(moving.size());
            for (const std::size_t idx : moving) movedIds.push_back(document_.modelId(idx));
            // 2d-2b: tasinan kolon/kirise bagli End Plate baglantilarini yeniden
            // hesapla; basariliysa parametrik component'leri (Fin Plate vb.) de
            // yeniden uret (ortak runtime, ikinci yol YOK). End Plate recompute
            // basarisizsa (transaction rollback) DEVAM ETME — aksi halde ikinci
            // yol eski/geri alinmis duruma yazar.
            if (recomputeEndPlateConnectionsFor(movedIds))
                recomputeComponentInstancesFor(movedIds);
        }
#endif
        cancelTransformCommand();
    } else if (isCopyTransform(transformCommand_)) {
        // AUTOCAD AKISI: komut Destination fazinda AKTIF kalir; her hedef
        // tiklamasi bir kopya daha uretir. Kritik duzeltmeler:
        //  1) KAYNAK hep orijinaller: secim degismez — eskiden secim
        //     kopyalara gecince her tiklama kopyalarin kopyasini uretip
        //     "golge nesneler ilerliyor" anomaliydi.
        //  2) Taban noktasi her kopyada GUNCELLENIR: yeni kopya son
        //     tiklanan noktadan degil, tabandan degiserek uretilir
        //     (AutoCAD "Multiple" davranisi — ayni delta degil, imlec
        //     nereye giderse oraya).
        pushUndoSnapshot();
        const CopyStepInfo info = copySelectionBy(displacement);
        publishCopyStatus(info, 1);
        // Taban SABIT kalir (AutoCAD): kopya = kaynak + (tiklanan - taban).
        // Tabani tıklamaya güncellemek deltayı bozuyordu: ikinci kopya
        // kaynağın üstüne biniyor, toplu rotasyonda nesneler "yer
        // değiştirmiş" gibi görünüyordu.
    }
}

void Application::updateHover(int x, int y) {
    if (!canvas_) return;
    cursorScreen_ = {x, y};
    // Secim hinti: her karede sifirlanir, yalniz bos modda tazelenir.
    hoverModel_.reset();
    hoverCutModifier_.reset();
    // RHINO TARZI GUMBALL: gorunurluk + vurgulu tutamac.
    updateGumball();
    gumballHover_ = gumballVisible_ ? gumballHitTest(x, y) : GumballHandle::None;
    componentGumballHover_ = componentGumballHitTest(x, y);
    polarTrackingLocked_ = false;
    temporaryTrackingLocked_ = false;
    // YUZ ARACI (calisma duzlemi): nokta snap'i yerine imlecin altindaki YUZ
    // onizlenir. Aday duzlem (yesil hayalet) + X/Y/Z eksen oklari HER harekette
    // dinamik tazelenir (refreshHoverCandidate -> WorkPlaneFace dali). Erken
    // cikis sart: workPlanePicking_ snapCommandActive yapar ve asagidaki snap
    // yolunda refreshHoverCandidate CAGRILMAZ.
    if (workPlanePicking_ && (pointPickPurpose_ == PointPickPurpose::WorkPlaneFace ||
                              pointPickPurpose_ == PointPickPurpose::ViewToSurface)) {
        refreshHoverCandidate(x, y);
        hover_.reset();
        return;
    }
    const bool snapCommandActive = workPlanePicking_ || profileGrip_.has_value() ||
        commandAllowsSnapping(drawingActive_, transformCommand_, transformPhase_,
                              arrayItemCount_.has_value(), offsetDistance_.has_value());
    if (!snapCommandActive) {
        clearTemporaryTracking();
        hover_.reset();
        heldSnap_.reset();  // UI-6a: komut pasifken tutulan snap de birakilir
        clearSnapFade();    // H-6: soluk iz de birlikte kalkar
        // Bos modda imlecin altindaki secilebilir nesneyi vurgula (navigasyon
        // sirasinda gereksiz yuk olmasin).
        if (!rotating_ && !panning2D_ && !wheelNavigating_ && !viewCubeManipulating_)
            refreshHoverCandidate(x, y);
        return;
    }
    const bool selectingEntities = transformCommand_ != TransformCommand::None &&
                                   transformPhase_ == TransformPhase::Selecting;
    const bool cameraNavigating = wheelNavigating_ || panning2D_ || rotating_ || viewCubeManipulating_;
    if (!shouldEvaluateSnapping(selectingEntities, zoomWindowActive_, cameraNavigating)) {
        temporaryAcquireCandidate_.reset();
        temporaryTrackingGuides_.clear();
        temporaryDerivedPoints_.clear();
        temporaryPerpendicularPoints_.clear();
        hover_.reset();
        heldSnap_.reset();  // UI-6a: snapping degerlendirilmezken tutulan snap birakilir
        clearSnapFade();    // H-6: soluk iz de birlikte kalkar
        return;
    }
    if (transformCommand_ == TransformCommand::Offset &&
        transformPhase_ == TransformPhase::Destination) {
        if (mode_ == EditMode::Draw2D) hover_ = SnapResult{screenTo2D(x, y), SnapType::None, 0.0};
        else {
            RECT viewport{}; GetClientRect(canvas_, &viewport);
            WorkPlane sidePlane = workPlane_;
            if (!selectedModels_.empty() && selectedModels_.front() < document_.models().size() &&
                !document_.models()[selectedModels_.front()].vertices().empty())
                sidePlane.origin = document_.models()[selectedModels_.front()].vertices().front();
            if (const auto point = camera_.unprojectToPlane({static_cast<double>(x), static_cast<double>(y)},
                                                            std::max(1L, viewport.right),
                                                            std::max(1L, viewport.bottom), sidePlane))
                hover_ = SnapResult{*point, SnapType::None, 0.0};
            else hover_.reset();
        }
        return;
    }
    if (mode_ == EditMode::Draw2D) {
        const auto reference = transformPhase_ == TransformPhase::Destination ? transformBase_ : anchor_;
        // Grid snap artik CUSTOM yapi akslarina gider (milimetrik adaptif
        // grid kaldirildi) — SnapEngine document.grids() uzerinden yapar.
        hover_ = SnapEngine::snap(screenTo2D(x, y), document_,
                                  kSnapApertureBasePx * snapSettings_.apertureScale / (60.0 * camera_.zoom()),
                                  snapEnabled_, gridSnapEnabled_, reference, &enabledSnapTypes_);
    } else {
        RECT client{}; GetClientRect(canvas_, &client);
        const int width = std::max(1L, client.right);
        const int height = std::max(1L, client.bottom);
        const auto reference = profileGrip_ ? gripReferencePoint()
            : (transformPhase_ == TransformPhase::Destination ? transformBase_ : anchor_);
        // GORUNUS PENCERESI (viewDef_): snap ve nihai nokta HER ZAMAN gorunus
        // duzleminde kalmali (Tekla davranisi). Onceki kod calisma duzlemini
        // (workPlane_) kullaniyordu; aktif UCS baska bir duzlemdeyse (orn. YZ
        // yan duzlem) nokta o duzleme iz dusuruluyor ve EKRANDA kayiyordu —
        // kullanici bunu "plan goruntusunde snap tutmuyor" olarak goruyor.
        std::optional<WorkPlane> viewPlane;
        if (viewDef_) {
            viewPlane = WorkPlane{viewDef_->origin, viewDef_->right, viewDef_->up, viewDef_->normal};
        }
        WorkPlane activePlane = viewPlane ? *viewPlane : workPlane_;
        if (reference && !workPlanePicking_) activePlane.origin = *reference;
        // YAN/ON GORUNUS SNAP (Selahattin 2026-10-31): "view manipulator ile
        // yan gorunuse gectim, oradan snap almadi hicbir yerden". Is-duzlemi
        // bakis isinina PARALEL kalirsa snap3D'nin unprojectToPlane kesismesi
        // olmaz ve snap TAMAMEN olur. Duzlem bakisa dik degilse, bakisa DIK
        // bir duzlem kullan (ayni origin).
        {
            const Vec3 viewDir = camera_.gridViewDirection();
            const double alignment =
                std::fabs(activePlane.normal.x * viewDir.x +
                          activePlane.normal.y * viewDir.y +
                          activePlane.normal.z * viewDir.z);
            if (alignment < 0.05)
                activePlane = WorkPlane::fromViewDirection(activePlane.origin, viewDir);
        }
        // 3B grid snap: CUSTOM yapi akslarina (milimetrik adaptif yok).
        // SOLID stil: snap yalniz gorunur (kameraya donuk) kenarlarda —
        // arka yuzler dolguyla ortuludur, arkadaki kenarlara snap kafa
        // karistirir. Wireframe/saydam/hidden'da tum kenarlar.
        hover_ = SnapEngine::snap3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                                    width, height, kSnapApertureBasePx * snapSettings_.apertureScale, activePlane,
                                    snapEnabled_, gridSnapEnabled_, reference, &enabledSnapTypes_,
                                    visualStyle_ == VisualStyle::Solid);
    }
    // IKI NOKTALI GORUNUS (viewDef_): secilen nokta IS DUZLEMINE iz dusurulur.
    // Gorunus duzleminin normali = bakis yonu oldugu icin iz dusum EKRANDA
    // noktayi OYNATMAZ; ama duzlem disi geometriye (baska derinlikteki uye
    // ucuna) snap olsa bile tasima/kopyalama is duzlemi ICINDE kalir. Aksi
    // halde ornegin baz bir derinlikteki ucdan, hedef baska derinlikteki
    // noktadan secilince nesne derinlige kayip gorunusten (derinlik dilimi)
    // CIKABILIYOR. Tek kaynak: WorkPlane::projectPoint.
    if (viewDef_ && hover_) {
        // Gorunus duzlemine iz dusur (workPlane_ DEGIL): aktif UCS baska
        // duzlemdeyse nokta ekranda kayiyordu.
        const WorkPlane viewPlane{viewDef_->origin, viewDef_->right, viewDef_->up, viewDef_->normal};
        hover_->point = viewPlane.projectPoint(hover_->point);
    }
    const SnapResult rawSnap = *hover_;
    // UI-6a TUTMA SURESI + HIZTEREZIS: imlec snap noktasindan uzaklasinca marker
    // hemen kaybolmaz; histerezis yaricapi icinde son snap korunur. H-4 KURALI:
    // tutma SUREYE bagli degildir — imlec tutulan noktadan histerezis yaricapini
    // asacak kadar uzaksa snap hemen gecersizdir; boylece hizli uzaklasip
    // (holdTimeMs dolmadan) tiklanirsa tiklama imlecin anki konumunda cozulur,
    // eski snap noktasina kacmaz. Tutma suresi yalniz gorsel marker icindir.
    // Yeni (daha yakin) bir snap bulunursa hemen ona gecilir (snap motoru en
    // yakini verir; foundSnap dali dogrudan gunceller).
    if (hover_->type != SnapType::None) {
        // Yeni/daha yakin snap bulundu: soluk izi temizle, snap'i tut.
        clearSnapFade();
        heldSnap_ = hover_;
        heldSnapAt_ = std::chrono::steady_clock::now();
        heldSnapScreen_ = POINT{x, y};
    } else if (heldSnap_) {
        const double hystPx = kSnapApertureBasePx * snapSettings_.apertureScale;
        const double dx = static_cast<double>(x - heldSnapScreen_.x);
        const double dy = static_cast<double>(y - heldSnapScreen_.y);
        if (dx * dx + dy * dy <= hystPx * hystPx) {
            hover_ = heldSnap_;  // histerezis icinde: snap korunur
        } else {
            // H-6: snap sureye bakmaksizin gecersizlesir (H-4), ama marker
            // holdTimeMs boyunca SOLUK gorsel iz olarak cizilmeye devam eder.
            // fadingSnap_ yalniz cizim icindir — tiklama/hover sonucu degismez.
            fadingSnap_ = heldSnap_;
            fadingSnapSince_ = std::chrono::steady_clock::now();
            heldSnap_.reset();
            armSnapFadeTimer();
        }
    }
    // TP adayi: TAB ile kaydedilecek HAM snap noktasi. Eskiden burada 450 ms
    // BEKLEME (dwell) zamanlayicisi kurulup nokta OTOMATIK kaydediliyordu;
    // kullanici sarti: "TP noktalarini tab tusu ile koyalim, esc tp leri
    // sifirlar" -> otomatik kayit kaldirildi, aday yalnizca saklanir.
    if (polarTrackingEnabled_ && rawSnap.type != SnapType::None && rawSnap.type != SnapType::Grid)
        temporaryAcquireCandidate_ = rawSnap;
    else
        temporaryAcquireCandidate_.reset();

    temporaryTrackingGuides_.clear();
    temporaryDerivedPoints_.clear();
    if (polarTrackingEnabled_ && !orthoEnabled_ && !temporaryTrackingPoints_.empty()) {
        const double trackingTolerance = 10.0 / (60.0 * camera_.zoom());
        auto tracking = resolveTemporaryPointTracking(*hover_, temporaryTrackingPoints_, workPlane_,
                                                       trackingTolerance);
        hover_ = tracking.result;
        temporaryTrackingGuides_ = std::move(tracking.guides);
        temporaryDerivedPoints_ = std::move(tracking.derivedPoints);
        temporaryPerpendicularPoints_ = std::move(tracking.perpendicularPoints);
        polarTrackingLocked_ = tracking.locked;
        temporaryTrackingLocked_ = tracking.locked;
    }
    auto orthoAnchor = profileGrip_ ? gripReferencePoint()
        : (transformPhase_ == TransformPhase::Destination ? transformBase_ : anchor_);
    if (!orthoAnchor && workPlanePicking_ && !workPlanePoints_.empty())
        orthoAnchor = workPlanePoints_.back();
    if (orthoEnabled_ && orthoAnchor && hover_) {
        // Tek yol: obje snap'lari ortho'yu ezer (asagidaki metoda bak).
        hover_ = applyOrthoConstraint(*orthoAnchor, *hover_, x, y);
    } else if (polarTrackingEnabled_ && !polarTrackingLocked_ && orthoAnchor && hover_) {
        const SnapResult original = *hover_;
        hover_ = mode_ == EditMode::View3D
            ? applyPolarTracking(*orthoAnchor, *hover_, workPlane_, 90.0, 12.0, true)
            : applyPolarTracking(*orthoAnchor, *hover_, 90.0, 12.0, true);
        polarTrackingLocked_ = hover_->point != original.point;
    }
    if (profileGrip_ && hover_) profileGrip_->cursorPoint = hover_->point;

    // IKI NOKTALI GORUNUM YON SECIMI: imlec P1-P2 cizgisinin hangi tarafindaysa
    // bakis yonu (normal) o tarafa cevrilir. Ok onizlemesi renderer'da bu
    // vektoru kullanir. Snap noktasi yeterli: yalnizca YON (isaret) onemlidir.
    if (pointPickPurpose_ == PointPickPurpose::TwoPointViewDirection &&
        workPlanePoints_.size() >= 2 && hover_) {
        const Vec3& p1 = workPlanePoints_[0];
        const Vec3& p2 = workPlanePoints_[1];
        const double dx = p2.x - p1.x, dy = p2.y - p1.y;
        const double horizontal = std::sqrt(dx * dx + dy * dy);
        if (horizontal > 1e-6) {
            // Ekran-saga (right) ve normal tabani (right x up, up=Z).
            const Vec3 right{dx / horizontal, dy / horizontal, 0.0};
            const Vec3 baseNormal{right.y, -right.x, 0.0}; // right x (0,0,1)
            const Vec3 rel{hover_->point.x - p1.x, hover_->point.y - p1.y,
                           hover_->point.z - p1.z};
            const double side = rel.x * baseNormal.x + rel.y * baseNormal.y;
            twoPointViewNormal_ = side >= 0.0 ? baseNormal
                                              : Vec3{-baseNormal.x, -baseNormal.y, 0.0};
        }
    }
}

// F8 Ortho kisiti. OBJE SNAP'LARI ORTHO'YU EZER — AutoCAD'de de osnap ortho'dan
// ustundur: uc/orta/kesisim gibi bir snap bulunduysa nokta oraya oturur, F8
// yalnizca SERBEST imleci (ve grid snap'ini) en yakin eksene kilitler. Eskiden
// burada preserveObjectSnaps=false geciliyordu ve obje snap'i eziliyordu
// (kullanici: "ortho mode acikken snap tutmuyor").
SnapResult Application::applyOrthoConstraint(const Vec3& anchor, SnapResult candidate,
                                            int x, int y) const {
    const Vec2 cursor{static_cast<double>(x), static_cast<double>(y)};
    if (mode_ == EditMode::View3D) {
        RECT client{}; GetClientRect(canvas_, &client);
        const int viewportWidth = static_cast<int>(std::max(1L, client.right));
        const int viewportHeight = static_cast<int>(std::max(1L, client.bottom));
        // Transform ya da ozel UCS: is duzleminin U/V eksenleri (README
        // davranisi; AutoCAD UCS: kullanici duzlem secince objeler o duzlemde
        // ilerler). Dunya duzlemi: uc renkli X/Y/Z eksen kumesi (Z dahil).
        const bool customUcs =
            std::abs(workPlane_.u.x - 1.0) > 1e-9 || std::abs(workPlane_.u.y) > 1e-9 ||
            std::abs(workPlane_.u.z) > 1e-9 || std::abs(workPlane_.v.y - 1.0) > 1e-9 ||
            std::abs(workPlane_.v.x) > 1e-9 || std::abs(workPlane_.v.z) > 1e-9;
        if (transformCommand_ != TransformCommand::None || customUcs)
            return applyOrtho3D(anchor, cursor, candidate, camera_, viewportWidth, viewportHeight,
                                workPlane_, true, /*preserveObjectSnaps=*/true);
        return applyOrtho3D(anchor, cursor, candidate, camera_, viewportWidth, viewportHeight,
                            /*preserveObjectSnaps=*/true);
    }
    return applyOrtho(anchor, candidate, /*preserveObjectSnaps=*/true);
}

void Application::executeCommand(int id) {
    if (id >= CmdSnapTypeFirst && id < CmdSnapTypeFirst + static_cast<int>(snapChoices.size())) {
        const auto choiceIndex = static_cast<std::size_t>(id - CmdSnapTypeFirst);
        const auto snapIndex = static_cast<std::size_t>(snapChoices[choiceIndex].type);
        enabledSnapTypes_[snapIndex] =
            SendMessageW(snapTypeCheckboxes_[choiceIndex], BM_GETCHECK, 0, 0) == BST_CHECKED;
        updateHover(cursorScreen_.x, cursorScreen_.y);
        updateControls();
        invalidateCanvas();
        SetFocus(canvas_);
        return;
    }
    switch (id) {
    case CmdTabFile: activateRibbonTab(RibbonTab::File); break;
    case CmdTabDrawing: activateRibbonTab(RibbonTab::Drawing); break;
    case CmdTabModify: activateRibbonTab(RibbonTab::Modify); break;
    case CmdTabView: activateRibbonTab(RibbonTab::View); break;
    case CmdTabAids: activateRibbonTab(RibbonTab::Aids); break;
    case CmdFilterPopup:
        filterPopupOpen_ = !filterPopupOpen_;
        ShowWindow(filterPopup_, filterPopupOpen_ ? SW_SHOW : SW_HIDE);
        if (filterPopupOpen_) {
            SetWindowPos(filterPopup_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetFocus(filterLayerEdit_);
        }
        SetFocus(canvas_);
        break;
    case CmdFilterFind:
    case CmdFilterSelect: {
        // Read filter criteria
        wchar_t layerBuf[256]{}, colorBuf[256]{}, lenBuf[256]{};
        GetWindowTextW(filterLayerEdit_, layerBuf, 256);
        GetWindowTextW(filterColorEdit_, colorBuf, 256);
        GetWindowTextW(filterLengthEdit_, lenBuf, 256);
        std::wstring layerStr(layerBuf), colorStr(colorBuf), lenStr(lenBuf);
        
        std::vector<std::size_t> matched;
        for (std::size_t idx = 0; idx < document_.models().size(); ++idx) {
            const auto& m = document_.models()[idx];
            const auto& p = m.properties();
            bool ok = true;
            if (!layerStr.empty()) {
                std::wstring l = utf8ToWide(p.layer);
                for (auto& c : l) c = std::towlower(c);
                auto lf = layerStr;
                for (auto& c : lf) c = std::towlower(c);
                if (l.find(lf) == std::wstring::npos) ok = false;
            }
            if (!colorStr.empty()) {
                // Exact integer match for color
                try {
                    int targetColor = std::stoi(colorStr);
                    if (p.colorIndex != targetColor) ok = false;
                } catch (...) { ok = false; }
            }
            if (!lenStr.empty()) {
                const auto& v = m.vertices();
                if (v.size() == 2) {
                    double dx = v[1].x - v[0].x, dy = v[1].y - v[0].y, dz = v[1].z - v[0].z;
                    double len = std::sqrt(dx*dx + dy*dy + dz*dz);
                    try {
                        double targetLen = std::stod(lenStr);
                        if (std::abs(len - targetLen) > 0.01) ok = false;
                    } catch (...) { ok = false; }
                } else ok = false;
            }
            if (ok) matched.push_back(idx);
        }
        if (id == CmdFilterFind) {
            // Just select/highlight
            selectedModels_ = matched;
        } else {
            // Select and zoom to matches
            selectedModels_ = matched;
        }
        updateControls();
        invalidateCanvas();
        if (propsPanelOpen_) updatePropertiesPanel();
        break;
    }
    case CmdProperties:
        propsPanelOpen_ = !propsPanelOpen_;
        updatePropertiesPanel();
        SetFocus(canvas_);
        updateControls();
        invalidateCanvas();
        break;
    case CmdPropsFilter: {
        const bool vis = IsWindowVisible(propsSearch_);
        ShowWindow(propsSearch_, vis ? SW_HIDE : SW_SHOW);
        updatePropertiesPanel();
        if (!vis) SetFocus(propsSearch_);
        break;
    }
    case CmdNew:
        document_.clear(); // B-Rep magazasi (Document-sahipli) da sifirlanir
        refreshLayerCombo();
        if (workPlanePicking_) cancelWorkPlaneCommand();
        if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
        else cancelDrawing();
        if (viewRotationLocked()) fitViewport(canvas_); else camera_.reset();
        drawingActive_ = mode_ == EditMode::Draw2D;
        break;
    case CmdOpen: openDocument(); break;
    case CmdSave: saveDocument(); break;
    case CmdImportDxf: importDxf(); break;
    case CmdExportDxf: exportDxf(); break;
    case CmdLine: selectTool(DrawTool::Line); break;
    case CmdPolyline: selectTool(DrawTool::Polyline); break;
    case CmdRectangle: selectTool(DrawTool::Rectangle); break;
    case CmdCircle: selectTool(DrawTool::Circle); break;
    case CmdFace3D: selectTool(DrawTool::Face3D); break;
    case CmdColumn: selectTool(DrawTool::Column); break;
    case CmdCube: addCube(); break;
    case CmdPyramid: addPyramid(); break;
    case CmdCylinder: addCylinder(); break;
    case CmdResetView:
        // Gorunus penceresi: yon iki noktayla tanimli -> sifirlama yerine sigdir.
        if (viewRotationLocked()) fitViewport(canvas_); else camera_.reset();
        break;
    case CmdView3D: toggle3DView(); break;
    case CmdWorkPlane: startWorkPlaneCommand(); break;
    case CmdZoomExtents: zoomExtents2D(); break;
    case CmdZoomWindow: startZoomWindow2D(); break;
    case CmdVisualStyle: {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | (visualStyle_ == VisualStyle::Wireframe ? MF_CHECKED : 0),
                    CmdWireframe, L"Wireframe");
        AppendMenuW(menu, MF_STRING | (visualStyle_ == VisualStyle::Solid ? MF_CHECKED : 0),
                    CmdSolid, L"Solid");
        AppendMenuW(menu, MF_STRING | (visualStyle_ == VisualStyle::Transparent ? MF_CHECKED : 0),
                    CmdTransparent, L"Saydam");
        RECT buttonRect{};
        GetWindowRect(visualStyleButton_, &buttonRect);
        const UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                             buttonRect.left, buttonRect.bottom, 0, window_, nullptr);
        DestroyMenu(menu);
        if (selected) SendMessageW(window_, WM_COMMAND, selected, 0);
        break;
    }
    case CmdStandardView: {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, CmdViewTop, L"Üstten Görünüş");
        AppendMenuW(menu, MF_STRING, CmdViewBottom, L"Alttan Görünüş");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CmdViewFront, L"Önden Görünüş");
        AppendMenuW(menu, MF_STRING, CmdViewBack, L"Arkadan Görünüş");
        AppendMenuW(menu, MF_STRING, CmdViewLeft, L"Sol Görünüş");
        AppendMenuW(menu, MF_STRING, CmdViewRight, L"Sağ Görünüş");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CmdViewIsometric, L"ISO Görünüş");
        RECT buttonRect{};
        GetWindowRect(standardViewButton_, &buttonRect);
        const UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                             buttonRect.left, buttonRect.bottom, 0, window_, nullptr);
        DestroyMenu(menu);
        if (selected) SendMessageW(window_, WM_COMMAND, selected, 0);
        break;
    }
    case CmdWireframe: visualStyle_ = VisualStyle::Wireframe; break;
    case CmdSolid: visualStyle_ = VisualStyle::Solid; break;
    case CmdTransparent: visualStyle_ = VisualStyle::Transparent; break;
    case CmdViewFront: setStandardView(StandardView::Front); break;
    case CmdViewBack: setStandardView(StandardView::Back); break;
    case CmdViewLeft: setStandardView(StandardView::Left); break;
    case CmdViewRight: setStandardView(StandardView::Right); break;
    case CmdViewIsometric: setStandardView(StandardView::Isometric); break;
    case CmdViewTop: setStandardView(StandardView::Top); break;
    case CmdViewBottom: setStandardView(StandardView::Bottom); break;
    case CmdOsnap: snapEnabled_ = !snapEnabled_; break;
    case CmdGridSnap: gridSnapEnabled_ = !gridSnapEnabled_; break;
    case CmdDynamicInput: dynamicInputEnabled_ = !dynamicInputEnabled_; break;
    case CmdPolarTracking: togglePolarTracking(); break;
    case CmdSnapSettings:
        snapPanelOpen_ = !snapPanelOpen_;
        updateSnapPanelVisibility();
        break;
    case CmdNeutral: deactivateAllCommands(); break;
    case CmdMove: startTransformCommand(TransformCommand::Move); break;
    case CmdCopy: startTransformCommand(TransformCommand::Copy); break;
    case CmdCopyLinear: startTransformCommand(TransformCommand::CopyLinear); break;
    case CmdMoveLinear: startTransformCommand(TransformCommand::MoveLinear); break;
    case CmdOffset: startTransformCommand(TransformCommand::Offset); break;
    case CmdMirror: startTransformCommand(TransformCommand::Mirror); break;
    case CmdDelete: startTransformCommand(TransformCommand::Delete); break;
    case CmdLinearArray: startTransformCommand(TransformCommand::LinearArray); break;
    case CmdPolarArray: startTransformCommand(TransformCommand::PolarArray); break;
    case CmdTrim: startTransformCommand(TransformCommand::Trim); break;
    case CmdExtend: startTransformCommand(TransformCommand::Extend); break;
    case CmdFillet: startTransformCommand(TransformCommand::Fillet); break;
    default: break;
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls(); invalidateCanvas(); SetFocus(canvas_);
}

void Application::selectTool(DrawTool tool) {
    cancelPendingCutCommand();
    cancelPendingFinPlateCommand();
    cancelPendingComponentCommand();
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    tool_ = tool; cancelDrawing(); drawingActive_ = true;
    updateHover(cursorScreen_.x, cursorScreen_.y);
    // GT1-B6: yeni arac ESKI komutun "tutulan snap"ini devralmaz. selectTool
    // updateHover'i ESKI imlec konumunda cagirdigi icin (imlec eski cizimin tam
    // ucundaysa) heldSnap_ oradaki endpoint'i yakalar ve holdTimeMs (300 ms)
    // penceresi sonraki aracin UZAKTAKI ilk tiklamasini o uca kacirir.
    heldSnap_.reset();
    clearSnapFade();  // H-6: soluk iz eski aractan tasinmaz
    updateControls(); invalidateCanvas();
}

void Application::deactivateAllCommands() {
    cancelPendingCutCommand();
    cancelPendingFinPlateCommand();
    cancelPendingComponentCommand();
    cancelZoomWindow2D();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    profileGrip_.reset();
    cancelDrawing();
    drawingActive_ = false;
    lastTransformCommand_ = TransformCommand::None;
    hover_.reset();
    SetCursor(currentCanvasCursor());
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::updateControls() {
    // Kontrol noktasi secimi yalniz SECILI profillere baglidir: kati secimden
    // cikarsa noktalari da duser (her kontrol tazelemesinde dogrulanir).
    pruneSelectedGrips();
    const auto check = [](HWND control, bool value) {
        if (control) SendMessageW(control, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    check(lineButton_, drawingActive_ && tool_ == DrawTool::Line);
    check(polylineButton_, drawingActive_ && tool_ == DrawTool::Polyline);
    check(rectangleButton_, drawingActive_ && tool_ == DrawTool::Rectangle);
    check(circleButton_, drawingActive_ && tool_ == DrawTool::Circle);
    check(face3DButton_, drawingActive_ && tool_ == DrawTool::Face3D);
    check(columnButton_, drawingActive_ && tool_ == DrawTool::Column);
    check(snapButton_, snapEnabled_);
    check(gridSnapButton_, gridSnapEnabled_);
    check(dynamicInputButton_, dynamicInputEnabled_);
    check(snapSettingsButton_, snapPanelOpen_);
    check(polarTrackingButton_, polarTrackingEnabled_);
    check(neutralButton_, !drawingActive_ && transformCommand_ == TransformCommand::None &&
                          !workPlanePicking_ && !zoomWindowActive_);
    check(moveButton_, transformCommand_ == TransformCommand::Move);
    check(copyButton_, transformCommand_ == TransformCommand::Copy);
    check(copyLinearButton_, transformCommand_ == TransformCommand::CopyLinear);
    check(moveLinearButton_, transformCommand_ == TransformCommand::MoveLinear);
    check(offsetButton_, transformCommand_ == TransformCommand::Offset);
    check(mirrorButton_, transformCommand_ == TransformCommand::Mirror);
    check(deleteButton_, transformCommand_ == TransformCommand::Delete);
    check(linearArrayButton_, transformCommand_ == TransformCommand::LinearArray);
    check(polarArrayButton_, transformCommand_ == TransformCommand::PolarArray);
    check(trimButton_, transformCommand_ == TransformCommand::Trim);
    check(extendButton_, transformCommand_ == TransformCommand::Extend);
    check(filletButton_, transformCommand_ == TransformCommand::Fillet);
    check(view3DButton_, mode_ == EditMode::View3D);
    if (visualStyleButton_) {
        const wchar_t* label = L"◇\r\nWireframe ▼";
        if (visualStyle_ == VisualStyle::Solid) label = L"◆\r\nSolid ▼";
        else if (visualStyle_ == VisualStyle::Transparent) label = L"◈\r\nSaydam ▼";
        SetWindowTextW(visualStyleButton_, label);
    }
    check(workPlaneButton_, workPlanePicking_);
    check(zoomWindowButton_, zoomWindowActive_);
    updateStatus();
    if (propsPanelOpen_) updatePropertiesPanel();
}

void Application::refreshLayerCombo() {
    std::vector<std::string> layers{"0"};
    for (const auto& [name, properties] : document_.layers()) {
        (void)properties;
        if (name != "0") layers.push_back(name);
    }
    std::sort(layers.begin() + 1, layers.end());

    if (layerComboWidget_) {
        // Qt widget owns the combo — always use Qt API to keep the model in sync
        QComboBox* combo = layerComboWidget_;
        const QString previous = combo->currentText();
        combo->blockSignals(true);
        combo->clear();
        for (const auto& name : layers) {
            combo->addItem(QString::fromStdString(name));
        }
        int selection = combo->findText(previous);
        if (selection < 0) selection = 0;
        combo->setCurrentIndex(selection);
        combo->blockSignals(false);
        return;
    }

    if (!layerCombo_) return;
    wchar_t previous[256]{};
    GetWindowTextW(layerCombo_, previous, static_cast<int>(std::size(previous)));
    SendMessageW(layerCombo_, CB_RESETCONTENT, 0, 0);
    for (const auto& name : layers) {
        const auto wideName = utf8ToWide(name);
        SendMessageW(layerCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wideName.c_str()));
    }
    LRESULT selection = previous[0]
        ? SendMessageW(layerCombo_, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                       reinterpret_cast<LPARAM>(previous))
        : CB_ERR;
    if (selection == CB_ERR) selection = 0;
    SendMessageW(layerCombo_, CB_SETCURSEL, selection, 0);
}

EntityProperties Application::currentEntityProperties() const {
    EntityStyleSelection selection;
    if (layerComboWidget_) {
        // Qt UI: style state lives in the Application members updated by the
        // ribbon/menu widgets (setCurrentLayer/setCurrentColorChoice/
        // setCurrentLineTypeChoice), not in hidden GDI combos.
        selection.layer = currentLayer_;
        if (currentColorChoice_ >= 0 && static_cast<std::size_t>(currentColorChoice_) < colorChoices.size())
            selection.trueColor = colorChoices[static_cast<std::size_t>(currentColorChoice_)].color;
        if (currentLineTypeChoice_ >= 0 && static_cast<std::size_t>(currentLineTypeChoice_) < lineTypeChoices.size())
            selection.lineType = lineTypeChoices[static_cast<std::size_t>(currentLineTypeChoice_)].value;
        return resolveEntityStyle(selection, document_.layers());
    }
    wchar_t layerText[256]{L'0', L'\0'};
    if (layerCombo_) GetWindowTextW(layerCombo_, layerText, static_cast<int>(std::size(layerText)));
    selection.layer = wideToUtf8(layerText);
    const LRESULT colorIndex = colorCombo_ ? SendMessageW(colorCombo_, CB_GETCURSEL, 0, 0) : 0;
    if (colorIndex >= 0 && static_cast<std::size_t>(colorIndex) < colorChoices.size())
        selection.trueColor = colorChoices[static_cast<std::size_t>(colorIndex)].color;
    const LRESULT lineTypeIndex = lineTypeCombo_ ? SendMessageW(lineTypeCombo_, CB_GETCURSEL, 0, 0) : 0;
    if (lineTypeIndex >= 0 && static_cast<std::size_t>(lineTypeIndex) < lineTypeChoices.size())
        selection.lineType = lineTypeChoices[static_cast<std::size_t>(lineTypeIndex)].value;
    return resolveEntityStyle(selection, document_.layers());
}

void Application::pushUndoSnapshot() { document_.pushSnapshot(); }

void Application::undo() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    if (!document_.undo()) return;
    polylineModelIndex_.reset();
    profileGrip_.reset();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    refreshLayerCombo();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::redo() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    if (!document_.redo()) return;
    polylineModelIndex_.reset();
    profileGrip_.reset();
    selectedModels_.clear();
    selectionFirstCorner_.reset();
    refreshLayerCombo();
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::addStyledModel(WireframeModel model) {
    pushUndoSnapshot();
    // Stil alanlari (katman/renk/cizgi tipi) akimdan gelir; modelin kendi
    // tasiydigi profil kimligi (profileName/Rotation/SourceLine) KORUNUR —
    // Onceki kod butun ozellikleri eziyor, katinin kaynak cizgisi kayboluyordu.
    auto styled = currentEntityProperties();
    auto kept = model.properties();
    styled.profileName = kept.profileName;
    styled.profileRotation = kept.profileRotation;
    styled.profileSourceLine = kept.profileSourceLine;
    styled.axisFromX = kept.axisFromX; styled.axisFromY = kept.axisFromY;
    styled.axisFromZ = kept.axisFromZ;
    styled.axisToX = kept.axisToX; styled.axisToY = kept.axisToY;
    styled.axisToZ = kept.axisToZ;
    styled.material = kept.material;
    // KESIT REFERANS NORMALI korunur: egik is-duzleminde cizilen uyenin
    // referansi cagiranda kurulur; burada (0,0,1) ile ezmek profili WORLD
    // UCS'ine dondurur (Selahattin 2026-10-31 regresyonu).
    styled.sectionNormalX = kept.sectionNormalX;
    styled.sectionNormalY = kept.sectionNormalY;
    styled.sectionNormalZ = kept.sectionNormalZ;
    model.setProperties(std::move(styled));
    document_.addModel(std::move(model));
}

void Application::purgeStaleAxisLines() {
    // Eski tasarim artiklari: profilli katinin ekseniyle cakisan 2-ugencli
    // cizgiler (kaynak eksen cizgileri) silinir — kati kendi eksenini
    // tasir, cizgi yalniz giris aracidir. Dosya acilisi ve atama sonrasi
    // cagirilir; sarI "extra cizgiler" bu artiklardi.
    std::vector<std::size_t> stale;
    for (std::size_t i = 0; i < document_.models().size(); ++i) {
        const auto& m = document_.models()[i];
        if (m.vertices().size() != 2 || m.edges().size() != 1) continue;
        if (m.properties().profileName.empty()) continue; // yalniz profilli kaynak cizgiler
        const Vec3 lf = m.vertices()[0];
        const Vec3 lt = m.vertices()[1];
        for (std::size_t k = 0; k < document_.models().size(); ++k) {
            if (k == i) continue;
            const auto& solid = document_.models()[k];
            if (solid.faces().empty() || solid.properties().profileName.empty()) continue;
            const Vec3 af(solid.properties().axisFromX, solid.properties().axisFromY,
                          solid.properties().axisFromZ);
            const Vec3 at(solid.properties().axisToX, solid.properties().axisToY,
                          solid.properties().axisToZ);
            const bool fwd = std::abs(lf.x - af.x) < 1e-6 && std::abs(lf.y - af.y) < 1e-6 &&
                std::abs(lf.z - af.z) < 1e-6 && std::abs(lt.x - at.x) < 1e-6 &&
                std::abs(lt.y - at.y) < 1e-6 && std::abs(lt.z - at.z) < 1e-6;
            const bool rev = std::abs(lf.x - at.x) < 1e-6 && std::abs(lf.y - at.y) < 1e-6 &&
                std::abs(lf.z - at.z) < 1e-6 && std::abs(lt.x - af.x) < 1e-6 &&
                std::abs(lt.y - af.y) < 1e-6 && std::abs(lt.z - af.z) < 1e-6;
            if (fwd || rev) { stale.push_back(i); break; }
        }
    }
    if (!stale.empty()) document_.deleteModels(stale);
}

void Application::updateStatus() {
    if (!status_) return;
    if (dxfImportInProgress_) {
        const auto completed = dxfBytesRead_.load();
        const auto total = dxfTotalBytes_.load();
        const auto percent = total ? std::min<std::uint64_t>(100, completed * 100 / total) : 0;
        std::wstring progress = L"   DXF ";
        progress += dxfImportThread_.joinable() && dxfImportThread_.get_stop_token().stop_requested()
            ? L"iptal ediliyor..." : L"yükleniyor... ";
        if (total) {
            progress += std::to_wstring(percent) + L"%  (" +
                        std::to_wstring(completed / (1024 * 1024)) + L" / " +
                        std::to_wstring(total / (1024 * 1024)) + L" MB)";
        }
        progress += L"  |  Uygulama kullanıma açık  |  İptal: DXF Aç düğmesine tekrar basın";
        if (statusCallback_) statusCallback_(progress);
        SetWindowTextW(status_, progress.c_str());
        return;
    }
    std::wstring text = L"   ";
    if (viewDef_) text += viewDef_->name.empty() ? L"Görünüş" : viewDef_->name; // aktif pencere
    else text += mode_ == EditMode::View3D ? L"3B Paralel" : L"2B Plan XY";
    {
        // GPU modu gostergesi: her durum guncellemesinde aktif modu gosterir.
        const bool glActive = gpuLinesEnabled_ && renderBackend_ &&
                              renderBackend_->isHardwareAccelerated();
        text += glActive ? L"  |  GPU: GL" : L"  |  GPU: GDI";
        if (!glActive && !startupNotice_.empty()) text += L" (" + startupNotice_ + L")";
    }
    // Keep selection and section data near the start of the Qt status bar so
    // A/Ix/Wx/G remain visible even when the remaining CAD state is lengthy.
    if (!selectedModels_.empty()) {
        text += L"  |  Seçim: " + std::to_wstring(selectedModels_.size());
        bool haveProfile = false;
        bool mixedProfiles = false;
        std::string selectedProfile;
        for (const auto index : selectedModels_) {
            if (index >= document_.models().size()) continue;
            const auto& name = document_.models()[index].properties().profileName;
            if (!haveProfile) {
                selectedProfile = name;
                haveProfile = true;
            } else if (name != selectedProfile) {
                mixedProfiles = true;
                break;
            }
        }
        if (haveProfile && mixedProfiles) {
            text += L"  |  Profil: karma";
        } else if (haveProfile && selectedProfile.empty()) {
            text += L"  |  Profil: atanmamış";
        } else if (haveProfile) {
            text += L"  |  Profil: " + utf8ToWide(selectedProfile);
            if (const auto* profile = mm::findProfile(profileCatalog_, selectedProfile)) {
                wchar_t section[192]{};
                std::swprintf(section, std::size(section),
                              L"  |  A=%.0f mm²  Ix=%.0f cm⁴  Wx=%.0f cm³  G=%.2f kg/m",
                              profile->crossSectionArea, profile->inertiaX / 1.0e4,
                              profile->sectionModulusX / 1.0e3,
                              profile->weightPerUnitLength);
                text += section;
            }
        }
    }
    if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::TwoPointView) {
        text += L"  |  2 NOKTALI GÖRÜNÜŞ — ";
        text += workPlanePoints_.empty() ? L"1. noktayı belirtin (görünüş solu)"
                                         : L"2. noktayı belirtin (görünüş sağı)";
    } else if (workPlanePicking_ &&
               pointPickPurpose_ == PointPickPurpose::TwoPointViewDirection) {
        text += L"  |  2 NOKTALI GÖRÜNÜŞ — bakış yönünü seçin (ok, tıklayın)";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::ThreePointView) {
        text += L"  |  3 NOKTALI GÖRÜNÜŞ — ";
        if (workPlanePoints_.empty()) text += L"orijini belirtin";
        else if (workPlanePoints_.size() == 1) text += L"X yönünü belirtin";
        else text += L"Y (düzlem) noktasını belirtin";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::RotateCenter) {
        text += L"  |  DÖNÜŞ MERKEZİ — ekranın döneceği noktayı seçin (Esc iptal)";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::ConstructionPlane) {
        text += L"  |  KONSTRÜKSİYON DÜZLEMİ — ";
        if (workPlanePoints_.empty()) text += L"1. noktayı belirtin";
        else if (workPlanePoints_.size() == 1) text += L"2. noktayı belirtin (U ekseni)";
        else text += L"3. noktayı belirtin (düzlem yönü)";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::ConstructionPlaneTwoPoints) {
        text += L"  |  KONSTRÜKSİYON DÜZLEMİ (2 NOKTADA) — ";
        text += workPlanePoints_.empty() ? L"orijini belirtin" : L"2. noktayı belirtin (düzlem çalışma düzleminin Z'sine dik)";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::WorkPlaneOnePoint) {
        text += L"  |  ÇALIŞMA DÜZLEMİ (1 NOKTADA) — düzlemin yeni konumunu belirtin";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::WorkPlaneTwoPoints) {
        text += L"  |  ÇALIŞMA DÜZLEMİ (2 NOKTADA) — ";
        text += workPlanePoints_.empty() ? L"orijini belirtin" : L"X yönünü belirtin";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::WorkPlaneFace) {
        text += L"  |  ÇALIŞMA DÜZLEMİ ARACI — parça yüzüne tıklayın (hover: önizleme)";
    } else if (workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::ViewToSurface) {
        text += L"  |  YÜZEYE GÖRE GÖRÜNÜŞ — parça yüzüne tıklayın (derinlik 100/100 mm)";
    } else if (workPlanePicking_) {
        text += L"  |  WORK PLANE — ";
        if (workPlanePoints_.empty()) text += L"1. noktayı belirtin";
        else if (workPlanePoints_.size() == 1) text += L"2. noktayı belirtin (U ekseni)";
        else text += L"3. noktayı belirtin (düzlem yönü)";
    } else if (pendingEndPlate_) {
        // Verb-noun End Plate: durum mesajı updateStatus'un genel metnini
        // EZMEDEN kalıcı gösterilir (publishStatus'un üzerine yazılırdı).
        text += L"  |  END PLATE — ";
        if (mode_ != EditMode::View3D) {
            // 2B'de dikey kolon bir NOKTAYA izdüşer ve tıklanamaz; End Plate
            // 3B bir bağlantıdır. Kullanıcıyı 3B'ye yönlendir.
            text += L"3B bağlantıdır — 2B/3B ile 3B görünüme geçin (dikey kolon 2B'de seçilemez)";
        } else if (pendingEndPlateParts_.empty())
            text += L"önce KOLONU (main), sonra KİRİŞİ (secondary) seçin — sağ tık uygular";
        else if (pendingEndPlateParts_.size() == 1)
            text += L"kolon seçildi — şimdi KİRİŞİ (secondary) seçin";
        else
            text += L"kolon + kiriş seçildi — sağ tık uygular (Esc iptal)";
    } else if (pendingFinPlate_) {
        text += L"  |  FIN PLATE — ";
        if (pendingFinPlateParts_.empty())
            text += L"önce KOLONU (main), sonra KİRİŞİ (secondary) seçin — sağ tık uygular";
        else if (pendingFinPlateParts_.size() == 1)
            text += L"kolon seçildi — şimdi KİRİŞİ (secondary) seçin";
        else
            text += L"kolon + kiriş seçildi — sağ tık uygular (Esc iptal)";
    } else if (componentCommandActive()) {
        // Generic katalog komutu: durum mesaji secilen tipin adiyla yazilir.
        const mm::ComponentType* type =
            mm::ComponentRegistry::instance().findType(pendingComponentType_);
        const std::wstring display = type ? type->displayName : pendingComponentType_;
        text += L"  |  " + display + L" — ";
        const int pickCount = (type && type->catalog.pickCount > 0) ? type->catalog.pickCount : 2;
        if (pendingComponentParts_.empty())
            text += L"parça seçin (main, sonra secondary) — sağ tık uygular";
        else if (pendingComponentParts_.size() == 1)
            text += L"1 parça seçildi — ikinciyi seçin";
        else if (pendingComponentParts_.size() == static_cast<std::size_t>(pickCount))
            text += L"parçalar seçildi — sağ tık uygular (Esc iptal)";
        else
            text += L"parça seçin";
    } else if (pendingBolt_) {
        text += L"  |  BOLT — ";
        if (pendingBoltParts_.empty())
            text += L"bağlanacak İKİ parçayı seçin (sol tık, toggle), sağ tık uygular";
        else if (pendingBoltParts_.size() == 1)
            text += L"1 parça seçildi — ikinci parçayı seçin";
        else
            text += L"2 parça seçildi — şimdi bir YÜZ seçin (bulon ekseni = yüz normali)";
    } else if (pendingCutKind_) {
        text += L"  |  KESME — ";
        if (pendingCutTargets_.empty())
            text += L"profili seçin (sol tık, birden çok), sonra düzlemi seçin";
        else if (!pendingCutPlane_)
            text += L"şimdi düzlemi seçin";
        else
            text += L"sağ tık uygular (Esc iptal)";
    } else if (zoomWindowActive_) {
        text += zoomWindowFirstCorner_ ? L"  |  ZOOM WINDOW — diğer köşeyi belirtin"
                                       : L"  |  ZOOM WINDOW — ilk köşeyi belirtin";
    } else if (transformCommand_ != TransformCommand::None) {
        text += L"  |  Komut: ";
        if (transformCommand_ == TransformCommand::Move) text += L"MOVE";
        else if (transformCommand_ == TransformCommand::MoveLinear) text += L"MOVE ΔX/ΔY/ΔZ";
        else if (transformCommand_ == TransformCommand::Copy) text += L"COPY";
        else if (transformCommand_ == TransformCommand::CopyLinear) text += L"COPY ΔX/ΔY/ΔZ";
        else if (transformCommand_ == TransformCommand::Offset) text += L"OFFSET";
        else if (transformCommand_ == TransformCommand::Mirror) text += L"MIRROR";
        else if (transformCommand_ == TransformCommand::Delete) text += L"DELETE";
        else if (transformCommand_ == TransformCommand::LinearArray) text += L"LINEAR ARRAY";
        else if (transformCommand_ == TransformCommand::PolarArray) text += L"POLAR ARRAY";
        else if (transformCommand_ == TransformCommand::Trim) text += L"TRIM";
        else if (transformCommand_ == TransformCommand::Extend) text += L"EXTEND";
        else text += L"FILLET";
        text += L" — ";
        if (transformPhase_ == TransformPhase::Selecting) {
            if (transformCommand_ == TransformCommand::Fillet) {
                wchar_t radius[64]{};
                std::swprintf(radius, std::size(radius), L"R=%.3f — ", filletRadius_);
                text += radius;
                text += selectedModels_.empty()
                    ? L"İlk çizginin korunacak tarafını seçin; yeni yarıçapı yazıp Enter'a basabilirsiniz"
                    : L"İkinci çizginin korunacak tarafını seçin";
            } else if (transformCommand_ == TransformCommand::Offset) text += L"Bir çizgi veya daire seçin, Enter";
            else if (transformCommand_ == TransformCommand::Trim ||
                     transformCommand_ == TransformCommand::Extend)
                text += selectionFirstCorner_ ? L"Diğer köşeyi belirtin" : L"Sınır nesnelerini seçin, Enter";
            else text += selectionFirstCorner_ ? L"Diğer köşeyi belirtin" : L"Nesneleri seçin, Enter";
            text += L" (" + std::to_wstring(selectedModels_.size()) + L")";
        } else if (transformPhase_ == TransformPhase::BasePoint) {
            if (transformCommand_ == TransformCommand::Offset) text += L"Ofset mesafesini yazın, Enter";
            else if ((transformCommand_ == TransformCommand::LinearArray ||
                      transformCommand_ == TransformCommand::PolarArray) && !arrayItemCount_)
                text += L"Öğe sayısını yazın (2-1000), Enter";
            else if (transformCommand_ == TransformCommand::PolarArray) text += L"Merkez noktasını belirtin";
            else if (transformCommand_ == TransformCommand::Mirror) text += L"Ayna ekseninin ilk noktasını belirtin";
            else if (transformCommand_ == TransformCommand::CopyLinear ||
                     transformCommand_ == TransformCommand::MoveLinear)
                text += L"Delta için 1. noktayı belirtin (2. nokta farkı uygulanır)";
            else text += L"Baz noktayı belirtin";
        } else if (transformCommand_ == TransformCommand::Offset) {
            text += L"Ofset tarafını belirtin";
        } else if (transformCommand_ == TransformCommand::Mirror) {
            text += L"Ayna ekseninin ikinci noktasını belirtin";
        } else if (transformCommand_ == TransformCommand::LinearArray) {
            text += L"Öğeler arası aralık için ikinci noktayı belirtin";
        } else if (transformCommand_ == TransformCommand::Trim) {
            text += L"Kesilecek çizgi bölümünü tıklayın veya crossing pencere çizin; Enter ile bitir";
        } else if (transformCommand_ == TransformCommand::Extend) {
            text += L"Uzatılacak çizginin uçlarını tıklayın veya crossing pencere çizin; Enter ile bitir";
        } else if (transformCommand_ == TransformCommand::CopyLinear ||
                   transformCommand_ == TransformCommand::MoveLinear) {
            text += L"Delta için 2. noktayı belirtin";
        } else text += L"İkinci noktayı belirtin";
        if (!lastTrimExtendStatus_.empty()) {
            text += L"  |  ";
            text += lastTrimExtendStatus_;
        }
    } else if (camera_.hasOrbitPivot()) {
        text += L"  |  DÖNÜŞ MERKEZİ — Ctrl+sol tuş ile sürükleyip döndürün (R: merkezi değiştir)";
    } else if (!drawingActive_) {
        text += L"  |  PASİF — Komut yok; Snap pasif";
    } else {
        text += L"  |  Araç: "; text += toolLabel(tool_);
        if (tool_ == DrawTool::Face3D)
            text += L" — " + std::to_wstring(facePoints_.size() + 1) + L". köşeyi belirtin (4 köşe)";
        else if (tool_ == DrawTool::Divide)
            text += L" — " + std::to_wstring(divideCount_) + L" nokta";
    }
    text += L"  |  Nesne: " + std::to_wstring(document_.models().size());
    const bool snapEffective = snapEnabled_ && (workPlanePicking_ ||
        commandAllowsSnapping(drawingActive_, transformCommand_, transformPhase_,
                              arrayItemCount_.has_value(), offsetDistance_.has_value()));
    text += L"  |  OSNAP: ";
    text += snapEffective ? L"Açık" : (!drawingActive_ && transformCommand_ == TransformCommand::None
                                       ? L"Pasif (komut yok)" : L"Kapalı");
    text += L"  |  ORTHO F8: "; text += orthoEnabled_ ? L"Açık" : L"Kapalı";
    if (orthoEnabled_ && mode_ == EditMode::View3D)
        text += transformCommand_ == TransformCommand::None ? L" (U/V)" : L" (U/V/N)";
    text += L"  |  POLAR F10: ";
    text += polarTrackingEnabled_ ? (polarTrackingLocked_ ? L"90° İzleme" : L"90° Açık") : L"Kapalı";
    if (polarTrackingEnabled_ && !temporaryTrackingPoints_.empty()) {
        text += L"  |  TEMP: " + std::to_wstring(temporaryTrackingPoints_.size());
        if (temporaryTrackingLocked_ && hover_) {
            text += L" (";
            text += snapTypeLabel(hover_->type);
            text += L")";
        }
    }
    text += L"  |  GRID: "; text += gridSnapEnabled_ ? L"Açık" : L"Kapalı";
    text += L"  |  DYN: "; text += dynamicInputEnabled_ ? L"Açık" : L"Kapalı";
    text += L"  |  Görünüm: ";
    switch (visualStyle_) {
    case VisualStyle::Wireframe: text += L"Wireframe"; break;
    case VisualStyle::Solid: text += L"Solid"; break;
    case VisualStyle::Transparent: text += L"Saydam"; break;
    case VisualStyle::HiddenLine: text += L"Gizli Çizgi"; break;
    }
    if (!solidStatusMessage_.empty())
        text += L"  |  " + solidStatusMessage_;
    if (hover_) {
        wchar_t coordinates[96]{};
        std::swprintf(coordinates, std::size(coordinates), L"  |  X %.3f  Y %.3f  Z %.3f",
                      hover_->point.x, hover_->point.y, hover_->point.z);
        text += coordinates;
    }
    if (statusCallback_) statusCallback_(text);
    SetWindowTextW(status_, text.c_str());
}

void Application::publishStatus(const std::wstring& text) {
    if (statusCallback_) statusCallback_(text);
    if (status_) SetWindowTextW(status_, text.c_str());
}

// MM-5 (Windows bulgusu): acilista (window_ == nullptr) yuklenen paketlerin
// sonucu kaybolmasin — dosyaya yaz, pencere hazir olunca durum cubuguna ver.
void Application::appendStartupLog(const std::wstring& text) {
    std::ofstream log("model-maker-startup.log", std::ios::app);
    if (!log) return;
    log << utf8FromWide(text) << "\n";
}

void Application::flushStartupMessage() {
    if (pendingStartupMessage_.empty() || window_ == nullptr) return;
    publishStatus(pendingStartupMessage_);
    pendingStartupMessage_.clear();
}

void Application::invalidateCanvas() {
    if (canvas_) InvalidateRect(canvas_, nullptr, FALSE);
    // TEK YER (B2): belge/secim degisti -> diger ACIK gorunumler de tazelenir.
    // Qt komut yonlendiricisi (ribbon, Ctrl+Z/Y vb. Host kisayollari) belgeyi
    // canvas mesaj dongusunden GECMEDEN degistirir; routeCanvasMessage'in
    // syncPassiveViewports cagrisi o yola HIC ulasmaz. Bu yuzden gecici/suresiz
    // bayat gorunum kalirdi ("cizgi komut bitince bazi gorunumlerde cizilmiyor").
    // Imza-gecti ucuz: views_.size()<2 veya imza degismediyse aninda doner.
    syncPassiveViewports();
}

#ifdef _WIN32
void Application::ensureOccBridge() {
    static bool tried = false;
    if (tried || occBridgeDll_) return;
    tried = true;
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    const auto exeDir = std::filesystem::path(exePath).parent_path();
    const auto dllPath = exeDir / L"occ" / L"mm_occ.dll";
    // OCC DLL'leri occ\ alt dizininde yasar; MSYS2 runtime'lari da oradadir.
    // LoadLibrary'den ONCE o dizini DLL arama yoluna ekle ki uygulamanin
    // kendi runtime'ina (Qt GCC13 libstdc++) dokunulmasin.
    const auto addDllDir = reinterpret_cast<void* (WINAPI*)(PCWSTR)>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory")));
    if (addDllDir) addDllDir((exeDir / L"occ").c_str());
    occBridgeDll_ = LoadLibraryW(dllPath.c_str());
    if (!occBridgeDll_) {
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) {
            fprintf(diag, "OCC-BRIDGE-LOAD-FAILED err=%lu path=%ls\n",
                    static_cast<unsigned long>(GetLastError()), dllPath.c_str());
            fclose(diag);
        }
        return;
    }
    occBridgeVersion_ = reinterpret_cast<decltype(occBridgeVersion_)>(
        reinterpret_cast<void*>(GetProcAddress(occBridgeDll_, "mm_occ_version")));
    {
        // Kanit satiri: koprunun yuklendigini ve surumunu loga yaz.
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) {
            fprintf(diag, "OCC-BRIDGE-OK version=%s\n",
                    occBridgeVersion_ ? occBridgeVersion_() : "?");
            fclose(diag);
        }
    }
    occBridgeSolidBox_ = reinterpret_cast<decltype(occBridgeSolidBox_)>(
        reinterpret_cast<void*>(GetProcAddress(occBridgeDll_, "mm_occ_solid_box")));
    occBridgeFree_ = reinterpret_cast<decltype(occBridgeFree_)>(
        reinterpret_cast<void*>(GetProcAddress(occBridgeDll_, "mm_occ_free")));
}
#endif

void Application::addCube() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
#ifdef MM_HAS_OCC
    // vcpkg/Linux: OCC ayni derleyiciyle dogrudan derlenmistir — kopru
    // gereksiz, gercek BRep kutu dogrudan uretilir.
    {
        TopoDS_Shape shape = BRepPrimAPI_MakeBox(2.6, 2.6, 2.6).Shape();
        const double offset = static_cast<double>(document_.models().size() % 4) * 0.45;
        if (offset != 0.0) {
            gp_Trsf trsf; trsf.SetTranslation(gp_Vec(offset, 0.0, 0.0));
            shape = BRepBuilderAPI_Transform(shape, trsf).Shape();
        }
        auto cube = mm::shapeToWireframeWithFaces(shape, 0.15);
        cube.translate({offset, 0.0, 0.0});
        addStyledModel(std::move(cube)); mode_ = EditMode::View3D;
        // KARARLI KIMLIK: sekil, YENI eklenen varligin kimligiyle anahtarlanir.
        // (Eskiden addStyledModel'DEN ONCE models().size()-1 kullaniliyordu →
        //  bir ONCEKI varliga baglaniyordu; ilk eklemede anahtar size_t(-1).)
        putOccSolid(document_.models().size() - 1, shape);
        cancelDrawing(); drawingActive_ = false;
        wchar_t message[96]{};
        std::swprintf(message, std::size(message), L"Kutu (BRep) hacmi: %.2f birim³",
                      mm::shapeVolume(shape));
        solidStatusMessage_ = message;
        updateStatus();
        return;
    }
#endif
#ifdef _WIN32
    // OCC koprusu varsa gercek BRep kutu uret; yoksa eski analitik
    // WireframeModel::cube yolu aynen calisir.
    ensureOccBridge();
    if (occBridgeSolidBox_ && occBridgeFree_) {
        float* verts = nullptr; int nv = 0;
        unsigned int* ed = nullptr; int ne = 0;
        if (occBridgeSolidBox_(2.6, 2.6, 2.6, &verts, &nv, &ed, &ne) == 0 &&
            verts && ed && nv > 0 && ne > 0) {
            std::vector<Vec3> vertices(static_cast<std::size_t>(nv));
            for (int i = 0; i < nv; ++i)
                vertices[static_cast<std::size_t>(i)] = {verts[i * 3], verts[i * 3 + 1], verts[i * 3 + 2]};
            std::vector<Edge> edges(static_cast<std::size_t>(ne));
            for (int i = 0; i < ne; ++i)
                edges[static_cast<std::size_t>(i)] = {ed[i * 2], ed[i * 2 + 1]};
            occBridgeFree_(verts);
            occBridgeFree_(ed);
            auto cube = WireframeModel(std::move(vertices), std::move(edges));
            cube.translate({static_cast<double>(document_.models().size() % 4) * 0.45, 0.0, 0.0});
            addStyledModel(std::move(cube)); mode_ = EditMode::View3D;
            cancelDrawing(); drawingActive_ = false;
            return;
        }
        if (verts) occBridgeFree_(verts);
        if (ed) occBridgeFree_(ed);
    }
#endif
    auto cube = WireframeModel::cube(2.6);
    cube.translate({static_cast<double>(document_.models().size() % 4) * 0.45, 0.0, 0.0});
    addStyledModel(std::move(cube)); mode_ = EditMode::View3D;
    cancelDrawing(); drawingActive_ = false;
}

void Application::addPyramid() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    auto pyramid = WireframeModel::pyramid(3.0, 3.2); pyramid.translate({0.0, 0.0, -1.0});
    addStyledModel(std::move(pyramid)); mode_ = EditMode::View3D;
    cancelDrawing(); drawingActive_ = false;
}

void Application::addCylinder() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
#ifdef MM_HAS_OCC
    {
        // OCC BRep silindir: r=1.3, h=3.0 (kutu/piramit ile ayni sabit-olusum akisi).
        // DIKKAT: BRepPrimAPI_MakeCylinder'in 3-arg overload'i (R, H, Angle)'dir;
        // ucuncu argüman radyan cinsinden ACI'dir ve TAM TUR OLMAYAN bir dilim uretir.
        // Tam silindir icin 2-arg (R, H) kullanilmalidir; aksi halde "silindir"
        // komutu ~172 derecelik pasta dilimi olusturuyordu (hacim pi*r^2*h'nin
        // yarisi bile degil).
        TopoDS_Shape shape = BRepPrimAPI_MakeCylinder(1.3, 3.0).Shape();
        const double offset = static_cast<double>(document_.models().size() % 4) * 0.45;
        if (offset != 0.0) {
            gp_Trsf trsf; trsf.SetTranslation(gp_Vec(offset, 0.0, 0.0));
            shape = BRepBuilderAPI_Transform(shape, trsf).Shape();
        }
        auto cylinder = mm::shapeToWireframeWithFaces(shape, 0.15);
        cylinder.translate({offset, 0.0, 0.0});
        addStyledModel(std::move(cylinder)); mode_ = EditMode::View3D;
        putOccSolid(document_.models().size() - 1, shape);
        cancelDrawing(); drawingActive_ = false;
        wchar_t message[96]{};
        std::swprintf(message, std::size(message), L"Silindir (BRep) hacmi: %.2f birim³",
                      mm::shapeVolume(shape));
        solidStatusMessage_ = message;
        updateStatus();
        return;
    }
#endif
    // OCC yoksa yaklasik tel kafes silindir (2 daire + 2 dik cizgi)
    auto cylinder = WireframeModel::circle({0.0, 0.0, 0.0}, 1.3, 48);
    auto top = WireframeModel::circle({0.0, 0.0, 3.0}, 1.3, 48);
    addStyledModel(std::move(cylinder));
    addStyledModel(std::move(top));
    addStyledModel(WireframeModel::line({1.3, 0.0, 0.0}, {1.3, 0.0, 3.0}));
    addStyledModel(WireframeModel::line({-1.3, 0.0, 0.0}, {-1.3, 0.0, 3.0}));
    mode_ = EditMode::View3D;
    cancelDrawing(); drawingActive_ = false;
}

#ifdef MM_HAS_OCC
void Application::addBooleanFuse() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    // Operandlar: en son iki CANLI kati (kimlik sirasi = olusturma sirasi).
    // Silinmis varliklarin kayitlari ATLANIR; operandlar TUKETILMEZ — mevcut
    // davranis korunur (sonuc AYRI bir varlik olarak eklenir).
    const auto operands = lastLiveSolids(2);
    if (operands.size() < 2) {
        publishStatus(L"Boolean: en az 2 kati gerekli (B ve S ile ekleyin)");
        return;
    }
    const TopoDS_Shape result = mm::booleanFuseShape(operands[1], operands[0]);
    auto model = mm::shapeToWireframeWithFaces(result, 0.15);
    addStyledModel(std::move(model)); mode_ = EditMode::View3D;
    putOccSolid(document_.models().size() - 1, result);
    cancelDrawing(); drawingActive_ = false;
    wchar_t message[96]{};
    std::swprintf(message, std::size(message), L"Birlesim (Fuse) hacmi: %.2f birim³",
                  mm::shapeVolume(result));
    solidStatusMessage_ = message;
    updateStatus();
}

void Application::addBooleanCommon() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    const auto operands = lastLiveSolids(2);
    if (operands.size() < 2) {
        publishStatus(L"Boolean: en az 2 kati gerekli (B ve S ile ekleyin)");
        return;
    }
    const TopoDS_Shape result = mm::booleanCommonShape(operands[1], operands[0]);
    auto model = mm::shapeToWireframeWithFaces(result, 0.15);
    addStyledModel(std::move(model)); mode_ = EditMode::View3D;
    putOccSolid(document_.models().size() - 1, result);
    cancelDrawing(); drawingActive_ = false;
    wchar_t message[96]{};
    std::swprintf(message, std::size(message), L"Kesisim (Common) hacmi: %.2f birim³",
                  mm::shapeVolume(result));
    solidStatusMessage_ = message;
    updateStatus();
}

void Application::addBooleanCut() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    const auto operands = lastLiveSolids(2);
    if (operands.size() < 2) {
        publishStatus(L"Boolean: en az 2 kati gerekli (B ve S ile ekleyin)");
        return;
    }
    // Sondan bir onceki canli sekilden sonuncusunu cikar (A - B).
    const TopoDS_Shape result = mm::booleanCutShape(operands[1], operands[0]);
    auto model = mm::shapeToWireframeWithFaces(result, 0.15);
    addStyledModel(std::move(model)); mode_ = EditMode::View3D;
    putOccSolid(document_.models().size() - 1, result);
    cancelDrawing(); drawingActive_ = false;
    wchar_t message[96]{};
    std::swprintf(message, std::size(message), L"Cikarma (Cut) hacmi: %.2f birim³",
                  mm::shapeVolume(result));
    solidStatusMessage_ = message;
    updateStatus();
}
#endif

#ifdef MM_HAS_OCC
// ---- Belge-sahipli B-Rep magazasi koprusu ---------------------------------
OccSolidStore* Application::occSolidStore() noexcept {
    // TEK donusum noktasi: Document magazasinin SOMUT (OCCT) arayuzu (YAZMA).
    return mm::asSolidStore(&document_.occStore());
}

const OccSolidStore* Application::occSolidStore() const noexcept {
    // Const baglam (lastLiveSolids/findOccSolid/occSolidCount) icin OKUMA.
    return mm::asSolidStore(&document_.occStore());
}

void Application::putOccSolid(std::size_t index, const TopoDS_Shape& shape) {
    // KARARLI KIMLIK: varlik INDEKSININ kimligi altina yazilir (indeks KALICI
    // degildir). Silme/undo/siralama kimligi kaydirmadigindan YANLIS ESLEME
    // imkansizdir (eski indeks-anahtarli haritanin sessiz hatasi).
    if (auto* store = occSolidStore()) {
        const EntityId id = document_.modelId(index);
        // ON-GORUNTU: yazmadan ONCEKI etkin surum (undo bunu geri yukler).
        const VersionId before = store->activeVersion(id);
        const VersionId after = store->set(id, shape);
        // Geometri deltasini ACIK undo kaydina ilistir (kayit yoksa Document
        // kendi kaydini acar — sessiz dusme YOK).
        if (after != kInvalidVersionId)
            document_.recordGeometryDelta(id, before, after);
    }
}

// P7 (ACILAN DOSYA KATILARI): MMW1..7 B-Rep SAKLAMAZ; Document::load() belge
// icerigini degistirip magazayi bosaltir (bkz. openDocument). O yuzden
// "Open" ile acilan bir profil kirisi ekranda (tesselasyon mesh'i) gorunur
// AMA magazada B-Rep'i yoktur → ilk kesme hesaplanacak sekil bulamaz.
// Bu yardimci, kesme YAPILMADAN hemen once hedefin kalici ozelliklerinden
// (profil adi + eksen + kesit referans normali + rotasyon — hepsi mmw8'de
// saklanir) katiyi YENIDEN uretip putOccSolid ile aktif surumu yazar. Bu
// yalniz profilli kirisler icin mumkun; ilkel katilar (kutu/piramit/silindir)
// kalici uretim parametresi tasimadigi icin yeniden uretilemez ve kesme
// onlarda eski davranisiyla calismaz (sessiz no-op, gecersiz geometri korunur).
bool Application::ensureCutSolid(EntityId target) {
    OccSolidStore* store = occSolidStore();
    if (!store) return false;
    if (store->activeVersion(target) != kInvalidVersionId) return true;
    const auto idxOpt = document_.indexOfEntity(target);
    if (!idxOpt) return false;
    const std::size_t index = *idxOpt;
    const EntityProperties& props = document_.models()[index].properties();
    if (props.profileName.empty()) return false;
    ensureProfileCatalog();
    const auto* profile = mm::findProfile(profileCatalog_, props.profileName);
    if (!profile) return false;
    const Vec3 from{props.axisFromX, props.axisFromY, props.axisFromZ};
    const Vec3 to{props.axisToX, props.axisToY, props.axisToZ};
    if (std::abs(to.x - from.x) + std::abs(to.y - from.y) +
        std::abs(to.z - from.z) < 1e-9) return false;
    const Vec3 sectionReference{props.sectionNormalX, props.sectionNormalY,
                                props.sectionNormalZ};
    // KESIT YERLESIMI KAYITTAN: acilista yeniden uretim ANCHOR'i da kullanmali,
    // yoksa Top'a zorlanan kesit Center/Bottom secilmis uyeyi yarim kesit boyu
    // kaydirir (kayit/ac sonrasi "eleman yeri degisti" belirtisi).
    const TopoDS_Shape solid = mm::extrudeProfileSolid(
        *profile, from, to, props.profileRotation, sectionReference, props.sectionAnchor);
    if (solid.IsNull()) return false;
    putOccSolid(index, solid);
    return true;
}

// P9: profilli hedef tasindiginda/donduruldugunde taban (pre-cut) B-Rep eski
// konumda kalir; bu yardimci kalici ozelliklerden (yeni eksen + referans
// normal + rotasyon) YENIDEN uretip yeni taban surumu olarak yazar. Profilsiz
// (ilkel kati) hedefte uretilemez -> no-op (mevcut taban korunur).
void Application::rebuildCutBaseSolid(EntityId target) {
    OccSolidStore* store = occSolidStore();
    if (!store) return;
    const auto idxOpt = document_.indexOfEntity(target);
    if (!idxOpt) return;
    const EntityProperties& props = document_.models()[*idxOpt].properties();
    if (props.profileName.empty()) return;
    ensureProfileCatalog();
    const auto* profile = mm::findProfile(profileCatalog_, props.profileName);
    if (!profile) return;
    const Vec3 from{props.axisFromX, props.axisFromY, props.axisFromZ};
    const Vec3 to{props.axisToX, props.axisToY, props.axisToZ};
    if (std::abs(to.x - from.x) + std::abs(to.y - from.y) +
        std::abs(to.z - from.z) < 1e-9) return;
    const Vec3 sectionReference{props.sectionNormalX, props.sectionNormalY,
                                props.sectionNormalZ};
    const TopoDS_Shape solid = mm::extrudeProfileSolid(
        *profile, from, to, props.profileRotation, sectionReference, props.sectionAnchor);
    if (solid.IsNull()) return;
    // Taban surum degisimini undo/redo'ya DAHIL ET (Slice 2d-2c): putOccSolid
    // etkin surum deltasini kaydeder; taban deltasi da AYRI kaydedilir — yoksa
    // rollback/undo tabani bayat birakir (kesme yanlis tabandan turer).
    const VersionId oldBase = store->baseVersion(target);
    putOccSolid(*idxOpt, solid);
    const VersionId newBase = store->activeVersion(target);
    if (newBase != kInvalidVersionId) {
        store->setBaseVersion(target, newBase);
        if (oldBase != newBase)
            document_.recordBaseVersionDelta(target, oldBase, newBase);
    }
}

// Kesme modifier'larini hedef parcaya yeniden uygular (Phase 4.2 recompute):
// Taban (pre-cut) B-Rep'ten baslar, tum ETKIN modifier'lari SIRA ILE uygular
// ve sonucu YENI bir surum olarak yazar (putOccSolid -> geometry delta + undo).
// Taban yoksa GUVENLI kurulur (lazy: etkin surum taban olur — ilk kesim onceki
// hali). Basarisizlikta (magaza yok / taban geometri yok / varlik yok) mevcut
// GECERLI geometri DEGISMEZ.
void Application::recomputeCutTarget(EntityId target) {
    OccSolidStore* store = occSolidStore();
    if (!store) return;
    const auto idxOpt = document_.indexOfEntity(target);
    if (!idxOpt) return;
    const std::size_t index = *idxOpt;

    // P7: Open ile acilan katilarda B-Rep yoksa, kalici ozelliklerden yeniden
    // uret (profil kirisi). Uretilemezse (ilkel kati / profil yok) asagidaki
    // "geometri yok" yolu eski davranisi korur (sessiz no-op).
    ensureCutSolid(target);

    // P11: profilli hedefin taban (pre-cut) B-Rep'i KALICI ozelliklerden her
    // recompute'ta yeniden uretilir. Move/gumball/undo/redo bir profili
    // tasiyinca OCC magazasi ESKI konumda kalir (moveModels/applyUndoOp
    // magazaya dokunmaz; kesmesi yoksa recomputeTargetsForMovedModels da onu
    // atlar). Kesme ilk kez uygulanirken bu eski katiyi kullanip profili eski
    // noktaya geri ziplatirdi. Taban her zaman guncel eksen/rotasyondan
    // turetildigi icin bu drift kendiliginden onarilir. Profilsiz ilkel
    // katilar yeniden uretilemez -> no-op, eski davranis korunur.
    rebuildCutBaseSolid(target);

    VersionId base = store->baseVersion(target);
    if (base == kInvalidVersionId) {
        base = store->activeVersion(target);
        if (base == kInvalidVersionId) return;  // geometri yok
        store->setBaseVersion(target, base);
        document_.recordBaseVersionDelta(target, kInvalidVersionId, base);
    }
    const TopoDS_Shape* baseShape = store->findVersion(target, base);
    if (!baseShape) return;

    const EntityProperties& props = document_.models()[index].properties();
    const Vec3 axisFrom{props.axisFromX, props.axisFromY, props.axisFromZ};
    const Vec3 axisTo{props.axisToX, props.axisToY, props.axisToZ};

    std::vector<CutModifier> mods;
    for (const std::size_t ci : document_.cutModifiersForTarget(target))
        // P6: kaynak varlik varsa GUNCEL geometrisinden cozumle (duzlem/cizgi/
        // 3DFACE tasindiginda kesme onu izler).
        mods.push_back(resolveCutModifierSource(document_.cutModifiers()[ci], document_));

    // Arac (kesici parca) cozumleyici: BooleanCut icin aracin ETKIN sekli.
    // Store uzerinden kimlige gore bakilir; yoksa applyCutModifier base doner.
    const mm::ToolShapeResolver resolveTool = [&](EntityId id) -> const TopoDS_Shape* {
        return store->find(id);
    };
    const TopoDS_Shape result =
        mm::applyCutModifierChain(*baseShape, mods, axisFrom, axisTo, resolveTool);
    if (result.IsNull()) return;  // Boolean tam yutma vb. basarisizlikta dokunma
    // GORSEL GUNCELLEME: kesme yalniz OCC magazasina yaziliyordu; renderer ise
    // belge mesh'ini (model.faces()) cizer. Sonucu yeniden tesselatla ve belge
    // modelini YERINE koy — yoksa kesme objesi gorunur ama kati ekranda
    // kesilmemis kalirdi (kullanici raporu: "kesim objeleri var, kesim yok").
    auto cutModel = mm::shapeToWireframeWithFaces(result, 0.15);
    EntityProperties cutProps = document_.models()[index].properties();
    cutModel.setProperties(std::move(cutProps));
    document_.replaceModel(index, {std::move(cutModel)});
    putOccSolid(index, result);
}

void Application::recomputeTargetsUsingTool(EntityId tool) {
    // Canli Part Cut: kesici parca (tool) tasininca bu parçayi ARAÇ olarak
    // kullanan tum BooleanCut modifier'larinin HEDEFLERI yeniden hesaplanir.
    for (const std::size_t ci : document_.cutModifiersUsingTool(tool)) {
        const EntityId target = document_.cutModifiers()[ci].target;
        recomputeCutTarget(target);
    }
}

void Application::recomputeTargetsForMovedModels(const std::vector<std::size_t>& indices) {
    // P6+P9: tasinan varliklari KAYNAK (source), ARAÇ (BooleanCut tool) veya
    // HEDEF (target) olarak kullanan kesme modifier'larinin hedeflerini
    // yeniden hesapla. Hedefin kendisi tasindiysa taban B-Rep eski konumda
    // kalir; once rebuildCutBaseSolid ile yeniden uretilir (yoksa kesme eski
    // konuma geri ziplar), sonra kesme zinciri uygulanir.
    std::unordered_set<EntityId> movedIds;
    for (const std::size_t index : indices)
        if (index < document_.models().size()) movedIds.insert(document_.modelId(index));
    std::unordered_set<EntityId> targets;
    for (const auto& mod : document_.cutModifiers()) {
        const bool isSource = movedIds.count(mod.source) != 0;
        const bool isTool = mod.kind == CutKind::BooleanCut && movedIds.count(mod.tool) != 0;
        const bool isTarget = movedIds.count(mod.target) != 0;
        if ((isSource || isTool || isTarget) && mod.target != kInvalidEntityId)
            targets.insert(mod.target);
    }
    for (const EntityId target : targets) {
        if (movedIds.count(target) != 0) rebuildCutBaseSolid(target);
        recomputeCutTarget(target);
    }
}

std::size_t Application::occSolidCount() const noexcept {
    const auto* store = occSolidStore();
    return store ? store->size() : 0u;
}

const TopoDS_Shape* Application::findOccSolid(std::size_t index) const {
    const auto* store = occSolidStore();
    return store ? store->find(document_.modelId(index)) : nullptr;
}

std::vector<TopoDS_Shape> Application::lastLiveSolids(std::size_t count) const {
    // Kimlik sirasi = olusturma sirasi (kimlikler monoton artar). Sondan
    // geriye: silinmis varliklarin kayitlari atlanir → yalniz CANLI katilar.
    const auto* store = occSolidStore();
    if (!store) return {};
    return store->lastLive(count, [this](EntityId id) {
        return document_.indexOfEntity(id).has_value();
    });
}
#endif

// P9: kesme HEDEFI tasinir/dondurulurse, onu kesen kaynak (duzlem/cizgi/
// 3DFACE) varliklar da ayni rijit donusumu alir. Verilen kumeye bu bagli
// kaynak indekslerini ekleyip DONUSTURULECEK tam kumeyi doner. OCC-gard'siz:
// kesme kayitlari belgede her zaman vardir; OCC kapaliyken kesme yapilamayip
// cutModifiers bos kaldigi icin dogal no-op olur.
std::vector<std::size_t> Application::transformIndicesWithAttachedCutSources(
    const std::vector<std::size_t>& indices) const {
    std::vector<std::size_t> combined = indices;
    std::unordered_set<EntityId> targetIds;
    for (const std::size_t i : indices)
        if (i < document_.models().size()) targetIds.insert(document_.modelId(i));
    for (const auto& mod : document_.cutModifiers()) {
        if (!mod.enabled || mod.target == kInvalidEntityId ||
            mod.source == kInvalidEntityId)
            continue;
        if (targetIds.count(mod.target) == 0) continue;
        const auto src = document_.indexOfEntity(mod.source);
        if (!src) continue;
        if (std::find(combined.begin(), combined.end(), *src) == combined.end())
            combined.push_back(*src);
    }
    return combined;
}

void Application::ensureProfileCatalog() {
    if (profileCatalogTried_) return;
    profileCatalogTried_ = true;
    const wchar_t* candidates[] = {
        L"C:\\TeklaStructures\\2025.0\\Environments\\default\\General\\Shared\\Profil",
        L"C:\\TeklaStructures\\2023.0\\Environments\\default\\General\\Shared\\Profil",
    };
    for (const auto* directory : candidates) {
        std::error_code errorCode;
        if (!std::filesystem::exists(directory, errorCode)) continue;
        profileCatalog_ = mm::loadProfileCatalog(directory);
        if (!profileCatalog_.empty()) break;
    }
    // Gömülü Avrupa kataloğu (HEA/HEB/HEM/IPE/IPN/UPN — 123 profil):
    // exe'nin yanindaki profiles klasöründen eklenir. Tekla yoksa bile
    // bu katalog her zaman yuklenir.
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path european(exePath);
    european = european.parent_path() / "profiles" / "european.lis";
    {
        std::error_code europeanError;
        if (std::filesystem::exists(european, europeanError)) {
            auto europeanProfiles = mm::parseTeklaProfileDatabase(european);
            std::unordered_set<std::string> existing;
            for (const auto& profile : profileCatalog_)
                existing.insert(profile.name);
            for (auto& profile : europeanProfiles)
                if (existing.insert(profile.name).second)
                    profileCatalog_.push_back(std::move(profile));
        }
    }
    if (!profileCatalog_.empty()) {
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) {
            fprintf(diag, "PROFILE-CATALOG loaded=%zu\n", profileCatalog_.size());
            fclose(diag);
        }
    }
}

int Application::selectedModelIndex() const {
    return selectedModels_.empty()
        ? -1
        : static_cast<int>(selectedModels_.front());
}

// --- SECIM MODLARI + KAYNAK KOMUTU (Phase W1) --------------------------------

void Application::setSelectionMode(SelectionMode mode) {
    if (selectionMode_ == mode) return;
    selectionMode_ = mode;
    // Mod degisince eski secim yeni modda tutarsiz kalmasin: temizle.
    selectedModels_.clear();
    selectedCutModifiers_.clear();
    invalidateCanvas();
}

void Application::expandSelectionToAssembly() {
    if (selectedModels_.empty()) return;
    // Secili parcalarin assembly uyelerini topla (EntityId iliskisinden).
    std::vector<std::size_t> expanded;
    std::unordered_set<std::size_t> seen;
    for (const std::size_t idx : selectedModels_) {
        if (idx >= document_.models().size()) continue;
        const EntityId partId = document_.modelId(idx);
        const auto members = document_.assemblyMembers(partId);
        for (const EntityId m : members) {
            const auto mi = document_.indexOfEntity(m);
            if (!mi) continue;  // weld/bulon kimligi model degil -> atla
            if (seen.count(*mi)) continue;
            seen.insert(*mi);
            expanded.push_back(*mi);
        }
    }
    if (expanded.empty()) return;
    selectedModels_ = std::move(expanded);
    invalidateCanvas();
}

bool Application::selectAtAssemblyMode(int x, int y, bool additive) {
    std::optional<std::size_t> hit;
    if (mode_ == EditMode::Draw2D) {
        hit = hitTestModel2D(screenTo2D(x, y), document_, 10.0 / (60.0 * camera_.zoom()));
    } else {
        RECT client{}; GetClientRect(canvas_, &client);
        hit = hitTestModel3D({static_cast<double>(x), static_cast<double>(y)}, document_, camera_,
                             std::max(1L, client.right), std::max(1L, client.bottom), 10.0);
    }
    if (!hit) return false;
    selectedCutModifiers_.clear();
    const EntityId partId = document_.modelId(*hit);
    const auto members = document_.assemblyMembers(partId);
    std::vector<std::size_t> toSelect;
    for (const EntityId m : members) {
        const auto mi = document_.indexOfEntity(m);
        if (mi) toSelect.push_back(*mi);  // weld/bulon kimligi model degil -> atla
    }
    if (toSelect.empty()) toSelect.push_back(*hit);  // assembly disi parca: tek secim
    if (additive) {
        for (const std::size_t s : toSelect)
            if (std::find(selectedModels_.begin(), selectedModels_.end(), s) == selectedModels_.end())
                selectedModels_.push_back(s);
    } else {
        selectedModels_ = std::move(toSelect);
    }
    selectionFirstCorner_.reset();
    invalidateCanvas();
    return true;
}

#ifdef MM_HAS_OCC
namespace {
// Ileri bildirim: tanim editWeld sonrasinda (weldSelectedParts bundan yararlanir).
bool prepareWeldGeometry(Weld& w, Document& doc, OccSolidStore* store,
                         TopoDS_Shape& solidOut, WireframeModel& wfOut);
}
#endif

bool Application::weldSelectedParts(WeldType type, double size, double length, WeldClass cls) {
    // GUVENLI GIRIS DOGRULAMASI: tam iki GERCek (model) parca, birbirinden farkli.
    if (selectedModels_.size() != 2) return false;
    const std::size_t i0 = selectedModels_[0];
    const std::size_t i1 = selectedModels_[1];
    if (i0 >= document_.models().size() || i1 >= document_.models().size()) return false;
    const EntityId a = document_.modelId(i0);
    const EntityId b = document_.modelId(i1);
    if (a == kInvalidEntityId || b == kInvalidEntityId || a == b) return false;
    if (size <= 0.0) return false;  // gecersiz kaynak olcusu
    // Origin / direction / length: GLIF KONUMU iki parcanin TEMAS bolgesinden
    // turetilir (bbox merkezlerinin ortasi degil — uzun parcalarda o nokta
    // bosluga "aciga" dusuyordu). Gercek OCC katisi uretilirse origin zaten
    // findBestWeldJunction ile dikis baslangicina cekilir.
    Vec3 origin{0.0, 0.0, 0.0};
    Vec3 direction{1.0, 0.0, 0.0};
    double autoLength = length;
    const auto& bounds = document_.modelBounds();
    if (i0 < bounds.size() && i1 < bounds.size()) {
        const Vec3 c0{(bounds[i0].minimum.x + bounds[i0].maximum.x) / 2.0,
                      (bounds[i0].minimum.y + bounds[i0].maximum.y) / 2.0,
                      (bounds[i0].minimum.z + bounds[i0].maximum.z) / 2.0};
        const Vec3 c1{(bounds[i1].minimum.x + bounds[i1].maximum.x) / 2.0,
                      (bounds[i1].minimum.y + bounds[i1].maximum.y) / 2.0,
                      (bounds[i1].minimum.z + bounds[i1].maximum.z) / 2.0};
        origin = weldContactOrigin(bounds[i0].minimum, bounds[i0].maximum,
                                   bounds[i1].minimum, bounds[i1].maximum);
        const double dx = c1.x - c0.x, dy = c1.y - c0.y, dz = c1.z - c0.z;
        const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len > 1e-9) direction = Vec3{dx / len, dy / len, dz / len};
        if (length <= 0.0) autoLength = len;  // otomatik: bbox merkezleri arasi
    }
    Weld w;
    w.mainPart = a;
    w.secondaryPart = b;
    w.type = type;
    w.size = size;
    w.length = autoLength;
    w.weldClass = cls;
    w.origin = origin;
    w.direction = direction;
    // Kimlik: "W001", "W002", ... (mevcut kaynak sayisindan turetilir).
    {
        std::uint64_t seq = document_.welds().size() + 1;
        std::wstring digits = std::to_wstring(seq);
        while (digits.size() < 3) digits = L"0" + digits;
        w.identification = "W";
        for (const wchar_t ch : digits) w.identification.push_back(static_cast<char>(ch));
    }
#ifdef MM_HAS_OCC
    // Gercek OCC kaynak kati (Phase W3): main/sec B-Rep'lerinden fillet kati
    // uret; basariliysa display model + kati ekle, degilse glif+metadata.
    {
        // W3-FIX: parcalar B-Rep katisi tasimiyorsa lazy uret (kesme akisindaki
        // ensureCutSolid ile ayni). Dosyadan acilan modelde magaza bosalir (P7),
        // piramit/Face3D gibi profilsiz parcalarda hic katı uretilmez — bu adim
        // atlanirsa store->find null doner ve kaynak kati SESSIZCE uretilmez
        // (yalniz glif + assembly kalir). Tek undo birimi: snapshot once acilir,
        // parca katilari + kaynak ayni kayda yazilir.
        document_.pushSnapshot();
        ensureCutSolid(a);
        ensureCutSolid(b);
        TopoDS_Shape solid;
        WireframeModel wf;
        if (prepareWeldGeometry(w, document_, occSolidStore(), solid, wf)) {
            const std::size_t wi = document_.addWeld(std::move(w), std::move(wf));
            const Weld& created = document_.welds()[wi];
            if (created.displayEntityId != kInvalidEntityId) {
                if (auto* store = occSolidStore()) {
                    const VersionId before = store->activeVersion(created.displayEntityId);
                    const VersionId after = store->set(created.displayEntityId, solid);
                    if (after != kInvalidVersionId)
                        document_.recordGeometryDelta(created.displayEntityId, before, after);
                }
            }
            // Kalici onay: updateStatus bunu korur (publishStatus aninda ezilir).
            // Bacak olcusu de yazilir — kullanici kaynagin neden kucuk gorunugunu
            // (5 mm, 4 m kolonda ~1 px) anlar.
            solidStatusMessage_ = L"Kaynak katisi olusturuldu: " +
                                  utf8ToWide(created.identification) +
                                  L" (bacak " +
                                  std::to_wstring(static_cast<int>(std::lround(created.size))) +
                                  L" mm, dikis " +
                                  std::to_wstring(static_cast<int>(std::lround(created.length))) +
                                  L" mm)";
            invalidateCanvas();
            return true;
        }
        // Kati uretilemedi: nedeni KALICI durum mesajina yaz. publishStatus tek
        // basina YETMEZ — click handler'dan sonra updateStatus() calisip durum
        // cubugunu bastan kurar ve o mesaji ezer; kullanici "kati gozukmuyor"
        // der ama nedeni goremez. solidStatusMessage_ ise status cubugunda kalir
        // (End Plate / Shear Plate ayni alani kullanir).
        solidStatusMessage_ = L"Kaynak katisi uretilemedi: " +
                              utf8ToWide(w.unsupportedReason.empty()
                                             ? std::string("bilinmeyen neden")
                                             : w.unsupportedReason);
        publishStatus(solidStatusMessage_);
#ifdef _WIN32
        // Durum cubugu satiri uzun ve kirpiliyor; neden KAYBOLMASIN diye modal
        // uyari (uzaktan teshis icin kanitlanmis yontem — skill 3d-cad-viewport).
        MessageBoxW(GetParent(canvas_), solidStatusMessage_.c_str(),
                    L"Kaynak (Weld)", MB_ICONWARNING | MB_OK);
#endif
        document_.addWeld(std::move(w));
        invalidateCanvas();
        return true;
    }
#endif
    document_.pushSnapshot();
    document_.addWeld(std::move(w));
    invalidateCanvas();
    return true;
}

// --- KAYNAK KOMUTU (verb-noun) + KAYNAK SECIMI (Phase W2) --------------------

bool Application::editWeld(std::size_t index, WeldType type, double size, double length,
                           WeldClass cls) {
    if (index >= document_.welds().size()) return false;
    if (size <= 0.0) return false;
    Weld w = document_.welds()[index];
    w.type = type;
    w.size = size;
    w.length = length;
    w.weldClass = cls;
    document_.pushSnapshot();
    const bool ok = document_.setWeld(index, std::move(w));
    if (ok) recomputeWeldGeometry(index);
    invalidateCanvas();
    return ok;
}

#ifdef MM_HAS_OCC
namespace {
// Kaynak katisi yuksek kontrastli YESIL (plaka gri 0x808080, bulon kahve 0x8B592A,
// acik mavi arka plan; eski 0x5B8DB8 celik mavisi arka planla karisiyordu).
constexpr std::uint32_t kWeldSolidColor = 0x00C853u;

// Kaynak katisi + goruntuleme modelini uretir (basariliysa true). `w` ustune
// geometrySupported/origin/direction/normaller yazilir; `solidOut`/`wfOut`
// doldurulur. Basarisizlikta w.unsupportedReason dolar ve false doner.
bool prepareWeldGeometry(Weld& w, Document& doc, OccSolidStore* store,
                         TopoDS_Shape& solidOut, WireframeModel& wfOut) {
    if (!store) return false;
    const auto* mainShape = store->find(w.mainPart);
    const auto* secShape = store->find(w.secondaryPart);
    if (!mainShape || !secShape) {
        w.unsupportedReason = "parca B-Rep geometrisi yok (kaynak kati uretilemedi)";
        return false;
    }
    const double leg = w.sizeIsThroat ? w.size * std::sqrt(2.0) : w.size;
    std::string reason;
    double seamLength = 0.0;
    auto solids = buildWeldSolids(w, *mainShape, *secShape, leg, reason, &seamLength);
    if (seamLength > 0.0) w.length = seamLength;  // gercek dikis uzunlugu
    if (solids.empty()) {
        w.unsupportedReason = reason.empty() ? "kaynak kati uretilemedi" : reason;
        return false;
    }
    // Fuse YOK: dikis katilari compound'da toplanir (Windows OCCT 7.9.3-3 Fuse
    // cokmesi, bkz. compoundOfShapes).
    const TopoDS_Shape fused = compoundOfShapes(solids);
    if (fused.IsNull()) {
        w.unsupportedReason = "kaynak kati birlestirilemedi";
        return false;
    }
    const WeldJunction j = findBestWeldJunction(*mainShape, *secShape, 0.5);
    if (j.valid) {
        w.origin = j.start;
        w.direction = j.direction;
        w.mainNormal = j.mainNormal;
        w.secNormal = j.secNormal;
    }
    w.geometrySupported = true;
    w.unsupportedReason.clear();
    WireframeModel wf = shapeToWireframeWithFaces(fused, 0.15);
    auto props = wf.properties();
    props.trueColor = kWeldSolidColor;
    props.effectiveColor = kWeldSolidColor;
    wf.setProperties(std::move(props));
    solidOut = fused;
    wfOut = std::move(wf);
    return true;
}
}  // namespace

void Application::recomputeWeldGeometry(std::size_t index) {
    if (index >= document_.welds().size()) return;
    Weld w = document_.welds()[index];
    if (w.displayEntityId == kInvalidEntityId) return;  // glif-only: kati yok
    auto* store = occSolidStore();
    if (!store) return;
    const auto di = document_.indexOfEntity(w.displayEntityId);
    if (!di) return;
    // W3-FIX: dosyadan acilan modelde parca B-Rep'leri dustugu icin edit oncesi
    // lazy uret; yoksa kaynak kati sessizce glif'e duser. editWeld snapshot'i
    // zaten acmis durumda — deltalar ayni undo kaydina yazilir.
    ensureCutSolid(w.mainPart);
    ensureCutSolid(w.secondaryPart);
    TopoDS_Shape solid;
    WireframeModel wf;
    if (!prepareWeldGeometry(w, document_, store, solid, wf)) {
        // Kati gecersizlesti: kaydi glif'e dusur, display modelini kaldir.
        w.geometrySupported = false;
        w.displayEntityId = kInvalidEntityId;
        document_.setWeld(index, std::move(w));
        document_.removeModelLeaf(*di);
        return;
    }
    document_.setWeld(index, std::move(w));
    document_.replaceModel(*di, {std::move(wf)});
    const VersionId before = store->activeVersion(w.displayEntityId);
    const VersionId after = store->set(w.displayEntityId, solid);
    if (after != kInvalidVersionId)
        document_.recordGeometryDelta(w.displayEntityId, before, after);
}
#else
void Application::recomputeWeldGeometry(std::size_t) {}
#endif

void Application::beginWeldCommand(WeldType type, double size, double length, WeldClass cls) {
    cancelPendingWeldCommand();
    pendingWeld_ = true;
    pendingWeldType_ = type;
    pendingWeldSize_ = size;
    pendingWeldLength_ = length;
    pendingWeldClass_ = cls;
    selectedModels_.clear();
    selectedCutModifiers_.clear();
    clearWeldSelection();
    invalidateCanvas();
}

void Application::cancelPendingWeldCommand() {
    pendingWeld_ = false;
}

std::optional<std::size_t> Application::selectedWeldIndex() const {
    return selectedWelds_.empty() ? std::nullopt
                                  : std::optional<std::size_t>{selectedWelds_.front()};
}

void Application::selectWeld(std::size_t index) {
    selectedWelds_.clear();
    if (index < document_.welds().size()) selectedWelds_.push_back(index);
    selectedModels_.clear();
    selectedCutModifiers_.clear();
    invalidateCanvas();
}

void Application::clearWeldSelection() {
    selectedWelds_.clear();
}

std::optional<std::size_t> Application::weldGlyphHitAt(int x, int y) const {
    // Kaynak glifi hit-test: her weld.origin ekrana izdusurulur, 12px yaricap.
    // Origin yazilmamissa (eski dosya / kati uretilemeyen kaynak) renderer ile
    // AYNI kural: parca AABB'lerinden TEMAS noktasi (tek kaynak: weldContactOrigin).
    const auto& welds = document_.welds();
    if (welds.empty() || !document_.displayFilter().isVisible(DisplayCategory::Welds))
        return std::nullopt;
    RECT client{}; GetClientRect(canvas_, &client);
    for (std::size_t wi = 0; wi < welds.size(); ++wi) {
        const auto& w = welds[wi];
        Vec3 weldOrigin = w.origin;
        if (w.origin.x == 0.0 && w.origin.y == 0.0 && w.origin.z == 0.0 &&
            w.direction.x == 1.0 && w.direction.y == 0.0 && w.direction.z == 0.0) {
            const auto ia = document_.indexOfEntity(w.mainPart);
            const auto ib = document_.indexOfEntity(w.secondaryPart);
            const auto& bounds = document_.modelBounds();
            if (!ia || !ib || *ia >= bounds.size() || *ib >= bounds.size()) continue;
            weldOrigin = weldContactOrigin(bounds[*ia].minimum, bounds[*ia].maximum,
                                           bounds[*ib].minimum, bounds[*ib].maximum);
        }
        const Vec2 px = mode_ == EditMode::Draw2D
            ? camera_.project2D(weldOrigin, std::max(1L, client.right),
                                std::max(1L, client.bottom))
            : camera_.project(weldOrigin, std::max(1L, client.right),
                              std::max(1L, client.bottom));
        const double dx = px.x - static_cast<double>(x);
        const double dy = px.y - static_cast<double>(y);
        if (dx * dx + dy * dy <= 12.0 * 12.0) return wi;
    }
    return std::nullopt;
}

bool Application::toggleWeldSelectionAt(int x, int y) {
    const auto hit = weldGlyphHitAt(x, y);
    if (!hit) return false;
    const std::size_t wi = *hit;
    const auto existing = std::find(selectedWelds_.begin(), selectedWelds_.end(), wi);
    if (existing == selectedWelds_.end()) selectedWelds_.push_back(wi);
    else selectedWelds_.erase(existing);
    if (!selectedWelds_.empty()) { selectedModels_.clear(); selectedCutModifiers_.clear(); }
    invalidateCanvas();
    return true;
}

void Application::setDisplayFilter(const DisplayFilter& filter) {
    displayFilter_ = filter;
    if (!document_.setDisplayFilter(filter)) return;
    if (!canvas_) return; // acilis: pencere henuz yok, yalniz filtre kaydedilir
    // Gizlenen nesneler secimde kalmasin (gorunmeyen secim tasinip silinebilirdi).
    selectedModels_.erase(std::remove_if(selectedModels_.begin(), selectedModels_.end(),
                                         [this](std::size_t i) {
                                             return i >= document_.models().size() ||
                                                    !document_.effectiveProperties(i).visible;
                                         }),
                          selectedModels_.end());
    if (!filter.isVisible(DisplayCategory::Welds)) selectedWelds_.clear();
    if (!filter.isVisible(DisplayCategory::Cuts)) {
        selectedCutModifiers_.clear();
        hoverCutModifier_.reset();
    }
    if (hoverModel_ && (*hoverModel_ >= document_.models().size() ||
                        !document_.effectiveProperties(*hoverModel_).visible))
        hoverModel_.reset();
    const std::size_t hidden = filter.hiddenCount();
    publishStatus(hidden == 0
                      ? std::wstring(L"Görünüm ayarları: tüm nesne türleri görünür")
                      : L"Görünüm ayarları: " + std::to_wstring(hidden) +
                            L" nesne türü gizli");
    updateGumball();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

std::string Application::selectedEntityProfile() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return {};
    return document_.models()[selectedModels_.front()].properties().profileName;
}

std::string Application::selectedEntityLayer() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return {};
    return document_.models()[selectedModels_.front()].properties().layer;
}

int Application::selectedEntityColorIndex() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return -1;
    const auto& props = document_.models()[selectedModels_.front()].properties();
    // trueColor YOK = BYLAYER: palette[0] ("ByLayer") gosterilir. Eskiden
    // sentinel (0xFFFFFFFF) hicbir ogeyle eslesmiyordu ve -1 donuyordu, yani
    // props panelindeki Renk satiri secili elemanin rengini YANSITMIYORDU.
    if (!props.trueColor) return 0;
    for (std::size_t i = 0; i < colorChoices.size(); ++i)
        if (colorChoices[i].color && *colorChoices[i].color == *props.trueColor)
            return static_cast<int>(i);
    return -1;
}

std::string Application::selectedEntityLineType() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return {};
    return document_.models()[selectedModels_.front()].properties().lineType;
}

double Application::selectedEntityProfileRotation() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return 0.0;
    return document_.models()[selectedModels_.front()].properties().profileRotation;
}

bool Application::selectedEntityColumnLevels(double& top, double& bottom) const {
    // Secili eleman profilli ve DUSEY ise ust/alt kotu dondurur (props
    // panelindeki Kolon Us/Alt satirlarinin secimi yansitmasi icin).
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return false;
    const auto& model = document_.models()[selectedModels_.front()];
    if (model.faces().empty()) return false;
    const auto& props = model.properties();
    if (props.profileName.empty()) return false;
    const double dx = props.axisToX - props.axisFromX;
    const double dy = props.axisToY - props.axisFromY;
    const double dz = props.axisToZ - props.axisFromZ;
    if (std::abs(dz) < std::sqrt(dx * dx + dy * dy)) return false;
    bottom = props.axisFromZ < props.axisToZ ? props.axisFromZ : props.axisToZ;
    top = props.axisFromZ < props.axisToZ ? props.axisToZ : props.axisFromZ;
    return true;
}

bool Application::applyColumnLevels(double top, double bottom) {
    // TEK YOL: deger her durumda sonraki kolon yerlesimi icin saklanir;
    // secim varsa secili kolona da uygulanir (ENTER ve UYGULA ayni yol).
    setColumnProps(top, bottom, columnMaterial_);
    if (!hasSelection()) return true;
    // NO-OP KORUMASI: secili kolonun kotu zaten budur (ornek: kullanici spin
    // kutusuna tiklayip baska yere tiklar → editingFinished ayni degerle
    // gelir). O durumda yeniden uretime ve BOS geri-alma kaydina gerek yok;
    // yoksa Ctrl+Z hicbir sey yapmiyor gibi gorunur.
    double currentTop = 0.0;
    double currentBottom = 0.0;
    if (selectedEntityColumnLevels(currentTop, currentBottom)) {
        const double eps = 1e-6;
        if (std::abs(currentTop - top) <= eps && std::abs(currentBottom - bottom) <= eps)
            return true;
    }
    return setSelectedEntityColumnLevels(top, bottom);
}

#ifdef MM_HAS_OCC

void Application::setSelectedEntityProfileRotation(double degrees, bool openUndo) {
    // TOPLU ROTASYON: secimdeki TUM profilli uyelere ayni aci uygulanir
    // (override). Her kati kendi ekseninde yeniden uretilir; eksen
    // koordinatlari katinin uzerinde tasindigindan indeks kaymalari ve
    // yanlis nesne eslesmesi soz konusu olamaz. Eski dosyalarda secilen
    // eksen cizgisi, uc noktalariyla partner katiya yonlendirilir.
    if (selectedModels_.empty()) return;
    ensureProfileCatalog();

    // 1) Hedefleri topla: secimdeki her oge -> islenecek KATI indeksi.
    //    Cizgi secildiyse partner kati bulunur; kati dogrudan hedeftir.
    std::vector<std::size_t> targets;
    for (const auto selIdx : selectedModels_) {
        if (selIdx >= document_.models().size()) continue;
        std::size_t target = selIdx;
        const auto& sel = document_.models()[selIdx];
        if (sel.faces().empty() && sel.vertices().size() == 2 && sel.edges().size() == 1) {
            const Vec3 lf = sel.vertices()[0];
            const Vec3 lt = sel.vertices()[1];
            bool found = false;
            for (std::size_t i = 0; i < document_.models().size(); ++i) {
                const auto& m = document_.models()[i];
                if (m.faces().empty() || m.properties().profileName.empty()) continue;
                const Vec3 af(m.properties().axisFromX, m.properties().axisFromY,
                              m.properties().axisFromZ);
                const Vec3 at(m.properties().axisToX, m.properties().axisToY,
                              m.properties().axisToZ);
                const bool fwd = std::abs(af.x - lf.x) < 1e-6 && std::abs(af.y - lf.y) < 1e-6 &&
                    std::abs(af.z - lf.z) < 1e-6 && std::abs(at.x - lt.x) < 1e-6 &&
                    std::abs(at.y - lt.y) < 1e-6 && std::abs(at.z - lt.z) < 1e-6;
                const bool rev = std::abs(af.x - lt.x) < 1e-6 && std::abs(af.y - lt.y) < 1e-6 &&
                    std::abs(af.z - lt.z) < 1e-6 && std::abs(at.x - lf.x) < 1e-6 &&
                    std::abs(at.y - lf.y) < 1e-6 && std::abs(at.z - lf.z) < 1e-6;
                if (fwd || rev) { target = i; found = true; break; }
            }
            if (!found) continue; // profilsiz cizgi — rotasyon islemi yok
        }
        const auto& m = document_.models()[target];
        if (m.properties().profileName.empty()) continue;
        bool dup = false;
        for (const auto t : targets) if (t == target) { dup = true; break; }
        if (!dup) targets.push_back(target);
    }
    if (targets.empty()) return;
    // KARARLI KIMLIK: hedeflerin kimligini SIMDI yakala. Asagida eski dosya
    // temizligi (adim 4) cizgi siler ve INDEKSLERI kaydirir; kimlik kaymaz,
    // bu yuzden secim sonunda KIMLIKTEN yeniden cozulur.
    std::vector<EntityId> targetIds;
    targetIds.reserve(targets.size());
    for (const auto t : targets) targetIds.push_back(document_.modelId(t));

    // 2) Hedeflerin mevcut ozelliklerini kopyala (dongu ici degisimlere dayanikli)
    struct TargetInfo {
        std::string profileName;
        std::string material, lineType, layer;
        std::optional<std::uint32_t> trueColor; int colorIndex;
        std::int64_t profileSourceLine;
        double axisFrom[3], axisTo[3];
        double sectionNormal[3]; // kesit referans normali (yeniden uretimde korunur)
        double profileRotation{0.0}; // ESKI aci (agirlik merkezi sabitligi icin)
        SectionAnchor sectionAnchor{SectionAnchor::Top}; // ankraj korunur
    };
    std::vector<TargetInfo> infos;
    infos.reserve(targets.size());
    for (const auto t : targets) {
        const auto& props = document_.models()[t].properties();
        TargetInfo info;
        info.profileName = props.profileName;
        info.material = props.material;
        info.lineType = props.lineType;
        info.layer = props.layer;
        info.trueColor = props.trueColor;
        info.colorIndex = props.colorIndex;
        info.profileSourceLine = props.profileSourceLine;
        info.axisFrom[0] = props.axisFromX; info.axisFrom[1] = props.axisFromY;
        info.axisFrom[2] = props.axisFromZ;
        info.axisTo[0] = props.axisToX; info.axisTo[1] = props.axisToY;
        info.axisTo[2] = props.axisToZ;
        // Referans normal KATIYLA SAKLANIR; yeniden uretim ayni degeri kullanir.
        info.sectionNormal[0] = props.sectionNormalX;
        info.sectionNormal[1] = props.sectionNormalY;
        info.sectionNormal[2] = props.sectionNormalZ;
        info.profileRotation = props.profileRotation;
        info.sectionAnchor = props.sectionAnchor;
        infos.push_back(std::move(info));
    }

    // 3) Her hedefi kendi ekseninde yeniden uret ve YERINE koy.
    if (openUndo) pushUndoSnapshot();
    std::size_t applied = 0;
    for (std::size_t k = 0; k < targets.size(); ++k) {
        const auto& info = infos[k];
        const auto* profile = mm::findProfile(profileCatalog_, info.profileName);
        if (!profile) continue;
        const Vec3 from{info.axisFrom[0], info.axisFrom[1], info.axisFrom[2]};
        const Vec3 to{info.axisTo[0], info.axisTo[1], info.axisTo[2]};
        if (std::abs(to.x - from.x) + std::abs(to.y - from.y) +
            std::abs(to.z - from.z) < 1e-9) continue;
        // AGIRLIK MERKEZI SABITLIGI (kullanici sarti): aci degisince kesit kendi
        // agirlik merkezi etrafinda doner, uye merkezi YER DEGISTIRMEZ. Top/Bottom
        // ankrajli kesitte merkez eksenden ofsetli oldugu icin yeni aciyla merkez
        // kayardi; eski merkezi korumak icin eksen ters yonde kaydirilir.
        Vec3 effFrom = from, effTo = to;
        const Vec3 shift = mm::profileRotationCentroidShift(
            *profile, info.sectionAnchor,
            Vec3{to.x - from.x, to.y - from.y, to.z - from.z},
            Vec3{info.sectionNormal[0], info.sectionNormal[1], info.sectionNormal[2]},
            info.profileRotation, degrees);
        if (std::abs(shift.x) > 1e-12 || std::abs(shift.y) > 1e-12 ||
            std::abs(shift.z) > 1e-12) {
            effFrom = Vec3{from.x + shift.x, from.y + shift.y, from.z + shift.z};
            effTo = Vec3{to.x + shift.x, to.y + shift.y, to.z + shift.z};
        }
        const TopoDS_Shape solid = mm::extrudeProfileSolid(
            *profile, effFrom, effTo, degrees,
            Vec3{info.sectionNormal[0], info.sectionNormal[1], info.sectionNormal[2]},
            info.sectionAnchor);
        if (solid.IsNull()) continue;
        auto solidModel = mm::shapeToWireframeWithFaces(solid, 0.15);
        auto solidProps = solidModel.properties();
        solidProps.profileName = info.profileName;
        solidProps.profileRotation = degrees;
        solidProps.profileSourceLine = info.profileSourceLine;
        solidProps.axisFromX = effFrom.x; solidProps.axisFromY = effFrom.y;
        solidProps.axisFromZ = effFrom.z;
        solidProps.axisToX = effTo.x; solidProps.axisToY = effTo.y;
        solidProps.axisToZ = effTo.z;
        solidProps.sectionNormalX = info.sectionNormal[0];
        solidProps.sectionNormalY = info.sectionNormal[1];
        solidProps.sectionNormalZ = info.sectionNormal[2];
        solidProps.sectionAnchor = info.sectionAnchor;
        solidProps.material = info.material;
        solidProps.trueColor = info.trueColor;
        solidProps.colorIndex = info.colorIndex;
        solidProps.lineType = info.lineType;
        solidProps.layer = info.layer;
        solidModel.setProperties(std::move(solidProps));
        document_.replaceModel(targets[k], {std::move(solidModel)});
        putOccSolid(targets[k], solid);
        ++applied;
    }

    // 4) Eski dosya temizligi: hedef eksenlerle cakisan cizgileri sil.
    {
        std::vector<std::size_t> staleLines;
        for (std::size_t i = 0; i < document_.models().size(); ++i) {
            const auto& m = document_.models()[i];
            if (m.vertices().size() != 2 || m.edges().size() != 1) continue;
            bool isTarget = false;
            for (const auto& info : infos) {
                const Vec3 af(info.axisFrom[0], info.axisFrom[1], info.axisFrom[2]);
                const Vec3 at(info.axisTo[0], info.axisTo[1], info.axisTo[2]);
                const Vec3 lf = m.vertices()[0];
                const Vec3 lt = m.vertices()[1];
                const bool fwd = std::abs(lf.x - af.x) < 1e-6 && std::abs(lf.y - af.y) < 1e-6 &&
                    std::abs(lf.z - af.z) < 1e-6 && std::abs(lt.x - at.x) < 1e-6 &&
                    std::abs(lt.y - at.y) < 1e-6 && std::abs(lt.z - at.z) < 1e-6;
                const bool rev = std::abs(lf.x - at.x) < 1e-6 && std::abs(lf.y - at.y) < 1e-6 &&
                    std::abs(lf.z - at.z) < 1e-6 && std::abs(lt.x - af.x) < 1e-6 &&
                    std::abs(lt.y - af.y) < 1e-6 && std::abs(lt.z - af.z) < 1e-6;
                if (fwd || rev) { isTarget = true; break; }
            }
            if (isTarget) staleLines.push_back(i);
        }
        if (!staleLines.empty()) {
            // KARARLI KIMLIK sayesinde YENIDEN ESLEME GEREKMEZ: silinen
            // cizgilerin occShapes_ kaydi yoktur ve kati KIMLIKLERI silme
            // sirasinda kaymaz (indeks gibi degil). Eski indeks-tabanli
            // yeniden esleme yalniz profilli+yuzlu katilari tasirdi; kutu/
            // silindir/boolean sekillerini SESSIZCE DUSURURDU (Phase 1 #4).
            document_.deleteModels(staleLines);
        }
    }

    // Secim, silme sonrasi indeks kaymasindan ETKILENMESIN: KIMLIKTEN coz.
    // (targets indeksleri adim 4'teki silme ile kaymis olabilir.)
    {
        std::vector<std::size_t> keptTargets;
        keptTargets.reserve(targetIds.size());
        for (const EntityId id : targetIds) {
            if (const auto index = document_.indexOfEntity(id)) keptTargets.push_back(*index);
        }
        selectedModels_ = std::move(keptTargets);
    }
    {
        FILE* rotationDiag = fopen("model-maker-render.log", "a");
        if (rotationDiag) {
            fprintf(rotationDiag, "ROTATION-BULK deg=%.1f applied=%zu\n",
                    degrees, applied);
            fclose(rotationDiag);
        }
    }
    // T-12b (onayli 2026-11-17): PROFIL DONUSU kesit geometrisini degistirir;
    // bagli komponentlerin (yerlesik + paket) levha/bulon/delikleri ESKI kesitle
    // uretilmis kalirsa baglanti geometrisi tutmaz. Olculdu: donus sonrasi
    // levhalar maxDelta 0 (hic degismiyor), degisim ancak kayit/ac sonrasi
    // geliyordu (253 mm kayma). P-2 kurali: uye degisince bagli bilesen YENIDEN
    // URETILIR. Donus ayni acik undo kaydinda oldugu icin TEK undo adimi donusu
    // ve bilesenleri birlikte geri alir.
    // FAIL-CLOSED: hazirlik/commit basarisizsa cagrilan taraf acik kaydi geri
    // alir (DONUS DAHIL) + Turkce uyari verir; yarim geometri KALMAZ.
    if (applied > 0) {
        std::vector<EntityId> rotatedIds;
        rotatedIds.reserve(targetIds.size());
        for (const EntityId id : targetIds)
            if (document_.indexOfEntity(id)) rotatedIds.push_back(id);
        if (!recomputeEndPlateConnectionsFor(rotatedIds)) return;
        if (!recomputeComponentInstancesFor(rotatedIds)) return;
    }
    updateControls();
    invalidateCanvas();
}

std::vector<EntityId> Application::reanchorSecondaryMembers(
    const std::vector<ColumnLevelChange>& changes) {
    // H-8: kotu degisen kolona BAGLI ikincil uyelerin (kiris/mertek) baglanti
    // ucu, eski kolon TEPESINE ya da DIBINE oturuyorsa yeni kota sabitlenir
    // (Tekla dugum davranisi). Orta-kot baglantilari (Fin Plate gibi) DEGIL,
    // yalnizca bilesen recompute'u ile yenilenir.
    std::vector<EntityId> reanchored;
    if (changes.empty()) return reanchored;
    ensureProfileCatalog();

    const auto isChangedColumn = [&](EntityId id) {
        for (const auto& c : changes)
            if (c.id == id) return true;
        return false;
    };
    const auto anchorFor = [](const ColumnLevelChange& c,
                              const Vec3& conn) -> std::optional<Vec3> {
        constexpr double tol = 20.0;  // mm — tıklama/snap yuvarlama payi
        const auto nearPoint = [&](const Vec3& q) {
            return std::abs(conn.x - q.x) <= tol && std::abs(conn.y - q.y) <= tol &&
                   std::abs(conn.z - q.z) <= tol;
        };
        if (nearPoint(Vec3{c.x, c.y, c.oldTop})) return Vec3{c.x, c.y, c.newTop};
        if (nearPoint(Vec3{c.x, c.y, c.oldBottom})) return Vec3{c.x, c.y, c.newBottom};
        return std::nullopt;
    };
    const auto reanchorMember = [&](EntityId memberId) {
        if (memberId == kInvalidEntityId) return;
        if (std::find(reanchored.begin(), reanchored.end(), memberId) !=
            reanchored.end())
            return;
        const auto mi = document_.indexOfEntity(memberId);
        if (!mi || *mi >= document_.models().size()) return;
        const auto& m = document_.models()[*mi];
        const auto& p = m.properties();
        if (m.faces().empty() || p.profileName.empty()) return;
        Vec3 from{p.axisFromX, p.axisFromY, p.axisFromZ};
        Vec3 to{p.axisToX, p.axisToY, p.axisToZ};
        // Baglanti ucu: degisen kolonun ESKI orta noktasina en yakin ucu al;
        // yalnizca o uc kolonun eski uc noktasindaysa yeni kota sabitle.
        bool moved = false;
        for (const auto& c : changes) {
            const Vec3 mid{c.x, c.y, (c.oldTop + c.oldBottom) * 0.5};
            const auto d2 = [](const Vec3& a, const Vec3& b) {
                const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                return dx * dx + dy * dy + dz * dz;
            };
            const bool fromNear = d2(from, mid) <= d2(to, mid);
            const Vec3 conn = fromNear ? from : to;
            if (const auto anchor = anchorFor(c, conn)) {
                if (fromNear) from = *anchor; else to = *anchor;
                moved = true;
                break;
            }
        }
        if (!moved) return;
        // Katiyi yeni eksenden yeniden uret (profil/rotasyon/referans normal/
        // stil/AD korunur; kimlik 1:1 korunur).
        const auto* profile = mm::findProfile(profileCatalog_, p.profileName);
        if (!profile) return;
        const TopoDS_Shape solid = mm::extrudeProfileSolid(
            *profile, from, to, p.profileRotation,
            Vec3{p.sectionNormalX, p.sectionNormalY, p.sectionNormalZ},
            p.sectionAnchor);
        if (solid.IsNull()) return;
        auto solidModel = mm::shapeToWireframeWithFaces(solid, 0.15);
        auto sp = solidModel.properties();
        sp.profileName = p.profileName;
        sp.profileRotation = p.profileRotation;
        sp.profileSourceLine = p.profileSourceLine;
        sp.axisFromX = from.x; sp.axisFromY = from.y; sp.axisFromZ = from.z;
        sp.axisToX = to.x; sp.axisToY = to.y; sp.axisToZ = to.z;
        sp.sectionNormalX = p.sectionNormalX;
        sp.sectionNormalY = p.sectionNormalY;
        sp.sectionNormalZ = p.sectionNormalZ;
        sp.sectionAnchor = p.sectionAnchor;
        sp.material = p.material;
        sp.trueColor = p.trueColor;
        sp.colorIndex = p.colorIndex;
        sp.lineType = p.lineType;
        sp.layer = p.layer;
        sp.name = p.name;
        sp.finish = p.finish;
        solidModel.setProperties(std::move(sp));
        document_.replaceModel(*mi, {std::move(solidModel)});
        putOccSolid(*mi, solid);
        // Kendi kesme zinciri (fitting/bolton kesmeleri) yeni tabana uygulanir.
        recomputeCutTarget(memberId);
        reanchored.push_back(memberId);
    };

    for (const auto& epc : document_.endPlateConnections())
        if (isChangedColumn(epc.mainPart)) reanchorMember(epc.secondaryPart);
    for (const auto& rec : document_.componentInstances()) {
        if (rec.orphan) continue;
        if (isChangedColumn(rec.mainPart))
            for (const EntityId sid : rec.secondaryParts) reanchorMember(sid);
    }
    return reanchored;
}

bool Application::setSelectedEntityColumnLevels(double top, double bottom, bool openUndo) {
    // KULLANICI: "props taki ozellikler secili elemana saglikli uygulanmiyor,
    // ozellikle KOLON BOYUNU degistirmiyor". Props panelindeki Kolon Us
    // Alt kutulari eskiden YALNIZCA sonraki kolon yerlesimi icin saklaniyordu
    // (setColumnProps) — secili kolona hic dokunmuyordu. Bu metot secili
    // DUSEY profilli elemanin iki ucunun Z kotunu bottom/top yapip katiyi
    // yeniden uretir; profil, rotasyon, kesit referans normali ve stil
    // (malzeme/renk/katman/cizgi tipi) KORUNUR. TEK undo adimi.
    // H-8: kot degisince bagli bilesenler (End Plate/Haunch) AYNI kayitta
    // yeniden uretilir; kolon tepesine oturan ikincil uye uclari yeni kota
    // sabitlenir (Tekla gibi). Basarisizlikta islem geri alinir, false doner.
    if (selectedModels_.empty()) return true;
    if (!(top > bottom)) {
        publishStatus(L"Kolon ust kotu alt kottan buyuk olmali.");
        return false;
    }
    ensureProfileCatalog();

    // Hedefleri once KOPYALA (replaceModel dongu icinde modeli degistirir;
    // referans tutmak sarkma yaratir). Eslesme indeksle yapilir — delta=0.
    struct Target {
        std::size_t index{};
        double x{}, y{};
        double rotation{};
        double sectionNormal[3]{};
        SectionAnchor sectionAnchor{SectionAnchor::Top};
    };
    std::vector<Target> targets;
    for (const auto selIdx : selectedModels_) {
        if (selIdx >= document_.models().size()) continue;
        const auto& model = document_.models()[selIdx];
        const auto& props = model.properties();
        if (model.faces().empty() || props.profileName.empty()) continue;
        const double dx = props.axisToX - props.axisFromX;
        const double dy = props.axisToY - props.axisFromY;
        const double dz = props.axisToZ - props.axisFromZ;
        // Kolon kotlari yalniz DUSEY (veya baskin dikey) elemanlarda anlamli:
        // yatay kiriste uclarin Z'sini degistirmek elemani egip bozardi.
        if (std::abs(dz) < std::sqrt(dx * dx + dy * dy)) continue;
        Target target;
        target.index = selIdx;
        target.x = props.axisFromX;
        target.y = props.axisFromY;
        target.rotation = props.profileRotation;
        target.sectionNormal[0] = props.sectionNormalX;
        target.sectionNormal[1] = props.sectionNormalY;
        target.sectionNormal[2] = props.sectionNormalZ;
        target.sectionAnchor = props.sectionAnchor;
        targets.push_back(target);
    }
    if (targets.empty()) {
        publishStatus(L"Kolon kotlari icin dusey profilli bir eleman secin "
                      L"(yatay kirise uygulanmaz).");
        return false;
    }

    if (openUndo) pushUndoSnapshot();
    std::size_t applied = 0;
    std::vector<EntityId> changedIds;             // H-8: bilesen recompute girdisi
    std::vector<ColumnLevelChange> levelChanges;  // H-8: reanchor girdisi
    for (const auto& target : targets) {
        // Stil alanlari replaceModel'DEN ONCE kopyalanir.
        const auto& props = document_.models()[target.index].properties();
        const std::string profileName = props.profileName;
        const std::string material = props.material;
        const std::string lineType = props.lineType;
        const std::string layer = props.layer;
        const std::string name = props.name;
        const std::string finish = props.finish;
        const std::optional<std::uint32_t> trueColor = props.trueColor;
        const int colorIndex = props.colorIndex;
        const std::int64_t profileSourceLine = props.profileSourceLine;
        const double rotation = props.profileRotation;
        // H-8: ESKI uc kotlari reanchor icin SIMDI yakala (yeniden uretim
        // oncesi; yoksa eski konum bilinemez).
        const double oldTop = std::max(props.axisFromZ, props.axisToZ);
        const double oldBottom = std::min(props.axisFromZ, props.axisToZ);

        const auto* profile = mm::findProfile(profileCatalog_, profileName);
        if (!profile) continue;
        const Vec3 from{target.x, target.y, bottom};
        const Vec3 to{target.x, target.y, top};
        const TopoDS_Shape solid = mm::extrudeProfileSolid(
            *profile, from, to, rotation,
            Vec3{target.sectionNormal[0], target.sectionNormal[1],
                 target.sectionNormal[2]},
            target.sectionAnchor);
        if (solid.IsNull()) continue;
        auto solidModel = mm::shapeToWireframeWithFaces(solid, 0.15);
        auto solidProps = solidModel.properties();
        solidProps.profileName = profileName;
        solidProps.profileRotation = rotation;
        solidProps.profileSourceLine = profileSourceLine;
        solidProps.axisFromX = from.x; solidProps.axisFromY = from.y;
        solidProps.axisFromZ = from.z;
        solidProps.axisToX = to.x; solidProps.axisToY = to.y; solidProps.axisToZ = to.z;
        solidProps.sectionNormalX = target.sectionNormal[0];
        solidProps.sectionNormalY = target.sectionNormal[1];
        solidProps.sectionNormalZ = target.sectionNormal[2];
        solidProps.sectionAnchor = target.sectionAnchor;
        solidProps.material = material;
        solidProps.trueColor = trueColor;
        solidProps.colorIndex = colorIndex;
        solidProps.lineType = lineType;
        solidProps.layer = layer;
        solidProps.name = name;      // H-8: ad/yuzey islemi kot degisiminde korunur
        solidProps.finish = finish;
        solidModel.setProperties(std::move(solidProps));
        document_.replaceModel(target.index, {std::move(solidModel)});
        putOccSolid(target.index, solid);
        changedIds.push_back(document_.modelId(target.index));
        ColumnLevelChange change;
        change.id = document_.modelId(target.index);
        change.x = target.x;
        change.y = target.y;
        change.oldTop = oldTop;
        change.oldBottom = oldBottom;
        change.newTop = top;
        change.newBottom = bottom;
        levelChanges.push_back(change);
        ++applied;
    }
    if (applied == 0) {
        publishStatus(L"Kolon kotlari uygulanmadi (profil/BRep bulunamadi).");
        return true;
    }
    // H-8: bagli bilesenler kolonu izler — ikincil uye uclari yeni kota
    // sabitlenir, End Plate + parametrik bilesenler AYNI TEK geri-alma
    // kaydinda yeniden uretilir. Basarisizlikta tum islem geri alinir.
    const std::vector<EntityId> reanchored = reanchorSecondaryMembers(levelChanges);
    changedIds.insert(changedIds.end(), reanchored.begin(), reanchored.end());
    appendStartupLog(L"[H-8] kolon koti degisti: " + std::to_wstring(applied) +
                     L" kolon, " + std::to_wstring(reanchored.size()) +
                     L" bagli uye yeniden sabitlendi");
    if (!recomputeEndPlateConnectionsFor(changedIds)) {
        // Callee acik kaydi geri aldi + durum mesaji verdi.
        return false;
    }
    if (!recomputeComponentInstancesFor(changedIds)) {
        return false;
    }
    publishStatus(L"Kolon kotlari guncellendi");
    updateControls();
    invalidateCanvas();
    return true;
}

// H-10: CAP LEVHASI BOSLUGU KOLON BOYUNU DEGISTIRIR.
//
// Kullanici istegi (2026-11-09): "kolon cap yeri degisince kolon ustune gore
// uzayip kisalmali". topPlateGap motor tarafinda levha konumunu degistirmez;
// KOLONUN KENDI ust ucu gap kadar kaydirilir ve cap levhasi yeni tepeye oturur
// (levha havada kalmaz). Cagiran acik undo kaydinin sahibidir: burada
// pushUndoSnapshot/rollbackOpenRecord CAGRILMAZ - boylece kolon boyu + bilesen
// yeniden uretimi TEK geri-alma adimi olur.
bool Application::shiftColumnTopNoUndo(EntityId columnId, double deltaZ) {
    if (std::abs(deltaZ) < 1e-9) return false;
    const auto idx = document_.indexOfEntity(columnId);
    if (!idx) return false;
    const auto& model = document_.models()[*idx];
    const auto& props = model.properties();
    if (model.faces().empty() || props.profileName.empty()) return false;

    Vec3 from{props.axisFromX, props.axisFromY, props.axisFromZ};
    Vec3 to{props.axisToX, props.axisToY, props.axisToZ};
    const double dx = to.x - from.x;
    const double dy = to.y - from.y;
    const double dz = to.z - from.z;
    // Yalniz DUSEY (baskin dikey) eleman: yatay kirisin ucunu Z'de kaydirmak
    // elemani eger/bukerdi (setSelectedEntityColumnLevels ile ayni kural).
    if (std::abs(dz) < std::sqrt(dx * dx + dy * dy)) return false;
    if (dz >= 0.0) to.z += deltaZ; else from.z += deltaZ;
    if (std::abs(to.z - from.z) < 50.0) return false;  // dejenere boy

    const auto* profile = mm::findProfile(profileCatalog_, props.profileName);
    if (!profile) return false;
    const TopoDS_Shape solid = mm::extrudeProfileSolid(
        *profile, from, to, props.profileRotation,
        Vec3{props.sectionNormalX, props.sectionNormalY, props.sectionNormalZ},
        props.sectionAnchor);
    if (solid.IsNull()) return false;

    auto solidModel = mm::shapeToWireframeWithFaces(solid, 0.15);
    auto sp = solidModel.properties();
    sp.profileName = props.profileName;
    sp.profileRotation = props.profileRotation;
    sp.profileSourceLine = props.profileSourceLine;
    sp.axisFromX = from.x; sp.axisFromY = from.y; sp.axisFromZ = from.z;
    sp.axisToX = to.x; sp.axisToY = to.y; sp.axisToZ = to.z;
    sp.sectionNormalX = props.sectionNormalX;
    sp.sectionNormalY = props.sectionNormalY;
    sp.sectionNormalZ = props.sectionNormalZ;
    sp.sectionAnchor = props.sectionAnchor;
    sp.material = props.material;
    sp.trueColor = props.trueColor;
    sp.colorIndex = props.colorIndex;
    sp.lineType = props.lineType;
    sp.layer = props.layer;
    sp.name = props.name;
    sp.finish = props.finish;
    solidModel.setProperties(std::move(sp));
    document_.replaceModel(*idx, {std::move(solidModel)});
    putOccSolid(*idx, solid);
    // Kendi kesme zinciri (fitting/bolton) yeni tabana uygulanir.
    recomputeCutTarget(columnId);
    return true;
}

#else // !MM_HAS_OCC - kati (BRep) profil rotasyonu yok

void Application::setSelectedEntityProfileRotation(double, bool) {
    // OCC kapali (vcpkg/OCCT yok): kati yeniden uretilemez, komut etkisiz.
    publishStatus(L"Kati profil rotasyonu icin OpenCASCADE gerekli (OCC kapali)");
}

bool Application::setSelectedEntityColumnLevels(double, double, bool) {
    publishStatus(L"Kolon kotu degisikligi icin OpenCASCADE gerekli (OCC kapali)");
    return false;
}

bool Application::shiftColumnTopNoUndo(EntityId, double) {
    // OCC kapali: kati yeniden uretilemez; cap boslugu kolon boyunu degistiremez.
    publishStatus(L"Cap levhasi boslugu icin OpenCASCADE gerekli (OCC kapali)");
    return false;
}

// onLeftButtonDown icindeki kati-trim akisi bu metodu korumasiz cagirir;
// govde MM_HAS_OCC blogunda kaldigi icin OCC kapaliyken linker hatasi
// (undefined reference) veriyordu. Stub ile akis sessizce no-op olur.
void Application::performSolidTrimByLine(std::size_t) {
    publishStatus(L"Kati kesme icin OpenCASCADE gerekli (OCC kapali)");
}

#endif // MM_HAS_OCC

std::string Application::selectedEntityMaterial() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return {};
    return document_.models()[selectedModels_.front()].properties().material;
}

std::string Application::selectedEntityName() const {
    if (selectedModels_.empty()) return {};
    const auto& models = document_.models();
    std::string name;
    bool first = true;
    for (const auto index : selectedModels_) {
        if (index >= models.size()) continue;
        const auto current = models[index].properties().name;
        if (first) {
            name = current;
            first = false;
        } else if (current != name) {
            return {}; // coklu secimde farkli deger -> bos
        }
    }
    return name;
}

std::string Application::selectedEntityFinish() const {
    if (selectedModels_.empty()) return {};
    const auto& models = document_.models();
    std::string finish;
    bool first = true;
    for (const auto index : selectedModels_) {
        if (index >= models.size()) continue;
        const auto current = models[index].properties().finish;
        if (first) {
            finish = current;
            first = false;
        } else if (current != finish) {
            return {}; // coklu secimde farkli deger -> bos
        }
    }
    return finish;
}

void Application::setSelectedEntityLineType(const std::string& lineType) {
    if (selectedModels_.empty()) return;
    document_.setModelLineType(selectedModels_, lineType);
    updateControls();
    invalidateCanvas();
}

void Application::setSelectedEntityMaterial(const std::string& material) {
    if (selectedModels_.empty()) return;
    pushUndoSnapshot();
    document_.setModelMaterial(selectedModels_, material);
    updateControls();
    invalidateCanvas();
}

void Application::setSelectedEntityName(const std::string& name) {
    if (selectedModels_.empty()) return;
    pushUndoSnapshot();
    document_.setModelName(selectedModels_, name);
    updateControls();
    invalidateCanvas();
}

void Application::setSelectedEntityFinish(const std::string& finish) {
    if (selectedModels_.empty()) return;
    pushUndoSnapshot();
    document_.setModelFinish(selectedModels_, finish);
    updateControls();
    invalidateCanvas();
}

void Application::applySelectedEntityBatch(const std::string* name, const std::string* finish,
                                           const double* rotationDeg,
                                           const double* columnTop, const double* columnBottom) {
    if (selectedModels_.empty()) return;

    // ON KONTROL: hicbir alan gercekten degismiyorsa bos undo kaydi OLUSMAZ
    // (header sozlesmesi). skip-if-same document katmaninda da var; bu kontrol
    // yalnizca anlamsiz pushSnapshot()'i engeller.
    bool any = false;
    if (name && *name != selectedEntityName()) any = true;
    if (finish && *finish != selectedEntityFinish()) any = true;
    if (rotationDeg &&
        std::fabs(*rotationDeg - selectedEntityProfileRotation()) > 1e-9)
        any = true;
    if (columnTop || columnBottom) {
        double top = 0.0, bottom = 0.0;
        if (selectedEntityColumnLevels(top, bottom)) {
            if (columnTop && std::fabs(*columnTop - top) > 1e-9) any = true;
            if (columnBottom && std::fabs(*columnBottom - bottom) > 1e-9) any = true;
        }
    }
    if (!any) return;

    // TEK geri alma kaydi: tum alanlar birlikte uygulanir, tek Ctrl+Z.
    pushUndoSnapshot();

    if (name) document_.setModelName(selectedModels_, *name);
    if (finish) document_.setModelFinish(selectedModels_, *finish);
    if (rotationDeg)
        setSelectedEntityProfileRotation(*rotationDeg, /*openUndo=*/false);
    if (columnTop || columnBottom) {
        double top = 0.0, bottom = 0.0;
        selectedEntityColumnLevels(top, bottom);  // kismi guncellemede digerini koru
        if (columnTop) top = *columnTop;
        if (columnBottom) bottom = *columnBottom;
        // H-8: basarisizlikta callee ACIK kaydi geri aldi (ad/yuzey/rotasyon
        // dahil tum UYGULA atomik geri doner) ve mesaji verdi; panel asagidaki
        // updateControls ile geri alinmis degerlere doner.
        setSelectedEntityColumnLevels(top, bottom, /*openUndo=*/false);
    }
    updateControls();
    invalidateCanvas();
}

std::string Application::selectedEntityTypeLabel() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return {};
    const auto& model = document_.models()[selectedModels_.front()];
    if (!model.properties().profileName.empty()) return "PROFIL (3B kati)";
    if (model.isFace3D()) return "3DFACE";
    if (model.isPointEntity()) return "NOKTA";
    return "CIZGI";
}

std::string Application::selectedEntityLengthLabel() const {
    if (selectedModels_.empty() ||
        selectedModels_.front() >= document_.models().size())
        return {};
    const auto& model = document_.models()[selectedModels_.front()];
    if (model.vertices().size() < 2) return {};
    const Vec3 a = model.vertices().front();
    const Vec3 b = model.vertices().back();
    const double dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "%.2f mm", length);
    return buffer;
}

int Application::modelCount() const {
    return static_cast<int>(document_.models().size());
}

std::string Application::modelCategory(std::size_t index) const {
    if (index >= document_.models().size()) return {};
    const auto& model = document_.models()[index];
    if (!model.properties().profileName.empty()) return "PROFIL";
    if (model.isFace3D()) return "3DFACE";
    if (model.isPointEntity()) return "NOKTA";
    return "CIZGI";
}

std::string Application::modelDisplayName(std::size_t index) const {
    if (index >= document_.models().size()) return {};
    const auto& model = document_.models()[index];
    const std::string& profile = model.properties().profileName;
    if (!profile.empty()) return profile;
    if (model.isFace3D()) return "3DFACE " + std::to_string(index);
    if (model.isPointEntity()) return "Nokta " + std::to_string(index);
    return "Çizgi " + std::to_string(index);
}

void Application::selectModel(std::size_t index) {
    if (index >= document_.models().size()) return;
    selectedModels_.assign(1, index);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::selectModels(const std::vector<std::size_t>& indices) {
    selectedModels_.clear();
    for (const std::size_t idx : indices)
        if (idx < document_.models().size())
            selectedModels_.push_back(idx);
    selectedCutModifiers_.clear();
    selectedWelds_.clear();
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::focusModel(std::size_t index) {
    selectModel(index);
    focusOnSelection();
}

std::vector<std::string> Application::profileNames() {
    ensureProfileCatalog();
    std::vector<std::string> names;
    names.reserve(profileCatalog_.size());
    for (const auto& profile : profileCatalog_) names.push_back(profile.name);
    // Dogal (sayisal) sira: HEA100 < HEA120 < HEA1000, IPE80 < IPE100.
    // Duz std::sort sozluk sirasi verir (HEA1000 < HEA120) — yanlis gorunum.
    std::sort(names.begin(), names.end(),
              [](const std::string& a, const std::string& b) {
                  return mm::profileNameLess(a, b);
              });
    return names;
}

const std::vector<SteelProfile>& Application::profiles() {
    ensureProfileCatalog();
    return profileCatalog_;
}

void Application::startProfileAssignment() {
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    ensureProfileCatalog();
    if (profileCatalog_.empty()) {
        SetWindowTextW(status_, L"Profil katalogu bulunamadi — Tekla .lis dosyalari yok");
        return;
    }
    profileAssignmentActive_ = true;
    profileInput_.clear();
    SetWindowTextW(status_, L"Profil adı: (Esc = iptal)");
    invalidateCanvas();
}

void Application::commitProfileAssignment() {
    profileAssignmentActive_ = false;
    if (profileInput_.empty()) { updateStatus(); return; }
    // Genis -> UTF-8 (profil adlari ASCII olsa da O gibi karakterler icin)
    char utf8Buffer[128]{};
    WideCharToMultiByte(CP_UTF8, 0, profileInput_.c_str(), -1, utf8Buffer,
                        static_cast<int>(std::size(utf8Buffer)), nullptr, nullptr);
    const std::string name(utf8Buffer);
    profileInput_.clear();
    const auto* profile = mm::findProfile(profileCatalog_, name);
    if (!profile) {
        wchar_t message[160]{};
        std::swprintf(message, std::size(message), L"Profil bulunamadi: %hs", name.c_str());
        SetWindowTextW(status_, message);
        updateStatus();
        return;
    }
    if (document_.models().empty()) {
        SetWindowTextW(status_, L"Once bir cizgi cizin (L)");
        updateStatus();
        return;
    }
    const std::size_t index = document_.models().size() - 1;
    const auto& model = document_.models()[index];
    if (model.vertices().size() != 2 || model.edges().size() != 1) {
        SetWindowTextW(status_, L"Son eklenen nesne cizgi degil — once cizgi cizin (L)");
        updateStatus();
        return;
    }
    document_.setModelProfile({index}, profile->name);
    solidStatusMessage_ = L"";
    wchar_t message[220]{};
    std::swprintf(message, std::size(message),
                  L"%hs atandi: A=%.0f mm², Ix=%.0f cm⁴, Wx=%.0f cm³, G=%.2f kg/m",
                  profile->name.c_str(), profile->crossSectionArea,
                  profile->inertiaX / 1.0e4, profile->sectionModulusX / 1.0e3,
                  profile->weightPerUnitLength);
    SetWindowTextW(status_, message);
    updateControls(); invalidateCanvas();
}

void Application::refreshProfileCombo() {
    ensureProfileCatalog();
    if (!profileCombo_) return;
    SendMessageW(profileCombo_, CB_RESETCONTENT, 0, 0);
    for (const auto& profile : profileCatalog_) {
        wchar_t wide[128]{};
        MultiByteToWideChar(CP_UTF8, 0, profile.name.c_str(), -1, wide,
                            static_cast<int>(std::size(wide)));
        SendMessageW(profileCombo_, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(wide));
    }
    if (!profileCatalog_.empty())
        SendMessageW(profileCombo_, CB_SETCURSEL, 0, 0);
    if (profilePopup_) {
        SendMessageW(profilePopup_, LB_RESETCONTENT, 0, 0);
        for (const auto& profile : profileCatalog_) {
            wchar_t wide[128]{};
            MultiByteToWideChar(CP_UTF8, 0, profile.name.c_str(), -1, wide,
                                static_cast<int>(std::size(wide)));
            SendMessageW(profilePopup_, LB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(wide));
        }
    }
    if (profileButton_ && !profileCatalog_.empty()) {
        wchar_t wide[128]{};
        MultiByteToWideChar(CP_UTF8, 0, profileCatalog_.front().name.c_str(), -1,
                            wide, static_cast<int>(std::size(wide)));
        std::wstring caption = L"Profil: " + std::wstring(wide);
        SetWindowTextW(profileButton_, caption.c_str());
    }
}

void Application::toggleProfilePopup() {
    if (!profilePopup_) return;
    ensureProfileCatalog();
    if (profileCatalog_.empty()) {
        SetWindowTextW(status_, L"Profil katalogu bulunamadi — Tekla .lis dosyalari yok");
        return;
    }
    const bool visible = IsWindowVisible(profilePopup_);
    if (!visible) {
        RECT buttonRect{};
        GetWindowRect(profileButton_, &buttonRect);
        SetWindowPos(profilePopup_, HWND_TOPMOST, buttonRect.left,
                     buttonRect.bottom + 2, 240, 420,
                     SWP_NOACTIVATE);
        ShowWindow(profilePopup_, SW_SHOWNOACTIVATE);
        SetFocus(profilePopup_);
    } else {
        ShowWindow(profilePopup_, SW_HIDE);
    }
}

void Application::applyProfilePopupSelection() {
    if (!profilePopup_) return;
    const LRESULT selection = SendMessageW(profilePopup_, LB_GETCURSEL, 0, 0);
    ShowWindow(profilePopup_, SW_HIDE);
    if (selection < 0 ||
        selection >= static_cast<LRESULT>(profileCatalog_.size())) return;
    assignProfileToSelection(
        profileCatalog_[static_cast<std::size_t>(selection)].name);
}

#ifdef MM_HAS_OCC
void Application::executeSolidTrim(bool keepPositive) {
    FILE* trace = fopen("model-maker-render.log", "a");
    if (trace) {
        fprintf(trace, "TRIM-TRACE index=%zu models=%zu shapes=%zu keepPos=%d\n",
                trimSolidIndex_, document_.models().size(), occSolidCount(),
                keepPositive ? 1 : 0);
        fclose(trace);
    }
    if (trimSolidIndex_ >= document_.models().size()) {
        publishStatus(L"Trim: kati bulunamadi");
        return;
    }
    const auto* found = findOccSolid(trimSolidIndex_);
    if (found == nullptr || found->IsNull()) {
        publishStatus(L"Trim: bu kati icin BRep sekli yok (Boolean/extrude ile olusturun)");
        return;
    }
    const TopoDS_Shape result =
        mm::cutSolidByPlane(*found, trimPlanePoint_, trimPlaneNormal_, keepPositive);
    if (result.IsNull()) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    auto model = mm::shapeToWireframeWithFaces(result, 0.15);
    {
        // Kesim sonucunun yapisal teşhisi (bozuk gorunum avi)
        int faceCount = 0, edgeCount = 0;
        for (TopExp_Explorer faces(result, TopAbs_FACE); faces.More(); faces.Next()) ++faceCount;
        for (TopExp_Explorer edges(result, TopAbs_EDGE); edges.More(); edges.Next()) ++edgeCount;
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) {
            fprintf(diag, "TRIM-RESULT faces=%d edges=%d tessTri=%zu keepPos=%d\n",
                    faceCount, edgeCount, model.faces().size(),
                    keepPositive ? 1 : 0);
            fclose(diag);
        }
    }
    const auto oldProps = document_.models()[trimSolidIndex_].properties();
    auto props = model.properties();
    props.profileName = oldProps.profileName;
    model.setProperties(std::move(props));
    pushUndoSnapshot();
    document_.replaceModel(trimSolidIndex_, {std::move(model)});
    // Yerinde guncelleme: kesilmis sekil AYNI varlik KIMLIGI altina yazilir
    // (belge-sahipli magaza; eski map'teki `found->second = result` karsiligi).
    putOccSolid(trimSolidIndex_, result);
    publishStatus(L"Kati duzlemle kesildi");
    updateControls();
    invalidateCanvas();
}
#endif

void Application::assignProfileToLine(const Vec3& from, const Vec3& to,
                                       const std::string& profileName,
                                       std::optional<Vec3> sectionReference) {
    ensureProfileCatalog();
    const auto* profile = mm::findProfile(profileCatalog_, profileName);
    if (!profile) {
        publishStatus(L"Profil bulunamadı: " + utf8ToWide(profileName));
        return;
    }
    // Cizgiyi ekle, secili yap, mevcut atama akisina birak (ekstrude +
    // kaynak cizgi silme + occShapes eslesmesi ayni kod — kopyalanmaz).
    // Snapshot atama akisinin icindeki addStyledModel/delete zincirinde
    // alinir — burada ek bir snapshot Ctrl+Z'de cift adim yapar.
    document_.addModel(WireframeModel::line(from, to));
    // IS-DUZLEMI (UCS) YONELIMI (Selahattin 2026-10-31): 3 noktayla kurulan
    // egik is-duzleminde atilan profiller WORLD UCS'inde kaliyordu, cunku yeni
    // cizginin kesit referans normali varsayilan (0,0,1) idi. Kesit duzlemi
    // IS-DUZLEMI olmali: referans normal = workPlane_.normal. Boylece kesit
    // duzlem icinde kalir, uye egik duzleme oturur.
    if (!document_.models().empty()) {
        auto& line = document_.mutableModels().back();
        auto props = line.properties();
        const Vec3 n = sectionReference ? *sectionReference : workPlane_.normal;
        if (std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z) &&
            (std::fabs(n.x) > 1e-9 || std::fabs(n.y) > 1e-9 || std::fabs(n.z) > 1e-9)) {
            props.sectionNormalX = n.x;
            props.sectionNormalY = n.y;
            props.sectionNormalZ = n.z;
            line.setProperties(std::move(props));
        }
    }
    selectedModels_.assign(1, document_.models().size() - 1);
    assignProfileToSelection(profile->name);
    selectedModels_.clear();
}

void Application::placeColumn(const Vec3& point) {
    // Kolon: tıklanan nokta alt uctur; profil kesiti Z boyunca
    // Bottom..Top kotlari arasina ekstrude edilir (dik kolon).
    ensureProfileCatalog();
    // Profil: pending secim (profil-cizim modu) varsa o, yoksa onceden
    // atanmis profil yoksa uyari.
    std::string profileName = pendingProfileName_;
    if (profileName.empty()) {
        // Secili nesnede profil varsa onu kullan.
        if (!selectedModels_.empty() && selectedModels_.front() < document_.models().size()) {
            const auto& p = document_.models()[selectedModels_.front()].properties();
            if (!p.profileName.empty()) profileName = p.profileName;
        }
    }
    if (profileName.empty()) {
        publishStatus(L"Kolon icin profil seçin (profil listesinden).");
        return;
    }
    // IS-DUZLEMI (UCS) (Selahattin 2026-10-31): 3 noktayla kurulan egik
    // is-duzleminde kolon WORLD Z boyunca cikariliyordu ("yeni atilan profiller
    // world ucs sinde atiliyor"). Egik duzlemde kolon duzleme DIK olmali:
    // eksen = is-duzlemi NORMALI, uzunluk = alt/ust kot farki.
    const Vec3 planeNormal = workPlane_.normal;
    const bool tiltedPlane = std::fabs(planeNormal.z) < 0.999;
    Vec3 from{point.x, point.y, columnBottomZ_};
    Vec3 to{point.x, point.y, columnTopZ_};
    if (tiltedPlane) {
        const double length = columnTopZ_ - columnBottomZ_;
        if (length <= 0.0) {
            publishStatus(L"Kolon üst kotu alt kottan büyük olmalı.");
            return;
        }
        from = point;
        to = Vec3{point.x + planeNormal.x * length,
                  point.y + planeNormal.y * length,
                  point.z + planeNormal.z * length};
    } else if (to.z <= from.z) {
        publishStatus(L"Kolon üst kotu alt kottan büyük olmalı.");
        return;
    }
    // Egik duzlemde kolon ekseni duzleme DIKTIR; kesit referansi duzlem-ici
    // eksen (workPlane_.u) olmali, yoksa cerceve dejenere olur.
    assignProfileToLine(from, to, profileName,
                        tiltedPlane ? std::optional<Vec3>(workPlane_.u) : std::nullopt);
    // Malzeme atanmis ise katiya isle.
    if (!columnMaterial_.empty()) {
        document_.setModelMaterial({document_.models().size() - 1}, columnMaterial_);
        invalidateCanvas();
    }
}

void Application::assignProfileToSelection(const std::string& profileName) {
    ensureProfileCatalog();
    const auto* profile = mm::findProfile(profileCatalog_, profileName);
    if (!profile) {
        publishStatus(L"Profil bulunamadı: " + utf8ToWide(profileName));
        return;
    }
    if (selectedModels_.empty()) {
        publishStatus(L"Önce çizgiyi Ctrl+tıklama ile seçin, sonra profili seçin.");
        return;
    }
    // SLICE 2d-2b: profil atamasi (setModelProfile ProfileReplace op) + kati
    // yeniden uretimi + bagli End Plate recompute TEK atomik undo kaydinda
    // olsun (HEB300->HEB400 + levha/bulon/delik tek Ctrl+Z adiminda geri alinir).
    pushUndoSnapshot();
    const std::size_t assigned = document_.setModelProfile(selectedModels_, profile->name);
    if (assigned == 0) {
        publishStatus(L"Profil atanamadı — seçili nesne kilitli olabilir.");
        return;
    }
    solidStatusMessage_ = L"";
    {
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) {
            fprintf(diag,
                    "PROFILE-ASSIGN name=%s requested=%zu assigned=%zu "
                    "A=%.0f Ix=%.0f Wx=%.0f G=%.2f\n",
                    profile->name.c_str(), selectedModels_.size(), assigned,
                    profile->crossSectionArea, profile->inertiaX,
                    profile->sectionModulusX, profile->weightPerUnitLength);
            fclose(diag);
        }
    }
    // updateControls() calls updateStatus(), which derives the persistent
    // profile summary from the selected models and publishes it to Qt.
    updateControls();
    invalidateCanvas();
#ifdef MM_HAS_OCC
    // 3B extruded gorsel: secili cizgiler icin profil kesitini cizgi ekseni
    // boyunca extrude edip kati olarak ekle (cizgi merkez eksen kalir).
    {
        // Toplu atama: secili cizgilerin EKSEN KOORDINATLARI once kopyalanir
        // (dongu icinde replace/add/delete indeksleri degistirir; eski
        // indeksler yanlis nesneyi isaret eder — "diger objenin yerinin
        // degismesi" hatasinin nedeni). Eslesme yalniz koordinatla yapilir.
        struct AxisTarget { Vec3 from, to; double rotation; };
        std::vector<AxisTarget> axes;
        for (const auto index : selectedModels_) {
            if (index >= document_.models().size()) continue;
            const auto& model = document_.models()[index];
            if (model.vertices().size() != 2 || model.edges().size() != 1) {
                FILE* assignDiag = fopen("model-maker-render.log", "a");
                if (assignDiag) {
                    fprintf(assignDiag,
                            "ASSIGN-SKIP index=%zu verts=%zu edges=%zu (cizgi degil)\n",
                            index, model.vertices().size(), model.edges().size());
                    fclose(assignDiag);
                }
                continue;
            }
            AxisTarget target;
            target.from = model.vertices()[0];
            target.to = model.vertices()[1];
            target.rotation = model.properties().profileRotation;
            axes.push_back(target);
        }
        std::vector<std::size_t> solidIndices;
        std::vector<Vec3> consumedAxes;
        // Baslik plakalari AKTIF IS DUZLEMINE paralel uretilir ve referans
        // normal katiyla saklanir (gumball/yeniden uretim ayni degeri kullanir).
        const Vec3 sectionReference = profileSectionReference();
        for (const auto& axis : axes) {
            const Vec3 from = axis.from;
            const Vec3 to = axis.to;
            const TopoDS_Shape solid = mm::extrudeProfileSolid(
                *profile, from, to, axis.rotation, sectionReference);
            if (solid.IsNull()) continue;
            auto solidModel = mm::shapeToWireframeWithFaces(solid, 0.15);
            auto solidProps = solidModel.properties();
            solidProps.profileName = profile->name;
            solidProps.profileRotation = axis.rotation;
            solidProps.sectionNormalX = sectionReference.x;
            solidProps.sectionNormalY = sectionReference.y;
            solidProps.sectionNormalZ = sectionReference.z;
            solidProps.axisFromX = from.x; solidProps.axisFromY = from.y; solidProps.axisFromZ = from.z;
            solidProps.axisToX = to.x; solidProps.axisToY = to.y; solidProps.axisToZ = to.z;
            solidModel.setProperties(std::move(solidProps));
            // MEVCUT KATI ESLENMESI EKSENLE: ayni profil + ayni eksen
            // baslangic noktasi = ayni eleman (yerinde degistirilir).
            // Farkli eksen = baska eleman; ASLA degistirilmez/silinmez.
            std::optional<std::size_t> existingSolid;
            for (std::size_t i = 0; i < document_.models().size(); ++i) {
                const auto& checkProps = document_.models()[i].properties();
                if (document_.models()[i].faces().empty() || checkProps.profileName.empty())
                    continue;
                const bool sameStart =
                    std::abs(checkProps.axisFromX - from.x) < 1e-6 &&
                    std::abs(checkProps.axisFromY - from.y) < 1e-6 &&
                    std::abs(checkProps.axisFromZ - from.z) < 1e-6;
                const bool sameEnd =
                    std::abs(checkProps.axisToX - to.x) < 1e-6 &&
                    std::abs(checkProps.axisToY - to.y) < 1e-6 &&
                    std::abs(checkProps.axisToZ - to.z) < 1e-6;
                if (sameStart && sameEnd) { existingSolid = i; break; }
            }
            // Eski, eslesen elemanlar (indeks kaymalarindan artiklalar):
            // ayni eksen + farkli profil = bu cizginin eski katisi -> sil.
            std::vector<std::size_t> duplicates;
            for (std::size_t i = 0; i < document_.models().size(); ++i) {
                if (existingSolid && i == *existingSolid) continue;
                const auto& checkProps = document_.models()[i].properties();
                if (document_.models()[i].faces().empty() || checkProps.profileName.empty())
                    continue;
                const bool sameStart =
                    std::abs(checkProps.axisFromX - from.x) < 1e-6 &&
                    std::abs(checkProps.axisFromY - from.y) < 1e-6 &&
                    std::abs(checkProps.axisFromZ - from.z) < 1e-6;
                const bool sameEnd =
                    std::abs(checkProps.axisToX - to.x) < 1e-6 &&
                    std::abs(checkProps.axisToY - to.y) < 1e-6 &&
                    std::abs(checkProps.axisToZ - to.z) < 1e-6;
                if (sameStart && sameEnd) duplicates.push_back(i);
            }
            if (existingSolid) {
                // 1:1 degistirme: kimlik KORUNUR → ayni anahtarla guncelle.
                // Snapshot fonksiyon basinda (profil atamasi) AÇILDI; burada
                // ek snapshot Ctrl+Z'de cift adim yapar (2d-2b: tek atomik
                // islem). replaceModel op'u ve geometri deltasi acik kayda yazilir.
                document_.replaceModel(*existingSolid, {std::move(solidModel)});
                putOccSolid(*existingSolid, solid);
                solidIndices.push_back(*existingSolid);
            } else {
                addStyledModel(std::move(solidModel));
                solidIndices.push_back(document_.models().size() - 1);
                // YENI varlik: KIMLIGIYLE anahtarla (eskiden indeks anahtari).
                putOccSolid(document_.models().size() - 1, solid);
            }
            consumedAxes.push_back(from);
            consumedAxes.push_back(to);
            if (!duplicates.empty()) document_.deleteModels(duplicates);
            {
                const auto& addedModel = document_.models().back();
                FILE* solidLog = fopen("model-maker-render.log", "a");
                if (solidLog) {
                    fprintf(solidLog,
                            "SOLID-MODEL verts=%zu edges=%zu faces=%zu\n",
                            addedModel.vertices().size(), addedModel.edges().size(),
                            addedModel.faces().size());
                    fclose(solidLog);
                }
            }
        }
        // KATI OLUSUNCA KAYNAK CIZGIYI SIL — cizgi yalnizca giris aracidir;
        // kati kendi eksenini tasir, tum islemler (rotasyon/trim/modify)
        // artik kati uzerinden yurur. Eslesme koordinatla: ayni from+to.
        if (!consumedAxes.empty()) {
            std::vector<std::size_t> sourceLines;
            for (std::size_t i = 0; i < document_.models().size(); ++i) {
                const auto& m = document_.models()[i];
                if (m.vertices().size() != 2 || m.edges().size() != 1) continue;
                const Vec3 mf = m.vertices()[0];
                const Vec3 mt = m.vertices()[1];
                const bool hasProfile = !m.properties().profileName.empty();
                if (!hasProfile) continue;
                for (std::size_t k = 0; k < consumedAxes.size(); k += 2) {
                    const Vec3 cf = consumedAxes[k];
                    const Vec3 ct = consumedAxes[k + 1];
                    const bool sameF = std::abs(mf.x - cf.x) < 1e-6 &&
                        std::abs(mf.y - cf.y) < 1e-6 && std::abs(mf.z - cf.z) < 1e-6;
                    const bool sameT = std::abs(mt.x - ct.x) < 1e-6 &&
                        std::abs(mt.y - ct.y) < 1e-6 && std::abs(mt.z - ct.z) < 1e-6;
                    if (sameF && sameT) { sourceLines.push_back(i); break; }
                }
            }
            if (!sourceLines.empty()) {
                // KARARLI KIMLIK: kaynak CIZGILER silinir; kati KIMLIKLERI
                // kaymaz, occShapes_ DOKUNULMADAN dogru kalir. (Eskiden indeks
                // tabanli yeniden esleme yalniz profilli+yuzlu katilari tasir,
                // kutu/silindir/boolean sekillerini SESSIZCE DUSURURDU.)
                document_.deleteModels(sourceLines);
                FILE* lineLog = fopen("model-maker-render.log", "a");
                if (lineLog) {
                    fprintf(lineLog, "SOURCE-LINES-REMOVED count=%zu shapes=%zu\n",
                            sourceLines.size(), occSolidCount());
                    fclose(lineLog);
                }
            }
            // Secim artik kaynagi silinen katilari gostersin: eksen
            // eslenmesiyle secili katilarin YENI indekslerini bul.
            if (!selectedModels_.empty()) {
                std::vector<std::size_t> keptProps;
                for (const auto selIdx : selectedModels_) {
                    if (selIdx >= document_.models().size()) continue;
                    const auto& m = document_.models()[selIdx];
                    if (!m.properties().profileName.empty() && !m.faces().empty())
                        keptProps.push_back(selIdx);
                }
                (void)keptProps; // indeks duzeltmesi asagida eksen bazli yapilir
                std::vector<std::size_t> newSelection;
                for (const auto& consumed : consumedAxes) (void)consumed;
                for (std::size_t k = 0; k + 1 < consumedAxes.size(); k += 2) {
                    const Vec3 cf = consumedAxes[k];
                    const Vec3 ct = consumedAxes[k + 1];
                    for (std::size_t i = 0; i < document_.models().size(); ++i) {
                        const auto& m = document_.models()[i];
                        if (m.faces().empty() || m.properties().profileName.empty()) continue;
                        const Vec3 af(m.properties().axisFromX, m.properties().axisFromY,
                                      m.properties().axisFromZ);
                        const Vec3 at(m.properties().axisToX, m.properties().axisToY,
                                      m.properties().axisToZ);
                        const bool sameF = std::abs(af.x - cf.x) < 1e-6 &&
                            std::abs(af.y - cf.y) < 1e-6 && std::abs(af.z - cf.z) < 1e-6;
                        const bool sameT = std::abs(at.x - ct.x) < 1e-6 &&
                            std::abs(at.y - ct.y) < 1e-6 && std::abs(at.z - ct.z) < 1e-6;
                        if (sameF && sameT) { newSelection.push_back(i); break; }
                    }
                }
                if (!newSelection.empty())
                    selectedModels_ = std::move(newSelection);
            }
        }
        if (!solidIndices.empty()) {
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) {
                const auto& firstLine = document_.models()[selectedModels_.front()];
                const Vec3 diagFrom = firstLine.vertices()[0];
                const Vec3 diagTo = firstLine.vertices()[1];
                fprintf(diag,
                        "PROFILE-EXTRUDE count=%zu profile=%s "
                        "line=(%.2f,%.2f,%.2f)->(%.2f,%.2f,%.2f) dir=(%.2f,%.2f,%.2f)\n",
                        solidIndices.size(), profile->name.c_str(),
                        diagFrom.x, diagFrom.y, diagFrom.z,
                        diagTo.x, diagTo.y, diagTo.z,
                        diagTo.x - diagFrom.x, diagTo.y - diagFrom.y,
                        diagTo.z - diagFrom.z);
                fclose(diag);
            }
        }
    }
    // SLICE 2d-2b: SECILI KATININ profil degisimi (HEB300 -> HEB400) icin
    // B-Rep + tel kafesi yeni kesitle yeniden uret (1:1, kimlik korunur) ve
    // bagli End Plate baglantilarini yeni temas yuzune gore yeniden hesapla.
    // Cizgi->kati yolu yukarida islendi; bu dal ZATEN kati olan secimleri kapsar.
    {
        std::vector<EntityId> reprofiled;
        for (const auto selIdx : selectedModels_) {
            if (selIdx >= document_.models().size()) continue;
            const auto& m = document_.models()[selIdx];
            if (m.faces().empty() || m.properties().profileName.empty()) continue;
            const Vec3 from{m.properties().axisFromX, m.properties().axisFromY,
                            m.properties().axisFromZ};
            const Vec3 to{m.properties().axisToX, m.properties().axisToY,
                           m.properties().axisToZ};
            if ((to.x - from.x) * (to.x - from.x) + (to.y - from.y) * (to.y - from.y) +
                    (to.z - from.z) * (to.z - from.z) < 1e-9)
                continue;
            const Vec3 ref{m.properties().sectionNormalX, m.properties().sectionNormalY,
                           m.properties().sectionNormalZ};
            const double rot = m.properties().profileRotation;
            const TopoDS_Shape solid = mm::extrudeProfileSolid(
                *profile, from, to, rot, ref, m.properties().sectionAnchor);
            if (solid.IsNull()) continue;
            auto solidModel = mm::shapeToWireframeWithFaces(solid, 0.15);
            auto props = m.properties();  // kalici alanlar (malzeme/renk/eksen) korunur
            props.profileName = profile->name;
            solidModel.setProperties(std::move(props));
            document_.replaceModel(selIdx, {std::move(solidModel)});
            putOccSolid(selIdx, solid);
            reprofiled.push_back(document_.modelId(selIdx));
        }
        if (!reprofiled.empty()) {
            if (recomputeEndPlateConnectionsFor(reprofiled))
                recomputeComponentInstancesFor(reprofiled);
        }
    }
#endif
}

// --- PROFIL UC TUTAMAKLARI (grip edit) -------------------------------------
// 3B gorunumde secili profilli katilarin iki ucuna (sari=from, mor=to) tutamak
// konur. Alt+tik tutamaga basinca move modu aktif olur; 1. tik tasima
// baslangici (baz), 2. tik destinasyondur — normal Move komutu gibi, profil o
// vektorle tasinir (sabit uc yerinde, secilen uc oynar).

std::optional<std::pair<std::size_t, bool>> Application::profileGripAt(int x, int y) const {
    RECT client{};
    GetClientRect(canvas_, &client);
    const int w = std::max(1L, client.right);
    const int h = std::max(1L, client.bottom);
    const double tolerance = 9.0; // piksel
    std::optional<std::pair<std::size_t, bool>> best;
    double bestDistance = tolerance;
    for (std::size_t i = 0; i < document_.models().size(); ++i) {
        const auto& m = document_.models()[i];
        if (m.faces().empty() || m.properties().profileName.empty()) continue;
        const Vec3 from{m.properties().axisFromX, m.properties().axisFromY,
                        m.properties().axisFromZ};
        const Vec3 to{m.properties().axisToX, m.properties().axisToY,
                      m.properties().axisToZ};
        // TUTAMAK KESIT MERKEZINDE (Selahattin 2026-10-31): eksen ucu Top/Bottom
        // ankrajli profilde basligin ustunde kaliyordu; tutamak artik kesitin
        // X/Y orta noktasinda (memberEndCenter).
        const Vec2 sf = camera_.project(mm::memberEndCenter(m, false), w, h);
        const Vec2 st = camera_.project(mm::memberEndCenter(m, true), w, h);
        const double df = std::hypot(sf.x - static_cast<double>(x),
                                     sf.y - static_cast<double>(y));
        const double dt = std::hypot(st.x - static_cast<double>(x),
                                     st.y - static_cast<double>(y));
        if (df < bestDistance) { best = {i, false}; bestDistance = df; }
        if (dt < bestDistance) { best = {i, true}; bestDistance = dt; }
    }
    return best;
}

std::optional<Vec3> Application::gripReferencePoint() const {
    if (!profileGrip_) return std::nullopt;
    if (profileGrip_->basePicked) return profileGrip_->basePoint;
    if (profileGrip_->solidIndex >= document_.models().size()) return std::nullopt;
    const auto& m = document_.models()[profileGrip_->solidIndex];
    const Vec3 from{m.properties().axisFromX, m.properties().axisFromY,
                    m.properties().axisFromZ};
    const Vec3 to{m.properties().axisToX, m.properties().axisToY,
                  m.properties().axisToZ};
    return profileGrip_->endIsTo ? to : from;
}

void Application::profileGripClick(int x, int y) {
    if (!profileGrip_) return;
    const ProfileGrip grip = *profileGrip_;
    if (grip.solidIndex >= document_.models().size()) {
        profileGrip_.reset();
        hover_.reset();
        clearTemporaryTracking();
        invalidateCanvas();
        return;
    }
    // Snap + tracking: updateHover grip referansiyla (basePicked'e gore)
    // hesap eder; hover_ snap/tracking/ortho/polar sonucudur.
    updateHover(x, y);
    const Vec3 snappedPoint = hover_ ? hover_->point : Vec3{};

    if (!grip.basePicked) {
        // 1. tik: tasima baslangici (baz noktasi). Track line artik bazdan.
        profileGrip_->basePicked = true;
        profileGrip_->basePoint = snappedPoint;
        profileGrip_->trackFrom = snappedPoint;
        profileGrip_->cursorPoint = snappedPoint;
        publishStatus(grip.deltaMovesSelection && selectedGrips_.size() > 1
                          ? L"Hedef noktayı seçin (2. tık) — delta TÜM seçili kontrol noktalarına uygulanacak"
                          : L"Hedef noktayi secin (2. tik) — profil o vektorle tasinacak");
        updateStatus();
        invalidateCanvas();
        return;
    }
    // 2. tik: destinasyon. displacement = hedef - baz.
    const Vec3 displacement = snappedPoint - grip.basePoint;
    const bool multi = grip.deltaMovesSelection && selectedGrips_.size() > 1;
    Vec3 newMovingEnd{};
    if (!multi) {
        const auto& m = document_.models()[grip.solidIndex];
        const Vec3 from{m.properties().axisFromX, m.properties().axisFromY,
                        m.properties().axisFromZ};
        const Vec3 to{m.properties().axisToX, m.properties().axisToY,
                      m.properties().axisToZ};
        newMovingEnd = (grip.endIsTo ? to : from) + displacement;
    }
    profileGrip_.reset();
    hover_.reset();
    clearTemporaryTracking();
#ifdef MM_HAS_OCC
    if (multi) {
        // KUME TASIMA: delta TUM secili kontrol noktalarina uygulanir (tek undo).
        const auto keptModels = selectedModels_;
        moveSelectedGripsBy(displacement);
        selectedModels_ = keptModels;
        updateControls();
        updateStatus();
        invalidateCanvas();
        return;
    }
    reExtrudeProfileGrip(grip.solidIndex, grip.endIsTo, newMovingEnd);
#else
    publishStatus(L"Profil ucunu tasimak icin OpenCASCADE gerekli (OCC kapali).");
    invalidateCanvas();
#endif
}

void Application::cancelProfileGrip() {
    profileGrip_.reset();
    hover_.reset();
    clearTemporaryTracking();
    invalidateCanvas();
}

// --- KONTROL NOKTASI COKLU SECIMI (Selahattin 2026-10-31) -------------------
// Secilebilir tutamak listesi: YALNIZ secili profilli katilar (renderer'in
// cizdigi kume ile ayni kural; gorunus penceresinde dilim disi katilar yok).
std::vector<mm::GripCandidate> Application::gripCandidates() const {
    std::vector<mm::GripCandidate> out;
    RECT client{};
    GetClientRect(canvas_, &client);
    const int width = std::max(1L, client.right);
    const int height = std::max(1L, client.bottom);
    const auto& bounds = document_.modelBounds();
    for (const std::size_t index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        const auto& m = document_.models()[index];
        if (m.faces().empty() || m.properties().profileName.empty()) continue;
        if (viewDef_ && (index >= bounds.size() ||
                         !boundsInViewSlab(bounds[index], *viewDef_)))
            continue;
        for (const bool toEnd : {false, true}) {
            const Vec2 px = camera_.project(mm::memberEndCenter(m, toEnd), width, height);
            out.push_back(mm::GripCandidate{mm::GripRef{index, toEnd},
                                            mm::GripScreenPoint{px.x, px.y}});
        }
    }
    return out;
}

void Application::completeGripWindowSelection(POINT first, POINT second, bool additive) {
    const auto picked = mm::gripsInWindow(
        gripCandidates(),
        mm::GripScreenPoint{static_cast<double>(first.x), static_cast<double>(first.y)},
        mm::GripScreenPoint{static_cast<double>(second.x), static_cast<double>(second.y)});
    selectedGrips_ = mm::mergeGripSelection(selectedGrips_, picked, additive);
    if (selectedGrips_.empty()) {
        publishStatus(L"Kontrol noktası: pencere içinde nokta yok — seçim boş");
    } else {
        std::wstring message = L"Kontrol noktası: " +
                               std::to_wstring(selectedGrips_.size()) + L" seçili";
        if (additive) message += L" (Shift: eskiler korundu)";
        message += L" — Move / Move Delta ile toplu taşıyın";
        publishStatus(std::move(message));
    }
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::clearSelectedGrips() {
    if (selectedGrips_.empty()) return;
    selectedGrips_.clear();
    invalidateCanvas();
}

// Secim gecerliligi: kati secimden ciktiysa (ya da indeks dustuyse) noktalari
// da secimden duser — "yalniz secili profillerin kontrol noktalari" kurali.
void Application::pruneSelectedGrips() {
    const auto pruned = mm::pruneGripSelection(selectedGrips_, selectedModels_);
    if (pruned.size() != selectedGrips_.size()) selectedGrips_ = pruned;
}

// TOPLU TASIMA: secili TUM kontrol noktalari ayni delta ile oynar. TEK undo
// kaydi + her parca icin TEK recompute turu (N nokta -> N undo degil).
void Application::moveSelectedGripsBy(const Vec3& displacement) {
    if (selectedGrips_.empty()) return;
    if (displacement.x == 0.0 && displacement.y == 0.0 && displacement.z == 0.0) return;
#ifdef MM_HAS_OCC
    // En az bir nokta gercekten tasinabilir mi? (Basarisizlikta bos undo adimi
    // birakmamak icin once kontrol.)
    bool movable = false;
    for (const auto& grip : selectedGrips_) {
        if (grip.solidIndex >= document_.models().size()) continue;
        if (document_.models()[grip.solidIndex].properties().profileName.empty()) continue;
        movable = true;
        break;
    }
    if (!movable) return;
    pushUndoSnapshot();
    int moved = 0;
    std::vector<EntityId> changedParts;
    for (const auto& grip : selectedGrips_) {
        if (grip.solidIndex >= document_.models().size()) continue;
        const auto& props = document_.models()[grip.solidIndex].properties();
        if (props.profileName.empty()) continue;
        const Vec3 end = grip.endIsTo
            ? Vec3{props.axisToX, props.axisToY, props.axisToZ}
            : Vec3{props.axisFromX, props.axisFromY, props.axisFromZ};
        const EntityId partId = document_.modelId(grip.solidIndex);
        if (reExtrudeProfileGripCore(grip.solidIndex, grip.endIsTo, end + displacement,
                                     /*registerUndo=*/false) <= 0)
            continue;
        ++moved;
        if (std::find(changedParts.begin(), changedParts.end(), partId) == changedParts.end())
            changedParts.push_back(partId);
    }
    if (moved == 0) return;
    for (const EntityId id : changedParts) recomputeTargetsUsingTool(id);
    if (recomputeEndPlateConnectionsFor(changedParts))
        recomputeComponentInstancesFor(changedParts);
    wchar_t message[192];
    swprintf(message, 192, L"Kontrol noktası taşındı: %d nokta  (Δ %.1f, %.1f, %.1f)",
             moved, displacement.x, displacement.y, displacement.z);
    publishStatus(message);
    updateControls();
    updateStatus();
    invalidateCanvas();
#else
    (void)displacement;
    publishStatus(L"Kontrol noktası taşımak için OpenCASCADE gerekli (OCC kapalı).");
#endif
}

#ifdef MM_HAS_OCC
// CEKIRDEK: profil ucunu yeniden ekstrude eder — undo kaydi ACMAZ, bagli
// component/kesme hedeflerini YENIDEN HESAPLAMAZ, durum yazmaz. Toplu kontrol
// noktasi tasimasinda N nokta TEK undo adiminda ve TEK recompute turunda
// islenir; tek tutamak akisi alttaki sarmalayiciyi kullanir.
int Application::reExtrudeProfileGripCore(std::size_t solidIndex, bool endIsTo,
                                          const Vec3& newPoint, bool registerUndo) {
    if (solidIndex >= document_.models().size()) return 0;
    const auto& solid = document_.models()[solidIndex];
    const auto& props = solid.properties();
    if (props.profileName.empty() || solid.faces().empty()) return 0;
    ensureProfileCatalog();
    const auto* profile = mm::findProfile(profileCatalog_, props.profileName);
    if (!profile) {
        publishStatus(L"Profil bulunamadi: " + utf8ToWide(props.profileName));
        return -1;
    }
    Vec3 from{props.axisFromX, props.axisFromY, props.axisFromZ};
    Vec3 to{props.axisToX, props.axisToY, props.axisToZ};
    if (endIsTo) to = newPoint; else from = newPoint;
    if (from == to) {
        publishStatus(L"Profil uzunlugu sifir olamaz.");
        return -1;
    }
    const TopoDS_Shape shape =
        mm::extrudeProfileSolid(*profile, from, to, props.profileRotation,
                                Vec3{props.sectionNormalX, props.sectionNormalY,
                                     props.sectionNormalZ},
                                props.sectionAnchor);
    if (shape.IsNull()) return 0;
    auto solidModel = mm::shapeToWireframeWithFaces(shape, 0.15);
    // Mevcut stil/kimlik ozelliklerini koru; yalniz eksen degisti.
    auto newProps = props;
    newProps.axisFromX = from.x; newProps.axisFromY = from.y; newProps.axisFromZ = from.z;
    newProps.axisToX = to.x; newProps.axisToY = to.y; newProps.axisToZ = to.z;
    solidModel.setProperties(std::move(newProps));
    if (registerUndo) pushUndoSnapshot();
    document_.replaceModel(solidIndex, {std::move(solidModel)});
    putOccSolid(solidIndex, shape);
    return 1;
}

void Application::reExtrudeProfileGrip(std::size_t solidIndex, bool endIsTo,
                                       const Vec3& newPoint) {
    const int changed = reExtrudeProfileGripCore(solidIndex, endIsTo, newPoint,
                                                 /*registerUndo=*/true);
    if (changed <= 0) return;
    // Kesici parca olarak kullaniliyorsa bagli hedefleri yeniden hesapla
    // (canli Part Cut: profil ucu tasinininca kesilen hedef guncellenir).
    recomputeTargetsUsingTool(document_.modelId(solidIndex));
    // COMPONENT OTOMATIK GUNCELLEME (Selahattin 2026-10-31): "kirisi uc
    // noktasiyla cekince component kendini toparlamadi". Profil ucu
    // tasindiginda/uzatildiginda bu parçaya BAGLI component'ler (kolon-kiris
    // birlestirmeleri) yenilenmeliydi; eskiden yalniz kesme HEDEFLERI
    // hesaplaniyordu. Ayni undo kaydinin icinde kalir (pushUndoSnapshot ustte).
    {
        const EntityId changedPart = document_.modelId(solidIndex);
        if (recomputeEndPlateConnectionsFor({changedPart}))
            recomputeComponentInstancesFor({changedPart});
    }
    publishStatus(endIsTo ? L"Profil ust ucu uzatildi" : L"Profil alt ucu uzatildi");
    updateControls();
    updateStatus();
    invalidateCanvas();
}
#endif

Vec3 Application::screenTo2D(int x, int y) const noexcept {
    RECT client{}; GetClientRect(canvas_, &client);
    return camera_.unproject2D({static_cast<double>(x), static_cast<double>(y)},
                               client.right, client.bottom);
}

bool Application::projectModelVertexToScreen(std::size_t modelIndex,
                                             std::size_t vertexIndex,
                                             POINT& out) const noexcept {
    // WM_APP+10 probu ile AYNI yol — GT-1 "clickModel" adimi icin process-ici.
    if (modelIndex >= document_.models().size()) return false;
    const auto& vertices = document_.models()[modelIndex].vertices();
    if (vertexIndex >= vertices.size()) return false;
    RECT rect{};
    if (!canvas_ || !GetClientRect(canvas_, &rect)) return false;
    if (rect.right <= 0 || rect.bottom <= 0) return false;
    const Vec3 point3D = vertices[vertexIndex];
    const Vec2 point = mode_ == EditMode::Draw2D
                           ? camera_.project2D(point3D, rect.right, rect.bottom)
                           : camera_.project(point3D, rect.right, rect.bottom);
    out.x = static_cast<LONG>(std::lround(point.x));
    out.y = static_cast<LONG>(std::lround(point.y));
    return out.x >= 0 && out.y >= 0 && out.x <= rect.right && out.y <= rect.bottom;
}

bool Application::projectWorldPointToScreen(const Vec3& point3D,
                                            POINT& out) const noexcept {
    // GT-1: clickModel icin keyfi dunya noktasi -> tuval. Modelin mesh koseleri
    // kucuk zoom'da (profil kesiti ekran disi) tuvali tasabiliyor; eksen uclari
    // (kullanici tiklamalari) ise daima tuval icindedir.
    RECT rect{};
    if (!canvas_ || !GetClientRect(canvas_, &rect)) return false;
    if (rect.right <= 0 || rect.bottom <= 0) return false;
    const Vec2 point = mode_ == EditMode::Draw2D
                           ? camera_.project2D(point3D, rect.right, rect.bottom)
                           : camera_.project(point3D, rect.right, rect.bottom);
    out.x = static_cast<LONG>(std::lround(point.x));
    out.y = static_cast<LONG>(std::lround(point.y));
    return out.x >= 0 && out.y >= 0 && out.x <= rect.right && out.y <= rect.bottom;
}

HCURSOR Application::currentCanvasCursor() const noexcept {
    // Verb-noun kesme beklemedeyken imlec "obje secim" kutusuna (kare pickbox)
    // doner — profil/duzlem tiklama modunda oldugunu gorsel olarak belirtir.
    if (pendingCutKind_ || pendingBolt_)
        return modifyCursor_;
    if (transformCommand_ == TransformCommand::None)
        return (drawingActive_ || workPlanePicking_ || zoomWindowActive_) ? draftingCursor_ : neutralCursor_;
    return modifierUsesPointCursor(transformCommand_, transformPhase_, arrayItemCount_.has_value(),
                                   offsetDistance_.has_value())
        ? draftingCursor_ : modifyCursor_;
}

// --- RHINO TARZI GUMBALL (tasima tutamaclari) ------------------------------

Vec3 Application::profileSectionReference() const {
    // Baslik plakalari aktif IS DUZLEMINE paralel uretilir; iki noktali
    // gorunuste is duzlemi otomatik GORUNUS duzlemidir → orada dunya Z
    // (bkz. view_definition.hpp profileSectionReferenceNormal).
    // NOT: gumball metotlarindan AYRI durur — run_gumball_interaction.py
    // gumballProject..draftView arasini cekip sahte sinirda derler; bu metot
    // workPlane_/viewDef_ kullanir ve o sahte Application'da BULUNMAZ.
    return mm::profileSectionReferenceNormal(workPlane_, viewDef_ ? &*viewDef_ : nullptr);
}

Vec2 Application::gumballProject(const Vec3& point) const {
    RECT vp{};
    GetClientRect(canvas_, &vp);
    const int w = static_cast<int>(std::max(1L, vp.right));
    const int h = static_cast<int>(std::max(1L, vp.bottom));
    return (mode_ == EditMode::View3D) ? camera_.project(point, w, h)
                                       : camera_.project2D(point, w, h);
}

double Application::gumballWorldLength() const {
    // Ekran-olcekli: daha kompakt, kamera zoom'undan bagimsiz boyut.
    constexpr double kGumballPixels = 82.0;
    if (!canvas_) return 1.0;
    const Vec2 a = gumballProject(gumballOrigin_);
    Vec2 b = gumballProject(gumballOrigin_ + Vec3{1, 0, 0});
    double pixels = std::hypot(b.x - a.x, b.y - a.y);
    if (pixels < 1e-6) {
        b = gumballProject(gumballOrigin_ + Vec3{0, 1, 0});
        pixels = std::hypot(b.x - a.x, b.y - a.y);
    }
    if (pixels < 1e-6) return 1.0;
    return kGumballPixels / pixels;
}

// Yerel eksen boyunca olcek matrisi: M = R * diag(f) * R^T (R sutunlari=frame).
// YEREL eksende olcekleme icin sart — world-eksenli diag yeterli degil.
static std::array<double, 9> gumballLocalScale(const Vec3 frame[3], const Vec3& factors) {
    const double r[9] = {frame[0].x, frame[1].x, frame[2].x,
                         frame[0].y, frame[1].y, frame[2].y,
                         frame[0].z, frame[1].z, frame[2].z};
    const double s[9] = {factors.x, 0, 0, 0, factors.y, 0, 0, 0, factors.z};
    const double rt[9] = {r[0], r[3], r[6], r[1], r[4], r[7], r[2], r[5], r[8]};
    const auto mul = [](const double a[9], const double b[9]) {
        std::array<double, 9> out{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                out[i * 3 + j] = a[i * 3 + 0] * b[j] + a[i * 3 + 1] * b[3 + j] +
                                 a[i * 3 + 2] * b[6 + j];
        return out;
    };
    const auto rs = mul(r, s);
    return mul(rs.data(), rt);
}

// YEREL CERCEVE (object-local): secili nesnenin KENDI eksenleri — world degil.
//  - Tek profil kirisi : uye ekseni (axisFrom->axisTo) + profileRotation
//  - Tek nesne        : en uzun kenar (x) + ona dik en uzun kenar (y)
//  - Coklu secim / uygun degil : world cercevesi
void Application::gumballUpdateFrame() {
    // CIFT TIK HIZALAMA: UCS (calisma duzlemi) eksenleri isteniyorsa yerel cerceve
    // hesabina hic girme; gumball dogrudan calisma duzleminin X/Y/Z eksenlerine oturur.
    if (gumballAlignedToUcs_) {
        const auto norm = [](const Vec3& v) {
            const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            return l > 1e-12 ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0, 0, 1};
        };
        gumballFrame_[0] = norm(workPlane_.u);
        gumballFrame_[1] = norm(workPlane_.v);
        gumballFrame_[2] = norm(workPlane_.normal);
        return;
    }
    gumballFrame_[0] = Vec3{1, 0, 0};
    gumballFrame_[1] = Vec3{0, 1, 0};
    gumballFrame_[2] = Vec3{0, 0, 1};
    if (selectedModels_.size() != 1) return;
    const std::size_t idx = selectedModels_.front();
    if (idx >= document_.models().size()) return;
    const auto& model = document_.models()[idx];
    const auto& props = model.properties();
    const auto norm = [](const Vec3& v) {
        const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return l > 1e-12 ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0, 0, 1};
    };
    const auto cross3 = [](const Vec3& a, const Vec3& b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const auto& verts = model.vertices();
    Vec3 ex{};
    bool haveX = false;
    if (!props.profileName.empty()) {
        const Vec3 d = Vec3{props.axisToX, props.axisToY, props.axisToZ} -
                       Vec3{props.axisFromX, props.axisFromY, props.axisFromZ};
        if (d.x * d.x + d.y * d.y + d.z * d.z > 1e-12) {
            ex = norm(d);
            haveX = true;
        }
    }
    if (!haveX) {
        double best = 0.0;
        for (const auto& e : model.edges()) {
            if (e.from >= verts.size() || e.to >= verts.size()) continue;
            const Vec3 d = verts[e.to] - verts[e.from];
            const double l2 = d.x * d.x + d.y * d.y + d.z * d.z;
            if (l2 > best) { best = l2; ex = d; }
        }
        if (best > 1e-12) { ex = norm(ex); haveX = true; }
    }
    if (!haveX) return;
    Vec3 ey{};
    bool haveY = false;
    if (!props.profileName.empty()) {
        // Kati ile AYNI kural (tek kaynak: profileSectionFrame): baslik
        // plakalari katinin URETILDIGI referans duzleme paralel. Referans
        // katiyla birlikte SAKLANIR (props.sectionNormal) — aktif is duzlemi
        // degisse bile tutamaclar cizilen profille birebir ortusur (eskiden
        // tutamaclar dunya cercevesine gore 90° kayik kaliyordu).
        const ProfileSectionFrame frame = profileSectionFrame(
            ex, Vec3{props.sectionNormalX, props.sectionNormalY, props.sectionNormalZ});
        ey = frame.width;
        haveY = true;
    }
    if (props.profileName.empty()) {
        double best = 0.0;
        for (const auto& e : model.edges()) {
            if (e.from >= verts.size() || e.to >= verts.size()) continue;
            Vec3 d = verts[e.to] - verts[e.from];
            const double dot = d.x * ex.x + d.y * ex.y + d.z * ex.z;
            d = Vec3{d.x - ex.x * dot, d.y - ex.y * dot, d.z - ex.z * dot};
            const double l2 = d.x * d.x + d.y * d.y + d.z * d.z;
            if (l2 > best) { best = l2; ey = d; }
        }
        if (best > 1e-12) { ey = norm(ey); haveY = true; }
    }
    if (!haveY) {
        const Vec3 up = (std::abs(ex.z) > 0.9) ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
        ey = norm(cross3(up, ex));
    }
    Vec3 ez = norm(cross3(ex, ey));
    ey = norm(cross3(ez, ex)); // tam ortogonalize
    if (!props.profileName.empty() && std::abs(props.profileRotation) > 1e-9) {
        const double a = props.profileRotation * 0.017453292519943295; // derece
        const double ca = std::cos(a), sa = std::sin(a);
        const Vec3 ny = ey * ca + ez * sa;
        const Vec3 nz = ez * ca - ey * sa;
        ey = ny;
        ez = nz;
    }
    gumballFrame_[0] = ex;
    gumballFrame_[1] = ey;
    gumballFrame_[2] = ez;
}

void Application::updateGumball() {
    if (gumballDrag_ != GumballHandle::None) return; // surukleme surerken dokunma
    const bool show = !selectedModels_.empty() &&
                      transformCommand_ == TransformCommand::None &&
                      !profileGrip_ && !workPlanePicking_ && !zoomWindowActive_ &&
                      !viewCubeManipulating_;
    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    bool any = false;
    for (const auto index : selectedModels_) {
        if (index >= document_.models().size()) continue;
        if (index >= document_.modelBounds().size()) continue;
        const auto& b = document_.modelBounds()[index];
        lo.x = std::min(lo.x, b.minimum.x);
        lo.y = std::min(lo.y, b.minimum.y);
        lo.z = std::min(lo.z, b.minimum.z);
        hi.x = std::max(hi.x, b.maximum.x);
        hi.y = std::max(hi.y, b.maximum.y);
        hi.z = std::max(hi.z, b.maximum.z);
        any = true;
    }
    if (!show || !any) {
        gumballVisible_ = false;
        gumballHover_ = GumballHandle::None;
        componentGumball_ = false;
        componentGumballAnchor_ = {};
        return;
    }
    // COMPONENT SEMBOLU: tek model secili ve o model bir component parcasiysa
    // transform gumball YERINE tek "duzenle" butonu gosterilir (tasima/donme/
    // olcekleme YOKTUR — buton yalniz parametre diyalogunu acar).
    if (selectedModels_.size() == 1 && isComponentSymbolModel(selectedModels_.front())) {
        gumballVisible_ = false;
        gumballHover_ = GumballHandle::None;
        const auto anchor = componentSymbolAnchor(selectedModels_.front());
        componentGumball_ = anchor.has_value();
        componentGumballAnchor_ = anchor.value_or(Vec3{});
        return;
    }
    componentGumball_ = false;
    gumballVisible_ = true;
    gumballUpdateFrame();   // yerel (object-local) eksenler
    gumballOrigin_ = (lo + hi) * 0.5;
}

bool Application::isComponentSymbolModel(std::size_t index) const {
    if (index >= document_.models().size()) return false;
    const EntityId id = document_.modelId(index);
    for (const auto& c : document_.endPlateConnections())
        if (c.plateEntityId == id || c.bolts.displayEntityId == id) return true;
    for (const auto& rec : document_.componentInstances()) {
        if (std::find(rec.ownedPlateIds.begin(), rec.ownedPlateIds.end(), id) !=
            rec.ownedPlateIds.end())
            return true;
        for (const EntityId bg : rec.ownedBoltGroupIds) {
            const auto bi = document_.indexOfBoltGroup(bg);
            if (bi && document_.boltGroups()[*bi].displayEntityId == id) return true;
        }
    }
    return false;
}

std::optional<Vec3> Application::componentSymbolAnchor(std::size_t index) const {
    if (index >= document_.models().size()) return std::nullopt;
    const EntityId id = document_.modelId(index);
    for (const ComponentGlyph& g : collectComponentGlyphs(document_))
        if (g.entityId == id) return g.anchor;
    return std::nullopt;
}

bool Application::componentGumballHitTest(int x, int y) const {
    if (!componentGumball_ || !canvas_) return false;
    RECT client{};
    GetClientRect(canvas_, &client);
    const int vw = std::max(1L, client.right);
    const int vh = std::max(1L, client.bottom);
    const Vec2 s = (mode_ == EditMode::Draw2D) ? camera_.project2D(componentGumballAnchor_, vw, vh)
                                               : camera_.project(componentGumballAnchor_, vw, vh);
    const double dx = s.x + kComponentGumballOffsetX - static_cast<double>(x);
    const double dy = s.y + kComponentGumballOffsetY - static_cast<double>(y);
    return (dx * dx + dy * dy) <=
           static_cast<double>(kComponentGumballHitPx * kComponentGumballHitPx);
}

bool Application::openComponentDialogForSelected() {
    if (selectedModels_.empty() || selectedModels_.front() >= document_.models().size())
        return false;
    const EntityId id = document_.modelId(selectedModels_.front());
    for (const auto& c : document_.endPlateConnections())
        if (c.plateEntityId == id || c.bolts.displayEntityId == id) {
            if (endPlateEditRequest_) endPlateEditRequest_(c);
            return true;
        }
    for (const auto& rec : document_.componentInstances()) {
        bool owned = std::find(rec.ownedPlateIds.begin(), rec.ownedPlateIds.end(), id) !=
                     rec.ownedPlateIds.end();
        if (!owned) {
            for (const EntityId bg : rec.ownedBoltGroupIds) {
                const auto bi = document_.indexOfBoltGroup(bg);
                if (bi && document_.boltGroups()[*bi].displayEntityId == id) {
                    owned = true;
                    break;
                }
            }
        }
        if (!owned) continue;
        if (componentEditRequest_) componentEditRequest_(rec);
        return true;
    }
    return false;
}

GumballHandle Application::gumballHitTest(int x, int y) const {
    if (!gumballVisible_ && gumballDrag_ == GumballHandle::None) return GumballHandle::None;
    if (gumballDrag_ != GumballHandle::None) return gumballDrag_;
    const bool threeD = (mode_ == EditMode::View3D);
    const double L = gumballWorldLength();
    const double px = static_cast<double>(x), py = static_cast<double>(y);
    const Vec2 c = gumballProject(gumballOrigin_);
    const double distC = std::hypot(px - c.x, py - c.y);
    const Vec3* axes = gumballFrame_;   // YEREL eksenler
    // Oncelik: tek-bicim olcek (ic kare) -> serbest tasima (halka) -> eksen olcek.
    if (distC <= 5.0) return GumballHandle::ScaleUniform;
    if (distC <= 13.0) return GumballHandle::Center;
    {
        const double sd = 0.55 * L;
        for (int i = 0; i < (threeD ? 3 : 2); ++i) {
            const Vec2 p = gumballProject(gumballOrigin_ + axes[i] * sd);
            if (std::hypot(px - p.x, py - p.y) <= 7.0)
                return static_cast<GumballHandle>(10 + i);
        }
    }
    const int planeA[3] = {0, 1, 2}, planeB[3] = {1, 2, 0}, planeH[3] = {3, 4, 5};
    const double ps = 0.32 * L;
    const auto cross2 = [](const Vec2& a, const Vec2& b) { return a.x * b.y - a.y * b.x; };
    for (int k = (threeD ? 2 : 0); k >= 0; --k) {
        const Vec2 p1 = gumballProject(gumballOrigin_ + axes[planeA[k]] * ps);
        const Vec2 p2 = gumballProject(gumballOrigin_ + axes[planeA[k]] * ps + axes[planeB[k]] * ps);
        const Vec2 p3 = gumballProject(gumballOrigin_ + axes[planeB[k]] * ps);
        const Vec2 quad[4] = {c, p1, p2, p3};
        double sign = 0.0;
        bool inside = true;
        for (int i = 0; i < 4; ++i) {
            const Vec2 e{quad[(i + 1) % 4].x - quad[i].x, quad[(i + 1) % 4].y - quad[i].y};
            const Vec2 vr{px - quad[i].x, py - quad[i].y};
            const double s = cross2(e, vr);
            if (std::abs(s) < 1e-9) continue;
            if (sign == 0.0) sign = s;
            else if ((s > 0) != (sign > 0)) { inside = false; break; }
        }
        if (inside && sign != 0.0) return static_cast<GumballHandle>(planeH[k]);
    }
    for (int i = 0; i < (threeD ? 3 : 2); ++i) {
        const Vec2 tip = gumballProject(gumballOrigin_ + axes[i] * L);
        const double ex = tip.x - c.x, ey = tip.y - c.y;
        const double len2 = ex * ex + ey * ey;
        if (len2 < 1.0) continue;
        double t = ((px - c.x) * ex + (py - c.y) * ey) / len2;
        t = std::max(0.0, std::min(1.0, t));
        const double d = std::hypot(px - (c.x + ex * t), py - (c.y + ey * t));
        if (t > 0.35 && d <= 9.0) return static_cast<GumballHandle>(i);
    }
    // DONUSME YAYLARI: izdusumu ornekleyerek en yakin mesafe (egik/kenardan
    // bakista da dogru; tam kenardan bakista yay merkeze duser — kabul).
    {
        const double rr = 0.80 * L;
        for (int i = 0; i < (threeD ? 3 : 2); ++i) {
            const Vec3 u = axes[(i + 1) % 3], v = axes[(i + 2) % 3];
            double best = 1e100;
            for (int s = 0; s < 64; ++s) {
                const double a = 6.283185307179586 * s / 64.0;
                const Vec2 p = gumballProject(gumballOrigin_ + u * (rr * std::cos(a)) +
                                              v * (rr * std::sin(a)));
                best = std::min(best, std::hypot(px - p.x, py - p.y));
            }
            if (best <= 8.0) return static_cast<GumballHandle>(7 + i);
        }
    }
    return GumballHandle::None;
}

Vec3 Application::gumballPlanePoint(int x, int y, GumballHandle handle) const {
    if (!canvas_) return gumballDragStartOrigin_;
    RECT vp{};
    GetClientRect(canvas_, &vp);
    const int w = static_cast<int>(std::max(1L, vp.right));
    const int h = static_cast<int>(std::max(1L, vp.bottom));
    const Vec2 s{static_cast<double>(x), static_cast<double>(y)};
    if (mode_ == EditMode::Draw2D) return camera_.unproject2D(s, w, h);
    Vec3 n = gumballFrame_[2];
    if (handle == GumballHandle::PlaneXY) n = gumballFrame_[2];
    else if (handle == GumballHandle::PlaneYZ) n = gumballFrame_[0];
    else if (handle == GumballHandle::PlaneZX) n = gumballFrame_[1];
    else n = camera_.viewTransform(Vec3{0, 0, 1}); // merkez: kameraya bakan duzlem
    const auto norm3 = [](const Vec3& a) {
        const double l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        return l > 1e-9 ? Vec3{a.x / l, a.y / l, a.z / l} : Vec3{0, 0, 1};
    };
    const auto cross3 = [](const Vec3& a, const Vec3& b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const Vec3 nn = norm3(n);
    const Vec3 helper = (std::abs(nn.z) < 0.9) ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
    WorkPlane plane;
    plane.origin = gumballDragStartOrigin_;
    plane.u = norm3(cross3(helper, nn));
    plane.v = cross3(nn, plane.u);
    plane.normal = nn;
    const auto wp = camera_.unprojectToPlane(s, w, h, plane);
    return wp.value_or(gumballDragStartWorld_);
}

// SHIFT + tutamak = KOPYALA. Secim yerinde kalir, ayni konumda kopya uretilir ve
// secim KOPYALARA gecer; boylece surukleme yalniz kopyalari tasir. Cagiran
// pushUndoSnapshot() yaptiktan sonra cagirmalidir: Add (kopya) + Transform/Move
// ayni geri-alma adimina yazilir → Ctrl+Z tek adimda hem kopyayi siler hem
// hareketi geri alir.
void Application::gumballCopyIfNeeded() {
    if (!gumballCopyMode_ || gumballCopyMade_ || selectedModels_.empty()) return;
    const std::size_t modelCount = document_.models().size();
    std::vector<std::size_t> originals;
    originals.reserve(selectedModels_.size());
    for (const auto index : selectedModels_)
        if (index < modelCount) originals.push_back(index);
    if (originals.empty()) return;
    const std::size_t firstCopy = modelCount;
    document_.copyModels(originals, Vec3{});   // sifir ofset: kopyalar ust uste
    std::vector<std::size_t> copies;
    copies.reserve(originals.size());
    for (std::size_t k = 0; k < originals.size(); ++k) copies.push_back(firstCopy + k);
    gumballCopyOriginals_ = std::move(originals);
    selectedModels_ = std::move(copies);
    gumballCopyMade_ = true;
    publishStatus(L"Gumball kopya (Shift) — kopyalar taşınıyor");
}

void Application::gumballBeginDrag(int x, int y, GumballHandle handle) {
    if (selectedModels_.empty() || !canvas_) return;
    gumballPressPoint_ = {x, y};
    gumballPointerMoved_ = false;
    gumballUndoStarted_ = false;
    gumballNumericActive_ = false;
    // Shift basili tutamak = KOPYALA (orijinaller yerinde kalir).
    gumballCopyMode_ = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    gumballCopyMade_ = false;
    gumballCopyOriginals_.clear();
    input_.clear();
    gumballDrag_ = handle;
    gumballAppliedDelta_ = {};
    gumballAppliedAngle_ = 0.0;
    gumballTotalAngle_ = 0.0;
    gumballAppliedFactor_ = 1.0;
    gumballDragStartOrigin_ = gumballOrigin_;
    gumballDragScreenOrigin_ = gumballProject(gumballOrigin_);
    gumballDragPrevAngle_ = std::atan2(y - gumballDragScreenOrigin_.y,
                                       x - gumballDragScreenOrigin_.x);
    const Vec3* axes = gumballFrame_;   // YEREL eksenler
    const int ai = gumballAxisIndex(handle);
    if (gumballIsAxis(handle)) {
        const double L = gumballWorldLength();
        gumballDragAxisWorld_ = axes[ai];
        const Vec2 tip = gumballProject(gumballOrigin_ + axes[ai] * L);
        const double ex = tip.x - gumballDragScreenOrigin_.x;
        const double ey = tip.y - gumballDragScreenOrigin_.y;
        const double len = std::hypot(ex, ey);
        gumballDragAxisUnit_ = (len > 1e-6) ? Vec2{ex / len, ey / len} : Vec2{1.0, 0.0};
        gumballDragPixelsPerWorld_ = (len > 1e-6 && L > 1e-9) ? len / L : 1.0;
        gumballDragT0_ = (x - gumballDragScreenOrigin_.x) * gumballDragAxisUnit_.x +
                         (y - gumballDragScreenOrigin_.y) * gumballDragAxisUnit_.y;
    } else if (gumballIsRotate(handle)) {
        gumballDragAxisWorld_ = axes[ai];
        // Isaret: eksenin kameraya bakan bilesenine gore (CCW ekran = +aci).
        const Vec3 cam = camera_.viewTransform(axes[ai]);
        gumballDragSign_ = (cam.z >= 0.0) ? 1.0 : -1.0;
    } else if (gumballIsScaleAxis(handle)) {
        const double L = gumballWorldLength();
        gumballDragAxisWorld_ = axes[ai];
        const Vec2 tip = gumballProject(gumballOrigin_ + axes[ai] * L);
        const double ex = tip.x - gumballDragScreenOrigin_.x;
        const double ey = tip.y - gumballDragScreenOrigin_.y;
        const double len = std::hypot(ex, ey);
        gumballDragAxisUnit_ = (len > 1e-6) ? Vec2{ex / len, ey / len} : Vec2{1.0, 0.0};
        gumballDragT0_ = (x - gumballDragScreenOrigin_.x) * gumballDragAxisUnit_.x +
                         (y - gumballDragScreenOrigin_.y) * gumballDragAxisUnit_.y;
    } else if (handle == GumballHandle::ScaleUniform) {
        gumballDragStartDist_ = std::hypot(x - gumballDragScreenOrigin_.x,
                                           y - gumballDragScreenOrigin_.y);
        if (gumballDragStartDist_ < 8.0) gumballDragStartDist_ = 8.0;
    } else {
        gumballDragStartWorld_ = gumballPlanePoint(x, y, handle);
    }
    SetCapture(canvas_);
    invalidateCanvas();
}

void Application::gumballDragMove(int x, int y) {
    if (gumballNumericActive_ || gumballDrag_ == GumballHandle::None || selectedModels_.empty()) return;
    if (!gumballPointerMoved_) {
        if (std::hypot(x - gumballPressPoint_.x, y - gumballPressPoint_.y) < 4.0) return;
        gumballPointerMoved_ = true;
    }
    if (!gumballUndoStarted_) {
        pushUndoSnapshot();
        gumballUndoStarted_ = true;
        gumballCopyIfNeeded(); // Shift basiliysa secim kopyalanir, kopyalar suruklenir
        // P9: kesme hedefi tasinir/dondurulurse kaynak duzlem/cizgi/3DFACE onunla
        // rijit donusur. Donusturulecek tam kume bu surukleme icin bir kez kurulur.
        gumballTransformSet_ = transformIndicesWithAttachedCutSources(selectedModels_);
    }
    const Vec3 pivot = gumballDragStartOrigin_;
    if (gumballIsAxis(gumballDrag_)) {
        const double t = (x - gumballDragScreenOrigin_.x) * gumballDragAxisUnit_.x +
                         (y - gumballDragScreenOrigin_.y) * gumballDragAxisUnit_.y;
        const double dist = (t - gumballDragT0_) / std::max(1e-6, gumballDragPixelsPerWorld_);
        const Vec3 delta = gumballDragAxisWorld_ * dist;
        const Vec3 step = delta - gumballAppliedDelta_;
        if (std::abs(step.x) + std::abs(step.y) + std::abs(step.z) > 1e-12) {
            document_.moveModels(gumballTransformSet_, step);
            gumballAppliedDelta_ = delta;
            gumballOrigin_ = gumballDragStartOrigin_ + delta;
        }
    } else if (gumballIsRotate(gumballDrag_)) {
        const double ang = std::atan2(y - gumballDragScreenOrigin_.y,
                                      x - gumballDragScreenOrigin_.x);
        double d = ang - gumballDragPrevAngle_;
        if (d > 3.141592653589793) d -= 6.283185307179586;
        else if (d < -3.141592653589793) d += 6.283185307179586;
        gumballDragPrevAngle_ = ang;
        gumballTotalAngle_ += d * gumballDragSign_;
        const double step = gumballTotalAngle_ - gumballAppliedAngle_;
        if (std::abs(step) > 1e-9) {
            document_.rotateModels(gumballTransformSet_, pivot, gumballDragAxisWorld_, step);
            gumballAppliedAngle_ = gumballTotalAngle_;
        }
    } else if (gumballIsScaleAxis(gumballDrag_)) {
        const double t = (x - gumballDragScreenOrigin_.x) * gumballDragAxisUnit_.x +
                         (y - gumballDragScreenOrigin_.y) * gumballDragAxisUnit_.y;
        if (std::abs(gumballDragT0_) > 6.0) {
            const double f = std::min(100.0, std::max(0.02, t / std::abs(gumballDragT0_)));
            const double step = f / gumballAppliedFactor_;
            if (std::abs(step - 1.0) > 1e-9) {
                Vec3 fac{1, 1, 1};
                const int ai = gumballAxisIndex(gumballDrag_);
                (ai == 0 ? fac.x : ai == 1 ? fac.y : fac.z) = step;
                const Vec3 inv{1.0 / fac.x, 1.0 / fac.y, 1.0 / fac.z};
                document_.transformModels(selectedModels_, pivot,
                                          gumballLocalScale(gumballFrame_, fac),
                                          gumballLocalScale(gumballFrame_, inv));
                gumballAppliedFactor_ = f;
            }
        }
    } else if (gumballDrag_ == GumballHandle::ScaleUniform) {
        const double d = std::hypot(x - gumballDragScreenOrigin_.x,
                                    y - gumballDragScreenOrigin_.y);
        const double f = std::min(100.0, std::max(0.02, d / std::max(1.0, gumballDragStartDist_)));
        const double step = f / gumballAppliedFactor_;
        if (std::abs(step - 1.0) > 1e-9) {
            document_.scaleModels(selectedModels_, pivot, Vec3{step, step, step});
            gumballAppliedFactor_ = f;
        }
    } else {
        const Vec3 wp = gumballPlanePoint(x, y, gumballDrag_);
        const Vec3 delta = wp - gumballDragStartWorld_;
        const Vec3 step = delta - gumballAppliedDelta_;
        if (std::abs(step.x) + std::abs(step.y) + std::abs(step.z) > 1e-12) {
            document_.moveModels(gumballTransformSet_, step);
            gumballAppliedDelta_ = delta;
            gumballOrigin_ = gumballDragStartOrigin_ + delta;
        }
    }
    // Durum geri bildirimi: rotasyon acisi / olcek faktoru.
    if (gumballIsRotate(gumballDrag_)) {
        wchar_t buf[96]{};
        std::swprintf(buf, std::size(buf), L"Gumball donusme: %.2f°",
                      gumballTotalAngle_ * 57.29577951308232);
        publishStatus(buf);
    } else if (gumballIsScaleAxis(gumballDrag_) || gumballDrag_ == GumballHandle::ScaleUniform) {
        wchar_t buf[96]{};
        std::swprintf(buf, std::size(buf), L"Gumball olcek: %.4f x", gumballAppliedFactor_);
        publishStatus(buf);
    } else {
        updateStatus();
    }
    invalidateCanvas();
}

void Application::gumballEndDrag() {
    if (gumballDrag_ == GumballHandle::None) return;
#ifdef MM_HAS_OCC
    // P7: gercek bir tasima/cevirme/olcek oldu mu (yalniz tik degil). Kesme
    // recompute'u icin bu bilgi reset'ten ONCE yakalanmali.
    const bool didTransform = gumballUndoStarted_;
    // P9: yalniz RIJIT donusumler (tasima/dondurme) kesme hedefinin tabanini
    // yeniden uretir; olcek + kesme desteklenmedigi icin olcekte recompute
    // anlamsizdir ve olceklenmis katiyi bozardi.
    const bool rigidTransform = !(gumballIsScaleAxis(gumballDrag_) ||
                                  gumballDrag_ == GumballHandle::ScaleUniform);
    // P10: gumballTransformSet_ asagida temizleniyor; recompute icin SIMDI
    // kopyala (yoksa bos kume gider ve tasinan kaynak/hedef kesme guncellemez).
    const std::vector<std::size_t> movedSet = gumballTransformSet_;
    // B1: bulon display tasinirsa gerekli olan net oteleme (reset'ten ONCE).
    const Vec3 appliedDelta = gumballAppliedDelta_;
#endif
    gumballDrag_ = GumballHandle::None;
    gumballNumericActive_ = false;
    gumballPointerMoved_ = false;
    gumballUndoStarted_ = false;
    gumballCopyMode_ = false;
    gumballCopyMade_ = false;
    gumballCopyOriginals_.clear();
    gumballTransformSet_.clear();
    input_.clear();
    if (canvas_) ReleaseCapture();
    gumballAppliedDelta_ = {};
    gumballAppliedAngle_ = 0.0;
    gumballTotalAngle_ = 0.0;
    gumballAppliedFactor_ = 1.0;
    updateGumball();
    updateStatus();
    invalidateCanvas();
#ifdef MM_HAS_OCC
    // P7+P9: gumball ile tasinan/cevrilen varlik bir kesme KAYNAGI/ARACI veya
    // HEDEFI ise bagli hedefleri yeniden hesapla (rijit donusumde hedef tabani
    // da yeniden uretilir). gumballTransformSet_ = secim + bagli kaynaklar.
    if (didTransform && rigidTransform)
        recomputeTargetsForMovedModels(movedSet);
    // B1: gumball ile tasinan bulon display'ini senkronla (origin + delik + display).
    if (didTransform && rigidTransform)
        syncBoltGroupsForMoved(movedSet, appliedDelta);
    // 2d-2b: gumball ile tasinan/dondurulen kolon/kirise bagli End Plate'leri yeniden hesapla.
    if (didTransform && rigidTransform) {
        std::vector<EntityId> movedIds;
        movedIds.reserve(movedSet.size());
        for (const std::size_t idx : movedSet) movedIds.push_back(document_.modelId(idx));
        if (recomputeEndPlateConnectionsFor(movedIds))
            recomputeComponentInstancesFor(movedIds);
    }
#endif
}

// Escape ile iptal: uygulanan toplam donusumun TERSINI uygulayip geometriyi
// drag oncesi haline dondurur (undo kaydinda forward+inverse net sifir kalir).
void Application::gumballCancelDrag() {
    if (gumballDrag_ == GumballHandle::None) return;
    if (!gumballUndoStarted_) { gumballEndDrag(); return; }
    const Vec3 pivot = gumballDragStartOrigin_;
    const Vec3 negDelta{-gumballAppliedDelta_.x, -gumballAppliedDelta_.y,
                        -gumballAppliedDelta_.z};
    if (gumballCopyMade_) {
        // Shift-kopya iptali: kopyalar silinir, secim orijinallere doner.
        // Kayit acik kaldigi icin Delete op'i ayni geri-alma adimina yazilir:
        // Add + Transform + Delete net sifir — geometri drag oncesi haldedir.
        document_.deleteModels(selectedModels_);
        selectedModels_ = gumballCopyOriginals_;
    } else if (gumballIsAxis(gumballDrag_)) {
        document_.moveModels(gumballTransformSet_, negDelta);
    } else if (gumballIsRotate(gumballDrag_)) {
        document_.rotateModels(gumballTransformSet_, pivot, gumballDragAxisWorld_,
                               -gumballTotalAngle_);
    } else if (gumballIsScaleAxis(gumballDrag_)) {
        Vec3 fac{1, 1, 1};
        const int ai = gumballAxisIndex(gumballDrag_);
        (ai == 0 ? fac.x : ai == 1 ? fac.y : fac.z) = 1.0 / gumballAppliedFactor_;
        const Vec3 inv{1.0 / fac.x, 1.0 / fac.y, 1.0 / fac.z};
        document_.transformModels(selectedModels_, pivot,
                                  gumballLocalScale(gumballFrame_, fac),
                                  gumballLocalScale(gumballFrame_, inv));
    } else if (gumballDrag_ == GumballHandle::ScaleUniform) {
        const double inv = 1.0 / gumballAppliedFactor_;
        document_.scaleModels(selectedModels_, pivot, Vec3{inv, inv, inv});
    } else {
        document_.moveModels(gumballTransformSet_, negDelta);
    }
    if (canvas_) ReleaseCapture();
    gumballDrag_ = GumballHandle::None;
    gumballAppliedDelta_ = {};
    gumballAppliedAngle_ = 0.0;
    gumballTotalAngle_ = 0.0;
    gumballAppliedFactor_ = 1.0;
    gumballCopyMode_ = false;
    gumballCopyMade_ = false;
    gumballCopyOriginals_.clear();
    gumballTransformSet_.clear();
    updateGumball();
    updateStatus();
    invalidateCanvas();
}

// A click (not a drag) opens the existing Qt parameter edit box.
// Release native capture before entering its nested modal event loop.
void Application::gumballRequestNumeric() {
    if (gumballDrag_ == GumballHandle::None || gumballNumericActive_) return;
    gumballNumericActive_ = true;
    ReleaseCapture();
    if (parameterRequest_) {
        const int axis = gumballAxisIndex(gumballDrag_);
        const bool plane = gumballIsPlane(gumballDrag_);
        const bool center = gumballDrag_ == GumballHandle::Center;
        const int firstAxis = plane ? static_cast<int>(gumballDrag_) - 3 : 0;
        const int dimensions = plane ? 2 : center ? 3 : 1;
        const std::wstring axisName = plane ? std::wstring({L"XYZ"[firstAxis], L"XYZ"[(firstAxis+1)%3]}) :
            axis >= 0 ? std::wstring(1, L"XYZ"[axis]) : L"XYZ";
        const bool scaling = gumballIsScaleAxis(gumballDrag_) || gumballDrag_ == GumballHandle::ScaleUniform;
        const std::wstring prompt = L"Gumball — Yerel " + axisName +
            (gumballIsRotate(gumballDrag_) ? L" dönüş açısı (derece, +/-)" :
             scaling ? L" ölçek faktörü (0.02–100)" :
             dimensions > 1 ? L" öteleme (mm, +/-; değerleri ; ile ayırın): " +
                (plane ? std::wstring(1, axisName[0]) + L";" + axisName[1] : L"X;Y;Z") :
             L" öteleme mesafesi (mm, +/-)");
        std::wstring text = scaling ? L"1" : plane ? L"0;0" : center ? L"0;0;0" : L"0";
        bool invalid = false;
        while (parameterRequest_((invalid ? L"Geçersiz değer. " : L"") + prompt, text, text)) {
            std::replace(text.begin(), text.end(), L',', L'.');
            std::wistringstream parser(text);
            parser.imbue(std::locale::classic());
            double values[3]{};
            bool valid = true;
            for (int i = 0; i < dimensions; ++i) {
                if (!(parser >> values[i]) || !std::isfinite(values[i])) { valid = false; break; }
                if (i + 1 < dimensions) {
                    wchar_t separator{};
                    if (!(parser >> separator) || separator != L';') { valid = false; break; }
                }
            }
            parser >> std::ws;
            valid = valid && parser.eof() && (!scaling || (values[0] >= 0.02 && values[0] <= 100.0));
            if (valid) {
                if (dimensions == 1) {
                    applyGumballNumeric(values[0]);
                } else {
                    Vec3 delta{};
                    for (int i = 0; i < dimensions; ++i)
                        delta = delta + gumballFrame_[(firstAxis+i)%3] * values[i];
                    if (delta.x != 0.0 || delta.y != 0.0 || delta.z != 0.0) {
                        pushUndoSnapshot();
                        gumballUndoStarted_ = true;
                        gumballCopyIfNeeded(); // Shift basiliysa kopyala
                        document_.moveModels(selectedModels_, delta);
                        gumballAppliedDelta_ = delta;
                        gumballOrigin_ = gumballDragStartOrigin_ + delta;
                    }
                }
                break;
            }
            invalid = true;
        }
    }
    gumballEndDrag();
    if (canvas_) SetFocus(canvas_);
}

// Gumball drag surerken numerik tam deger uygula.
// Eksen tasima -> mesafe (mm); rotasyon -> aci (derece); olcek -> faktor.
void Application::applyGumballNumeric(double value) {
    if (gumballDrag_ == GumballHandle::None || selectedModels_.empty() || !std::isfinite(value)) return;
    const bool scaling = gumballIsScaleAxis(gumballDrag_) || gumballDrag_ == GumballHandle::ScaleUniform;
    if (scaling && (value < 0.02 || value > 100.0)) return;
    if (!gumballIsAxis(gumballDrag_) && !gumballIsRotate(gumballDrag_) && !scaling) return;
    if (!gumballUndoStarted_) {
        if (value == (scaling ? 1.0 : 0.0)) return; // accepted no-op keeps redo history
        pushUndoSnapshot();
        gumballUndoStarted_ = true;
        gumballCopyIfNeeded(); // Shift basiliysa kopyala (orijinaller yerinde kalir)
        // P9: kesme hedefi tasinir/dondurulurse kaynak onunla rijit donusur.
        gumballTransformSet_ = transformIndicesWithAttachedCutSources(selectedModels_);
    }
    const Vec3 pivot = gumballDragStartOrigin_;
    if (gumballIsAxis(gumballDrag_)) {
        const Vec3 delta = gumballDragAxisWorld_ * value;
        const Vec3 step = delta - gumballAppliedDelta_;
        document_.moveModels(gumballTransformSet_, step);
        gumballAppliedDelta_ = delta;
        gumballOrigin_ = gumballDragStartOrigin_ + delta;
        wchar_t buf[96]{};
        std::swprintf(buf, std::size(buf), L"Gumball tasima: %.3f mm", value);
        publishStatus(buf);
    } else if (gumballIsRotate(gumballDrag_)) {
        const double total = value * 0.017453292519943295; // derece -> radyan
        const double step = total - gumballAppliedAngle_;
        document_.rotateModels(gumballTransformSet_, pivot, gumballDragAxisWorld_, step);
        gumballAppliedAngle_ = total;
        gumballTotalAngle_ = total;
        wchar_t buf[96]{};
        std::swprintf(buf, std::size(buf), L"Gumball donusme: %.3f°", value);
        publishStatus(buf);
    } else if (gumballIsScaleAxis(gumballDrag_)) {
        const double f = std::min(100.0, std::max(0.02, value));
        const double step = f / gumballAppliedFactor_;
        Vec3 fac{1, 1, 1};
        const int ai = gumballAxisIndex(gumballDrag_);
        (ai == 0 ? fac.x : ai == 1 ? fac.y : fac.z) = step;
        const Vec3 inv{1.0 / fac.x, 1.0 / fac.y, 1.0 / fac.z};
        document_.transformModels(selectedModels_, pivot,
                                  gumballLocalScale(gumballFrame_, fac),
                                  gumballLocalScale(gumballFrame_, inv));
        gumballAppliedFactor_ = f;
        wchar_t buf[96]{};
        std::swprintf(buf, std::size(buf), L"Gumball olcek: %.4f x", f);
        publishStatus(buf);
    } else if (gumballDrag_ == GumballHandle::ScaleUniform) {
        const double f = std::min(100.0, std::max(0.02, value));
        const double step = f / gumballAppliedFactor_;
        document_.scaleModels(selectedModels_, pivot, Vec3{step, step, step});
        gumballAppliedFactor_ = f;
        wchar_t buf[96]{};
        std::swprintf(buf, std::size(buf), L"Gumball olcek: %.4f x", f);
        publishStatus(buf);
    } else {
        // Duzlem/merkez tasimada tek sayi yon belirlemez — yoksay.
        MessageBeep(MB_ICONWARNING);
        return;
    }
    updateGumball();
    invalidateCanvas();
}

void Application::clearSnapFade() {
    if (snapFadeTimerArmed_) {
        KillTimer(window_, 8);
        snapFadeTimerArmed_ = false;
    }
    fadingSnap_.reset();
}

void Application::armSnapFadeTimer() {
    if (snapFadeTimerArmed_) return;
    // +30 ms pay: timer siniri gecmeden izin kalktigini garanti eder.
    const double holdMs = std::clamp(snapSettings_.holdTimeMs, 1.0, 60000.0);
    SetTimer(window_, 8, static_cast<UINT>(holdMs + 30.0), nullptr);
    snapFadeTimerArmed_ = true;
}

bool Application::fadingSnapVisible() const noexcept {
    if (!fadingSnap_) return false;
    const double elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - fadingSnapSince_).count();
    return elapsedMs < snapSettings_.holdTimeMs;
}

DraftView Application::draftView() const {
    DraftView view;
    view.tool = tool_; view.visualStyle = visualStyle_; view.anchor = anchor_; view.facePoints = facePoints_;
    if (hover_) {
        view.cursor = hover_->point;
        view.snapType = hover_->type;
        view.orthoAxis = hover_->orthoAxis;
    }
    // H-6: gecersizlesen tutulan snap'in soluk gorsel izi — yalniz suresi
    // (holdTimeMs) dolmamissa; temizlik timer 8'de de yapilir, burasi
    // timer olmasa bile (ornegin holdTimeMs ayari degisti) dogru cizdirir.
    if (fadingSnap_ && fadingSnapVisible()) {
        view.fadingSnapPoint = fadingSnap_->point;
        view.fadingSnapType = fadingSnap_->type;
    }
    view.orthoEnabled = orthoEnabled_;
    view.drawingActive = drawingActive_; view.snapEnabled = snapEnabled_;
    view.gridSnapEnabled = gridSnapEnabled_; view.dynamicInputEnabled = dynamicInputEnabled_;
    view.performanceOverlayEnabled = performanceOverlayEnabled_;
    view.polarTrackingEnabled = polarTrackingEnabled_; view.polarTrackingLocked = polarTrackingLocked_;
    view.temporaryTrackingLocked = temporaryTrackingLocked_;
    view.temporaryTrackingPoints = temporaryTrackingPoints_;
    view.temporaryTrackingGuides = temporaryTrackingGuides_;
    view.temporaryDerivedPoints = temporaryDerivedPoints_;
    view.temporaryPerpendicularPoints = temporaryPerpendicularPoints_;
    // UI-6a: marker olcegi + kalem kalinligi (SnapSettings'ten, DPI olcekli).
    const double dpi = dpiScale();
    view.snapMarkerScale =
        std::max(1, static_cast<int>(std::lround(snapSettings_.markerScale * dpi)));
    view.snapMarkerPenWidth =
        std::max(1, static_cast<int>(std::lround(snapSettings_.markerPenWidth * dpi)));
    view.workPlaneZ = workPlane_.origin.z; view.workPlane = workPlane_;
    view.workPlanePicking = workPlanePicking_; view.workPlanePoints = workPlanePoints_;
    view.twoPointViewDirectionActive =
        workPlanePicking_ && pointPickPurpose_ == PointPickPurpose::TwoPointViewDirection;
    view.twoPointViewDirection = twoPointViewNormal_;
    view.workPlaneGhostVisible = workPlaneGhostVisible_;
    view.workPlanePreview = workPlanePreview_;
    // Donus merkezi (R) isareti: aktif pencerenin kamerasi. Renderer dunya
    // noktasini kendi kamerasiyla projekte eder (pasif pencerede slot.camera).
    view.orbitPivotVisible = camera_.hasOrbitPivot();
    if (const auto& pivot = camera_.orbitPivot()) view.orbitPivot = *pivot;
    view.input = input_; view.cursorScreen = cursorScreen_;
    view.transformCommand = transformCommand_; view.transformPhase = transformPhase_;
    view.selectedModels = selectedModels_; view.selectionFirstCorner = selectionFirstCorner_;
    view.selectedCutModifiers = selectedCutModifiers_;
    view.hoverModel = hoverModel_; view.hoverCutModifier = hoverCutModifier_;
    view.hoverFaceModel = hoverFaceModel_; view.hoverFaceIndices = hoverFaceIndices_;
    view.transformBase = transformBase_;
    view.offsetDistance = offsetDistance_;
    view.filletRadius = filletRadius_;
    view.filletFirstPick = filletFirstPick_;
    view.arrayItemCount = arrayItemCount_;
    view.modifierBoundaries = modifierBoundaries_;
    // COMPONENT SIMGELERI: End Plate + universal parametrik component (Fin Plate
    // vb.) levha merkezleri. Renderer buyuk tiklama isareti cizer; hit-test
    // componentGlyphModelAt AYNI listeyi (collectComponentGlyphs) kullanir.
    view.componentGlyphs.clear();
    view.componentGlyphEntities.clear();
    view.componentGlyphTypes.clear();
    view.displayFilter = document_.displayFilter();
    if (view.displayFilter.isVisible(DisplayCategory::ComponentSymbols))
    for (const ComponentGlyph& glyph : collectComponentGlyphs(document_)) {
        view.componentGlyphs.push_back(glyph.anchor);
        view.componentGlyphEntities.push_back(glyph.entityId);
        view.componentGlyphTypes.push_back(glyph.typeId);
    }
    // KAYNAK SIMGELERI: secili kaynak indeksleri (renderer glifi vurgular).
    view.selectedWelds = selectedWelds_;
    view.trimExtendPreviewSuppressed = trimExtendPreviewSuppressed_;
    view.zoomWindowActive = zoomWindowActive_; view.zoomWindowFirstCorner = zoomWindowFirstCorner_;
    view.interactiveNavigation = rotating_ || panning2D_ || viewCubeManipulating_ ||
                                 snapPreviewActive_;
    view.motionOverlay = snapPreviewActive_ && !rotating_ && !panning2D_ &&
                         !viewCubeManipulating_ && !wheelNavigating_;
    view.snapPreviewActive = snapPreviewActive_;
    view.wheelNavigating = wheelNavigating_; view.rotating = rotating_;
    view.panning = panning2D_; view.viewCubeActive = viewCubeManipulating_ || viewCubeAnimActive_;
    // RASTER ONIZLEME: yalniz 2B pan (I4) — son kareyi offset ile kaydirir
    // (carpan 1.0 = olcek yok = bulaniklik yok). Tekerlek zoom FULL REDRAW
    // yapar: interactiveNavigation'a wheelNavigating_ DAHIL EDILMEZ, boylece
    // zoom sirasinda yuzler keskin cizilir (wireframe'e dusme / bulanik esnetme yok).
    const bool pan2DPreview = panning2D_ && mode_ == EditMode::Draw2D;
    view.rasterZoomPreview = pan2DPreview;
    view.rasterZoomFactor = 1.0;
    view.rasterZoomOffset = pan2DPreview ? pan2DPreviewOffset_ : Vec2{};
    // Profil uc tutamagi (grip edit) vurgusu + move track line.
    if (profileGrip_) {
        view.activeGripSolid = profileGrip_->solidIndex;
        view.activeGripEndIsTo = profileGrip_->endIsTo;
        view.gripMoveActive = true;
        view.gripTrackFrom = profileGrip_->trackFrom;
        view.gripTrackTo = profileGrip_->cursorPoint;
    }
    // KONTROL NOKTASI COKLU SECIMI: isaretli noktalar + canli pencere.
    view.selectedGrips = selectedGrips_;
    view.gripSelectionFirstCorner = gripSelectionFirstCorner_;
    // RHINO TARZI GUMBALL
    view.gumballVisible = gumballVisible_;
    view.gumball3D = (mode_ == EditMode::View3D);
    view.gumballOrigin = gumballOrigin_;
    view.gumballWorldSize = gumballVisible_ ? gumballWorldLength() : 1.0;
    view.gumballHover = static_cast<int>(gumballHover_);
    view.gumballDragging = (gumballDrag_ != GumballHandle::None);
    view.gumballAxisX = gumballFrame_[0];
    view.gumballAxisY = gumballFrame_[1];
    view.gumballAxisZ = gumballFrame_[2];
    view.componentGumballVisible = componentGumball_;
    view.componentGumballOrigin = componentGumballAnchor_;
    view.componentGumballHover = componentGumballHover_;
    view.viewSlab = viewDef_ ? &*viewDef_ : nullptr; // ikincil gorunus: derinlik dilimi
    return view;
}

void Application::runRenderBenchmark() {
    if (!canvas_) return;
    {
        FILE* diag = fopen("model-maker-render.log", "a");
        if (diag) {
            fprintf(diag, "BENCH-START models=%zu\n", document_.models().size());
            fclose(diag);
        }
    }
    if (statusCallback_) statusCallback_(L"Benchmark çalışıyor — GDI fazı...");

    const EditMode originalMode = mode_;
    const bool originalGpu = gpuLinesEnabled_;
    mode_ = EditMode::View3D; // 2B'de GL overlay kapali — karsilastirma 3B'de

    RECT wc{}; GetClientRect(canvas_, &wc);
    const int vw = std::max(1L, wc.right), vh = std::max(1L, wc.bottom);

    const auto pumpUntilFrame = [&](std::uint64_t target) {
        for (int guard = 0; guard < 120; ++guard) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (renderer_->performanceFrameNumber() >= target) return true;
            }
            if (renderer_->performanceFrameNumber() >= target) return true;
            Sleep(5);
        }
        return false;
    };

    const auto benchBackend = [&](const char* label) {
        double total = 0, mn = 1e9, mx = 0; int n = 0;
        const auto step = [&](auto&& apply) {
            apply();
            invalidateCanvas();
            const std::uint64_t target = renderer_->performanceFrameNumber() + 1;
            if (!pumpUntilFrame(target)) return;
            const auto sample = renderer_->latestPerformanceSample();
            total += sample.cpuFrameMilliseconds; ++n;
            mn = std::min(mn, sample.cpuFrameMilliseconds);
            mx = std::max(mx, sample.cpuFrameMilliseconds);
        };
        for (int i = 0; i < 8; ++i) step([] {});
        for (int i = 0; i < 24; ++i) step([&] { camera_.rotate(0.04, 0.0); });
        for (int i = 0; i < 24; ++i)
            step([&] { camera_.zoom3DAt({vw / 2.0, vh / 2.0}, 1.03, vw, vh); });
        for (int i = 0; i < 24; ++i) step([&] { camera_.pan3DByPixels(6.0, 3.0); });
        FILE* f = fopen("model-maker-render.log", "a");
        if (f) {
            fprintf(f, "BENCH-RESULT %s frames=%d avg=%.3f ms min=%.3f ms max=%.3f ms\n",
                    label, n, n ? total / n : 0.0, n ? mn : 0.0, n ? mx : 0.0);
            fclose(f);
        }
    };

    // Uc olcekte olc: 20k / 100k / 250k — GL'nin sabit kompozit maliyetine
    // karsi GDI'nin cizgi-basina maliyeti; kirilma noktasi bu uc noktadan cikar.
    const std::size_t scales[] = {20'000, 100'000, 250'000};
    for (const std::size_t scale : scales) {
        document_.clear();
        std::uint32_t seed = 12345u;
        const auto rnd = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8) / 16777215.0; // [0,1)
        };
        document_.reserveModels(scale);
        for (std::size_t i = 0; i < scale; ++i) {
            const Vec3 a{(rnd() - 0.5) * 100.0, (rnd() - 0.5) * 100.0, (rnd() - 0.5) * 100.0};
            const Vec3 b{a.x + (rnd() - 0.5) * 4.0, a.y + (rnd() - 0.5) * 4.0, a.z + (rnd() - 0.5) * 4.0};
            document_.addModel(WireframeModel::line(a, b));
        }
        FILE* scaleLog = fopen("model-maker-render.log", "a");
        if (scaleLog) { fprintf(scaleLog, "BENCH-SCALE %zu\n", scale); fclose(scaleLog); }
        if (gpuLinesEnabled_) toggleGpuLines();
        benchBackend("GDI");
        if (!gpuLinesEnabled_) toggleGpuLines();
        benchBackend("GL");
    }

    if (gpuLinesEnabled_ != originalGpu) toggleGpuLines();
    mode_ = originalMode;
    if (statusCallback_) statusCallback_(L"Benchmark tamamlandı — render.log'a bakın");
    updateStatus();
    invalidateCanvas();
}

bool Application::dispatchKeyChord(unsigned int virtualKey) {
    // ESC yerel girdi temizligi icin canvas'ta kalir (asagidaki ozel dallar).
    // TAB tek basina da TP kaydi icin ozel dalda tutulur; ama Ctrl+Tab /
    // Ctrl+Shift+Tab buraya iner ve komut KAYDINDAN (view.next/view.previous)
    // cozulur — QMdiArea/QTabWidget'in kendi Ctrl+Tab'i yok, tek yol kayit.
    if (virtualKey == VK_ESCAPE) return false;
    const std::string key = mm::keyNameFromVirtualKey(virtualKey);
    if (key.empty()) return false;
    if (!commandDispatcher_) return false;   // bagli degilse tus yutulmaz

    static const mm::CommandCatalog catalog = mm::buildCommandCatalog();
    std::string chord;
    if (GetKeyState(VK_CONTROL) & 0x8000) chord += "Ctrl+";
    if (GetKeyState(VK_MENU) & 0x8000) chord += "Alt+";
    if (GetKeyState(VK_SHIFT) & 0x8000) chord += "Shift+";
    chord += key;

    const mm::CommandDef* def = catalog.registry.commandForShortcut(chord);
    if (!def) return false;
    return commandDispatcher_(def->id);
}

void Application::toggleDynamicInput() {
    dynamicInputEnabled_ = !dynamicInputEnabled_;
    updateControls();
    invalidateCanvas();
}

void Application::togglePerformanceOverlay() {
    performanceOverlayEnabled_ = !performanceOverlayEnabled_;
    invalidateCanvas();
}

void Application::setVisualStyle(VisualStyle style) noexcept {
    // Gorsel stil (Alt+1..4): Wireframe / Tar-Şeffaf / Hidden / Solid.
    // Hidden = Wireframe'in derinlik duyarli varyanti: cizgiler gorunur ama
    // arkadakiler soluk cizilir (renderer mevcut stillerle esler).
    visualStyle_ = style;
    updateControls();
    invalidateCanvas();
}

void Application::togglePolarTracking() {
    // Tek kaynak: kurdele dugmesi, F10 (WM_SYSKEYDOWN) ve dis pencere proc'u.
    polarTrackingEnabled_ = !polarTrackingEnabled_;
    if (polarTrackingEnabled_) {
        orthoEnabled_ = false; // ikisi ayni anda acik olmaz (AutoCAD davranisi)
    } else {
        clearTemporaryTracking(); // kalinti TP/guide cizgileri ekranda kalmasin
    }
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::toggleWorkPlaneGhost() {
    // Tek kaynak: menu/kurdele, F7 (canvas proc) ve dis pencere proc'u.
    // Yalnizca cizim katmani — secim ve snap'i ETKILEMEZ.
    workPlaneGhostVisible_ = !workPlaneGhostVisible_;
    updateControls();
    updateStatus();
    invalidateCanvas();
}

void Application::toggleGpuLines() {
    startupNotice_.clear(); // elle F6 / yeni deneme: eski dusus notu gecersiz
    gpuLinesEnabled_ = !gpuLinesEnabled_;
    if (gpuLinesEnabled_ && !backendInitTried_) {
        // Ilk GL acilisinda backend uretilir (GL basarisizsa GDI'ye dus).
        backendInitTried_ = true;
        RECT canvasRect{}; GetClientRect(canvas_, &canvasRect);
        bool glReady = false;
        try {
            renderBackend_ = createOpenGLRenderBackend();
            glReady = renderBackend_ &&
                      renderBackend_->initialize(canvas_, canvasRect.right, canvasRect.bottom);
        } catch (...) {
            glReady = false; // bad_alloc vb. — GDI'ye dus, uygulama cokmesin
        }
        if (!glReady) {
            if (renderBackend_) { renderBackend_->shutdown(); renderBackend_.reset(); }
            try {
                renderBackend_ = createGdiRenderBackend();
                if (renderBackend_)
                    renderBackend_->initialize(canvas_, canvasRect.right, canvasRect.bottom);
            } catch (...) {
                renderBackend_.reset(); // backend yok -> renderer saf GDI yolu
            }
        }
    }
    FILE* diag = fopen("model-maker-render.log", "a");
    if (diag) {
        const bool glWillBeActive = gpuLinesEnabled_ && renderBackend_ &&
                                    renderBackend_->isHardwareAccelerated();
        fprintf(diag, "BACKEND-TOGGLE %s\n", glWillBeActive ? "GL" : "GDI");
        fclose(diag);
    }
    if (gpuLinesEnabled_ && renderBackend_)
        renderBackend_->resetDiagnostics(); // taze GLDIAG verisi
    updateStatus();
    invalidateCanvas();
}

std::optional<std::filesystem::path> Application::chooseFile(bool save, bool dxf) const {
    wchar_t filename[MAX_PATH]{};
    OPENFILENAMEW dialog{}; dialog.lStructSize = sizeof(dialog); dialog.hwndOwner = window_;
    dialog.lpstrFilter = dxf
        ? L"AutoCAD ASCII DXF (*.dxf)\0*.dxf\0Tüm dosyalar (*.*)\0*.*\0"
        : L"Model Maker Wireframe (*.mmw)\0*.mmw\0Tüm dosyalar (*.*)\0*.*\0";
    dialog.lpstrFile = filename; dialog.nMaxFile = MAX_PATH; dialog.lpstrDefExt = dxf ? L"dxf" : L"mmw";
    dialog.Flags = OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const BOOL accepted = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
    if (!accepted) return std::nullopt;
    return std::filesystem::path(filename);
}

void Application::newDocument() {
    cancelPendingComponentCommand();
    document_.clear(); // B-Rep magazasi (Document-sahipli) da sifirlanir
    profileGrip_.reset();
    currentFilePath_.reset();
    refreshLayerCombo();
    if (workPlanePicking_) cancelWorkPlaneCommand();
    if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
    else cancelDrawing();
    camera_.reset();
    drawingActive_ = mode_ == EditMode::Draw2D;
    updateHover(cursorScreen_.x, cursorScreen_.y);
    updateControls();
    updateStatus();
    invalidateCanvas();
}

namespace {
// Dosya ac/kaydet boyunca ilerleme penceresini acik tutar; HER cikis yolunda (istisna dahil)
// kapatir. Sink bos ise hicbir sey yapmaz -> Qt shell baglamadiysa davranis degismez.
struct IoProgressGuard {
    Application::IoProgressSink* sink;
    IoProgressGuard(Application::IoProgressSink* s, const char* title) : sink(s) {
        if (sink->begin) sink->begin(title, 0);
    }
    void report(int done, int total, const char* detail) {
        if (sink->update) sink->update(done, total, detail);
    }
    ~IoProgressGuard() {
        if (sink->end) sink->end();
    }
};
} // namespace

void Application::saveDocument() {
    // Kayitli/acik dosya uzerine kaydet (AutoCAD davranisi); yeni belge
    // veya Save As -> dosya diyalogu. currentFilePath_ save/open'ta hatirlanir.
    std::optional<std::filesystem::path> path = currentFilePath_;
    if (!path) path = chooseFile(true);
    if (!path) return;
    IoProgressGuard progress(&ioProgress_, "Kaydediliyor");
    try {
        document_.save(*path, openViewsSnapshot());
        currentFilePath_ = *path;
    } catch (const std::exception& error) { showError(L"Kaydetme başarısız", error); }
}

void Application::saveDocumentAs() {
    const auto path = chooseFile(true); if (!path) return;
    IoProgressGuard progress(&ioProgress_, "Kaydediliyor");
    try {
        document_.save(*path, openViewsSnapshot());
        currentFilePath_ = *path;
    } catch (const std::exception& error) { showError(L"Kaydetme başarısız", error); }
}

bool Application::saveDocumentPath(const std::wstring& path) {
    // GT-1: dosya secim diyalogu olmadan dogrudan belge kaydet (test modu).
    if (path.empty()) return false;
    IoProgressGuard progress(&ioProgress_, "Kaydediliyor");
    try {
        document_.save(path, openViewsSnapshot());
        currentFilePath_ = path;
        return true;
    } catch (const std::exception& error) {
        showError(L"Kaydetme başarısız", error);
        return false;
    }
}

void Application::openDocument() {
    const auto path = chooseFile(false);
    if (!path) return;
    openDocumentPath(*path);
}

bool Application::openDocumentPath(const std::wstring& path) {
    if (path.empty()) return false;
    cancelPendingComponentCommand();
    // Ilerleme penceresi: dosya okuma + acilis sonrasi agir yeniden uretim boyunca acik;
    // guard HER cikis yolunda kapatir (istisna dahil).
    IoProgressGuard progress(&ioProgress_, "Dosya açılıyor");
    try {
        // MM-5: PROJE KOMPONENT PAKETLERI — belge yuklenmeden ONCE. Document::load
        // bilinmeyen typeId'yi `orphan` isaretler; paket tipleri o an registry'de
        // hazir olmazsa geometri korunur ama recompute edilmez (veri kaybi yok,
        // islev kaybi var). Proje klasoru ayni typeId'yi kullanici klasorune gore
        // GOLGELER (bkz. component_package.hpp).
        loadComponentPackagesFrom(mm::projectComponentPackagesDir(path));
        std::vector<Mmw8View> loadedViews;
        document_.load(path, &loadedViews);
        // Yukleme belge icerigini TAMAMEN degistirir; Document-sahipli B-Rep
        // magazasini da Document::load() KENDISI sifirlar (MMW1..7 B-Rep
        // saklamaz → katilar yeniden uretilene kadar magaza bostur). Ayri bir
        // Application temizleme cagrisi GEREKMEZ.
        currentFilePath_ = path;
#ifdef MM_HAS_OCC
        // AÇILIS SONRASI PROFIL YENIDEN URETIMI: MMW8 yalniz MESH'i saklar;
        // profilin B-Rep'i (ve GUNCEL radiuslu kesiti) parametrelerden yeniden
        // uretilir. Eski surumde radiussuz kaydedilmis profiller acilinca
        // radiuslu gelir; bolt/kesme delikleri de yeniden B-Rep'te acilir.
        // recomputeCutTarget: ensureCutSolid + rebuildCutBaseSolid + kesme
        // zinciri + mesh tazeleme — profilin TAMAMINI guncel koddan kurar.
        // Ilerleme: asama sayisi GERCEK is adedidir (profil katilari + uc levhalar + bilesen partisi).
        // Kullaniciya "dondu" izlenimi vermemek icin pencere bu dongu boyunca acik kalir.
        const int totalSteps = static_cast<int>(document_.models().size()) +
                               static_cast<int>(document_.endPlateConnections().size()) + 1;
        int completedSteps = 0;
        progress.report(0, totalSteps, "Profil katıları yeniden üretiliyor");
        ensureProfileCatalog();
        int preservedMeshes = 0;
        std::string preservedIds;
        for (std::size_t i = 0; i < document_.models().size(); ++i) {
            if (!document_.models()[i].properties().profileName.empty()) {
                // KAYIT/OKUMA GUARD (Selahattin 2026-10-31: "sonradan attigim
                // capraz elemanlar yuklendiginde farkli yerlerde cikti"):
                // MMW8 hem mesh'i hem profilin PARAMETRELERINI saklar; burada
                // mesh parametrelerden YENIDEN uretilip YERINE yazilir. Kayit
                // aninda mesh ile parametreler ayrisMissA (mesh bir trim/kesme
                // sonucu, parametre ham eksen) eleman acilista KAYIYORDU.
                // Kural: yeniden uretim kaydedilmis bbox'i toleransin uzerinde
                // oynatiyorsa KAYDEDILEN geometri korunur — B-Rep yine guncel
                // parametrelerden yazilir, kesme/bulon calismaya devam eder.
                const mm::WireframeModel savedModel = document_.models()[i];
                const mm::EntityId savedModelId = document_.modelId(i);
                const mm::MeshExtent savedExtent = mm::meshExtent(savedModel.vertices());
                recomputeCutTarget(savedModelId);
                if (const auto idxOpt = document_.indexOfEntity(savedModelId)) {
                    const auto& regenerated = document_.models()[*idxOpt];
                    if (mm::reloadKeepsSavedMesh(savedExtent,
                                                 mm::meshExtent(regenerated.vertices()))) {
                        mm::WireframeModel restored = savedModel;
                        auto props = regenerated.properties();
                        restored.setProperties(std::move(props));
                        restored.setConstructionKind(regenerated.constructionKind());
                        document_.replaceModel(*idxOpt, {std::move(restored)});
                        ++preservedMeshes;
                        if (!preservedIds.empty()) preservedIds += ',';
                        preservedIds += std::to_string(static_cast<unsigned long long>(savedModelId));
                    }
                }
            }
            progress.report(++completedSteps, totalSteps, "Profil katıları yeniden üretiliyor");
        }
        if (preservedMeshes > 0) {
            // Kalici teshis: yeniden uretim kaydedilmis geometriyi kaydiriyordu,
            // KAYIT korundu (kullanici "ne kaydettiysem onu gorurum").
            solidStatusMessage_ = L"Kaydedilmiş geometri korundu: " +
                                  std::to_wstring(preservedMeshes) +
                                  L" profil (yeniden üretim elemanı kaydırıyordu).";
            if (FILE* diag = fopen("model-maker-render.log", "a")) {
                std::fprintf(diag, "LOAD-KEEP-SAVED-MESH count=%d ids=%s\n", preservedMeshes,
                             preservedIds.c_str());
                std::fclose(diag);
            }
        }
        // AÇILIS SONRASI END PLATE YENIDEN COZUMU (operation record semantigi):
        // baglanti KAYDI parametreleri tasir; pisirilmis levha/bulon geometrisi
        // degil. Kaydedilen parametreler (gap dahil) mevcut ana/ikincil parcalar
        // uzerine yeniden uygulanir -> kiris levhanin arka yuzune fit edilir,
        // bulonlar guncel desende atilir. Undo gecmisi load'da sifirlandigi icin
        // bu mutasyonlar geri alinmaz (dogru: dosya acmayi Ctrl+Z geri alamaz).
        for (std::size_t i = 0; i < document_.endPlateConnections().size(); ++i) {
            const auto prepared = prepareEndPlateConnection(i, nullptr);
            // parca kayboldu/cozulemedi: pisirilmis hal korunur
            if (prepared) commitEndPlateConnection(i, *prepared);
            progress.report(++completedSteps, totalSteps, "Uç levha bağlantıları yeniden çözülüyor");
        }
        // P-1/6: PAKET DEGISTI MI? .mmw kaydi, uygulandigi paketin icerik
        // ozetini tasir. Registry'deki ozet FARKLIYSA (Studio Ctrl+S / paket
        // yeniden ice aktarildi) ornek madde 3 kuralina gore yeniden eslenir
        // (ada gore parametre) ve asagidaki recompute ile yeniden uretilir;
        // rapor durum cubuguna yazilir. Ozetsiz (eski dosya) kayitlar
        // "bilinmiyor" sayilir — yalniz damgalanir, yeniden uretim zorlanmaz.
        std::wstring packageNote;   // P-1/6: recompute SONRASI yayinlanir
        {
            int stale = 0;
            std::vector<std::wstring> changed;
            for (std::size_t i = 0; i < document_.componentInstances().size(); ++i) {
                ComponentInstanceRecord rec = document_.componentInstances()[i];
                if (rec.orphan) continue;
                const ComponentType* type = ComponentRegistry::instance().findType(rec.typeId);
                if (type == nullptr) continue;
                if (type->packageChecksum.empty()) continue;
                if (rec.packageChecksum == type->packageChecksum) continue;
                const bool unknownBefore = rec.packageChecksum.empty();
                ComponentParamRemap rep;
                rec.params = mm::remapParamsToSpecs(type->params, rec.params, &rep);
                rec.schemaVersion = type->schemaVersion;
                rec.packageChecksum = type->packageChecksum;
                if (!document_.setComponentInstance(i, rec)) continue;
                ++stale;
                if (!unknownBefore) changed.push_back(rec.typeId);
            }
            if (stale > 0) {
                std::wstring& msg = packageNote;
                msg = L"Paket güncellendi: " + std::to_wstring(stale) +
                      L" örnek yeniden üretildi";
                if (!changed.empty()) {
                    msg += L" (";
                    for (std::size_t k = 0; k < changed.size(); ++k) {
                        if (k) msg += L", ";
                        msg += changed[k];
                    }
                    msg += L")";
                }
                appendStartupLog(L"[paket-checksum] " + msg);
            }
        }
        // P1: AÇILIS SONRASI PARAMETRIK COMPONENT RECOMPUTE (Fin Plate vb.).
        // ComponentInstanceRecord parametreleri tasir; acilista yeniden uretilir
        // (roleKey->EntityId korunur, MMW8 'N' blogu sayesinde). Bilinmeyen typeId
        // (orphan) atlanir — kayit korunur, geometri uretilmez.
        //
        // TRANSACTION: load undo gecmisini sifirladigi icin burada ACIK kayit
        // yoktur; materializer openOwnRecord=false ile yazarsa erken mutasyonlar
        // kayit disi kalir ve basarisizlikta rollbackOpenRecord() false doner
        // (kismi yazim kalir). Bu yuzden recompute ONCESINDE snapshot acilir;
        // basariliysa load geri alinamaz oldugu icin gecmis yeniden temizlenir.
        {
            std::vector<EntityId> allParts;
            for (const auto& rec : document_.componentInstances()) {
                if (rec.mainPart != kInvalidEntityId) allParts.push_back(rec.mainPart);
                for (const EntityId sid : rec.secondaryParts) allParts.push_back(sid);
            }
            if (!allParts.empty()) {
                document_.pushSnapshot();
                recomputeComponentInstancesFor(allParts);
                document_.clearHistory();
            }
            progress.report(++completedSteps, totalSteps, "Bileşen geometrisi yeniden üretiliyor");
        }
#endif
        // KULLANICI KATALOGU ORPHAN TESHISI: proje, registry'de kayitli olmayan
        // bir typeId'ye sahip component iceriyorsa (ornegin baska bilgisayardaki
        // derived sablon) geometri KORUNUR ama recompute edilmez; acik uyari ver.
        {
            std::vector<std::wstring> orphans;
            for (const auto& rec : document_.componentInstances())
                if (rec.orphan) orphans.push_back(rec.typeId);
            if (!orphans.empty()) {
                std::wstring msg =
                    L"Uyarı: kayıtlı olmayan component türü (recompute edilmez, geometri korunur): ";
                for (std::size_t i = 0; i < orphans.size(); ++i) {
                    if (i) msg += L", ";
                    msg += orphans[i];
                }
                publishStatus(msg);
                appendStartupLog(L"[paket-eksik] " + msg);
            }
        }
        // P-1/6: paket ozeti raporu EN SON yayinlanir — aksi halde recompute'in
        // "Component otomatik yenilendi" mesaji bunu ezer.
        if (!packageNote.empty()) publishStatus(packageNote);
        purgeStaleAxisLines();
        refreshLayerCombo();
        if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
        else cancelDrawing();
        // AÇILIS SONRASI GÖRÜNÜM RESTORE: kaydedilen ikincil görünümler yeniden
        // açılır (Tekla gibi). Callback yoksa (MDI bağlı değil / GT) atlanır.
        if (twoPointViewCallback_ && !loadedViews.empty()) {
            for (const auto& v : loadedViews)
                twoPointViewCallback_(fromMmw8View(v));
        }
        // Dosya acildiginda icerik ekrana sigsin (zoom extents).
        zoomExtents2D();
    } catch (const std::exception& error) {
        showError(L"Dosya açılamadı", error);
        return false;
    }
    return true;
}

void Application::importDxf() {
    if (dxfImportInProgress_) {
        if (dxfImportThread_.joinable()) dxfImportThread_.request_stop();
        return;
    }
    const auto path = chooseFile(false, true);
    if (!path) return;
    beginDxfImport(*path);
}

void Application::beginDxfImport(const std::filesystem::path& path) {
    if (dxfImportThread_.joinable()) dxfImportThread_.join();
    {
        std::lock_guard lock(dxfImportMutex_);
        pendingDxfDocument_.reset();
        pendingDxfError_.clear();
    }
    dxfBytesRead_ = 0;
    try { dxfTotalBytes_ = static_cast<std::uint64_t>(std::filesystem::file_size(path)); }
    catch (...) { dxfTotalBytes_ = 0; }
    dxfImportInProgress_ = true;
    if (dxfProgressBar_) SendMessageW(dxfProgressBar_, PBM_SETPOS, 0, 0);
    RECT importClient{};
    GetClientRect(window_, &importClient);
    layoutChildren(importClient.right, importClient.bottom);
    SetTimer(window_, 1, 100, nullptr);
    updateStatus();
    dxfImportThread_ = std::jthread([this, path](std::stop_token stopToken) {
        try {
            Document loaded = DxfFile::read(path, stopToken,
                [this](std::uint64_t completed, std::uint64_t total) {
                    dxfBytesRead_ = completed;
                    dxfTotalBytes_ = total;
                });
            std::lock_guard lock(dxfImportMutex_);
            pendingDxfDocument_ = std::move(loaded);
        } catch (const DxfImportCancelled&) {
        } catch (const std::exception& error) {
            std::lock_guard lock(dxfImportMutex_);
            pendingDxfError_ = error.what();
        }
        PostMessageW(window_, WM_APP + 2, 0, 0);
    });
}

void Application::finishDxfImport() {
    KillTimer(window_, 1);
    if (dxfImportThread_.joinable()) dxfImportThread_.join();
    std::optional<Document> loaded;
    std::string error;
    {
        std::lock_guard lock(dxfImportMutex_);
        loaded = std::move(pendingDxfDocument_);
        pendingDxfDocument_.reset();
        error = std::move(pendingDxfError_);
        pendingDxfError_.clear();
    }
    dxfImportInProgress_ = false;
    RECT finishedClient{};
    GetClientRect(window_, &finishedClient);
    layoutChildren(finishedClient.right, finishedClient.bottom);
    if (loaded) {
        if (workPlanePicking_) cancelWorkPlaneCommand();
        if (transformCommand_ != TransformCommand::None) cancelTransformCommand();
        cancelDrawing();
        hover_.reset();
        document_ = std::move(*loaded);
        document_.setDisplayFilter(displayFilter_); // gorunum ayarlari oturum boyunca korunur
        applyPickFilter(); // yeni belge: aktif gorunusun dilim filtresi
        refreshLayerCombo();
        const auto bounds = document_.bounds();
        drawingActive_ = mode_ == EditMode::Draw2D;
        if (bounds) {
            RECT canvasClient{};
            GetClientRect(canvas_, &canvasClient);
            if (mode_ == EditMode::View3D)
                camera_.fit3D(bounds->minimum, bounds->maximum,
                              std::max(1L, canvasClient.right), std::max(1L, canvasClient.bottom), 50.0);
            else
                camera_.fit2D(bounds->minimum, bounds->maximum,
                              std::max(1L, canvasClient.right), std::max(1L, canvasClient.bottom), 50.0);
        }
        updateControls();
        invalidateCanvas();
    } else {
        updateStatus();
    }
    if (!error.empty()) {
        const std::runtime_error importError(error);
        showError(L"DXF içe aktarma başarısız", importError);
    }
}

void Application::exportDxf() {
    const auto path = chooseFile(true, true);
    if (!path) return;
    try { DxfFile::write(document_, *path); }
    catch (const std::exception& error) { showError(L"DXF dışa aktarma başarısız", error); }
}

bool Application::importTeklaBridge(const std::filesystem::path& packageDir) {
#ifndef MM_HAS_OCC
    publishStatus(L"Tekla Bridge: bu derleme OCC'siz; import yapilamadi.");
    return false;
#else
    // Oku + dogrula (yarim paket "basarili" kabul edilmez).
    mm::BridgePackage pkg;
    std::vector<std::string> errors;
    if (!mm::readBridgePackage(packageDir.string(), pkg, errors)) {
        std::string detail = "package read/validation failed";
        for (const auto& e : errors) {
            detail += "\n- ";
            detail += e;
        }
        const std::runtime_error importError(detail);
        showError(L"Tekla Component Bridge içe aktarma başarısız", importError);
        return false;
    }

    // ATOMIK import (pushSnapshot + hata rollback importBridgeComponent içinde).
    const mm::BridgeImportOutcome out = mm::importBridgeComponent(document_, pkg);
    if (!out.ok) {
        const std::runtime_error importError(out.error);
        showError(L"Tekla Component Bridge içe aktarma başarısız", importError);
        return false;
    }

    // Import edilen plakayi sec (glyph/secim/properties) + cercevele (zoom extents).
    if (const auto idx = document_.indexOfEntity(out.plateId)) selectModel(*idx);
    zoomExtents2D();
    updateControls();
    invalidateCanvas();

    std::wstring status = L"Tekla Bridge: " +
        std::wstring(pkg.component.name.begin(), pkg.component.name.end());
    if (out.duplicate) {
        status += L" zaten içe aktarılmış (yinelenen import atlandı)";
    } else {
        status += L" içe aktarıldı (" + std::to_wstring(out.partsImported) + L" parça, " +
                  std::to_wstring(out.boltGroupsImported) + L" bulon grubu, " +
                  std::to_wstring(out.holesCut) + L" delik)";
    }
    if (!out.warnings.empty()) {
        status += L" — " + std::to_wstring(out.warnings.size()) + L" uyarı";
        std::wstring first(out.warnings.front().begin(), out.warnings.front().end());
        publishStatus(status);
        publishStatus(first);
    } else {
        publishStatus(status);
    }
    return true;
#endif
}

bool Application::convertTeklaBridgeToNative(const std::filesystem::path& packageDir,
                                             const std::filesystem::path& nc1Path) {
#ifndef MM_HAS_OCC
    publishStatus(L"Tekla Bridge native dönüşüm: bu derleme OCC'siz; yapılamadı.");
    return false;
#else
    // Oku + dogrula.
    mm::BridgePackage pkg;
    std::vector<std::string> errors;
    if (!mm::readBridgePackage(packageDir.string(), pkg, errors)) {
        std::string detail = "package read/validation failed";
        for (const auto& e : errors) {
            detail += "\n- ";
            detail += e;
        }
        const std::runtime_error importError(detail);
        showError(L"Tekla Component Bridge native dönüşüm başarısız", importError);
        return false;
    }

    // Kullanici secimi -> uye baglama girdisi. Ilk secili model = primary (kolon),
    // kalan secili modeller = secondary (kiris). Secim yoksa yalnizca Document'taki
    // Tekla GUID map'i kullanilir (resolveBridgeMemberBinding icinde dogrulanir).
    mm::BridgeMemberSelection selection;
    const auto& sel = selectedModels_;
    if (!sel.empty()) {
        selection.primaryId = document_.modelId(sel.front());
        for (std::size_t i = 1; i < sel.size(); ++i)
            selection.secondaryIds.push_back(document_.modelId(sel[i]));
    }

    // Native 146 creation is enabled ONLY with independently supplied and
    // geometrically matched DSTV/NC1 evidence. Existing Tekla package remains
    // unchanged. Reuses the editable production generator and undo/redo.
    ensureProfileCatalog();
    const mm::BridgeNativeConvertOutcome out =
        mm::convertBridge146FromNc1(document_, pkg, nc1Path, profileCatalog_, selection);

    if (out.needsMemberSelection) {
        // Uye eksik: kullaniciya HANGI uyenin secilmesi gerektigini bildir.
        // Otomatik secim YAPILMAZ; orijinal import geometrisi korunur.
        std::wstring msg = L"Tekla Bridge native dönüşüm: üye eşlemesi gerekli.\n\n"
                           L"Baglantinin kurulacagi iki farkli uyeyi (kolon ve kiris) birlikte secin.\n"
                           L"Kaynak Tekla profil adlari aranmaz; roller gercek eksenlerden belirlenir.\n\n"
                           L"Eksik üyeler:\n";
        for (const auto& m : out.missing) {
            msg.append(L"  • ");
            msg.append(m.begin(), m.end());
            msg.append(L"\n");
        }
        publishStatus(L"Tekla Bridge native dönüşüm: üye eşlemesi gerekli (kolon + kiriş seçin).");
        std::wstring title = L"Model Maker";
        MessageBoxW(window_, msg.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (!out.ok) {
        const std::runtime_error convError(out.error);
        showError(L"Tekla Component Bridge native dönüşüm başarısız", convError);
        return false;
    }

    // Native component olustu; owned levhayi sec + cercevele + guncelle.
    if (const auto ci = document_.indexOfComponentInstance(out.componentId)) {
        const auto& rec = document_.componentInstances()[*ci];
        if (!rec.ownedPlateIds.empty())
            if (const auto idx = document_.indexOfEntity(rec.ownedPlateIds[0]))
                selectModel(*idx);
    }
    zoomExtents2D();
    updateControls();
    invalidateCanvas();

    std::wstring status = L"Tekla Bridge: native component oluşturuldu — ";
    status.append(pkg.component.name.begin(), pkg.component.name.end());
    status += L" (tekla_shear_plate_146, parametrik)";
    publishStatus(status);
    return true;
#endif
}

// --- KULLANICI COMPONENT KATALOGU ---------------------------------------------

namespace {
std::filesystem::path userCatalogPath() {
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return L"user_catalog.json";
    return std::filesystem::path(buffer).parent_path() / L"user_catalog.json";
}
} // namespace

// --- UI-6a SNAP AYARLARI KALICILIGI --------------------------------------
// options.ini exe yaninda saklanir (user_catalog.json ile ayni duzen). Dort
// deger (markerScale, markerPenWidth, holdTimeMs, apertureScale) key=value
// olarak yazilir; parseSnapSettings/clamp tasinabilir cekirdekten gelir.
static std::filesystem::path optionsFilePath() {
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return L"options.ini";
    return std::filesystem::path(buffer).parent_path() / L"options.ini";
}

void Application::loadOptions() {
    optionsPath_ = optionsFilePath();
    std::ifstream in(optionsPath_, std::ios::binary);
    if (!in) return;  // dosya yok -> varsayilanlar korunur
    std::ostringstream ss;
    ss << in.rdbuf();
    if (const auto parsed = mm::parseSnapSettings(ss.str())) snapSettings_ = *parsed;
}

void Application::saveOptions() {
    const std::filesystem::path path = optionsPath_.empty() ? optionsFilePath() : optionsPath_;
    const std::string text = mm::serializeSnapSettings(snapSettings_);
    std::ofstream out(path, std::ios::binary);
    if (out) out << text;
}

double Application::dpiScale() const noexcept {
    // GetDeviceCaps(LOGPIXELSX) evrenseldir (MinGW-w64 DPI sembol tuzagindan
    // kacinir); 96 DPI tabanina gore carpan doner. Tuvalsiz: 1.0.
    if (canvas_ && IsWindow(canvas_)) {
        HDC hdc = GetDC(canvas_);
        if (hdc) {
            const int dpi = GetDeviceCaps(hdc, LOGPIXELSX);
            ReleaseDC(canvas_, hdc);
            if (dpi > 0) return static_cast<double>(dpi) / 96.0;
        }
    }
    return 1.0;
}

void Application::loadUserCatalog() {
    const std::filesystem::path path = userCatalogPath();
    std::string err;
    if (!userCatalog_.load(path, err)) {
        const std::runtime_error e(err.empty() ? "katalog yuklenemedi" : err);
        showError(L"Kullanıcı kataloğu yüklenemedi", e);
        return;
    }
    const auto warnings = userCatalog_.registerInto(mm::ComponentRegistry::instance(),
                                                    mm::ComponentDialogRegistry::instance());
    if (!warnings.empty()) {
        std::wstring msg = L"Kullanıcı kataloğu: bazı şablonlar yüklenemedi (family kayıtlı değil):\n";
        for (const auto& w : warnings) {
            msg += L"  • ";
            msg += w;
            msg += L"\n";
        }
        publishStatus(msg);
    }
}

// MM-5: komponent paketlerini (klasor taramasi) registry/dialog'e kaydeder.
// Fail-closed: bozuk paket atlanir + durum cubuguna yazilir; belge degismez.
void Application::loadComponentPackagesFrom(const std::filesystem::path& root) {
    if (root.empty()) return;
    const mm::ComponentPackageScan report = mm::loadComponentPackages(
        mm::ComponentRegistry::instance(), mm::ComponentDialogRegistry::instance(), {root});
    if (report.registered.empty() && report.errors.empty()) return;
    std::wstring msg;
    if (!report.registered.empty()) {
        msg = L"Komponent paketi yüklendi: ";
        for (std::size_t i = 0; i < report.registered.size(); ++i) {
            if (i) msg += L", ";
            msg += report.registered[i];
        }
    }
    for (const auto& e : report.errors) {
        if (!msg.empty()) msg += L" | ";
        msg += L"REDDEDİLDİ ";
        msg += e;
    }
    appendStartupLog(L"[paket] " + msg);
    if (window_ != nullptr) {
        publishStatus(msg);
    } else {
        // ctor: durum cubugu henuz yok — mesaji sakla, pencere acilinca goster.
        pendingStartupMessage_ = pendingStartupMessage_.empty()
                                     ? msg
                                     : pendingStartupMessage_ + L" | " + msg;
    }
    for (const auto& w : report.warnings) appendStartupLog(L"[paket-uyari] " + w);
}

// P-1/1 — "Komponent paketi içe aktar…": dogrula -> ATOMIK kur -> registry'ye
// hemen kaydet. Gecersiz pakette HICBIR SEY degismez (fail-closed); Turkce neden
// durum cubuguna ve startup log'a yazilir. Projeye gomme (embed) ikinci kopyadir:
// kullanici klasoru her zaman kurulur, proje kopyasi ayrica kurulur.
bool Application::importComponentPackage(const std::filesystem::path& sourceDir,
                                        bool embedIntoProject,
                                        const std::filesystem::path& userRootOverride) {
    using mm::ComponentDialogRegistry;
    using mm::ComponentPackageInstallOptions;
    using mm::ComponentPackageInstallResult;
    using mm::ComponentRegistry;
    ComponentRegistry& registry = ComponentRegistry::instance();
    ComponentDialogRegistry& dialogs = ComponentDialogRegistry::instance();

    const std::filesystem::path userRoot =
        userRootOverride.empty() ? mm::defaultUserComponentPackagesDir() : userRootOverride;
    const ComponentPackageInstallResult installed = mm::installComponentPackage(
        sourceDir, userRoot, registry, dialogs);
    appendStartupLog(L"[paket-import] " + installed.typeId + L": " + installed.message);
    if (!installed.ok) {
        lastComponentPackageMessage_ = installed.message;
        componentCommandWarn(*this, L"paket kurulmadı: " + installed.message);
        return false;
    }

    std::wstring status = installed.message;
    if (embedIntoProject) {
        if (!currentFilePath_.has_value() || currentFilePath_->empty()) {
            status += L" | proje kaydedilmemiş: gömme atlandı";
        } else {
            ComponentPackageInstallOptions opt;
            opt.allowIdenticalReinstall = true;  // ayni surum proje kopyasina da kurulur
            const ComponentPackageInstallResult inProject = mm::installComponentPackage(
                sourceDir, mm::projectComponentPackagesDir(*currentFilePath_), registry, dialogs,
                opt);
            if (inProject.ok)
                status += L" | projeye gömüldü";
            else
                status += L" | proje kopyası kurulamadı: " + inProject.message;
        }
    }
    lastComponentPackageMessage_ = status;
    publishStatus(status);
    return true;
}

// P-1/2 — PAKETLERI YENIDEN YUKLE
//
// Studio bagli paketi atomik yaziyor (gecici klasor -> yerine koy); bu yuzden
// yarim yazilmis klasor okunmaz (yukleyici checksums ile fail-closed zaten
// reddeder). Sira GELISTIRME -> kullanici -> proje: Studio'nun canli paketi ayni
// typeId ile kurulu paketi GOLGELER (gelistirme turu kazanir).
int Application::reloadComponentPackages() {
    using mm::ComponentDialogRegistry;
    using mm::ComponentRegistry;
    ComponentRegistry& registry = ComponentRegistry::instance();
    ComponentDialogRegistry& dialogs = ComponentDialogRegistry::instance();

    // (1) PAKET kaynakli tipleri kaldir. Yerlesik tipler KORUNUR.
    std::vector<std::wstring> oldTypes;
    for (const std::wstring& id : registry.typeIds())
        if (registry.isPackageType(id)) oldTypes.push_back(id);
    for (const std::wstring& id : oldTypes) {
        registry.unregisterType(id);
        dialogs.unregisterDialog(id);
    }

    // (2) Kokleri bastan tara.
    std::vector<std::filesystem::path> roots;
    for (const auto& d : componentDevPackageDirs_) roots.push_back(d);
    roots.push_back(componentUserPackageRootOverride_.empty()
                        ? mm::defaultUserComponentPackagesDir()
                        : componentUserPackageRootOverride_);
    if (currentFilePath_.has_value() && !currentFilePath_->empty())
        roots.push_back(mm::projectComponentPackagesDir(*currentFilePath_));
    const mm::ComponentPackageScan scan = mm::loadComponentPackages(registry, dialogs, roots);

    // (3) Etkilenen ornekler: yalniz yeniden yuklenen tiplerin uyeleri.
    //     P-1/3: parametre eslemesi ADA GOREDIR — ayni ad korunur (aralik disi
    //     kelepcelenir), yeni ad varsayilan alir, semadan kalkan ad ATILIR ve
    //     hepsi raporlanir. Esleme kaydin kendisine yazilir (kaydet/ac ayni
    //     degeri tasir), sonra geometri yeniden uretilir.
    std::vector<EntityId> parts;
    std::vector<std::size_t> affectedIdx;
    mm::ComponentParamRemap total;
    int affected = 0;
    for (std::size_t i = 0; i < document_.componentInstances().size(); ++i) {
        const ComponentInstanceRecord& rec = document_.componentInstances()[i];
        bool hit = false;
        for (const std::wstring& id : oldTypes) {
            if (rec.typeId != id) continue;
            hit = true;
            break;
        }
        if (!hit) continue;
        ++affected;
        affectedIdx.push_back(i);
        if (rec.mainPart != kInvalidEntityId) parts.push_back(rec.mainPart);
        for (EntityId sp : rec.secondaryParts) parts.push_back(sp);

        const ComponentType* type = registry.findType(rec.typeId);
        if (type == nullptr) continue;  // paket artik yok: kayit oldugu gibi kalir
        ComponentParamRemap rep;
        std::vector<CompParam> remapped =
            mm::remapParamsToSpecs(type->params, rec.params, &rep);
        total.kept += rep.kept;
        total.clamped += rep.clamped;
        total.added += rep.added;
        total.dropped += rep.dropped;
        for (const auto& n : rep.addedNames) total.addedNames.push_back(n);
        for (const auto& n : rep.droppedNames) total.droppedNames.push_back(n);
        if (!rep.anyChange() && rec.schemaVersion == type->schemaVersion) continue;
        ComponentInstanceRecord updated = rec;
        updated.params = std::move(remapped);
        updated.schemaVersion = type->schemaVersion;
        updated.packageChecksum = type->packageChecksum;   // P-1/6
        // 'dirty' BURADA set EDILMEZ: dirty "bagimlilik grafigi yeniden
        // hesaplama istiyor" demek; esleme sonrasi yeniden uretim asagida
        // ACIKCA kosar. Set edilirse basari sonrasi bayrak asili kalir ve
        // "yeniden uretilemedi" tespiti yanlis pozitif verir.
        document_.setComponentInstance(i, std::move(updated));
    }
    int failed = 0;
    if (!parts.empty()) {
        // atomicRecompute butun-kume bazinda calisir: hazirlama/commit
        // basarisizsa HICBIR ornek degismez (fail-closed, kayit eski hâlinde).
        // Bu yuzden basarisizlik sayisi = etkilenen ornek sayisi.
        const bool ok = recomputeComponentInstancesFor(parts);
        if (!ok) failed = affected;
        if (failed > 0) {
            std::wstring why = L"[paket-reload] " + std::to_wstring(failed) +
                               L" ornek yeniden uretilemedi (eski hâlleriyle birakildi)";
            if (!solidStatusMessage_.empty()) why += L" | neden: " + solidStatusMessage_;
            appendStartupLog(why);
        }
    }

    std::wstring msg = L"Paketler yeniden yüklendi: " + std::to_wstring(scan.registered.size()) +
                       L" tip";
    if (affected > 0) msg += L", " + std::to_wstring(affected) + L" örnek";
    if (total.anyChange())
        msg += L" (parametre: " + std::to_wstring(total.kept) + L" korundu, " +
               std::to_wstring(total.added) + L" yeni varsayılan, " +
               std::to_wstring(total.dropped) + L" atıldı" +
               (total.clamped > 0 ? L", " + std::to_wstring(total.clamped) + L" kelepçelendi"
                                  : std::wstring()) +
               L")";
    if (failed > 0) msg += L"; " + std::to_wstring(failed) + L" örnek ESKİ hâlinde kaldı";
    for (const auto& e : scan.errors) msg += L" | REDDEDİLDİ " + e;
    for (const auto& w : scan.warnings) appendStartupLog(L"[paket-reload-uyari] " + w);
    lastComponentPackageMessage_ = msg;
    appendStartupLog(L"[paket-reload] " + msg);
    publishStatus(msg);
    return static_cast<int>(scan.registered.size());
}

void Application::setComponentDevPackageDirs(std::vector<std::filesystem::path> dirs) {
    componentDevPackageDirs_ = std::move(dirs);
}

bool Application::saveUserCatalog() {
    std::string err;
    if (!userCatalog_.save(userCatalogPath(), err)) {
        const std::runtime_error e(err.empty() ? "katalog yazılamadı" : err);
        showError(L"Kullanıcı kataloğu kaydedilemedi", e);
        return false;
    }
    return true;
}

bool Application::saveBridgeAsCatalogTemplate(const std::filesystem::path& packageDir,
                                              const std::wstring& templateName) {
    if (templateName.empty()) {
        publishStatus(L"Şablon kaydedilemedi: ad boş.");
        return false;
    }
    // 1. Paket oku + dogrula (OCC gerektirmez).
    mm::BridgePackage pkg;
    std::vector<std::string> errors;
    if (!mm::readBridgePackage(packageDir.string(), pkg, errors)) {
        std::string detail = "package read/validation failed";
        for (const auto& e : errors) {
            detail += "\n- ";
            detail += e;
        }
        const std::runtime_error importError(detail);
        showError(L"Tekla Bridge şablonu okunamadı", importError);
        return false;
    }

    // 2. Bridge -> native esleme (parametreler + esdegerlik). Profil katalogu
    //    uye kesit boyutlari icin; bos olsa da parametre cikarimi calisir.
    ensureProfileCatalog();
    const mm::BridgeNativeMapping mapping = mm::mapBridgeToNative(pkg, profileCatalog_);

    // 3. Family kaynak tipini registry'den coz. Yalnizca desteklenen family
    //    (simdilik tekla_shear_plate_146) derive edilebilir.
    const mm::ComponentType* source =
        mm::ComponentRegistry::instance().findType(mapping.detected ? mapping.typeId : L"");
    if (!source) {
        publishStatus(L"Şablon kaydedilemedi: kaynak component desteklenen bir family değil.");
        return false;
    }

    // 4. Override defaults (belirsiz (Unresolved) parametreler family varsayilanini korur).
    const std::vector<CompParam> overrides = mm::mappedParamsToCompParams(mapping, true);

    // 5. DURUSTLUK: unsupported geometri var mi? Varsa SESSIZCE calisir parametrik
    //    component olarak kaydetme. Kullaniciya sor; yalnizca acikca etiketlenmis
    //    REFERANS sablonu olarak kaydetmeye izin ver.
    const bool hasUnsupported =
        mapping.equivalence.state == mm::BridgeEquivalenceState::NotEquivalent ||
        !mapping.unsupportedFeatures.empty();
    bool isReferenceOnly = false;
    std::wstring referenceNote;
    if (hasUnsupported) {
        std::wstring why = L"";
        for (const auto& f : mapping.unsupportedFeatures) {
            why += L"  • ";
            why += std::wstring(f.begin(), f.end());
            why += L"\n";
        }
        for (const auto& iss : mapping.equivalence.issues) {
            why += L"  • ";
            why += std::wstring(iss.begin(), iss.end());
            why += L"\n";
        }
        std::wstring msg = L"Bu bağlantı native generator'ın TAM yeniden üretemediği geometri içeriyor:\n\n";
        msg += why;
        msg += L"\nÇalışır parametrik component olarak kaydedilemez. Yalnızca açıkça etiketlenmiş "
               L"REFERANS şablonu olarak kaydedilebilir (parametreleri değiştirilemez, geometri birebir "
               L"üretilmez).\n\nReferans şablonu olarak kaydetmek istiyor musunuz?";
        const int r = MessageBoxW(window_, msg.c_str(), L"Model Maker — Unsupported Geometri",
                                  MB_YESNO | MB_ICONWARNING);
        if (r != IDYES) {
            publishStatus(L"Şablon kaydedilmedi (unsupported geometri — kullanıcı iptal etti).");
            return false;
        }
        isReferenceOnly = true;
        referenceNote = L"unsupported geometri: " + std::wstring(why.begin(), why.end());
    }

    // 6. Sablon turet + benzersizlestir + katalog'a ekle + diske yaz + registry'ye kaydet.
    mm::UserCatalogEntry entry = mm::deriveComponentTemplate(*source, templateName, overrides,
                                                             isReferenceOnly, referenceNote);
    userCatalog_.ensureUnique(entry);
    userCatalog_.addOrUpdate(entry);
    if (!saveUserCatalog()) return false;
    const auto warnings = userCatalog_.registerInto(mm::ComponentRegistry::instance(),
                                                    mm::ComponentDialogRegistry::instance());
    if (!warnings.empty()) {
        std::wstring msg = L"Şablon kaydedildi ancak bazı kayıtlar yapılamadı:\n";
        for (const auto& w : warnings) {
            msg += L"  • ";
            msg += w;
            msg += L"\n";
        }
        publishStatus(msg);
    }

    std::wstring status = L"Şablon kataloğa kaydedildi: " + entry.displayName;
    status += isReferenceOnly ? L" (REFERANS şablonu — parametrik değil)"
                              : L" (parametrik)";
    status += L". Yeniden başlatınca Component Kataloğu menüsünde görünür.";
    publishStatus(status);
    return true;
}

void Application::showError(const wchar_t* action, const std::exception& error) const {
    std::wstring message(action); message += L".\n\n";
    const std::string detail = error.what(); message.append(detail.begin(), detail.end());
    MessageBoxW(window_, message.c_str(), L"Model Maker", MB_OK | MB_ICONERROR);
}
} // namespace mm