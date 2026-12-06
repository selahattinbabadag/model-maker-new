#include "model_maker/dxf.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <sstream>
#include <tuple>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mm {
namespace {

struct Pair {
    int code{};
    std::string value;
};

std::string trim(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

class PairReader {
public:
    PairReader(std::istream& input, std::stop_token stopToken, std::uint64_t totalBytes,
               DxfFile::ProgressCallback progress)
        : input_(input), stopToken_(stopToken), totalBytes_(totalBytes), progress_(std::move(progress)) {}

    std::optional<Pair> next() {
        if (pending_) {
            auto result = std::move(pending_);
            pending_.reset();
            return result;
        }
        if (stopToken_.stop_requested()) throw DxfImportCancelled();
        std::string codeLine;
        std::string valueLine;
        if (!std::getline(input_, codeLine)) {
            if (progress_) progress_(totalBytes_, totalBytes_);
            return std::nullopt;
        }
        if (!std::getline(input_, valueLine)) throw std::runtime_error("Truncated DXF group pair");
        bytesRead_ += codeLine.size() + valueLine.size() + 2;
        if (progress_ && (++pairCount_ % 8192 == 0)) progress_(bytesRead_, totalBytes_);
        try {
            std::size_t used{};
            const int code = std::stoi(trim(codeLine), &used);
            if (used != trim(codeLine).size()) throw std::runtime_error("Invalid DXF group code");
            return Pair{code, trim(valueLine)};
        } catch (const std::exception&) {
            throw std::runtime_error("Invalid DXF group code");
        }
    }

    void putBack(Pair pair) {
        if (pending_) throw std::logic_error("DXF parser lookahead overflow");
        pending_ = std::move(pair);
    }

private:
    std::istream& input_;
    std::optional<Pair> pending_;
    std::stop_token stopToken_;
    std::uint64_t totalBytes_{};
    std::uint64_t bytesRead_{};
    std::uint64_t pairCount_{};
    DxfFile::ProgressCallback progress_;
};

std::vector<Pair> fields(PairReader& reader) {
    std::vector<Pair> result;
    while (const auto pair = reader.next()) {
        if (pair->code == 0) {
            reader.putBack(*pair);
            break;
        }
        if (result.size() >= 1'000'000) throw std::runtime_error("DXF entity is too large");
        result.push_back(*pair);
    }
    return result;
}

double number(const std::vector<Pair>& values, int code, double fallback = 0.0) {
    for (const auto& pair : values) {
        if (pair.code != code) continue;
        try {
            const double value = std::stod(pair.value);
            if (!std::isfinite(value)) throw std::runtime_error("Non-finite DXF coordinate");
            return value;
        } catch (const std::exception&) {
            throw std::runtime_error("Invalid DXF numeric value");
        }
    }
    return fallback;
}

int integer(const std::vector<Pair>& values, int code, int fallback = 0) {
    return static_cast<int>(number(values, code, fallback));
}

Vec3 point(const std::vector<Pair>& values, int xCode, int yCode, int zCode) {
    return {number(values, xCode), number(values, yCode), number(values, zCode)};
}

std::string text(const std::vector<Pair>& values, int code, std::string fallback = {}) {
    for (const auto& pair : values) if (pair.code == code) return pair.value;
    return fallback;
}

std::optional<int> optionalInteger(const std::vector<Pair>& values, int code) {
    for (const auto& pair : values) {
        if (pair.code != code) continue;
        try { return std::stoi(pair.value); }
        catch (...) { throw std::runtime_error("Invalid DXF integer value"); }
    }
    return std::nullopt;
}

std::uint32_t aciColor(int index) noexcept {
    index = std::abs(index);
    switch (index) {
    case 1: return 0xFF0000;
    case 2: return 0xFFFF00;
    case 3: return 0x00FF00;
    case 4: return 0x00FFFF;
    case 5: return 0x0000FF;
    case 6: return 0xFF00FF;
    case 7: return 0xFFFFFF;
    case 8: return 0x808080;
    case 9: return 0xC0C0C0;
    case 250: return 0x333333;
    case 251: return 0x505050;
    case 252: return 0x696969;
    case 253: return 0x828282;
    case 254: return 0xBEBEBE;
    case 255: return 0xFFFFFF;
    default: break;
    }
    if (index < 10 || index > 249) return 0xFFFFFF;
    const int family = (index - 10) / 10;
    const int shade = (index - 10) % 10;
    constexpr double values[5]{1.0, 0.74, 0.506, 0.408, 0.31};
    const double hue = family * 15.0 / 60.0;
    const double saturation = (shade % 2 == 0) ? 1.0 : 1.0 / 3.0;
    const double value = values[shade / 2];
    const int sector = static_cast<int>(std::floor(hue)) % 6;
    const double fraction = hue - std::floor(hue);
    const double p = value * (1.0 - saturation);
    const double q = value * (1.0 - saturation * fraction);
    const double t = value * (1.0 - saturation * (1.0 - fraction));
    double red{}, green{}, blue{};
    switch (sector) {
    case 0: red = value; green = t; blue = p; break;
    case 1: red = q; green = value; blue = p; break;
    case 2: red = p; green = value; blue = t; break;
    case 3: red = p; green = q; blue = value; break;
    case 4: red = t; green = p; blue = value; break;
    default: red = value; green = p; blue = q; break;
    }
    const auto byte = [](double component) {
        return static_cast<std::uint32_t>(std::clamp(std::lround(component * 255.0), 0L, 255L));
    };
    return (byte(red) << 16) | (byte(green) << 8) | byte(blue);
}

using LayerMap = std::unordered_map<std::string, EntityProperties>;

EntityProperties readLayerProperties(const std::vector<Pair>& values) {
    EntityProperties layer;
    layer.layer = text(values, 2, "0");
    layer.lineType = text(values, 6, "CONTINUOUS");
    const int rawColor = optionalInteger(values, 62).value_or(7);
    const int flags = integer(values, 70);
    layer.visible = rawColor >= 0;
    layer.frozen = (flags & 1) != 0;
    layer.locked = (flags & 4) != 0;
    layer.plottable = optionalInteger(values, 290).value_or(1) != 0;
    layer.description = text(values, 4, "");
    layer.colorIndex = std::abs(rawColor);
    if (const auto trueColor = optionalInteger(values, 420))
        layer.trueColor = static_cast<std::uint32_t>(*trueColor) & 0xFFFFFFu;
    layer.lineWeight = optionalInteger(values, 370).value_or(-3);
    layer.effectiveColor = layer.trueColor.value_or(aciColor(layer.colorIndex));
    layer.effectiveLineWeight = layer.lineWeight >= 0 ? layer.lineWeight : 0;
    layer.effectiveLineType = layer.lineType;
    return layer;
}

EntityProperties readEntityProperties(const std::vector<Pair>& values, const LayerMap& layers) {
    EntityProperties result;
    result.layer = text(values, 8, "0");
    result.lineType = text(values, 6, "BYLAYER");
    const int rawColor = optionalInteger(values, 62).value_or(256);
    result.visible = rawColor >= 0 && optionalInteger(values, 60).value_or(0) == 0;
    result.colorIndex = std::abs(rawColor);
    if (const auto trueColor = optionalInteger(values, 420))
        result.trueColor = static_cast<std::uint32_t>(*trueColor) & 0xFFFFFFu;
    result.lineWeight = optionalInteger(values, 370).value_or(-1);
    result.thickness = number(values, 39, 0.0);
    result.lineTypeScale = number(values, 48, 1.0);
    result.transparency = optionalInteger(values, 440).value_or(0);
    const auto layerIt = layers.find(result.layer);
    const EntityProperties* layer = layerIt == layers.end() ? nullptr : &layerIt->second;
    if (result.trueColor) result.effectiveColor = *result.trueColor;
    else if (result.colorIndex > 0 && result.colorIndex < 256) result.effectiveColor = aciColor(result.colorIndex);
    else result.effectiveColor = layer ? layer->effectiveColor : aciColor(7);
    result.effectiveLineWeight = result.lineWeight >= 0 ? result.lineWeight
                                : layer ? layer->effectiveLineWeight : 0;
    result.effectiveLineType = (result.lineType != "BYLAYER" && result.lineType != "BYBLOCK")
                             ? result.lineType
                             : layer ? layer->effectiveLineType : "CONTINUOUS";
    return result;
}

// DXF Nesne Koordinat Sistemi (OCS): 210/220/230 extrusion yonunden "Arbitrary
// Axis Algorithm" ile kurulur. CIRCLE/ARC/LWPOLYLINE/2B POLYLINE/TEXT/INSERT
// koordinatlari OCS'dedir; AutoCAD'de aynalanmis yaylar (extrusion 0,0,-1)
// ornegin bu donusum olmadan ters tarafa duser.
struct Ocs {
    Vec3 ax{1.0, 0.0, 0.0};
    Vec3 ay{0.0, 1.0, 0.0};
    Vec3 az{0.0, 0.0, 1.0};
    bool identity{true};
    Vec3 toWcs(const Vec3& p) const noexcept {
        if (identity) return p;
        return ax * p.x + ay * p.y + az * p.z;
    }
    Vec3 direction(const Vec3& v) const noexcept { return toWcs(v); }
};

Vec3 crossProduct(const Vec3& a, const Vec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 normalizedOr(const Vec3& value, const Vec3& fallback) noexcept {
    const double length = std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z);
    if (!(length > 1e-12)) return fallback;
    return value * (1.0 / length);
}

Ocs ocsFrom(const std::vector<Pair>& values) {
    const Vec3 rawNormal{number(values, 210, 0.0), number(values, 220, 0.0), number(values, 230, 1.0)};
    Ocs ocs;
    ocs.az = normalizedOr(rawNormal, {0.0, 0.0, 1.0});
    if (std::abs(ocs.az.x) < 1e-12 && std::abs(ocs.az.y) < 1e-12 && ocs.az.z > 0.0) return ocs;
    constexpr double limit = 1.0 / 64.0;
    const Vec3 reference = (std::abs(ocs.az.x) < limit && std::abs(ocs.az.y) < limit)
        ? Vec3{0.0, 1.0, 0.0} : Vec3{0.0, 0.0, 1.0};
    ocs.ax = normalizedOr(crossProduct(reference, ocs.az), {1.0, 0.0, 0.0});
    ocs.ay = normalizedOr(crossProduct(ocs.az, ocs.ax), {0.0, 1.0, 0.0});
    ocs.identity = false;
    return ocs;
}

// Bulge (42): p0'dan p1'e giden yay segmentinin ARA noktalari (uclar haric).
// bulge = tan(dahil aci / 4); pozitif = saat yonunun tersi.
void appendBulgePoints(std::vector<Vec3>& output, const Vec3& p0, const Vec3& p1, double bulge) {
    if (std::abs(bulge) < 1e-12) return;
    const double dx = p1.x - p0.x, dy = p1.y - p0.y;
    const double chord = std::hypot(dx, dy);
    if (chord <= 1e-12) return;
    const double included = 4.0 * std::atan(bulge);
    const double centerOffset = (chord * 0.5) * (1.0 - bulge * bulge) / (2.0 * bulge);
    const Vec3 middle{(p0.x + p1.x) * 0.5, (p0.y + p1.y) * 0.5, p0.z};
    const Vec3 center{middle.x - dy / chord * centerOffset, middle.y + dx / chord * centerOffset, p0.z};
    const double radius = std::hypot(p0.x - center.x, p0.y - center.y);
    const double start = std::atan2(p0.y - center.y, p0.x - center.x);
    constexpr double step = 5.0 * 3.14159265358979323846 / 180.0;
    const std::size_t segments = std::max<std::size_t>(2,
        static_cast<std::size_t>(std::ceil(std::abs(included) / step)));
    for (std::size_t i = 1; i < segments; ++i) {
        const double angle = start + included * static_cast<double>(i) / static_cast<double>(segments);
        output.push_back({center.x + radius * std::cos(angle), center.y + radius * std::sin(angle), p0.z});
    }
}

// Bulge'li bir koseler zincirini (OCS'de) duz koselere acar ve WCS'ye cevirir.
WireframeModel bulgedChainModel(const std::vector<Vec3>& corners, const std::vector<double>& bulges,
                                bool closed, const Ocs& ocs) {
    std::vector<Vec3> points;
    points.reserve(corners.size());
    const std::size_t segmentCount = closed ? corners.size() : corners.size() - 1;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        points.push_back(corners[i]);
        if (i < segmentCount && i < bulges.size())
            appendBulgePoints(points, corners[i], corners[(i + 1) % corners.size()], bulges[i]);
    }
    for (auto& point : points) point = ocs.toWcs(point);
    std::vector<Edge> edges;
    edges.reserve(points.size());
    for (std::size_t i = 1; i < points.size(); ++i) edges.push_back({i - 1, i});
    if (closed && points.size() > 1) edges.push_back({points.size() - 1, 0});
    return {std::move(points), std::move(edges)};
}

struct LegacyVertex { Vec3 position{}; double bulge{}; int flags{}; };


WireframeModel arcModel(Vec3 center, double radius, double startDegrees, double endDegrees) {
    if (radius <= 0.0) throw std::runtime_error("DXF ARC radius must be positive");
    while (endDegrees <= startDegrees) endDegrees += 360.0;
    const double span = std::min(360.0, endDegrees - startDegrees);
    const std::size_t segmentCount = std::max<std::size_t>(8, static_cast<std::size_t>(std::ceil(span / 5.0)));
    std::vector<Vec3> vertices;
    std::vector<Edge> edges;
    vertices.reserve(segmentCount + 1);
    edges.reserve(segmentCount);
    constexpr double radians = 3.14159265358979323846 / 180.0;
    for (std::size_t i = 0; i <= segmentCount; ++i) {
        const double angle = (startDegrees + span * static_cast<double>(i) /
                              static_cast<double>(segmentCount)) * radians;
        vertices.push_back({center.x + radius * std::cos(angle),
                            center.y + radius * std::sin(angle), center.z});
        if (i) edges.push_back({i - 1, i});
    }
    return {std::move(vertices), std::move(edges)};
}

WireframeModel textStrokeModel(const std::vector<Pair>& values, bool mtext) {
    std::string content;
    for (const auto& field : values)
        if (field.code == 3 || field.code == 1) content += field.value;
    std::string cleaned;
    bool formatting{};
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (content[i] == '\\') {
            if (i + 1 < content.size() && (content[i + 1] == 'P' || content[i + 1] == 'p')) {
                cleaned.push_back(' '); ++i; continue;
            }
            formatting = true;
            continue;
        }
        if (formatting) {
            if (content[i] == ';') formatting = false;
            continue;
        }
        if (content[i] != '{' && content[i] != '}') cleaned.push_back(content[i]);
    }
    if (cleaned.empty()) cleaned = "?";
    const double height = std::max(1e-9, number(values, 40, 1.0));
    const double advance = height * 0.78;
    const double width = height * 0.60;
    constexpr double degrees = 3.14159265358979323846 / 180.0;
    const double textWidth = advance * static_cast<double>(cleaned.size());
    double angle = 0.0;
    Vec3 origin = point(values, 10, 20, 30);
    double alignment = 0.0;      // yazi ekseni boyunca kaydirma
    double verticalShift = 0.0;  // yazi eksenine dik kaydirma
    const bool hasSecondPoint = std::any_of(values.begin(), values.end(), [](const Pair& value) {
        return value.code == 11 || value.code == 21;
    });
    Ocs ocs;
    if (mtext) {
        // MTEXT: 50 RADYAN; 11/21/31 WCS yon vektoru; 71 ek noktasi (1..9).
        angle = number(values, 50, 0.0);
        if (hasSecondPoint) angle = std::atan2(number(values, 21), number(values, 11, 1.0));
        const int attachment = std::clamp(integer(values, 71, 1), 1, 9);
        const int column = (attachment - 1) % 3;
        const int row = (attachment - 1) / 3;
        if (column == 1) alignment = -textWidth * 0.5;
        else if (column == 2) alignment = -textWidth;
        if (row == 0) verticalShift = -height;
        else if (row == 1) verticalShift = -height * 0.5;
    } else {
        // TEXT: koordinatlar OCS'de; 50 DERECE; 72/73 hizalama. Hizalama
        // varsa 11/21 ikinci hizalama NOKTASIDIR (yon degil).
        ocs = ocsFrom(values);
        angle = number(values, 50, 0.0) * degrees;
        const int horizontal = integer(values, 72, 0);
        const int vertical = integer(values, 73, 0);
        if ((horizontal == 3 || horizontal == 5) && hasSecondPoint) {
            // Aligned/Fit: yazi 10 -> 11 arasinda, aci bu iki noktadan.
            const Vec3 second = point(values, 11, 21, 31);
            angle = std::atan2(second.y - origin.y, second.x - origin.x);
        } else if ((horizontal != 0 || vertical != 0) && hasSecondPoint) {
            origin = point(values, 11, 21, 31);
            if (horizontal == 1 || horizontal == 4) alignment = -textWidth * 0.5;
            else if (horizontal == 2) alignment = -textWidth;
            if (horizontal == 4 || vertical == 2) verticalShift = -height * 0.5;
            else if (vertical == 3) verticalShift = -height;
        }
    }
    const double cosine = std::cos(angle), sine = std::sin(angle);
    std::vector<Vec3> vertices;
    std::vector<Edge> edges;
    const auto addSegment = [&](double x1, double y1, double x2, double y2) {
        const auto world = [&](double x, double y) {
            y += verticalShift;
            return ocs.toWcs(Vec3{origin.x + cosine * x - sine * y,
                                  origin.y + sine * x + cosine * y, origin.z});
        };
        const std::size_t first = vertices.size();
        vertices.push_back(world(x1, y1));
        vertices.push_back(world(x2, y2));
        edges.push_back({first, first + 1});
    };
    constexpr unsigned char digitSegments[10]{0x3F, 0x06, 0x5B, 0x4F, 0x66,
                                               0x6D, 0x7D, 0x07, 0x7F, 0x6F};
    for (std::size_t index = 0; index < cleaned.size(); ++index) {
        const double x = alignment + static_cast<double>(index) * advance;
        unsigned char mask{};
        const char character = cleaned[index];
        if (character >= '0' && character <= '9') mask = digitSegments[character - '0'];
        else if (character == '-') mask = 0x40;
        else if (character == '.') {
            addSegment(x + width * 0.48, 0.0, x + width * 0.52, height * 0.04); continue;
        } else if (character == ' ') continue;
        else {
            addSegment(x, 0.0, x, height); addSegment(x, height, x + width, height);
            addSegment(x + width, height, x + width, 0.0); addSegment(x + width, 0.0, x, 0.0);
            addSegment(x, 0.0, x + width, height);
            continue;
        }
        if (mask & 0x01) addSegment(x, height, x + width, height);
        if (mask & 0x02) addSegment(x + width, height, x + width, height * 0.5);
        if (mask & 0x04) addSegment(x + width, height * 0.5, x + width, 0.0);
        if (mask & 0x08) addSegment(x + width, 0.0, x, 0.0);
        if (mask & 0x10) addSegment(x, 0.0, x, height * 0.5);
        if (mask & 0x20) addSegment(x, height * 0.5, x, height);
        if (mask & 0x40) addSegment(x, height * 0.5, x + width, height * 0.5);
    }
    return {std::move(vertices), std::move(edges)};
}

void addSimpleEntity(Document& document, const std::string& type, const std::vector<Pair>& values,
                     const LayerMap& layers) {
    std::optional<WireframeModel> model;
    if (type == "LINE") {
        model = WireframeModel::line(point(values, 10, 20, 30), point(values, 11, 21, 31));
    } else if (type == "POINT") {
        model = WireframeModel::point(point(values, 10, 20, 30));
    } else if (type == "CIRCLE") {
        const double radius = number(values, 40);
        if (radius <= 0.0) throw std::runtime_error("DXF CIRCLE radius must be positive");
        const Ocs ocs = ocsFrom(values);
        if (ocs.identity) {
            model = WireframeModel::circle(point(values, 10, 20, 30), radius);
        } else {
            const Vec3 local = point(values, 10, 20, 30);
            const WorkPlane plane{ocs.toWcs({0.0, 0.0, local.z}), ocs.ax, ocs.ay, ocs.az};
            model = WireframeModel::circleOnPlane(plane, {local.x, local.y}, radius);
        }
    } else if (type == "ARC") {
        WireframeModel arc = arcModel(point(values, 10, 20, 30), number(values, 40),
                                      number(values, 50), number(values, 51));
        const Ocs ocs = ocsFrom(values);
        if (!ocs.identity) {
            std::vector<Vec3> vertices = arc.vertices();
            for (auto& vertex : vertices) vertex = ocs.toWcs(vertex);
            arc = WireframeModel(std::move(vertices), arc.edges());
        }
        model = std::move(arc);
    } else if (type == "LWPOLYLINE") {
        const double elevation = number(values, 38);
        std::vector<Vec3> vertices;
        std::vector<double> bulges;
        for (const auto& pair : values) {
            try {
                if (pair.code == 10) {
                    vertices.push_back({std::stod(pair.value), 0.0, elevation});
                    bulges.push_back(0.0);
                } else if (pair.code == 20 && !vertices.empty()) {
                    vertices.back().y = std::stod(pair.value);
                } else if (pair.code == 42 && !bulges.empty()) {
                    bulges.back() = std::stod(pair.value);
                }
            } catch (const std::exception&) {
                throw std::runtime_error("Invalid LWPOLYLINE vertex");
            }
        }
        if (vertices.empty()) return;
        const bool closed = (integer(values, 70) & 1) && vertices.size() > 1;
        model = bulgedChainModel(vertices, bulges, closed, ocsFrom(values));
    } else if (type == "3DFACE") {
        model = WireframeModel::face3D({point(values, 10, 20, 30), point(values, 11, 21, 31),
                                        point(values, 12, 22, 32), point(values, 13, 23, 33)});
    } else if (type == "SOLID" || type == "TRACE") {
        std::vector<Vec3> vertices{point(values, 10, 20, 30), point(values, 11, 21, 31),
                                   point(values, 13, 23, 33), point(values, 12, 22, 32)};
        if (vertices[2] == vertices[3]) vertices.pop_back();
        std::vector<Edge> edges;
        for (std::size_t i = 0; i < vertices.size(); ++i) edges.push_back({i, (i + 1) % vertices.size()});
        Face face(vertices.size());
        std::iota(face.begin(), face.end(), std::size_t{0});
        model.emplace(std::move(vertices), std::move(edges), std::vector<Face>{std::move(face)});
    } else if (type == "TEXT" || type == "MTEXT") {
        model = textStrokeModel(values, type == "MTEXT");
    }
    if (model) {
        model->setProperties(readEntityProperties(values, layers));
        document.addModel(std::move(*model));
    }
}

LegacyVertex readLegacyVertex(PairReader& reader) {
    const auto values = fields(reader);
    LegacyVertex vertex;
    vertex.position = point(values, 10, 20, 30);
    vertex.bulge = number(values, 42, 0.0);
    vertex.flags = integer(values, 70, 0);
    return vertex;
}

void readLegacyPolyline(Document& document, PairReader& reader, const std::vector<Pair>& header,
                        const LayerMap& layers) {
    std::vector<LegacyVertex> legacy;
    while (const auto marker = reader.next()) {
        if (marker->code != 0) continue;
        if (marker->value == "VERTEX") {
            legacy.push_back(readLegacyVertex(reader));
        } else if (marker->value == "SEQEND") {
            (void)fields(reader);
            break;
        } else {
            reader.putBack(*marker);
            break;
        }
    }
    if (legacy.empty()) return;
    const int flags = integer(header, 70);
    const auto properties = readEntityProperties(header, layers);
    if (flags & 64) {
        // Polyface mesh: konum koseleri (flag 64) ve yuz kayitlari (flag 128,
        // 71-74 indeksleri) ayridir. Yuz kayitlari konum degildir; eskiden
        // (0,0,0) koseleri olarak cizilip orijine sahte cizgiler uretiyordu.
        // Yuz indeksleri henuz okunmuyor; yanlis geometri yerine atlanir.
        return;
    }
    if (flags & 16) return; // 3B polygon mesh: desteklenmiyor (yanlis zincir uretmesin)
    const bool closed = (flags & 1) != 0;
    if (flags & 8) {
        // 3B polyline: koseler WCS'de, bulge yok.
        std::vector<Vec3> vertices;
        for (const auto& vertex : legacy) vertices.push_back(vertex.position);
        std::vector<Edge> edges;
        for (std::size_t i = 1; i < vertices.size(); ++i) edges.push_back({i - 1, i});
        if (closed && vertices.size() > 1) edges.push_back({vertices.size() - 1, 0});
        WireframeModel model(std::move(vertices), std::move(edges));
        model.setProperties(properties);
        document.addModel(std::move(model));
        return;
    }
    // 2B polyline: koseler OCS'de, yukseklik basliktaki 30 kodunda, bulge'li.
    const double elevation = number(header, 30, 0.0);
    std::vector<Vec3> corners;
    std::vector<double> bulges;
    for (const auto& vertex : legacy) {
        corners.push_back({vertex.position.x, vertex.position.y, elevation});
        bulges.push_back(vertex.bulge);
    }
    WireframeModel model = bulgedChainModel(corners, bulges, closed && corners.size() > 1, ocsFrom(header));
    model.setProperties(properties);
    document.addModel(std::move(model));
}
struct InsertRecord { std::vector<Pair> fields; bool dimension{}; };
struct BlockDefinition {
    Vec3 base{};
    std::vector<WireframeModel> models;
    std::vector<InsertRecord> inserts;
};
using BlockMap = std::unordered_map<std::string, BlockDefinition>;

std::string blockKey(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    return name;
}

struct AffineTransform {
    std::array<std::array<double, 3>, 3> matrix{{{1.0, 0.0, 0.0},
                                                {0.0, 1.0, 0.0},
                                                {0.0, 0.0, 1.0}}};
    Vec3 translation{};

    Vec3 vector(Vec3 point) const noexcept {
        return {matrix[0][0] * point.x + matrix[0][1] * point.y + matrix[0][2] * point.z,
                matrix[1][0] * point.x + matrix[1][1] * point.y + matrix[1][2] * point.z,
                matrix[2][0] * point.x + matrix[2][1] * point.y + matrix[2][2] * point.z};
    }
    Vec3 point(Vec3 value) const noexcept { return vector(value) + translation; }
};

AffineTransform compose(const AffineTransform& parent, const AffineTransform& child) {
    AffineTransform result;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            result.matrix[row][column] = 0.0;
            for (int inner = 0; inner < 3; ++inner)
                result.matrix[row][column] += parent.matrix[row][inner] * child.matrix[inner][column];
        }
    }
    result.translation = parent.point(child.translation);
    return result;
}

AffineTransform insertTransform(const std::vector<Pair>& values, Vec3 blockBase,
                                int column = 0, int row = 0) {
    const double scaleX = number(values, 41, 1.0);
    const double scaleY = number(values, 42, 1.0);
    const double scaleZ = number(values, 43, 1.0);
    constexpr double radians = 3.14159265358979323846 / 180.0;
    const double angle = number(values, 50) * radians;
    const double cosine = std::cos(angle), sine = std::sin(angle);
    AffineTransform result;
    result.matrix = {{{cosine * scaleX, -sine * scaleY, 0.0},
                      {sine * scaleX, cosine * scaleY, 0.0},
                      {0.0, 0.0, scaleZ}}};
    const Vec3 insertion = point(values, 10, 20, 30);
    const double localX = static_cast<double>(column) * number(values, 44);
    const double localY = static_cast<double>(row) * number(values, 45);
    const Vec3 arrayOffset{cosine * localX - sine * localY,
                           sine * localX + cosine * localY, 0.0};
    const Ocs ocs = ocsFrom(values);
    if (!ocs.identity) {
        // INSERT ekleme noktasi ve donme ekseni OCS'dedir: B * M.
        const std::array<Vec3, 3> basis{ocs.ax, ocs.ay, ocs.az};
        std::array<std::array<double, 3>, 3> rotated{};
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column) {
                double sum = 0.0;
                for (int inner = 0; inner < 3; ++inner) {
                    const Vec3& axis = basis[static_cast<std::size_t>(inner)];
                    const double component = row == 0 ? axis.x : row == 1 ? axis.y : axis.z;
                    sum += component * result.matrix[static_cast<std::size_t>(inner)][static_cast<std::size_t>(column)];
                }
                rotated[static_cast<std::size_t>(row)][static_cast<std::size_t>(column)] = sum;
            }
        result.matrix = rotated;
        result.translation = ocs.toWcs(insertion + arrayOffset) - result.vector(blockBase);
        return result;
    }
    result.translation = insertion + arrayOffset - result.vector(blockBase);
    return result;
}

EntityProperties inheritBlockProperties(EntityProperties properties, const EntityProperties& insert,
                                        const LayerMap& layers) {
    if (properties.layer == "0") properties.layer = insert.layer;
    const auto layerIt = layers.find(properties.layer);
    const EntityProperties* layer = layerIt == layers.end() ? nullptr : &layerIt->second;
    properties.visible = properties.visible && insert.visible && (!layer || layer->visible);
    if (properties.trueColor) properties.effectiveColor = *properties.trueColor;
    else if (properties.colorIndex == 0) properties.effectiveColor = insert.effectiveColor;
    else if (properties.colorIndex > 0 && properties.colorIndex < 256)
        properties.effectiveColor = aciColor(properties.colorIndex);
    else properties.effectiveColor = layer ? layer->effectiveColor : insert.effectiveColor;
    properties.effectiveLineWeight = properties.lineWeight >= 0 ? properties.lineWeight
        : properties.lineWeight == -2 ? insert.effectiveLineWeight
        : layer ? layer->effectiveLineWeight : insert.effectiveLineWeight;
    properties.effectiveLineType = properties.lineType == "BYBLOCK" ? insert.effectiveLineType
        : properties.lineType == "BYLAYER" ? (layer ? layer->effectiveLineType : insert.effectiveLineType)
        : properties.lineType;
    return properties;
}

WireframeModel transformedModel(const WireframeModel& source, const AffineTransform& transform,
                                EntityProperties properties) {
    WireframeModel result;
    if (source.isPointEntity() && !source.vertices().empty()) {
        result = WireframeModel::point(transform.point(source.vertices().front()));
    } else if (source.isFace3D() && source.vertices().size() == 4) {
        result = WireframeModel::face3D({transform.point(source.vertices()[0]),
                                         transform.point(source.vertices()[1]),
                                         transform.point(source.vertices()[2]),
                                         transform.point(source.vertices()[3])});
    } else {
        std::vector<Vec3> vertices;
        vertices.reserve(source.vertices().size());
        for (const auto& vertex : source.vertices())
            vertices.push_back(transform.point(vertex));
        result = WireframeModel(std::move(vertices), source.edges(), source.faces());
    }
    result.setProperties(std::move(properties));
    return result;
}

void expandInsert(Document& document, const std::vector<Pair>& sourceFields, bool dimension,
                  const BlockMap& blocks, const LayerMap& layers,
                  const AffineTransform& parentTransform, const EntityProperties& parentInsert,
                  std::unordered_set<std::string>& stack, std::size_t& expandedCount, int depth) {
    if (depth > 32) throw std::runtime_error("DXF nested INSERT depth exceeded");
    const std::string name = blockKey(text(sourceFields, 2));
    const auto found = blocks.find(name);
    if (found == blocks.end())
        throw std::runtime_error("DXF INSERT references undefined block: " + name);
    std::vector<Pair> dimensionFields;
    const std::vector<Pair>* insertFields = &sourceFields;
    if (dimension) {
        dimensionFields.push_back({2, text(sourceFields, 2)});
        for (const auto& field : sourceFields) {
            if (field.code == 8 || field.code == 6 || field.code == 62 || field.code == 420 ||
                field.code == 370 || field.code == 39 || field.code == 48 || field.code == 60 || field.code == 440)
                dimensionFields.push_back(field);
        }
        dimensionFields.push_back({10, std::to_string(found->second.base.x)});
        dimensionFields.push_back({20, std::to_string(found->second.base.y)});
        dimensionFields.push_back({30, std::to_string(found->second.base.z)});
        insertFields = &dimensionFields;
    }
    if (!stack.insert(name).second) throw std::runtime_error("Cyclic DXF block reference");
    const auto& block = found->second;
    EntityProperties insertProperties = inheritBlockProperties(
        readEntityProperties(*insertFields, layers), parentInsert, layers);
    const int columns = std::max(1, integer(*insertFields, 70, 1));
    const int rows = std::max(1, integer(*insertFields, 71, 1));
    if (columns > 10'000 || rows > 10'000 || static_cast<std::uint64_t>(columns) * rows > 2'000'000)
        throw std::runtime_error("DXF INSERT array limit exceeded");
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const auto worldTransform = compose(parentTransform,
                insertTransform(*insertFields, block.base, column, row));
            for (const auto& model : block.models) {
                if (++expandedCount > 2'000'000) throw std::runtime_error("DXF entity limit exceeded");
                document.addModel(transformedModel(model, worldTransform,
                    inheritBlockProperties(model.properties(), insertProperties, layers)));
            }
            for (const auto& nested : block.inserts)
                expandInsert(document, nested.fields, nested.dimension, blocks, layers, worldTransform,
                             insertProperties, stack, expandedCount, depth + 1);
        }
    }
    stack.erase(name);
}

void appendBlockEntity(BlockDefinition& block, const std::string& type, PairReader& reader,
                       const std::vector<Pair>& entityFields, const LayerMap& layers) {
    if (type == "INSERT" || type == "DIMENSION") {
        block.inserts.push_back({entityFields, type == "DIMENSION"});
        return;
    }
    Document temporary;
    if (type == "POLYLINE") readLegacyPolyline(temporary, reader, entityFields, layers);
    else addSimpleEntity(temporary, type, entityFields, layers);
    for (const auto& model : temporary.models()) block.models.push_back(model);
}

} // anonymous namespace

Document DxfFile::read(const std::filesystem::path& path) {
    return read(path, std::stop_token{}, nullptr);
}

Document DxfFile::read(const std::filesystem::path& path, std::stop_token stopToken,
                       ProgressCallback progress) {
    if (stopToken.stop_requested()) throw DxfImportCancelled();
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Could not open DXF file");
    input.seekg(0, std::ios::end);
    const std::uint64_t totalBytes = static_cast<std::uint64_t>(input.tellg());
    input.seekg(0, std::ios::beg);
    if (totalBytes == 0) throw std::runtime_error("DXF file is empty");

    PairReader reader(input, stopToken, totalBytes, std::move(progress));
    Document document;
    document.reserveModels(4096);
    std::string section;
    LayerMap layers;
    BlockMap blocks;
    std::string activeBlock;
    EntityProperties defaultLayer;
    defaultLayer.layer = "0";
    defaultLayer.lineType = defaultLayer.effectiveLineType = "CONTINUOUS";
    defaultLayer.colorIndex = 7;
    defaultLayer.effectiveColor = aciColor(7);
    layers.emplace("0", defaultLayer);
    document.setLayerProperties(defaultLayer);
    std::size_t entityCount{};
    while (const auto pair = reader.next()) {
        if (pair->code != 0) continue;
        if (pair->value == "SECTION") {
            const auto name = reader.next();
            section = name && name->code == 2 ? name->value : std::string{};
            continue;
        }
        if (pair->value == "ENDSEC") { section.clear(); activeBlock.clear(); continue; }
        if (pair->value == "EOF") break;
        if (section == "TABLES" && pair->value == "LAYER") {
            auto layer = readLayerProperties(fields(reader));
            document.setLayerProperties(layer);
            layers[layer.layer] = std::move(layer);
            continue;
        }
        if (section == "BLOCKS") {
            if (pair->value == "BLOCK") {
                const auto header = fields(reader);
                activeBlock = blockKey(text(header, 2, text(header, 3)));
                if (!activeBlock.empty()) {
                    auto& block = blocks[activeBlock];
                    block = BlockDefinition{};
                    block.base = point(header, 10, 20, 30);
                }
            } else if (pair->value == "ENDBLK") {
                (void)fields(reader);
                activeBlock.clear();
            } else if (!activeBlock.empty()) {
                const auto entityFields = fields(reader);
                appendBlockEntity(blocks.at(activeBlock), pair->value, reader, entityFields, layers);
            }
            continue;
        }
        if (section != "ENTITIES") continue;
        if (++entityCount > 2'000'000) throw std::runtime_error("DXF entity limit exceeded");
        const auto entityFields = fields(reader);
        if (pair->value == "INSERT" || pair->value == "DIMENSION") {
            std::unordered_set<std::string> stack;
            std::size_t expandedCount = document.models().size();
            const auto root = layers.find("0");
            const EntityProperties rootProperties = root == layers.end() ? EntityProperties{} : root->second;
            expandInsert(document, entityFields, pair->value == "DIMENSION", blocks, layers,
                         AffineTransform{}, rootProperties,
                         stack, expandedCount, 0);
        } else if (pair->value == "POLYLINE") readLegacyPolyline(document, reader, entityFields, layers);
        else addSimpleEntity(document, pair->value, entityFields, layers);
    }
    return document;
}

void writePair(std::ostream& output, int code, const auto& value) {
    output << code << '\n' << value << '\n';
}

namespace {

// AC1015 (R2000) yazici. R2000 okuyuculari (AutoCAD dahil) her nesnede
// handle (5), sahip (330) ve alt sinif isaretleri (100), ayrica zorunlu
// tablolar (VPORT, LTYPE, LAYER, STYLE, VIEW, UCS, APPID, DIMSTYLE,
// BLOCK_RECORD), model/kagit alani bloklari ve kok sozluk bekler.
class DxfWriter {
public:
    explicit DxfWriter(std::ostream& output) : out_(output) {}

    std::string next() {
        std::ostringstream text;
        text << std::uppercase << std::hex << nextHandle_++;
        return text.str();
    }
    std::string handseed() const {
        std::ostringstream text;
        text << std::uppercase << std::hex << nextHandle_;
        return text.str();
    }
    template <typename T> void pair(int code, const T& value) { writePair(out_, code, value); }

private:
    std::ostream& out_;
    std::uint64_t nextHandle_{1};
};

struct LineTypePattern { const char* name; const char* description; std::vector<double> elements; };

const std::vector<LineTypePattern>& knownLineTypes() {
    static const std::vector<LineTypePattern> patterns{
        {"DASHED", "Dashed __ __ __", {0.5, -0.25}},
        {"HIDDEN", "Hidden _ _ _", {0.25, -0.125}},
        {"CENTER", "Center ____ _ ____", {1.25, -0.25, 0.25, -0.25}},
        {"PHANTOM", "Phantom ____ _ _ ____", {1.25, -0.25, 0.25, -0.25, 0.25, -0.25}},
        {"DOT", "Dot . . . .", {0.0, -0.25}},
        {"DASHDOT", "Dash dot __ . __", {0.5, -0.25, 0.0, -0.25}},
        {"DIVIDE", "Divide __ . . __", {0.5, -0.25, 0.0, -0.25, 0.0, -0.25}},
        {"BORDER", "Border __ __ . __", {0.5, -0.25, 0.5, -0.25, 0.0, -0.25}},
    };
    return patterns;
}

std::string upperAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::toupper(character));
    });
    return value;
}

bool isLogicalLineType(const std::string& name) {
    const auto upper = upperAscii(name);
    return upper.empty() || upper == "BYLAYER" || upper == "BYBLOCK" || upper == "CONTINUOUS";
}

void writeEntityHeader(DxfWriter& w, const char* type, const std::string& owner,
                       const EntityProperties& properties) {
    w.pair(0, type);
    w.pair(5, w.next());
    w.pair(330, owner);
    w.pair(100, "AcDbEntity");
    w.pair(8, properties.layer.empty() ? "0" : properties.layer);
    if (!properties.lineType.empty()) w.pair(6, properties.lineType);
    w.pair(62, properties.colorIndex);
    if (properties.trueColor) w.pair(420, *properties.trueColor);
    w.pair(370, properties.lineWeight);
    if (std::abs(properties.lineTypeScale - 1.0) > 1e-12) w.pair(48, properties.lineTypeScale);
    if (properties.transparency) w.pair(440, properties.transparency);
    if (!properties.visible) w.pair(60, 1);
}

void writeThickness(DxfWriter& w, const EntityProperties& properties) {
    if (std::abs(properties.thickness) > 1e-12) w.pair(39, properties.thickness);
}

} // namespace

bool isPlanarChain(const WireframeModel& model, bool& closed) {
    const auto& vertices = model.vertices();
    const auto& edges = model.edges();
    if (vertices.size() < 2 || (edges.size() != vertices.size() - 1 && edges.size() != vertices.size())) return false;
    for (std::size_t i = 0; i + 1 < vertices.size(); ++i)
        if (edges[i] != Edge{i, i + 1}) return false;
    closed = edges.size() == vertices.size();
    if (closed && edges.back() != Edge{vertices.size() - 1, 0}) return false;
    double z = vertices.front().z;
    for (const auto& vertex : vertices)
        if (std::abs(vertex.z - z) > 1e-9) return false;
    return true;
}

void DxfFile::write(const Document& document, const std::filesystem::path& path) {
    LayerMap exportLayers = document.layers();
    if (!exportLayers.contains("0")) {
        EntityProperties layer;
        layer.layer = "0";
        layer.lineType = layer.effectiveLineType = "CONTINUOUS";
        layer.colorIndex = 7;
        exportLayers.emplace("0", std::move(layer));
    }
    for (const auto& model : document.models()) {
        const auto& entity = model.properties();
        const std::string name = entity.layer.empty() ? "0" : entity.layer;
        if (exportLayers.contains(name)) continue;
        EntityProperties layer;
        layer.layer = name;
        layer.lineType = layer.effectiveLineType = entity.effectiveLineType;
        layer.trueColor = layer.effectiveColor = entity.effectiveColor;
        layer.lineWeight = layer.effectiveLineWeight = entity.effectiveLineWeight;
        exportLayers.emplace(layer.layer, std::move(layer));
    }
    // Kullanilan her cizgi tipi LTYPE tablosunda tanimli olmali.
    std::vector<std::string> lineTypes;
    const auto useLineType = [&](const std::string& name) {
        if (isLogicalLineType(name)) return;
        if (std::find(lineTypes.begin(), lineTypes.end(), name) == lineTypes.end()) lineTypes.push_back(name);
    };
    for (const auto& [name, layer] : exportLayers) {
        (void)name;
        useLineType(layer.effectiveLineType);
    }
    for (const auto& model : document.models()) useLineType(model.properties().lineType);

    std::ostringstream body;
    body << std::setprecision(17);
    DxfWriter w(body);
    const auto symbolTable = [&](const char* name, std::size_t count) {
        w.pair(0, "TABLE");
        w.pair(2, name);
        const std::string handle = w.next();
        w.pair(5, handle);
        w.pair(330, "0");
        w.pair(100, "AcDbSymbolTable");
        w.pair(70, count);
        return handle;
    };
    const auto recordStart = [&](const char* type, const std::string& table, const char* subclass) {
        w.pair(0, type);
        w.pair(5, w.next());
        w.pair(330, table);
        w.pair(100, "AcDbSymbolTableRecord");
        w.pair(100, subclass);
    };

    w.pair(0, "SECTION"); w.pair(2, "CLASSES"); w.pair(0, "ENDSEC");
    w.pair(0, "SECTION"); w.pair(2, "TABLES");

    {
        const auto table = symbolTable("VPORT", 1);
        recordStart("VPORT", table, "AcDbViewportTableRecord");
        w.pair(2, "*Active"); w.pair(70, 0);
        w.pair(10, 0.0); w.pair(20, 0.0); w.pair(11, 1.0); w.pair(21, 1.0);
        w.pair(12, 0.0); w.pair(22, 0.0); w.pair(13, 0.0); w.pair(23, 0.0);
        w.pair(14, 1.0); w.pair(24, 1.0); w.pair(15, 1.0); w.pair(25, 1.0);
        w.pair(16, 0.0); w.pair(26, 0.0); w.pair(36, 1.0);
        w.pair(17, 0.0); w.pair(27, 0.0); w.pair(37, 0.0);
        w.pair(40, 100.0); w.pair(41, 1.5); w.pair(42, 50.0); w.pair(43, 0.0); w.pair(44, 0.0);
        w.pair(50, 0.0); w.pair(51, 0.0);
        w.pair(71, 0); w.pair(72, 100); w.pair(73, 1); w.pair(74, 3);
        w.pair(75, 0); w.pair(76, 0); w.pair(77, 0); w.pair(78, 0);
        w.pair(0, "ENDTAB");
    }
    {
        const auto table = symbolTable("LTYPE", 3 + lineTypes.size());
        for (const char* name : {"ByBlock", "ByLayer", "Continuous"}) {
            recordStart("LTYPE", table, "AcDbLinetypeTableRecord");
            w.pair(2, name); w.pair(70, 0);
            w.pair(3, std::string(name) == "Continuous" ? "Solid line" : "");
            w.pair(72, 65); w.pair(73, 0); w.pair(40, 0.0);
        }
        for (const auto& name : lineTypes) {
            const auto upper = upperAscii(name);
            const auto& known = knownLineTypes();
            const auto found = std::find_if(known.begin(), known.end(), [&](const LineTypePattern& pattern) {
                return upper == pattern.name;
            });
            recordStart("LTYPE", table, "AcDbLinetypeTableRecord");
            w.pair(2, name); w.pair(70, 0);
            w.pair(3, found != known.end() ? found->description : "");
            w.pair(72, 65);
            const std::vector<double> elements = found != known.end() ? found->elements : std::vector<double>{};
            w.pair(73, elements.size());
            double total = 0.0;
            for (const double element : elements) total += std::abs(element);
            w.pair(40, total);
            for (const double element : elements) { w.pair(49, element); w.pair(74, 0); }
        }
        w.pair(0, "ENDTAB");
    }
    {
        const auto table = symbolTable("LAYER", exportLayers.size());
        for (const auto& [name, layer] : exportLayers) {
            recordStart("LAYER", table, "AcDbLayerTableRecord");
            w.pair(2, name);
            // 70 bitleri: 1 = dondurulmus, 4 = kilitli. Kapali katman, renk
            // NEGATIF yazilarak belirtilir (DXF kurali); eskiden kapali katman
            // "dondurulmus" bayragiyla yaziliyor, kilit bilgisi kayboluyordu.
            w.pair(70, (layer.frozen ? 1 : 0) | (layer.locked ? 4 : 0));
            const int color = layer.colorIndex > 0 && layer.colorIndex < 256 ? layer.colorIndex : 7;
            w.pair(62, layer.visible ? color : -color);
            if (layer.trueColor) w.pair(420, *layer.trueColor);
            const std::string lineType = isLogicalLineType(layer.effectiveLineType)
                ? std::string("Continuous") : layer.effectiveLineType;
            w.pair(6, lineType);
            if (!layer.plottable) w.pair(290, 0);
            w.pair(370, layer.effectiveLineWeight);
        }
        w.pair(0, "ENDTAB");
    }
    {
        const auto table = symbolTable("STYLE", 1);
        recordStart("STYLE", table, "AcDbTextStyleTableRecord");
        w.pair(2, "Standard"); w.pair(70, 0); w.pair(40, 0.0); w.pair(41, 1.0); w.pair(50, 0.0);
        w.pair(71, 0); w.pair(42, 2.5); w.pair(3, "txt"); w.pair(4, "");
        w.pair(0, "ENDTAB");
    }
    { symbolTable("VIEW", 0); w.pair(0, "ENDTAB"); }
    { symbolTable("UCS", 0); w.pair(0, "ENDTAB"); }
    {
        const auto table = symbolTable("APPID", 1);
        recordStart("APPID", table, "AcDbRegAppTableRecord");
        w.pair(2, "ACAD"); w.pair(70, 0);
        w.pair(0, "ENDTAB");
    }
    {
        // DIMSTYLE tablosu ek alt sinif tasir; kayit handle'i 105 koduyla yazilir.
        w.pair(0, "TABLE"); w.pair(2, "DIMSTYLE");
        const std::string table = w.next();
        w.pair(5, table); w.pair(330, "0"); w.pair(100, "AcDbSymbolTable"); w.pair(70, 1);
        w.pair(100, "AcDbDimStyleTable"); w.pair(71, 0);
        w.pair(0, "DIMSTYLE"); w.pair(105, w.next()); w.pair(330, table);
        w.pair(100, "AcDbSymbolTableRecord"); w.pair(100, "AcDbDimStyleTableRecord");
        w.pair(2, "Standard"); w.pair(70, 0);
        w.pair(0, "ENDTAB");
    }
    std::string modelSpaceRecord;
    std::string paperSpaceRecord;
    {
        const auto table = symbolTable("BLOCK_RECORD", 2);
        w.pair(0, "BLOCK_RECORD"); modelSpaceRecord = w.next(); w.pair(5, modelSpaceRecord);
        w.pair(330, table); w.pair(100, "AcDbSymbolTableRecord"); w.pair(100, "AcDbBlockTableRecord");
        w.pair(2, "*Model_Space");
        w.pair(0, "BLOCK_RECORD"); paperSpaceRecord = w.next(); w.pair(5, paperSpaceRecord);
        w.pair(330, table); w.pair(100, "AcDbSymbolTableRecord"); w.pair(100, "AcDbBlockTableRecord");
        w.pair(2, "*Paper_Space");
        w.pair(0, "ENDTAB");
    }
    w.pair(0, "ENDSEC");

    w.pair(0, "SECTION"); w.pair(2, "BLOCKS");
    for (const auto& [name, record, paper] : {std::tuple{"*Model_Space", modelSpaceRecord, false},
                                              std::tuple{"*Paper_Space", paperSpaceRecord, true}}) {
        w.pair(0, "BLOCK"); w.pair(5, w.next()); w.pair(330, record); w.pair(100, "AcDbEntity");
        if (paper) w.pair(67, 1);
        w.pair(8, "0"); w.pair(100, "AcDbBlockBegin"); w.pair(2, name); w.pair(70, 0);
        w.pair(10, 0.0); w.pair(20, 0.0); w.pair(30, 0.0); w.pair(3, name); w.pair(1, "");
        w.pair(0, "ENDBLK"); w.pair(5, w.next()); w.pair(330, record); w.pair(100, "AcDbEntity");
        if (paper) w.pair(67, 1);
        w.pair(8, "0"); w.pair(100, "AcDbBlockEnd");
    }
    w.pair(0, "ENDSEC");

    w.pair(0, "SECTION"); w.pair(2, "ENTITIES");
    const auto writeLine = [&](Vec3 a, Vec3 b, const EntityProperties& properties) {
        writeEntityHeader(w, "LINE", modelSpaceRecord, properties);
        w.pair(100, "AcDbLine");
        writeThickness(w, properties);
        w.pair(10, a.x); w.pair(20, a.y); w.pair(30, a.z);
        w.pair(11, b.x); w.pair(21, b.y); w.pair(31, b.z);
    };
    for (const auto& model : document.models()) {
        const auto& properties = model.properties();
        if (model.isFace3D() && model.vertices().size() == 4) {
            writeEntityHeader(w, "3DFACE", modelSpaceRecord, properties);
            w.pair(100, "AcDbFace");
            for (std::size_t index = 0; index < 4; ++index) {
                const auto& vertex = model.vertices()[index];
                w.pair(static_cast<int>(10 + index), vertex.x);
                w.pair(static_cast<int>(20 + index), vertex.y);
                w.pair(static_cast<int>(30 + index), vertex.z);
            }
            continue;
        }
        if (model.isPointEntity() && !model.vertices().empty()) {
            const auto point = model.vertices().front();
            writeEntityHeader(w, "POINT", modelSpaceRecord, properties);
            w.pair(100, "AcDbPoint");
            writeThickness(w, properties);
            w.pair(10, point.x); w.pair(20, point.y); w.pair(30, point.z);
            continue;
        }
        if (model.analyticCenter() && model.analyticRadius()) {
            const Vec3 center = *model.analyticCenter();
            const bool xyCircle = std::all_of(model.vertices().begin(), model.vertices().end(),
                [&](const Vec3& vertex) { return std::abs(vertex.z - center.z) <= 1e-9; });
            if (xyCircle) {
                writeEntityHeader(w, "CIRCLE", modelSpaceRecord, properties);
                w.pair(100, "AcDbCircle");
                writeThickness(w, properties);
                w.pair(10, center.x); w.pair(20, center.y); w.pair(30, center.z);
                w.pair(40, *model.analyticRadius());
                continue;
            }
        }
        bool closed{};
        if (isPlanarChain(model, closed)) {
            writeEntityHeader(w, "LWPOLYLINE", modelSpaceRecord, properties);
            w.pair(100, "AcDbPolyline");
            w.pair(90, model.vertices().size()); w.pair(70, closed ? 1 : 0);
            w.pair(38, model.vertices().front().z);
            writeThickness(w, properties);
            for (const auto& vertex : model.vertices()) { w.pair(10, vertex.x); w.pair(20, vertex.y); }
            continue;
        }
        for (const auto& edge : model.edges())
            writeLine(model.vertices()[edge.from], model.vertices()[edge.to], properties);
    }
    w.pair(0, "ENDSEC");

    w.pair(0, "SECTION"); w.pair(2, "OBJECTS");
    {
        const std::string root = w.next();
        const std::string groups = w.next();
        w.pair(0, "DICTIONARY"); w.pair(5, root); w.pair(330, "0"); w.pair(100, "AcDbDictionary");
        w.pair(281, 1); w.pair(3, "ACAD_GROUP"); w.pair(350, groups);
        w.pair(0, "DICTIONARY"); w.pair(5, groups); w.pair(330, root); w.pair(100, "AcDbDictionary");
        w.pair(281, 1);
    }
    w.pair(0, "ENDSEC");
    w.pair(0, "EOF");

    std::ofstream output(path, std::ios::binary);
    if (!output) throw std::runtime_error("Could not open DXF file for writing");
    writePair(output, 0, "SECTION"); writePair(output, 2, "HEADER");
    writePair(output, 9, "$ACADVER"); writePair(output, 1, "AC1015");
    writePair(output, 9, "$HANDSEED"); writePair(output, 5, w.handseed());
    writePair(output, 0, "ENDSEC");
    output << body.str();
    if (!output) throw std::runtime_error("Could not write DXF file");
}

} // namespace mm
