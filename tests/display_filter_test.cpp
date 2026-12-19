// GORUNUM AYARLARI (bos alana cift tik penceresi) — cekirdek test.
//
// DisplayFilter belge verisini DEGISTIRMEDEN tur bazli gorunurlugu
// Document::effectiveProperties().visible sonucuna yansitir:
//   - model turu siniflamasi (parca / bulon / nokta / cizgi / konstruksiyon)
//   - gizli tur -> effectiveProperties().visible == false, secilemez
//   - model ozelligi (properties().visible) DEGISMEZ
//   - filtre aktifken eklenen yeni bulon da hemen gizli
//   - clear() filtreyi korur
//
// OCC'siz, Linux'ta kosar.

#include "model_maker/document.hpp"

#include <cstdio>

using namespace mm;

static int failures = 0;
static void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}

int main() {
    Document doc;
    doc.addModel(WireframeModel::cube(100.0));                  // 0 parca
    doc.addLine({0, 0, 0}, {10, 0, 0});                         // 1 cizgi
    doc.addModel(WireframeModel::point({1, 2, 3}));             // 2 nokta
    const std::size_t cp = doc.addConstructionPlane(WorkPlane::world(), 50.0);  // 3
    const std::size_t cl = doc.addConstructionLine({0, 0, 0}, {0, 5, 0});       // 4
    const std::size_t cpt = doc.addConstructionPoint({5, 5, 5});                // 5

    check(doc.modelDisplayCategory(0) == DisplayCategory::Parts, "kup = parca");
    check(doc.modelDisplayCategory(1) == DisplayCategory::Lines, "cizgi = cizgi");
    check(doc.modelDisplayCategory(2) == DisplayCategory::Points, "nokta = nokta");
    check(doc.modelDisplayCategory(cp) == DisplayCategory::ConstructionPlanes, "kons. duzlem");
    check(doc.modelDisplayCategory(cl) == DisplayCategory::ConstructionLines, "kons. cizgi");
    check(doc.modelDisplayCategory(cpt) == DisplayCategory::Points, "kons. nokta = nokta");

    BoltGroup bg;
    bg.parts = {doc.modelId(0)};
    bg.origin = {50, 50, 10};
    bg.axis = {0, 0, 1};
    bg.params.nominalDiameter = 20.0;
    bg.params.holeDiameter = 22.0;
    doc.addBoltGroup(bg, WireframeModel::cube(10.0));
    const auto boltIndex = doc.indexOfEntity(doc.boltGroups()[0].displayEntityId);
    check(boltIndex.has_value(), "bulon display modeli var");
    check(boltIndex && doc.modelDisplayCategory(*boltIndex) == DisplayCategory::Bolts,
          "bulon display = bulon");

    // Varsayilan: hepsi gorunur.
    bool allVisible = true;
    for (std::size_t i = 0; i < doc.models().size(); ++i)
        allVisible = allVisible && doc.effectiveProperties(i).visible;
    check(allVisible, "varsayilan: tum modeller gorunur");

    // Bulon + parca gizle.
    const auto rev0 = doc.revision();
    DisplayFilter f;
    f.setVisible(DisplayCategory::Bolts, false);
    f.setVisible(DisplayCategory::Parts, false);
    check(doc.setDisplayFilter(f), "filtre degisti");
    check(!doc.setDisplayFilter(f), "ayni filtre: degisiklik yok");
    check(doc.revision() != rev0, "filtre revision'i artirir (GL batch yenilenir)");
    check(!doc.effectiveProperties(0).visible, "parca gizli");
    check(!doc.modelIsPickable(0), "gizli parca secilemez");
    check(doc.models()[0].properties().visible, "model ozelligi DEGISMEDI");
    check(boltIndex && !doc.effectiveProperties(*boltIndex).visible, "bulon gizli");
    check(doc.effectiveProperties(1).visible, "cizgi gorunur");
    check(doc.effectiveProperties(cp).visible, "kons. duzlem gorunur");

    // Filtre aktifken yeni bulon: hemen gizli olmali.
    BoltGroup bg2 = bg;
    bg2.origin = {20, 20, 10};
    doc.addBoltGroup(bg2, WireframeModel::cube(8.0));
    const auto bolt2 = doc.indexOfEntity(doc.boltGroups().back().displayEntityId);
    check(bolt2 && !doc.effectiveProperties(*bolt2).visible, "yeni bulon da gizli");

    // Yeni parca da gizli.
    doc.addModel(WireframeModel::cube(30.0));
    check(!doc.effectiveProperties(doc.models().size() - 1).visible, "yeni parca da gizli");

    // Cizgileri de gizle, parcalari geri ac.
    f.setVisible(DisplayCategory::Parts, true);
    f.setVisible(DisplayCategory::Lines, false);
    doc.setDisplayFilter(f);
    check(doc.effectiveProperties(0).visible, "parca yeniden gorunur");
    check(!doc.effectiveProperties(1).visible, "cizgi gizli");
    check(bolt2 && !doc.effectiveProperties(*bolt2).visible, "bulon hala gizli");

    // Model kendisi gizliyse filtre onu ACMAZ (filtre yalniz gizler).
    {
        WireframeModel hidden = WireframeModel::point({9, 9, 9});
        EntityProperties p = hidden.properties();
        p.visible = false;
        hidden.setProperties(p);
        doc.addModel(hidden);
        check(!doc.effectiveProperties(doc.models().size() - 1).visible,
              "model kendisi gizliyse filtre acmaz");
    }

    // Tumunu goster.
    doc.setDisplayFilter(DisplayFilter{});
    check(doc.effectiveProperties(1).visible, "tumunu goster: cizgi gorunur");
    check(bolt2 && doc.effectiveProperties(*bolt2).visible, "tumunu goster: bulon gorunur");

    // clear() filtreyi korur.
    doc.setDisplayFilter(f);
    doc.clear();
    check(!doc.displayFilter().isVisible(DisplayCategory::Bolts), "clear filtreyi korur");
    doc.addLine({0, 0, 0}, {1, 1, 1});
    check(!doc.effectiveProperties(0).visible, "clear sonrasi yeni cizgi gizli");

    if (failures) std::printf("%d FAIL\n", failures);
    else std::printf("ALL PASS\n");
    return failures ? 1 : 0;
}
