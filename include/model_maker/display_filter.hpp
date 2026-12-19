#pragma once

// GORUNUM AYARLARI (Tekla "Display" penceresi benzeri): ekranda hangi nesne
// turlerinin GORUNECEGINI belirleyen saf filtre. Bos alana cift tik ->
// "Görünüm Ayarları" penceresi bu filtreyi duzenler.
//
// Filtre BELGEYI DEGISTIRMEZ: model ozellikleri (EntityProperties::visible),
// katmanlar, kayit dosyasi aynen kalir. Yalnizca cizim + secim/hit-test
// sirasinda gizli turdeki nesneler yok sayilir (Document::effectiveProperties
// uzerinden; renderer'in tum yollari zaten bu bayragi kontrol eder).
//
// windows.h / Qt / OCC bagimliligi YOKTUR (Linux'ta test edilir).

#include <array>
#include <cstddef>

namespace mm {

enum class DisplayCategory : std::size_t {
    Parts,              // katilar: profiller, levhalar (yuzlu modeller)
    Bolts,              // bulon gruplari (display modeli)
    Welds,              // kaynak simgeleri
    Cuts,               // kesme / fitting / delik nesneleri (CutModifier)
    ComponentSymbols,   // bilesen (component) simgeleri
    Grids,              // akslar
    ConstructionPlanes, // konstruksiyon duzlemleri
    ConstructionLines,  // konstruksiyon cizgileri
    Points,             // noktalar (konstruksiyon noktalari dahil)
    Lines,              // cizgiler, polyline, daire, 3DFACE vb. 2B nesneler
    Loads,              // kiris yukleri
    Supports,           // mesnetler (dugum kisitlari)
    Count
};

inline constexpr std::size_t kDisplayCategoryCount =
    static_cast<std::size_t>(DisplayCategory::Count);

// Pencerede gosterilen satir basliklari (UTF-8), DisplayCategory sirasiyla.
inline constexpr std::array<const char*, kDisplayCategoryCount> kDisplayCategoryLabels{
    "Parçalar (profil, levha)",
    "Bulonlar",
    "Kaynaklar",
    "Kesimler, fittingler ve delikler",
    "Bileşen simgeleri",
    "Akslar",
    "Konstrüksiyon düzlemleri",
    "Konstrüksiyon çizgileri",
    "Noktalar",
    "Çizgiler ve 2B nesneler",
    "Yükler",
    "Mesnetler",
};

// Kalicilik (QSettings) anahtarlari — degistirmeyin (kayitli ayarlar bozulur).
inline constexpr std::array<const char*, kDisplayCategoryCount> kDisplayCategoryKeys{
    "parts", "bolts", "welds", "cuts", "componentSymbols", "grids",
    "constructionPlanes", "constructionLines", "points", "lines", "loads", "supports",
};

struct DisplayFilter {
    std::array<bool, kDisplayCategoryCount> visible{
        true, true, true, true, true, true, true, true, true, true, true, true};

    bool isVisible(DisplayCategory category) const noexcept {
        const auto i = static_cast<std::size_t>(category);
        return i >= kDisplayCategoryCount || visible[i];
    }
    void setVisible(DisplayCategory category, bool value) noexcept {
        const auto i = static_cast<std::size_t>(category);
        if (i < kDisplayCategoryCount) visible[i] = value;
    }
    bool allVisible() const noexcept {
        for (const bool v : visible)
            if (!v) return false;
        return true;
    }
    std::size_t hiddenCount() const noexcept {
        std::size_t n = 0;
        for (const bool v : visible)
            if (!v) ++n;
        return n;
    }
    void setAll(bool value) noexcept { visible.fill(value); }
    bool operator==(const DisplayFilter&) const = default;
};

} // namespace mm
