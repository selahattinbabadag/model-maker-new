#include "model_maker/document.hpp"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <istream>
#include <ostream>
#include <algorithm>
#include <iterator>
#include <cctype>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>

namespace mm {
namespace {
EntityProperties defaultLayerProperties() {
    EntityProperties layer;
    layer.layer = "0";
    layer.lineType = layer.effectiveLineType = "CONTINUOUS";
    layer.colorIndex = 7;
    layer.trueColor = layer.effectiveColor = 0xFFFFFFu;
    layer.lineWeight = layer.effectiveLineWeight = 0;
    return layer;
}

std::string lowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

Bounds3 computeModelBounds(const WireframeModel& model) {
    const auto& vertices = model.vertices();
    if (vertices.empty()) return Bounds3{};
    Bounds3 bounds{vertices.front(), vertices.front()};
    for (std::size_t i = 1; i < vertices.size(); ++i) {
        bounds.minimum.x = std::min(bounds.minimum.x, vertices[i].x);
        bounds.minimum.y = std::min(bounds.minimum.y, vertices[i].y);
        bounds.minimum.z = std::min(bounds.minimum.z, vertices[i].z);
        bounds.maximum.x = std::max(bounds.maximum.x, vertices[i].x);
        bounds.maximum.y = std::max(bounds.maximum.y, vertices[i].y);
        bounds.maximum.z = std::max(bounds.maximum.z, vertices[i].z);
    }
    return bounds;
}


Bounds3 mergeBounds(const Bounds3& a, const Bounds3& b) noexcept {
    return {{std::min(a.minimum.x, b.minimum.x), std::min(a.minimum.y, b.minimum.y),
             std::min(a.minimum.z, b.minimum.z)},
            {std::max(a.maximum.x, b.maximum.x), std::max(a.maximum.y, b.maximum.y),
             std::max(a.maximum.z, b.maximum.z)}};
}

bool intersects2D(const Bounds3& a, const Bounds3& b) noexcept {
    return a.maximum.x >= b.minimum.x && a.minimum.x <= b.maximum.x &&
           a.maximum.y >= b.minimum.y && a.minimum.y <= b.maximum.y;
}

bool contains2D(const Bounds3& outer, const Bounds3& inner) noexcept {
    return outer.minimum.x <= inner.minimum.x && outer.minimum.y <= inner.minimum.y &&
           outer.maximum.x >= inner.maximum.x && outer.maximum.y >= inner.maximum.y;
}

std::vector<std::size_t> uniqueIndices(const std::vector<std::size_t>& indices) {
    std::vector<std::size_t> result = indices;
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}
}

Document::Document() {
    auto layer = defaultLayerProperties();
    layers_.emplace(layer.layer, std::move(layer));
}

void Document::addModel(WireframeModel model) {
    ++revision_;
    UndoOp op;
    op.kind = UndoOp::Kind::Add;
    op.index = models_.size();
    op.afterModels.push_back(model);
    recordUndoOp(std::move(op));
    models_.push_back(std::move(model));
    const std::size_t index = models_.size() - 1;
    if (modelBounds_.size() == index) {
        modelBounds_.push_back(computeModelBounds(models_.back()));
        if (!effectiveCacheDirty_ && effectiveCache_.size() == index)
            effectiveCache_.push_back(resolveEffectiveProperties(index));
        else if (effectiveCache_.size() != models_.size()) effectiveCacheDirty_ = true;
    } else {
        modelBounds_.resize(models_.size());
        effectiveCacheDirty_ = true;
    }
    markPending(index);
    spatialIndexDirty_ = true;
    documentBounds_.reset();
}
void Document::addLine(const Vec3& from, const Vec3& to) { addModel(WireframeModel::line(from, to)); }
void Document::reserveModels(std::size_t count) { models_.reserve(count); }

void Document::moveModels(const std::vector<std::size_t>& indices, const Vec3& displacement) {
    ++revision_;
    UndoOp op;
    op.kind = UndoOp::Kind::Move;
    op.indices = indices;
    op.displacement = displacement;
    recordUndoOp(std::move(op));
    for (const auto index : indices) {
        if (index >= models_.size()) continue;
        models_[index].translate(displacement);
        if (modelBounds_.size() == models_.size())
            modelBounds_[index] = computeModelBounds(models_[index]);
        markPending(index);
    }
    spatialIndexDirty_ = true;
    documentBounds_.reset();
}

void Document::copyModels(const std::vector<std::size_t>& indices, const Vec3& displacement) {
    ++revision_;
    std::vector<WireframeModel> copies;
    copies.reserve(indices.size());
    for (const auto index : indices) {
        if (index < models_.size()) {
            copies.push_back(models_[index]);
            copies.back().translate(displacement);
            UndoOp op;
            op.kind = UndoOp::Kind::Add;
            op.index = models_.size() + copies.size() - 1;
            op.afterModels.push_back(copies.back());
            recordUndoOp(std::move(op));
        }
    }
    const std::size_t firstCopy = models_.size();
    models_.insert(models_.end(), copies.begin(), copies.end());
    if (modelBounds_.size() == firstCopy && effectiveCache_.size() == firstCopy &&
        !effectiveCacheDirty_) {
        for (std::size_t k = 0; k < copies.size(); ++k) {
            modelBounds_.push_back(computeModelBounds(models_[firstCopy + k]));
            effectiveCache_.push_back(resolveEffectiveProperties(firstCopy + k));
            markPending(firstCopy + k);
        }
    } else {
        modelBounds_.resize(models_.size());
        effectiveCacheDirty_ = true;
        for (std::size_t k = 0; k < copies.size(); ++k)
            markPending(firstCopy + k);
    }
    spatialIndexDirty_ = true;
    documentBounds_.reset();
}

std::size_t Document::setModelLayer(const std::vector<std::size_t>& indices, const std::string& layer) {
    ++revision_;
    if (!layers_.contains(layer)) return 0;
    std::size_t changed{};
    std::vector<std::size_t> changedIndices;
    std::vector<EntityProperties> beforeProperties;
    for (const auto index : uniqueIndices(indices)) {
        if (!modelIsEditable(index)) continue;
        changedIndices.push_back(index);
        beforeProperties.push_back(models_[index].properties());
        auto properties = models_[index].properties();
        properties.layer = layer;
        models_[index].setProperties(std::move(properties));
        ++changed;
    }
    recordPropertyChanges(changedIndices, std::move(beforeProperties));
    if (effectiveCache_.size() != models_.size()) effectiveCacheDirty_ = true;
    else {
        for (const auto index : uniqueIndices(indices)) {
            if (index < models_.size()) effectiveCache_[index] = resolveEffectiveProperties(index);
        }
    }
    return changed;
}

std::size_t Document::setModelColor(const std::vector<std::size_t>& indices,
                                    std::optional<std::uint32_t> color) {
    ++revision_;
    std::size_t changed{};
    std::vector<std::size_t> changedIndices;
    std::vector<EntityProperties> beforeProperties;
    for (const auto index : uniqueIndices(indices)) {
        if (!modelIsEditable(index)) continue;
        changedIndices.push_back(index);
        beforeProperties.push_back(models_[index].properties());
        auto properties = models_[index].properties();
        properties.trueColor = color;
        properties.colorIndex = 256;
        if (color) properties.effectiveColor = *color;
        models_[index].setProperties(std::move(properties));
        ++changed;
    }
    recordPropertyChanges(changedIndices, std::move(beforeProperties));
    if (effectiveCache_.size() != models_.size()) effectiveCacheDirty_ = true;
    else {
        for (const auto index : uniqueIndices(indices)) {
            if (index < models_.size()) effectiveCache_[index] = resolveEffectiveProperties(index);
        }
    }
    return changed;
}

std::size_t Document::setModelProfile(const std::vector<std::size_t>& indices,
                                      const std::string& profileName) {
    ++revision_;
    std::size_t changed{};
    std::vector<std::size_t> changedIndices;
    std::vector<EntityProperties> beforeProperties;
    for (const auto index : uniqueIndices(indices)) {
        if (!modelIsEditable(index)) continue;
        changedIndices.push_back(index);
        beforeProperties.push_back(models_[index].properties());
        auto properties = models_[index].properties();
        properties.profileName = profileName;
        models_[index].setProperties(properties);
        ++changed;
    }
    recordPropertyChanges(changedIndices, std::move(beforeProperties));
    if (effectiveCache_.size() != models_.size()) effectiveCacheDirty_ = true;
    else {
        for (const auto index : uniqueIndices(indices)) {
            if (index < models_.size()) effectiveCache_[index] = resolveEffectiveProperties(index);
        }
    }
    return changed;
}

std::size_t Document::setModelLineType(const std::vector<std::size_t>& indices,
                                       const std::string& lineType) {
    ++revision_;
    if (lineType.empty()) return 0;
    std::size_t changed{};
    std::vector<std::size_t> changedIndices;
    std::vector<EntityProperties> beforeProperties;
    for (const auto index : uniqueIndices(indices)) {
        if (!modelIsEditable(index)) continue;
        changedIndices.push_back(index);
        beforeProperties.push_back(models_[index].properties());
        auto properties = models_[index].properties();
        properties.lineType = lineType;
        if (lineType != "BYLAYER") properties.effectiveLineType = lineType;
        models_[index].setProperties(std::move(properties));
        ++changed;
    }
    recordPropertyChanges(changedIndices, std::move(beforeProperties));
    if (effectiveCache_.size() != models_.size()) effectiveCacheDirty_ = true;
    else {
        for (const auto index : uniqueIndices(indices)) {
            if (index < models_.size()) effectiveCache_[index] = resolveEffectiveProperties(index);
        }
    }
    return changed;
}

void Document::deleteModels(const std::vector<std::size_t>& indices) {
    ++revision_;
    std::vector<std::size_t> valid;
    valid.reserve(indices.size());
    for (const auto index : indices)
        if (index < models_.size()) valid.push_back(index);
    std::sort(valid.begin(), valid.end(), std::greater<>{});
    valid.erase(std::unique(valid.begin(), valid.end()), valid.end());
    UndoOp op;
    op.kind = UndoOp::Kind::Delete;
    op.indices = valid;
    for (const auto index : valid) op.beforeModels.push_back(models_[index]);
    recordUndoOp(std::move(op));
    for (const auto index : valid) {
        models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(index));
        if (modelBounds_.size() == models_.size() + 1)
            modelBounds_.erase(modelBounds_.begin() + static_cast<std::ptrdiff_t>(index));
        if (effectiveCache_.size() == models_.size() + 1 && !effectiveCacheDirty_)
            effectiveCache_.erase(effectiveCache_.begin() + static_cast<std::ptrdiff_t>(index));
    }
    if (modelBounds_.size() != models_.size()) modelBounds_.resize(models_.size());
    if (effectiveCache_.size() != models_.size()) effectiveCacheDirty_ = true;
    // Ortadan silme sonraki tüm ağaç girdilerini kaydırır — delta güvensiz,
    // yeniden kuruluma zorla (nadir işlem).
    spatialOrder_.clear();
    spatialNodes_.clear();
    pendingIndexRebuild_.clear();
    pendingMask_.clear();
    spatialIndexDirty_ = true;
    documentBounds_.reset();
    if (!valid.empty()) invalidateDerivedState();
}

void Document::replaceModel(std::size_t index, std::vector<WireframeModel> replacements) {
    ++revision_;
    if (index >= models_.size()) return;
    UndoOp op;
    op.kind = UndoOp::Kind::Replace;
    op.index = index;
    op.beforeModels.push_back(models_[index]);
    for (const auto& replacement : replacements) op.afterModels.push_back(replacement);
    recordUndoOp(std::move(op));
    const auto position = models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(index));
    models_.insert(position, std::make_move_iterator(replacements.begin()),
                   std::make_move_iterator(replacements.end()));
    const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(replacements.size()) - 1;
    if (modelBounds_.size() == models_.size() - delta) {
        modelBounds_.erase(modelBounds_.begin() + static_cast<std::ptrdiff_t>(index));
        for (std::size_t k = 0; k < replacements.size(); ++k)
            modelBounds_.insert(modelBounds_.begin() + static_cast<std::ptrdiff_t>(index + k),
                                computeModelBounds(models_[index + k]));
    } else {
        modelBounds_.resize(models_.size());
    }
    if (!effectiveCacheDirty_ && effectiveCache_.size() == models_.size() - delta) {
        effectiveCache_.erase(effectiveCache_.begin() + static_cast<std::ptrdiff_t>(index));
        for (std::size_t k = 0; k < replacements.size(); ++k)
            effectiveCache_.insert(effectiveCache_.begin() + static_cast<std::ptrdiff_t>(index + k),
                                   resolveEffectiveProperties(index + k));
    } else {
        effectiveCacheDirty_ = true;
    }
    if (delta != 0) {
        // Boyut değişimi sonraki ağaç girdilerini kaydırır — yeniden kur (nadir).
        spatialOrder_.clear();
        spatialNodes_.clear();
        pendingIndexRebuild_.clear();
    pendingMask_.clear();
    } else {
        markPending(index);
    }
    spatialIndexDirty_ = true;
    documentBounds_.reset();
}

void Document::clear() noexcept {
    ++revision_;
    models_.clear();
    layers_.clear();
    {
        // Yeni belge de varsayilan "0" katmanina sahip olmali (kurucuyla ayni).
        auto layer = defaultLayerProperties();
        layers_.emplace(layer.layer, std::move(layer));
    }
    beamLoadsView_.clear();
    undoStack_.clear();
    redoStack_.clear();
    modelBounds_.clear();
    effectiveCache_.clear();
    pendingIndexRebuild_.clear();
    pendingMask_.clear();
    spatialOrder_.clear();
    spatialNodes_.clear();
    documentBounds_.reset();
    spatialIndexDirty_ = true;
    effectiveCacheDirty_ = false;
    nodeConstraints_.clear();
    invalidateDerivedState();
    documentBounds_.reset();
}

static std::string jointKey(const Vec3& pt) {
    // 1e-6'ya yuvarlanir ve -0 sifira cevrilir: kayan nokta gurultusu
    // (0.1+0.2) veya -0.000000 ayni dugumu farkli anahtara dusurmez.
    auto s = [](double v) {
        double rounded = std::round(v * 1e6) / 1e6;
        if (rounded == 0.0) rounded = 0.0;
        return std::to_string(rounded);
    };
    return s(pt.x) + "," + s(pt.y) + "," + s(pt.z);
}

void Document::setNodeConstraint(const Vec3& position, NodeConstraint constraint) {
    nodeConstraints_[jointKey(position)] = constraint;
}

std::optional<NodeConstraint> Document::getNodeConstraint(const Vec3& position) const {
    auto it = nodeConstraints_.find(jointKey(position));
    if (it != nodeConstraints_.end()) return it->second;
    return std::nullopt;
}

const std::unordered_map<std::string, NodeConstraint>& Document::nodeConstraints() const noexcept {
    return nodeConstraints_;
}

void Document::clearNodeConstraints() {
    nodeConstraints_.clear();
}

void Document::setBeamLoad(std::size_t modelIndex, BeamLoad load) {
    if (modelIndex >= models_.size()) return;
    ++revision_;
    models_[modelIndex].setBeamLoad(load);
}

std::optional<BeamLoad> Document::getBeamLoad(std::size_t modelIndex) const {
    if (modelIndex >= models_.size()) return std::nullopt;
    return models_[modelIndex].beamLoad();
}

const std::unordered_map<std::size_t, BeamLoad>& Document::beamLoads() const {
    // Yukler modelde tutulur; silme/trim/undo indeksleri kaydirsa da yuk
    // kendi kirisinde kalir. Bu harita yalnizca anlik indeks goruntusudur.
    beamLoadsView_.clear();
    for (std::size_t i = 0; i < models_.size(); ++i)
        if (const auto& load = models_[i].beamLoad()) beamLoadsView_.emplace(i, *load);
    return beamLoadsView_;
}

void Document::clearBeamLoads() {
    ++revision_;
    for (auto& model : models_) model.setBeamLoad(std::nullopt);
    beamLoadsView_.clear();
}
void Document::recordUndoOp(UndoOp op) {
    if (undoStack_.empty()) return; // kayıt açık değil (toplu yükleme vb.) — geri alınmaz
    undoStack_.back().ops.push_back(std::move(op));
}

void Document::recordPropertyChanges(const std::vector<std::size_t>& indices,
                                     std::vector<EntityProperties> before) {
    if (indices.empty()) return;
    UndoOp op;
    op.kind = UndoOp::Kind::Properties;
    op.indices = indices;
    op.beforeProperties = std::move(before);
    op.afterProperties.reserve(indices.size());
    for (const auto index : indices) op.afterProperties.push_back(models_[index].properties());
    recordUndoOp(std::move(op));
}

void Document::recordLayerState() {
    if (undoStack_.empty()) return;
    undoStack_.back().layersAfter = layers_;
}

void Document::pushSnapshot() {
    // Yeni bir geri-alma kaydı açar; sonraki mutasyonlar bu kayda delta olarak eklenir.
    UndoRecord record;
    record.layersBefore = layers_;
    record.layersAfter = layers_;
    undoStack_.push_back(std::move(record));
    if (undoStack_.size() > kMaxUndoEntries)
        undoStack_.pop_front();
    redoStack_.clear();
}

void Document::applyUndoOp(const UndoOp& op, bool forward) {
    switch (op.kind) {
    case UndoOp::Kind::Add:
        if (forward) {
            if (!op.afterModels.empty())
                models_.insert(models_.begin() + static_cast<std::ptrdiff_t>(op.index),
                               op.afterModels.front());
        } else if (op.index < models_.size()) {
            models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(op.index));
        }
        break;
    case UndoOp::Kind::Delete:
        if (forward) {
            // indices azalan sırada saklı — bu sırayla silme güvenli
            for (const auto index : op.indices)
                if (index < models_.size())
                    models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(index));
        } else {
            // indices azalan sırada; sondan başa (artan) geri ekle
            for (std::size_t k = op.indices.size(); k-- > 0;) {
                const std::size_t index = op.indices[k];
                if (k < op.beforeModels.size() && index <= models_.size())
                    models_.insert(models_.begin() + static_cast<std::ptrdiff_t>(index),
                                   op.beforeModels[k]);
            }
        }
        break;
    case UndoOp::Kind::Replace: {
        if (forward) {
            if (op.index < models_.size())
                models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(op.index));
            for (std::size_t k = 0; k < op.afterModels.size(); ++k)
                models_.insert(models_.begin() + static_cast<std::ptrdiff_t>(op.index + k),
                               op.afterModels[k]);
        } else {
            const std::size_t available = op.index < models_.size()
                ? models_.size() - op.index : 0;
            const std::size_t count = std::min(op.afterModels.size(), available);
            for (std::size_t k = count; k-- > 0;)
                models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(op.index + k));
            if (!op.beforeModels.empty())
                models_.insert(models_.begin() + static_cast<std::ptrdiff_t>(op.index),
                               op.beforeModels.front());
        }
        break;
    }
    case UndoOp::Kind::Move:
        for (const auto index : op.indices)
            if (index < models_.size())
                models_[index].translate(forward ? op.displacement
                                                 : Vec3{-op.displacement.x, -op.displacement.y,
                                                        -op.displacement.z});
        break;
    case UndoOp::Kind::Properties: {
        const auto& values = forward ? op.afterProperties : op.beforeProperties;
        for (std::size_t k = 0; k < op.indices.size() && k < values.size(); ++k)
            if (op.indices[k] < models_.size()) models_[op.indices[k]].setProperties(values[k]);
        break;
    }
    }
}

bool Document::undo() {
    ++revision_;
    while (!undoStack_.empty() && undoStack_.back().ops.empty() &&
           undoStack_.back().layersBefore == undoStack_.back().layersAfter)
        undoStack_.pop_back();
    if (undoStack_.empty()) return false;
    UndoRecord record = std::move(undoStack_.back());
    undoStack_.pop_back();
    for (auto it = record.ops.rbegin(); it != record.ops.rend(); ++it)
        applyUndoOp(*it, false);
    layers_ = record.layersBefore;
    redoStack_.push_back(std::move(record));
    rebuildDerivedState();
    return true;
}

bool Document::redo() {
    ++revision_;
    if (redoStack_.empty()) return false;
    UndoRecord record = std::move(redoStack_.back());
    redoStack_.pop_back();
    for (const auto& op : record.ops)
        applyUndoOp(op, true);
    layers_ = record.layersAfter;
    undoStack_.push_back(std::move(record));
    if (undoStack_.size() > kMaxUndoEntries)
        undoStack_.pop_front();
    rebuildDerivedState();
    return true;
}

bool Document::canUndo() const noexcept {
    for (auto it = undoStack_.rbegin(); it != undoStack_.rend(); ++it)
        if (!it->ops.empty() || it->layersBefore != it->layersAfter) return true;
    return false;
}

bool Document::canRedo() const noexcept {
    return !redoStack_.empty();
}

void Document::clearHistory() noexcept {
    undoStack_.clear();
    redoStack_.clear();
}
std::vector<WireframeModel>& Document::mutableModels() noexcept { return models_; }
const std::vector<WireframeModel>& Document::models() const noexcept { return models_; }
void Document::setLayerProperties(EntityProperties properties) {
    if (properties.layer.empty()) return;
    layers_[properties.layer] = std::move(properties);
    ++revision_;
    recordLayerState();
    effectiveCacheDirty_ = true;
}
const std::unordered_map<std::string, EntityProperties>& Document::layers() const noexcept { return layers_; }

bool Document::createLayer(std::string name) {
    if (name.empty() || layers_.contains(name)) return false;
    EntityProperties layer;
    layer.layer = std::move(name);
    layer.lineType = layer.effectiveLineType = "CONTINUOUS";
    layer.colorIndex = 7;
    layer.trueColor = layer.effectiveColor = 0xFFFFFFu;
    layer.lineWeight = layer.effectiveLineWeight = 0;
    layers_.emplace(layer.layer, std::move(layer));
    ++revision_;
    recordLayerState();
    effectiveCacheDirty_ = true;
    return true;
}

bool Document::deleteLayer(const std::string& name) {
    if (name.empty() || name == "0" || !layers_.contains(name)) return false;
    if (std::any_of(models_.begin(), models_.end(), [&](const WireframeModel& model) {
            return model.properties().layer == name;
        })) return false;
    const bool erased = layers_.erase(name) == 1;
    ++revision_;
    if (erased) recordLayerState();
    effectiveCacheDirty_ = true;
    return erased;
}

bool Document::renameLayer(const std::string& oldName, std::string newName) {
    if (oldName.empty() || oldName == "0" || newName.empty() || layers_.contains(newName)) return false;
    const auto found = layers_.find(oldName);
    if (found == layers_.end()) return false;
    ++revision_;
    EntityProperties layer = found->second;
    layers_.erase(found);
    layer.layer = newName;
    layers_.emplace(newName, std::move(layer));
    std::vector<std::size_t> renamed;
    std::vector<EntityProperties> before;
    for (std::size_t i = 0; i < models_.size(); ++i) {
        if (models_[i].properties().layer != oldName) continue;
        renamed.push_back(i);
        before.push_back(models_[i].properties());
        EntityProperties properties = models_[i].properties();
        properties.layer = newName;
        models_[i].setProperties(std::move(properties));
    }
    // Katman adi geri alininca modellerin katman alani da geri donmeli,
    // yoksa modeller artik var olmayan bir katmana bagli kalir.
    recordPropertyChanges(renamed, std::move(before));
    recordLayerState();
    effectiveCacheDirty_ = true;
    return true;
}

std::vector<std::string> Document::layerNames(std::string filter) const {
    const std::string loweredFilter = lowerAscii(std::move(filter));
    std::vector<std::string> result;
    result.reserve(layers_.size());
    for (const auto& [name, properties] : layers_) {
        (void)properties;
        if (loweredFilter.empty() || lowerAscii(name).find(loweredFilter) != std::string::npos)
            result.push_back(name);
    }
    std::sort(result.begin(), result.end(), [](const std::string& left, const std::string& right) {
        if (left == "0") return right != "0";
        if (right == "0") return false;
        return lowerAscii(left) < lowerAscii(right);
    });
    return result;
}

EntityProperties Document::resolveEffectiveProperties(std::size_t index) const {
    const WireframeModel& model = models_[index];
    EntityProperties result = model.properties();
    const auto found = layers_.find(result.layer);
    if (found == layers_.end()) return result;
    const EntityProperties& layer = found->second;
    result.visible = result.visible && layer.visible && !layer.frozen;
    result.frozen = layer.frozen;
    result.locked = layer.locked;
    result.plottable = layer.plottable;
    result.description = layer.description;
    if (!result.trueColor && (result.colorIndex <= 0 || result.colorIndex >= 256))
        result.effectiveColor = layer.effectiveColor;
    if (result.lineType.empty() || result.lineType == "BYLAYER" || result.lineType == "BYBLOCK")
        result.effectiveLineType = layer.effectiveLineType;
    if (result.lineWeight < 0) result.effectiveLineWeight = layer.effectiveLineWeight;
    if (result.transparency == 0) result.transparency = layer.transparency;
    return result;
}

EntityProperties Document::effectiveProperties(const WireframeModel& model) const {
    const std::size_t index = static_cast<std::size_t>(&model - models_.data());
    return effectiveProperties(index);
}

const EntityProperties& Document::effectiveProperties(std::size_t index) const {
    ensureEffectiveCache();
    return effectiveCache_[index];
}

void Document::ensureEffectiveCache() const {
    if (!effectiveCacheDirty_) return;
    effectiveCache_.resize(models_.size());
    for (std::size_t i = 0; i < models_.size(); ++i)
        effectiveCache_[i] = resolveEffectiveProperties(i);
    effectiveCacheDirty_ = false;
}

bool Document::modelIsEditable(std::size_t index) const {
    if (index >= models_.size()) return false;
    const auto& properties = effectiveProperties(index);
    return properties.visible && !properties.locked;
}

void Document::rebuildDerivedState() {
    modelBounds_.resize(models_.size());
    for (std::size_t i = 0; i < models_.size(); ++i)
        modelBounds_[i] = computeModelBounds(models_[i]);
    pendingIndexRebuild_.clear();
    pendingMask_.clear();
    spatialOrder_.clear();
    spatialNodes_.clear();
    documentBounds_.reset();
    effectiveCacheDirty_ = true;
    spatialIndexDirty_ = true;
}

void Document::markPending(std::size_t index) {
    // Pending uyelerini agac emisyonundan dislamak icin O(1) maske.
    // Benzersiz uyelik: ayni indeks pending'de yalnizca BIR kez bulunur.
    // move/replace agacta zaten var olan indeksi de isaretler; agac gezintisi
    // onu atlar, pending taramasi taze sinirlarla TEK kopya uretir.
    if (index >= pendingMask_.size()) pendingMask_.resize(models_.size(), 0);
    if (pendingMask_[index]) return;
    pendingMask_[index] = 1;
    pendingIndexRebuild_.push_back(index);
}

void Document::invalidateDerivedState() noexcept {
    spatialIndexDirty_ = true;
    effectiveCacheDirty_ = true;
}

void Document::ensureSpatialIndex() const {
    if (!spatialIndexDirty_) return;
    // Amortize: küçük delta setleri için bayat ağaç + taze delta sorguları
    // yeterli; ağaç yalnızca delta büyüyünce / yapı bozulunca kurulur.
    const bool pendingLarge = pendingIndexRebuild_.size() > kMaxPendingIndexEntries;
    const bool shrunkALot = spatialOrder_.size() > models_.size() + models_.size() / 4 + 4'096;
    const bool boundsStale = modelBounds_.size() != models_.size();
    const bool treeMissing = spatialNodes_.empty() && !models_.empty();
    if (!pendingLarge && !shrunkALot && !boundsStale && !treeMissing) {
        spatialIndexDirty_ = false;
        return;
    }
    if (boundsStale) {
        modelBounds_.resize(models_.size());
        for (std::size_t i = 0; i < models_.size(); ++i)
            modelBounds_[i] = computeModelBounds(models_[i]);
    }
    spatialOrder_.clear();
    spatialOrder_.reserve(models_.size());
    documentBounds_.reset();
    for (std::size_t index = 0; index < models_.size(); ++index) {
        const auto& vertices = models_[index].vertices();
        if (vertices.empty()) continue;
        Bounds3 bounds{vertices.front(), vertices.front()};
        for (const auto& vertex : vertices) {
            bounds.minimum.x = std::min(bounds.minimum.x, vertex.x);
            bounds.minimum.y = std::min(bounds.minimum.y, vertex.y);
            bounds.minimum.z = std::min(bounds.minimum.z, vertex.z);
            bounds.maximum.x = std::max(bounds.maximum.x, vertex.x);
            bounds.maximum.y = std::max(bounds.maximum.y, vertex.y);
            bounds.maximum.z = std::max(bounds.maximum.z, vertex.z);
        }
        modelBounds_[index] = bounds;
        spatialOrder_.push_back(index);
        documentBounds_ = documentBounds_ ? mergeBounds(*documentBounds_, bounds) : bounds;
    }
    spatialNodes_.clear();
    spatialNodes_.reserve(spatialOrder_.size() * 2);
    if (!spatialOrder_.empty()) buildSpatialNode(0, spatialOrder_.size());
    pendingIndexRebuild_.clear();
    pendingMask_.clear();
    spatialIndexDirty_ = false;
}

std::size_t Document::buildSpatialNode(std::size_t begin, std::size_t end) const {
    Bounds3 bounds = modelBounds_[spatialOrder_[begin]];
    for (std::size_t i = begin + 1; i < end; ++i)
        bounds = mergeBounds(bounds, modelBounds_[spatialOrder_[i]]);
    const std::size_t nodeIndex = spatialNodes_.size();
    spatialNodes_.push_back({bounds, begin, end});
    if (end - begin <= 16) return nodeIndex;

    const double xSpan = bounds.maximum.x - bounds.minimum.x;
    const double ySpan = bounds.maximum.y - bounds.minimum.y;
    const bool splitX = xSpan >= ySpan;
    const std::size_t middle = begin + (end - begin) / 2;
    std::nth_element(spatialOrder_.begin() + static_cast<std::ptrdiff_t>(begin),
                     spatialOrder_.begin() + static_cast<std::ptrdiff_t>(middle),
                     spatialOrder_.begin() + static_cast<std::ptrdiff_t>(end),
                     [&](std::size_t a, std::size_t b) {
        const auto center = [&](std::size_t index) {
            const auto& value = modelBounds_[index];
            return splitX ? value.minimum.x + value.maximum.x : value.minimum.y + value.maximum.y;
        };
        return center(a) < center(b);
    });
    const std::size_t left = buildSpatialNode(begin, middle);
    const std::size_t right = buildSpatialNode(middle, end);
    spatialNodes_[nodeIndex].left = left;
    spatialNodes_[nodeIndex].right = right;
    return nodeIndex;
}

void Document::querySpatialNode(std::size_t nodeIndex, const Bounds3& area,
                                std::vector<std::size_t>& result) const {
    const auto& node = spatialNodes_[nodeIndex];
    if (!intersects2D(node.bounds, area)) return;
    constexpr std::size_t noNode = static_cast<std::size_t>(-1);
    if (node.left == noNode) {
        // Yaprak tamamen sorgu alanı içindeyse tüm modelleri kapsar — model
        // başına sınır testi gerekmez; tek seferde reserve + aralık kopyası.
        if (contains2D(area, node.bounds)) {
            for (std::size_t i = node.begin; i < node.end; ++i) {
                const auto modelIndex = spatialOrder_[i];
                if (modelIndex >= models_.size()) continue; // silinmis bayat girdi
                if (modelIndex < pendingMask_.size() && pendingMask_[modelIndex]) continue; // pending uyesi
                result.push_back(modelIndex);
            }
            return;
        }
        for (std::size_t i = node.begin; i < node.end; ++i) {
            const auto modelIndex = spatialOrder_[i];
            if (modelIndex >= models_.size()) continue; // silinmiş bayat girdi
            if (modelIndex < pendingMask_.size() && pendingMask_[modelIndex]) continue; // pending uyesi
            if (intersects2D(modelBounds_[modelIndex], area)) result.push_back(modelIndex);
        }
        return;
    }
    querySpatialNode(node.left, area, result);
    querySpatialNode(node.right, area, result);
}

std::optional<Bounds3> Document::bounds() const {
    ensureSpatialIndex();
    if (!documentBounds_) {
        for (std::size_t i = 0; i < models_.size(); ++i) {
            if (models_[i].vertices().empty()) continue;
            documentBounds_ = documentBounds_ ? mergeBounds(*documentBounds_, modelBounds_[i])
                                              : modelBounds_[i];
        }
    }
    return documentBounds_;
}

const std::vector<Bounds3>& Document::modelBounds() const {
    ensureSpatialIndex();
    return modelBounds_;
}

std::vector<std::size_t> Document::queryBounds(
    const std::function<bool(const Bounds3&)>& intersects) const {
    ensureSpatialIndex();
    std::vector<std::size_t> result;
    if (spatialNodes_.empty()) return result;
    std::vector<std::size_t> pending{0};
    while (!pending.empty()) {
        const std::size_t nodeIndex = pending.back();
        pending.pop_back();
        const auto& node = spatialNodes_[nodeIndex];
        if (!intersects(node.bounds)) continue;
        if (node.left == static_cast<std::size_t>(-1)) {
            for (std::size_t position = node.begin; position < node.end; ++position) {
                const std::size_t modelIndex = spatialOrder_[position];
                if (modelIndex >= models_.size()) continue; // silinmiş bayat girdi
                if (intersects(modelBounds_[modelIndex])) result.push_back(modelIndex);
            }
        } else {
            pending.push_back(node.right);
            pending.push_back(node.left);
        }
    }
    for (const auto index : pendingIndexRebuild_) {
        if (index >= models_.size()) continue;
        if (intersects(modelBounds_[index])) result.push_back(index);
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

std::vector<std::size_t> Document::query2D(Vec3 minimum, Vec3 maximum) const {
    ensureSpatialIndex();
    Bounds3 area{{std::min(minimum.x, maximum.x), std::min(minimum.y, maximum.y),
                  std::min(minimum.z, maximum.z)},
                 {std::max(minimum.x, maximum.x), std::max(minimum.y, maximum.y),
                  std::max(minimum.z, maximum.z)}};
    std::vector<std::size_t> result;
    // Ağaç yaprakları her modeli tam olarak bir kez üretir; pending listesi
    // ağaçta olmayan modelleri kapsar — kümeler ayrık. sort+unique gereksizdi
    // ve büyük pencerelerde sorgunun maliyetinin büyük kısmıydı.
    if (!spatialNodes_.empty()) querySpatialNode(0, area, result);
    if (!pendingIndexRebuild_.empty())
        result.reserve(result.size() + pendingIndexRebuild_.size());
    for (const auto index : pendingIndexRebuild_) {
        if (index >= models_.size()) continue;
        if (intersects2D(modelBounds_[index], area)) result.push_back(index);
    }
    return result;
}

namespace {
// MMW3: geometriyle birlikte ozellikler (katman, renk, cizgi tipi, profil...),
// analitik daire merkezi/yaricapi, ekleme noktasi, kiris yuku ve katman
// tablosu da yazilir. Metin alanlari std::quoted ile (bosluk/tirnak guvenli).
void writeProperties(std::ostream& output, const EntityProperties& p) {
    output << std::quoted(p.layer) << ' ' << std::quoted(p.profileName) << ' '
           << std::quoted(p.lineType) << ' ' << p.colorIndex << ' '
           << (p.trueColor ? 1 : 0) << ' ' << p.trueColor.value_or(0u) << ' '
           << p.lineWeight << ' ' << p.thickness << ' ' << p.lineTypeScale << ' '
           << p.transparency << ' ' << p.visible << ' ' << p.frozen << ' ' << p.locked << ' '
           << p.plottable << ' ' << std::quoted(p.description) << ' ' << p.effectiveColor << ' '
           << p.effectiveLineWeight << ' ' << std::quoted(p.effectiveLineType) << '\n';
}

EntityProperties readProperties(std::istream& input) {
    EntityProperties p;
    int hasTrueColor{};
    std::uint32_t trueColor{};
    if (!(input >> std::quoted(p.layer) >> std::quoted(p.profileName) >> std::quoted(p.lineType) >>
          p.colorIndex >> hasTrueColor >> trueColor >> p.lineWeight >> p.thickness >>
          p.lineTypeScale >> p.transparency >> p.visible >> p.frozen >> p.locked >> p.plottable >>
          std::quoted(p.description) >> p.effectiveColor >> p.effectiveLineWeight >>
          std::quoted(p.effectiveLineType)))
        throw std::runtime_error("Invalid property data");
    if (hasTrueColor) p.trueColor = trueColor;
    return p;
}
}

void Document::save(const std::filesystem::path& path) const {
    std::ofstream output(path);
    if (!output) throw std::runtime_error("Could not open file for writing");

    output.precision(17);
    output << "MMW3\n" << layers_.size() << '\n';
    for (const auto& [name, layer] : layers_) {
        (void)name;
        writeProperties(output, layer);
    }
    output << models_.size() << '\n';
    for (const auto& model : models_) {
        output << model.vertices().size() << ' ' << model.edges().size() << ' '
               << model.faces().size() << ' ' << model.isPointEntity() << ' '
               << model.isFace3D() << '\n';
        for (const auto& vertex : model.vertices()) output << vertex.x << ' ' << vertex.y << ' ' << vertex.z << '\n';
        for (const auto& edge : model.edges()) output << edge.from << ' ' << edge.to << '\n';
        for (const auto& face : model.faces()) {
            output << face.size();
            for (const auto index : face) output << ' ' << index;
            output << '\n';
        }
        const auto center = model.analyticCenter();
        const auto radius = model.analyticRadius();
        const bool circle = center && radius;
        output << circle << ' ' << (circle ? center->x : 0.0) << ' ' << (circle ? center->y : 0.0)
               << ' ' << (circle ? center->z : 0.0) << ' ' << (circle ? *radius : 0.0) << '\n';
        const auto insertion = model.insertionPoint();
        output << insertion.has_value() << ' ' << (insertion ? insertion->x : 0.0) << ' '
               << (insertion ? insertion->y : 0.0) << ' ' << (insertion ? insertion->z : 0.0) << '\n';
        const auto& load = model.beamLoad();
        output << load.has_value() << ' ' << (load ? load->wY : 0.0) << ' '
               << (load ? load->wZ : 0.0) << '\n';
        writeProperties(output, model.properties());
    }
    if (!output) throw std::runtime_error("Could not write document");
}

void Document::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Could not open file for reading");

    std::string signature;
    if (!(input >> signature) ||
        (signature != "MMW1" && signature != "MMW2" && signature != "MMW3"))
        throw std::runtime_error("Invalid Model Maker file");
    const bool version3 = signature == "MMW3";
    const bool version2 = signature == "MMW2" || version3;

    std::unordered_map<std::string, EntityProperties> loadedLayers;
    if (version3) {
        std::size_t layerCount{};
        if (!(input >> layerCount) || layerCount > 100000) throw std::runtime_error("Invalid layer data");
        for (std::size_t i = 0; i < layerCount; ++i) {
            auto layer = readProperties(input);
            if (!layer.layer.empty()) loadedLayers[layer.layer] = std::move(layer);
        }
    }

    std::size_t modelCount{};
    if (!(input >> modelCount) || modelCount > 100000) throw std::runtime_error("Invalid Model Maker file");

    std::vector<WireframeModel> loaded;
    loaded.reserve(modelCount);
    for (std::size_t i = 0; i < modelCount; ++i) {
        std::size_t vertexCount{}, edgeCount{}, faceCount{};
        bool pointEntity{}, face3D{};
        if (!(input >> vertexCount >> edgeCount) ||
            (version2 && !(input >> faceCount >> pointEntity >> face3D)) ||
            vertexCount > 1000000 || edgeCount > 2000000 || faceCount > 1000000) {
            throw std::runtime_error("Invalid model data");
        }
        std::vector<Vec3> vertices(vertexCount);
        std::vector<Edge> edges(edgeCount);
        std::vector<Face> faces;
        faces.reserve(faceCount);
        for (auto& vertex : vertices) {
            if (!(input >> vertex.x >> vertex.y >> vertex.z)) throw std::runtime_error("Invalid vertex data");
        }
        for (auto& edge : edges) {
            if (!(input >> edge.from >> edge.to)) throw std::runtime_error("Invalid edge data");
        }
        for (std::size_t faceIndex = 0; faceIndex < faceCount; ++faceIndex) {
            std::size_t cornerCount{};
            if (!(input >> cornerCount) || cornerCount < 3 || cornerCount > vertexCount)
                throw std::runtime_error("Invalid face data");
            Face face(cornerCount);
            for (auto& index : face)
                if (!(input >> index) || index >= vertexCount) throw std::runtime_error("Invalid face data");
            faces.push_back(std::move(face));
        }
        if (pointEntity && vertices.size() == 1) {
            loaded.push_back(WireframeModel::point(vertices.front()));
        } else if (face3D && vertices.size() == 4) {
            loaded.push_back(WireframeModel::face3D(
                {vertices[0], vertices[1], vertices[2], vertices[3]}));
        } else {
            loaded.emplace_back(std::move(vertices), std::move(edges), std::move(faces));
        }
        if (version3) {
            bool circle{}, insertion{}, hasLoad{};
            Vec3 center{}, insertionPoint{};
            double radius{};
            BeamLoad load{};
            if (!(input >> circle >> center.x >> center.y >> center.z >> radius) ||
                !(input >> insertion >> insertionPoint.x >> insertionPoint.y >> insertionPoint.z) ||
                !(input >> hasLoad >> load.wY >> load.wZ))
                throw std::runtime_error("Invalid model metadata");
            if (circle && radius > 0.0) loaded.back().setAnalyticCircle(center, radius);
            if (insertion) loaded.back().setInsertionPoint(insertionPoint);
            if (hasLoad) loaded.back().setBeamLoad(load);
            loaded.back().setProperties(readProperties(input));
        }
    }
    // Basarili okumadan SONRA belge tamamen yenilenir: eski belgenin geri
    // alma gecmisi, katmanlari, dugum kisitlari ve uzamsal indeksi tasinmaz
    // (aksi halde Ctrl+Z eski islemleri yeni modellere uygulardi).
    clear();
    for (auto& [name, layer] : loadedLayers) layers_[name] = std::move(layer);
    models_ = std::move(loaded);
    rebuildDerivedState();
}

} // namespace mm
