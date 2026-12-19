#include "model_maker/drafting.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <functional>
#include <limits>
#include <numbers>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mm {
namespace {
constexpr double epsilon = 1e-9;

double distance2D(const Vec3& a, const Vec3& b) noexcept {
    return std::hypot(a.x - b.x, a.y - b.y);
}

double dot2D(const Vec3& a, const Vec3& b) noexcept { return a.x * b.x + a.y * b.y; }

Vec3 cross3(const Vec3& u, const Vec3& v) noexcept {
    return Vec3{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
}

// Iki aile aksinin GERCEK kesisimi (yapi gridi caprazi). Gorunus duzlemi
// icinde iki aile birbirine DIK dogru parcalaridir; kesim noktasi cozulur ve
// her iki parcada da ARALIGINDA olmasi sart kosulur.
//
// NEDEN: eski formul {xa->from.x, ya->from.y, xa->from.z} idi — x bileseni
// X-ailesinden, y bileseni Y-ailesinden, z bileseni X-ailesinin BASINDAN.
// Bu YALNIZ plan (XY) duzleminde dogruydu; elevasyonda (XZ/YZ) z bileseni
// taban kotuna cekiliyordu ve kesisimler yanlis yerde olusuyordu (olculdu:
// XZ elevasyonda z=3600 kesisimi z=zBottom'a dusuyordu).
bool lineCrossing(const GridAxisLine& a, const GridAxisLine& b, Vec3& out) noexcept {
    const Vec3 dA = a.to - a.from;
    const Vec3 dB = b.to - b.from;
    const Vec3 n = cross3(dA, dB);
    const double n2 = n.x * n.x + n.y * n.y + n.z * n.z;
    if (n2 <= epsilon) return false;   // paralel/dejenere
    const Vec3 w = b.from - a.from;
    const Vec3 wxd = cross3(w, dB);
    // A.from + t*dA = kesisim  ->  t = dot((B.from-A.from) x dB, dA x dB)/|n|^2
    const double t = (wxd.x * n.x + wxd.y * n.y + wxd.z * n.z) / n2;
    if (t < 0.0 || t > 1.0) return false;
    out = a.from + dA * t;
    const double dB2 = dB.x * dB.x + dB.y * dB.y + dB.z * dB.z;
    if (dB2 <= epsilon) return false;
    const double s = ((out.x - b.from.x) * dB.x + (out.y - b.from.y) * dB.y +
                      (out.z - b.from.z) * dB.z) / dB2;
    return s >= -1e-9 && s <= 1.0 + 1e-9;
}

int priority(SnapType type) noexcept {
    switch (type) {
    case SnapType::Endpoint: return 0;
    case SnapType::Intersection: return 1;
    case SnapType::Perpendicular: return 2;
    case SnapType::Tangent: return 3;
    case SnapType::Midpoint: return 4;
    case SnapType::Center: return 5;
    case SnapType::GeometricCenter: return 6;
    case SnapType::ProfileCenter: return 6;   // merkez ailesi (GeometricCenter ile ayni oncelik)
    case SnapType::Quadrant: return 7;
    case SnapType::Node: return 8;
    case SnapType::Insertion: return 9;
    case SnapType::ApparentIntersection: return 10;
    case SnapType::Extension: return 11;
    case SnapType::Parallel: return 12;
    case SnapType::Nearest: return 13;
    default: return 100;
    }
}

struct CircleInfo { Vec3 center{}; double radius{}; };

std::optional<CircleInfo> detectCircle(const WireframeModel& model) noexcept {
    if (model.analyticCenter() && model.analyticRadius())
        return CircleInfo{*model.analyticCenter(), *model.analyticRadius()};
    const auto& vertices = model.vertices();
    if (vertices.size() < 8 || model.edges().size() != vertices.size()) return std::nullopt;
    Vec3 center{};
    for (const auto& vertex : vertices) center = center + vertex;
    center = center * (1.0 / static_cast<double>(vertices.size()));
    double radius{};
    for (const auto& vertex : vertices) radius += distance2D(vertex, center);
    radius /= static_cast<double>(vertices.size());
    if (radius <= epsilon) return std::nullopt;
    for (const auto& vertex : vertices) {
        if (std::abs(vertex.z - center.z) > radius * 1e-6 + epsilon ||
            std::abs(distance2D(vertex, center) - radius) > radius * 1e-5) return std::nullopt;
    }
    return CircleInfo{center, radius};
}

bool isClosed(const WireframeModel& model) {
    if (model.vertices().size() < 3 || model.edges().size() < 3) return false;
    std::vector<int> degree(model.vertices().size());
    for (const auto& edge : model.edges()) {
        if (edge.from >= degree.size() || edge.to >= degree.size()) return false;
        ++degree[edge.from]; ++degree[edge.to];
    }
    return std::all_of(degree.begin(), degree.end(), [](int value) { return value == 2; });
}

std::optional<Vec3> segmentIntersection(const Vec3& a, const Vec3& b,
                                        const Vec3& c, const Vec3& d) noexcept {
    const double abx = b.x - a.x, aby = b.y - a.y;
    const double cdx = d.x - c.x, cdy = d.y - c.y;
    const double denominator = abx * cdy - aby * cdx;
    if (std::abs(denominator) <= epsilon) return std::nullopt;
    const double acx = c.x - a.x, acy = c.y - a.y;
    const double t = (acx * cdy - acy * cdx) / denominator;
    const double u = (acx * aby - acy * abx) / denominator;
    if (t < -epsilon || t > 1.0 + epsilon || u < -epsilon || u > 1.0 + epsilon) return std::nullopt;
    const Vec3 first{a.x + t * abx, a.y + t * aby, a.z + t * (b.z - a.z)};
    const Vec3 second{c.x + u * cdx, c.y + u * cdy, c.z + u * (d.z - c.z)};
    if (std::abs(first.z - second.z) > 1e-7) return std::nullopt;
    return {(first + second) * 0.5};
}

// Screen-space bounding sphere of a world AABB. The view transform is an isometry
// scaled by the camera zoom, so every point of the box projects inside the circle
// (center, halfDiagonal * screenScale) around the projected box center. This is a
// conservative (superset) bound that costs a single projection instead of eight.
struct ProjectedSphere { Vec2 center{}; double screenRadius{}; };

ProjectedSphere projectedSphere(const Bounds3& bounds, const Camera& camera,
                                int viewportWidth, int viewportHeight,
                                double screenScale) noexcept {
    const double dx = bounds.maximum.x - bounds.minimum.x;
    const double dy = bounds.maximum.y - bounds.minimum.y;
    const double dz = bounds.maximum.z - bounds.minimum.z;
    const double radius = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz);
    const Vec2 center = camera.project({(bounds.minimum.x + bounds.maximum.x) * 0.5,
                                        (bounds.minimum.y + bounds.maximum.y) * 0.5,
                                        (bounds.minimum.z + bounds.maximum.z) * 0.5},
                                       viewportWidth, viewportHeight);
    return {center, radius * screenScale};
}

// Exact screen stretch bound: project() scales camera-space coordinates by
// pixelsPerUnit * zoom, and the view rotation is an isometry, so the maximum
// projected distance between any two points of a world sphere of radius r is
// exactly r * pixelsPerUnit * zoom. (Measuring via a single axis is wrong:
// e.g. the isometric view foreshortens the world X axis to ~0.816x.)
double cameraScreenScale(const Camera& camera) noexcept {
    return camera.pixelsPerUnit() * camera.zoom();
}

struct Candidate { Vec3 point{}; SnapType type{SnapType::None}; double distance{}; };
using Metric = std::function<double(const Vec3&)>;

void addCandidate(std::vector<Candidate>& candidates, const Vec3& point, SnapType type,
                  double tolerance, const Metric& metric) {
    const double distance = metric(point);
    if (std::isfinite(distance) && distance <= tolerance + epsilon)
        candidates.push_back({point, type, distance});
}

// Onceden hesaplanmis (cezali) mesafe ile aday — derinlik cezasi tasiyan
// apparent-int ciftleri icin: metric yeniden hesaplanmaz.
void addCandidateAtDistance(std::vector<Candidate>& candidates, const Vec3& point, SnapType type,
                            double tolerance, double distance) {
    if (std::isfinite(distance) && distance <= tolerance + epsilon)
        candidates.push_back({point, type, distance});
}

// 3B modda NEAREST/EXTENSION 't' parametresi ekran-uzayinda cozulur:
// cursor'un is-duzlemi unproject'i kenar uzerinden bambaşka bir yerden
// gecer (ekran ustunde kenarin tam ustunde bile) — NEAREST hic dogmazdi.
struct ScreenSpaceNearest {
    const Camera* camera{};
    int width{};
    int height{};
    Vec2 cursor{};
    // SOLID gorunumu: snap yalniz gorunur (kameraya donuk) kenarlarda.
    // Wireframe/saylam/hidden'da tum kenarlar cizilir — filtre yok.
    bool visibleEdgesOnly{};
};

std::vector<Candidate> objectCandidates(const Vec3& cursor, const Document& document,
                                        double tolerance, const Metric& metric,
                                        std::optional<Vec3> referencePoint,
                                        const std::vector<std::size_t>* candidateIndices = nullptr,
                                        const ScreenSpaceNearest* screenSpace = nullptr) {
    std::vector<Candidate> candidates;
    struct Segment { Vec3 a; Vec3 b; bool analyticCircle{}; };
    std::vector<Segment> segments;
    std::vector<std::size_t> allIndices;
    if (!candidateIndices) {
        allIndices.resize(document.models().size());
        for (std::size_t i = 0; i < allIndices.size(); ++i) allIndices[i] = i;
        candidateIndices = &allIndices;
    }
    std::size_t totalVertices{}, totalEdges{};
    for (const auto modelIndex : *candidateIndices) {
        if (!document.modelIsPickable(modelIndex)) continue;
        totalVertices += document.models()[modelIndex].vertices().size();
        totalEdges += document.models()[modelIndex].edges().size();
    }
    constexpr std::size_t candidateBudget = 20'000;
    const std::size_t vertexStride = std::max<std::size_t>(1, (totalVertices + candidateBudget - 1) /
                                                               candidateBudget);
    const std::size_t edgeStride = std::max<std::size_t>(1, (totalEdges + candidateBudget - 1) /
                                                             candidateBudget);

    // SANAL PROFIL MERKEZI icin sinir kutulari: `Document::modelBounds()`
    // ONBELLEKLI AABB'dir (spatial index ile ayni kaynak) — ikinci bir sinir
    // kutusu hesabi YAZILMAZ. Dizin model indeksiyle paraleldir.
    const auto& modelBounds = document.modelBounds();

    for (const auto modelIndex : *candidateIndices) {
        if (!document.modelIsPickable(modelIndex)) continue;
        const auto& model = document.models()[modelIndex];
        const auto circle = detectCircle(model);
        const auto& vertices = model.vertices();
        // SOLID gorunur-kenar filtresi: kenar, yalnizca bitisik yuzlerden
        // en az biri kameraya donukse aday olur. Yuz normali kameraya
        // donuk = normal * ileri yonu > 0 (view-z buyur). Kenar-yuz
        // eslesmesi ucgen index ciftleriyle (uzun kenarlar bolenleriyle).
        std::set<std::pair<std::size_t, std::size_t>> visibleEdges;
        if (screenSpace && screenSpace->visibleEdgesOnly && !model.faces().empty()) {
            // Model merkezi: yuz normalinin ISARETINI duzeltmek icin. OCC
            // tesselasyonunun normal yonu GARANTI DEGIL — olcum (IPE200, plan):
            // UST yuz -Z normalli geliyordu, yani gorunur yuz "gizli" sayilip
            // kenarlari Solid stilde eleniyordu. Normal, yuz merkezinden model
            // merkezine giden vektore gore DISA yonlendirilir (kapali kati).
            Vec3 modelCenter{};
            if (!vertices.empty()) {
                Vec3 sum{};
                for (const auto& v : vertices) sum = sum + v;
                modelCenter = sum * (1.0 / static_cast<double>(vertices.size()));
            }
            // kenar -> yuz esle (hizli hash: kenar index cifti -> ilk yuz)
            std::map<std::pair<std::size_t, std::size_t>, std::vector<const std::vector<std::size_t>*>> edgeFaces;
            for (const auto& face : model.faces()) {
                for (std::size_t fi = 0; fi < face.size(); ++fi) {
                    std::size_t va = face[fi], vb = face[(fi + 1) % face.size()];
                    if (va > vb) std::swap(va, vb);
                    edgeFaces[{va, vb}].push_back(&face);
                }
            }
            for (const auto& edge : model.edges()) {
                std::size_t va = edge.from, vb = edge.to;
                if (va > vb) std::swap(va, vb);
                const auto found = edgeFaces.find({va, vb});
                if (found == edgeFaces.end()) continue;
                for (const auto* face : found->second) {
                    if (face->size() < 3) continue;
                    const Vec3& f0 = vertices[(*face)[0]];
                    const Vec3& f1 = vertices[(*face)[1]];
                    const Vec3& f2 = vertices[(*face)[2]];
                    const Vec3 e1v{f1.x - f0.x, f1.y - f0.y, f1.z - f0.z};
                    const Vec3 e2v{f2.x - f0.x, f2.y - f0.y, f2.z - f0.z};
                    double nx = e1v.y * e2v.z - e1v.z * e2v.y;
                    double ny = e1v.z * e2v.x - e1v.x * e2v.z;
                    double nz = e1v.x * e2v.y - e1v.y * e2v.x;
                    const double nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                    if (nl < epsilon) continue;
                    nx /= nl; ny /= nl; nz /= nl;
                    // Yuz merkezi: normal bu merkezden MODEL merkezine gore
                    // DISA yonlendirilir (OCC normalleri ic/dis olabilir).
                    Vec3 faceCenter{};
                    for (const auto index : *face) faceCenter = faceCenter + vertices[index];
                    faceCenter = faceCenter * (1.0 / static_cast<double>(face->size()));
                    if (nx * (faceCenter.x - modelCenter.x) +
                        ny * (faceCenter.y - modelCenter.y) +
                        nz * (faceCenter.z - modelCenter.z) < 0.0) {
                        nx = -nx; ny = -ny; nz = -nz;
                    }
                    const Vec3 fn = screenSpace->camera->viewTransform(
                        {f0.x + nx, f0.y + ny, f0.z + nz});
                    const Vec3 f0v = screenSpace->camera->viewTransform(f0);
                    if (fn.z > f0v.z) {
                        visibleEdges.insert({va, vb});
                        break;
                    }
                }
            }
        }
        if (model.isPointEntity() && !vertices.empty())
            addCandidate(candidates, vertices.front(), SnapType::Node, tolerance, metric);
        if (!circle && !model.isPointEntity()) {
            for (std::size_t vertexIndex = 0; vertexIndex < vertices.size(); vertexIndex += vertexStride)
                addCandidate(candidates, vertices[vertexIndex], SnapType::Endpoint, tolerance, metric);
        }

        for (std::size_t edgeIndex = 0; edgeIndex < model.edges().size(); edgeIndex += edgeStride) {
            const auto& edge = model.edges()[edgeIndex];
            const Vec3& a = vertices[edge.from];
            const Vec3& b = vertices[edge.to];
            // SOLID: gorunur kenar degilse atla (endpoint/mid/near/perp yok).
            // Filtre YALNIZCA gorunurluk GERCEKTEN siniflandirilmissa uygulanir.
            // Yuz verisi olmayan model (duz cizgi, polyline, tel kafes) icin
            // visibleEdges BOS kalir; eski kosul bu durumda TUM kenarlari
            // eliyordu → varsayilan Solid stilde cizgi/ORTA-NOKTA snap'i
            // tamamen kaybolurdu. Yuz yoksa siniflandirma yapilamaz: filtreyi
            // atla (tum kenarlar aday) — Wireframe davranisi.
            if (!visibleEdges.empty()) {
                if (visibleEdges.find(std::make_pair(std::min(edge.from, edge.to),
                                                     std::max(edge.from, edge.to))) == visibleEdges.end())
                    continue;
            }
            segments.push_back({a, b, circle.has_value()});
            if (circle) continue;
            addCandidate(candidates, (a + b) * 0.5, SnapType::Midpoint, tolerance, metric);
            // 3B DOT: eski dot2D dikey (Z) kenarlarda lengthSquared=0 uretip
            // kenari tamamen atliyordu — katilarin dik kenarlarinda near/perp
            // snap olmuyordu. Perp ayagi artik gercek 3B dikme.
            const Vec3 direction = b - a;
            const double lengthSquared = direction.x * direction.x + direction.y * direction.y +
                                         direction.z * direction.z;
            if (lengthSquared <= epsilon) continue;
            const auto dot3 = [](const Vec3& u, const Vec3& v) {
                return u.x * v.x + u.y * v.y + u.z * v.z;
            };
            // NEAREST t: 3B'de ekran-uzayi izdusumu (afin — kapali formul),
            // 2B'de duzlem cursor'i zaten dogru.
            double rawT;
            if (screenSpace) {
                const Vec2 pa = screenSpace->camera->project(a, screenSpace->width, screenSpace->height);
                const Vec2 pb = screenSpace->camera->project(b, screenSpace->width, screenSpace->height);
                const double sdx = pb.x - pa.x, sdy = pb.y - pa.y;
                const double screenLen2 = sdx * sdx + sdy * sdy;
                rawT = screenLen2 > epsilon
                    ? ((screenSpace->cursor.x - pa.x) * sdx + (screenSpace->cursor.y - pa.y) * sdy) / screenLen2
                    : 0.0;
            } else {
                rawT = dot3(cursor - a, direction) / lengthSquared;
            }
            const double clampedT = std::clamp(rawT, 0.0, 1.0);
            addCandidate(candidates, a + direction * clampedT, SnapType::Nearest, tolerance, metric);
            if (rawT < 0.0 || rawT > 1.0)
                addCandidate(candidates, a + direction * rawT, SnapType::Extension, tolerance, metric);
            if (referencePoint) {
                const double perpendicularT = dot3(*referencePoint - a, direction) / lengthSquared;
                if (perpendicularT >= 0.0 && perpendicularT <= 1.0)
                    addCandidate(candidates, a + direction * perpendicularT,
                                 SnapType::Perpendicular, tolerance, metric);
                const double parallelT = dot3(cursor - *referencePoint, direction) / lengthSquared;
                addCandidate(candidates, *referencePoint + direction * parallelT,
                             SnapType::Parallel, tolerance, metric);
            }
        }

        if (circle) {
            addCandidate(candidates, circle->center, SnapType::Center, tolerance, metric);
            addCandidate(candidates, {circle->center.x + circle->radius, circle->center.y, circle->center.z},
                         SnapType::Quadrant, tolerance, metric);
            addCandidate(candidates, {circle->center.x - circle->radius, circle->center.y, circle->center.z},
                         SnapType::Quadrant, tolerance, metric);
            addCandidate(candidates, {circle->center.x, circle->center.y + circle->radius, circle->center.z},
                         SnapType::Quadrant, tolerance, metric);
            addCandidate(candidates, {circle->center.x, circle->center.y - circle->radius, circle->center.z},
                         SnapType::Quadrant, tolerance, metric);
            const Vec3 radial = cursor - circle->center;
            const double radialLength = std::hypot(radial.x, radial.y);
            if (radialLength > epsilon) {
                addCandidate(candidates,
                    {circle->center.x + radial.x * circle->radius / radialLength,
                     circle->center.y + radial.y * circle->radius / radialLength, circle->center.z},
                    SnapType::Nearest, tolerance, metric);
            }
            if (referencePoint) {
                const Vec3 base = *referencePoint - circle->center;
                const double d2 = dot2D(base, base);
                const double r2 = circle->radius * circle->radius;
                if (d2 >= r2 - epsilon && d2 > epsilon) {
                    const double root = std::sqrt(std::max(0.0, d2 - r2));
                    for (double sign : {-1.0, 1.0}) {
                        const Vec3 tangent{
                            circle->center.x + (r2 * base.x - sign * circle->radius * root * base.y) / d2,
                            circle->center.y + (r2 * base.y + sign * circle->radius * root * base.x) / d2,
                            circle->center.z};
                        addCandidate(candidates, tangent, SnapType::Tangent, tolerance, metric);
                    }
                }
            }
        } else if (vertices.size() <= 4'096 && isClosed(model)) {
            Vec3 center{};
            std::size_t centerSamples{};
            for (std::size_t vertexIndex = 0; vertexIndex < vertices.size(); vertexIndex += vertexStride) {
                center = center + vertices[vertexIndex];
                ++centerSamples;
            }
            center = center * (1.0 / static_cast<double>(centerSamples));
            addCandidate(candidates, center, SnapType::GeometricCenter, tolerance, metric);
        }

        if (const auto insertion = model.insertionPoint())
            addCandidate(candidates, *insertion, SnapType::Insertion, tolerance, metric);

        // SANAL PROFIL MERKEZI (kullanici sarti: "profilin tam merkezinde bir
        // sanal snap noktasi olustur"). Yalnizca PROFIL elemanlari icin
        // uretilir (profileName dolu) — duz cizgi/kutu/silindir etkilenmez.
        //
        // Merkez = elemanin sinir kutusunun merkezi: simetrik kesitte kesitin
        // agirlik merkezinden ve boyuna orta noktadan gecer (profil ust
        // yuzunden oturdugu icin govde asagi sarkar; AABB merkezi tam olarak
        // kesitin ortasidir). GERCEK bir kose/kenar DEGIL: bu yuzden kenar
        // gorunurluk filtresinden ve vertex/edge listelerinden BAGIMSIZDIR —
        // Wireframe/Solid ayni, 2B ve 3B ayni sekilde uretir.
        if (!model.properties().profileName.empty() && modelIndex < modelBounds.size()) {
            const Bounds3& bounds = modelBounds[modelIndex];
            addCandidate(candidates, (bounds.minimum + bounds.maximum) * 0.5,
                         SnapType::ProfileCenter, tolerance, metric);
        }
    }

    constexpr std::size_t intersectionSegmentBudget = 256;
    if (segments.size() > intersectionSegmentBudget) {
        std::nth_element(segments.begin(), segments.begin() + intersectionSegmentBudget, segments.end(),
            [&](const Segment& a, const Segment& b) {
                return metric((a.a + a.b) * 0.5) < metric((b.a + b.b) * 0.5);
            });
        segments.resize(intersectionSegmentBudget);
    }
    for (std::size_t first = 0; first < segments.size(); ++first) {
        if (segments[first].analyticCircle) continue;
        for (std::size_t second = first + 1; second < segments.size(); ++second) {
            if (segments[second].analyticCircle) continue;
            if (const auto point = segmentIntersection(segments[first].a, segments[first].b,
                                                       segments[second].a, segments[second].b))
                addCandidate(candidates, *point, SnapType::Intersection, tolerance, metric);
        }
    }
    return candidates;
}

// YAPI GRIDI: aks cizgileri TUM snap turleri icin cizilebilir geometridir
// (kullanici sarti: "grid'e tum snaplar yapismali"). Ayni sekil model kenarlari
// icin uretilen adaylarin karsiligi uretilir: uc, orta nokta, aks uzerinde en
// yakin nokta ve referans noktasindan aksa dikme ayagi. Kesisimler (yapi gridi
// caprazi) SnapType::Grid olarak kalir — mevcut davranis ve isaret korunur.
//
// Geometri KAYNAGI `grid.axes`'tir (rebuildGridAxes turetir) — ikinci bir
// geometri hesabi YAZMA. 3B'de `screenSpace` verilir: en yakin nokta ekran
// uzayinda cozulur (model kenarlarindaki NEAREST ile ayni kalip), 2B'de duzlem
// imleci zaten dogrudur. Her turun kapisi `choose(enabledTypes)` maskesidir;
// bu yuzden kullanici bir snap turunu kapattiysa grid de o turu uretmez.
void addGridLineCandidates(std::vector<Candidate>& candidates, const Document& document,
                           const Vec3& cursor, double tolerance, const Metric& metric,
                           const std::optional<Vec3>& referencePoint,
                           const ScreenSpaceNearest* screenSpace = nullptr,
                           GridViewPlane plane = GridViewPlane::XY) {
    const auto dot3 = [](const Vec3& u, const Vec3& v) {
        return u.x * v.x + u.y * v.y + u.z * v.z;
    };
    for (const auto& grid : document.grids()) {
        if (!grid.visible) continue;
        // GORUNUS DUZLEMI: cizimle AYNI geometri kaynagi (`gridAxesForView`).
        // Eskiden `grid.axes` (PLAN tabani) kullaniliyordu; o taban tum plan
        // cizgilerini z=origin.z'de tutar, kat cizgileri ise yalniz on/arka
        // kenardadir. Bu yuzden XZ/YZ elevasyonda snap YALNIZCA taban kotundeki
        // XY noktalarina kilitleniyordu (kullanici sarti: "her grid snap
        // ozelligine kilitlenmeli").
        const std::vector<GridAxisLine> viewAxes = gridAxesForView(grid, plane);
        for (const auto& axis : viewAxes) {
            const Vec3& a = axis.from;
            const Vec3& b = axis.to;
            const Vec3 direction = b - a;
            const double lengthSquared = dot3(direction, direction);
            if (lengthSquared <= epsilon) continue;
            addCandidate(candidates, a, SnapType::Endpoint, tolerance, metric);
            addCandidate(candidates, b, SnapType::Endpoint, tolerance, metric);
            // --- MIDPOINT PARCALAMA (B4): aks diger aile akslariyla kesistigi
            // noktalarda PARCALARA bolunur; HER parcanin orta noktasi Midpoint
            // adayi olur (kullanici sarti: "aks ortasi kesismelere gore
            // bolunmeli"). Tam aks boyunun ortasi AYRICA korunur (eski davranis);
            // bir parca ortasina eps'ten yakinsa ayri aday uretilmez. Oncelik:
            // tumu SnapType::Midpoint (4); ayni oncelikte choose() imlece en yakini
            // secer — parcalar arasinda ayrim yoktur.
            std::vector<double> cutT{0.0, 1.0};
            for (const auto& other : viewAxes) {
                if (other.horizontal == axis.horizontal) continue;  // ayni aile paralel, kesismez
                Vec3 intersection{};
                if (!lineCrossing(axis, other, intersection)) continue;
                const double t = dot3(intersection - a, direction) / lengthSquared;
                if (t <= epsilon || t >= 1.0 - epsilon) continue;  // ucta kesisim = endpoint zaten var
                cutT.push_back(t);
            }
            std::sort(cutT.begin(), cutT.end());
            cutT.erase(std::unique(cutT.begin(), cutT.end()), cutT.end());
            for (std::size_t i = 0; i + 1 < cutT.size(); ++i)
                addCandidate(candidates, a + direction * (0.5 * (cutT[i] + cutT[i + 1])),
                             SnapType::Midpoint, tolerance, metric);
            // Tam aks boyunun ortasi (eski davranis): parca ortalarindan ayrissa korunur.
            {
                bool hasFullMid = false;
                for (std::size_t i = 0; i + 1 < cutT.size(); ++i)
                    if (std::abs(0.5 * (cutT[i] + cutT[i + 1]) - 0.5) <= epsilon) { hasFullMid = true; break; }
                if (!hasFullMid)
                    addCandidate(candidates, a + direction * 0.5, SnapType::Midpoint, tolerance, metric);
            }
            double rawT;
            if (screenSpace) {
                const Vec2 pa = screenSpace->camera->project(a, screenSpace->width, screenSpace->height);
                const Vec2 pb = screenSpace->camera->project(b, screenSpace->width, screenSpace->height);
                const double sdx = pb.x - pa.x, sdy = pb.y - pa.y;
                const double screenLen2 = sdx * sdx + sdy * sdy;
                rawT = screenLen2 > epsilon
                    ? ((screenSpace->cursor.x - pa.x) * sdx + (screenSpace->cursor.y - pa.y) * sdy) / screenLen2
                    : 0.0;
            } else {
                rawT = dot3(cursor - a, direction) / lengthSquared;
            }
            const double clampedT = std::clamp(rawT, 0.0, 1.0);
            addCandidate(candidates, a + direction * clampedT, SnapType::Nearest, tolerance, metric);
            if (referencePoint) {
                const double perpendicularT = dot3(*referencePoint - a, direction) / lengthSquared;
                if (perpendicularT >= 0.0 && perpendicularT <= 1.0)
                    addCandidate(candidates, a + direction * perpendicularT,
                                 SnapType::Perpendicular, tolerance, metric);
            }
        }
        // Iki ailenin GERCEK kesisimi: yapi gridi caprazi (SnapType::Grid).
        // Eski formul YALNIZ plan icin dogruydu ve elevasyonda z'yi taban
        // kotuna cekiyordu; artik iki dogru parcasinin gercek kesismesi
        // cozulur (lineCrossing).
        std::vector<const GridAxisLine*> verticalAxes, levelAxes;
        for (const auto& axis : viewAxes)
            (axis.horizontal ? levelAxes : verticalAxes).push_back(&axis);
        for (const auto* va : verticalAxes) {
            for (const auto* la : levelAxes) {
                Vec3 intersection{};
                if (!lineCrossing(*va, *la, intersection)) continue;
                addCandidate(candidates, intersection, SnapType::Grid, tolerance, metric);
            }
        }
    }
}

SnapResult choose(std::vector<Candidate> candidates, const Vec3& raw,
                  const SnapTypeMask* enabledTypes = nullptr,
                  const Camera* depthCamera = nullptr) {
    if (enabledTypes) {
        std::erase_if(candidates, [&](const Candidate& candidate) {
            const auto index = static_cast<std::size_t>(candidate.type);
            return index >= enabledTypes->size() || !(*enabledTypes)[index];
        });
    }
    const bool hasPrecise = std::any_of(candidates.begin(), candidates.end(), [](const Candidate& candidate) {
        return candidate.type != SnapType::Nearest && candidate.type != SnapType::Extension &&
               candidate.type != SnapType::Parallel;
    });
    if (hasPrecise) {
        std::erase_if(candidates, [](const Candidate& candidate) {
            return candidate.type == SnapType::Nearest || candidate.type == SnapType::Extension ||
                   candidate.type == SnapType::Parallel;
        });
    }
    if (candidates.empty()) return {raw, SnapType::None, 0.0};
    // EKRAN MESAFESI -> ONCELIK -> DERINLIK. Derinlik son kriter cunku plan/ust
    // gorunuste iki kenar (gorunur olan ve ALTINDAKI gizli) AYNI ekran noktasina
    // iz dusurulur ve ekran mesafesi birebir esit cikar. Eskiden esitlik ilk
    // gelen adaya gidiyordu; kenar listesi siralamasina bagli olarak GIZLI kenar
    // kazanip kullaniciyi yanlis kotuna (or. kirisin altina) snap'liyordu
    // ("plan gorunusunde midpoint bazen calismiyor"). Once oncelik (endpoint >
    // midpoint) korunur, ayni oncelikte IZLEYICIYE YAKIN olan (view-z BUYUK)
    // kazanir — satir ~558'deki kati-kati cakisma kuraliyla ayni konvansiyon.
    const auto viewDepth = [&](const Vec3& point) {
        return depthCamera ? depthCamera->viewTransform(point).z
                           : 0.0;
    };
    const auto best = std::min_element(candidates.begin(), candidates.end(), [&](const Candidate& a, const Candidate& b) {
        if (std::abs(a.distance - b.distance) > 1e-7) return a.distance < b.distance;
        if (priority(a.type) != priority(b.type)) return priority(a.type) < priority(b.type);
        return viewDepth(a.point) > viewDepth(b.point);
    });
    return {best->point, best->type, best->distance};
}

std::vector<std::size_t> projectedCandidates(const Vec2& cursor, const Document& document,
                                             const Camera& camera, int viewportWidth,
                                             int viewportHeight, double margin) {
    const double screenScale = cameraScreenScale(camera);
    const auto intersects = [&](const Bounds3& bound) {
        const ProjectedSphere sphere = projectedSphere(bound, camera, viewportWidth,
                                                       viewportHeight, screenScale);
        const double pad = sphere.screenRadius + margin;
        return cursor.x >= sphere.center.x - pad && cursor.x <= sphere.center.x + pad &&
               cursor.y >= sphere.center.y - pad && cursor.y <= sphere.center.y + pad;
    };
    return document.queryBounds(intersects);
}

std::optional<double> parseNumber(std::wstring_view text) noexcept {
    try {
        std::wstring value(text);
        std::size_t used{};
        const double result = std::stod(value, &used);
        if (used != value.size() || !std::isfinite(result)) return std::nullopt;
        return result;
    } catch (...) { return std::nullopt; }
}
}

SnapResult SnapEngine::snap(const Vec3& cursor, const Document& document,
                            double objectTolerance,
                            bool objectSnapEnabled, bool gridSnapEnabled,
                            std::optional<Vec3> referencePoint,
                            const SnapTypeMask* enabledTypes) {
    // TEK LISTE KURALI (Selahattin 2026-10-31): obje snap'i ile grid adaylari
    // AYNI listeye toplanip TEK `choose` ile secilir. Eski kod obje snap'i
    // bulduysa HEMEN donuyordu; bu yuzden tolerans icindeki uzak bir obje
    // noktasi (or. kopyalanmis obje ucu 40 mm otede) tam uzerinde durdugun
    // grid aks UCUNU (0 mm) ezip "grid ucunda endpoint tutmuyor" hatasini
    // veriyordu. Artik en yakin + oncelik kurali ikisi arasinda da gecerli.
    const auto pointMetric = [&](const Vec3& point) { return distance2D(cursor, point); };
    std::vector<Candidate> candidates;
    if (objectSnapEnabled) {
        const auto nearby = document.query2D({cursor.x - objectTolerance, cursor.y - objectTolerance, cursor.z},
                                             {cursor.x + objectTolerance, cursor.y + objectTolerance, cursor.z});
        candidates = objectCandidates(cursor, document, objectTolerance, pointMetric,
                                      referencePoint, &nearby);
        // Genis izleme gecisi YALNIZ obje adayi hic yoksa (eski davranis korunur).
        if (candidates.empty() && nearby.size() != document.models().size()) {
            const double trackingRange = std::max(1.0, objectTolerance * 64.0);
            const auto tracked = document.query2D({cursor.x - trackingRange, cursor.y - trackingRange, cursor.z},
                                                  {cursor.x + trackingRange, cursor.y + trackingRange, cursor.z});
            candidates = objectCandidates(cursor, document, objectTolerance, pointMetric,
                                          referencePoint, &tracked);
        }
    }
    // YAPI GRIDI (2B): aks cizgileri de TUM snap turleri icin cizilebilir
    // geometridir (kullanici sarti: "grid'e tum snaplar yapismali"); her turun
    // kapisi enabledSnapTypes_ maskesidir (uc/orta/en yakin/dikme + kesisim).
    if (gridSnapEnabled) {
        addGridLineCandidates(candidates, document, cursor, objectTolerance, pointMetric,
                              referencePoint, nullptr);
    }
    if (!candidates.empty()) {
        const auto result = choose(std::move(candidates), cursor, enabledTypes);
        if (result.type != SnapType::None) return result;
    }
    // Grid snap ARTIK SADECE CUSTOM YAPI AKS KESISIM NOKTALARINA gider
    // (near yok). X-akslari (horizontal=false) ve Y-akslari (horizontal=true)
    // ayri toplanir; her X × her Y kesisim noktasi hesap edilir ve en
    // yakin kesisime imlec yapisir. Milimetrik adaptif grid kaldirildi.
    // (Bu blok eski davranistir: tolerans kapisi YOK, her zaman en yakin
    // kesisime yapistirir — korunuyor.)
    if (gridSnapEnabled) {
        // Kesisim: X-aksi baslangici (yDir yonunde cizilir) ile Y-aksi
        // baslangici (xDir yonunde cizilir) — x bileseni X-akstan, y
        // bileseni Y-akstan gelir. grid en az bir X ve bir Y aksina sahipse
        // kesim noktalari vardir.
        for (const auto& grid : document.grids()) {
            if (!grid.visible) continue;
            std::vector<const GridAxisLine*> xAxes, yAxes;
            for (const auto& axis : grid.axes)
                (axis.horizontal ? yAxes : xAxes).push_back(&axis);
            if (xAxes.empty() || yAxes.empty()) continue;
            Vec3 best{};
            bool found = false;
            double bestDist = 0.0;
            for (const auto* xa : xAxes) {
                for (const auto* ya : yAxes) {
                    // Yapi gridi her zaman eksen-hizalidir (xDir=(1,0,0),
                    // yDir=(0,1,0)). Kesisim: x bileseni X-akstan, y
                    // bileseni Y-akstan, z'yi X-akstan al — origin cift
                    // sayilmaz (xa.from.x + ya.from.x YANLIS tutardi).
                    const Vec3 intersection{xa->from.x,
                                            ya->from.y,
                                            xa->from.z};
                    const double d = distance2D(cursor, intersection);
                    if (!found || d < bestDist) { best = intersection; bestDist = d; found = true; }
                }
            }
            // TOLERANS KAPISI (Selahattin 2026-10-31): eski kod burada tolerans
            // bakmadan EN YAKIN kavsaga yapisiyordu — imlec metrelerce uzakta
            // olsa bile "grid kesismine snap" aliniyor ve diger snapleri
            // eziyordu. Artik kavsak yalniz objectTolerance icindeyse snap olur.
            if (found && bestDist <= objectTolerance)
                return {best, SnapType::Grid, bestDist};
        }
    }
    return {cursor, SnapType::None, 0.0};
}

SnapResult SnapEngine::snap3D(const Vec2& screenCursor, const Document& document,
                              const Camera& camera, int viewportWidth, int viewportHeight,
                              double objectTolerancePixels, double workPlaneZ,
                              bool objectSnapEnabled, bool gridSnapEnabled,
                              std::optional<Vec3> referencePoint,
                              const SnapTypeMask* enabledTypes) {
    return snap3D(screenCursor, document, camera, viewportWidth, viewportHeight,
                  objectTolerancePixels,
                  WorkPlane{{0.0, 0.0, workPlaneZ}, {1.0, 0.0, 0.0},
                            {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}},
                  objectSnapEnabled, gridSnapEnabled, referencePoint, enabledTypes, false);
}

SnapResult SnapEngine::snap3D(const Vec2& screenCursor, const Document& document,
                              const Camera& camera, int viewportWidth, int viewportHeight,
                              double objectTolerancePixels, const WorkPlane& workPlane,
                              bool objectSnapEnabled, bool gridSnapEnabled,
                              std::optional<Vec3> referencePoint,
                              const SnapTypeMask* enabledTypes,
                              bool visibleEdgesOnly) {
    const auto raw = camera.unprojectToPlane(screenCursor, viewportWidth, viewportHeight, workPlane);
    if (!raw) return {workPlane.origin, SnapType::None, 0.0};
    // GRID SNAP GORUNUS DUZLEMI: cizim `gridAxesForView(grid, plane)` kullanir;
    // snap de AYNI duzlemden turetilmeli, yoksa XZ/YZ 2 noktali gorunuste snap
    // yalnizca taban (XY) noktalarina kilitlenir. Duzlem kameranin KILITLI
    // gorunus yonunden gelir (rotasyon kilidi degistirmez; cizimle tutarli).
    const GridViewPlane gridPlane = gridViewPlaneForDirection(camera.gridViewDirection());
    // TEK LISTE KURALI (3B, Selahattin 2026-10-31): obje + grid adaylari AYNI
    // listede; en yakin + oncelik kazanir. Eski kod obje snap'i bulunca hemen
    // donuyordu → yakin bir obje ucu, tam uzerinde durulan grid aks ucunu /
    // kesisimini eziyordu ("grid ucunda endpoint tutmuyor").
    const auto metric = [&](const Vec3& point) {
        const Vec2 projected = camera.project(point, viewportWidth, viewportHeight);
        return std::hypot(screenCursor.x - projected.x, screenCursor.y - projected.y);
    };
    std::vector<Candidate> candidates;
    if (objectSnapEnabled) {
        const auto nearby = projectedCandidates(screenCursor, document, camera, viewportWidth,
                                                viewportHeight, objectTolerancePixels);
        const ScreenSpaceNearest screenNearest{&camera, viewportWidth, viewportHeight, screenCursor,
                                               visibleEdgesOnly};
        candidates = objectCandidates(*raw, document, objectTolerancePixels, metric,
                                      referencePoint, &nearby, &screenNearest);
        struct ProjectedEdge { Vec3 a; Vec3 b; Vec2 pa; Vec2 pb; };
        std::vector<ProjectedEdge> edges;
        constexpr std::size_t apparentIntersectionEdgeLimit = 512;
        // Only iterate nearby models (spatial-index filtered), not the entire document
        for (const auto index : nearby) {
            if (index >= document.models().size()) continue;
            if (!document.modelIsPickable(index)) continue; // gizli/kilitli/dilim disi
            const auto& model = document.models()[index];
            for (const auto& edge : model.edges()) {
                if (edges.size() >= apparentIntersectionEdgeLimit) break;
                const Vec3& a = model.vertices()[edge.from];
                const Vec3& b = model.vertices()[edge.to];
                edges.push_back({a, b, camera.project(a, viewportWidth, viewportHeight),
                                       camera.project(b, viewportWidth, viewportHeight)});
            }
            if (edges.size() >= apparentIntersectionEdgeLimit) break;
        }
        for (std::size_t first = 0; first < edges.size(); ++first) {
            for (std::size_t second = first + 1; second < edges.size(); ++second) {
                const auto& a = edges[first];
                const auto& b = edges[second];
                const double adx = a.pb.x - a.pa.x, ady = a.pb.y - a.pa.y;
                const double bdx = b.pb.x - b.pa.x, bdy = b.pb.y - b.pa.y;
                const double denominator = adx * bdy - ady * bdx;
                if (std::abs(denominator) <= epsilon) continue;
                const double dx = b.pa.x - a.pa.x, dy = b.pa.y - a.pa.y;
                const double t = (dx * bdy - dy * bdx) / denominator;
                const double u = (dx * ady - dy * adx) / denominator;
                if (t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0) continue;
                const Vec3 worldA = a.a + (a.b - a.a) * t;
                const Vec3 worldB = b.a + (b.b - b.a) * u;
                const double worldGap = std::hypot(std::hypot(worldA.x - worldB.x, worldA.y - worldB.y),
                                                   worldA.z - worldB.z);
                if (worldGap <= 1e-7)
                    continue; // tam ust uste: ayri apparent gerek yok
                // KATI-KATI CAKISMASI: iki katinin kenarlari gercek uzayda
                // cogunlukla skew'dur; eski kod yalniz apparent uretiyordu.
                // Cakisma bolgesinde (kenarlar ekranda kesisiyor) INT de
                // aday olsun: 3B orta nokta, olcu ekran-uzayi.
                const double pxPerMm = cameraScreenScale(camera);
                // INT: YALNIZ gercek temas (gap < 1 px). 4x toleransli eski
                // gevseklik cezasiz skew ciftleri INT adayi yapiyor, dogru
                // cezali adayi eziyordu ("hala yanlis yer").
                if (worldGap * pxPerMm < 1.0)
                    addCandidate(candidates, (worldA + worldB) * 0.5, SnapType::Intersection,
                                 objectTolerancePixels, metric);
                // APPARENT: nokta artik is-duzlemi unproject'iyle DEGIL
                // kenarlarin 3B orta noktasinda (ayni ekran konumu, dogru
                // derinlik). DERINLIK CEZASI: ekranda ayni yerde bircok
                // kenar cifti kesisebilir (flans ust/alt siluetleri);
                // yalniz imlec mesafesiyle secim yanlis cifti tutuyordu
                // ("IPE400 ust flansin ALT tarafini tutuyor"). Skew ciftler
                // worldGap kadar px ceza alir — gercek cakisan kenarlar
                // (gap~0) daima one gecer.
                const Vec2 crossing{a.pa.x + t * adx, a.pa.y + t * ady};
                (void)crossing;
                // Tolerans cezayla GENISLER (aday asla dusturulmez); ceza
                // yalnizca best-karsilastirmasinda skew ciftleri geriye
                // iter. NOKTA artik orta nokta DEGIL: kameraya YAKIN olan
                // kenarin kesisim noktasi — orta nokta ekranda iki kenar
                // arasinda kayik gorunuyordu ("yanlis yer"). view-z buyuk =
                // izleyiciye yakin (kamera konvansiyonu).
                const double depthA = camera.viewTransform(worldA).z;
                const double depthB = camera.viewTransform(worldB).z;
                const Vec3 crossingPoint = depthA >= depthB ? worldA : worldB;
                const double gapPenalty = worldGap * pxPerMm;
                addCandidateAtDistance(candidates, crossingPoint, SnapType::ApparentIntersection,
                                        objectTolerancePixels + gapPenalty,
                                        metric(crossingPoint) + gapPenalty);
            }
        }
        // Derinlik tercihi icin kamera verilir: esit ekran mesafesinde
        // izleyiciye YAKIN aday kazanir (gizli kenara snap'i onler).
    }
    // YAPI GRIDI (3B): aks cizgileri de TUM snap turleri icin cizilebilir
    // geometridir; adaylar AYNI listede toplanir (tek `choose`).
    if (gridSnapEnabled) {
        const ScreenSpaceNearest gridNearest{&camera, viewportWidth, viewportHeight, screenCursor, false};
        addGridLineCandidates(candidates, document, *raw, objectTolerancePixels, metric,
                              referencePoint, &gridNearest, gridPlane);
    }
    if (!candidates.empty()) {
        const auto result = choose(std::move(candidates), *raw, enabledTypes, &camera);
        if (result.type != SnapType::None) return result;
    }
    // Grid snap ARTIK SADECE CUSTOM YAPI AKS KESISIM NOKTALARINA gider
    // (near yok). Ekran-uzayi projeksiyon mesafesiyle en yakin kesisim.
    // (Bu blok eski davranistir: tolerans kapisi YOK, her zaman en yakin
    // kesisime yapistirir — korunuyor.)
    if (gridSnapEnabled) {
        for (const auto& grid : document.grids()) {
            if (!grid.visible) continue;
            const std::vector<GridAxisLine> viewAxes = gridAxesForView(grid, gridPlane);
            std::vector<const GridAxisLine*> verticalAxes, levelAxes;
            for (const auto& axis : viewAxes)
                (axis.horizontal ? levelAxes : verticalAxes).push_back(&axis);
            if (verticalAxes.empty() || levelAxes.empty()) continue;
            Vec3 best{};
            bool found = false;
            double bestPx = 0.0;
            for (const auto* va : verticalAxes) {
                for (const auto* la : levelAxes) {
                    // Gorunus duzlemindeki GERCEK kesisim (plan-ozel eski formul
                    // elevasyonda z'yi taban kotuna cekiyordu).
                    Vec3 intersection{};
                    if (!lineCrossing(*va, *la, intersection)) continue;
                    const Vec2 projected = camera.project(intersection, viewportWidth, viewportHeight);
                    const double d = std::hypot(screenCursor.x - projected.x,
                                                screenCursor.y - projected.y);
                    if (!found || d < bestPx) { best = intersection; bestPx = d; found = true; }
                }
            }
            // TOLERANS KAPISI (3B): ayni kural — kavsak objectTolerancePixels
            // (EKRAN px) icinde degilse snap YOK.
            if (found && bestPx <= objectTolerancePixels)
                return {best, SnapType::Grid, bestPx};
        }
    }
    return {*raw, SnapType::None, 0.0};
}

std::optional<Vec3> parseDynamicPoint(std::wstring_view text, std::optional<Vec3> origin,
                                      std::optional<Vec3> directionPoint) noexcept {
    const bool relative = !text.empty() && text.front() == L'@';
    if (relative) {
        if (!origin) return std::nullopt;
        text.remove_prefix(1);
        if (text.empty()) return std::nullopt;
    }
    const auto comma = text.find(L',');
    if (comma != std::wstring_view::npos) {
        const auto secondComma = text.find(L',', comma + 1);
        const auto x = parseNumber(text.substr(0, comma));
        const auto y = parseNumber(text.substr(comma + 1, secondComma == std::wstring_view::npos
            ? std::wstring_view::npos : secondComma - comma - 1));
        if (!x || !y) return std::nullopt;
        if (secondComma != std::wstring_view::npos) {
            const auto z = parseNumber(text.substr(secondComma + 1));
            if (!z) return std::nullopt;
            const Vec3 point{*x, *y, *z};
            return relative ? std::optional<Vec3>{*origin + point} : std::optional<Vec3>{point};
        }
        const Vec3 point{*x, *y, 0.0};
        return relative ? std::optional<Vec3>{*origin + point} : std::optional<Vec3>{point};
    }
    const auto angleMark = text.find(L'<');
    if (angleMark != std::wstring_view::npos && origin) {
        const auto distance = parseNumber(text.substr(0, angleMark));
        const auto angle = parseNumber(text.substr(angleMark + 1));
        if (!distance || !angle || *distance < 0.0) return std::nullopt;
        const double radians = *angle * std::numbers::pi / 180.0;
        return Vec3{origin->x + *distance * std::cos(radians),
                    origin->y + *distance * std::sin(radians), origin->z};
    }
    if (origin && directionPoint) {
        const auto distance = parseNumber(text);
        if (!distance || *distance < 0.0) return std::nullopt;
        const Vec3 direction = *directionPoint - *origin;
        const double directionLength = std::hypot(std::hypot(direction.x, direction.y), direction.z);
        if (directionLength <= epsilon) return std::nullopt;
        return *origin + direction * (*distance / directionLength);
    }
    return std::nullopt;
}

const wchar_t* snapTypeLabel(SnapType type) noexcept {
    switch (type) {
    case SnapType::Grid: return L"GRID";
    case SnapType::Endpoint: return L"ENDPOINT";
    case SnapType::Midpoint: return L"MIDPOINT";
    case SnapType::Center: return L"CENTER";
    case SnapType::GeometricCenter: return L"GEOM CENTER";
    case SnapType::ProfileCenter: return L"PROF CENTER";
    case SnapType::Node: return L"NODE";
    case SnapType::Quadrant: return L"QUADRANT";
    case SnapType::Intersection: return L"INTERSECTION";
    case SnapType::ApparentIntersection: return L"APPARENT INT";
    case SnapType::Extension: return L"EXTENSION";
    case SnapType::Insertion: return L"INSERTION";
    case SnapType::Perpendicular: return L"PERPENDICULAR";
    case SnapType::Tangent: return L"TANGENT";
    case SnapType::Nearest: return L"NEAREST";
    case SnapType::Parallel: return L"PARALLEL";
    default: return L"";
    }
}

EntityProperties resolveEntityStyle(
    const EntityStyleSelection& selection,
    const std::unordered_map<std::string, EntityProperties>& layers) {
    EntityProperties properties;
    properties.layer = selection.layer.empty() ? "0" : selection.layer;
    const auto layer = layers.find(properties.layer);
    if (layer != layers.end()) {
        properties.effectiveColor = layer->second.effectiveColor;
        properties.effectiveLineType = layer->second.effectiveLineType;
        properties.effectiveLineWeight = layer->second.effectiveLineWeight;
    }
    if (selection.trueColor) {
        properties.trueColor = selection.trueColor;
        properties.effectiveColor = *selection.trueColor;
    }
    properties.lineType = selection.lineType.empty() ? "BYLAYER" : selection.lineType;
    if (properties.lineType != "BYLAYER") properties.effectiveLineType = properties.lineType;
    return properties;
}

const wchar_t* toolLabel(DrawTool tool) noexcept {
    switch (tool) {
    case DrawTool::Line: return L"LINE";
    case DrawTool::Polyline: return L"POLYLINE";
    case DrawTool::Rectangle: return L"RECTANGLE";
    case DrawTool::Circle: return L"CIRCLE";
    case DrawTool::Face3D: return L"3DFACE";
    case DrawTool::Column: return L"COLUMN";
    case DrawTool::Beam: return L"BEAM";
    case DrawTool::Divide: return L"DIVIDE";
    }
    return L"";
}

Vec3 constrainOrtho(const Vec3& anchor, const Vec3& cursor) noexcept {
    OrthoAxis axis = OrthoAxis::None;
    return constrainOrtho(anchor, cursor, axis);
}

Vec3 constrainOrtho(const Vec3& anchor, const Vec3& cursor, OrthoAxis& chosenAxis) noexcept {
    const double dx = std::abs(cursor.x - anchor.x);
    const double dy = std::abs(cursor.y - anchor.y);
    chosenAxis = (dx >= dy) ? OrthoAxis::X : OrthoAxis::Y;
    return dx >= dy
        ? Vec3{cursor.x, anchor.y, cursor.z}
        : Vec3{anchor.x, cursor.y, cursor.z};
}

SnapResult applyOrtho(const Vec3& anchor, SnapResult candidate, bool preserveObjectSnaps) noexcept {
    if (!preserveObjectSnaps || candidate.type == SnapType::None || candidate.type == SnapType::Grid) {
        const Vec3 original = candidate.point;
        OrthoAxis axis = OrthoAxis::None;
        candidate.point = constrainOrtho(anchor, candidate.point, axis);
        candidate.orthoAxis = axis;
        if (!preserveObjectSnaps && candidate.point != original) candidate.type = SnapType::None;
    }
    return candidate;
}

Vec3 constrainOrtho3D(const Vec3& anchor, const Vec2& screenCursor, const Camera& camera,
                      int viewportWidth, int viewportHeight) noexcept {
    OrthoAxis axis = OrthoAxis::None;
    return constrainOrtho3D(anchor, screenCursor, camera, viewportWidth, viewportHeight, axis);
}

Vec3 constrainOrtho3D(const Vec3& anchor, const Vec2& screenCursor, const Camera& camera,
                      int viewportWidth, int viewportHeight, OrthoAxis& chosenAxis) noexcept {
    const Vec2 origin = camera.project(anchor, viewportWidth, viewportHeight);
    const Vec2 cursorDelta{screenCursor.x - origin.x, screenCursor.y - origin.y};
    const std::array<Vec3, 3> axes{{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}};

    Vec3 bestPoint = anchor;
    double bestResidual = std::numeric_limits<double>::infinity();
    std::size_t bestIndex = 0;
    for (std::size_t index = 0; index < axes.size(); ++index) {
        const auto& axis = axes[index];
        const Vec2 projected = camera.project(anchor + axis, viewportWidth, viewportHeight);
        const Vec2 axisScreen{projected.x - origin.x, projected.y - origin.y};
        const double lengthSquared = axisScreen.x * axisScreen.x + axisScreen.y * axisScreen.y;
        if (lengthSquared <= epsilon) continue;

        const double worldDistance = (cursorDelta.x * axisScreen.x + cursorDelta.y * axisScreen.y) /
                                     lengthSquared;
        const double residualX = cursorDelta.x - worldDistance * axisScreen.x;
        const double residualY = cursorDelta.y - worldDistance * axisScreen.y;
        const double residual = residualX * residualX + residualY * residualY;
        if (residual < bestResidual) {
            bestResidual = residual;
            bestPoint = anchor + axis * worldDistance;
            bestIndex = index;
        }
    }
    chosenAxis = static_cast<OrthoAxis>(bestIndex + 1);
    return bestPoint;
}

Vec3 constrainOrtho3D(const Vec3& anchor, const Vec2& screenCursor, const Camera& camera,
                      int viewportWidth, int viewportHeight, const WorkPlane& workPlane,
                      bool includePlaneNormal) noexcept {
    OrthoAxis axis = OrthoAxis::None;
    return constrainOrtho3D(anchor, screenCursor, camera, viewportWidth, viewportHeight,
                            workPlane, includePlaneNormal, axis);
}

Vec3 constrainOrtho3D(const Vec3& anchor, const Vec2& screenCursor, const Camera& camera,
                      int viewportWidth, int viewportHeight, const WorkPlane& workPlane,
                      bool includePlaneNormal, OrthoAxis& chosenAxis) noexcept {
    const Vec2 origin = camera.project(anchor, viewportWidth, viewportHeight);
    const Vec2 cursorDelta{screenCursor.x - origin.x, screenCursor.y - origin.y};
    const std::array<Vec3, 3> axes{{workPlane.u, workPlane.v, workPlane.normal}};

    Vec3 bestPoint = anchor;
    double bestResidual = std::numeric_limits<double>::infinity();
    std::size_t bestIndex = 0;
    const std::size_t axisCount = includePlaneNormal ? axes.size() : axes.size() - 1;
    for (std::size_t index = 0; index < axisCount; ++index) {
        const auto& axis = axes[index];
        const Vec2 projected = camera.project(anchor + axis, viewportWidth, viewportHeight);
        const Vec2 axisScreen{projected.x - origin.x, projected.y - origin.y};
        const double lengthSquared = axisScreen.x * axisScreen.x + axisScreen.y * axisScreen.y;
        if (lengthSquared <= epsilon) continue;

        const double planeDistance = (cursorDelta.x * axisScreen.x + cursorDelta.y * axisScreen.y) /
                                     lengthSquared;
        const double residualX = cursorDelta.x - planeDistance * axisScreen.x;
        const double residualY = cursorDelta.y - planeDistance * axisScreen.y;
        const double residual = residualX * residualX + residualY * residualY;
        if (residual < bestResidual) {
            bestResidual = residual;
            bestPoint = anchor + axis * planeDistance;
            bestIndex = index;
        }
    }
    chosenAxis = static_cast<OrthoAxis>(bestIndex + 1);
    return bestPoint;
}

SnapResult applyOrtho3D(const Vec3& anchor, const Vec2& screenCursor, SnapResult candidate,
                        const Camera& camera, int viewportWidth, int viewportHeight,
                        bool preserveObjectSnaps) noexcept {
    if (!preserveObjectSnaps || candidate.type == SnapType::None || candidate.type == SnapType::Grid) {
        const Vec3 original = candidate.point;
        OrthoAxis axis = OrthoAxis::None;
        candidate.point = constrainOrtho3D(anchor, screenCursor, camera, viewportWidth,
                                           viewportHeight, axis);
        candidate.orthoAxis = axis;
        if (!preserveObjectSnaps && candidate.point != original) candidate.type = SnapType::None;
    }
    return candidate;
}

SnapResult applyOrtho3D(const Vec3& anchor, const Vec2& screenCursor, SnapResult candidate,
                        const Camera& camera, int viewportWidth, int viewportHeight,
                        const WorkPlane& workPlane, bool includePlaneNormal,
                        bool preserveObjectSnaps) noexcept {
    if (!preserveObjectSnaps || candidate.type == SnapType::None || candidate.type == SnapType::Grid) {
        const Vec3 original = candidate.point;
        OrthoAxis axis = OrthoAxis::None;
        candidate.point = constrainOrtho3D(anchor, screenCursor, camera, viewportWidth,
                                           viewportHeight, workPlane, includePlaneNormal, axis);
        candidate.orthoAxis = axis;
        if (!preserveObjectSnaps && candidate.point != original) candidate.type = SnapType::None;
    }
    return candidate;
}

SnapResult applyPolarTracking(const Vec3& anchor, SnapResult candidate, const WorkPlane& plane,
                              double incrementDegrees, double apertureDegrees,
                              bool preserveObjectSnaps) noexcept {
    if (preserveObjectSnaps && candidate.type != SnapType::None && candidate.type != SnapType::Grid)
        return candidate;
    if (!std::isfinite(incrementDegrees) || incrementDegrees <= 0.0 ||
        !std::isfinite(apertureDegrees) || apertureDegrees < 0.0)
        return candidate;

    const Vec3 delta = candidate.point - anchor;
    const double alongU = delta.x * plane.u.x + delta.y * plane.u.y + delta.z * plane.u.z;
    const double alongV = delta.x * plane.v.x + delta.y * plane.v.y + delta.z * plane.v.z;
    const double radius = std::hypot(alongU, alongV);
    if (radius <= epsilon) return candidate;

    const double increment = incrementDegrees * std::numbers::pi / 180.0;
    const double angle = std::atan2(alongV, alongU);
    const double lockedAngle = std::round(angle / increment) * increment;
    const double difference = std::abs(std::remainder(angle - lockedAngle, 2.0 * std::numbers::pi));
    if (difference > apertureDegrees * std::numbers::pi / 180.0) return candidate;

    const Vec3 original = candidate.point;
    candidate.point = anchor + plane.u * (radius * std::cos(lockedAngle)) +
                      plane.v * (radius * std::sin(lockedAngle));
    if (!preserveObjectSnaps && candidate.point != original) candidate.type = SnapType::None;
    return candidate;
}

SnapResult applyPolarTracking(const Vec3& anchor, SnapResult candidate,
                              double incrementDegrees, double apertureDegrees,
                              bool preserveObjectSnaps) noexcept {
    return applyPolarTracking(anchor, candidate,
                              WorkPlane{{}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}},
                              incrementDegrees, apertureDegrees, preserveObjectSnaps);
}

TemporaryTrackingResult resolveTemporaryPointTracking(
    SnapResult candidate, const std::vector<Vec3>& acquiredPoints, const WorkPlane& plane,
    double tolerance) noexcept {
    TemporaryTrackingResult tracking;
    tracking.result = candidate;
    const bool explicitObjectSnap = candidate.type != SnapType::None && candidate.type != SnapType::Grid;
    double bestDistance = std::max(0.0, tolerance);
    const auto normalDistance = [&](const Vec3& point) {
        const Vec3 relative = point - plane.origin;
        return relative.x * plane.normal.x + relative.y * plane.normal.y + relative.z * plane.normal.z;
    };
    const Vec2 cursorLocal = plane.toPlane(candidate.point);
    const double cursorNormal = normalDistance(candidate.point);
    // DIKME TAKIBI: iki izleme noktasi bir dogru tanimlar. Imlecin o dogruya
    // dikme ayagi ekranda gorunur ve snap noktasi olur ("iki nokta secildi ->
    // ona dik nokta"). Gorunurluk yaricapi snap yaricapindan genis tutulur ki
    // kullanici yaklasirken noktayi gorsun, ama uzakta ekran kirlenmesin.
    const Vec3 pointerPoint = candidate.point;
    double bestPerpendicularDistance = std::max(0.0, tolerance) * 4.0;
    std::optional<Vec3> perpendicularFoot;
    for (std::size_t first = 0; first < acquiredPoints.size(); ++first) {
        for (std::size_t second = first + 1; second < acquiredPoints.size(); ++second) {
            tracking.guides.push_back({acquiredPoints[first], acquiredPoints[second]});
            const Vec3 midpoint = (acquiredPoints[first] + acquiredPoints[second]) * 0.5;
            const Vec2 midpointLocal = plane.toPlane(midpoint);
            if (!explicitObjectSnap) {
                const double distance = std::hypot(cursorLocal.x - midpointLocal.x,
                                                   cursorLocal.y - midpointLocal.y);
                if (distance <= bestDistance) {
                    bestDistance = distance;
                    tracking.result = {midpoint, SnapType::Midpoint, distance};
                    tracking.locked = true;
                }
            }

            const Vec2 firstLocal = plane.toPlane(acquiredPoints[first]);
            const Vec2 secondLocal = plane.toPlane(acquiredPoints[second]);
            // DIKME: imlecin bu ikilinin tanimladigi dogruya dikme ayagi.
            // Noktalar farkli kotlarda olsalar da PLANDA bir dogru tanimlarlar,
            // bu yuzden koplanarlik kontrolunden ONCE hesaplanir. Sonsuz dogru
            // kullanilir; snap zaten ~10 px aperature ile sinirlidir.
            const Vec2 pairDelta{secondLocal.x - firstLocal.x, secondLocal.y - firstLocal.y};
            const double pairLengthSquared =
                pairDelta.x * pairDelta.x + pairDelta.y * pairDelta.y;
            if (pairLengthSquared > epsilon) {
                const double footT = ((cursorLocal.x - firstLocal.x) * pairDelta.x +
                                      (cursorLocal.y - firstLocal.y) * pairDelta.y) /
                                     pairLengthSquared;
                const Vec2 footLocal{firstLocal.x + pairDelta.x * footT,
                                     firstLocal.y + pairDelta.y * footT};
                const double footDistance = std::hypot(cursorLocal.x - footLocal.x,
                                                       cursorLocal.y - footLocal.y);
                const Vec3 foot = plane.fromPlane(footLocal) + plane.normal * cursorNormal;
                if (footDistance < bestPerpendicularDistance) {
                    bestPerpendicularDistance = footDistance;
                    perpendicularFoot = foot;
                }
                // ACIK nesne snap'i varsa o kazanir (mevcut davranis); yoksa
                // dikme ayagi diger turetilmis noktalarla mesafeye gore yarisir.
                if (!explicitObjectSnap && footDistance < bestDistance) {
                    bestDistance = footDistance;
                    tracking.result = {foot, SnapType::Perpendicular, footDistance};
                    tracking.locked = true;
                    // Kilitlenen ayak GOSTERILEN ayak olur: snap noktasi ile
                    // ekrandaki PERP isareti her zaman ayni nokta olsun.
                    perpendicularFoot = foot;
                }
            }
            // DIK BIRLESIM KOSESI: iki TP'nin izleme cizgilerinin (yatay x dusey)
            // planDA kesisimi — (P1.u, P2.v) ve (P2.u, P1.v). Noktalar FARKLI
            // KOTTA da olsa (3B cercevede uyeler farkli yukseklikte) plan kosesi
            // gecerli oldugu icin kot kapisi YOKTUR; kose, dikme ayagi gibi
            // IMLECIN duzlemine (cursorNormal) konur ki plan snap'i calissin ve
            // isaret imlecin altinda kalsin.
            const std::array<Vec3, 2> corners{
                plane.fromPlane({firstLocal.x, secondLocal.y}) + plane.normal * cursorNormal,
                plane.fromPlane({secondLocal.x, firstLocal.y}) + plane.normal * cursorNormal};
            for (const auto& corner : corners) {
                if (std::find(acquiredPoints.begin(), acquiredPoints.end(), corner) != acquiredPoints.end())
                    continue;
                if (std::find(tracking.derivedPoints.begin(), tracking.derivedPoints.end(), corner) ==
                    tracking.derivedPoints.end())
                    tracking.derivedPoints.push_back(corner);
                if (explicitObjectSnap) continue;
                const Vec2 cornerLocal = plane.toPlane(corner);
                const double distance = std::hypot(cursorLocal.x - cornerLocal.x,
                                                   cursorLocal.y - cornerLocal.y);
                if (distance <= bestDistance) {
                    bestDistance = distance;
                    tracking.result = {corner, SnapType::Intersection, distance};
                    tracking.locked = true;
                }
            }
        }
    }
    // Dikme ayagi bulunduysa: turetilmis nokta olarak goster ve imlece dik
    // kilavuz cizgisini ciz (dik aciyi gozle dogrulanabilir yapar).
    if (perpendicularFoot) {
        tracking.perpendicularPoints.push_back(*perpendicularFoot);
        tracking.guides.push_back({*perpendicularFoot, pointerPoint});
    }
    if (!explicitObjectSnap && !tracking.locked) {
        std::optional<TrackingGuide> activeAxisGuide;
        for (const auto& acquired : acquiredPoints) {
            const Vec2 acquiredLocal = plane.toPlane(acquired);
            const double acquiredNormal = normalDistance(acquired);
            const std::array<Vec3, 2> projected{
                plane.fromPlane({cursorLocal.x, acquiredLocal.y}) + plane.normal * acquiredNormal,
                plane.fromPlane({acquiredLocal.x, cursorLocal.y}) + plane.normal * acquiredNormal};
            for (const auto& point : projected) {
                const Vec2 local = plane.toPlane(point);
                const double distance = std::hypot(
                    std::hypot(cursorLocal.x - local.x, cursorLocal.y - local.y),
                    cursorNormal - acquiredNormal);
                if (distance < bestDistance - epsilon) {
                    bestDistance = distance;
                    tracking.result = {point, SnapType::Extension, distance};
                    tracking.locked = true;
                    activeAxisGuide = TrackingGuide{acquired, point};
                }
            }
        }
        if (activeAxisGuide) tracking.guides.push_back(*activeAxisGuide);
    }
    return tracking;
}

namespace {
double pointSegmentDistance(const Vec2& point, const Vec2& from, const Vec2& to) noexcept {
    const double dx = to.x - from.x;
    const double dy = to.y - from.y;
    const double lengthSquared = dx * dx + dy * dy;
    if (lengthSquared <= epsilon) return std::hypot(point.x - from.x, point.y - from.y);
    const double t = std::clamp(((point.x - from.x) * dx + (point.y - from.y) * dy) /
                                lengthSquared, 0.0, 1.0);
    return std::hypot(point.x - (from.x + t * dx), point.y - (from.y + t * dy));
}

// Işın atma: nokta (basit/cokgen) cokgen icinde mi — yuz (ucgen) isabeti icin.
bool pointInPolygon(const Vec2& point, const std::vector<Vec2>& polygon) noexcept;

template <typename Project>
std::optional<std::size_t> hitTestModel(const Vec2& cursor, const Document& document,
                                        double tolerance, Project project,
                                        const std::vector<std::size_t>* candidates = nullptr) {
    std::optional<std::size_t> bestIndex;
    double bestDistance = tolerance;
    std::vector<std::size_t> allIndices;
    if (!candidates) {
        allIndices.resize(document.models().size());
        for (std::size_t i = 0; i < allIndices.size(); ++i) allIndices[i] = i;
        candidates = &allIndices;
    }
    for (const auto index : *candidates) {
        if (!document.modelIsPickable(index)) continue;
        const auto& model = document.models()[index];
        // Yuz isabeti: 3B katilarin dolgulu yuzlerine tiklanabilir (kenar
        // testi tek basina yuz ortasini kaciriyordu — modify secilemiyordu).
        bool faceHit = false;
        for (const auto& face : model.faces()) {
            if (face.size() < 3) continue;
            std::vector<Vec2> projected;
            projected.reserve(face.size());
            bool valid = true;
            for (const auto vertexIndex : face) {
                if (vertexIndex >= model.vertices().size()) { valid = false; break; }
                projected.push_back(project(model.vertices()[vertexIndex]));
            }
            if (!valid || projected.size() < 3) continue;
            if (pointInPolygon(cursor, projected)) {
                faceHit = true;
                break;
            }
        }
        if (faceHit) {
            if (0.0 <= bestDistance) { bestDistance = 0.0; bestIndex = index; }
            continue;
        }
        for (const auto& edge : model.edges()) {
            const double distance = pointSegmentDistance(cursor, project(model.vertices()[edge.from]),
                                                         project(model.vertices()[edge.to]));
            if (distance <= bestDistance) {
                bestDistance = distance;
                bestIndex = index;
            }
        }
        if (model.edges().empty() && !model.vertices().empty()) {
            const auto point = project(model.vertices().front());
            const double distance = std::hypot(cursor.x - point.x, cursor.y - point.y);
            if (distance <= bestDistance) { bestDistance = distance; bestIndex = index; }
        }
    }
    return bestIndex;
}

struct SelectionBounds { double left, top, right, bottom; };

SelectionBounds selectionBounds(const Vec2& a, const Vec2& b) noexcept {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
}

bool pointInBounds(const Vec2& point, const SelectionBounds& bounds) noexcept {
    return point.x >= bounds.left - epsilon && point.x <= bounds.right + epsilon &&
           point.y >= bounds.top - epsilon && point.y <= bounds.bottom + epsilon;
}

double orientation(const Vec2& a, const Vec2& b, const Vec2& c) noexcept {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

// Işın atma: nokta (basit/cokgen) cokgen icinde mi — yuz (ucgen) isabeti icin.
bool pointInPolygon(const Vec2& point, const std::vector<Vec2>& polygon) noexcept {
    bool inside = false;
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const bool straddles = (polygon[i].y > point.y) != (polygon[j].y > point.y);
        if (straddles) {
            const double crossX = (polygon[j].x - polygon[i].x) *
                                      (point.y - polygon[i].y) /
                                      (polygon[j].y - polygon[i].y) +
                                  polygon[i].x;
            if (point.x < crossX) inside = !inside;
        }
    }
    return inside;
}

bool segmentsTouch(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d) noexcept {
    const double o1 = orientation(a, b, c), o2 = orientation(a, b, d);
    const double o3 = orientation(c, d, a), o4 = orientation(c, d, b);
    const auto between = [](double value, double first, double second) {
        return value >= std::min(first, second) - epsilon && value <= std::max(first, second) + epsilon;
    };
    const auto on = [&](const Vec2& p, const Vec2& q, const Vec2& r, double o) {
        return std::abs(o) <= epsilon && between(r.x, p.x, q.x) && between(r.y, p.y, q.y);
    };
    if (on(a, b, c, o1) || on(a, b, d, o2) || on(c, d, a, o3) || on(c, d, b, o4)) return true;
    return ((o1 > 0.0) != (o2 > 0.0)) && ((o3 > 0.0) != (o4 > 0.0));
}

bool segmentTouchesBounds(const Vec2& a, const Vec2& b, const SelectionBounds& bounds) noexcept {
    if (pointInBounds(a, bounds) || pointInBounds(b, bounds)) return true;
    const Vec2 topLeft{bounds.left, bounds.top}, topRight{bounds.right, bounds.top};
    const Vec2 bottomRight{bounds.right, bounds.bottom}, bottomLeft{bounds.left, bounds.bottom};
    return segmentsTouch(a, b, topLeft, topRight) || segmentsTouch(a, b, topRight, bottomRight) ||
           segmentsTouch(a, b, bottomRight, bottomLeft) || segmentsTouch(a, b, bottomLeft, topLeft);
}

template <typename Project>
std::vector<std::size_t> selectModelsInRect(const Vec2& firstCorner, const Vec2& secondCorner,
                                            const Document& document, bool crossing, Project project,
                                            const std::vector<std::size_t>* candidates = nullptr) {
    const SelectionBounds bounds = selectionBounds(firstCorner, secondCorner);
    std::vector<std::size_t> selected;
    std::vector<std::size_t> allIndices;
    if (!candidates) {
        allIndices.resize(document.models().size());
        for (std::size_t i = 0; i < allIndices.size(); ++i) allIndices[i] = i;
        candidates = &allIndices;
    }
    for (const auto index : *candidates) {
        if (!document.modelIsPickable(index)) continue;
        const auto& model = document.models()[index];
        const bool allInside = !model.vertices().empty() &&
            std::all_of(model.vertices().begin(), model.vertices().end(), [&](const Vec3& vertex) {
                return pointInBounds(project(vertex), bounds);
            });
        bool touches = allInside;
        if (crossing && !touches) {
            touches = std::any_of(model.edges().begin(), model.edges().end(), [&](const Edge& edge) {
                return segmentTouchesBounds(project(model.vertices()[edge.from]),
                                            project(model.vertices()[edge.to]), bounds);
            });
            if (!touches && model.edges().empty()) {
                touches = std::any_of(model.vertices().begin(), model.vertices().end(), [&](const Vec3& vertex) {
                    return pointInBounds(project(vertex), bounds);
                });
            }
        }
        if (crossing ? touches : allInside) selected.push_back(index);
    }
    return selected;
}

template <typename Project>
std::optional<Vec3> crossingSelectionPickPoint(const WireframeModel& model,
                                               const Vec2& firstCorner, const Vec2& secondCorner,
                                               Project project) {
    if (model.vertices().size() != 2 || model.edges().size() != 1 ||
        model.edges().front() != Edge{0, 1}) return std::nullopt;
    const SelectionBounds bounds = selectionBounds(firstCorner, secondCorner);
    const Vec3& start = model.vertices()[0];
    const Vec3& end = model.vertices()[1];
    const Vec2 a = project(start);
    const Vec2 b = project(end);
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    double lower = 0.0;
    double upper = 1.0;
    const auto clip = [&](double p, double q) {
        if (std::abs(p) <= epsilon) return q >= -epsilon;
        const double ratio = q / p;
        if (p < 0.0) lower = std::max(lower, ratio);
        else upper = std::min(upper, ratio);
        return lower <= upper + epsilon;
    };
    if (!clip(-dx, a.x - bounds.left) || !clip(dx, bounds.right - a.x) ||
        !clip(-dy, a.y - bounds.top) || !clip(dy, bounds.bottom - a.y)) return std::nullopt;
    const double parameter = std::clamp((lower + upper) * 0.5, 0.0, 1.0);
    return start + (end - start) * parameter;
}
}

std::optional<std::size_t> hitTestModel2D(const Vec3& cursor, const Document& document,
                                         double tolerance) {
    const auto nearby = document.query2D({cursor.x - tolerance, cursor.y - tolerance, cursor.z},
                                         {cursor.x + tolerance, cursor.y + tolerance, cursor.z});
    return hitTestModel({cursor.x, cursor.y}, document, tolerance,
                        [](const Vec3& point) { return Vec2{point.x, point.y}; }, &nearby);
}

std::optional<std::size_t> hitTestModel3D(const Vec2& cursor, const Document& document,
                                         const Camera& camera, int viewportWidth, int viewportHeight,
                                         double tolerancePixels) {
    // Spatial prefilter: only models whose projected bounds are within the pixel
    // tolerance of the cursor can possibly contain a hit edge. The projected-bounds
    // test is a conservative superset of the per-edge distance test, so results are
    // identical to a full scan (candidate order stays sorted ascending, preserving
    // the <= tie-break that prefers the highest model index).
    const auto nearby = projectedCandidates(cursor, document, camera, viewportWidth,
                                            viewportHeight, tolerancePixels);
    return hitTestModel(cursor, document, tolerancePixels, [&](const Vec3& point) {
        return camera.project(point, viewportWidth, viewportHeight);
    }, &nearby);
}

std::optional<std::size_t> hitTestModelCandidates2D(const Vec3& cursor, const Document& document,
                                                    double tolerance,
                                                    const std::vector<std::size_t>& candidates) {
    return hitTestModel(Vec2{cursor.x, cursor.y}, document, tolerance,
                        [](const Vec3& point) { return Vec2{point.x, point.y}; }, &candidates);
}

std::optional<std::size_t> hitTestModelCandidates3D(const Vec2& cursor, const Document& document,
                                                    const Camera& camera, int viewportWidth,
                                                    int viewportHeight, double tolerancePixels,
                                                    const std::vector<std::size_t>& candidates) {
    return hitTestModel(cursor, document, tolerancePixels,
                        [&](const Vec3& point) {
                            return camera.project(point, viewportWidth, viewportHeight);
                        },
                        &candidates);
}

CutPickGeometry cutModifierPickGeometry(const CutModifier& mod,
                                        const Bounds3& targetBounds) noexcept {
    CutPickGeometry out;
    switch (mod.kind) {
    case CutKind::PolygonCut:
        out.polygon = mod.polygon;
        out.isSegment = false;
        break;
    case CutKind::LineCut:
        if (mod.polygon.size() >= 2)
            out.polygon.assign(mod.polygon.begin(), mod.polygon.begin() + 2);
        out.isSegment = true;
        break;
    case CutKind::PlaneCut:
    case CutKind::Fitting: {
        const double nl = std::hypot(mod.planeNormal.x, mod.planeNormal.y, mod.planeNormal.z);
        if (!(nl > 1e-9)) break;
        // Hedef kutusundan turetilen sonlu dikdortgen (renderer drawCutPlanes
        // ile AYNI yari-boyut kurali: max extent * 0.75, alt sinir 500 mm).
        double half = 500.0;
        const double extent =
            std::max({std::abs(targetBounds.maximum.x - targetBounds.minimum.x),
                      std::abs(targetBounds.maximum.y - targetBounds.minimum.y),
                      std::abs(targetBounds.maximum.z - targetBounds.minimum.z)});
        if (extent > 0.0) half = extent * 0.75;
        const WorkPlane plane =
            WorkPlane::fromAxisAndPoint(mod.planeOrigin, mod.planeOrigin + mod.planeNormal);
        out.polygon = {plane.fromPlane({-half, -half}), plane.fromPlane({half, -half}),
                       plane.fromPlane({half, half}), plane.fromPlane({-half, half})};
        out.isSegment = false;
        break;
    }
    case CutKind::BooleanCut:
    default:
        break; // BooleanCut: ayri MODEL olarak secilir (burada sekil yok)
    }
    return out;
}

std::optional<std::size_t> hitTestCutModifier2D(const Vec3& cursor, const Document& document,
                                                double tolerance, bool includeSourceBound) {
    const auto& mods = document.cutModifiers();
    // GORUNUM AYARLARI: kesme nesneleri gizliyse secilemez/hover edilmez.
    if (!document.displayFilter().isVisible(DisplayCategory::Cuts)) return std::nullopt;
    std::optional<std::size_t> best;
    double bestDistance = tolerance;
    const Vec2 c{cursor.x, cursor.y};
    for (std::size_t i = 0; i < mods.size(); ++i) {
        const auto& raw = mods[i];
        if (!raw.enabled || raw.hidden) continue;
        // P6: kaynaga BAGLI (source var + kaynak varlik mevcut) modifier bagimsiz
        // secilemez — kaynak nesne (duzlem/cizgi/3DFACE) kesme nesnesinin
        // KENDISIDIR. Secim/tasima/silme kaynak nesne uzerinden yapilir.
        // P8 (Alt+sol tik yon tersi) kaynak-bagli modifier'i DA bulmali; o yuzden
        // includeSourceBound=true iken bu atlama devre disi birakilir.
        if (!includeSourceBound && raw.source != kInvalidEntityId &&
            document.indexOfEntity(raw.source)) continue;
        // P6: kaynaktan GUNCEL geometriyi cozumle (tasinan duzlem/cizgi isabet eder).
        const CutModifier mod = resolveCutModifierSource(raw, document);
        Bounds3 targetBounds{};
        if (const auto t = document.indexOfEntity(mod.target)) {
            if (*t < document.modelBounds().size()) targetBounds = document.modelBounds()[*t];
        }
        const auto geo = cutModifierPickGeometry(mod, targetBounds);
        if (geo.polygon.empty()) continue;
        const auto project = [](const Vec3& p) { return Vec2{p.x, p.y}; };
        if (geo.isSegment) {
            if (geo.polygon.size() != 2) continue;
            const double d = pointSegmentDistance(c, project(geo.polygon[0]), project(geo.polygon[1]));
            if (d <= bestDistance) { bestDistance = d; best = i; }
            continue;
        }
        if (geo.polygon.size() < 3) continue;
        std::vector<Vec2> projected;
        projected.reserve(geo.polygon.size());
        for (const auto& p : geo.polygon) projected.push_back(project(p));
        if (pointInPolygon(c, projected)) return i; // ic isabet: kesin
        for (std::size_t k = 0; k < projected.size(); ++k) {
            const double d = pointSegmentDistance(c, projected[k], projected[(k + 1) % projected.size()]);
            if (d <= bestDistance) { bestDistance = d; best = i; }
        }
    }
    return best;
}

std::optional<std::size_t> hitTestCutModifier3D(const Vec2& cursor, const Document& document,
                                                const Camera& camera, int viewportWidth,
                                                int viewportHeight, double tolerancePixels,
                                                bool includeSourceBound) {
    const auto& mods = document.cutModifiers();
    // GORUNUM AYARLARI: kesme nesneleri gizliyse secilemez/hover edilmez.
    if (!document.displayFilter().isVisible(DisplayCategory::Cuts)) return std::nullopt;
    std::optional<std::size_t> best;
    double bestDistance = tolerancePixels;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        const auto& raw = mods[i];
        if (!raw.enabled || raw.hidden) continue;
        // P6: kaynaga BAGLI (source var + kaynak varlik mevcut) modifier bagimsiz
        // secilemez — kaynak nesne (duzlem/cizgi/3DFACE) kesme nesnesinin
        // KENDISIDIR. Secim/tasima/silme kaynak nesne uzerinden yapilir.
        // P8 (Alt+sol tik yon tersi) kaynak-bagli modifier'i DA bulmali; o yuzden
        // includeSourceBound=true iken bu atlama devre disi birakilir.
        if (!includeSourceBound && raw.source != kInvalidEntityId &&
            document.indexOfEntity(raw.source)) continue;
        // P6: kaynaktan GUNCEL geometriyi cozumle (tasinan duzlem/cizgi isabet eder).
        const CutModifier mod = resolveCutModifierSource(raw, document);
        Bounds3 targetBounds{};
        if (const auto t = document.indexOfEntity(mod.target)) {
            if (*t < document.modelBounds().size()) targetBounds = document.modelBounds()[*t];
        }
        const auto geo = cutModifierPickGeometry(mod, targetBounds);
        if (geo.polygon.empty()) continue;
        const auto project = [&](const Vec3& p) {
            return camera.project(p, viewportWidth, viewportHeight);
        };
        if (geo.isSegment) {
            if (geo.polygon.size() != 2) continue;
            const double d = pointSegmentDistance(cursor, project(geo.polygon[0]),
                                                 project(geo.polygon[1]));
            if (d <= bestDistance) { bestDistance = d; best = i; }
            continue;
        }
        if (geo.polygon.size() < 3) continue;
        std::vector<Vec2> projected;
        projected.reserve(geo.polygon.size());
        for (const auto& p : geo.polygon) projected.push_back(project(p));
        if (pointInPolygon(cursor, projected)) return i; // ic isabet: kesin
        for (std::size_t k = 0; k < projected.size(); ++k) {
            const double d = pointSegmentDistance(cursor, projected[k],
                                                  projected[(k + 1) % projected.size()]);
            if (d <= bestDistance) { bestDistance = d; best = i; }
        }
    }
    return best;
}

std::vector<std::size_t> selectModelsInRect2D(const Vec3& firstCorner, const Vec3& secondCorner,
                                              const Document& document, bool crossing) {
    const auto nearby = document.query2D(firstCorner, secondCorner);
    return selectModelsInRect({firstCorner.x, firstCorner.y}, {secondCorner.x, secondCorner.y},
                              document, crossing,
                              [](const Vec3& point) { return Vec2{point.x, point.y}; }, &nearby);
}

std::vector<std::size_t> selectModelsInRect3D(const Vec2& firstCorner, const Vec2& secondCorner,
                                              const Document& document, const Camera& camera,
                                              int viewportWidth, int viewportHeight, bool crossing) {
    // Spatial prefilter: any model that is fully inside or crossing the screen rect
    // must have a projected bounding box that overlaps the rect (superset), so the
    // BVH query returns the same selected vector as a full scan, in the same sorted
    // ascending order. When the rect covers a large fraction of the viewport the
    // prefilter returns nearly every model and adds traversal + sort overhead on top
    // of the same per-vertex work, so a direct scan is used instead (same results).
    const SelectionBounds bounds = selectionBounds(firstCorner, secondCorner);
    const double rectArea = std::max(0.0, bounds.right - bounds.left) *
                            std::max(0.0, bounds.bottom - bounds.top);
    const double viewportArea = static_cast<double>(viewportWidth) *
                                static_cast<double>(viewportHeight);
    const auto scan = [&] {
        return selectModelsInRect(firstCorner, secondCorner, document, crossing,
                                  [&](const Vec3& point) {
            return camera.project(point, viewportWidth, viewportHeight);
        });
    };
    if (viewportArea <= 0.0 || rectArea >= 0.06 * viewportArea) return scan();
    const double screenScale = cameraScreenScale(camera);
    const auto candidates = document.queryBounds([&](const Bounds3& bound) {
        const ProjectedSphere sphere = projectedSphere(bound, camera, viewportWidth,
                                                       viewportHeight, screenScale);
        const double pad = sphere.screenRadius + epsilon;
        return sphere.center.x >= bounds.left - pad && sphere.center.x <= bounds.right + pad &&
               sphere.center.y >= bounds.top - pad && sphere.center.y <= bounds.bottom + pad;
    });
    return selectModelsInRect(firstCorner, secondCorner, document, crossing,
                              [&](const Vec3& point) {
        return camera.project(point, viewportWidth, viewportHeight);
    }, &candidates);
}

std::optional<Vec3> crossingSelectionPickPoint2D(const WireframeModel& model,
                                                 const Vec3& firstCorner, const Vec3& secondCorner) {
    return crossingSelectionPickPoint(model, {firstCorner.x, firstCorner.y},
                                      {secondCorner.x, secondCorner.y},
                                      [](const Vec3& point) { return Vec2{point.x, point.y}; });
}

std::optional<Vec3> crossingSelectionPickPoint3D(const WireframeModel& model,
                                                 const Vec2& firstCorner, const Vec2& secondCorner,
                                                 const Camera& camera, int viewportWidth,
                                                 int viewportHeight) {
    return crossingSelectionPickPoint(model, firstCorner, secondCorner, [&](const Vec3& point) {
        return camera.project(point, viewportWidth, viewportHeight);
    });
}

std::optional<WireframeModel> offsetModel2D(const WireframeModel& source, double distance,
                                            const Vec3& sidePoint) {
    if (!std::isfinite(distance) || distance <= epsilon) return std::nullopt;
    if (source.analyticCenter() && source.analyticRadius()) {
        const Vec3 center = *source.analyticCenter();
        const double radius = *source.analyticRadius();
        const bool outside = distance2D(sidePoint, center) >= radius;
        const double offsetRadius = outside ? radius + distance : radius - distance;
        if (offsetRadius <= epsilon) return std::nullopt;
        WireframeModel result = WireframeModel::circle(center, offsetRadius,
            std::max<std::size_t>(3, source.vertices().size()));
        result.setProperties(source.properties());
        return result;
    }
    const auto& vertices = source.vertices();
    const auto& edges = source.edges();
    const std::size_t n = vertices.size();
    if (n < 2 || edges.empty()) return std::nullopt;

    const bool singleSegment = n == 2 && edges.size() == 1 && edges.front() == Edge{0, 1};
    bool chain = singleSegment;
    bool closed = false;
    if (!singleSegment) {
        chain = true;
        for (std::size_t i = 0; i + 1 < edges.size(); ++i)
            if (edges[i] != Edge{i, i + 1}) { chain = false; break; }
        if (chain && edges.size() == n) {
            closed = edges.back() == Edge{n - 1, 0};
            chain = chain && edges.back() == Edge{n - 1, 0};
        }
    }
    if (!chain) return std::nullopt;

    // Her segmentin ofset doğrusu (tıklanan tarafa göre paralel)
    struct OffsetLine { Vec3 a; Vec3 b; };
    std::vector<OffsetLine> lines;
    lines.reserve(edges.size());
    for (const auto& edge : edges) {
        const Vec3& from = vertices[edge.from];
        const Vec3& to = vertices[edge.to];
        const double dx = to.x - from.x;
        const double dy = to.y - from.y;
        const double length = std::hypot(dx, dy);
        if (length <= epsilon) return std::nullopt;
        const double side = dx * (sidePoint.y - from.y) - dy * (sidePoint.x - from.x);
        if (std::abs(side) <= epsilon) return std::nullopt;
        const double sign = side > 0.0 ? 1.0 : -1.0;
        const Vec3 displacement{-dy * sign * distance / length,
                                 dx * sign * distance / length, 0.0};
        lines.push_back({from + displacement, to + displacement});
    }

    if (singleSegment) {
        WireframeModel result = WireframeModel::line(lines.front().a, lines.front().b);
        result.setProperties(source.properties());
        return result;
    }

    // Köşe birleştirme: komşu ofset doğrularının kesişimi (miter); paralelse uç nokta
    const auto intersect = [](const OffsetLine& l1, const OffsetLine& l2) -> Vec3 {
        const double r1x = l1.b.x - l1.a.x;
        const double r1y = l1.b.y - l1.a.y;
        const double r2x = l2.b.x - l2.a.x;
        const double r2y = l2.b.y - l2.a.y;
        const double denom = r1x * r2y - r1y * r2x;
        if (std::abs(denom) <= epsilon) return l1.b;
        const double t = ((l2.a.x - l1.a.x) * r2y - (l2.a.y - l1.a.y) * r2x) / denom;
        return {l1.a.x + t * r1x, l1.a.y + t * r1y, l1.a.z};
    };

    std::vector<Vec3> offsetVertices;
    offsetVertices.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool hasPrev = closed || i > 0;
        const bool hasNext = closed || i + 1 < n;
        if (hasPrev && hasNext) {
            const std::size_t prevEdge = closed && i == 0 ? edges.size() - 1 : i - 1;
            offsetVertices.push_back(intersect(lines[prevEdge], lines[i]));
        } else if (i == 0) {
            offsetVertices.push_back(lines.front().a);
        } else {
            offsetVertices.push_back(lines.back().b);
        }
    }

    WireframeModel result;
    if (closed) {
        std::vector<Edge> closedEdges;
        closedEdges.reserve(n);
        for (std::size_t i = 0; i < n; ++i) closedEdges.push_back(Edge{i, (i + 1) % n});
        result = WireframeModel{offsetVertices, closedEdges};
    } else {
        result = WireframeModel::polyline(offsetVertices);
    }
    result.setProperties(source.properties());
    return result;
}

std::optional<WireframeModel> mirrorModel2D(const WireframeModel& source, const Vec3& axisStart,
                                            const Vec3& axisEnd) {
    const double axisX = axisEnd.x - axisStart.x;
    const double axisY = axisEnd.y - axisStart.y;
    const double lengthSquared = axisX * axisX + axisY * axisY;
    if (lengthSquared <= epsilon * epsilon) return std::nullopt;
    const auto reflect = [&](const Vec3& point) {
        const double projection = ((point.x - axisStart.x) * axisX +
                                   (point.y - axisStart.y) * axisY) / lengthSquared;
        const double closestX = axisStart.x + projection * axisX;
        const double closestY = axisStart.y + projection * axisY;
        return Vec3{2.0 * closestX - point.x, 2.0 * closestY - point.y, point.z};
    };

    WireframeModel result;
    if (source.isPointEntity() && !source.vertices().empty()) {
        result = WireframeModel::point(reflect(source.vertices().front()));
    } else if (source.isFace3D() && source.vertices().size() == 4) {
        result = WireframeModel::face3D({reflect(source.vertices()[0]), reflect(source.vertices()[1]),
                                         reflect(source.vertices()[2]), reflect(source.vertices()[3])});
    } else if (source.analyticCenter() && source.analyticRadius()) {
        result = WireframeModel::circle(reflect(*source.analyticCenter()), *source.analyticRadius(),
                                        std::max<std::size_t>(3, source.vertices().size()));
    } else {
        std::vector<Vec3> vertices;
        vertices.reserve(source.vertices().size());
        for (const auto& vertex : source.vertices()) vertices.push_back(reflect(vertex));
        result = WireframeModel(std::move(vertices), source.edges(), source.faces());
    }
    auto props = source.properties();
    if (!props.profileName.empty()) {
        // Yansitilan katinin eksen koordinatlari da yansitilir: aksi halde
        // rotasyon/degistirme islemi katiyi ESKI konumda yeniden uretir.
        const Vec3 from{props.axisFromX, props.axisFromY, props.axisFromZ};
        const Vec3 to{props.axisToX, props.axisToY, props.axisToZ};
        const Vec3 rf = reflect(from);
        const Vec3 rt = reflect(to);
        props.axisFromX = rf.x; props.axisFromY = rf.y; props.axisFromZ = rf.z;
        props.axisToX = rt.x; props.axisToY = rt.y; props.axisToZ = rt.z;
        // Referans normal de yansitilir (yansima dogrusal kismi; z korunur) —
        // gumball cercevesi aynali katiyla ortussun.
        const Vec3 n{props.sectionNormalX, props.sectionNormalY, props.sectionNormalZ};
        const double np = (n.x * axisX + n.y * axisY) / lengthSquared;
        props.sectionNormalX = 2.0 * np * axisX - n.x;
        props.sectionNormalY = 2.0 * np * axisY - n.y;
        props.sectionNormalZ = n.z;
    }
    result.setProperties(std::move(props));
    return result;
}

std::vector<WireframeModel> linearArray2D(const WireframeModel& source, std::size_t itemCount,
                                          const Vec3& spacing) {
    std::vector<WireframeModel> copies;
    if (itemCount < 2 || (std::abs(spacing.x) <= epsilon && std::abs(spacing.y) <= epsilon &&
                          std::abs(spacing.z) <= epsilon)) return copies;
    copies.reserve(itemCount - 1);
    for (std::size_t index = 1; index < itemCount; ++index) {
        copies.push_back(source);
        const Vec3 shift = spacing * static_cast<double>(index);
        copies.back().translate(shift);
        auto props = copies.back().properties();
        if (!props.profileName.empty()) {
            // Kopyanin sakli ekseni de kaydirilir (rotasyon sonrasi
            // kopya eski yerde yeniden uretilmesin).
            props.axisFromX += shift.x; props.axisFromY += shift.y;
            props.axisFromZ += shift.z;
            props.axisToX += shift.x; props.axisToY += shift.y;
            props.axisToZ += shift.z;
            copies.back().setProperties(std::move(props));
        }
    }
    return copies;
}

std::vector<WireframeModel> polarArray2D(const WireframeModel& source, std::size_t itemCount,
                                         const Vec3& center) {
    std::vector<WireframeModel> copies;
    if (itemCount < 2) return copies;
    copies.reserve(itemCount - 1);
    const double step = 2.0 * std::numbers::pi / static_cast<double>(itemCount);
    for (std::size_t index = 1; index < itemCount; ++index) {
        copies.push_back(source);
        const double angle = step * static_cast<double>(index);
        copies.back().rotateAroundZ(center, angle);
        auto props = copies.back().properties();
        if (!props.profileName.empty()) {
            // Donen kopyanin sakli ekseni de ayni aciyla dondurulur.
            const auto rotatePt = [&](Vec3 p) {
                const double dx = p.x - center.x;
                const double dy = p.y - center.y;
                const double cosA = std::cos(angle);
                const double sinA = std::sin(angle);
                return Vec3{center.x + dx * cosA - dy * sinA,
                            center.y + dx * sinA + dy * cosA, p.z};
            };
            const Vec3 rf = rotatePt(Vec3{props.axisFromX, props.axisFromY, props.axisFromZ});
            const Vec3 rt = rotatePt(Vec3{props.axisToX, props.axisToY, props.axisToZ});
            props.axisFromX = rf.x; props.axisFromY = rf.y; props.axisFromZ = rf.z;
            props.axisToX = rt.x; props.axisToY = rt.y; props.axisToZ = rt.z;
            // Referans normal de ayni aciyla Z etrafinda doner (z sabit).
            const Vec3 n{props.sectionNormalX, props.sectionNormalY, props.sectionNormalZ};
            const double c = std::cos(angle), s = std::sin(angle);
            props.sectionNormalX = n.x * c - n.y * s;
            props.sectionNormalY = n.x * s + n.y * c;
            props.sectionNormalZ = n.z;
            copies.back().setProperties(std::move(props));
        }
    }
    return copies;
}

std::optional<std::vector<WireframeModel>> trimLine2D(
    const WireframeModel& source, const std::vector<WireframeModel>& boundaries,
    const Vec3& pickPoint) {
    // Trims single-segment lines as well as multi-segment open curves (polyline,
    // rectangle) and closed loops (circle, rectangle): the picked sub-curve is
    // removed and the remaining piece(s) are returned. Points and 3D faces are
    // not trimmable. Curve positions are encoded as edgeIndex + localT, so edge
    // e spans [e, e+1] and the whole curve spans [0, segmentCount].
    const auto& vertices = source.vertices();
    const auto& edges = source.edges();
    if (source.isPointEntity() || source.isFace3D()) return std::nullopt;
    if (vertices.size() < 2 || edges.empty()) return std::nullopt;
    const std::size_t segmentCount = edges.size();
    const double curveLength = static_cast<double>(segmentCount);
    const bool closed = segmentCount >= 2 && edges.back().to == 0;

    std::vector<double> cuts;
    for (std::size_t edgeIndex = 0; edgeIndex < segmentCount; ++edgeIndex) {
        if (edges[edgeIndex].from >= vertices.size() || edges[edgeIndex].to >= vertices.size()) continue;
        const Vec3& a = vertices[edges[edgeIndex].from];
        const Vec3& b = vertices[edges[edgeIndex].to];
        const Vec3 ab = b - a;
        const double lengthSquared = dot2D(ab, ab);
        if (lengthSquared <= epsilon * epsilon) continue;
        for (const auto& boundary : boundaries) {
            for (const auto& boundaryEdge : boundary.edges()) {
                if (boundaryEdge.from >= boundary.vertices().size() ||
                    boundaryEdge.to >= boundary.vertices().size()) continue;
                const auto intersection = segmentIntersection(a, b,
                    boundary.vertices()[boundaryEdge.from], boundary.vertices()[boundaryEdge.to]);
                if (!intersection) continue;
                const double localT = dot2D(*intersection - a, ab) / lengthSquared;
                if (localT > epsilon && localT < 1.0 - epsilon)
                    cuts.push_back(static_cast<double>(edgeIndex) + localT);
            }
        }
    }
    if (cuts.empty()) return std::nullopt;
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double left, double right) {
        return std::abs(left - right) <= epsilon;
    }), cuts.end());
    if (closed && cuts.size() >= 2) {
        // Cuts at the start/end wrap of a closed loop describe the same point.
        if (cuts.front() <= epsilon && curveLength - cuts.back() <= epsilon) cuts.erase(cuts.begin());
    }
    if (closed && cuts.size() < 2) return std::nullopt;

    // Picked location: closest point on the whole curve (2D).
    double pickedPosition = 0.0;
    {
        double bestDistanceSquared = std::numeric_limits<double>::infinity();
        for (std::size_t edgeIndex = 0; edgeIndex < segmentCount; ++edgeIndex) {
            if (edges[edgeIndex].from >= vertices.size() || edges[edgeIndex].to >= vertices.size()) continue;
            const Vec3& a = vertices[edges[edgeIndex].from];
            const Vec3& b = vertices[edges[edgeIndex].to];
            const Vec3 ab = b - a;
            const double lengthSquared = dot2D(ab, ab);
            const double localT = lengthSquared <= epsilon * epsilon ? 0.0
                : std::clamp(dot2D(pickPoint - a, ab) / lengthSquared, 0.0, 1.0);
            const Vec3 closest = a + ab * localT;
            const double distanceSquared = dot2D(pickPoint - closest, pickPoint - closest);
            if (distanceSquared < bestDistanceSquared) {
                bestDistanceSquared = distanceSquared;
                pickedPosition = static_cast<double>(edgeIndex) + localT;
            }
        }
    }

    const auto buildPiece = [&](double from, double to) {
        const auto pointAt = [&](double position) {
            double g = closed ? std::fmod(position, curveLength)
                              : std::clamp(position, 0.0, curveLength);
            if (g < 0.0) g += curveLength;
            std::size_t edgeIndex = static_cast<std::size_t>(std::floor(g));
            if (edgeIndex >= segmentCount) edgeIndex = segmentCount - 1;
            const double localT = std::clamp(g - static_cast<double>(edgeIndex), 0.0, 1.0);
            const Vec3& a = vertices[edges[edgeIndex].from];
            const Vec3& b = vertices[edges[edgeIndex].to];
            return a + (b - a) * localT;
        };
        std::vector<Vec3> pieceVertices;
        pieceVertices.push_back(pointAt(from));
        double cursor = from;
        std::size_t guard = 0;
        while (to - cursor > epsilon && guard++ < segmentCount + 2) {
            const std::size_t edgeIndex = static_cast<std::size_t>(std::floor(cursor));
            const double edgeEnd = static_cast<double>(edgeIndex + 1);
            if (edgeEnd > to - epsilon) break;
            pieceVertices.push_back(vertices[edges[edgeIndex % segmentCount].to]);
            cursor = edgeEnd;
        }
        const Vec3 tail = pointAt(to);
        if (pieceVertices.size() < 2 || !(pieceVertices.back() == tail)) pieceVertices.push_back(tail);
        std::vector<Edge> pieceEdges;
        pieceEdges.reserve(pieceVertices.size() - 1);
        for (std::size_t i = 0; i + 1 < pieceVertices.size(); ++i)
            pieceEdges.push_back({i, i + 1});
        WireframeModel piece(std::move(pieceVertices), std::move(pieceEdges));
        piece.setProperties(source.properties());
        return piece;
    };

    std::vector<WireframeModel> result;
    if (!closed) {
        const auto upper = std::upper_bound(cuts.begin(), cuts.end(), pickedPosition);
        if (upper == cuts.begin()) {
            result.push_back(buildPiece(cuts.front(), curveLength));
        } else if (upper == cuts.end()) {
            result.push_back(buildPiece(0.0, cuts.back()));
        } else {
            result.push_back(buildPiece(0.0, *std::prev(upper)));
            result.push_back(buildPiece(*upper, curveLength));
        }
        return result;
    }

    // Closed loop: the removed arc is the one containing the pick; the
    // complementary arc (possibly wrapping past the start vertex) is kept.
    const double origin = cuts.front();
    std::vector<double> unwrapped;
    unwrapped.reserve(cuts.size());
    for (const double position : cuts) unwrapped.push_back(position - origin);
    double picked = pickedPosition - origin;
    if (picked < 0.0) picked += curveLength;
    const std::size_t count = unwrapped.size();
    const auto upper = std::upper_bound(unwrapped.begin(), unwrapped.end(), picked);
    std::size_t index = static_cast<std::size_t>(upper - unwrapped.begin());
    if (index == 0) index = count;
    --index;
    if (index == count - 1) {
        // Removed arc crosses the start vertex: kept arc runs between the
        // first and last cuts without wrapping.
        result.push_back(buildPiece(cuts.front(), cuts.back()));
    } else {
        // Removed arc lies between two interior cuts: kept arc wraps past
        // the start vertex from cuts[index+1] to cuts[index] + curveLength.
        result.push_back(buildPiece(cuts[index + 1], cuts[index] + curveLength));
    }
    return result;
}

std::optional<WireframeModel> extendLine2D(
    const WireframeModel& source, const std::vector<WireframeModel>& boundaries,
    const Vec3& pickPoint) {
    if (source.vertices().size() != 2 || source.edges().size() != 1 ||
        source.edges().front() != Edge{0, 1}) return std::nullopt;
    const Vec3& start = source.vertices()[0];
    const Vec3& end = source.vertices()[1];
    const Vec3 direction = end - start;
    const double lengthSquared = dot2D(direction, direction);
    if (lengthSquared <= epsilon * epsilon) return std::nullopt;
    const double picked = dot2D(pickPoint - start, direction) / lengthSquared;
    const bool extendStart = picked <= 0.5;
    std::optional<double> best;

    for (const auto& boundary : boundaries) {
        for (const auto& edge : boundary.edges()) {
            if (edge.from >= boundary.vertices().size() || edge.to >= boundary.vertices().size()) continue;
            const Vec3& first = boundary.vertices()[edge.from];
            const Vec3& second = boundary.vertices()[edge.to];
            const double sx = second.x - first.x;
            const double sy = second.y - first.y;
            const double denominator = direction.x * sy - direction.y * sx;
            if (std::abs(denominator) <= epsilon) continue;
            const double dx = first.x - start.x;
            const double dy = first.y - start.y;
            const double targetParameter = (dx * sy - dy * sx) / denominator;
            const double boundaryParameter = (dx * direction.y - dy * direction.x) / denominator;
            if (boundaryParameter < -epsilon || boundaryParameter > 1.0 + epsilon) continue;
            const double targetZ = start.z + targetParameter * direction.z;
            const double boundaryZ = first.z + boundaryParameter * (second.z - first.z);
            if (std::abs(targetZ - boundaryZ) > 1e-7) continue;
            if (extendStart && targetParameter < -epsilon &&
                (!best || targetParameter > *best)) best = targetParameter;
            if (!extendStart && targetParameter > 1.0 + epsilon &&
                (!best || targetParameter < *best)) best = targetParameter;
        }
    }
    if (!best) return std::nullopt;
    auto result = extendStart
        ? WireframeModel::line(start + direction * *best, end)
        : WireframeModel::line(start, start + direction * *best);
    result.setProperties(source.properties());
    return result;
}

namespace {
Vec3 toPlaneCoordinates(const Vec3& point, const WorkPlane& plane) noexcept {
    const Vec3 delta = point - plane.origin;
    const Vec2 planar = plane.toPlane(point);
    return {planar.x, planar.y,
            delta.x * plane.normal.x + delta.y * plane.normal.y + delta.z * plane.normal.z};
}

Vec3 fromPlaneCoordinates(const Vec3& point, const WorkPlane& plane) noexcept {
    return plane.origin + plane.u * point.x + plane.v * point.y + plane.normal * point.z;
}

WireframeModel modelToPlaneCoordinates(const WireframeModel& source, const WorkPlane& plane) {
    WireframeModel result;
    if (source.isPointEntity() && !source.vertices().empty()) {
        result = WireframeModel::point(toPlaneCoordinates(source.vertices().front(), plane));
    } else if (source.isFace3D() && source.vertices().size() == 4) {
        result = WireframeModel::face3D({toPlaneCoordinates(source.vertices()[0], plane),
                                         toPlaneCoordinates(source.vertices()[1], plane),
                                         toPlaneCoordinates(source.vertices()[2], plane),
                                         toPlaneCoordinates(source.vertices()[3], plane)});
    } else if (source.analyticCenter() && source.analyticRadius()) {
        result = WireframeModel::circle(toPlaneCoordinates(*source.analyticCenter(), plane),
                                        *source.analyticRadius(),
                                        std::max<std::size_t>(3, source.vertices().size()));
    } else {
        std::vector<Vec3> vertices;
        vertices.reserve(source.vertices().size());
        for (const auto& vertex : source.vertices())
            vertices.push_back(toPlaneCoordinates(vertex, plane));
        result = WireframeModel(std::move(vertices), source.edges(), source.faces());
    }
    result.setProperties(source.properties());
    return result;
}

WireframeModel modelFromPlaneCoordinates(const WireframeModel& source, const WorkPlane& plane) {
    WireframeModel result;
    if (source.isPointEntity() && !source.vertices().empty()) {
        result = WireframeModel::point(fromPlaneCoordinates(source.vertices().front(), plane));
    } else if (source.isFace3D() && source.vertices().size() == 4) {
        result = WireframeModel::face3D({fromPlaneCoordinates(source.vertices()[0], plane),
                                         fromPlaneCoordinates(source.vertices()[1], plane),
                                         fromPlaneCoordinates(source.vertices()[2], plane),
                                         fromPlaneCoordinates(source.vertices()[3], plane)});
    } else if (source.analyticCenter() && source.analyticRadius()) {
        const Vec3 localCenter = *source.analyticCenter();
        WorkPlane shiftedPlane = plane;
        shiftedPlane.origin = shiftedPlane.origin + shiftedPlane.normal * localCenter.z;
        result = WireframeModel::circleOnPlane(shiftedPlane, {localCenter.x, localCenter.y},
                                               *source.analyticRadius(),
                                               std::max<std::size_t>(3, source.vertices().size()));
    } else {
        std::vector<Vec3> vertices;
        vertices.reserve(source.vertices().size());
        for (const auto& vertex : source.vertices())
            vertices.push_back(fromPlaneCoordinates(vertex, plane));
        result = WireframeModel(std::move(vertices), source.edges(), source.faces());
    }
    result.setProperties(source.properties());
    return result;
}

std::vector<WireframeModel> modelsToPlaneCoordinates(const std::vector<WireframeModel>& source,
                                                     const WorkPlane& plane) {
    std::vector<WireframeModel> result;
    result.reserve(source.size());
    for (const auto& model : source) result.push_back(modelToPlaneCoordinates(model, plane));
    return result;
}
} // namespace

bool projectedBoundsIntersectsViewport(const Bounds3& bounds, const Camera& camera,
                                       int viewportWidth, int viewportHeight,
                                       double marginPixels) {
    if (viewportWidth <= 0 || viewportHeight <= 0) return false;
    const std::array<Vec3, 8> corners{{
        {bounds.minimum.x, bounds.minimum.y, bounds.minimum.z},
        {bounds.maximum.x, bounds.minimum.y, bounds.minimum.z},
        {bounds.minimum.x, bounds.maximum.y, bounds.minimum.z},
        {bounds.maximum.x, bounds.maximum.y, bounds.minimum.z},
        {bounds.minimum.x, bounds.minimum.y, bounds.maximum.z},
        {bounds.maximum.x, bounds.minimum.y, bounds.maximum.z},
        {bounds.minimum.x, bounds.maximum.y, bounds.maximum.z},
        {bounds.maximum.x, bounds.maximum.y, bounds.maximum.z},
    }};
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    for (const auto& corner : corners) {
        const Vec2 projected = camera.project(corner, viewportWidth, viewportHeight);
        minX = std::min(minX, projected.x);
        minY = std::min(minY, projected.y);
        maxX = std::max(maxX, projected.x);
        maxY = std::max(maxY, projected.y);
    }
    return maxX >= -marginPixels && maxY >= -marginPixels &&
           minX <= static_cast<double>(viewportWidth) + marginPixels &&
           minY <= static_cast<double>(viewportHeight) + marginPixels;
}

std::optional<WireframeModel> offsetModelOnPlane(const WireframeModel& source, double distance,
                                                 const Vec3& sidePoint, const WorkPlane& plane) {
    const auto local = offsetModel2D(modelToPlaneCoordinates(source, plane), distance,
                                     toPlaneCoordinates(sidePoint, plane));
    if (!local) return std::nullopt;
    return modelFromPlaneCoordinates(*local, plane);
}

std::optional<WireframeModel> mirrorModelOnPlane(const WireframeModel& source,
                                                 const Vec3& axisStart, const Vec3& axisEnd,
                                                 const WorkPlane& plane) {
    const auto local = mirrorModel2D(modelToPlaneCoordinates(source, plane),
                                     toPlaneCoordinates(axisStart, plane),
                                     toPlaneCoordinates(axisEnd, plane));
    if (!local) return std::nullopt;
    return modelFromPlaneCoordinates(*local, plane);
}

std::optional<WireframeModel> rotateModel2D(const WireframeModel& source,
                                            const Vec3& center, double angleDeg) {
    const double radians = angleDeg * std::numbers::pi / 180.0;
    const double cosA = std::cos(radians);
    const double sinA = std::sin(radians);
    const auto rotate = [&](const Vec3& point) {
        const double dx = point.x - center.x;
        const double dy = point.y - center.y;
        return Vec3{center.x + cosA * dx - sinA * dy,
                    center.y + sinA * dx + cosA * dy, point.z};
    };

    WireframeModel result;
    if (source.isPointEntity() && !source.vertices().empty()) {
        result = WireframeModel::point(rotate(source.vertices().front()));
    } else if (source.isFace3D() && source.vertices().size() == 4) {
        result = WireframeModel::face3D({rotate(source.vertices()[0]), rotate(source.vertices()[1]),
                                         rotate(source.vertices()[2]), rotate(source.vertices()[3])});
    } else if (source.analyticCenter() && source.analyticRadius()) {
        result = WireframeModel::circle(rotate(*source.analyticCenter()), *source.analyticRadius(),
                                        std::max<std::size_t>(3, source.vertices().size()));
    } else {
        std::vector<Vec3> vertices;
        vertices.reserve(source.vertices().size());
        for (const auto& vertex : source.vertices()) vertices.push_back(rotate(vertex));
        result = WireframeModel(std::move(vertices), source.edges(), source.faces());
    }
    result.setProperties(source.properties());
    return result;
}

std::optional<WireframeModel> rotateModelOnPlane(const WireframeModel& source,
                                                 const Vec3& center, double angleDeg,
                                                 const WorkPlane& plane) {
    const auto local = rotateModel2D(modelToPlaneCoordinates(source, plane),
                                     toPlaneCoordinates(center, plane), angleDeg);
    if (!local) return std::nullopt;
    return modelFromPlaneCoordinates(*local, plane);
}

std::optional<WireframeModel> rotateModelAroundAxis(const WireframeModel& source,
                                                    const Vec3& center, const Vec3& axis,
                                                    double angleDeg) {
    if (axis.x * axis.x + axis.y * axis.y + axis.z * axis.z <= epsilon) return std::nullopt;
    WireframeModel copy = source;
    copy.rotateAroundAxis(center, axis, angleDeg * std::numbers::pi / 180.0);
    return copy;
}

std::vector<WireframeModel> polarArrayOnPlane(const WireframeModel& source, std::size_t itemCount,
                                              const Vec3& center, const WorkPlane& plane) {
    auto localCopies = polarArray2D(modelToPlaneCoordinates(source, plane), itemCount,
                                    toPlaneCoordinates(center, plane));
    std::vector<WireframeModel> result;
    result.reserve(localCopies.size());
    for (const auto& copy : localCopies) result.push_back(modelFromPlaneCoordinates(copy, plane));
    return result;
}

std::optional<std::vector<WireframeModel>> trimLineOnPlane(
    const WireframeModel& source, const std::vector<WireframeModel>& boundaries,
    const Vec3& pickPoint, const WorkPlane& plane) {
    const auto local = trimLine2D(modelToPlaneCoordinates(source, plane),
                                  modelsToPlaneCoordinates(boundaries, plane),
                                  toPlaneCoordinates(pickPoint, plane));
    if (!local) return std::nullopt;
    std::vector<WireframeModel> result;
    result.reserve(local->size());
    for (const auto& segment : *local) result.push_back(modelFromPlaneCoordinates(segment, plane));
    return result;
}

std::optional<WireframeModel> extendLineOnPlane(
    const WireframeModel& source, const std::vector<WireframeModel>& boundaries,
    const Vec3& pickPoint, const WorkPlane& plane) {
    const auto local = extendLine2D(modelToPlaneCoordinates(source, plane),
                                    modelsToPlaneCoordinates(boundaries, plane),
                                    toPlaneCoordinates(pickPoint, plane));
    if (!local) return std::nullopt;
    return modelFromPlaneCoordinates(*local, plane);
}

std::optional<FilletResult> filletLinesOnPlane(
    const WireframeModel& first, const Vec3& firstPick,
    const WireframeModel& second, const Vec3& secondPick,
    double radius, const WorkPlane& plane) {
    if (radius <= epsilon || first.vertices().size() != 2 || first.edges().size() != 1 ||
        second.vertices().size() != 2 || second.edges().size() != 1)
        return std::nullopt;

    const auto firstLocal = modelToPlaneCoordinates(first, plane);
    const auto secondLocal = modelToPlaneCoordinates(second, plane);
    const Vec3 a = firstLocal.vertices()[0];
    const Vec3 b = firstLocal.vertices()[1];
    const Vec3 c = secondLocal.vertices()[0];
    const Vec3 d = secondLocal.vertices()[1];
    if (std::max({std::abs(a.z), std::abs(b.z), std::abs(c.z), std::abs(d.z)}) > 1e-6)
        return std::nullopt;

    const Vec2 r{b.x - a.x, b.y - a.y};
    const Vec2 s{d.x - c.x, d.y - c.y};
    const auto cross = [](const Vec2& lhs, const Vec2& rhs) {
        return lhs.x * rhs.y - lhs.y * rhs.x;
    };
    const double denominator = cross(r, s);
    const double firstLength = std::hypot(r.x, r.y);
    const double secondLength = std::hypot(s.x, s.y);
    if (std::abs(denominator) <= epsilon || firstLength <= epsilon || secondLength <= epsilon)
        return std::nullopt;
    const Vec2 ca{c.x - a.x, c.y - a.y};
    const double firstParameter = cross(ca, s) / denominator;
    const Vec2 intersection{a.x + r.x * firstParameter, a.y + r.y * firstParameter};

    const auto pickedRay = [&](const Vec2& lineDirection, double lineLength, const Vec3& pick) {
        Vec2 direction{lineDirection.x / lineLength, lineDirection.y / lineLength};
        const Vec2 localPick{plane.toPlane(pick).x, plane.toPlane(pick).y};
        if ((localPick.x - intersection.x) * direction.x +
            (localPick.y - intersection.y) * direction.y < 0.0) {
            direction.x = -direction.x;
            direction.y = -direction.y;
        }
        return direction;
    };
    const Vec2 firstDirection = pickedRay(r, firstLength, firstPick);
    const Vec2 secondDirection = pickedRay(s, secondLength, secondPick);
    const double cosine = std::clamp(firstDirection.x * secondDirection.x +
                                     firstDirection.y * secondDirection.y, -1.0, 1.0);
    const double angle = std::acos(cosine);
    if (angle <= 1e-6 || std::abs(std::numbers::pi - angle) <= 1e-6) return std::nullopt;
    const double tangentDistance = radius / std::tan(angle * 0.5);
    const double centerDistance = radius / std::sin(angle * 0.5);
    const Vec2 bisectorRaw{firstDirection.x + secondDirection.x,
                           firstDirection.y + secondDirection.y};
    const double bisectorLength = std::hypot(bisectorRaw.x, bisectorRaw.y);
    if (bisectorLength <= epsilon || !std::isfinite(tangentDistance)) return std::nullopt;
    const Vec2 tangentFirst{intersection.x + firstDirection.x * tangentDistance,
                            intersection.y + firstDirection.y * tangentDistance};
    const Vec2 tangentSecond{intersection.x + secondDirection.x * tangentDistance,
                             intersection.y + secondDirection.y * tangentDistance};
    const Vec2 center{intersection.x + bisectorRaw.x / bisectorLength * centerDistance,
                      intersection.y + bisectorRaw.y / bisectorLength * centerDistance};

    const auto farEndpoint = [&](const WireframeModel& line, const Vec2& direction) {
        const Vec3& p0 = line.vertices()[0];
        const Vec3& p1 = line.vertices()[1];
        const double t0 = (p0.x - intersection.x) * direction.x +
                          (p0.y - intersection.y) * direction.y;
        const double t1 = (p1.x - intersection.x) * direction.x +
                          (p1.y - intersection.y) * direction.y;
        return t0 >= t1 ? p0 : p1;
    };
    auto firstLine = WireframeModel::line(
        fromPlaneCoordinates(farEndpoint(firstLocal, firstDirection), plane),
        plane.fromPlane(tangentFirst));
    auto secondLine = WireframeModel::line(
        fromPlaneCoordinates(farEndpoint(secondLocal, secondDirection), plane),
        plane.fromPlane(tangentSecond));
    firstLine.setProperties(first.properties());
    secondLine.setProperties(second.properties());

    double startAngle = std::atan2(tangentFirst.y - center.y, tangentFirst.x - center.x);
    double endAngle = std::atan2(tangentSecond.y - center.y, tangentSecond.x - center.x);
    double sweep = endAngle - startAngle;
    while (sweep > std::numbers::pi) sweep -= 2.0 * std::numbers::pi;
    while (sweep < -std::numbers::pi) sweep += 2.0 * std::numbers::pi;
    const std::size_t segments = std::max<std::size_t>(8,
        static_cast<std::size_t>(std::ceil(std::abs(sweep) / (std::numbers::pi / 32.0))));
    std::vector<Vec3> arcVertices;
    std::vector<Edge> arcEdges;
    arcVertices.reserve(segments + 1);
    arcEdges.reserve(segments);
    for (std::size_t index = 0; index <= segments; ++index) {
        const double fraction = static_cast<double>(index) / static_cast<double>(segments);
        const double current = startAngle + sweep * fraction;
        arcVertices.push_back(plane.fromPlane({center.x + radius * std::cos(current),
                                              center.y + radius * std::sin(current)}));
        if (index) arcEdges.push_back({index - 1, index});
    }
    WireframeModel arc(std::move(arcVertices), std::move(arcEdges));
    arc.setProperties(first.properties());
    return FilletResult{std::move(firstLine), std::move(secondLine), std::move(arc)};
}

bool shouldEvaluateSnapping(bool selectingEntities, bool zoomPhase, bool cameraNavigating) noexcept {
    return !selectingEntities && !zoomPhase && !cameraNavigating;
}

SnapMarkerSymbol snapMarkerSymbol(SnapType type) noexcept {
    switch (type) {
    case SnapType::None: return SnapMarkerSymbol::None;
    case SnapType::Grid: return SnapMarkerSymbol::GridCross;
    case SnapType::Endpoint: return SnapMarkerSymbol::Square;
    case SnapType::Midpoint: return SnapMarkerSymbol::Triangle;
    case SnapType::Center: return SnapMarkerSymbol::Circle;
    case SnapType::GeometricCenter: return SnapMarkerSymbol::CircleCross;
    case SnapType::ProfileCenter: return SnapMarkerSymbol::CircleCross;
    case SnapType::Node: return SnapMarkerSymbol::CrossedCircle;
    case SnapType::Quadrant: return SnapMarkerSymbol::Diamond;
    case SnapType::Intersection: return SnapMarkerSymbol::Cross;
    case SnapType::ApparentIntersection: return SnapMarkerSymbol::BoxedCross;
    case SnapType::Extension: return SnapMarkerSymbol::ExtensionLine;
    case SnapType::Insertion: return SnapMarkerSymbol::LinkedSquares;
    case SnapType::Perpendicular: return SnapMarkerSymbol::RightAngle;
    case SnapType::Tangent: return SnapMarkerSymbol::TangentCircle;
    case SnapType::Nearest: return SnapMarkerSymbol::Hourglass;
    case SnapType::Parallel: return SnapMarkerSymbol::ParallelLines;
    }
    return SnapMarkerSymbol::None;
}

unsigned long snapMarkerColorRgb(SnapType type) noexcept {
    // 0x00BBGGRR (COLORREF duzeni). AutoCAD paleti uyarlamasi:
    switch (type) {
    case SnapType::None: return 0x00000000;
    case SnapType::Grid: return 0x00A8A8A8;          // gri
    case SnapType::Endpoint: return 0x000000EE;      // kirmizi
    case SnapType::Midpoint: return 0x0000C86B;      // acik yesil
    case SnapType::Center: return 0x00CB8C15;        // turuncu
    case SnapType::GeometricCenter: return 0x009C6A14; // koyu turuncu
    case SnapType::ProfileCenter: return 0x00FF40FF;   // parlak magenta (merkez ailesi)
    case SnapType::Node: return 0x004B3BE6;          // koyu mavi
    case SnapType::Quadrant: return 0x00B653BF;      // mor
    case SnapType::Intersection: return 0x0000E9E9;  // sari... kirmizi ile karismasin:
    case SnapType::ApparentIntersection: return 0x009B6BE1; // acik leylak
    case SnapType::Extension: return 0x00A6A63E;     // haki
    case SnapType::Insertion: return 0x00D98C3C;     // gok mavisi-lavanta
    case SnapType::Perpendicular: return 0x00E1E12C; // camgobegi
    case SnapType::Tangent: return 0x00B93E76;       // pembemsi mor
    case SnapType::Nearest: return 0x0058B0B0;       // buz camgobegi
    case SnapType::Parallel: return 0x0094D284;      // nane yesili
    }
    return 0x00000000;
}

} // namespace mm
