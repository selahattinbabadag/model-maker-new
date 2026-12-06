#pragma once

#include "model_maker/geometry.hpp"

#include <filesystem>
#include <functional>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mm {

struct Bounds3 {
    Vec3 minimum{};
    Vec3 maximum{};
};

struct UndoOp {
    enum class Kind { Add, Delete, Replace, Move, Properties };
    Kind kind{Kind::Add};
    std::size_t index{};
    std::vector<WireframeModel> beforeModels; // delete: silinenler; replace: eski model
    std::vector<WireframeModel> afterModels;  // add: eklenen; replace: yeni modeller
    std::vector<std::size_t> indices;         // delete (azalan) / move: etkilenen indeksler
    Vec3 displacement{};                      // move: uygulanan yer değiştirme
    std::vector<EntityProperties> beforeProperties; // properties: indices ile hizali eski ozellikler
    std::vector<EntityProperties> afterProperties;  // properties: indices ile hizali yeni ozellikler
};
struct UndoRecord {
    std::vector<UndoOp> ops;
    std::unordered_map<std::string, EntityProperties> layersBefore;
    std::unordered_map<std::string, EntityProperties> layersAfter;
};

class Document {
public:
    Document();
    void addModel(WireframeModel model);
    void addLine(const Vec3& from, const Vec3& to);
    void reserveModels(std::size_t count);
    void moveModels(const std::vector<std::size_t>& indices, const Vec3& displacement);
    void copyModels(const std::vector<std::size_t>& indices, const Vec3& displacement);
    std::size_t setModelLayer(const std::vector<std::size_t>& indices, const std::string& layer);
    std::size_t setModelColor(const std::vector<std::size_t>& indices,
                              std::optional<std::uint32_t> color);
    std::size_t setModelProfile(const std::vector<std::size_t>& indices,
                                const std::string& profileName);
    std::size_t setModelLineType(const std::vector<std::size_t>& indices, const std::string& lineType);
    void deleteModels(const std::vector<std::size_t>& indices);
    void replaceModel(std::size_t index, std::vector<WireframeModel> replacements);
    void clear() noexcept;
    void pushSnapshot();
    bool undo();
    bool redo();
    bool canUndo() const noexcept;
    bool canRedo() const noexcept;
    void clearHistory() noexcept;
    // Her mutasyonda artan icerik surumu — GPU batch yenileme etiketi
    // (boyut degismeyen pozisyon degisikliklerini de yakalar).
    std::uint64_t revision() const noexcept { return revision_; }

    std::vector<WireframeModel>& mutableModels() noexcept;
    const std::vector<WireframeModel>& models() const noexcept;
    void setLayerProperties(EntityProperties properties);
    const std::unordered_map<std::string, EntityProperties>& layers() const noexcept;
    bool createLayer(std::string name);
    bool deleteLayer(const std::string& name);
    bool renameLayer(const std::string& oldName, std::string newName);
    std::vector<std::string> layerNames(std::string filter = {}) const;
    EntityProperties effectiveProperties(const WireframeModel& model) const;
    const EntityProperties& effectiveProperties(std::size_t index) const;
    bool modelIsEditable(std::size_t index) const;
    std::optional<Bounds3> bounds() const;
    const std::vector<Bounds3>& modelBounds() const;
    std::vector<std::size_t> queryBounds(const std::function<bool(const Bounds3&)>& intersects) const;
    std::vector<std::size_t> query2D(Vec3 minimum, Vec3 maximum) const;

    void save(const std::filesystem::path& path) const;
    void load(const std::filesystem::path& path);

    void setNodeConstraint(const Vec3& position, NodeConstraint constraint);
    std::optional<NodeConstraint> getNodeConstraint(const Vec3& position) const;
    const std::unordered_map<std::string, NodeConstraint>& nodeConstraints() const noexcept;
    void clearNodeConstraints();

    void setBeamLoad(std::size_t modelIndex, BeamLoad load);
    std::optional<BeamLoad> getBeamLoad(std::size_t modelIndex) const;
    // Model indeksine gore anlik goruntu (yukler modelin kendisinde saklanir).
    const std::unordered_map<std::size_t, BeamLoad>& beamLoads() const;
    void clearBeamLoads();

private:
    static constexpr std::size_t kMaxUndoEntries = 100;
    std::uint64_t revision_{0};
    static constexpr std::size_t kMaxPendingIndexEntries = 4'096;

    struct SpatialNode {
        Bounds3 bounds{};
        std::size_t begin{};
        std::size_t end{};
        std::size_t left{static_cast<std::size_t>(-1)};
        std::size_t right{static_cast<std::size_t>(-1)};
    };

    void invalidateDerivedState() noexcept;
    void rebuildDerivedState();
    void ensureSpatialIndex() const;
    void ensureEffectiveCache() const;
    std::size_t buildSpatialNode(std::size_t begin, std::size_t end) const;
    void querySpatialNode(std::size_t node, const Bounds3& area,
                          std::vector<std::size_t>& result) const;
    void recordUndoOp(UndoOp op);
    void recordLayerState();
    void recordPropertyChanges(const std::vector<std::size_t>& indices,
                               std::vector<EntityProperties> before);
    void markPending(std::size_t index);
    void applyUndoOp(const UndoOp& op, bool forward);

    std::vector<WireframeModel> models_;
    std::unordered_map<std::string, EntityProperties> layers_;
    std::deque<UndoRecord> undoStack_;
    std::deque<UndoRecord> redoStack_;
    EntityProperties resolveEffectiveProperties(std::size_t index) const;
    mutable bool spatialIndexDirty_{true};
    mutable bool effectiveCacheDirty_{true};
    mutable std::vector<EntityProperties> effectiveCache_;
    mutable std::vector<Bounds3> modelBounds_;
    mutable std::vector<std::size_t> spatialOrder_;
    mutable std::vector<std::size_t> pendingIndexRebuild_;
    mutable std::vector<unsigned char> pendingMask_; // pending uyelik maskesi (O(1))
    mutable std::vector<SpatialNode> spatialNodes_;
    mutable std::optional<Bounds3> documentBounds_;
    std::unordered_map<std::string, NodeConstraint> nodeConstraints_;
    mutable std::unordered_map<std::size_t, BeamLoad> beamLoadsView_;
};

} // namespace mm
