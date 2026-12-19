#include "model_maker/qt_main_window.hpp"
#include "model_maker/command_catalog.hpp"
#include "model_maker/ribbon_widget.hpp"
#include "model_maker/properties_panel.hpp"
#include "model_maker/drafting.hpp"
#include "model_maker/two_point_view.hpp"
#include "model_maker/component_dialog_widget.hpp"
#include "model_maker/component_live_preview_widget.hpp"
#include "model_maker/component_catalog.hpp"
#include "model_maker/linear_delta.hpp"
#include "model_maker/report.hpp"

#include <QApplication>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QCloseEvent>
#include <QMenu>
#include <QToolButton>
#include <QLabel>
#include <QStatusBar>
#include <QStandardItemModel>
#include <cctype>
#include <map>
#include <memory>
#include <QPointer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTabWidget>
#include <QGroupBox>
#include <QFrame>
#include <QPushButton>
#include <QComboBox>
#include <QCompleter>
#include <QVariant>
#include <QColorDialog>
#include <QCheckBox>
#include <QStringList>
#include <optional>
#include <QShortcut>
#include <QKeySequence>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QFormLayout>
#include <QMenu>
#include <QListWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QFont>
#include <QPlainTextEdit>
#include <QClipboard>
#include <functional>
#include <variant>
#include <QTableWidget>
#include <QHeaderView>
#include <QInputDialog>
#include <QTimer>
#include <QFileSystemWatcher>
#include <QSettings>
#include <QSignalBlocker>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QFormLayout>
#include <QMessageBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QLabel>
#include <QWindow>
#include <QResizeEvent>
#include <QShowEvent>
#include <QEvent>
#include <QPainter>
#include <QPolygon>
#include <QPixmap>
#include <QIcon>
#include <QPen>
#include <QBrush>
#include <cmath>
#include <QCoreApplication>
#include <filesystem>
#include "model_maker/component_presets.hpp"
#include "model_maker/drawing_sheet_widget.hpp"
#include "model_maker/progress_overlay.hpp"

namespace {
// Component ayar setleri (Tekla Save / Save as / Load): exe'nin yanindaki
// component_presets.json. Ilk kullanimda yuklenir; bozuk dosya SESSIZCE ezilmez —
// once .bozuk yedegi alinir, sonra bos depo ile devam edilir.
std::filesystem::path componentPresetPath() {
    return std::filesystem::path(QCoreApplication::applicationDirPath().toStdWString()) /
           L"component_presets.json";
}
mm::ComponentPresetStore& componentPresetStore() {
    static mm::ComponentPresetStore store;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::string err;
        if (!store.load(componentPresetPath(), err)) {
            std::error_code ec;
            std::filesystem::path backup = componentPresetPath();
            backup += L".bozuk";
            std::filesystem::copy_file(componentPresetPath(), backup,
                                       std::filesystem::copy_options::overwrite_existing, ec);
        }
    }
    return store;
}
bool persistComponentPresets(std::string& err) {
    return componentPresetStore().save(componentPresetPath(), err);
}
// Menuden yeni yerlestirilen bilesen: kayitli "standard" set varsa onunla baslar,
// yoksa bos (motor/sema varsayilanlari).
std::vector<mm::CompParam> standardComponentParams(const std::wstring& typeId) {
    const mm::ComponentPreset* p = componentPresetStore().find(typeId, mm::kStandardPresetName);
    return p ? p->params : std::vector<mm::CompParam>{};
}
} // namespace

namespace {
// AutoCAD tarzi renkli ribbon ikonlari: QPainter ile runtime'da cizilir
// (harici asset yok). 24x24, antialiased, koyu tema uzerinde okunur renkler.
enum class ToolGlyph {
    Line, Polyline, Rect, Circle, Face3D,
    Undo, Redo, Pan, Move, Copy, Offset, Mirror, Delete,
    LinearArray, PolarArray, Trim, Extend, Fillet,
    Toggle3D, Extents, Plane, Reset, New, Open, Save, Import, Export, Bolt, Plate
};

static QIcon makeToolIcon(ToolGlyph glyph) {
    QPixmap pm(24, 24);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen;
    pen.setWidth(2);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    const QColor blue(74, 144, 217), yellow(245, 194, 75), green(87, 193, 90),
        red(226, 92, 92), cyan(85, 201, 216), orange(232, 163, 61),
        gray(154, 160, 166), purple(180, 140, 232), lightblue(127, 179, 232),
        white(232, 232, 232);
    switch (glyph) {
    case ToolGlyph::Line:
        pen.setColor(blue); p.setPen(pen); p.drawLine(4, 20, 20, 4); break;
    case ToolGlyph::Polyline:
        pen.setColor(yellow); p.setPen(pen);
        p.drawPolyline(QPolygonF() << QPointF(4, 20) << QPointF(8, 11)
                                   << QPointF(13, 15) << QPointF(20, 4)); break;
    case ToolGlyph::Rect:
        pen.setColor(green); p.setPen(pen); p.drawRect(4, 6, 16, 12); break;
    case ToolGlyph::Circle:
        pen.setColor(red); p.setPen(pen); p.drawEllipse(4, 4, 16, 16); break;
    case ToolGlyph::Face3D:
        pen.setColor(cyan); p.setPen(pen);
        p.drawPolygon(QPolygonF() << QPointF(12, 3) << QPointF(21, 19) << QPointF(3, 19)); break;
    case ToolGlyph::Undo:
        pen.setColor(orange); p.setPen(pen);
        p.drawArc(QRectF(5, 5, 10, 13), 30 * 16, 190 * 16);
        p.drawPolyline(QPolygonF() << QPointF(17, 6) << QPointF(14, 4) << QPointF(15, 8)); break;
    case ToolGlyph::Redo: {
        QIcon base = makeToolIcon(ToolGlyph::Undo);
        QPixmap mirrored(24, 24); mirrored.fill(Qt::transparent);
        QPainter m(&mirrored);
        m.setRenderHint(QPainter::Antialiasing);
        m.translate(24, 0); m.scale(-1, 1);
        base.paint(&m, QRect(0, 0, 24, 24));
        m.end();
        return QIcon(mirrored);
    }
    case ToolGlyph::Pan:
        pen.setColor(gray); p.setPen(pen);
        p.drawLine(5, 5, 19, 19); p.drawLine(19, 5, 5, 19); break;
    case ToolGlyph::Move:
        pen.setColor(purple); p.setPen(pen);
        p.drawLine(12, 2, 12, 22); p.drawLine(2, 12, 22, 12);
        p.setBrush(purple);
        p.drawPolygon(QPolygonF() << QPointF(12, 2) << QPointF(9, 7) << QPointF(15, 7));
        p.drawPolygon(QPolygonF() << QPointF(12, 22) << QPointF(9, 17) << QPointF(15, 17));
        p.drawPolygon(QPolygonF() << QPointF(2, 12) << QPointF(7, 9) << QPointF(7, 15));
        p.drawPolygon(QPolygonF() << QPointF(22, 12) << QPointF(17, 9) << QPointF(17, 15));
        p.setBrush(Qt::NoBrush); break;
    case ToolGlyph::Copy:
        pen.setColor(lightblue); p.setPen(pen); p.drawRect(9, 9, 11, 11);
        pen.setColor(blue); p.setPen(pen); p.drawRect(4, 4, 11, 11); break;
    case ToolGlyph::Offset:
        pen.setColor(green); p.setPen(pen);
        p.drawLine(3, 9, 21, 9); p.drawLine(3, 15, 21, 15);
        p.drawPolyline(QPolygonF() << QPointF(12, 17) << QPointF(12, 7) << QPointF(14, 9)); break;
    case ToolGlyph::Mirror:
        pen.setColor(cyan); p.setPen(pen);
        p.drawPolygon(QPolygonF() << QPointF(4, 8) << QPointF(9, 6) << QPointF(9, 10));
        p.drawPolygon(QPolygonF() << QPointF(20, 8) << QPointF(15, 6) << QPointF(15, 10));
        pen.setStyle(Qt::DashLine); p.drawLine(12, 3, 12, 21); break;
    case ToolGlyph::Delete:
        pen.setColor(red); pen.setWidth(3); p.setPen(pen);
        p.drawLine(5, 5, 19, 19); p.drawLine(19, 5, 5, 19); break;
    case ToolGlyph::LinearArray:
        pen.setColor(white); p.setPen(pen); p.setBrush(white);
        for (const QPointF& pt : {QPointF(5, 6), QPointF(12, 6), QPointF(19, 6),
                                  QPointF(5, 14), QPointF(12, 14), QPointF(19, 14)})
            p.drawEllipse(pt, 2.0, 2.0);
        p.setBrush(Qt::NoBrush); break;
    case ToolGlyph::PolarArray:
        pen.setColor(white); p.setPen(pen); p.setBrush(white);
        for (int i = 0; i < 6; ++i) {
            const double ang = 3.14159265358979323846 / 3.0 * i;
            p.drawEllipse(QPointF(12 + 7 * std::cos(ang), 12 + 7 * std::sin(ang)), 1.8, 1.8);
        }
        p.setBrush(Qt::NoBrush); break;
    case ToolGlyph::Trim:
        pen.setColor(yellow); p.setPen(pen);
        p.drawLine(4, 16, 20, 8);
        p.drawLine(9, 9, 9, 15); p.drawLine(15, 15, 15, 9); break;
    case ToolGlyph::Extend:
        pen.setColor(yellow); p.setPen(pen);
        p.drawLine(6, 18, 16, 8);
        p.drawPolyline(QPolygonF() << QPointF(16, 8) << QPointF(20, 4)
                                   << QPointF(21, 6) << QPointF(18, 9)); break;
    case ToolGlyph::Fillet:
        pen.setColor(orange); p.setPen(pen);
        p.drawLine(4, 19, 4, 9); p.drawLine(4, 9, 19, 9);
        p.drawArc(QRectF(4, 5, 8, 8), 180 * 16, 90 * 16); break;
    case ToolGlyph::Toggle3D:
        pen.setColor(cyan); p.setPen(pen);
        p.drawRect(8, 8, 10, 10);
        p.drawPolygon(QPolygonF() << QPointF(8, 8) << QPointF(13, 3) << QPointF(23, 3) << QPointF(18, 8));
        p.drawPolygon(QPolygonF() << QPointF(18, 8) << QPointF(23, 3) << QPointF(23, 13) << QPointF(18, 18)); break;
    case ToolGlyph::Extents:
        pen.setColor(white); p.setPen(pen);
        p.drawEllipse(5, 5, 12, 12);
        p.drawLine(15, 15, 20, 20); break;
    case ToolGlyph::Plane:
        pen.setColor(cyan); p.setPen(pen);
        p.drawPolygon(QPolygonF() << QPointF(12, 3) << QPointF(21, 12) << QPointF(12, 21) << QPointF(3, 12));
        p.drawLine(12, 3, 12, 21); p.drawLine(3, 12, 21, 12); break;
    case ToolGlyph::Bolt: {
        pen.setColor(yellow); p.setPen(pen);
        QPolygonF hex;
        for (int i = 0; i < 6; ++i) {
            const double a = 3.14159265358979323846 / 3.0 * i;
            hex << QPointF(12 + 6 * std::cos(a), 7 + 5 * std::sin(a));
        }
        p.drawPolygon(hex);
        p.drawLine(12, 12, 12, 21);
        p.drawLine(9, 18, 15, 18);
        break;
    }
    case ToolGlyph::Plate: {
        // Alin levhasi: dik levha + yatay kiris + bulon noktalari.
        pen.setColor(green); p.setPen(pen);
        p.drawRect(4, 5, 6, 14);         // levha (kolon flansi tarafi)
        pen.setColor(cyan); p.setPen(pen);
        p.drawLine(10, 12, 21, 12);      // kiris
        pen.setColor(yellow); p.setPen(pen);
        p.drawEllipse(QPointF(12, 9), 1, 1); p.drawEllipse(QPointF(12, 15), 1, 1); break;
    }
    case ToolGlyph::Reset:
        pen.setColor(orange); p.setPen(pen);
        p.drawArc(QRectF(5, 5, 14, 14), 40 * 16, 280 * 16);
        p.drawPolygon(QPolygonF() << QPointF(19, 4) << QPointF(15, 2) << QPointF(17, 7)); break;
    case ToolGlyph::New:
        pen.setColor(white); p.setPen(pen);
        p.drawRect(6, 4, 12, 16); p.drawLine(6, 9, 18, 9);
        pen.setColor(green); p.drawLine(10, 12, 14, 12); p.drawLine(12, 10, 12, 14); break;
    case ToolGlyph::Open:
        pen.setColor(orange); p.setPen(pen);
        p.drawPolygon(QPolygonF() << QPointF(3, 8) << QPointF(9, 8) << QPointF(11, 10)
                                  << QPointF(21, 10) << QPointF(21, 19) << QPointF(3, 19)); break;
    case ToolGlyph::Save:
        pen.setColor(blue); p.setPen(pen);
        p.drawRect(6, 3, 12, 18); p.drawRect(8, 3, 8, 5); p.drawLine(8, 15, 16, 15); break;
    case ToolGlyph::Import:
        pen.setColor(green); p.setPen(pen);
        p.drawPolyline(QPolygonF() << QPointF(3, 17) << QPointF(14, 17) << QPointF(14, 7)
                                   << QPointF(21, 7));
        p.drawPolyline(QPolygonF() << QPointF(17, 4) << QPointF(21, 7) << QPointF(17, 10)); break;
    case ToolGlyph::Export:
        pen.setColor(blue); p.setPen(pen);
        p.drawPolyline(QPolygonF() << QPointF(3, 7) << QPointF(10, 7) << QPointF(10, 17)
                                   << QPointF(21, 17));
        p.drawPolyline(QPolygonF() << QPointF(17, 14) << QPointF(21, 17) << QPointF(17, 20)); break;
    }
    p.end();
    return QIcon(pm);
}
} // namespace
#include <algorithm>
#include <fstream>
#include <string>

#include <windows.h>

#include "model_maker/build_info.hpp"

namespace mm {

namespace {

// ---- GORUNUM AYARLARI (bos alana cift tik) ----
// Tekla "Display" penceresi benzeri: hangi nesne turleri ekranda gorunur.
// Ayar QSettings'te saklanir (program yeniden acilinca korunur).
constexpr auto kDisplaySettingsGroup = "display/visible";

DisplayFilter loadDisplayFilterSettings() {
    QSettings settings;
    DisplayFilter filter;
    settings.beginGroup(QLatin1String(kDisplaySettingsGroup));
    for (std::size_t i = 0; i < kDisplayCategoryCount; ++i)
        filter.visible[i] =
            settings.value(QLatin1String(kDisplayCategoryKeys[i]), true).toBool();
    settings.endGroup();
    return filter;
}

void saveDisplayFilterSettings(const DisplayFilter& filter) {
    QSettings settings;
    settings.beginGroup(QLatin1String(kDisplaySettingsGroup));
    for (std::size_t i = 0; i < kDisplayCategoryCount; ++i)
        settings.setValue(QLatin1String(kDisplayCategoryKeys[i]), filter.visible[i]);
    settings.endGroup();
}

void openDisplaySettingsDialog(QWidget* parent, Application& app) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Görünüm Ayarları"));
    dialog.setObjectName(QStringLiteral("displaySettingsDialog"));
    auto* layout = new QVBoxLayout(&dialog);

    auto* hint = new QLabel(QStringLiteral(
        "Ekranda görünecek nesne türlerini seçin. İşareti kaldırılan türler "
        "çizilmez ve seçilemez; model verisi değişmez."));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* box = new QGroupBox(QStringLiteral("Görünürlük"));
    auto* grid = new QVBoxLayout(box);
    grid->setSpacing(4);

    auto* allBox = new QCheckBox(QStringLiteral("Tümü"));
    allBox->setTristate(true);
    QFont bold = allBox->font();
    bold.setBold(true);
    allBox->setFont(bold);
    grid->addWidget(allBox);

    const auto addLine = [&]() {
        auto* line = new QFrame;
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Sunken);
        grid->addWidget(line);
    };
    addLine();

    // Gruplar (Tekla duzeni): parcalar | baglanti nesneleri | bilesenler |
    // referans/yardimci nesneler | analiz.
    const std::vector<std::vector<DisplayCategory>> groups{
        {DisplayCategory::Parts},
        {DisplayCategory::Bolts, DisplayCategory::Welds, DisplayCategory::Cuts},
        {DisplayCategory::ComponentSymbols},
        {DisplayCategory::Grids, DisplayCategory::ConstructionPlanes,
         DisplayCategory::ConstructionLines, DisplayCategory::Points, DisplayCategory::Lines},
        {DisplayCategory::Loads, DisplayCategory::Supports},
    };
    std::array<QCheckBox*, kDisplayCategoryCount> boxes{};
    for (std::size_t g = 0; g < groups.size(); ++g) {
        if (g > 0) addLine();
        for (const DisplayCategory c : groups[g]) {
            const auto i = static_cast<std::size_t>(c);
            auto* cb = new QCheckBox(QString::fromUtf8(kDisplayCategoryLabels[i]));
            cb->setObjectName(QStringLiteral("display_") +
                              QLatin1String(kDisplayCategoryKeys[i]));
            grid->addWidget(cb);
            boxes[i] = cb;
        }
    }
    layout->addWidget(box);

    bool syncing = false;
    const auto syncAll = [&]() {
        std::size_t on = 0;
        for (auto* cb : boxes) on += cb->isChecked() ? 1 : 0;
        syncing = true;
        allBox->setCheckState(on == boxes.size() ? Qt::Checked
                              : on == 0          ? Qt::Unchecked
                                                 : Qt::PartiallyChecked);
        syncing = false;
    };
    const auto load = [&](const DisplayFilter& f) {
        for (std::size_t i = 0; i < kDisplayCategoryCount; ++i)
            boxes[i]->setChecked(f.visible[i]);
        syncAll();
    };
    const auto current = [&]() {
        DisplayFilter f;
        for (std::size_t i = 0; i < kDisplayCategoryCount; ++i)
            f.visible[i] = boxes[i]->isChecked();
        return f;
    };
    for (auto* cb : boxes)
        QObject::connect(cb, &QCheckBox::toggled, &dialog, [&]() {
            if (!syncing) syncAll();
        });
    QObject::connect(allBox, &QCheckBox::clicked, &dialog, [&]() {
        if (syncing) return;
        // Kismi -> tik: hepsini ac; acik -> tik: hepsini kapat.
        const bool turnOn = allBox->checkState() != Qt::Unchecked;
        syncing = true;
        for (auto* cb : boxes) cb->setChecked(turnOn);
        syncing = false;
        syncAll();
    });
    load(app.displayFilter());

    auto* buttons = new QDialogButtonBox;
    auto* okButton = buttons->addButton(QStringLiteral("Tamam"), QDialogButtonBox::AcceptRole);
    auto* applyButton = buttons->addButton(QStringLiteral("Uygula"), QDialogButtonBox::ApplyRole);
    auto* getButton = buttons->addButton(QStringLiteral("Getir"), QDialogButtonBox::ResetRole);
    getButton->setToolTip(QStringLiteral("Ekrandaki geçerli ayarları pencereye geri yükle"));
    auto* defaultsButton =
        buttons->addButton(QStringLiteral("Tümünü Göster"), QDialogButtonBox::ResetRole);
    buttons->addButton(QStringLiteral("İptal"), QDialogButtonBox::RejectRole);
    okButton->setDefault(true);
    layout->addWidget(buttons);

    const auto apply = [&]() {
        const DisplayFilter f = current();
        app.setDisplayFilter(f);
        saveDisplayFilterSettings(f);
    };
    QObject::connect(applyButton, &QPushButton::clicked, &dialog, apply);
    QObject::connect(getButton, &QPushButton::clicked, &dialog,
                     [&]() { load(app.displayFilter()); });
    QObject::connect(defaultsButton, &QPushButton::clicked, &dialog,
                     [&]() { load(DisplayFilter{}); });
    QObject::connect(okButton, &QPushButton::clicked, &dialog, [&]() {
        apply();
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}

// Props panelindeki profil combo'sunun "profilsiz" yer tutucusu.
// DOGRUSAL KOPYA/TASIMA DELTA PANELI (kullanici talebi): X / Y / Z alanlari +
// "Iki Nokta Sec" dugmesi. "Iki Nokta Sec" YALNIZ OLCU alir: panel kapanir,
// kullanici iki nokta tiklar, olculen delta panele yazilir ve panel yeniden
// acilir; islem ancak "Uygula" deyince yapilir (olcum tek basina kopyalamaz).
bool promptLinearDeltaDialog(QWidget* parent, LinearDeltaInput& input) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Doğrusal Kopyala / Taşı — Delta"));
    auto* layout = new QVBoxLayout(&dialog);

    auto* info = new QLabel(
        input.fromPickedPoints
            ? QStringLiteral("İki noktadan ölçülen delta aşağıda yazılı. Gerekirse düzeltip "
                             "\"Uygula\"ya basın; işlem bu kadar öteye yapılır.")
            : QStringLiteral("X / Y / Z offsetini girin (mm). \"Uygula\" işlemi bu kadar öteye "
                             "yapar.\n\"İki Nokta Seç\" yalnız ölçü alır: delta ekranda iki "
                             "tıklamayla ölçülüp buraya yazılır."),
        &dialog);
    info->setWordWrap(true);
    layout->addWidget(info);

    auto* form = new QFormLayout();
    auto* spinX = new QDoubleSpinBox(&dialog);
    auto* spinY = new QDoubleSpinBox(&dialog);
    auto* spinZ = new QDoubleSpinBox(&dialog);
    auto addRow = [&](const QString& name, QDoubleSpinBox* spin, double value) {
        spin->setRange(-1.0e6, 1.0e6);
        spin->setDecimals(2);
        spin->setSingleStep(10.0);
        spin->setSuffix(QStringLiteral(" mm"));
        spin->setMinimumWidth(170);
        spin->setValue(value);
        form->addRow(name, spin);
    };
    addRow(QStringLiteral("X"), spinX, input.delta.x);
    addRow(QStringLiteral("Y"), spinY, input.delta.y);
    addRow(QStringLiteral("Z"), spinZ, input.delta.z);
    // ADET: yalniz kopyada (tasimada anlamsiz -> satir gizlenir).
    auto* countSpin = new QSpinBox(&dialog);
    countSpin->setRange(1, mm::kLinearCopyMaxCount);
    countSpin->setValue(input.count < 1 ? 1 : input.count);
    countSpin->setSuffix(QStringLiteral(" adet"));
    countSpin->setMinimumWidth(170);
    countSpin->setToolTip(QStringLiteral("Kopya sayisi: ofsetler delta, 2*delta, ... N*delta"));
    form->addRow(QStringLiteral("Adet"), countSpin);
    countSpin->setVisible(input.allowCount);
    if (auto* label = form->labelForField(countSpin)) label->setVisible(input.allowCount);
    layout->addLayout(form);

    auto* buttons = new QHBoxLayout();
    auto* pickButton = new QPushButton(QStringLiteral("İki Nokta Seç"), &dialog);
    auto* cancelButton = new QPushButton(QStringLiteral("İptal"), &dialog);
    auto* okButton = new QPushButton(QStringLiteral("Uygula"), &dialog);
    okButton->setDefault(true);
    buttons->addWidget(pickButton);
    buttons->addStretch(1);
    buttons->addWidget(cancelButton);
    buttons->addWidget(okButton);
    layout->addLayout(buttons);

    bool pick = false;
    QObject::connect(okButton, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(cancelButton, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(pickButton, &QPushButton::clicked, &dialog, [&dialog, &pick]() {
        pick = true;
        dialog.accept();
    });

    spinX->setFocus();
    spinX->selectAll();
    if (dialog.exec() != QDialog::Accepted) return false;
    input.pickTwoPoints = pick;
    if (!pick) {
        input.delta = Vec3{spinX->value(), spinY->value(), spinZ->value()};
        if (input.allowCount) input.count = countSpin->value();
    }
    return true;
}

} // namespace

QtMainWindow::QtMainWindow(QWidget* parent)
    : QMainWindow(parent)
    , app_(GetModuleHandleW(nullptr))
{
    // Baslik damgasi: hangi derlemenin acik oldugu + OCC'nin derlenip
    // derlenmedigi tek bakista gorunur (mm::occStatus build_info.hpp'den).
    setWindowTitle(QString("Model Maker — Professional Wireframe CAD  [%1]  [%2]")
                       .arg(mm::buildStamp())
                       .arg(mm::occStatus()));
    resize(1400, 900);

    createMenus();
    createToolbar();
    createDockPanels();
    // P-1/2: Studio'nun bagli paket klasorleri izlenir (ayarlardan).
    setupComponentPackageWatcher();

    // UI-2: TUM kisayollar komut KAYDINDAN baglanir (tek kaynak). Tek tek
    // QShortcut tanimlanmaz; "Host" teslimli olanlar burada, "Canvas"
    // teslimliler tuvalde ayni kayittan cozulur.
    bindRegistryShortcuts();
    // Tus -> komut yonlendiricisi: tuval (Win32) tusu kayittan cozup buraya
    // devreder. Boylece uygulamanin TEK komut yolu kalir.
    app_.setCommandDispatcher([this](const std::string& id) { return runCommandById(id); });

    // Parametre istegi: Qt edit box (QInputDialog) — parametreli komutlar
    // (Offset/Fillet/Dizi/Divide) sayisal degeri buradan alir.
    app_.setParameterRequest([this](const std::wstring& prompt, const std::wstring& initial,
                                    std::wstring& out) {
        bool ok = false;
        const QString text = QInputDialog::getText(this, QStringLiteral("Parametre"),
            QString::fromStdWString(prompt), QLineEdit::Normal,
            QString::fromStdWString(initial), &ok);
        if (!ok) return false;
        out = text.toStdWString();
        return true;
    });
    // DOGRUSAL KOPYA/TASIMA: komut baslayinca X/Y/Z delta paneli acilir
    // (kullanici talebi). Panel "Iki Nokta Sec" derse Application once OLCU
    // moduna gecer; iki nokta olculunce panel degerlerle yeniden acilir ve
    // islem "Uygula" ile yapilir.
    app_.setLinearDeltaRequest([this](LinearDeltaInput& input) {
        return promptLinearDeltaDialog(this, input);
    });
    // Bolt tool penceresi (Phase B1): bolt display'ine cift tik -> diyalog.
    app_.setBoltEditRequest([this](const mm::BoltGroup& bolt) {
        QTimer::singleShot(0, this, [this, bolt]() { openBoltPropertiesDialog(bolt); });
    });
    // GORUNUM AYARLARI: bos alana cift tik -> hangi nesne turleri gorunur.
    // Kayitli ayar acilista uygulanir.
    app_.setDisplayFilter(loadDisplayFilterSettings());
    app_.setDisplaySettingsRequest([this]() {
        QTimer::singleShot(0, this, [this]() { openDisplaySettingsDialog(this, app_); });
    });
    // End Plate alt nesnesine (levha/bulon) cift tik -> parametre diyalogu.
    // OK -> setSelectedEndPlateConnection (undo'lu yeniden uretim).
    app_.setEndPlateEditRequest([this](const mm::EndPlateConnection& conn) {
        QTimer::singleShot(0, this, [this, conn]() {
            mm::EndPlateParams p = conn.params;
            if (!openEndPlateParamsDialog(p, p)) return;
#ifdef MM_HAS_OCC
            app_.setSelectedEndPlateConnection(conn.id, p);
#endif
        });
    });
    // Universal parametrik component (Fin Plate vb.) alt nesnesine cift tik ->
    // registry parametre semasindan uretilen diyalog; OK -> recompute.
    app_.setComponentEditRequest([this](const mm::ComponentInstanceRecord& rec) {
        QTimer::singleShot(0, this, [this, rec]() {
            openComponentParamsDialog(rec);
        });
    });
    // MM-7 item 2: generic uretim CHECK ihlaliyle reddedildi -> diyalog ac (checks
    // tablosu kirmizi, OK kapali; deger duzeltilince OK acilir).
    app_.setComponentRejectDialogRequest(
        [this](const std::wstring& typeId, const std::vector<std::size_t>& parts,
               const std::vector<mm::CompParam>& params) {
            QTimer::singleShot(0, this, [this, typeId, parts, params]() {
                openRejectedComponentDialog(typeId, parts, params);
            });
        });
    // Iki noktali gorunus: Application iki noktayi secince yeni MDI penceresi.
    // Kuyruklanir: secim fare olayi isleyicisinin icinden donmeden pencere
    // olusturulmasin (yeniden giris / odak sorunlari olmasin).
    app_.setTwoPointViewCallback([this](const ViewDefinition& view) {
        QTimer::singleShot(0, this, [this, view]() { openTwoPointView(view); });
    });
    // Qt kisayollari/menuleri (Ctrl+Z, ribbon komutlari...) tuval mesaji
    // disindan belgeyi degistirir; diger gorunusleri tazele (ucuz imza).
    auto* viewSyncTimer = new QTimer(this);
    viewSyncTimer->setInterval(120);
    QObject::connect(viewSyncTimer, &QTimer::timeout, this, [this]() { app_.syncPassiveViewports(); });
    viewSyncTimer->start();

    // MDI: merkez alan QMdiArea; ana model gorunusu kapatilamaz bir alt
    // pencere, iki noktali gorunusler yanina yeni alt pencereler olarak acilir.
    // SIRA KRITIK: canvasContainer_ alt pencereye winId()'den ONCE yerlesir —
    // native bir widget sonradan yeniden ebeveynlenirse Qt HWND'sini yeniden
    // olusturabilir ve icine SetParent ile gomulu Win32 canvas yok olur.
    mdiArea_ = new QMdiArea(this);
    mdiArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    mdiArea_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    mdiArea_->setBackground(QBrush(QColor(45, 45, 48)));
    setCentralWidget(mdiArea_);
    canvasContainer_ = new QWidget;
    modelSubWindow_ = mdiArea_->addSubWindow(canvasContainer_,
        Qt::SubWindow | Qt::WindowTitleHint | Qt::WindowMinMaxButtonsHint);
    modelSubWindow_->setWindowTitle(QStringLiteral("Model (3B)"));
    modelSubWindow_->setOption(QMdiSubWindow::RubberBandResize, true);
    modelSubWindow_->installEventFilter(this); // kapatma engeli
    modelSubWindow_->showMaximized();
    canvasContainer_->installEventFilter(this);

    // Create Application's window, then embed its canvas
    app_.createMainWindow(SW_HIDE);

    HWND canvas = app_.canvasHandle();
    HWND appWnd = app_.windowHandle();

    // Reparent canvas to our widget
    canvasContainer_->winId(); // force native handle
    HWND qtHwnd = reinterpret_cast<HWND>(canvasContainer_->winId());
    if (!SetParent(canvas, qtHwnd)) {
        // Farkli DPI-awareness'li HWND'lerde SetParent basarisiz olabilir.
        // PMv2 surec farkindaligi (main.cpp) canvas'i da PMv2 yaptigi icin
        // normalde buraya dusulmez; duserse teshis icin logla.
        FILE* diag = fopen("model-maker-resize.log", "a");
        if (diag) { fprintf(diag, "SetParent-FAILED err=%lu\n", GetLastError()); fclose(diag); }
    }
    // Qt kendi arka deposunu boyarken child canvas alanını ezecektir;
    // WS_CLIPCHILDREN konteynerin canvas bölgesine hiç dokunmamasını sağlar.
    SetWindowLongPtrW(qtHwnd, GWL_STYLE,
                      GetWindowLongPtrW(qtHwnd, GWL_STYLE) | WS_CLIPCHILDREN);
    ShowWindow(appWnd, SW_HIDE);

    RECT rc;
    GetClientRect(qtHwnd, &rc);
    SetWindowPos(canvas, nullptr, 0, 0, rc.right, rc.bottom,
                 SWP_NOZORDER | SWP_SHOWWINDOW);

    statusBar()->showMessage("Hazır");
    // Application'in updateStatus metni canli olarak Qt durum cubuguna akar
    // (GPU modu gostergesi dahil — GDI STATIC status cubugu Qt'de gorunmez).
    app_.setStatusCallback([this](const std::wstring& text) {
        statusBar()->showMessage(QString::fromStdWString(text));
    });

    // DOSYA ILERLEMESI: dosya ac/kaydet sirasinda ekranin ORTASINDA ilerleme penceresi.
    // Application yalniz bildirir (asama + adim); pencere burada sahiplenilir.
    // Kisa islemlerde pencere bir an gorunup kapanabilir — kabul edilen davranis.
    auto progress = std::make_shared<mm::ui::ProgressOverlay>(this);
    {
        Application::IoProgressSink sink;
        sink.begin = [progress](const std::string& title, int total) {
            progress->begin(QString::fromStdString(title), total);
        };
        sink.update = [progress](int done, int total, const std::string& detail) {
            progress->report(done, total, QString::fromStdString(detail));
        };
        sink.end = [progress]() { progress->finish(); };
        app_.setIoProgressSink(std::move(sink));
    }
}

QtMainWindow::~QtMainWindow() {
    // app_ (uye) alt pencerelerden ONCE yok edilir (QWidget cocuklari taban
    // sinif yikicisinda silinir). Gorunusleri belgeden simdi ayir.
    if (mdiArea_) {
        for (QMdiSubWindow* sub : mdiArea_->subWindowList())
            if (QWidget* holder = sub->widget())
                for (QWidget* child : holder->findChildren<QWidget*>())
                    if (auto* tpv = dynamic_cast<TwoPointViewWidget*>(child)) tpv->detach();
    }
}

void QtMainWindow::openTwoPointView(const ViewDefinition& definition) {
    if (!mdiArea_) return;
    ViewDefinition view = definition;
    const bool plan = isPlanView(view);
    // YUZEY GORUNUSU (H-5): yatay yuz (normal ±Z) plan sanilmasin — yuzey
    // gorunusunde isim "Görünüş N" ve baslik "yüzey görünüşü, derinlik …".
    // GORUNUM ADI: kayittan geri yuklenen (restore) gorunumlerde mevcut ad
    // KORUNUR; etkilesimli olusturulanlarda sayaç ile otomatik uretilir.
    if (view.name.empty()) {
        view.name = (plan && !view.fromFace ? L"Plan Görünüşü " : L"Görünüş ") +
                    std::to_wstring(++twoPointViewCounter_);
    } else {
        // Restore: sayaç çakışmasını önlemek için sondaki sayıyı geri al
        // (ornegin kaydedilmiş "Görünüş 3" açılırsa bir sonraki yeni görünüş
        // "Görünüş 4" olur, "Görünüş 1" ile çakışmaz).
        std::size_t start = view.name.size();
        while (start > 0 && view.name[start - 1] >= L'0' && view.name[start - 1] <= L'9')
            --start;
        if (start < view.name.size()) {
            try {
                const int n = std::stoi(view.name.substr(start));
                if (n > twoPointViewCounter_) twoPointViewCounter_ = n;
            } catch (...) { /* sayı ayrıştırılamadı: sayaç değişmez */ }
        }
    }
    lastViewDefinition_ = view; // GT-1 (H-5): son acilan gorunumun tanimi
    // SIRA KRITIK: widget alt pencereye winId()/tuval olusturulmadan ONCE
    // yerlesmeli (sonradan yeniden ebeveynlenen native widget HWND'sini
    // yeniden uretir ve icindeki Win32 tuvali kaybolur). Bu yuzden once
    // bos kap eklenir, tuval kap native iken icinde uretilir.
    auto* holder = new QWidget;
    QMdiSubWindow* sub = mdiArea_->addSubWindow(holder);
    sub->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(holder);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* widget = new TwoPointViewWidget(app_, view, holder);
    layout->addWidget(widget);
    if (!widget->isValid()) {
        sub->close();
        QMessageBox::warning(this, QStringLiteral("Görünüş"),
                             QStringLiteral("Görünüş penceresi oluşturulamadı."));
        return;
    }
    // Pencere sistem menusu: sigdir + derinlik (tuval sag tiki komutlara ait).
    if (QMenu* systemMenu = sub->systemMenu()) {
        systemMenu->addSeparator();
        systemMenu->addAction(QStringLiteral("Sığdır"), widget, [widget]() { widget->fitView(); });
        systemMenu->addAction(QStringLiteral("Görünüş derinliği..."), widget,
                              [widget]() { widget->editDepth(); });
    }
    // Baslik: plan gorunusunde UZUNLUK yok (P1-P2 hatti yok) — bunun yerine
    // gorunusun Z kotu yazilir; elevasyonda eski baslik korunur. YUZEY
    // gorunusleri (H-5) her zaman "yüzey görünüşü, derinlik …" basligini alir
    // — yatay yuzler isPlanView yuzunden plan sanilmasin.
    sub->setWindowTitle(
        QString::fromStdWString(view.name) +
        (view.fromFace
             ? QStringLiteral("  —  yüzey görünüşü, derinlik %1/%2 mm")
                   .arg(std::lround(view.depthFront))
                   .arg(std::lround(view.depthBack))
             : (plan
                    ? QStringLiteral("  —  plan, Z = %1 mm").arg(std::lround(view.origin.z))
                    : (view.length > 0.0
                           ? QStringLiteral("  —  %1 mm, XY'ye dik").arg(std::lround(view.length))
                           : QStringLiteral("  —  yüzey görünüşü, derinlik %1/%2 mm")
                                 .arg(std::lround(view.depthFront))
                                 .arg(std::lround(view.depthBack))))));
    // Gorunus penceresi tum MDI alanini kaplasin (Tekla gibi tek gorunus).
    // MDI'da ayni anda tek pencere buyutulmus olabilir; bu, varsa buyutulmus
    // ana gorunusu otomatik normale dondurur.
    sub->showMaximized();
    mdiArea_->setActiveSubWindow(sub);
    // Kapatilinca (X / Ctrl+F4) kalan tek pencere = ana gorunus -> yeniden
    // buyutulur, aksi halde ana pencere normal boyutta asili kalir.
    QObject::connect(sub, &QObject::destroyed, this, [this]() {
        QTimer::singleShot(0, this, [this]() {
            bool anyView = false;
            for (QMdiSubWindow* s : mdiArea_->subWindowList())
                if (s != modelSubWindow_) { anyView = true; break; }
            if (!anyView && modelSubWindow_ && !modelSubWindow_->isMaximized())
                modelSubWindow_->showMaximized();
        });
    });
    widget->setFocus();
    QTimer::singleShot(0, widget, [widget]() { widget->fitView(); });
    if (HWND canvas = widget->canvasHandle()) SetFocus(canvas);
    statusBar()->showMessage(QString::fromStdWString(view.name) + QStringLiteral(" açıldı"), 4000);
}

void QtMainWindow::closeAllTwoPointViews() {
    if (!mdiArea_) return;
    for (QMdiSubWindow* sub : mdiArea_->subWindowList())
        if (sub != modelSubWindow_) sub->close();
    if (modelSubWindow_) modelSubWindow_->showMaximized();
}

void QtMainWindow::cycleViewWindow(int direction) {
    // Ctrl+Tab / Ctrl+Shift+Tab: olusturma sirasina gore dongusel gecis.
    // Tek alt pencere varsa islem yapilmaz (bos gecis gurultusu yok).
    if (!mdiArea_) return;
    const QList<QMdiSubWindow*> subs = mdiArea_->subWindowList(QMdiArea::CreationOrder);
    const int n = subs.size();
    if (n < 2) return;
    const int current = subs.indexOf(mdiArea_->activeSubWindow());
    const int base = current < 0 ? 0 : current;
    // direction +1 (sonraki) / -1 (onceki); negatif modul sarmasi icin +n.
    const int next = ((base + direction) % n + n) % n;
    QMdiSubWindow* target = subs[next];
    if (target->isMinimized()) target->showNormal();
    mdiArea_->setActiveSubWindow(target);
}

void QtMainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    // QResizeEvent native HWND boyutu guncellenmeden ONCE gelebilir; o anda
    // GetClientRect bayat (eski kucuk) deger doner ve gomulu tuval yarim
    // boyutta kalir. Olcumu bir sonraki olay dongusu turuna ertele.
    QTimer::singleShot(0, this, [this]() { resizeEmbeddedCanvas(); });
}

void QtMainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    // The central widget only reaches its final size during the first layout
    // pass after the window is shown; without this the embedded GDI canvas
    // keeps the tiny pre-layout rect from the constructor (top-left corner).
    // AYRICA: constructor'daki showMaximized() MDI alani henuz boyutlanmadan
    // calistigi icin kaybolabiliyor — model alt penceresi varsayilan (kucuk)
    // boyutta kalir ve tuval "yarim pencere" gorunur. Gosterimden sonra
    // maximize'i yeniden uygula, olcumu bir tur daha ertele.
    QTimer::singleShot(0, this, [this]() {
        if (modelSubWindow_ && !modelSubWindow_->isMaximized())
            modelSubWindow_->showMaximized();
        QTimer::singleShot(0, this, [this]() { resizeEmbeddedCanvas(); });
    });
    // VARSAYILAN BASLANGIC (kullanici talebi): GL + 3B + Solid — Application::
    // run()'daki ayni kod Qt kabugunda hic calismiyordu (Win32 mesaj dongusu
    // kullanilmiyor); tek kez, ilk gorunurlukte uygula.
    if (!startupDefaultsApplied_) {
        startupDefaultsApplied_ = true;
        QTimer::singleShot(0, this, [this]() {
            // 3B'ye gec (mode_ View3D) + SpaceMouse baslat. toggle3DView icinde
            // zaten ensureSpaceMouseStarted cagrilir (mode_ View3D olunca).
            // 3B + Solid + GL (canvas boyutu gecerliyse simdi, degilse ilk
            // gecerli resize'da; basarisiz/onceki acilis donduysa GDI).
            app_.applyStartupDefaults3D();
            app_.ensureSpaceMouseStarted();       // her durumda otomatik baslat
        });
    }
    if (!profileUiLogged_ && profileSelector_) {
        profileUiLogged_ = true;
        // Log after Qt's first layout pass.  This describes the widget the
        // user actually sees, not the deliberately hidden Win32 host window.
        QTimer::singleShot(0, this, [this]() {
            if (!profileSelector_) return;
            const QPoint topLeft = profileSelector_->mapToGlobal(QPoint(0, 0));
            const QByteArray current = profileSelector_->text().toUtf8();
            FILE* diag = fopen("model-maker-render.log", "a");
            if (diag) {
                fprintf(diag,
                        "PROFILE-QT-PICKER visible=%d enabled=%d items=%d "
                        "rect=(%d,%d)-(%d,%d) current=%s\n",
                        profileSelector_->isVisibleTo(this) ? 1 : 0,
                        profileSelector_->isEnabled() ? 1 : 0,
                        0, // UI-3a: QLineEdit + completer; eski combo sayisi yok
                        topLeft.x(), topLeft.y(),
                        topLeft.x() + profileSelector_->width(),
                        topLeft.y() + profileSelector_->height(), current.constData());
                fclose(diag);
            }
        });
    }
}

bool QtMainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == canvasContainer_ && event->type() == QEvent::Resize) {
        // QResizeEvent native HWND boyutu guncellenmeden ONCE gelebilir; o anda
        // GetClientRect bayat deger doner ve gomulu tuval yarim boyutta kalir.
        // Olcumu bir sonraki olay dongusu turuna ertele (WM_SIZE islenip native
        // boyut kesinlestikten sonra GetClientRect dogru olcuyu verir).
        QTimer::singleShot(0, this, [this]() { resizeEmbeddedCanvas(); });
    }
    // Ana model alt penceresi kapatilamaz (Ctrl+F4 / sistem menusu dahil).
    if (watched == modelSubWindow_ && event->type() == QEvent::Close) {
        event->ignore();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void QtMainWindow::resizeEmbeddedCanvas() {
    HWND canvas = app_.canvasHandle();
    if (canvas && canvasContainer_) {
        RECT rc;
        GetClientRect(reinterpret_cast<HWND>(canvasContainer_->winId()), &rc);
        SetWindowPos(canvas, nullptr, 0, 0, rc.right, rc.bottom,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        // Diagnostik (ilk 20 cagri): Qt mantiksal boyut ile native istemci
        // alanini karsilastir. Ikisi de yarim kaliyorsa MDI yerlesimi sucludur;
        // qt buyuk/client kucuk kalıyorsa bayat GetClientRect (erteleme cozer).
        // cvOuter/cvClient: gomulu Win32 tuvalin DIS (GetWindowRect) ve IC
        // (GetClientRect) boyutlari. DPI uyusmazligi: cvClient, cvOuter'dan
        // ~%20 kucuk kalir (virtualization). WS_EX_CLIENTEDGE kenarligi yalniz
        // bir kac px'dir; buyuk fark = DPI, kucuk fark = kenarlik.
        static int diagCount = 0;
        if (diagCount < 20) {
            ++diagCount;
            RECT cvClient{};
            GetClientRect(canvas, &cvClient);
            RECT cvOuter{};
            GetWindowRect(canvas, &cvOuter);
            const LONG cvOuterW = cvOuter.right - cvOuter.left;
            const LONG cvOuterH = cvOuter.bottom - cvOuter.top;
            FILE* f = fopen("model-maker-resize.log", "a");
            if (f) {
                fprintf(f, "resize#%d qt=(%d,%d) host=(%ld,%ld) cvOuter=(%ld,%ld) cvClient=(%ld,%ld) sub=(%d,%d) max=%d\n",
                        diagCount, canvasContainer_->width(), canvasContainer_->height(),
                        rc.right, rc.bottom, cvOuterW, cvOuterH, cvClient.right, cvClient.bottom,
                        modelSubWindow_ ? modelSubWindow_->width() : -1,
                        modelSubWindow_ ? modelSubWindow_->height() : -1,
                        (modelSubWindow_ && modelSubWindow_->isMaximized()) ? 1 : 0);
                fclose(f);
            }
        }
    }
    // Baslangic GL'i canvas 0x0 iken ertelendiyse simdi dene (tek seferlik).
    app_.tryEnableStartupGpu();
}

// ===========================================================================
// KOMUT ISLEYICILERI (UI-2)
// ---------------------------------------------------------------------------
// Komut TANIMLARI ve serit/menu plani artik command_catalog.cpp'de: TEK
// KAYNAK (Qt'siz, Linux'ta test edilir). Bu dosyada yalnizca id -> GOVDE
// eslemesi ve Qt cizimi var. Menu de, serit de, klavye de ayni kayittan
// beslenir; bu yuzden bir komut iki yerde ayri kodlanamaz.
// ===========================================================================

void QtMainWindow::buildCommandHandlers() {
    auto& h = commandHandlers_;
    h.clear();

    // B-picker regresyon kalkani: kullanici panel profil alanina yazip
    // ENTER'a basmamis (kirli) ya da picker'dan secmis olabilir. Komut
    // kapilarinda (Kiriş/Kolon):
    //   - kirli panel degeri ESKI bekleyen profilden once gelir (yeni deger
    //     benimsenir, katalog eslesmesi yoksa komut ENGELLENIR);
    //   - panel kirli degilse gosterim amaçlidir (secilinin profili ya da
    //     bos); gercek kaynak bekleyen profildir — bos panel bekleyen profili
    //     ezmez (B6/H-4 senaryolari).
    const auto adoptPendingProfileFromPanel = [this]() -> bool {
        if (!propsPanel_) return false;
        if (propsPanel_->isProfileDirty()) {
            const QString text = propsPanel_->profileText().trimmed();
            if (!text.isEmpty()) {
                for (const auto& p : app_.profiles()) {
                    if (QString::fromStdString(p.name).compare(text,
                                                               Qt::CaseInsensitive) == 0) {
                        app_.setPendingProfileName(p.name);
                        return true;
                    }
                }
                return false; // kirli ve katalogda yok
            }
        }
        return !app_.pendingProfileName().empty();
    };

    // ---- Dosya ----
    // Ac/kayit/load: ikincil gorunumler once kapatilir (eski belgenin view
    // duzlemleri yeni belgede gecersizdir); load sonrasi kaydedilmis gorunumler
    // Application tarafindan yeniden acilir.
    h["file.new"] = [this]() { closeAllTwoPointViews(); app_.newDocument(); };
    // Son acilan dosyalar: yol DEGISTIYSE listeye eklenir (diyalog iptalinde
    // eski yol korunur; gereksiz yeniden siralama olmaz).
    h["file.open"] = [this]() {
        const auto before = app_.currentFilePath();
        closeAllTwoPointViews();
        app_.openDocument();
        const auto after = app_.currentFilePath();
        if (after && after != before) addToRecentFiles(QString::fromStdWString(after->wstring()));
    };
    h["file.save"] = [this]() {
        const auto before = app_.currentFilePath();
        app_.saveDocument();
        const auto after = app_.currentFilePath();
        if (after && after != before) addToRecentFiles(QString::fromStdWString(after->wstring()));
    };
    h["file.saveAs"] = [this]() {
        const auto before = app_.currentFilePath();
        app_.saveDocumentAs();
        const auto after = app_.currentFilePath();
        if (after && after != before) addToRecentFiles(QString::fromStdWString(after->wstring()));
    };
    h["file.importDxf"] = [this]() { app_.importDxf(); };
    h["file.exportDxf"] = [this]() { app_.exportDxf(); };
    h["report.materialList"] = [this]() { showMaterialList(); };
    h["file.exit"] = []() { QApplication::quit(); };

    // ---- Cizim ----
    h["draw.line"] = [this]() { app_.selectTool(DrawTool::Line); };
    h["draw.polyline"] = [this]() { app_.selectTool(DrawTool::Polyline); };
    h["draw.rectangle"] = [this]() { app_.selectTool(DrawTool::Rectangle); };
    h["draw.circle"] = [this]() { app_.selectTool(DrawTool::Circle); };
    h["draw.face3d"] = [this]() { app_.selectTool(DrawTool::Face3D); };
    h["draw.column"] = [this, adoptPendingProfileFromPanel]() {
        // Panelde ENTER'a basilMAMIS (kirli) profil varsa komut kapisinda
        // benimsenir — picker UYGULA/TAMAM yolu pendingProfileName_'i zaten
        // gunceller; bu SON savunma katmani (B-picker regresyon kalkani).
        adoptPendingProfileFromPanel();
        app_.selectTool(DrawTool::Column);
    };
    // KIRIS (UI-2b): Kolon'un YATAY karsiligi. Iki nokta + ZORUNLU profil;
    // ayri DrawTool::Beam araci — CIZGI'den ayri (B6: Cizgi aktif profili
    // yok sayar). Profil yoksa komut baslamaz, kullaniciya soylenir ve
    // profil alani odaga alinir.
    h["draw.beam"] = [this, adoptPendingProfileFromPanel]() {
        if (!adoptPendingProfileFromPanel()) {
            statusBar()->showMessage(
                QStringLiteral("Kiriş için profil zorunlu: Özellikler panelindeki "
                               "profil alanından seçin"), 6000);
            if (propsPanel_) propsPanel_->focusProfileEdit();
            return;
        }
        const std::string profile = app_.pendingProfileName();
        if (profile.empty()) {
            statusBar()->showMessage(
                QStringLiteral("Kiriş için profil zorunlu: Özellikler panelindeki "
                               "profil alanından seçin"), 6000);
            if (propsPanel_) propsPanel_->focusProfileEdit();
            return;
        }
        app_.selectTool(DrawTool::Beam);
        statusBar()->showMessage(
            QStringLiteral("Kiriş: iki nokta seçin (profil: %1)")
                .arg(QString::fromStdString(profile)), 5000);
    };
    h["draw.cube"] = [this]() { app_.addCube(); };
    h["draw.pyramid"] = [this]() { app_.addPyramid(); };
    h["draw.cylinder"] = [this]() { app_.addCylinder(); };
    h["draw.divide"] = [this]() { app_.activateDivide(); };
    h["draw.paper"] = [this]() {
        mm::drawing::showDrawingDialog(
            this, app_.document(), app_.selectedModelIndices(),
            app_.selectionMode() == mm::Application::SelectionMode::Assembly);
    };

    // ---- Duzenle ----
    h["edit.undo"] = [this]() { app_.undo(); };
    h["edit.redo"] = [this]() { app_.redo(); };
    h["edit.cancel"] = [this]() { app_.deactivateAllCommands(); };
    h["edit.move"] = [this]() { app_.startTransformCommand(TransformCommand::Move); };
    h["edit.copy"] = [this]() { app_.startTransformCommand(TransformCommand::Copy); };
    h["edit.moveLinear"] = [this]() { app_.startTransformCommand(TransformCommand::MoveLinear); };
    h["edit.copyLinear"] = [this]() { app_.startTransformCommand(TransformCommand::CopyLinear); };
    h["edit.offset"] = [this]() { app_.startTransformCommand(TransformCommand::Offset); };
    h["edit.mirror"] = [this]() { app_.startTransformCommand(TransformCommand::Mirror); };
    h["edit.delete"] = [this]() { app_.startTransformCommand(TransformCommand::Delete); };
    h["edit.arrayLinear"] = [this]() { app_.startTransformCommand(TransformCommand::LinearArray); };
    h["edit.arrayPolar"] = [this]() { app_.startTransformCommand(TransformCommand::PolarArray); };
    h["edit.trim"] = [this]() { app_.startTransformCommand(TransformCommand::Trim); };
    h["edit.extend"] = [this]() { app_.startTransformCommand(TransformCommand::Extend); };
    h["edit.fillet"] = [this]() { app_.startTransformCommand(TransformCommand::Fillet); };

    // ---- Celik ----
    h["steel.bolt"] = [this]() { app_.startBoltCommand(); };
    h["steel.weld"] = [this]() { startWeldCommand(); };
    h["steel.endPlate"] = [this]() {
        mm::EndPlateParams p = app_.pendingEndPlateParams();
        if (!openEndPlateParamsDialog(p, p)) return;
        app_.setPendingEndPlateParams(p);
        app_.startEndPlateCommand();
    };
    h["steel.finPlate"] = [this]() {
        app_.setPendingFinPlateParams({});
        app_.startFinPlateCommand();
    };
    // steel.catalog: acilir icerik CALISMA ANINDA dynamicMenu() ile uretilir.
    h["steel.catalog"] = []() {};
    h["component.importPackage"] = [this]() { importComponentPackage(); };
    h["component.reloadPackages"] = [this]() { reloadComponentPackages(); };
    h["component.addDevFolder"] = [this]() { addComponentDevPackageDir(); };
    h["steel.bridge.import"] = [this]() { importTeklaBridge(); };
    h["steel.bridge.native"] = [this]() { importTeklaBridgeNative(); };
    h["steel.bridge.template"] = [this]() { saveTeklaBridgeTemplate(); };
    h["sel.part"] = [this]() {
        app_.setSelectionMode(mm::Application::SelectionMode::Part);
    };
    h["sel.assembly"] = [this]() {
        app_.setSelectionMode(mm::Application::SelectionMode::Assembly);
    };

    // ---- Konstruksiyon / kesme ----
    h["construct.plane3"] = [this]() { app_.startConstructionPlaneCommand(); };
    h["construct.plane2"] = [this]() { app_.startConstructionPlaneTwoPointCommand(); };
    h["construct.toggle"] = [this]() { app_.toggleConstructionVisibility(); };
    h["construct.fitting"] = [this]() { app_.startFittingCommand(); };
    h["construct.planeCut"] = [this]() { app_.startPlaneCutCommand(); };
    h["construct.lineCut"] = [this]() { app_.startLineCutCommand(); };
    h["construct.polygonCut"] = [this]() { app_.startPolygonCutCommand(); };
    h["construct.partCut"] = [this]() { app_.startPartCutCommand(); };

    // ---- Gorunum ----
    h["view.toggle3d"] = [this]() { app_.toggle3DView(); };
    h["view.zoomExtents"] = [this]() { app_.zoomExtents2D(); };
    h["view.zoomWindow"] = [this]() { app_.startZoomWindow2D(); };
    h["view.reset"] = [this]() { app_.resetView(); };
    h["view.toSurface"] = [this]() { app_.startViewToSurfaceCommand(); };
    h["view.dir.front"] = [this]() { app_.setStandardView(StandardView::Front); };
    h["view.dir.back"] = [this]() { app_.setStandardView(StandardView::Back); };
    h["view.dir.left"] = [this]() { app_.setStandardView(StandardView::Left); };
    h["view.dir.right"] = [this]() { app_.setStandardView(StandardView::Right); };
    h["view.dir.top"] = [this]() { app_.setStandardView(StandardView::Top); };
    h["view.dir.bottom"] = [this]() { app_.setStandardView(StandardView::Bottom); };
    h["view.dir.iso"] = [this]() { app_.setStandardView(StandardView::Isometric); };
    h["view.style.wireframe"] = [this]() { app_.setVisualStyle(mm::VisualStyle::Wireframe); };
    h["view.style.transparent"] = [this]() { app_.setVisualStyle(mm::VisualStyle::Transparent); };
    h["view.style.hidden"] = [this]() { app_.setVisualStyle(mm::VisualStyle::HiddenLine); };
    h["view.style.solid"] = [this]() { app_.setVisualStyle(mm::VisualStyle::Solid); };
    h["view.styleCycle"] = [this]() {
        const mm::VisualStyle current = app_.visualStyle();
        const mm::VisualStyle next = current == mm::VisualStyle::Wireframe
                                         ? mm::VisualStyle::Solid
                                         : current == mm::VisualStyle::Solid
                                               ? mm::VisualStyle::Transparent
                                               : current == mm::VisualStyle::Transparent
                                                     ? mm::VisualStyle::HiddenLine
                                                     : mm::VisualStyle::Wireframe;
        app_.setVisualStyle(next);
    };
    h["view.rotateCenter"] = [this]() { app_.startRotateCenterCommand(); };
    h["view.clearRotateCenter"] = [this]() { app_.clearRotateCenter(); };
    h["view.benchmark"] = [this]() { app_.runRenderBenchmark(); };
    h["view.gpuLines"] = [this]() { app_.toggleGpuLines(); };
    h["view.perfOverlay"] = [this]() { app_.togglePerformanceOverlay(); };
    h["view.display"] = [this]() { openDisplaySettingsDialog(this, app_); };
    h["view.focus"] = [this]() { app_.focusOnSelection(); };

    // ---- Calisma duzlemi ----
    h["wp.faceTool"] = [this]() { app_.startWorkPlaneFaceToolCommand(); };
    h["wp.parallelXyz"] = [this]() { promptWorkPlaneParallelXYZ(); };
    h["wp.onePoint"] = [this]() { app_.startWorkPlaneOnePointCommand(); };
    h["wp.twoPoint"] = [this]() { app_.startWorkPlaneTwoPointCommand(); };
    h["wp.threePoint"] = [this]() { app_.startWorkPlaneCommand(); };
    h["wp.viewParallel"] = [this]() { app_.setWorkPlaneToViewCommand(); };
    h["wp.reset"] = [this]() { app_.resetWorkPlane(); };
    h["wp.ghost"] = [this]() { app_.toggleWorkPlaneGhost(); };
    h["wp.ucsPerp"] = [this]() { app_.setViewToWorkPlane(); };
    h["wp.named.save"] = [this]() { promptSaveNamedView(); };
    h["wp.named.goto"] = [this]() { promptGotoNamedView(); };
    h["wp.named.delete"] = [this]() { promptDeleteNamedView(); };

    // ---- Gorunusler (MDI) ----
    h["views.twoPoint"] = [this]() { app_.startTwoPointViewCommand(); };
    h["views.plan"] = [this]() { app_.startPlanViewCommand(); };
    h["views.threePoint"] = [this]() { app_.startThreePointViewCommand(); };
    h["views.onWorkPlane"] = [this]() { app_.startViewOnWorkPlaneCommand(); };
    h["views.part.front"] = [this]() { app_.startPartPlaneViewCommand(PartPlane::Front); };
    h["views.part.top"] = [this]() { app_.startPartPlaneViewCommand(PartPlane::Top); };
    h["views.part.end"] = [this]() { app_.startPartPlaneViewCommand(PartPlane::End); };
    h["views.part.back"] = [this]() { app_.startPartPlaneViewCommand(PartPlane::Back); };
    h["views.part.bottom"] = [this]() { app_.startPartPlaneViewCommand(PartPlane::Bottom); };
    h["views.part.defaults"] = [this]() { app_.startPartDefaultViewsCommand(); };
    h["views.part3d"] = [this]() { app_.startPart3DViewCommand(); };
    h["views.gridLines"] = [this]() { app_.startGridViewsCommand(); };

    // ---- Grid ----
    h["grid.create"] = [this]() { promptCreateGrid(); };
    h["grid.manager"] = [this]() { promptGridManager(); };

    // ---- Pencere ----
    h["window.tile"] = [this]() { if (mdiArea_) mdiArea_->tileSubWindows(); };
    h["window.cascade"] = [this]() { if (mdiArea_) mdiArea_->cascadeSubWindows(); };
    h["window.maximizeModel"] = [this]() {
        if (modelSubWindow_) {
            modelSubWindow_->showMaximized();
            if (mdiArea_) mdiArea_->setActiveSubWindow(modelSubWindow_);
        }
    };
    h["window.closeViews"] = [this]() { closeAllTwoPointViews(); };
    h["view.next"] = [this]() { cycleViewWindow(+1); };
    h["view.previous"] = [this]() { cycleViewWindow(-1); };

    // ---- Yardimcilar / alt cubuk (UI-6a'ya kadar kayitli) ----
    h["assist.snap"] = [this]() { app_.setSnapEnabled(!app_.snapEnabled()); };
    h["assist.gridSnap"] = [this]() { app_.setGridSnapEnabled(!app_.gridSnapEnabled()); };
    h["assist.ortho"] = [this]() { app_.setOrthoEnabled(!app_.orthoEnabled()); };
    h["assist.polar"] = [this]() { app_.togglePolarTracking(); };
    h["assist.dynamicInput"] = [this]() { app_.toggleDynamicInput(); };
    h["assist.tempPoint"] = [this]() { app_.acquireTemporaryTrackingPoint(); };
    h["panel.focusProfile"] = [this]() {
        if (propsPanel_) propsPanel_->focusProfileEdit();
    };
    h["panel.modelTree"] = [this]() {
        if (modelTreeDock_) modelTreeDock_->setVisible(!modelTreeDock_->isVisible());
    };

    // ---- Boolean (OCC) ----
    // Govdeler OCC acikken derlenir; OCC kapali yapida menu ogesi pasiftir
    // (isEnabled("occ") = false) ve cagrilirsa bos govde calisir.
#ifdef MM_HAS_OCC
    h["bool.fuse"] = [this]() { app_.addBooleanFuse(); };
    h["bool.cut"] = [this]() { app_.addBooleanCut(); };
    h["bool.common"] = [this]() { app_.addBooleanCommon(); };
#else
    h["bool.fuse"] = []() {};
    h["bool.cut"] = []() {};
    h["bool.common"] = []() {};
#endif
}

bool QtMainWindow::runCommandById(const std::string& id) {
    // Dinamik katalog komutlari: "component:<typeId>" (serit katalog aciliri).
    if (id.rfind("component:", 0) == 0) {
        const std::string typeId = id.substr(std::string("component:").size());
        const std::wstring wide(typeId.begin(), typeId.end());
        app_.setPendingComponentParams(standardComponentParams(wide));
        app_.startComponentCommand(wide);
        return true;
    }
    const auto it = commandHandlers_.find(id);
    if (it == commandHandlers_.end()) {
        // Kayitta olup govdesi baglanmamis komut sessiz gecilmez: durum yazilir.
        statusBar()->showMessage(
            QStringLiteral("Komut henüz bağlı değil: %1").arg(QString::fromStdString(id)), 4000);
        return false;
    }
    it->second();
    return true;
}

void QtMainWindow::runCommand(const std::string& id) {
    runCommandById(id);
    if (ribbon_) ribbon_->refresh();
}

bool QtMainWindow::isEnabled(const std::string& key) const {
    if (key == "occ") {
#ifdef MM_HAS_OCC
        return true;
#else
        return false;
#endif
    }
    return true;
}

bool QtMainWindow::toggleState(const std::string& key) const {
    if (key == "snap") return app_.snapEnabled();
    if (key == "gridSnap") return app_.gridSnapEnabled();
    if (key == "ortho") return app_.orthoEnabled();
    if (key == "polar") return app_.polarTrackingEnabled();
    if (key == "dynamicInput") return app_.dynamicInputEnabled();
    if (key == "workPlaneGhost") return app_.workPlaneGhostVisible();
    if (key == "gpuLines") return app_.gpuLinesEnabled();
    if (key == "perfOverlay") return app_.performanceOverlayEnabled();
    if (key == "selection.part")
        return app_.selectionMode() == mm::Application::SelectionMode::Part;
    if (key == "selection.assembly")
        return app_.selectionMode() == mm::Application::SelectionMode::Assembly;
    if (key == "dock.modelTree") return modelTreeDock_ && modelTreeDock_->isVisible();
    return false;
}

std::vector<DynamicMenuItem> QtMainWindow::dynamicMenu(const std::string& id) const {
    // Component katalogu CALISMA ANINDA registry'den uretilir; serit/menu
    // planinda tek bir "Katalog" dugmesi vardir, komutlar burada dogar.
    std::vector<DynamicMenuItem> out;
    if (id != "steel.catalog") return out;
    const auto catalog = mm::buildComponentCatalog(
        mm::ComponentRegistry::instance(), mm::ComponentDialogRegistry::instance());
    for (const mm::CatalogEntry& entry : catalog) {
        std::string typeId(entry.typeId.begin(), entry.typeId.end());
        std::string label(entry.displayName.begin(), entry.displayName.end());
        if (!entry.sourceComponentNumber.empty()) {
            std::string number(entry.sourceComponentNumber.begin(),
                               entry.sourceComponentNumber.end());
            if (label.find("(" + number + ")") == std::string::npos)
                label += " (" + number + ")";
        }
        out.push_back({"component:" + typeId, label, "plate"});
    }
    return out;
}

// GT-1: hizli arama durumu (durum JSON'u) — ribbon_'a delege eder.
QString QtMainWindow::quickSearchText() const {
    return ribbon_ ? ribbon_->searchText() : QString();
}

// GT-1: arama kutusuna metin koyar ("search" adimi; deterministik).
void QtMainWindow::setQuickSearchText(const QString& text) {
    if (ribbon_) ribbon_->setSearchText(text);
}

QStringList QtMainWindow::quickSearchSuggestions(const QString& text, int limit) const {
    return ribbon_ ? ribbon_->searchSuggestions(text, limit) : QStringList();
}

// GT-1: acik gorunus (MDI alt pencere) sayisi — durum JSON'u.
int QtMainWindow::viewportCount() const {
    return mdiArea_ ? mdiArea_->subWindowList().size() : 0;
}

QString QtMainWindow::activeViewWindowTitle() const {
    // GT-1 (H-5): aktif alt pencerenin basligi — ana model penceresi haric.
    if (!mdiArea_) return QString();
    QMdiSubWindow* active = mdiArea_->activeSubWindow();
    if (!active || active == modelSubWindow_) return QString();
    return active->windowTitle();
}

// Menu cizimi: plan VERISI -> QMenu (komut govdesi yok, yalniz baglama).
void QtMainWindow::fillMenu(QMenu* menu, const std::vector<PlanItem>& items) {
    for (const PlanItem& item : items) {
        if (!menu) return;
        if (item.kind == PlanItem::Kind::Separator) {
            menu->addSeparator();
            continue;
        }
        if (item.kind == PlanItem::Kind::Menu) {
            const QString label = item.label.empty()
                                      ? QString::fromStdString(item.id)
                                      : QString::fromUtf8(item.label.c_str());
            QMenu* sub = menu->addMenu(label);
            fillMenu(sub, item.children);
            continue;
        }
        const CommandDef* def = commandCatalog_.registry.find(item.id);
        if (!def) continue;  // plan-kayit uyumsuzlugu testte yakalanir
        QString text = QString::fromUtf8(def->title.c_str());
        if (!def->shortcut.empty())
            text += QStringLiteral("\t") + QString::fromStdString(def->shortcut);
        QAction* action = menu->addAction(text, this, [this, id = def->id]() {
            runCommandById(id);
        });
        action->setIcon(commandIcon(def->icon));
        if (!def->tooltip.empty()) action->setToolTip(QString::fromUtf8(def->tooltip.c_str()));
        if (def->kind == CommandKind::Toggle || def->kind == CommandKind::Dropdown) {
            // Ac-kapa ise menude isaret gosterilir; acilir komut ise pasif
            // gorunmez (icerik dugmeden acilir).
            if (def->kind == CommandKind::Toggle && !def->toggleKey.empty()) {
                action->setCheckable(true);
                QObject::connect(menu, &QMenu::aboutToShow, action,
                                 [this, action, key = def->toggleKey]() {
                                     action->setChecked(toggleState(key));
                                 });
            }
        }
    }
}

void QtMainWindow::createMenus() {
    // Tekla tarzi: menubar yerine sol ust kosedeki TEK "Menu" dugmesi.
    // Icerik TEK KAYNAKTAN (command_catalog menu plani) uretilir.
    menuBar()->setVisible(false);
    appMenu_ = new QMenu(this);
    appMenu_->setTitle(QStringLiteral("Menü"));
    commandCatalog_ = buildCommandCatalog();
    buildCommandHandlers();

    for (const PlanTab& tab : commandCatalog_.menu.tabs()) {
        QMenu* menu = appMenu_->addMenu(QString::fromUtf8(tab.title.c_str()));
        for (const PlanGroup& group : tab.groups) fillMenu(menu, group.items);
        // Son acilan dosyalar: &Dosya menusune dinamik alt menu eklenir
        // (plan statiktir; gecmis QSettings'ten calisma aninda dolur).
        if (tab.title == "&Dosya") {
            menu->addSeparator();
            recentFilesMenu_ = menu->addMenu(QStringLiteral("Son Dosyalar"));
            refreshRecentFilesMenu();
        }
    }
}

// ---- Son acilan dosyalar (gecmis) ----
namespace {
constexpr int kMaxRecentFiles = 10;
constexpr auto kRecentFilesKey = "recent/files";
} // namespace

QStringList QtMainWindow::recentFiles() const {
    QSettings settings;
    return settings.value(QLatin1String(kRecentFilesKey)).toStringList();
}

void QtMainWindow::addToRecentFiles(const QString& path) {
    if (path.isEmpty()) return;
    const QString abs = QFileInfo(path).absoluteFilePath();
    QSettings settings;
    QStringList files = settings.value(QLatin1String(kRecentFilesKey)).toStringList();
    files.removeAll(abs);
    files.prepend(abs);
    while (files.size() > kMaxRecentFiles) files.removeLast();
    settings.setValue(QLatin1String(kRecentFilesKey), files);
    refreshRecentFilesMenu();
}

void QtMainWindow::clearRecentFiles() {
    QSettings settings;
    settings.remove(QLatin1String(kRecentFilesKey));
    refreshRecentFilesMenu();
}

void QtMainWindow::refreshRecentFilesMenu() {
    if (!recentFilesMenu_) return;
    recentFilesMenu_->clear();
    const QStringList files = recentFiles();
    if (files.isEmpty()) {
        QAction* empty = recentFilesMenu_->addAction(QStringLiteral("(liste boş)"));
        empty->setEnabled(false);
        return;
    }
    for (const QString& f : files) {
        QAction* act = recentFilesMenu_->addAction(f, this, [this, f]() { openRecentFile(f); });
        act->setToolTip(f);
    }
    recentFilesMenu_->addSeparator();
    recentFilesMenu_->addAction(QStringLiteral("Listeyi Temizle"), this,
                                [this]() { clearRecentFiles(); });
}

void QtMainWindow::openRecentFile(const QString& path) {
    // Silinmis dosyaya tiklanirsa listeden cikarilir + uyarilir (menu o an
    // kapanmis olur; refresh guvenli).
    if (!QFileInfo::exists(path)) {
        QSettings settings;
        QStringList files = settings.value(QLatin1String(kRecentFilesKey)).toStringList();
        files.removeAll(QFileInfo(path).absoluteFilePath());
        settings.setValue(QLatin1String(kRecentFilesKey), files);
        refreshRecentFilesMenu();
        QMessageBox::warning(this, QStringLiteral("Dosya bulunamadı"),
                             QStringLiteral("Dosya artık mevcut değil:\n%1").arg(path));
        return;
    }
    closeAllTwoPointViews();
    if (app_.openDocumentPath(path.toStdWString())) addToRecentFiles(path);
}

void QtMainWindow::bindRegistryShortcuts() {
    // Yalnizca "Host" teslimli kisayollar QShortcut olur (odak panelde/dialogda
    // olsa da calissin). "Canvas" teslimliler tuvalde Win32 yonlendiricisinde
    // cozulur; ikisi de AYNI kayittan gelir -> cift tanim yok.
    for (const CommandDef& def : commandCatalog_.registry.commands()) {
        if (def.shortcut.empty() || def.delivery != ShortcutDelivery::Host) continue;
        auto* sc = new QShortcut(QKeySequence(QString::fromStdString(def.shortcut)), this);
        QObject::connect(sc, &QShortcut::activated, this,
                         [this, id = def.id]() { runCommandById(id); });
    }
}

void QtMainWindow::importComponentPackage() {
    // P-1/1: paket KLASORUNU sectir (Studio <typeId>.mmcpkg klasoru olarak
    // disa aktarir). "Projeye gom" istege bagli: model baskasina verilince
    // paket de gider.
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Studio komponent paketi klasörünü seç (.mmcpkg)"));
    if (dir.isEmpty()) return;
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Komponent paketi içe aktar"));
    box.setIcon(QMessageBox::Question);
    box.setText(QStringLiteral("Paket kullanıcı klasörüne kurulacak ve hemen "
                               "kullanılabilir olacak."));
    box.setInformativeText(QStringLiteral(
        "Projeye de gömülsün mü? (model başkasına verilince paket de gider)"));
    QCheckBox embed(QStringLiteral("Projeye göm"));
    embed.setChecked(false);
    box.setCheckBox(&embed);
    box.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Ok) return;
    const std::filesystem::path src(dir.toStdWString());
    if (!app_.importComponentPackage(src, embed.isChecked())) return;
    // P-1/2: Studio bagli paketi Ctrl+S ile yaziyor; ust klasoru izlemek
    // gelistirme turunu canli tutar (onay kullaniciya sorulur).
    const QMessageBox::StandardButton watchAnswer = QMessageBox::question(
        this, QStringLiteral("Geliştirme klasörü"),
        QStringLiteral("Bu paketin klasörünü geliştirme klasörü olarak izleyeyim mi?\n\n"
                       "İzlenirse Studio'da paket değiştiğinde Model Maker paketi "
                       "otomatik yeniden yükler."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (watchAnswer == QMessageBox::Yes) {
        const QString parent = QFileInfo(dir).absolutePath();
        QStringList dirs =
            QSettings().value(QStringLiteral("component/devPackageDirs")).toStringList();
        if (!dirs.contains(parent)) dirs << parent;
        applyComponentDevPackageDirs(dirs);
    }
}

// P-1/2 — GELISTIRME PAKET KLASORLERI + YENIDEN YUKLEME.
// Ayarlar: "component/devPackageDirs" (QStringList). Klasorler
// QFileSystemWatcher ile izlenir; Studio paketi atomik yazdigi icin (gecici
// klasor -> rename) olay geldikten ~1 sn sonra TEK yeniden yukleme kosar.
void QtMainWindow::setupComponentPackageWatcher() {
    pkgWatcher_ = new QFileSystemWatcher(this);
    pkgReloadTimer_ = new QTimer(this);
    pkgReloadTimer_->setSingleShot(true);
    pkgReloadTimer_->setInterval(1000);
    QObject::connect(pkgReloadTimer_, &QTimer::timeout, this,
                     [this]() { reloadComponentPackages(); });
    QObject::connect(pkgWatcher_, &QFileSystemWatcher::directoryChanged, this,
                     [this](const QString&) { pkgReloadTimer_->start(); });
    QSettings settings;
    applyComponentDevPackageDirs(
        settings.value(QStringLiteral("component/devPackageDirs")).toStringList());
}

void QtMainWindow::applyComponentDevPackageDirs(const QStringList& dirs) {
    std::vector<std::filesystem::path> paths;
    QStringList watched;
    for (const QString& d : dirs) {
        const QString trimmed = d.trimmed();
        if (trimmed.isEmpty()) continue;
        const std::filesystem::path p(trimmed.toStdWString());
        std::error_code ec;
        if (!std::filesystem::is_directory(p, ec)) continue;
        paths.push_back(p);
        watched << trimmed;
    }
    app_.setComponentDevPackageDirs(paths);
    if (pkgWatcher_ != nullptr) {
        const QStringList existing = pkgWatcher_->directories();
        if (!existing.isEmpty()) pkgWatcher_->removePaths(existing);
        if (!watched.isEmpty()) pkgWatcher_->addPaths(watched);
    }
    QSettings settings;
    settings.setValue(QStringLiteral("component/devPackageDirs"), watched);
}

void QtMainWindow::addComponentDevPackageDir() {
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Geliştirme paket klasörünü seç (Studio'nun bağlı "
                             "paketlerinin ÜST klasörü)"));
    if (dir.isEmpty()) return;
    QStringList dirs =
        QSettings().value(QStringLiteral("component/devPackageDirs")).toStringList();
    if (!dirs.contains(dir)) dirs << dir;
    applyComponentDevPackageDirs(dirs);
    reloadComponentPackages();
}

void QtMainWindow::reloadComponentPackages() {
    app_.reloadComponentPackages();
}

void QtMainWindow::importTeklaBridge() {
    // .mmbridge paket KLASORUNU sectir; import + dogrulama + atomik isleme
    // Application::importTeklaBridge icinde (OCC-on). OCC'siz derlemede uyarir.
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Tekla Component Bridge paket klasörünü seç (.mmbridge)"));
    if (dir.isEmpty()) return;
    app_.importTeklaBridge(std::filesystem::path(dir.toStdWString()));
}

void QtMainWindow::importTeklaBridgeNative() {
    // .mmbridge paket KLASORUNU sectir; native tekla_shear_plate_146 donusumu
    // Application::convertTeklaBridgeToNative icinde (GUID map + secim + gercek
    // OCC + atomik isle). Uye eksikse kullaniciya secim bildirilir.
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Tekla Component Bridge paket klasörünü seç (.mmbridge) — Native dönüşüm"));
    if (dir.isEmpty()) return;
    // Explicit user-supplied NC1 evidence, required for safe real holes.
    const QString nc = QFileDialog::getOpenFileName(
        this, QStringLiteral("Tekla 146 levhasinin DSTV/NC1 dosyasini sec"),
        QString(), QStringLiteral("DSTV NC1 (*.nc1);;Tum dosyalar (*)"));
    if (nc.isEmpty()) return;
    app_.convertTeklaBridgeToNative(std::filesystem::path(dir.toStdWString()),
                                    std::filesystem::path(nc.toStdWString()));
}

void QtMainWindow::saveTeklaBridgeTemplate() {
    // 1) .mmbridge paket KLASORUNU sectir; 2) sablon ADINI sor; 3) Application
    // saveBridgeAsCatalogTemplate (map + derive + save + register). Unsupported
    // geometri icin Application kendi onay diyalogunu acar.
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Tekla Component Bridge paket klasörünü seç (.mmbridge) — Şablon kaynağı"));
    if (dir.isEmpty()) return;
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Kataloğa Şablon Kaydet"),
        QStringLiteral("Yeni component şablonunun adı:"), QLineEdit::Normal,
        QStringLiteral("Shear Plate 146 - Özel"), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    app_.saveBridgeAsCatalogTemplate(std::filesystem::path(dir.toStdWString()),
                                     name.trimmed().toStdWString());
}

// --- KAYNAK (Weld) komutu + diyalogu (Phase W2) ------------------------------
bool QtMainWindow::openWeldDialog(mm::WeldType& type, double& size, double& length,
                                  mm::WeldClass& cls) {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Kaynak (Weld)"));
    auto* form = new QFormLayout(&dlg);

    auto* typeCombo = new QComboBox(&dlg);
    typeCombo->addItem(QStringLiteral("Fillet (Köşe)"), static_cast<int>(mm::WeldType::Fillet));
    typeCombo->addItem(QStringLiteral("Butt (Alın)"), static_cast<int>(mm::WeldType::Butt));
    typeCombo->setCurrentIndex(type == mm::WeldType::Butt ? 1 : 0);
    form->addRow(QStringLiteral("Tip:"), typeCombo);

    auto* sizeSpin = new QDoubleSpinBox(&dlg);
    sizeSpin->setRange(0.5, 500.0);
    sizeSpin->setDecimals(1);
    sizeSpin->setValue(size <= 0.0 ? 5.0 : size);
    sizeSpin->setSuffix(QStringLiteral(" mm"));
    form->addRow(QStringLiteral("Ölçü (a):"), sizeSpin);

    auto* lenSpin = new QDoubleSpinBox(&dlg);
    lenSpin->setRange(0.0, 100000.0);
    lenSpin->setDecimals(1);
    lenSpin->setValue(length < 0.0 ? 0.0 : length);
    lenSpin->setSuffix(QStringLiteral(" mm"));
    lenSpin->setSpecialValueText(QStringLiteral("Otomatik"));
    form->addRow(QStringLiteral("Uzunluk:"), lenSpin);

    auto* clsCombo = new QComboBox(&dlg);
    clsCombo->addItem(QStringLiteral("Shop (Atölye)"), static_cast<int>(mm::WeldClass::Shop));
    clsCombo->addItem(QStringLiteral("Site (Şantiye)"), static_cast<int>(mm::WeldClass::Site));
    clsCombo->setCurrentIndex(cls == mm::WeldClass::Site ? 1 : 0);
    form->addRow(QStringLiteral("Sınıf:"), clsCombo);

    auto* note = new QLabel(QStringLiteral(
        "Gösterimde gerçek kaynak katısı üretilmez; yalnız konum sembolü çizilir.\n"
        "OK sonrası iki parça seçin: ilk tık ana parça, ikinci tık ikincil parça.\n"
        "Escape komutu iptal eder."), &dlg);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color: #9FA6B2; font-size: 8pt;"));
    form->addRow(note);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return false;
    type = static_cast<mm::WeldType>(typeCombo->currentData().toInt());
    size = sizeSpin->value();
    length = lenSpin->value();
    cls = static_cast<mm::WeldClass>(clsCombo->currentData().toInt());
    return true;
}

void QtMainWindow::showMaterialList() {
    // P-2/5: MALZEME LISTESI — modeldeki uye, levha, bulon ve kaynak satirlari.
    // Rapor saf fonksiyondan gelir (mm::materialListReport); pencere yalniz
    // gosterir + panoya kopyalar. Ayni icerik testte de denetlenir.
    const QString text = QString::fromStdWString(mm::materialListReport(app_.document()));
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Malzeme Listesi"));
    dlg.resize(720, 520);
    auto* layout = new QVBoxLayout(&dlg);
    auto* view = new QPlainTextEdit(text, &dlg);
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono = view->font();
    mono.setFamily(QStringLiteral("Consolas"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSize(9);
    view->setFont(mono);
    layout->addWidget(view);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    auto* copy = buttons->addButton(QStringLiteral("Panoya Kopyala"),
                                    QDialogButtonBox::ActionRole);
    QObject::connect(copy, &QPushButton::clicked, &dlg, [&text]() {
        QApplication::clipboard()->setText(text);
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    layout->addWidget(buttons);
    dlg.exec();
}

void QtMainWindow::startWeldCommand() {
    mm::WeldType type = mm::WeldType::Fillet;
    double size = 5.0, length = 0.0;
    mm::WeldClass cls = mm::WeldClass::Shop;
    if (!openWeldDialog(type, size, length, cls)) return;
    app_.beginWeldCommand(type, size, length, cls);
}

void QtMainWindow::openBoltPropertiesDialog(const mm::BoltGroup& bolt) {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Bolt Özellikleri"));
    auto* form = new QFormLayout(&dlg);

    auto* diaCombo = new QComboBox(&dlg);
    for (double d : mm::standardBoltDiameters())
        diaCombo->addItem(QStringLiteral("M%1").arg(d, 0, 'f', 0), d);
    int diaIdx = diaCombo->findData(bolt.params.nominalDiameter);
    if (diaIdx < 0) {
        diaCombo->addItem(QStringLiteral("M%1").arg(bolt.params.nominalDiameter, 0, 'f', 1),
                          bolt.params.nominalDiameter);
        diaIdx = diaCombo->count() - 1;
    }
    diaCombo->setCurrentIndex(diaIdx);
    form->addRow(QStringLiteral("Çap:"), diaCombo);

    auto* gradeCombo = new QComboBox(&dlg);
    gradeCombo->addItem(QStringLiteral("8.8"));
    gradeCombo->addItem(QStringLiteral("10.9"));
    const int gi = gradeCombo->findText(QString::fromStdString(bolt.params.grade));
    if (gi >= 0) gradeCombo->setCurrentIndex(gi);
    form->addRow(QStringLiteral("Kalite:"), gradeCombo);

    auto* holeSpin = new QDoubleSpinBox(&dlg);
    holeSpin->setRange(1.0, 200.0);
    holeSpin->setDecimals(1);
    holeSpin->setValue(bolt.params.holeDiameter);
    form->addRow(QStringLiteral("Delik çapı (mm):"), holeSpin);

    auto* headChk = new QCheckBox(QStringLiteral("Baş"), &dlg);
    headChk->setChecked(bolt.params.hasHead);
    auto* nutChk = new QCheckBox(QStringLiteral("Somun"), &dlg);
    nutChk->setChecked(bolt.params.hasNut);
    auto* washChk = new QCheckBox(QStringLiteral("Pul"), &dlg);
    washChk->setChecked(bolt.params.hasWasher);
    auto* accRow = new QHBoxLayout;
    accRow->addWidget(headChk);
    accRow->addWidget(nutChk);
    accRow->addWidget(washChk);
    accRow->addStretch(1);
    form->addRow(QStringLiteral("Elemanlar:"), accRow);

    auto* countXSpin = new QSpinBox(&dlg);
    countXSpin->setRange(1, 200);
    countXSpin->setValue(bolt.countX > 0 ? bolt.countX : 1);
    form->addRow(QStringLiteral("Adet X:"), countXSpin);

    auto* countYSpin = new QSpinBox(&dlg);
    countYSpin->setRange(1, 200);
    countYSpin->setValue(bolt.countY > 0 ? bolt.countY : 1);
    form->addRow(QStringLiteral("Adet Y:"), countYSpin);

    auto* spacingXSpin = new QDoubleSpinBox(&dlg);
    spacingXSpin->setRange(-100000.0, 100000.0);
    spacingXSpin->setDecimals(1);
    spacingXSpin->setValue(bolt.spacingX);
    form->addRow(QStringLiteral("Mesafe X (mm):"), spacingXSpin);

    auto* spacingYSpin = new QDoubleSpinBox(&dlg);
    spacingYSpin->setRange(-100000.0, 100000.0);
    spacingYSpin->setDecimals(1);
    spacingYSpin->setValue(bolt.spacingY);
    form->addRow(QStringLiteral("Mesafe Y (mm):"), spacingYSpin);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return;

    mm::BoltGroup updated = bolt;
    updated.params.nominalDiameter = diaCombo->currentData().toDouble();
    updated.params.holeDiameter = holeSpin->value();
    updated.params.grade = gradeCombo->currentText().toStdString();
    updated.params.hasHead = headChk->isChecked();
    updated.params.hasNut = nutChk->isChecked();
    updated.params.hasWasher = washChk->isChecked();
    updated.countX = countXSpin->value();
    updated.countY = countYSpin->value();
    updated.spacingX = spacingXSpin->value();
    updated.spacingY = spacingYSpin->value();
    app_.setSelectedBoltGroup(updated);
}

bool QtMainWindow::openEndPlateParamsDialog(const mm::EndPlateParams& current,
                                            mm::EndPlateParams& out) {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("End Plate (Alın Levhası) Özellikleri"));
    dlg.setMinimumWidth(360);

    auto* root = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);

    // ── Resim (Picture) sekmesi: konum + boşluk ────────────────────────────
    auto* picPage = new QWidget(&dlg);
    auto* picForm = new QFormLayout(picPage);

    auto* extraSpin = new QDoubleSpinBox(picPage);
    extraSpin->setRange(0.0, 300.0);
    extraSpin->setDecimals(1);
    extraSpin->setValue(current.plateExtra);
    extraSpin->setSuffix(QStringLiteral(" mm"));
    picForm->addRow(QStringLiteral("Yatay pay (levha genişliği = kesit + 2×pay):"), extraSpin);

    const double effUpper = (current.upperEdgeDistance > -1e8)
                                ? current.upperEdgeDistance
                                : -((current.topExtra >= 0.0) ? current.topExtra : current.plateExtra);
    const double effLower = (current.lowerEdgeDistance > -1e8)
                                ? current.lowerEdgeDistance
                                : -((current.bottomExtra >= 0.0) ? current.bottomExtra : current.plateExtra);

    auto* upperEdgeSpin = new QDoubleSpinBox(picPage);
    upperEdgeSpin->setRange(-300.0, 300.0);
    upperEdgeSpin->setDecimals(1);
    upperEdgeSpin->setValue(effUpper);
    upperEdgeSpin->setSuffix(QStringLiteral(" mm"));
    picForm->addRow(QStringLiteral("Üst kenar mesafesi (kesit üstü → levha üstü):"), upperEdgeSpin);

    auto* lowerEdgeSpin = new QDoubleSpinBox(picPage);
    lowerEdgeSpin->setRange(-300.0, 300.0);
    lowerEdgeSpin->setDecimals(1);
    lowerEdgeSpin->setValue(effLower);
    lowerEdgeSpin->setSuffix(QStringLiteral(" mm"));
    picForm->addRow(QStringLiteral("Alt kenar mesafesi (kesit altı → levha altı):"), lowerEdgeSpin);

    auto* gapSpin = new QDoubleSpinBox(picPage);
    gapSpin->setRange(0.0, 100.0);
    gapSpin->setDecimals(1);
    gapSpin->setValue(current.gap);
    gapSpin->setSuffix(QStringLiteral(" mm"));
    picForm->addRow(QStringLiteral("Kolon boşluğu (levha ↔ ana parça):"), gapSpin);

    auto* wOvrSpin = new QDoubleSpinBox(picPage);
    wOvrSpin->setRange(0.0, 3000.0);
    wOvrSpin->setDecimals(1);
    wOvrSpin->setValue(current.plateWidthOverride);
    wOvrSpin->setSpecialValueText(QStringLiteral("Otomatik"));
    wOvrSpin->setSuffix(QStringLiteral(" mm"));
    picForm->addRow(QStringLiteral("Levha genişliği (0 = otomatik):"), wOvrSpin);

    auto* hOvrSpin = new QDoubleSpinBox(picPage);
    hOvrSpin->setRange(0.0, 3000.0);
    hOvrSpin->setDecimals(1);
    hOvrSpin->setValue(current.plateHeightOverride);
    hOvrSpin->setSpecialValueText(QStringLiteral("Otomatik"));
    hOvrSpin->setSuffix(QStringLiteral(" mm"));
    picForm->addRow(QStringLiteral("Levha yüksekliği (0 = otomatik):"), hOvrSpin);

    auto* picNote = new QLabel(picPage);
    picNote->setWordWrap(true);
    picNote->setStyleSheet(QStringLiteral("color: gray;"));
    picNote->setText(QStringLiteral(
        "Tekla 144 Resim sekmesi: pozitif kenar mesafesi levhayı küçültür, negatif "
        "büyütür (levha kirişin gerçek kesitine ortalanır). Genişlik/yükseklik 0 ise "
        "kesitten otomatik türetilir."));
    picForm->addRow(picNote);

    // ── Levha (Plates) sekmesi: kalınlık ───────────────────────────────────
    auto* pltPage = new QWidget(&dlg);
    auto* pltForm = new QFormLayout(pltPage);

    auto* thickSpin = new QDoubleSpinBox(pltPage);
    thickSpin->setRange(1.0, 200.0);
    thickSpin->setDecimals(1);
    thickSpin->setValue(current.plateThickness);
    thickSpin->setSuffix(QStringLiteral(" mm"));
    pltForm->addRow(QStringLiteral("Levha kalınlığı:"), thickSpin);

    auto* matEdit = new QLineEdit(pltPage);
    matEdit->setText(QString::fromStdString(current.plateMaterial));
    matEdit->setPlaceholderText(QStringLiteral("örn. S235JR"));
    pltForm->addRow(QStringLiteral("Levha malzemesi:"), matEdit);

    auto* nameEdit = new QLineEdit(pltPage);
    nameEdit->setText(QString::fromStdString(current.plateName));
    nameEdit->setPlaceholderText(QStringLiteral("örn. ENDPLATE"));
    pltForm->addRow(QStringLiteral("Levha adı:"), nameEdit);

    auto* finEdit = new QLineEdit(pltPage);
    finEdit->setText(QString::fromStdString(current.plateFinish));
    finEdit->setPlaceholderText(QStringLiteral("örn. HDG, Paint"));
    pltForm->addRow(QStringLiteral("Yüzey işlemi:"), finEdit);

    auto* pltNote = new QLabel(pltPage);
    pltNote->setWordWrap(true);
    pltNote->setStyleSheet(QStringLiteral("color: gray;"));
    pltNote->setText(QStringLiteral(
        "Levha genişliği ve yüksekliği, bulon grubu kenar payları ve kesit "
        "boyutundan otomatik türetilir (Tekla 144 Plates sekmesi karşılığı)."));
    pltForm->addRow(pltNote);

    // ── Bulonlar (Bolts) sekmesi ──────────────────────────────────────────
    auto* bltPage = new QWidget(&dlg);
    auto* bltForm = new QFormLayout(bltPage);

    auto* diaCombo = new QComboBox(bltPage);
    for (double d : mm::standardBoltDiameters())
        diaCombo->addItem(QStringLiteral("M%1").arg(d, 0, 'f', 0), d);
    int diaIdx = diaCombo->findData(current.boltDiameter);
    if (diaIdx < 0) {
        diaCombo->addItem(QStringLiteral("M%1").arg(current.boltDiameter, 0, 'f', 1),
                          current.boltDiameter);
        diaIdx = diaCombo->count() - 1;
    }
    diaCombo->setCurrentIndex(diaIdx);
    bltForm->addRow(QStringLiteral("Bulon çapı:"), diaCombo);

    auto* gradeCombo = new QComboBox(bltPage);
    gradeCombo->addItem(QStringLiteral("8.8"));
    gradeCombo->addItem(QStringLiteral("10.9"));
    const int gi = gradeCombo->findText(QString::fromStdString(current.boltGrade));
    if (gi >= 0) gradeCombo->setCurrentIndex(gi);
    bltForm->addRow(QStringLiteral("Bulon kalitesi:"), gradeCombo);

    auto* holeSpin = new QDoubleSpinBox(bltPage);
    holeSpin->setRange(1.0, 200.0);
    holeSpin->setDecimals(1);
    holeSpin->setValue(current.holeDiameter);
    holeSpin->setSuffix(QStringLiteral(" mm"));
    bltForm->addRow(QStringLiteral("Delik çapı:"), holeSpin);

    auto* countXSpin = new QSpinBox(bltPage);
    countXSpin->setRange(1, 50);
    countXSpin->setValue(current.boltCountX > 0 ? current.boltCountX : 1);
    bltForm->addRow(QStringLiteral("Bulon adedi (yatay, X):"), countXSpin);

    auto* countYSpin = new QSpinBox(bltPage);
    countYSpin->setRange(1, 50);
    countYSpin->setValue(current.boltCountY > 0 ? current.boltCountY : 1);
    bltForm->addRow(QStringLiteral("Bulon adedi (dikey, Y):"), countYSpin);

    auto* edgeSpin = new QDoubleSpinBox(bltPage);
    edgeSpin->setRange(1.0, 500.0);
    edgeSpin->setDecimals(1);
    edgeSpin->setValue(current.boltEdge);
    edgeSpin->setSuffix(QStringLiteral(" mm"));
    bltForm->addRow(QStringLiteral("Kenar payı (bulon merkezi → levha kenarı):"), edgeSpin);

    // ── Bulon grubu konumu (Tekla Bolt group dimensions) ──────────────────
    auto* alignHCombo = new QComboBox(bltPage);
    alignHCombo->addItem(QStringLiteral("Sol"), 0);
    alignHCombo->addItem(QStringLiteral("Orta"), 1);
    alignHCombo->addItem(QStringLiteral("Sağ"), 2);
    int ah = (current.boltAlignH >= 0 && current.boltAlignH <= 2) ? current.boltAlignH : 1;
    alignHCombo->setCurrentIndex(ah);
    bltForm->addRow(QStringLiteral("Yatay ölçüm (bulon grubu):"), alignHCombo);

    auto* offHSpin = new QDoubleSpinBox(bltPage);
    offHSpin->setRange(-500.0, 500.0);
    offHSpin->setDecimals(1);
    offHSpin->setValue(current.boltOffsetH);
    offHSpin->setSuffix(QStringLiteral(" mm"));
    bltForm->addRow(QStringLiteral("Yatay konum ölçüsü:"), offHSpin);

    auto* alignVCombo = new QComboBox(bltPage);
    alignVCombo->addItem(QStringLiteral("Üst"), 0);
    alignVCombo->addItem(QStringLiteral("Orta"), 1);
    alignVCombo->addItem(QStringLiteral("Alt"), 2);
    int av = (current.boltAlignV >= 0 && current.boltAlignV <= 2) ? current.boltAlignV : 2;
    alignVCombo->setCurrentIndex(av);
    bltForm->addRow(QStringLiteral("Dikey ölçüm (bulon grubu):"), alignVCombo);

    auto* offVSpin = new QDoubleSpinBox(bltPage);
    offVSpin->setRange(-500.0, 500.0);
    offVSpin->setDecimals(1);
    offVSpin->setValue(current.boltOffsetV);
    offVSpin->setSuffix(QStringLiteral(" mm"));
    bltForm->addRow(QStringLiteral("Dikey konum ölçüsü:"), offVSpin);

    auto* spacingXSpin = new QDoubleSpinBox(bltPage);
    spacingXSpin->setRange(0.0, 2000.0);
    spacingXSpin->setDecimals(1);
    spacingXSpin->setValue(current.boltSpacingX);
    spacingXSpin->setSuffix(QStringLiteral(" mm"));
    spacingXSpin->setSpecialValueText(QStringLiteral("Otomatik"));
    bltForm->addRow(QStringLiteral("Yatay aralık (0 = otomatik):"), spacingXSpin);

    auto* spacingYSpin = new QDoubleSpinBox(bltPage);
    spacingYSpin->setRange(0.0, 2000.0);
    spacingYSpin->setDecimals(1);
    spacingYSpin->setValue(current.boltSpacingY);
    spacingYSpin->setSuffix(QStringLiteral(" mm"));
    spacingYSpin->setSpecialValueText(QStringLiteral("Otomatik"));
    bltForm->addRow(QStringLiteral("Dikey aralık (0 = otomatik):"), spacingYSpin);

    // Değişken bulon aralıkları (Tekla "each space between bolts"): N bulon için
    // N-1 ayrı değer, boşlukla ayrılmış. Boş = sabit/otomatik aralık kullanılır.
    QString varSxText;
    for (std::size_t k = 0; k < current.boltSpacingXs.size(); ++k) {
        if (k) varSxText += QLatin1Char(' ');
        varSxText += QString::number(current.boltSpacingXs[k]);
    }
    auto* varSpXEdit = new QLineEdit(bltPage);
    varSpXEdit->setText(varSxText);
    varSpXEdit->setPlaceholderText(QStringLiteral("boş = otomatik; N-1 değer, boşlukla ayrılmış"));
    bltForm->addRow(QStringLiteral("Yatay aralıklar (N-1):"), varSpXEdit);

    QString varSyText;
    for (std::size_t k = 0; k < current.boltSpacingYs.size(); ++k) {
        if (k) varSyText += QLatin1Char(' ');
        varSyText += QString::number(current.boltSpacingYs[k]);
    }
    auto* varSpYEdit = new QLineEdit(bltPage);
    varSpYEdit->setText(varSyText);
    varSpYEdit->setPlaceholderText(QStringLiteral("boş = otomatik; N-1 değer, boşlukla ayrılmış"));
    bltForm->addRow(QStringLiteral("Dikey aralıklar (N-1):"), varSpYEdit);

    QString delText;
    for (std::size_t k = 0; k < current.deletedBolts.size(); ++k) {
        if (k) delText += QLatin1Char(',');
        delText += QString::number(current.deletedBolts[k]);
    }
    auto* delEdit = new QLineEdit(bltPage);
    delEdit->setText(delText);
    delEdit->setPlaceholderText(QStringLiteral("örn. 2,4 (numaralar 1'den başlar)"));
    bltForm->addRow(QStringLiteral("Silinecek bulonlar:"), delEdit);

    auto* headChk = new QCheckBox(QStringLiteral("Baş"), bltPage);
    headChk->setChecked(current.hasHead);
    auto* nutChk = new QCheckBox(QStringLiteral("Somun"), bltPage);
    nutChk->setChecked(current.hasNut);
    auto* washChk = new QCheckBox(QStringLiteral("Pul"), bltPage);
    washChk->setChecked(current.hasWasher);
    auto* accRow = new QHBoxLayout;
    accRow->addWidget(headChk);
    accRow->addWidget(nutChk);
    accRow->addWidget(washChk);
    accRow->addStretch(1);
    bltForm->addRow(QStringLiteral("Bulon elemanları:"), accRow);

    // ── Bulon temel özellikleri (Tekla Bolt basic properties) ─────────────
    auto* stdCombo = new QComboBox(bltPage);
    stdCombo->setEditable(true);
    stdCombo->addItem(QStringLiteral("ISO 4014 (altıgen baş, kısmi diş)"));
    stdCombo->addItem(QStringLiteral("ISO 4017 (altıgen baş, tam diş)"));
    stdCombo->setCurrentText(QString::fromStdString(current.boltStandard));
    bltForm->addRow(QStringLiteral("Bulon standardı:"), stdCombo);

    // Tolerans = delik çapı − bulon çapı (Tekla Tolerance). Delik çapına yazar.
    auto* tolSpin = new QDoubleSpinBox(bltPage);
    tolSpin->setRange(0.0, 20.0);
    tolSpin->setDecimals(1);
    tolSpin->setValue(current.holeDiameter - current.boltDiameter);
    tolSpin->setSuffix(QStringLiteral(" mm"));
    bltForm->addRow(QStringLiteral("Tolerans (delik − bulon):"), tolSpin);
    QObject::connect(tolSpin, &QDoubleSpinBox::textChanged,
                     [diaCombo, holeSpin, tolSpin](const QString&) {
                         holeSpin->setValue(diaCombo->currentData().toDouble() +
                                            tolSpin->value());
                     });

    auto* threadChk = new QCheckBox(QStringLiteral("Diş bulonlu parçada"), bltPage);
    threadChk->setChecked(current.threadInMat);
    bltForm->addRow(QStringLiteral("Thread in mat:"), threadChk);

    auto* siteCombo = new QComboBox(bltPage);
    siteCombo->addItem(QStringLiteral("Site"), 0);
    siteCombo->addItem(QStringLiteral("Workshop"), 1);
    siteCombo->setCurrentIndex(current.siteWorkshop == 1 ? 1 : 0);
    bltForm->addRow(QStringLiteral("Site / Workshop:"), siteCombo);

    auto* cutCombo = new QComboBox(bltPage);
    cutCombo->addItem(QStringLiteral("Tek flanş"), 0);
    cutCombo->addItem(QStringLiteral("Çift flanş (kolon boyunca)"), 1);
    cutCombo->setCurrentIndex(current.boltCutLengthMode == 1 ? 1 : 0);
    bltForm->addRow(QStringLiteral("Kesim derinliği (cut length):"), cutCombo);

    auto* lenIncSpin = new QDoubleSpinBox(bltPage);
    lenIncSpin->setRange(0.0, 200.0);
    lenIncSpin->setDecimals(1);
    lenIncSpin->setValue(current.boltLengthIncrease);
    lenIncSpin->setSuffix(QStringLiteral(" mm"));
    bltForm->addRow(QStringLiteral("Bulon boy artışı:"), lenIncSpin);

    auto* dirCombo = new QComboBox(bltPage);
    dirCombo->addItem(QStringLiteral("1 — baş kolonda"), 1);
    dirCombo->addItem(QStringLiteral("2 — baş kirişte"), 2);
    dirCombo->setCurrentIndex(current.boltDirection == 2 ? 1 : 0);
    bltForm->addRow(QStringLiteral("Bulon yönü (bolting direction):"), dirCombo);

    auto* commentEdit = new QLineEdit(bltPage);
    commentEdit->setText(QString::fromStdString(current.boltComment));
    bltForm->addRow(QStringLiteral("Yorum:"), commentEdit);

    tabs->addTab(picPage, QStringLiteral("Resim"));
    tabs->addTab(pltPage, QStringLiteral("Levha"));
    tabs->addTab(bltPage, QStringLiteral("Bulonlar"));
    root->addWidget(tabs);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    root->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return false;

    out = current;
    out.plateExtra = extraSpin->value();
    out.upperEdgeDistance = upperEdgeSpin->value();
    out.lowerEdgeDistance = lowerEdgeSpin->value();
    out.plateWidthOverride = wOvrSpin->value();
    out.plateHeightOverride = hOvrSpin->value();
    out.gap = gapSpin->value();
    out.plateThickness = thickSpin->value();
    out.plateMaterial = matEdit->text().trimmed().toStdString();
    out.plateName = nameEdit->text().trimmed().toStdString();
    out.plateFinish = finEdit->text().trimmed().toStdString();
    out.boltDiameter = diaCombo->currentData().toDouble();
    out.boltGrade = gradeCombo->currentText().toStdString();
    out.holeDiameter = holeSpin->value();
    out.boltCountX = countXSpin->value();
    out.boltCountY = countYSpin->value();
    out.boltEdge = edgeSpin->value();
    out.boltAlignH = alignHCombo->currentData().toInt();
    out.boltAlignV = alignVCombo->currentData().toInt();
    out.boltOffsetH = offHSpin->value();
    out.boltOffsetV = offVSpin->value();
    out.boltSpacingX = spacingXSpin->value();
    out.boltSpacingY = spacingYSpin->value();
    out.boltSpacingXs.clear();
    for (const auto& t : varSpXEdit->text().split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        bool ok = false;
        const double v = t.trimmed().toDouble(&ok);
        if (ok) out.boltSpacingXs.push_back(v);
    }
    out.boltSpacingYs.clear();
    for (const auto& t : varSpYEdit->text().split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        bool ok = false;
        const double v = t.trimmed().toDouble(&ok);
        if (ok) out.boltSpacingYs.push_back(v);
    }
    out.deletedBolts.clear();
    for (const auto& t : delEdit->text().split(QLatin1Char(','))) {
        bool ok = false;
        const int n = t.trimmed().toInt(&ok);
        if (ok && n >= 1) out.deletedBolts.push_back(n);
    }
    out.hasHead = headChk->isChecked();
    out.hasNut = nutChk->isChecked();
    out.hasWasher = washChk->isChecked();
    out.boltStandard = stdCombo->currentText().toStdString();
    out.threadInMat = threadChk->isChecked();
    out.siteWorkshop = siteCombo->currentData().toInt();
    out.boltCutLengthMode = cutCombo->currentData().toInt();
    out.boltLengthIncrease = lenIncSpin->value();
    out.boltDirection = dirCombo->currentData().toInt();
    out.boltComment = commentEdit->text().toStdString();
    return true;
}

// UNIVERSAL PARAMETRIK COMPONENT parametre diyalogu (Fin Plate vb.).
// Parametre semasi registry'den gelir (tip-agnostik): yeni bir component tipi
// eklemek icin burada degisiklik GEREKMEZ. OK -> setSelectedComponentParams,
// yani mevcut ComponentMaterializer::recompute yolu (undo'lu, tek kayit).
// MM-7 item 2: generic uretim CHECK ihlaliyle reddedildiginde acilan diyalog.
// Amac: ret SESSIZ kalmasin — ayni checks[] tablosu kirmizi satirlarla gorunur,
// OK kapali kalir; kullanici degeri duzeltince onizleme yesile doner ve OK acilir.
// Geometri komut yolu ile AYNI kanonik girdiden (componentInputForParts) kurulur.
bool QtMainWindow::openRejectedComponentDialog(const std::wstring& typeId,
                                               const std::vector<std::size_t>& parts,
                                               const std::vector<mm::CompParam>& params) {
    const mm::ComponentType* type = mm::ComponentRegistry::instance().findType(typeId);
    if (!type) return false;
    const auto* def = mm::ComponentDialogRegistry::instance().find(typeId);
    if (!def) return false;  // diyalog tanimi yok: yalniz uyari kaldi (yine fail-loud)
    auto input = app_.componentInputForParts(parts);
    if (!input) return false;

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Kontrol ihlali — ") +
                       QString::fromStdWString(type->displayName));
    dlg.setMinimumSize(900, 620);
    auto* root = new QVBoxLayout(&dlg);
    auto* widget = new mm::ComponentDialogWidget(*def, params, &dlg);
    widget->setPreviewInput(*input);
    root->addWidget(widget);
    root->addWidget(widget->createButtonBar(&dlg));
    if (dlg.exec() != QDialog::Accepted) return false;

    auto out = widget->resultParams();
    // Kaynak tablosu ekstralari (varsa) — applyComponentFromParts ile ayni sozlesme.
    bool anyWeld = false;
    double weldSize = 5.0;
    for (const auto& r : widget->resultWeldRows())
        if (r.enabled) { anyWeld = true; weldSize = r.size; break; }
    out.push_back(mm::CompParam{L"createWelds", anyWeld});
    out.push_back(mm::CompParam{L"weldSize", weldSize});
    app_.applyComponentFromParts(typeId, parts, out);
    return true;
}

bool QtMainWindow::openComponentParamsDialog(const mm::ComponentInstanceRecord& rec) {
    const mm::ComponentType* type = mm::ComponentRegistry::instance().findType(rec.typeId);
    if (!type) return false;

    // Şematik parametre editörü: registry'de diyalog tanımı varsa (fin_plate vb.)
    // Tekla-tarzi sol çizim + sağ gruplanmış editörler + çift yönlü hotspot vurgusu.
    if (const auto* def = mm::ComponentDialogRegistry::instance().find(rec.typeId)) {
        // TEKLA (sekmeli) pencere MODELESS: pencere acikken modelde baska baglantilar
        // secilebilir. Apply/Modify/Get/Create calisir:
        //   Apply  : pencere degerlerini duzenlenen baglantiya uygular (acik kalir)
        //   Modify : degerleri SECILI tum ayni tip baglantilara uygular
        //   Get    : secili baglantinin degerlerini pencereye alir
        //   Create : degerleri yeni baglanti icin saklar, yerlestirme komutunu baslatir
        //   OK     : duzenlenen baglantiya uygular ve kapatir
        if (def->schema.useTabs) {
            struct ModelessHandle {
                QPointer<QDialog> dlg;
                std::function<void(const mm::ComponentInstanceRecord&)> load;
            };
            static std::map<std::wstring, ModelessHandle> openDialogs;
            if (auto it = openDialogs.find(rec.typeId);
                it != openDialogs.end() && !it->second.dlg.isNull()) {
                // Ayni tipte pencere zaten acik: tekrar acma, bu baglantiyi yukle.
                it->second.load(rec);
                it->second.dlg->show();
                it->second.dlg->raise();
                it->second.dlg->activateWindow();
                return true;
            }
            auto* dlg = new QDialog(this);
            dlg->setAttribute(Qt::WA_DeleteOnClose);
            dlg->setModal(false);
            dlg->setWindowFlag(Qt::Tool, true);  // ana pencerenin uzerinde kalir
            auto* root = new QVBoxLayout(dlg);
            auto* widget = new mm::ComponentDialogWidget(*def, rec.params, dlg);
            widget->setPresetStore(&componentPresetStore(), persistComponentPresets);
            // ST-4 (GUI-1): 3B onizleme girdisi HER TIP icin (paket tipleri dahil).
            // Onceden yalniz tekla_haunch_40 dalinda veriliyordu; paketten yuklenen
            // tipler onizlemesiz/eski 2B formla aciliyordu.
            if(auto source=app_.componentPreviewInput(rec.id))
                widget->setPreviewInput(*source);
            dlg->resize(1140,720);
            root->addWidget(widget);
            const QString baseTitle = QString::fromStdWString(type->displayName);
            auto curId = std::make_shared<mm::EntityId>(rec.id);
            const std::wstring typeId = rec.typeId;
            const auto retitle = [dlg, baseTitle, curId]() {
                dlg->setWindowTitle(baseTitle + QStringLiteral(" — #") +
                                    QString::number(static_cast<qulonglong>(*curId)));
            };
            retitle();

            // Pencere degerleri + kaynak tablosu ekstralari (createWelds/weldSize).
            const auto collect = [widget]() {
                auto params = widget->resultParams();
                bool anyWeld = false;
                double weldSize = 5.0;
                for (const auto& r : widget->resultWeldRows())
                    if (r.enabled) { anyWeld = true; weldSize = r.size; break; }
                params.push_back(mm::CompParam{L"createWelds", anyWeld});
                params.push_back(mm::CompParam{L"weldSize", weldSize});
                return params;
            };
            const auto say = [this](const QString& m) { statusBar()->showMessage(m, 5000); };

            mm::ComponentDialogWidget::ButtonActions act;
            act.apply = [this, curId, collect, say]() {
                say(app_.setSelectedComponentParams(*curId, collect())
                        ? QStringLiteral("Uygulandı")
                        : QStringLiteral("Uygulanamadı (geometri üretilemedi)"));
            };
            act.modify = [this, typeId, collect, say]() {
                const auto targets = app_.selectedComponentInstances(typeId);
                if (targets.empty()) {
                    say(QStringLiteral("Modify: modelde aynı tipte seçili bağlantı yok"));
                    return;
                }
                const auto params = collect();
                int ok = 0;
                for (const auto& t : targets)
                    if (app_.setSelectedComponentParams(t.id, params)) ++ok;
                say(QStringLiteral("Modify: %1/%2 bağlantı güncellendi")
                        .arg(ok).arg(static_cast<int>(targets.size())));
            };
            act.get = [this, typeId, widget, curId, retitle, say]() {
                const auto targets = app_.selectedComponentInstances(typeId);
                if (targets.empty()) {
                    say(QStringLiteral("Get: modelde aynı tipte seçili bağlantı yok"));
                    return;
                }
                widget->setParams(targets.front().params);
                if(auto source=app_.componentPreviewInput(targets.front().id))
                    widget->setPreviewInput(*source);
                *curId = targets.front().id;
                retitle();
                say(QStringLiteral("Get: bağlantı #%1 değerleri alındı")
                        .arg(static_cast<qulonglong>(targets.front().id)));
            };
            act.create = [this, typeId, collect]() {
                // Yeni baglanti: pencere ACIK kalir; kullanici ana + ikincil parcayi secer.
                app_.setPendingComponentParams(collect());
                app_.startComponentCommand(typeId);
            };
            root->addWidget(widget->createButtonBar(dlg, act));
            // OK = duzenlenen baglantiya uygula + kapat; Cancel = kapat (bar bagladi).
            QObject::connect(dlg, &QDialog::accepted, this, [this, curId, collect]() {
                app_.setSelectedComponentParams(*curId, collect());
            });
            // Disaridan (cift tik) gelen baglantiyi pencereye yukle.
            openDialogs[typeId] = ModelessHandle{
                QPointer<QDialog>(dlg),
                [this, widget, curId, retitle](const mm::ComponentInstanceRecord& r) {
                    widget->setParams(r.params);
                    if(auto source=app_.componentPreviewInput(r.id))
                        widget->setPreviewInput(*source);
                    *curId = r.id;
                    retitle();
                }};
            dlg->resize(dlg->sizeHint().expandedTo(QSize(760, 560)));
            dlg->show();
            return true;
        }

        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Bileşen Özellikleri — ") +
                           QString::fromStdWString(type->displayName));
        dlg.setMinimumSize(760, 560);
        auto* root = new QVBoxLayout(&dlg);
        auto* widget = new mm::ComponentDialogWidget(*def, rec.params, &dlg);
        widget->setPresetStore(&componentPresetStore(), persistComponentPresets);
        root->addWidget(widget);
        if (def->schema.useTabs) {
            // Tekla duzeni: OK Apply Modify Get [x/o] Cancel .... Create
            root->addWidget(widget->createButtonBar(&dlg));
            dlg.setWindowTitle(QString::fromStdWString(type->displayName));
            // Tekla sekmeleri sabit boyutlu (ekran goruntusu): diyalog icerige gore.
            dlg.resize(dlg.sizeHint().expandedTo(QSize(760, 560)));
        } else {
            auto* buttons = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            root->addWidget(buttons);
        }
        if (dlg.exec() != QDialog::Accepted) return false;
        auto params = widget->resultParams();
        // Kaynak tablosu -> generator: en az bir satir aciksa createWelds=true,
        // ilk acik satirin olcusu weldSize olur. Bunlar semada YOK (ekstra
        // parametre) — alignParamsToSpecs bilinmeyen parametreleri KORUR, generator
        // paramAsBool/paramAsDouble ile okur. Boylece "diyalogda kaynaklar acik"
        // durumu baglantinin gercek kaynak uretmesine dogrudan baglanir.
        const auto weldRows = widget->resultWeldRows();
        bool anyWeld = false;
        double weldSize = 5.0;
        for (const auto& r : weldRows)
            if (r.enabled) { anyWeld = true; weldSize = r.size; break; }
        params.push_back(mm::CompParam{L"createWelds", anyWeld});
        params.push_back(mm::CompParam{L"weldSize", weldSize});
        return app_.setSelectedComponentParams(rec.id, params);
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Bileşen Özellikleri — ") +
                       QString::fromStdWString(type->displayName));
    dlg.setMinimumWidth(420);

    auto* root = new QVBoxLayout(&dlg);
    // ST-4 GUI (1/2): sekmeli olmayan (groups tabanli) diyaloglarda da 3B canli
    // onizleme gosterilir. Girdi: modeldeki gercek instance; yoksa paketin
    // temsili girdisi (manifest.previewInput / tests ilk input).
    mm::ComponentLivePreviewWidget* legacyPreview = nullptr;
    {
        // NOT: bu dal, diyalog tanimi OLMAYAN tipler icin de calisir; `def`
        // yukaridaki if-blok kapsamindadir ve burada YOKTUR. Tanimi burada
        // yeniden ara ve NULL kontrolu yap (ST-4 derleme duzeltmesi).
        const mm::ComponentDialogDefinition* legacyDef =
            mm::ComponentDialogRegistry::instance().find(rec.typeId);
        legacyPreview = new mm::ComponentLivePreviewWidget(&dlg);
        legacyPreview->setTypeId(rec.typeId);
        if (legacyDef) legacyPreview->setPreviewDefinition(legacyDef->schema.preview);
        std::optional<mm::ComponentInput> src = app_.componentPreviewInput(rec.id);
        if (!src.has_value() && legacyDef && legacyDef->previewInput.has_value())
            src = legacyDef->previewInput;
        if (src.has_value()) legacyPreview->setInput(*src);
        legacyPreview->setParams(mm::alignParamsToSpecs(type->params, rec.params));
        legacyPreview->setMinimumHeight(240);
        root->addWidget(legacyPreview, 1);
        dlg.resize(900, 620);
    }
    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft);

    const std::vector<mm::CompParam> aligned =
        mm::alignParamsToSpecs(type->params, rec.params);

    // Her spec icin bir editor; indeksler spec indeksiyle hizali.
    std::vector<QWidget*> editors(type->params.size(), nullptr);
    for (std::size_t i = 0; i < type->params.size(); ++i) {
        const mm::CompParamSpec& spec = type->params[i];
        const mm::CompParam* stored = mm::findParam(aligned, spec.name);
        const mm::CompParamValue value = stored ? stored->value : mm::paramDefaultValue(spec);
        const QString label = QString::fromStdWString(
            spec.description.empty() ? spec.name : spec.description);

        QWidget* editor = nullptr;
        switch (spec.type) {
            case mm::CompParamType::Length:
            case mm::CompParamType::Angle: {
                auto* spin = new QDoubleSpinBox(&dlg);
                spin->setDecimals(2);
                spin->setRange(spec.hasMinDouble ? spec.minDouble : -1.0e6,
                               spec.hasMaxDouble ? spec.maxDouble : 1.0e6);
                double v = spec.defDouble;
                if (const auto* d = std::get_if<double>(&value)) v = *d;
                spin->setValue(v);
                if (!spec.unit.empty())
                    spin->setSuffix(QStringLiteral(" ") +
                                    QString::fromStdWString(spec.unit));
                editor = spin;
                break;
            }
            case mm::CompParamType::Integer: {
                auto* spin = new QSpinBox(&dlg);
                spin->setRange(spec.hasMinInt ? spec.minInt : -1000000,
                               spec.hasMaxInt ? spec.maxInt : 1000000);
                int v = spec.defInt;
                if (const auto* n = std::get_if<int>(&value)) v = *n;
                spin->setValue(v);
                editor = spin;
                break;
            }
            case mm::CompParamType::Boolean: {
                auto* box = new QCheckBox(&dlg);
                bool v = spec.defBool;
                if (const auto* b = std::get_if<bool>(&value)) v = *b;
                box->setChecked(v);
                editor = box;
                break;
            }
            case mm::CompParamType::Enum: {
                auto* combo = new QComboBox(&dlg);
                for (const auto& choice : spec.choices)
                    combo->addItem(QString::fromStdWString(choice));
                std::wstring v = spec.defString;
                if (const auto* s = std::get_if<std::wstring>(&value)) v = *s;
                const int idx = combo->findText(QString::fromStdWString(v));
                if (idx >= 0) combo->setCurrentIndex(idx);
                editor = combo;
                break;
            }
            case mm::CompParamType::String:
            case mm::CompParamType::Profile:
            case mm::CompParamType::Material: {
                auto* edit = new QLineEdit(&dlg);
                std::wstring v = spec.defString;
                if (const auto* s = std::get_if<std::wstring>(&value)) v = *s;
                edit->setText(QString::fromStdWString(v));
                editor = edit;
                break;
            }
            case mm::CompParamType::EntityRef: {
                // Varlik referanslari bu diyalogdan duzenlenmez (model secimi ister);
                // mevcut deger salt-okunur gosterilir.
                auto* edit = new QLineEdit(&dlg);
                edit->setReadOnly(true);
                unsigned long long v = 0;
                if (const auto* e = std::get_if<mm::EntityId>(&value)) v = *e;
                edit->setText(QString::number(v));
                editor = edit;
                break;
            }
        }
        editors[i] = editor;
        if (editor) form->addRow(label, editor);
    }

    if (!type->params.empty()) {
        auto* note = new QLabel(&dlg);
        note->setWordWrap(true);
        note->setStyleSheet(QStringLiteral("color: gray;"));
        note->setText(QStringLiteral(
            "Değişiklikler OK ile uygulanır ve bağlantı yeniden hesaplanır "
            "(levha, bulon ve delikler güncellenir). Tek undo adımı oluşur."));
        root->addWidget(note);
    }

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    root->addLayout(form);
    root->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) return false;

    std::vector<mm::CompParam> params;
    params.reserve(type->params.size());
    for (std::size_t i = 0; i < type->params.size(); ++i) {
        const mm::CompParamSpec& spec = type->params[i];
        QWidget* editor = editors[i];
        if (!editor || spec.type == mm::CompParamType::EntityRef) continue;
        mm::CompParamValue value{spec.defDouble};
        switch (spec.type) {
            case mm::CompParamType::Length:
            case mm::CompParamType::Angle:
                value = static_cast<QDoubleSpinBox*>(editor)->value();
                break;
            case mm::CompParamType::Integer:
                value = static_cast<QSpinBox*>(editor)->value();
                break;
            case mm::CompParamType::Boolean:
                value = static_cast<QCheckBox*>(editor)->isChecked();
                break;
            case mm::CompParamType::Enum:
                value = static_cast<QComboBox*>(editor)->currentText().toStdWString();
                break;
            default:
                value = static_cast<QLineEdit*>(editor)->text().toStdWString();
                break;
        }
        params.push_back(mm::CompParam{spec.name, value});
    }
    return app_.setSelectedComponentParams(rec.id, params);
}

void QtMainWindow::promptSaveNamedView() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("Görünümü Adlandır"),
        QStringLiteral("Görünüm adı:"), QLineEdit::Normal, QString(), &ok);
    if (!ok) return;
    const std::wstring wname = name.trimmed().toStdWString();
    if (wname.empty()) return;
    if (!app_.saveNamedView(wname)) {
        QMessageBox::warning(this, QStringLiteral("Hata"),
            QStringLiteral("Görünüm kaydedilemedi."));
        return;
    }
    app_.publishStatus(L"Görünüm kaydedildi: " + wname);
}

void QtMainWindow::promptGotoNamedView() {
    const auto names = app_.namedViewNames();
    if (names.empty()) {
        QMessageBox::information(this, QStringLiteral("Adlandırılmış Görünümler"),
            QStringLiteral("Kayıtlı görünüm yok."));
        return;
    }
    QStringList items;
    for (const auto& n : names) items << QString::fromStdWString(n);
    bool ok = false;
    const QString pick = QInputDialog::getItem(this, QStringLiteral("Görünüme Git"),
        QStringLiteral("Görünüm:"), items, 0, false, &ok);
    if (ok && !pick.isEmpty()) app_.applyNamedView(pick.toStdWString());
}

void QtMainWindow::promptDeleteNamedView() {
    const auto names = app_.namedViewNames();
    if (names.empty()) {
        QMessageBox::information(this, QStringLiteral("Adlandırılmış Görünümler"),
            QStringLiteral("Kayıtlı görünüm yok."));
        return;
    }
    QStringList items;
    for (const auto& n : names) items << QString::fromStdWString(n);
    bool ok = false;
    const QString pick = QInputDialog::getItem(this, QStringLiteral("Görünümü Sil"),
        QStringLiteral("Görünüm:"), items, 0, false, &ok);
    if (ok && !pick.isEmpty()) app_.removeNamedView(pick.toStdWString());
}

void QtMainWindow::promptWorkPlaneParallelXYZ() {
    // TEKLA "Parallel to XY(Z) plane": duzlem listesi + derinlik koordinati.
    // Derinlik = calisma duzleminin global orijinden, duzleme dik ucuncu eksen
    // boyunca mesafesi (negatif olabilir).
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Çalışma Düzlemi — XYZ Düzlemine Paralel"));
    QVBoxLayout* layout = new QVBoxLayout(&dialog);
    QComboBox* planeBox = new QComboBox(&dialog);
    planeBox->addItem(QStringLiteral("XY (üstten, normal +Z)"), 0);
    planeBox->addItem(QStringLiteral("XZ (önden, normal -Y)"), 1);
    planeBox->addItem(QStringLiteral("YZ (sağdan, normal +X)"), 2);
    layout->addWidget(new QLabel(QStringLiteral("Düzlem:"), &dialog));
    layout->addWidget(planeBox);
    layout->addWidget(new QLabel(QStringLiteral("Derinlik (mm, global orijinden):"), &dialog));
    QDoubleSpinBox* depthBox = new QDoubleSpinBox(&dialog);
    depthBox->setRange(-1.0e9, 1.0e9);
    depthBox->setDecimals(1);
    depthBox->setValue(0.0);
    depthBox->setSuffix(QStringLiteral(" mm"));
    layout->addWidget(depthBox);
    QDialogButtonBox* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    app_.setWorkPlaneParallelXYZ(planeBox->currentData().toInt(), depthBox->value());
}

void QtMainWindow::promptCreateGrid() {
    // TEKLA "Create rectangular grid": grid SPESIFIKASYONU ile olusturulur.
    // Tekla varsayilani gibi 4x4 aks + 3 kot ile baslar; property pane'de
    // degistirilip onaylanir.
    GridDefinition grid;
    grid.name = "GRID";
    grid.xCoords = parseGridCoordinateLine("0 3*6000", true);
    grid.yCoords = parseGridCoordinateLine("0 3*5000", true);
    grid.zCoords = parseGridCoordinateLine("0 3600 7200", false);
    // X ailesi HARF DUZ SIRA (en soldaki/orijin aksi = A, saga dogru artar),
    // Y ailesi SAYI (asagidan yukari). Kullanici sarti.
    grid.xLabels.clear();
    for (std::size_t i = 0; i < grid.xCoords.size(); ++i)
        grid.xLabels.push_back(gridAutoLetterLabel(i));
    grid.yLabels = parseGridLabelLine("1 2 3 4");
    grid.zLabels = parseGridLabelLine("0 3600 7200");
    if (!editGridProperties(grid, QStringLiteral("Yapı Gridi Oluştur (Tekla tarzı)"))) return;
    app_.createModelGrid(std::move(grid));
}

void QtMainWindow::promptGridManager() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Yapı Gridleri"));
    dialog.resize(560, 360);
    QVBoxLayout* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(
        QStringLiteral("Modeldeki yapı gridleri. Bir satıra çift tıklayın ya da\n"
                       "Düzenle'ye basın — Tekla'da grid çizgisine çift tıklamanın karşılığı."),
        &dialog));
    QListWidget* list = new QListWidget(&dialog);
    layout->addWidget(list, 1);

    const auto refresh = [this, list]() {
        QSignalBlocker block(list);
        list->clear();
        const auto& grids = app_.document().grids();
        for (std::size_t i = 0; i < grids.size(); ++i) {
            const GridDefinition& g = grids[i];
            QString summary = QStringLiteral("%1  —  X:%2  Y:%3  Z:%4")
                                  .arg(QString::fromStdString(g.name))
                                  .arg(g.xCoords.size())
                                  .arg(g.yCoords.size())
                                  .arg(g.zCoords.size());
            if (!g.visible) summary += QStringLiteral("  (gizli)");
            QListWidgetItem* item = new QListWidgetItem(summary, list);
            item->setData(Qt::UserRole, static_cast<int>(i));
        }
    };
    refresh();

    QHBoxLayout* buttons = new QHBoxLayout();
    QPushButton* newBtn = new QPushButton(QStringLiteral("Yeni..."), &dialog);
    QPushButton* editBtn = new QPushButton(QStringLiteral("Düzenle..."), &dialog);
    QPushButton* delBtn = new QPushButton(QStringLiteral("Sil"), &dialog);
    QPushButton* visBtn = new QPushButton(QStringLiteral("Görünürlük"), &dialog);
    buttons->addWidget(newBtn);
    buttons->addWidget(editBtn);
    buttons->addWidget(delBtn);
    buttons->addWidget(visBtn);
    buttons->addStretch(1);
    QDialogButtonBox* closeBox = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    buttons->addWidget(closeBox);
    layout->addLayout(buttons);

    const auto selectedIndex = [list]() -> std::optional<std::size_t> {
        QListWidgetItem* item = list->currentItem();
        if (!item) return std::nullopt;
        return static_cast<std::size_t>(item->data(Qt::UserRole).toInt());
    };

    QObject::connect(newBtn, &QPushButton::clicked, &dialog, [this, &refresh]() {
        promptCreateGrid();
        refresh();
    });
    const auto editSelected = [this, &selectedIndex, &refresh]() {
        const std::optional<std::size_t> index = selectedIndex();
        if (!index || *index >= app_.document().grids().size()) return;
        GridDefinition grid = app_.document().grids()[*index];
        if (grid.axes.empty() && grid.xCoords.empty() && grid.yCoords.empty()) return;
        if (!editGridProperties(grid, QStringLiteral("Yapı Gridini Düzenle"))) return;
        app_.updateModelGrid(*index, std::move(grid));
        refresh();
    };
    QObject::connect(editBtn, &QPushButton::clicked, &dialog, editSelected);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog,
                     [&editSelected](QListWidgetItem*) { editSelected(); });
    QObject::connect(delBtn, &QPushButton::clicked, &dialog, [this, &selectedIndex, &refresh]() {
        const std::optional<std::size_t> index = selectedIndex();
        if (!index) return;
        app_.removeModelGrid(*index);
        refresh();
    });
    QObject::connect(visBtn, &QPushButton::clicked, &dialog, [this, &selectedIndex, &refresh]() {
        const std::optional<std::size_t> index = selectedIndex();
        if (!index || *index >= app_.document().grids().size()) return;
        const bool visible = app_.document().grids()[*index].visible;
        app_.setModelGridVisible(*index, !visible);
        refresh();
    });
    QObject::connect(closeBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    dialog.exec();
}

bool QtMainWindow::editGridProperties(GridDefinition& grid, const QString& title) {
    // TEKLA GRID PROPERTY PANE karsiligi. Alan adlari Tekla dokumaniyla
    // birebir: Coordinates (X/Y/Z), Labels (X/Y/Z), Line extensions
    // (Left/Below - Right/Above), Origin (X/Y/Z), Magnetic grid plane,
    // Grid color, Label font size and color, Name.
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    QFormLayout* form = new QFormLayout(&dialog);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(6);

    const auto section = [&dialog, form](const QString& text) {
        QLabel* label = new QLabel(QStringLiteral("<b>%1</b>").arg(text), &dialog);
        form->addRow(label);
    };
    const auto coordText = [](const std::vector<double>& v, bool cumulative) {
        QStringList parts;
        double prev = 0.0;
        for (std::size_t i = 0; i < v.size(); ++i) {
            const double d = (cumulative && i > 0) ? v[i] - prev : v[i];
            prev = v[i];
            parts << QString::number(d);
        }
        return parts.join(QLatin1Char(' '));
    };
    const auto labelText = [](const std::vector<std::string>& v) {
        QStringList parts;
        for (const auto& s : v) parts << QString::fromStdString(s);
        return parts.join(QLatin1Char(' '));
    };

    section(QStringLiteral("Name"));
    QLineEdit* nameEdit = new QLineEdit(QString::fromStdString(grid.name), &dialog);
    form->addRow(QStringLiteral("Name:"), nameEdit);

    section(QStringLiteral("Coordinates  (X/Y artımsal, Z mutlak)"));
    QLineEdit* xEdit = new QLineEdit(coordText(grid.xCoords, true), &dialog);
    xEdit->setMinimumWidth(320);
    form->addRow(QStringLiteral("X (mm):"), xEdit);
    QLineEdit* yEdit = new QLineEdit(coordText(grid.yCoords, true), &dialog);
    form->addRow(QStringLiteral("Y (mm):"), yEdit);
    QLineEdit* zEdit = new QLineEdit(coordText(grid.zCoords, false), &dialog);
    form->addRow(QStringLiteral("Z (mm):"), zEdit);
    form->addRow(new QLabel(QStringLiteral(
        "Tekla yazımı: boşlukla ayrılmış değerler; \"2*4000\" iki tekrar demektir.\n"
        "Örnek: \"0 3*6000\" → 0, 6000, 12000, 18000."), &dialog));

    section(QStringLiteral("Labels  (boş bırakılabilir)"));
    QLineEdit* xLabEdit = new QLineEdit(labelText(grid.xLabels), &dialog);
    form->addRow(QStringLiteral("X etiketleri:"), xLabEdit);
    QLineEdit* yLabEdit = new QLineEdit(labelText(grid.yLabels), &dialog);
    form->addRow(QStringLiteral("Y etiketleri:"), yLabEdit);
    QLineEdit* zLabEdit = new QLineEdit(labelText(grid.zLabels), &dialog);
    form->addRow(QStringLiteral("Z (kot) etiketleri:"), zLabEdit);

    section(QStringLiteral("Line extensions (mm)"));
    QDoubleSpinBox* extLB = new QDoubleSpinBox(&dialog);
    extLB->setRange(-1000000.0, 1000000.0);
    extLB->setDecimals(1);
    extLB->setValue(grid.extendLeft);
    form->addRow(QStringLiteral("Left / Below:"), extLB);
    QDoubleSpinBox* extRA = new QDoubleSpinBox(&dialog);
    extRA->setRange(-1000000.0, 1000000.0);
    extRA->setDecimals(1);
    extRA->setValue(grid.extendRight);
    form->addRow(QStringLiteral("Right / Above:"), extRA);

    section(QStringLiteral("Origin (mm)"));
    QDoubleSpinBox* ox = new QDoubleSpinBox(&dialog);
    ox->setRange(-1000000.0, 1000000.0);
    ox->setDecimals(1);
    ox->setValue(grid.origin.x);
    form->addRow(QStringLiteral("X:"), ox);
    QDoubleSpinBox* oy = new QDoubleSpinBox(&dialog);
    oy->setRange(-1000000.0, 1000000.0);
    oy->setDecimals(1);
    oy->setValue(grid.origin.y);
    form->addRow(QStringLiteral("Y:"), oy);
    QDoubleSpinBox* oz = new QDoubleSpinBox(&dialog);
    oz->setRange(-1000000.0, 1000000.0);
    oz->setDecimals(1);
    oz->setValue(grid.origin.z);
    form->addRow(QStringLiteral("Z:"), oz);

    section(QStringLiteral("Appearance"));
    QCheckBox* magneticCheck = new QCheckBox(QStringLiteral("Magnetic grid plane"), &dialog);
    magneticCheck->setChecked(grid.magnetic);
    form->addRow(magneticCheck);
    QCheckBox* visibleCheck = new QCheckBox(QStringLiteral("Görünür"), &dialog);
    visibleCheck->setChecked(grid.visible);
    form->addRow(visibleCheck);

    unsigned int axisColor = grid.color;
    unsigned int labelColor = grid.labelColor;
    QPushButton* colorBtn = new QPushButton(&dialog);
    colorBtn->setStyleSheet(QStringLiteral("background-color:#%1;")
                                .arg(axisColor & 0xFFFFFFu, 6, 16, QLatin1Char('0')));
    form->addRow(QStringLiteral("Grid color:"), colorBtn);
    QObject::connect(colorBtn, &QPushButton::clicked, &dialog, [&dialog, &axisColor, colorBtn]() {
        const QColor c = QColorDialog::getColor(
            QColor(static_cast<int>((axisColor >> 16) & 0xFFu),
                   static_cast<int>((axisColor >> 8) & 0xFFu),
                   static_cast<int>(axisColor & 0xFFu)),
            &dialog, QStringLiteral("Grid color"));
        if (!c.isValid()) return;
        axisColor = static_cast<unsigned int>((c.red() << 16) | (c.green() << 8) | c.blue());
        colorBtn->setStyleSheet(QStringLiteral("background-color:#%1;")
                                    .arg(axisColor & 0xFFFFFFu, 6, 16, QLatin1Char('0')));
    });
    QSpinBox* fontSpin = new QSpinBox(&dialog);
    fontSpin->setRange(6, 72);
    fontSpin->setValue(grid.labelFontSize);
    form->addRow(QStringLiteral("Label font size (px):"), fontSpin);
    QPushButton* labelColorBtn = new QPushButton(&dialog);
    labelColorBtn->setStyleSheet(QStringLiteral("background-color:#%1;")
                                     .arg(labelColor & 0xFFFFFFu, 6, 16, QLatin1Char('0')));
    form->addRow(QStringLiteral("Label color:"), labelColorBtn);
    QObject::connect(labelColorBtn, &QPushButton::clicked, &dialog,
                     [&dialog, &labelColor, labelColorBtn]() {
        const QColor c = QColorDialog::getColor(
            QColor(static_cast<int>((labelColor >> 16) & 0xFFu),
                   static_cast<int>((labelColor >> 8) & 0xFFu),
                   static_cast<int>(labelColor & 0xFFu)),
            &dialog, QStringLiteral("Label color"));
        if (!c.isValid()) return;
        labelColor = static_cast<unsigned int>((c.red() << 16) | (c.green() << 8) | c.blue());
        labelColorBtn->setStyleSheet(QStringLiteral("background-color:#%1;")
                                         .arg(labelColor & 0xFFFFFFu, 6, 16, QLatin1Char('0')));
    });

    QDialogButtonBox* box = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(box);
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) return false;

    grid.name = nameEdit->text().trimmed().toStdString();
    grid.xCoords = parseGridCoordinateLine(xEdit->text().toStdString(), true);
    grid.yCoords = parseGridCoordinateLine(yEdit->text().toStdString(), true);
    grid.zCoords = parseGridCoordinateLine(zEdit->text().toStdString(), false);
    grid.xLabels = parseGridLabelLine(xLabEdit->text().toStdString());
    grid.yLabels = parseGridLabelLine(yLabEdit->text().toStdString());
    grid.zLabels = parseGridLabelLine(zLabEdit->text().toStdString());
    grid.extendLeft = extLB->value();
    grid.extendRight = extRA->value();
    grid.extendBelow = extLB->value();
    grid.extendAbove = extRA->value();
    grid.origin = Vec3{ox->value(), oy->value(), oz->value()};
    grid.magnetic = magneticCheck->isChecked();
    grid.visible = visibleCheck->isChecked();
    grid.color = axisColor;
    grid.labelColor = labelColor;
    grid.labelFontSize = fontSpin->value();
    return true;
}

void QtMainWindow::createToolbar() {
    QToolBar* ribbon = addToolBar("Ribbon");
    ribbon->setMovable(false);
    ribbon->setStyleSheet(
        "QToolBar { background: #2B2B30; border: none; spacing: 2px; }"
        "QTabWidget::pane { border: none; }"
        "QTabBar::tab { background: #1E1E24; color: #B8B8C0; padding: 4px 12px; }"
        "QTabBar::tab:selected { background: #2B2B30; color: #FFFFFF; }");

    // ---- SERIT (UI-2): platformdan bagimsiz RibbonWidget -------------------
    // Sekmeler/gruplar/dugmeler ve hizli arama TEK KAYNAKTAN (komut katalogu)
    // cizilir. Eski QTabWidget + elle dugme dongusu ve Quick Launch listesi
    // KALDIRILDI: komut artik yalniz kayitta tanimli.
    ribbon_ = new RibbonWidget(ribbon);
    ribbon_->setMenu(appMenu_);
    ribbon_->setQuickAccess({"file.save", "edit.undo", "edit.redo"});
    ribbon_->setHost(this);  // setCatalog'tan ONCE: dinamik menuler (Katalog) dolar
    ribbon_->setCatalog(commandCatalog_);
    {
        QWidget* holder = new QWidget(ribbon);
        auto* holderLayout = new QVBoxLayout(holder);
        holderLayout->setContentsMargins(0, 0, 0, 0);
        holderLayout->setSpacing(0);
        holderLayout->addWidget(ribbon_);
        holder->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        ribbon->addWidget(holder);
    }

    // Snap toggle with right-click context menu for snap modes
    QPushButton* snapBtn = new QPushButton("\xF0\x9F\x94\xB2 Snap", ribbon);
    snapBtn->setCheckable(true);
    snapBtn->setChecked(app_.snapEnabled());
    snapBtn->setFixedSize(65, 28);
    snapBtn->setStyleSheet("QPushButton { font-size: 8pt; }");
    snapBtn->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(snapBtn, &QPushButton::clicked, this, [this, snapBtn]() {
        app_.setSnapEnabled(snapBtn->isChecked());
    });
    QObject::connect(snapBtn, &QPushButton::customContextMenuRequested, this, [this, snapBtn](const QPoint& pos) {
        QMenu menu(snapBtn);
        QAction* gridAct = menu.addAction("Grid Snap");
        gridAct->setCheckable(true);
        gridAct->setChecked(app_.gridSnapEnabled());
        QObject::connect(gridAct, &QAction::triggered, this, [this, gridAct]() {
            app_.setGridSnapEnabled(gridAct->isChecked());
        });
        menu.addSeparator();
        const auto& mask = app_.enabledSnapTypes();
        auto addSnapItem = [&](const QString& label, SnapType type) {
            QAction* act = menu.addAction(label);
            act->setCheckable(true);
            std::size_t idx = static_cast<std::size_t>(type);
            act->setChecked(idx < mask.size() && mask[idx]);
            QObject::connect(act, &QAction::triggered, this, [this, type]() { app_.toggleSnapType(type); });
        };
        // UI-6a SNAP TEKILLESTIRME: tek kaynak listeden beslenir — Qt menusu ile
        // Win32 onay kutusu paneli AYNI 15 turu gosterir (17 tipin tamami tek durum).
        for (const SnapChoice& choice : app_.snapTypeChoices())
            addSnapItem(QString::fromWCharArray(choice.label), choice.type);
        menu.exec(snapBtn->mapToGlobal(pos));
    });
    ribbon->addWidget(snapBtn);

    // Ortho toggle
    QPushButton* orthoBtn = new QPushButton("\xE2\x8A\xA5 Ortho", ribbon);
    orthoBtn->setCheckable(true);
    orthoBtn->setChecked(app_.orthoEnabled());
    orthoBtn->setFixedSize(70, 28);
    orthoBtn->setStyleSheet("QPushButton { font-size: 8pt; }");
    QObject::connect(orthoBtn, &QPushButton::clicked, this, [this, orthoBtn]() {
        app_.setOrthoEnabled(orthoBtn->isChecked());
    });
    ribbon->addWidget(orthoBtn);

    // PART / ASSEMBLY secim modu (Phase W2): birbirini dislayan iki checkable
    // dugme. Part = yalniz tiklanan parca; Assembly = tiklanan parcanin tum
    // assembly uyeleri (main + secondary + levhalar + weld'ler) birlikte secilir.
    QPushButton* partBtn = new QPushButton(QStringLiteral("Parça"), ribbon);
    partBtn->setCheckable(true);
    partBtn->setChecked(app_.selectionMode() == mm::Application::SelectionMode::Part);
    partBtn->setFixedSize(56, 28);
    partBtn->setToolTip(QStringLiteral("Select Part: yalnız tıklanan parça seçilir"));
    partBtn->setStyleSheet(QStringLiteral("QPushButton { font-size: 8pt; }"));
    QPushButton* asmBtn = new QPushButton(QStringLiteral("Assembly"), ribbon);
    asmBtn->setCheckable(true);
    asmBtn->setChecked(app_.selectionMode() == mm::Application::SelectionMode::Assembly);
    asmBtn->setFixedSize(74, 28);
    asmBtn->setToolTip(QStringLiteral("Select Assembly: tıklanan parçanın tüm üyeleri seçilir"));
    asmBtn->setStyleSheet(QStringLiteral("QPushButton { font-size: 8pt; }"));
    QObject::connect(partBtn, &QPushButton::clicked, this, [this, partBtn, asmBtn]() {
        asmBtn->setChecked(false);
        partBtn->setChecked(true);
        app_.setSelectionMode(mm::Application::SelectionMode::Part);
    });
    QObject::connect(asmBtn, &QPushButton::clicked, this, [this, partBtn, asmBtn]() {
        partBtn->setChecked(false);
        asmBtn->setChecked(true);
        app_.setSelectionMode(mm::Application::SelectionMode::Assembly);
    });
    ribbon->addWidget(partBtn);
    ribbon->addWidget(asmBtn);

    // Color palette button
    QPushButton* colorBtn = new QPushButton("\xF0\x9F\x8E\xA8", ribbon);
    colorBtn->setFixedSize(36, 28);
    colorBtn->setToolTip("Renk seç");
    colorBtn->setStyleSheet("QPushButton { font-size: 10pt; }");
    QObject::connect(colorBtn, &QPushButton::clicked, this, [this, colorBtn]() {
        QColor color = QColorDialog::getColor(Qt::white, this, "Renk Seç");
        if (color.isValid()) {
            // Map selected RGB to closest palette entry
            const auto& palette = Application::colorPalette();
            int bestIdx = 0;
            int bestDist = 0x7FFFFFFF;
            for (std::size_t i = 0; i < palette.size(); ++i) {
                if (!palette[i].second) continue; // ByLayer
                uint32_t c = *palette[i].second;
                int dr = static_cast<int>((c >> 16) & 0xFF) - color.red();
                int dg = static_cast<int>((c >>  8) & 0xFF) - color.green();
                int db = static_cast<int>((c >>  0) & 0xFF) - color.blue();
                int dist = dr * dr + dg * dg + db * db;
                if (dist < bestDist) { bestDist = dist; bestIdx = static_cast<int>(i); }
            }
            app_.setCurrentColorChoice(bestIdx);
            QString style = QString("QPushButton { font-size: 10pt; background-color: %1; border-radius: 3px; }")
                .arg(color.name());
            colorBtn->setStyleSheet(style);
        }
    });
    ribbon->addWidget(colorBtn);

    // Line type dropdown
    QComboBox* ltypeCombo = new QComboBox(ribbon);
    ltypeCombo->setFixedWidth(110);
    ltypeCombo->addItem("\xE2\x94\x81 Continuous");
    ltypeCombo->addItem("\xE2\x95\x8C Hidden");
    ltypeCombo->addItem("\xC2\xB7 Center");
    ltypeCombo->addItem("\xE2\x94\x80 Phantom");
    ltypeCombo->addItem("\xE2\x95\x90 Dashed");
    ltypeCombo->setCurrentIndex(std::max(0, app_.currentLineTypeChoice()));
    QObject::connect(ltypeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
        this, [this](int idx) { app_.setCurrentLineTypeChoice(idx); });
    ribbon->addWidget(ltypeCombo);

    // Layer dropdown + "..." button
    QComboBox* layerCombo = new QComboBox(ribbon);
    layerCombo->setFixedWidth(100);
    {
        auto names = app_.layerNames();
        for (const auto& n : names) layerCombo->addItem(QString::fromStdString(n));
        layerCombo->setCurrentText(QString::fromStdString(app_.currentLayer()));
    }
    app_.setLayerComboWidget(layerCombo); // Qt modu: stil state uygulama uyelerinden okunur
    QObject::connect(layerCombo, QOverload<const QString&>::of(&QComboBox::currentTextChanged),
        this, [this](const QString& text) { app_.setCurrentLayer(text.toStdString()); });
    ribbon->addWidget(layerCombo);

    QPushButton* layerBtn = new QPushButton("\xE2\x8B\xAF", ribbon);
    layerBtn->setFixedSize(28, 28);
    layerBtn->setToolTip("Katman yöneticisi");
    layerBtn->setStyleSheet("QPushButton { font-size: 10pt; font-weight: bold; }");
    QObject::connect(layerBtn, &QPushButton::clicked, this, [this, layerCombo]() {
        QDialog* dlg = new QDialog(this);
        dlg->setWindowTitle("Katman Yöneticisi");
        dlg->setMinimumSize(600, 350);
        QVBoxLayout* lay = new QVBoxLayout(dlg);

        // Search bar
        QHBoxLayout* searchRow = new QHBoxLayout();
        QLabel* searchLabel = new QLabel("Ara:", dlg);
        QLineEdit* searchEdit = new QLineEdit(dlg);
        searchEdit->setPlaceholderText("Katman adı filtrele...");
        searchRow->addWidget(searchLabel);
        searchRow->addWidget(searchEdit);
        lay->addLayout(searchRow);

        // Table: Current, Name, On, Freeze, Lock, Color, Linetype
        QTableWidget* table = new QTableWidget(dlg);
        table->setColumnCount(7);
        QStringList headers;
        headers << "" << "Ad" << "Açık" << "Don" << "Kilit" << "Renk" << "Çizgi Tipi";
        table->setHorizontalHeaderLabels(headers);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::DoubleClicked);
        table->verticalHeader()->hide();

        // Populate from document layers.
        auto populateTable = [&](const QString& filter = {}) {
            const auto& layers = app_.layerProperties();
            int total = (int)layers.size();

            // Sort: current layer first, then alphabet...
            std::vector<std::pair<std::string, EntityProperties>> sorted(
                layers.begin(), layers.end());
            std::string curLayer = app_.currentLayer();
            std::sort(sorted.begin(), sorted.end(), [&](auto& a, auto& b) {
                if (a.first == curLayer) return true;
                if (b.first == curLayer) return false;
                return a.first < b.first;
            });

            table->setSortingEnabled(false);
            table->setRowCount(total);
            table->setSortingEnabled(true);

            int visible = 0;
            for (int idx = 0; idx < (int)sorted.size(); ++idx) {
                const auto& [name, props] = sorted[idx];
                QString qname = QString::fromStdString(name);
                if (!filter.isEmpty() && !qname.contains(filter, Qt::CaseInsensitive))
                    continue;
                int row = visible++;

                // Current marker
                bool isCurrent = (name == curLayer);
                auto* curItem = new QTableWidgetItem(isCurrent ? "▶" : "");
                curItem->setFlags(curItem->flags() & ~Qt::ItemIsEditable);
                table->setItem(row, 0, curItem);

                // Name
                auto* nameItem = new QTableWidgetItem(qname);
                nameItem->setData(Qt::UserRole, qname);
                table->setItem(row, 1, nameItem);

                // On
                auto* onItem = new QTableWidgetItem();
                onItem->setCheckState(props.visible ? Qt::Checked : Qt::Unchecked);
                onItem->setFlags(onItem->flags() & ~Qt::ItemIsEditable);
                table->setItem(row, 2, onItem);

                // Freeze
                auto* freezeItem = new QTableWidgetItem();
                freezeItem->setCheckState(props.frozen ? Qt::Checked : Qt::Unchecked);
                freezeItem->setFlags(freezeItem->flags() & ~Qt::ItemIsEditable);
                table->setItem(row, 3, freezeItem);

                // Lock
                auto* lockItem = new QTableWidgetItem();
                lockItem->setCheckState(props.locked ? Qt::Checked : Qt::Unchecked);
                lockItem->setFlags(lockItem->flags() & ~Qt::ItemIsEditable);
                table->setItem(row, 4, lockItem);

                // Color
                QColor color(props.effectiveColor & 0xFF, (props.effectiveColor >> 8) & 0xFF,
                             (props.effectiveColor >> 16) & 0xFF);
                auto* colorItem = new QTableWidgetItem();
                colorItem->setBackground(color);
                colorItem->setFlags(colorItem->flags() & ~Qt::ItemIsEditable);
                table->setItem(row, 5, colorItem);

                // Linetype
                auto* ltItem = new QTableWidgetItem(QString::fromStdString(props.effectiveLineType));
                ltItem->setFlags(ltItem->flags() & ~Qt::ItemIsEditable);
                table->setItem(row, 6, ltItem);
            }

            // Hide empty trailing rows
            for (int r = visible; r < table->rowCount(); ++r) {
                table->setRowHidden(r, true);
            }
            for (int r = 0; r < visible; ++r) {
                table->setRowHidden(r, false);
            }
        };
        populateTable();
        QObject::connect(searchEdit, &QLineEdit::textChanged, dlg, [&](const QString& text) {
            populateTable(text);
        });
        lay->addWidget(table);

        // Status bar
        QLabel* statusLabel = new QLabel(dlg);
        auto updateStatus = [&]() {
            auto names = app_.layerNames();
            statusLabel->setText(QString("Toplam katman: %1").arg(names.size()));
        };
        updateStatus();
        lay->addWidget(statusLabel);

        // Button row
        QHBoxLayout* btnRow = new QHBoxLayout();
        QPushButton* curBtn  = new QPushButton("▶ Aktif Yap", dlg);
        QPushButton* addBtn  = new QPushButton("+ Yeni", dlg);
        QPushButton* delBtn  = new QPushButton("✕ Sil", dlg);
        QPushButton* renBtn  = new QPushButton("✎ Ad Değiştir", dlg);
        btnRow->addWidget(curBtn);
        btnRow->addWidget(addBtn);
        btnRow->addWidget(delBtn);
        btnRow->addWidget(renBtn);
        btnRow->addStretch();

        // Activate: make selected layer current — update ▶ markers inline
        QObject::connect(curBtn, &QPushButton::clicked, dlg, [&]() {
            int r = table->currentRow();
            if (r < 0) return;
            QString name = table->item(r, 1)->text();
            app_.setCurrentLayer(name.toStdString());
            // Move ▶ marker: clear old, set new
            for (int i = 0; i < table->rowCount(); ++i) {
                auto* it = table->item(i, 0);
                if (it) it->setText(table->item(i, 1)->text() == name ? "▶" : "");
            }
        });

        // New layer — insert single row without full table rebuild
        QObject::connect(addBtn, &QPushButton::clicked, dlg, [&]() {
            // Auto-generate layer name
            auto names = app_.layerNames();
            int next = 1;
            while (true) {
                std::string candidate = "Layer_" + std::to_string(next);
                bool found = false;
                for (const auto& n : names) { if (n == candidate) { found = true; break; } }
                if (!found) break;
                next++;
            }
            std::string sname = "Layer_" + std::to_string(next);
            if (!app_.createLayer(sname)) return;

            // Get properties of the new layer
            auto props = app_.layerProperties();
            auto it = props.find(sname);
            if (it == props.end()) return;
            const auto& p = it->second;

            // Insert one row at the end
            int row = table->rowCount();
            table->setRowCount(row + 1);

            QString qname = QString::fromStdString(sname);
            bool isCurrent = (sname == app_.currentLayer());

            auto* curItem = new QTableWidgetItem(isCurrent ? "▶" : "");
            curItem->setFlags(curItem->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, 0, curItem);

            auto* nameItem = new QTableWidgetItem(qname);
            nameItem->setData(Qt::UserRole, qname);
            table->setItem(row, 1, nameItem);

            auto* onItem = new QTableWidgetItem();
            onItem->setCheckState(p.visible ? Qt::Checked : Qt::Unchecked);
            onItem->setFlags(onItem->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, 2, onItem);

            auto* freezeItem = new QTableWidgetItem();
            freezeItem->setCheckState(p.frozen ? Qt::Checked : Qt::Unchecked);
            freezeItem->setFlags(freezeItem->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, 3, freezeItem);

            auto* lockItem = new QTableWidgetItem();
            lockItem->setCheckState(p.locked ? Qt::Checked : Qt::Unchecked);
            lockItem->setFlags(lockItem->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, 4, lockItem);

            QColor color(p.effectiveColor & 0xFF, (p.effectiveColor >> 8) & 0xFF,
                         (p.effectiveColor >> 16) & 0xFF);
            auto* colorItem = new QTableWidgetItem();
            colorItem->setBackground(color);
            colorItem->setFlags(colorItem->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, 5, colorItem);

            auto* ltItem = new QTableWidgetItem(QString::fromStdString(p.effectiveLineType));
            ltItem->setFlags(ltItem->flags() & ~Qt::ItemIsEditable);
            table->setItem(row, 6, ltItem);

            updateStatus();
        });

        // Delete layer — remove row directly
        QObject::connect(delBtn, &QPushButton::clicked, dlg, [&]() {
            int r = table->currentRow();
            if (r < 0) return;
            QString name = table->item(r, 1)->text();
            if (name == "0") {
                QMessageBox::warning(dlg, "Hata", "Varsayılan katman (0) silinemez.");
                return;
            }
            if (!app_.deleteLayer(name.toStdString())) {
                QMessageBox::warning(dlg, "Hata",
                    QString("'%1' katmanı silinemedi (üzerinde nesne olabilir).").arg(name));
                return;
            }
            table->removeRow(r);
            updateStatus();
        });

        // Rename layer
        QObject::connect(renBtn, &QPushButton::clicked, dlg, [&]() {
            int r = table->currentRow();
            if (r < 0) return;
            QString oldName = table->item(r, 1)->text();
            if (oldName == "0") {
                QMessageBox::warning(dlg, "Hata", "Varsayılan katman (0) yeniden adlandırılamaz.");
                return;
            }
            bool ok = false;
            QString newName = QInputDialog::getText(dlg, "Katman Adı Değiştir",
                QString("'%1' için yeni ad:").arg(oldName),
                QLineEdit::Normal, oldName, &ok);
            if (ok && !newName.trimmed().isEmpty() && newName.trimmed() != oldName) {
                if (!app_.renameLayer(oldName.toStdString(), newName.trimmed().toStdString())) {
                    QMessageBox::warning(dlg, "Hata",
                        QString("'%1' → '%2' olarak değiştirilemedi.").arg(oldName, newName.trimmed()));
                    return;
                }
                // Update just the name cell
                auto* it = table->item(r, 1);
                if (it) it->setText(newName.trimmed());
            }
        });

        // Double-click to activate — move ▶ inline
        QObject::connect(table, &QTableWidget::cellDoubleClicked, dlg, [&](int row, int) {
            if (row < 0) return;
            QString name = table->item(row, 1)->text();
            app_.setCurrentLayer(name.toStdString());
            for (int i = 0; i < table->rowCount(); ++i) {
                auto* it = table->item(i, 0);
                if (it) it->setText(table->item(i, 1)->text() == name ? "▶" : "");
            }
        });

        lay->addLayout(btnRow);

        QDialogButtonBox* bb = new QDialogButtonBox(QDialogButtonBox::Ok, dlg);
        QObject::connect(bb, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
        QObject::connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
        lay->addWidget(bb);

        dlg->exec();
        dlg->deleteLater();

        // Defer combo sync — dialog cleanup must finish first
        QTimer::singleShot(0, this, [this, layerCombo]() {
            QString currentLayer = QString::fromStdString(app_.currentLayer());
            if (layerCombo->currentText() != currentLayer) {
                layerCombo->blockSignals(true);
                layerCombo->setCurrentText(currentLayer);
                layerCombo->blockSignals(false);
            }
        });
    });
    ribbon->addWidget(layerBtn);

    // SAG DIKEY SERIT (Tekla tarzi): Yardim / Ayarlar / Modelleme kisa erisim.
    QToolBar* sideBar = new QToolBar(QStringLiteral("Hızlı Erişim"), this);
    sideBar->setOrientation(Qt::Vertical);
    sideBar->setMovable(false);
    sideBar->setIconSize(QSize(20, 20));
    auto addSideBtn = [&](const QString& text, const QString& tip, auto action) {
        QToolButton* b = new QToolButton(sideBar);
        b->setText(text);
        b->setToolTip(tip);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setFixedSize(46, 46);
        b->setStyleSheet(QStringLiteral(
            "QToolButton { font-size: 7.5pt; color: #E8E8E8; border: none;"
            " border-radius: 3px; background: transparent; }"
            "QToolButton:hover { background: #3C3C44; }"));
        QObject::connect(b, &QToolButton::clicked, this, action);
        sideBar->addWidget(b);
    };
    addSideBtn(QStringLiteral("?"), QStringLiteral("Yardım"), [this]() {
        QMessageBox::information(this, QStringLiteral("Model Maker"),
            QStringLiteral("Model Maker — Tekla tarzı çelik yapı CAD'i."));
    });
    addSideBtn(QStringLiteral("⚙"), QStringLiteral("Ayarlar"), [this]() {
        QMessageBox::information(this, QStringLiteral("Ayarlar"),
            QStringLiteral("Ayarlar paneli henüz eklenmedi."));
    });
    addSideBtn(QStringLiteral("M"), QStringLiteral("Modelleme"), [this]() {
        if (HWND canvas = app_.activeCanvasHandle()) SetFocus(canvas);
    });
    addToolBar(Qt::RightToolBarArea, sideBar);
}

void QtMainWindow::createDockPanels() {
    // ---- OZELLIKLER PANELI (UI-3a; Tekla tarzi, daraltilabilir bolumler) ----
    // Panel kendi dosyasinda (properties_panel.cpp), platformdan bagimsiz;
    // burada yalnizca Application ile ince baglanti + 500 ms refresh var.
    QDockWidget* propsDock = new QDockWidget("Özellikler", this);
    propsPanel_ = new PropertiesPanel(propsDock);
    propsDock->setWidget(propsPanel_);
    propsDock->setMinimumWidth(250);
    addDockWidget(Qt::RightDockWidgetArea, propsDock);
    // X tusu / CmdProfileButton: profil alanina odaklan (eski ribbon combo'su
    // kalkti; tek profil alani paneldeki QLineEdit). Application'in kendi
    // Win32 CmdProfileButton yolu da ayni panele yonlendirilir.
    profileSelector_ = propsPanel_->profileEdit();
    app_.setProfilePickerCallback([this]() {
        if (propsPanel_) propsPanel_->focusProfileEdit();
    });

    // Profil/malzeme katalog normalizasyonu (buyuk/kucuk harf duyarsiz):
    // "heb240" -> "HEB240". Katalogda yoksa bos doner -> alan kirmizi,
    // uygulanmaz. Bos girdi gecerlidir (B6: Kolon/Kiris yine de profil ister,
    // Cizgi profili yok sayar).
    const auto canonicalName = [](const QStringList& catalog,
                                  const QString& text) {
        for (const QString& item : catalog)
            if (QString::compare(item, text, Qt::CaseInsensitive) == 0)
                return item;
        return QString();
    };
    QStringList profileCatalog;
    for (const auto& name : app_.profileNames())
        profileCatalog << QString::fromStdString(name);
    propsPanel_->setProfileCatalog(profileCatalog);

    // ---- UI-4: profil/malzeme secim pencereleri ("..." dugmeleri) ----
    // Katalog + boyutlar Application'dan; dialog platformdan bagimsiz,
    // Application'a dokunmaz. Uygula dugmesi pencereyi kapatmaz, panele
    // yazar (kullanici panelde UYGULA'ya basar).
    profilePickerDialog_ = new ProfilePickerDialog(this);
    profilePickerDialog_->setProfiles(app_.profiles());
    propsPanel_->onProfileBrowse = [this]() {
        profilePickerDialog_->setInitialName(propsPanel_->profileText());
        if (profilePickerDialog_->exec() != QDialog::Accepted) return QString();
        return profilePickerDialog_->selectedProfile();
    };
    connect(profilePickerDialog_, &ProfilePickerDialog::profileApplied,
            propsPanel_, [this](const QString& name) {
                propsPanel_->applyProfileFromPicker(name);
                // B-picker: secim panele yazildiginda bekleyen profil de
                // guncellenmeli — yoksa Kiriş komutu kapisinda "profil zorunlu"
                // hatasiyla reddedilir (regresyon: UI-4 oncesi bu yol yoktu).
                if (!name.isEmpty())
                    app_.setPendingProfileName(name.toStdString());
            });
    propsPanel_->validateProfile =
        [profileCatalog, canonicalName](const QString& text) {
            const QString t = text.trimmed();
            return t.isEmpty() || !canonicalName(profileCatalog, t).isEmpty();
        };
    // Malzeme katalogu (UI-4 penceresi bu listeyi yonetecek; simdilik panel
    // listesi). Buyuk/kucuk harf duyarsiz; listede yoksa uygulanmaz.
    const QStringList materialCatalog = {QStringLiteral("S235JR"),
                                         QStringLiteral("S275JR"),
                                         QStringLiteral("S355J2"),
                                         QStringLiteral("S450"),
                                         QStringLiteral("S690QL"),
                                         QStringLiteral("BETON"),
                                         QStringLiteral("DİĞER")};
    propsPanel_->setMaterialChoices(materialCatalog);
    materialPickerDialog_ = new MaterialPickerDialog(this);
    materialPickerDialog_->setMaterials(materialCatalog);
    propsPanel_->onMaterialBrowse = [this]() {
        materialPickerDialog_->setInitialName(propsPanel_->materialText());
        if (materialPickerDialog_->exec() != QDialog::Accepted)
            return QString();
        return materialPickerDialog_->selectedMaterial();
    };
    connect(materialPickerDialog_, &MaterialPickerDialog::materialApplied,
            propsPanel_, &PropertiesPanel::applyMaterialFromPicker);
    propsPanel_->validateMaterial =
        [materialCatalog, canonicalName](const QString& text) {
            const QString t = text.trimmed();
            return t.isEmpty() || !canonicalName(materialCatalog, t).isEmpty();
        };
    // Yuzey islemi: serbest metin + yaygin secenekler (modelde katalog yok).
    propsPanel_->setFinishChoices({QString(), QStringLiteral("Genel"),
                                   QStringLiteral("Boyalı"),
                                   QStringLiteral("Sıcak daldırma"),
                                   QStringLiteral("Atölye astarı")});
    // Sinif (renk kutulu acilir liste): Application renk paleti. Secim
    // aninda uygulanir (eski "Renk" satiriyla ayni yol).
    QStringList classLabels;
    QList<QColor> classColors;
    for (const auto& entry : Application::colorPalette()) {
        classLabels << (QString::fromWCharArray(entry.first) +
                        (entry.second ? QString()
                                      : QStringLiteral(" (ByLayer)")));
        classColors << (entry.second ? QColor(QRgb(*entry.second))
                                     : QColor(QStringLiteral("#5A6270")));
    }
    propsPanel_->setClassChoices(classLabels, classColors);

    // ---- Profil uygulama yolu (ENTER / tamamlama secimi / UYGULA) ----
    const auto applyProfileNow = [this, canonicalName, profileCatalog](
                                     const QString& text) {
        const QString norm = canonicalName(profileCatalog, text.trimmed());
        if (!text.trimmed().isEmpty() && norm.isEmpty()) {
            propsPanel_->setProfileValid(false);
            statusBar()->showMessage(
                QStringLiteral("Profil katalogda yok — uygulanmadı"), 5000);
            return;
        }
        propsPanel_->setProfileValid(true);
        const std::string name = norm.toStdString();
        app_.setPendingProfileName(name);  // cizilecek kirisin profili
        if (app_.hasSelection()) app_.assignProfileToSelection(name);
        QTimer::singleShot(0, this, [this]() {
            if (HWND canvas = app_.activeCanvasHandle()) SetFocus(canvas);
        });
    };
    propsPanel_->onProfileEnter = applyProfileNow;
    const auto applyMaterialNow = [this, canonicalName, materialCatalog](
                                      const QString& text) {
        const QString norm = canonicalName(materialCatalog, text.trimmed());
        if (!text.trimmed().isEmpty() && norm.isEmpty()) {
            propsPanel_->setMaterialValid(false);
            statusBar()->showMessage(
                QStringLiteral("Malzeme listede yok — uygulanmadı"), 5000);
            return;
        }
        propsPanel_->setMaterialValid(true);
        if (!norm.isEmpty())
            app_.setSelectedEntityMaterial(norm.toStdString());
    };
    propsPanel_->onMaterialEnter = applyMaterialNow;
    propsPanel_->onClassPicked = [this](int index) {
        app_.setCurrentColorChoice(index);
    };
    propsPanel_->onLayerPicked = [this](const QString& text) {
        app_.setCurrentLayer(text.toStdString());
    };
    propsPanel_->onLineTypePicked = [this](int index) {
        app_.setCurrentLineTypeChoice(index);
    };
    // Kolon kotlari: yazilirken SONRAKI kolon yerlesimi icin saklanir
    // (setColumnProps); ENTER secili kolona uygular (eski editingFinished
    // davranisi korunur).
    propsPanel_->onColumnLevelsEdit = [this](double top, double bottom) {
        app_.setColumnProps(top, bottom,
                            propsPanel_->materialText().toStdString());
    };
    propsPanel_->onColumnLevelsEnter = [this]() {
        app_.applyColumnLevels(propsPanel_->columnTop(),
                               propsPanel_->columnBottom());
    };
    // UYGULA (A kurali): YALNIZ degisen alanlar uygulanir; ad/yuzey islemi/
    // rotasyon/kolon kotlari TEK geri alma adiminda (applySelectedEntityBatch);
    // profil/malzeme kirli kaldiysa (Enter'a basilmadı) ayni yoldan uygulanir.
    propsPanel_->onApplyClicked = [this, applyProfileNow, applyMaterialNow]() {
        if (propsPanel_->isProfileDirty())
            applyProfileNow(propsPanel_->profileText());
        if (propsPanel_->isMaterialDirty())
            applyMaterialNow(propsPanel_->materialText());
        const std::string name = propsPanel_->isNameDirty()
                                     ? propsPanel_->name().toStdString()
                                     : std::string();
        const std::string finish = propsPanel_->isFinishDirty()
                                       ? propsPanel_->finish().toStdString()
                                       : std::string();
        const double rotation = propsPanel_->rotation();
        const double top = propsPanel_->columnTop();
        const double bottom = propsPanel_->columnBottom();
        app_.applySelectedEntityBatch(
            propsPanel_->isNameDirty() ? &name : nullptr,
            propsPanel_->isFinishDirty() ? &finish : nullptr,
            propsPanel_->isRotationDirty() ? &rotation : nullptr,
            propsPanel_->isColumnDirty() ? &top : nullptr,
            propsPanel_->isColumnDirty() ? &bottom : nullptr);
        propsPanel_->clearDirtyFlags();
        QTimer::singleShot(0, this, [this]() {
            if (HWND canvas = app_.activeCanvasHandle()) SetFocus(canvas);
        });
    };
    // Kolon yerlestir: buton kolon modunu etkinlestirir; profil/malzeme
    // panelden okunur.
    propsPanel_->onColumnPlaceClicked = [this]() {
        app_.setPendingProfileName(propsPanel_->profileText().toStdString());
        app_.setColumnProps(app_.columnTopZ(), app_.columnBottomZ(),
                            propsPanel_->materialText().toStdString());
        app_.selectTool(DrawTool::Column);
    };

    // ---- MODEL AGACI (Tekla model organizer esdegeri) ----
    QDockWidget* treeDock = new QDockWidget(QStringLiteral("Model Ağacı"), this);
    treeDock->setObjectName("modelTreeDock");
    modelTreeDock_ = treeDock;  // panel.modelTree komutu bu dock'u acar/kapatir
    QWidget* treeWidget = new QWidget(treeDock);
    QVBoxLayout* treeLayout = new QVBoxLayout(treeWidget);
    treeLayout->setContentsMargins(4, 4, 4, 4);
    treeLayout->setSpacing(4);
    QLineEdit* treeSearch = new QLineEdit(treeWidget);
    treeSearch->setPlaceholderText(QStringLiteral("Ara..."));
    treeLayout->addWidget(treeSearch);
    QTreeWidget* tree = new QTreeWidget(treeWidget);
    tree->setHeaderHidden(true);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    treeLayout->addWidget(tree);
    treeDock->setWidget(treeWidget);
    treeDock->setMinimumWidth(220);
    addDockWidget(Qt::RightDockWidgetArea, treeDock);


    // Agac icerigi 500ms'de bir tazelenir (Application QObject degil, sinyal
    // yok). Yalniz sayi/filtre degisince yeniden kurulur; secim kalinligi her
    // turda guncellenir (kullanicinin yaptigi secim de yansir).
    QTimer* treeTimer = new QTimer(this);
    treeTimer->setInterval(500);
    QObject::connect(treeTimer, &QTimer::timeout, this,
        [this, tree, treeSearch]() {
            static int lastCount = -1;
            static std::size_t lastAsm = 0, lastWeld = 0;
            static QString lastFilter;
            const int count = app_.modelCount();
            const std::size_t asmCount = app_.assemblies().size();
            const std::size_t weldCount = app_.welds().size();
            const QString filter = treeSearch->text().trimmed();
            if (count != lastCount || asmCount != lastAsm || weldCount != lastWeld ||
                filter != lastFilter) {
                lastCount = count;
                lastAsm = asmCount;
                lastWeld = weldCount;
                lastFilter = filter;
                tree->clear();
                auto* topProf = new QTreeWidgetItem(tree);
                topProf->setText(0, QStringLiteral("Profiller"));
                auto* topFace = new QTreeWidgetItem(tree);
                topFace->setText(0, QStringLiteral("3DFACE"));
                auto* topNode = new QTreeWidgetItem(tree);
                topNode->setText(0, QStringLiteral("Noktalar"));
                auto* topLine = new QTreeWidgetItem(tree);
                topLine->setText(0, QStringLiteral("Çizgiler"));
                auto* topAsm = new QTreeWidgetItem(tree);
                topAsm->setText(0, QStringLiteral("Assembly'ler"));
                auto* topWeld = new QTreeWidgetItem(tree);
                topWeld->setText(0, QStringLiteral("Kaynaklar"));
                for (int i = 0; i < count; ++i) {
                    const QString cat = QString::fromStdString(app_.modelCategory(static_cast<std::size_t>(i)));
                    const QString name = QString::fromStdString(app_.modelDisplayName(static_cast<std::size_t>(i)));
                    if (!filter.isEmpty() && !name.contains(filter, Qt::CaseInsensitive)) continue;
                    QTreeWidgetItem* top =
                        (cat == QLatin1String("3DFACE")) ? topFace :
                        (cat == QLatin1String("NOKTA"))  ? topNode :
                        (cat == QLatin1String("PROFIL")) ? topProf : topLine;
                    auto* child = new QTreeWidgetItem(top);
                    child->setText(0, name);
                    child->setData(0, Qt::UserRole, i);
                    child->setData(0, Qt::UserRole + 1, QStringLiteral("part"));
                }
                // Assembly hiyerarsisi: Assembly A001 -> Ana parca + ikincil parcalar.
                const auto& asms = app_.assemblies();
                for (std::size_t ai = 0; ai < asms.size(); ++ai) {
                    const auto& a = asms[ai];
                    auto* asmNode = new QTreeWidgetItem(topAsm);
                    asmNode->setText(0, QString::fromStdWString(a.name));
                    asmNode->setData(0, Qt::UserRole, static_cast<qulonglong>(ai));
                    asmNode->setData(0, Qt::UserRole + 1, QStringLiteral("assembly"));
                    for (const mm::EntityId pid : a.parts) {
                        if (const auto mi = app_.document().indexOfEntity(pid)) {
                            auto* partNode = new QTreeWidgetItem(asmNode);
                            const bool isMain = (pid == a.mainPart);
                            partNode->setText(0, (isMain ? QStringLiteral("Ana: ") : QString()) +
                                QString::fromStdString(app_.modelDisplayName(*mi)));
                            partNode->setData(0, Qt::UserRole, static_cast<qulonglong>(*mi));
                            partNode->setData(0, Qt::UserRole + 1, QStringLiteral("part"));
                        }
                    }
                }
                // Kaynak dugumleri: W001 — Fillet 5mm Shop.
                const auto& welds = app_.welds();
                for (std::size_t wi = 0; wi < welds.size(); ++wi) {
                    const auto& w = welds[wi];
                    const QString typeName = (w.type == mm::WeldType::Fillet)
                        ? QStringLiteral("Fillet") : QStringLiteral("Butt");
                    const QString clsName = (w.weldClass == mm::WeldClass::Shop)
                        ? QStringLiteral("Shop") : QStringLiteral("Site");
                    auto* wNode = new QTreeWidgetItem(topWeld);
                    wNode->setText(0, QString::fromStdString(w.identification) +
                        QStringLiteral(" — ") + typeName + QLatin1Char(' ') +
                        QString::number(w.size) + QStringLiteral("mm ") + clsName);
                    wNode->setData(0, Qt::UserRole, static_cast<qulonglong>(wi));
                    wNode->setData(0, Qt::UserRole + 1, QStringLiteral("weld"));
                }
                topProf->setHidden(topProf->childCount() == 0);
                topFace->setHidden(topFace->childCount() == 0);
                topNode->setHidden(topNode->childCount() == 0);
                topLine->setHidden(topLine->childCount() == 0);
                topAsm->setHidden(topAsm->childCount() == 0);
                topWeld->setHidden(topWeld->childCount() == 0);
                tree->expandAll();
            }
            // Secili ogeleri kalin goster (her turda, ozyinelemeli).
            const auto& sel = app_.selectedModelIndices();
            const auto& wsel = app_.selectedWeldIndices();
            std::function<void(QTreeWidgetItem*)> applyBold = [&](QTreeWidgetItem* node) {
                const QString kind = node->data(0, Qt::UserRole + 1).toString();
                bool on = false;
                if (kind == QLatin1String("weld")) {
                    const qulonglong wi = node->data(0, Qt::UserRole).toULongLong();
                    on = std::find(wsel.begin(), wsel.end(),
                                   static_cast<std::size_t>(wi)) != wsel.end();
                } else if (kind == QLatin1String("part")) {
                    const qulonglong idx = node->data(0, Qt::UserRole).toULongLong();
                    on = std::find(sel.begin(), sel.end(),
                                   static_cast<std::size_t>(idx)) != sel.end();
                }
                bool anyChildBold = false;
                for (int c = 0; c < node->childCount(); ++c) {
                    applyBold(node->child(c));
                    anyChildBold = anyChildBold || node->child(c)->font(0).bold();
                }
                if (kind == QLatin1String("assembly")) on = anyChildBold;
                QFont f = node->font(0);
                f.setBold(on);
                node->setFont(0, f);
            };
            for (int t = 0; t < tree->topLevelItemCount(); ++t)
                applyBold(tree->topLevelItem(t));
        });
    treeTimer->start();

    QObject::connect(tree, &QTreeWidget::itemClicked, this,
        [this](QTreeWidgetItem* item, int) {
            if (!item) return;
            const QString kind = item->data(0, Qt::UserRole + 1).toString();
            if (kind == QLatin1String("assembly")) {
                const qulonglong ai = item->data(0, Qt::UserRole).toULongLong();
                const auto& asms = app_.assemblies();
                if (ai < asms.size()) {
                    std::vector<std::size_t> idxs;
                    for (const mm::EntityId pid : asms[ai].parts)
                        if (const auto mi = app_.document().indexOfEntity(pid)) idxs.push_back(*mi);
                    app_.selectModels(idxs);
                }
            } else if (kind == QLatin1String("weld")) {
                app_.selectWeld(static_cast<std::size_t>(item->data(0, Qt::UserRole).toULongLong()));
            } else if (item->data(0, Qt::UserRole).isValid()) {
                app_.selectModel(static_cast<std::size_t>(item->data(0, Qt::UserRole).toULongLong()));
            }
        });
    QObject::connect(tree, &QTreeWidget::itemDoubleClicked, this,
        [this](QTreeWidgetItem* item, int) {
            if (!item) return;
            const QString kind = item->data(0, Qt::UserRole + 1).toString();
            if (kind == QLatin1String("weld")) {
                // Kaynak dugumune cift tik: kaynak ozelliklerini acip duzenle.
                const std::size_t wi = static_cast<std::size_t>(item->data(0, Qt::UserRole).toULongLong());
                if (wi >= app_.welds().size()) return;
                const mm::Weld w = app_.welds()[wi];
                mm::WeldType type = w.type;
                double size = w.size, length = w.length;
                mm::WeldClass cls = w.weldClass;
                if (!openWeldDialog(type, size, length, cls)) return;
                app_.editWeld(wi, type, size, length, cls);
            } else if (item->data(0, Qt::UserRole).isValid()) {
                app_.focusModel(static_cast<std::size_t>(item->data(0, Qt::UserRole).toULongLong()));
            }
        });

    // Secim degisince ozellikleri tazele (500ms yoklama — Application
    // QObject degil, sinyal altyapisi yok). Panel setter'lari QSignalBlocker
    // altindadir ve secim/veri degismedikce refresh hicbir sey yapmaz; odak
    // paneldeyken kullanicinin yazdigi alanlar ezilmez.
    QTimer* refreshTimer = new QTimer(this);
    refreshTimer->setInterval(500);
    QObject::connect(refreshTimer, &QTimer::timeout, this, [this]() {
        static int lastIndex = -2;
        static QString lastProfile;
        static std::optional<std::size_t> lastWeld;
        static std::size_t lastSelSize = 0;
        const int index = app_.selectedModelIndex();
        const QString profile =
            QString::fromStdString(app_.selectedEntityProfile());
        const std::optional<std::size_t> weldIdx = app_.selectedWeldIndex();
        const std::size_t selSize = app_.selectedModelIndices().size();
        if (index == lastIndex && profile == lastProfile &&
            weldIdx == lastWeld && selSize == lastSelSize)
            return;
        lastIndex = index;
        lastProfile = profile;
        lastWeld = weldIdx;
        lastSelSize = selSize;

        const bool hasSelection = index >= 0;
        propsPanel_->setTitle(hasSelection
            ? QStringLiteral("%1 (%2 seçili)")
                  .arg(QString::fromStdString(app_.selectedEntityTypeLabel()))
                  .arg(static_cast<qulonglong>(selSize))
            : QStringLiteral("— (%1 seçili)")
                  .arg(static_cast<qulonglong>(selSize)));
        propsPanel_->setLengthLabel(hasSelection
            ? QString::fromStdString(app_.selectedEntityLengthLabel())
            : QStringLiteral("-"));

        // KAYNAK / ASSEMBLY bilgisi (Phase W2).
        QString asmInfo;
        if (weldIdx && *weldIdx < app_.welds().size()) {
            const mm::Weld& w = app_.welds()[*weldIdx];
            const QString tn = (w.type == mm::WeldType::Fillet)
                ? QStringLiteral("Fillet (Köşe)") : QStringLiteral("Butt (Alın)");
            const QString cn = (w.weldClass == mm::WeldClass::Shop)
                ? QStringLiteral("Shop (Atölye)") : QStringLiteral("Site (Şantiye)");
            asmInfo = QString::fromStdString(w.identification) + QStringLiteral(" — ") + tn +
                QStringLiteral("\nÖlçü: ") + QString::number(w.size) + QStringLiteral(" mm") +
                QStringLiteral("\nUzunluk: ") +
                (w.length > 0.0 ? QString::number(w.length) + QStringLiteral(" mm")
                                : QStringLiteral("otomatik")) +
                QStringLiteral("\nSınıf: ") + cn +
                QStringLiteral("\nGeometri: ") +
                (w.geometrySupported ? QStringLiteral("katı destekleniyor")
                                     : QStringLiteral("katı üretilmez (sembol)"));
        } else if (selSize > 0) {
            const auto& asms = app_.assemblies();
            const auto& sel = app_.selectedModelIndices();
            for (const auto& a : asms) {
                bool hit = false;
                for (const std::size_t idx : sel) {
                    if (idx >= app_.document().models().size()) continue;
                    const auto c =
                        app_.document().assemblyIdContaining(app_.document().modelId(idx));
                    if (c && *c == a.id) { hit = true; break; }
                }
                if (!hit) continue;
                std::size_t weldCount = 0;
                for (const auto& w : app_.welds())
                    if (std::find(a.parts.begin(), a.parts.end(), w.mainPart) != a.parts.end() &&
                        std::find(a.parts.begin(), a.parts.end(), w.secondaryPart) != a.parts.end())
                        ++weldCount;
                QString mainName;
                if (const auto mi = app_.document().indexOfEntity(a.mainPart))
                    mainName = QString::fromStdString(app_.modelDisplayName(*mi));
                asmInfo = QString::fromStdWString(a.name) +
                    QStringLiteral("\nAna parça: ") + (mainName.isEmpty() ? QStringLiteral("-") : mainName) +
                    QStringLiteral("\nParça sayısı: ") + QString::number(static_cast<qulonglong>(a.parts.size())) +
                    QStringLiteral("\nKaynak sayısı: ") + QString::number(static_cast<qulonglong>(weldCount));
                break;
            }
        }
        propsPanel_->setInfo(asmInfo);

        // Profil: katalog BIR KEZ kuruldu (completer). Burada yalniz
        // gosterilecek deger secilir — secim varsa nesnenin profili, yoksa
        // AKTIF (bekleyen) profil; boylece kullanicinin sectigi deger kaybolmaz.
        // KIRLI (kullanici duzenleme) iken alan EZILMEZ — 500 ms refresh'in
        // kullanicinin yazmakta oldugu metni silmesi engellenir (GT-1 t10).
        if (!propsPanel_->isProfileDirty()) {
            if (!profile.isEmpty()) propsPanel_->setProfile(profile);
            else propsPanel_->setProfile(
                QString::fromStdString(app_.pendingProfileName()));
        }

        // Katmanlar
        QStringList layers;
        for (const auto& layer : app_.layerNames())
            layers << QString::fromStdString(layer);
        propsPanel_->setLayerChoices(layers);
        propsPanel_->setLayer(QString::fromStdString(app_.selectedEntityLayer()));

        // Cizgi tipleri
        QStringList lineTypes;
        for (const auto& choice : Application::lineTypePalette())
            lineTypes << QString::fromStdString(choice);
        propsPanel_->setLineTypeChoices(lineTypes);
        propsPanel_->setLineType(
            QString::fromStdString(app_.selectedEntityLineType()));

        // Sinif = renk paleti secimi (eski "Renk" satirinin yerine).
        const int colorIndex = app_.selectedEntityColorIndex();
        propsPanel_->setClassIndex(colorIndex);

        // Malzeme / Ad / Yuzey islemi: coklu secimde bos gosterilir
        // (Application o durumda bos doner). Kirli iken ezilmez (profil gibi).
        if (!propsPanel_->isMaterialDirty())
            propsPanel_->setMaterial(
                QString::fromStdString(app_.selectedEntityMaterial()));
        propsPanel_->setName(QString::fromStdString(app_.selectedEntityName()));
        propsPanel_->setFinish(
            QString::fromStdString(app_.selectedEntityFinish()));

        // Rotasyon
        propsPanel_->setRotation(app_.selectedEntityProfileRotation());

        // Kolon kotlari: secili DUSEY profilli elemanin GERCEK ust/alt kotunu
        // goster. Secili eleman kolon degilse mevcut deger korunur: bu kutular
        // ayni zamanda SONRAKI kolon yerlesiminin varsayilanidir.
        double selectionTop = 0.0, selectionBottom = 0.0;
        if (app_.selectedEntityColumnLevels(selectionTop, selectionBottom))
            propsPanel_->setColumnLevels(selectionTop, selectionBottom);
    });
    refreshTimer->start();

    // ---- ALT SECIM CUBUGU (Tekla tarzi): secili nesne sayisi + snap/ortho ----
    QLabel* selCount = new QLabel(QStringLiteral("0 nesne seçildi"), this);
    selCount->setStyleSheet("color: #C8CCD4; padding: 0 8px;");
    QLabel* selState = new QLabel(QStringLiteral("Snap: —"), this);
    selState->setStyleSheet("color: #C8CCD4; padding: 0 8px;");
    statusBar()->addPermanentWidget(selCount);
    statusBar()->addPermanentWidget(selState);
    QTimer* selBarTimer = new QTimer(this);
    selBarTimer->setInterval(500);
    QObject::connect(selBarTimer, &QTimer::timeout, this, [this, selCount, selState]() {
        const std::size_t n = app_.selectedModelIndices().size();
        selCount->setText(n == 0 ? QStringLiteral("0 nesne seçildi")
                                 : (n == 1 ? QStringLiteral("1 nesne seçildi")
                                           : QStringLiteral("%1 nesne seçildi")
                                                 .arg(static_cast<qulonglong>(n))));
        selState->setText(QStringLiteral("Snap: %1 · Ortho: %2")
            .arg(app_.snapEnabled() ? QStringLiteral("Açık") : QStringLiteral("Kapalı"))
            .arg(app_.orthoEnabled() ? QStringLiteral("Açık") : QStringLiteral("Kapalı")));
    });
    selBarTimer->start();
}

} // namespace mm
