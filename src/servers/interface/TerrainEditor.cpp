#include "servers/interface/EditorUI.hpp"
#include "servers/interface/EditorInspectors.hpp"
#include "IO/MaterialLibrary.hpp"
#include "modules/gltf/AssetLoader.hpp"
#include "scene/TerrainTiles.hpp"
#include "scene/Scene.hpp"
#include "scene/components/MeshRendererComponent.hpp"
#include "scene/components/TerrainComponent.hpp"
#include "scene/components/TransformComponent.hpp"
#include "servers/physics/PhysicsServer.hpp"
#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/Surface.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace Crescendo {
namespace {
    constexpr double brushRayLength = 10000.0;

    Heightfield flatHeightfield(glm::dvec2 size) {
        Heightfield field;
        field.size = size;
        // Aim for 1 m cells while respecting the shared heightfield limit.
        field.cells = glm::ivec2(glm::clamp(glm::ceil(size), glm::dvec2(1), glm::dvec2(Heightfield::maxCells)));
        field.heights.resize(static_cast<size_t>((field.cells.x + 1) * (field.cells.y + 1)));
        return field;
    }

    TerrainTileView tileView(const TerrainComponent& terrain) {
        return {terrain.owner->origin, &terrain.Data()};
    }

    std::vector<TerrainComponent*> landscapeTiles(const Scene& scene) {
        std::vector<TerrainComponent*> tiles;
        for (auto* entity : scene.entities) {
            auto* terrain = entity ? entity->GetComponent<TerrainComponent>() : nullptr;
            if (terrain && !terrain->Data().heights.empty()) tiles.push_back(terrain);
        }
        return tiles;
    }

    std::vector<TerrainTileView> tileViews(const std::vector<TerrainComponent*>& tiles) {
        std::vector<TerrainTileView> views;
        views.reserve(tiles.size());
        for (const auto* tile : tiles) views.push_back(tileView(*tile));
        return views;
    }

    std::vector<TerrainComponent*> stitchedLandscape(const Scene& scene, TerrainComponent& selected) {
        auto remaining = landscapeTiles(scene);
        std::vector<TerrainComponent*> group{&selected};
        remaining.erase(std::remove(remaining.begin(), remaining.end(), &selected), remaining.end());
        for (size_t i = 0; i < group.size(); ++i) {
            const auto view = tileView(*group[i]);
            const auto end = std::remove_if(remaining.begin(), remaining.end(), [&](auto* tile) {
                if (!TerrainTilesStitch(view, tileView(*tile))) return false;
                group.push_back(tile);
                return true;
            });
            remaining.erase(end, remaining.end());
        }
        return group;
    }

    const char* checkExtension(TerrainTileView tile, glm::dvec2 anchor, const std::vector<TerrainTileView>& views) {
        if (const auto* error = CheckTerrainTilePlacement(tile, views)) return error;
        const auto& field = *tile.field;
        for (const auto& neighbor : views) {
            if (!TerrainTilesStitch(tile, neighbor)) continue;
            const auto& other = *neighbor.field;
            if (field.grassTexture != other.grassTexture || field.dirtTexture != other.dirtTexture ||
                field.grassTileMeters != other.grassTileMeters || field.dirtTileMeters != other.dirtTileMeters)
                return "Touching landscapes must use the same paint layers and tile sizes.";
            const auto offset = anchor - other.surfaceAnchor.value_or(glm::dvec2(neighbor.origin));
            const auto aligned = [&](double period) {
                return std::abs(std::remainder(offset.x, period)) < 1e-5 && std::abs(std::remainder(offset.y, period)) < 1e-5;
            };
            if (!aligned(field.grassTileMeters) || !aligned(field.dirtTileMeters))
                return "Touching landscapes have different paint texture alignment.";
        }
        return nullptr;
    }

    TerrainComponent* createTerrainTile(Scene& scene, IRenderer& renderer, const std::string& name, glm::dvec3 origin,
        const Heightfield& field, const nlohmann::json& material, const char*& error) {
        const auto tiles = landscapeTiles(scene);
        const auto views = tileViews(tiles);
        if ((error = checkExtension({origin, &field}, field.surfaceAnchor.value_or(glm::dvec2(origin)), views))) return nullptr;
        auto* entity = scene.CreateEntity("landscape_terrain");
        entity->targetName = name;
        entity->origin = origin;
        auto* terrain = entity->AddComponent<TerrainComponent>(renderer, scene);
        error = RestoreMaterial(material, *entity, renderer) ? terrain->Commit(field, &views) : "Could not restore the tile material.";
        if (!error) {
            auto joined = views;
            joined.push_back(tileView(*terrain));
            for (auto* neighbor : tiles) {
                if (TerrainTilesStitch(tileView(*terrain), tileView(*neighbor)) &&
                    (error = neighbor->Preview(neighbor->Data(), joined))) break;
            }
        }
        if (error) {
            scene.DeleteEntity(entity->index);
            for (auto* neighbor : tiles) {
                if (TerrainTilesStitch({origin, &field}, tileView(*neighbor)))
                    if (const auto* restoreError = neighbor->Preview(neighbor->Data(), views)) AddLog(restoreError);
            }
            return nullptr;
        }
        scene.RefreshCaches();
        return terrain;
    }

    bool usesMaterialTextures(const CBaseEntity& entity) {
        return entity.textureID > 0 || entity.normalTextureID > 0 || entity.ormTextureID > 0 ||
            entity.occlusionTextureID > 0 || entity.transmissionTextureID > 0 || entity.thicknessTextureID > 0 ||
            entity.emissiveTextureID > 0;
    }
}

EditorUI::ViewportProjection::ViewportProjection(const Camera& camera, ImVec2 pos, ImVec2 size)
    : camera(camera), pos(pos), size(size), viewProj(camera.GetProjectionMatrix(size.x / size.y) * camera.GetViewMatrix()) {}

glm::dvec3 EditorUI::ViewportProjection::ray(ImVec2 mouse) const {
    const double h = std::tan(glm::radians(camera.fov) * 0.5f);
    const double x = (2.0 * (mouse.x - pos.x) / size.x - 1.0) * h * size.x / size.y;
    const double y = (1.0 - 2.0 * (mouse.y - pos.y) / size.y) * h;
    return glm::normalize(glm::dvec3(camera.Front) + x * glm::dvec3(camera.Right) + y * glm::dvec3(camera.Up));
}

std::optional<glm::dvec3> EditorUI::ViewportProjection::onPlane(const glm::dvec3& dir, double z) const {
    if (std::abs(dir.z) < 1e-6) return std::nullopt;
    const double t = (z - camera.Position.z) / dir.z;
    if (t < camera.nearClip || t > brushRayLength) return std::nullopt;
    return camera.Position + dir * t;
}

std::optional<EditorUI::ViewportProjection::Projected> EditorUI::ViewportProjection::project(const glm::dvec3& world) const {
    const auto clip = viewProj * glm::vec4(glm::vec3(world - camera.Position), 1.0f);
    if (clip.w < camera.nearClip) return std::nullopt;
    return Projected{{pos.x + (0.5f + 0.5f * clip.x / clip.w) * size.x,
                      pos.y + (0.5f - 0.5f * clip.y / clip.w) * size.y}, clip.w};
}

void EditorUI::SelectTerrain(TerrainComponent* terrain) {
    if (terrain == selectedTerrain) return;
    CancelTerrainStroke();
    selectedTerrain = terrain;
    terrainFlattenHeight.reset();
    terrainSampling = false;
    terrainError = nullptr;
}

void EditorUI::CancelTerrainStroke() {
    if (!terrainStroke) return;
    const auto stroke = std::exchange(terrainStroke, std::nullopt);
    if (std::none_of(stroke->tiles.begin(), stroke->tiles.end(), [](const auto& tile) { return tile.previewed; })) return;
    std::vector<TerrainTileView> committed;
    committed.reserve(stroke->tiles.size());
    for (const auto& tile : stroke->tiles) committed.push_back(tileView(*tile.terrain));
    for (const auto& tile : stroke->tiles) {
        if (tile.previewed)
            if (const auto* error = tile.terrain->Preview(tile.terrain->Data(), committed)) AddLog(error);
    }
}

EditorUI::TerrainTarget EditorUI::TerrainHistoryTarget(TerrainComponent& terrain) {
    auto [entry, inserted] = terrainHistoryTargets.try_emplace(terrain.owner);
    if (inserted) entry->second = std::make_shared<TerrainComponent*>(&terrain);
    return entry->second;
}

const char* EditorUI::ApplyTerrainChanges(const std::vector<TerrainChange>& changes, EditorCommandHistory::Direction direction) {
    using Direction = EditorCommandHistory::Direction;
    const auto tiles = landscapeTiles(*historyScene);
    std::vector<TerrainComponent*> geometry;
    for (const auto& change : changes) {
        if (!*change.target) return "An edited terrain tile no longer exists.";
        if (change.before.heights != change.after.heights) geometry.push_back(*change.target);
    }
    const auto apply = [&](Direction dir) -> const char* {
        const auto data = [dir](const TerrainChange& change) -> const Heightfield& {
            return dir == Direction::Undo ? change.before : change.after;
        };
        auto views = tileViews(tiles);
        std::vector<bool> changed(tiles.size());
        for (size_t i = 0; i < changes.size(); ++i) {
            const auto& change = changes[i];
            const auto found = std::find(tiles.begin(), tiles.end(), *change.target);
            if (found == tiles.end()) return "An edited terrain tile no longer exists.";
            const auto index = static_cast<size_t>(found - tiles.begin());
            views[index].field = &data(change);
            changed[index] = true;
        }
        for (const auto& change : changes) {
            if (const auto* error = (*change.target)->Commit(data(change), &views)) return error;
        }
        for (size_t i = 0; i < tiles.size(); ++i) {
            if (changed[i]) continue;
            if (std::any_of(geometry.begin(), geometry.end(), [&](const auto* changedTile) {
                    return TerrainTilesStitch(views[i], tileView(*changedTile));
                })) {
                if (const auto* error = tiles[i]->Preview(tiles[i]->Data(), views)) return error;
            }
        }
        return nullptr;
    };
    if (const auto* error = apply(direction)) {
        const auto reverse = direction == Direction::Undo ? Direction::Redo : Direction::Undo;
        if (const auto* rollback = apply(reverse)) AddLog(rollback);
        return error;
    }
    if (historyScene && !historyScene->vegetation.ScatterRecipes().empty()) {
        std::string scatterError;
        Grove::ScatterStats stats;
        if (!historyScene->vegetation.RebuildScatter(*historyScene, false, &stats, &scatterError)) {
            if (!scatterError.empty()) AddLog(scatterError);
        } else {
            historyScene->SyncGroveCollision();
        }
    }
    return nullptr;
}

void EditorUI::RecordTerrainChanges(std::vector<TerrainChange> changes) {
    std::vector<const void*> targets;
    targets.reserve(changes.size());
    for (const auto& change : changes) targets.push_back(change.target.get());
    editHistory.RecordApplied(nullptr, [this, changes = std::move(changes)](EditorCommandHistory::Direction direction) {
        terrainError = ApplyTerrainChanges(changes, direction);
        return terrainError == nullptr;
    }, std::move(targets));
}

void EditorUI::RecordTerrainChange(TerrainComponent& terrain, Heightfield before) {
    // Road grading, shoulder paint, and layer settings already committed the selected tile.
    // Carry that edit through existing joins before recording the single resulting action.
    auto current = terrain.Data();
    const bool materialChanged = before.grassTexture != current.grassTexture || before.dirtTexture != current.dirtTexture ||
        before.grassTileMeters != current.grassTileMeters || before.dirtTileMeters != current.dirtTileMeters;
    auto group = stitchedLandscape(*historyScene, terrain);
    std::vector<TerrainChange> changes;
    changes.push_back({TerrainHistoryTarget(terrain), std::move(before), std::move(current)});
    for (auto* tile : group) {
        if (tile == &terrain || (!materialChanged && !TerrainTilesStitch(tileView(terrain), tileView(*tile)))) continue;
        auto next = tile->Data();
        TerrainTileEdit edit{tile->owner->origin, &next};
        CopySharedTerrainSamples(tileView(terrain), edit);
        if (materialChanged) {
            const auto& src = terrain.Data();
            next.grassTexture = src.grassTexture;
            next.dirtTexture = src.dirtTexture;
            next.grassTileMeters = src.grassTileMeters;
            next.dirtTileMeters = src.dirtTileMeters;
        }
        if (edit.changed || materialChanged) changes.push_back({TerrainHistoryTarget(*tile), tile->Data(), std::move(next)});
    }
    terrainError = ApplyTerrainChanges(changes, EditorCommandHistory::Direction::Redo);
    if (!terrainError) RecordTerrainChanges(std::move(changes));
    else AddLog(terrainError);
}

void EditorUI::FinishTerrainStroke() {
    if (!terrainStroke || ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::GetIO().AppFocusLost) {
        CancelTerrainStroke();
        return;
    }
    std::vector<TerrainChange> changes;
    for (auto& tile : terrainStroke->tiles) {
        if (!tile.draft) continue;
        const auto& before = tile.terrain->Data();
        const bool changed = terrainTool == TerrainTool::Paint
            ? tile.draft->surfaceWeights != before.surfaceWeights : tile.draft->heights != before.heights;
        if (changed) changes.push_back({TerrainHistoryTarget(*tile.terrain), before, std::move(*tile.draft)});
    }
    if (changes.empty()) {
        CancelTerrainStroke();
        return;
    }
    terrainError = ApplyTerrainChanges(changes, EditorCommandHistory::Direction::Redo);
    if (!terrainError) {
        terrainStroke.reset();
        if (terrainTool == TerrainTool::Paint) {
            for (auto& change : changes) change.after.surfaceWeights = (*change.target)->Data().surfaceWeights;
        }
        RecordTerrainChanges(std::move(changes));
    } else {
        CancelTerrainStroke();
    }
}

void EditorUI::DeleteTerrainTile(Scene& scene, TerrainComponent& terrain, bool forgetHistory) {
    if (selectedTerrain == &terrain) SelectTerrain(nullptr);
    const auto removed = tileView(terrain);
    auto tiles = landscapeTiles(scene);
    std::vector<TerrainComponent*> neighbors;
    for (auto* tile : tiles)
        if (tile != &terrain && TerrainTilesStitch(removed, tileView(*tile))) neighbors.push_back(tile);
    tiles.erase(std::remove(tiles.begin(), tiles.end(), &terrain), tiles.end());
    auto* entity = terrain.owner;
    if (const auto entry = terrainHistoryTargets.find(entity); entry != terrainHistoryTargets.end()) {
        if (forgetHistory) editHistory.ForgetTarget(entry->second.get());
        *entry->second = nullptr;
        terrainHistoryTargets.erase(entry);
    }
    if (gradeTarget == entity) gradeTarget = nullptr;
    if (selectedObjectIndex == entity->index) selectedObjectIndex = -1;
    else if (selectedObjectIndex > entity->index) --selectedObjectIndex;
    scene.DeleteEntity(entity->index);
    const auto views = tileViews(tiles);
    for (auto* neighbor : neighbors)
        if (const auto* error = neighbor->Preview(neighbor->Data(), views)) AddLog(error);
}

void EditorUI::ExtendTerrainTile(Scene& scene, TerrainComponent& source, glm::ivec2 direction) {
    const auto& original = source.Data();
    const auto origin = source.owner->origin + glm::dvec3(glm::dvec2(direction) * original.size, 0.0);
    Heightfield field;
    field.size = original.size;
    field.cells = original.cells;
    field.heights.resize(original.heights.size());
    field.grassTexture = original.grassTexture;
    field.dirtTexture = original.dirtTexture;
    field.grassTileMeters = original.grassTileMeters;
    field.dirtTileMeters = original.dirtTileMeters;
    field.surfaceAnchor = original.surfaceAnchor.value_or(glm::dvec2(source.owner->origin));
    const auto views = tileViews(landscapeTiles(scene));
    if ((terrainError = checkExtension({origin, &field}, *field.surfaceAnchor, views)) ||
        (terrainError = StitchNewTerrainTile({origin, &field}, views))) return;

    const char* side = direction.x > 0 ? "East" : direction.x < 0 ? "West" : direction.y > 0 ? "North" : "South";
    const auto name = source.owner->targetName + " - " + side;
    nlohmann::json material;
    WriteMaterial(material, *source.owner);
    auto* placed = createTerrainTile(scene, *rendererRef, name, origin, field, material, terrainError);
    if (!placed) return;
    auto target = TerrainHistoryTarget(*placed);
    editHistory.RecordApplied(target.get(),
        [this, target, name, origin, field = std::move(field), material = std::move(material)](EditorCommandHistory::Direction direction) {
            if (direction == EditorCommandHistory::Direction::Undo) {
                if (!*target) return false;
                DeleteTerrainTile(*historyScene, **target, false);
                return true;
            }
            auto* tile = createTerrainTile(*historyScene, *rendererRef, name, origin, field, material, terrainError);
            if (!tile) return false;
            *target = tile;
            terrainHistoryTargets.emplace(tile->owner, target);
            return true;
        }, {TerrainHistoryTarget(source).get()});
}

void EditorUI::DrawTerrainExtension(Scene& scene, TerrainComponent& terrain, const ViewportProjection& view) {
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(view.pos.x + view.size.x, view.pos.y + view.size.y);
    const bool hoveredViewport = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(view.pos, end);
    const auto views = tileViews(landscapeTiles(scene));
    const auto& mouse = ImGui::GetIO().MousePos;
    constexpr glm::ivec2 directions[]{{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    struct Candidate {
        TerrainComponent* source;
        glm::ivec2 direction;
        glm::dvec3 origin;
    };
    std::optional<Candidate> hovered;
    std::vector<TerrainTileView> offered;
    constexpr float handleRadius = 18.0f;
    constexpr float plusHalfSize = 8.0f;
    constexpr float hitRadius = handleRadius + 3.0f;
    float nearest = hitRadius * hitRadius;
    draw->PushClipRect(view.pos, end, true);
    for (auto* source : stitchedLandscape(scene, terrain)) {
        const auto& field = source->Data();
        const auto origin = source->owner->origin;
        const auto anchor = field.surfaceAnchor.value_or(glm::dvec2(origin));
        for (const auto direction : directions) {
            const auto placement = origin + glm::dvec3(glm::dvec2(direction) * field.size, 0.0);
            const auto handle = view.project(placement + glm::dvec3(field.size * 0.5, 0.15));
            if (!handle) continue;
            const auto p = handle->pixel;
            if (p.x + handleRadius < view.pos.x || p.x - handleRadius > end.x ||
                p.y + handleRadius < view.pos.y || p.y - handleRadius > end.y) continue;
            if (std::any_of(offered.begin(), offered.end(), [&](const auto& tile) {
                    return tile.origin == placement && tile.field->size == field.size;
                }) || checkExtension({placement, &field}, anchor, views)) continue;
            offered.push_back({placement, &field});
            const float d = (mouse.x - p.x) * (mouse.x - p.x) + (mouse.y - p.y) * (mouse.y - p.y);
            if (hoveredViewport && d <= nearest) {
                hovered = Candidate{source, direction, placement};
                nearest = d;
            }
            draw->AddCircleFilled(p, handleRadius, IM_COL32(12, 24, 28, 245));
            draw->AddCircle(p, handleRadius, IM_COL32(101, 243, 224, 255), 0, 2.0f);
            draw->AddLine({p.x - plusHalfSize, p.y}, {p.x + plusHalfSize, p.y}, IM_COL32(101, 243, 224, 255), 3.0f);
            draw->AddLine({p.x, p.y - plusHalfSize}, {p.x, p.y + plusHalfSize}, IM_COL32(101, 243, 224, 255), 3.0f);
        }
    }
    if (hovered) {
        const auto& field = hovered->source->Data();
        const auto tileOrigin = glm::dvec2(hovered->origin);
        constexpr glm::dvec2 corners[]{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        std::array<std::optional<ViewportProjection::Projected>, 4> projected;
        for (size_t i = 0; i < projected.size(); ++i) {
            const auto xy = tileOrigin + corners[i] * field.size;
            double height = hovered->origin.z;
            for (auto* entity : scene.entities) {
                const auto* tile = entity ? entity->GetComponent<TerrainComponent>() : nullptr;
                if (tile) if (const auto z = tile->HeightAt(xy)) { height = *z; break; }
            }
            projected[i] = view.project({xy, height + 0.15});
        }
        for (size_t i = 0; i < projected.size(); ++i) {
            const auto& a = projected[i];
            const auto& b = projected[(i + 1) % projected.size()];
            if (a && b) draw->AddLine(a->pixel, b->pixel, IM_COL32(101, 243, 224, 255), 2.5f);
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("Extend terrain  %.1f x %.1f m", field.size.x, field.size.y);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            ExtendTerrainTile(scene, *hovered->source, hovered->direction);
    }
    draw->PopClipRect();
}

void EditorUI::DrawTerrainViewport(Scene& scene, TerrainComponent& terrain, const Camera& camera, ImVec2 pos, ImVec2 size) {
    const auto& io = ImGui::GetIO();
    if (io.AppFocusLost || ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        CancelTerrainStroke();
        return;
    }
    const ViewportProjection view(camera, pos, size);
    if (terrainTool == TerrainTool::Extend) {
        DrawTerrainExtension(scene, terrain, view);
        return;
    }
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    if (!ImGui::IsWindowHovered() || !ImGui::IsMouseHoveringRect(pos, end)) {
        if (terrainStroke) terrainStroke->lastDab.reset();
        return;
    }
    const auto group = stitchedLandscape(scene, terrain);
    const auto ray = view.ray(io.MousePos) * brushRayLength;
    std::optional<glm::dvec3> hit;
    double nearest = std::numeric_limits<double>::max();
    for (const auto* tile : group) {
        if (const auto sample = tile->RayHit(camera.Position, ray)) {
            const double distance = glm::distance(camera.Position, *sample);
            if (distance < nearest) {
                nearest = distance;
                hit = sample;
            }
        }
    }
    if (!hit) {
        if (terrainStroke) terrainStroke->lastDab.reset();
        return;
    }

    if (terrainTool == TerrainTool::TreePaint) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && treeAssetPath[0]) {
            const size_t first = scene.entities.size();
            AssetLoader::loadModel(rendererRef, treeAssetPath, &scene);
            terrainError = scene.entities.size() == first ? "Could not load the tree model." : nullptr;
            if (!terrainError) {
                // Imported nodes and submeshes store absolute world transforms.
                const glm::dvec3 offset = *hit - scene.entities[first]->origin;
                for (size_t i = first; i < scene.entities.size(); ++i) {
                    auto* entity = scene.entities[i];
                    entity->origin += offset;
                    if (scene.physics) scene.physics->ResetBody(entity->index, entity->origin, entity->angles);
                }
            }
        }
        return;
    }

    const glm::dvec2 center(*hit);
    const auto& origin = terrain.owner->origin;
    auto* draw = ImGui::GetWindowDrawList();
    const bool painting = terrainTool == TerrainTool::Paint;
    const bool sampling = !painting && !terrainStroke && (terrainSampling || io.KeyAlt);
    const ImU32 color = sampling ? IM_COL32(255, 197, 92, 255) : IM_COL32(101, 243, 224, 255);
    draw->PushClipRect(pos, end, true);
    constexpr int segments = 96;
    std::optional<ViewportProjection::Projected> previous;
    for (int i = 0; i <= segments; ++i) {
        const double angle = glm::two_pi<double>() * (i % segments) / segments;
        const auto xy = center + double(terrainRadius) * glm::dvec2(std::cos(angle), std::sin(angle));
        std::optional<double> z;
        for (const auto* tile : group) if ((z = tile->HeightAt(xy))) break;
        const auto current = z ? view.project(glm::dvec3(xy, *z)) : std::nullopt;
        if (previous && current) {
            draw->AddLine(previous->pixel, current->pixel, IM_COL32(10, 20, 23, 230), 4.0f);
            draw->AddLine(previous->pixel, current->pixel, color, 2.0f);
        }
        previous = current;
    }
    if (const auto marker = view.project(*hit)) {
        draw->AddCircleFilled(marker->pixel, 3.5f, IM_COL32(10, 20, 23, 230));
        draw->AddCircleFilled(marker->pixel, 2.0f, color);
    }
    draw->PopClipRect();

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !terrainStroke) {
        terrainError = nullptr;
        if (sampling) {
            terrainFlattenHeight = hit->z;
            terrainBrush = TerrainBrush::Flatten;
            terrainSampling = false;
            return;
        }
        if (terrainStrength > 0.0f) {
            auto& stroke = terrainStroke.emplace();
            stroke.tiles.reserve(group.size());
            for (auto* tile : group) stroke.tiles.push_back({tile, std::nullopt, false});
        }
    }
    if (!terrainStroke) return;
    const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (!held && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) return;

    auto& stroke = *terrainStroke;
    const double now = ImGui::GetTime();
    const auto start = stroke.lastDab.value_or(center);
    const double distance = glm::distance(start, center);
    const double spacing = terrainRadius * 0.33;
    if (distance < spacing && (!held || (stroke.lastDab && now < stroke.nextDabAt))) return;

    std::vector<bool> dirty(stroke.tiles.size());
    std::vector<size_t> active;
    std::vector<TerrainTileEdit> edits;
    const auto dab = [&](glm::dvec2 point) {
        active.clear();
        edits.clear();
        for (size_t i = 0; i < stroke.tiles.size(); ++i) {
            auto& tile = stroke.tiles[i];
            const auto tileOrigin = tile.terrain->owner->origin;
            const auto delta = point - glm::dvec2(tileOrigin);
            const auto closest = glm::clamp(delta, glm::dvec2(0), tile.terrain->Data().size);
            if (glm::distance(delta, closest) > terrainRadius) continue;
            if (!tile.draft) tile.draft = tile.terrain->Data();
            active.push_back(i);
            edits.push_back({tileOrigin, &*tile.draft});
        }
        if (painting) ApplyTerrainTilePaint(edits, point, terrainRadius, terrainStrength, terrainPaint);
        else ApplyTerrainTileBrush(edits, point, terrainRadius, terrainStrength, terrainBrush,
            terrainFlattenHeight.value_or(origin.z));
        for (size_t i = 0; i < edits.size(); ++i) if (edits[i].changed) dirty[active[i]] = true;
        stroke.lastDab = point;
        stroke.nextDabAt = now + 0.09;
    };
    if (distance >= spacing) {
        const auto direction = (center - start) / distance;
        for (double offset = spacing; offset <= distance; offset += spacing) dab(start + direction * offset);
    } else {
        dab(center);
    }

    if (!held || std::none_of(dirty.begin(), dirty.end(), [](bool changed) { return changed; })) return;
    std::vector<TerrainTileView> views;
    views.reserve(stroke.tiles.size());
    for (const auto& tile : stroke.tiles)
        views.push_back({tile.terrain->owner->origin, tile.draft ? &*tile.draft : &tile.terrain->Data()});
    for (size_t i = 0; i < stroke.tiles.size(); ++i) {
        bool redraw = dirty[i];
        for (size_t j = 0; !redraw && !painting && j < views.size(); ++j)
            redraw = dirty[j] && TerrainTilesStitch(views[i], views[j]);
        if (!redraw) continue;
        auto& tile = stroke.tiles[i];
        if ((terrainError = tile.terrain->Preview(*views[i].field, views))) {
            CancelTerrainStroke();
            return;
        }
        tile.previewed = true;
    }
}

void EditorUI::DrawGroveSurfaceEligibilityOverlay(Scene& scene, const Camera& camera, ImVec2 pos, ImVec2 size) {
    const auto& recipes = scene.vegetation.ScatterRecipes();
    const Grove::ScatterRecipe* recipe = nullptr;
    if (groveSelectedRecipe >= 0 && groveSelectedRecipe < static_cast<int>(recipes.size()))
        recipe = &recipes[static_cast<std::size_t>(groveSelectedRecipe)];
    if (!recipe) {
        for (const auto& candidate : recipes) {
            if (candidate.enabled) {
                recipe = &candidate;
                break;
            }
        }
    }
    if (!recipe) return;
    const ViewportProjection view(camera, pos, size);
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    draw->PushClipRect(pos, end, true);
    for (auto* entity : scene.entities) {
        if (!entity) continue;
        const auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!terrain || !HeightfieldGrid::ValidLayout(terrain->Data())) continue;
        const auto& field = terrain->Data();
        const auto transform = SurfaceTransform::FromEntity(entity->origin, entity->angles, entity->scale);
        const int nx = std::clamp(field.cells.x, 1, 40);
        const int ny = std::clamp(field.cells.y, 1, 40);
        const auto sampleAt = [&](glm::dvec2 localXY, SurfaceSample& sample) {
            const glm::dvec3 world = transform.ToWorld(glm::dvec3(localXY, 0.0));
            SurfaceQuery query;
            query.position = {world.x, world.y, transform.origin.z};
            return scene.SampleSurface(query, sample);
        };
        for (int iy = 0; iy <= ny; ++iy) {
            for (int ix = 0; ix <= nx; ++ix) {
                const glm::dvec2 local(
                    field.size.x * static_cast<double>(ix) / nx,
                    field.size.y * static_cast<double>(iy) / ny);
                SurfaceSample sample;
                if (!sampleAt(local, sample)) continue;
                const auto result = Grove::EvaluateScatterSurfaceFilter(recipe->surface, sample);
                ImU32 color = IM_COL32(78, 214, 108, 190);
                if (result.state == Grove::SurfaceEligibility::MissingData) {
                    color = IM_COL32(235, 184, 64, 210);
                } else if (result.state == Grove::SurfaceEligibility::Disallowed) {
                    color = IM_COL32(220, 74, 74, 170);
                } else if (recipe->surface.enabled && recipe->surface.edgeClearance > 0.0) {
                    bool clear = true;
                    for (int direction = 0; direction < 8 && clear; ++direction) {
                        const double angle = glm::two_pi<double>() * direction / 8.0;
                        const glm::dvec2 offset = local + recipe->surface.edgeClearance *
                            glm::dvec2(std::cos(angle), std::sin(angle));
                        SurfaceSample ringSample;
                        if (!sampleAt(offset, ringSample) ||
                            Grove::EvaluateScatterSurfaceFilter(recipe->surface, ringSample).state !=
                                Grove::SurfaceEligibility::Allowed) {
                            clear = false;
                        }
                    }
                    if (!clear) color = IM_COL32(235, 184, 64, 190);
                }
                if (const auto projected = view.project(sample.position + glm::dvec3(sample.up) * 0.06)) {
                    const ImVec2 pixel(projected->pixel.x, projected->pixel.y);
                    if (pixel.x < pos.x || pixel.x > end.x || pixel.y < pos.y || pixel.y > end.y) continue;
                    draw->AddRectFilled({pixel.x - 1.6f, pixel.y - 1.6f},
                                        {pixel.x + 1.6f, pixel.y + 1.6f}, color);
                }
            }
        }
    }
    draw->PopClipRect();
}

void EditorUI::DrawTerrainInspector(TerrainComponent& terrain, Camera& camera) {
    ImGui::PushID(&terrain);
    auto& entity = *terrain.owner;
    const auto& field = terrain.Data();
    char name[256];
    std::snprintf(name, sizeof(name), "%s", entity.targetName.c_str());
    if (ImGui::InputText("Name", name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue)) entity.targetName = name;
    ImGui::SeparatorText("Landscape Terrain");
    ImGui::Text("%.1f x %.1f m | %d x %d cells", field.size.x, field.size.y, field.cells.x, field.cells.y);
    if (field.heights.empty()) {
        ImGui::PopID();
        return;
    }
    ImGui::BeginDisabled(terrainStroke.has_value());
    if (ImGui::Button("Top View")) {
        const auto heights = std::minmax_element(field.heights.begin(), field.heights.end());
        const double aspect = std::max(0.1, lastViewportSize.x / std::max(1.0, double(lastViewportSize.y)));
        const double span = std::max(field.size.x / aspect, field.size.y);
        const double framing = terrainTool == TerrainTool::Extend ? 1.58 : 0.62;
        const double height = std::max(12.0, span * framing / std::tan(glm::radians(camera.fov) * 0.5));
        camera.Position = entity.origin + glm::dvec3(field.size * 0.5, double(*heights.second) + height);
        camera.SetRotation({-89.99f, 90.0f, 0.0f});
    }
    if (ImGui::Button(terrainTool == TerrainTool::Extend ? "Finish Extending" : "Extend Terrain")) {
        terrainTool = terrainTool == TerrainTool::Extend ? TerrainTool::Sculpt : TerrainTool::Extend;
        terrainSampling = false;
        terrainError = nullptr;
    }
    if (terrainTool == TerrainTool::Extend) {
        ImGui::TextWrapped("Hover a + handle to preview a tile. Click to extend a free edge.");
        ImGui::EndDisabled();
        if (terrainError) ImGui::TextWrapped("%s", terrainError);
        ImGui::PopID();
        return;
    }
    ImGui::SeparatorText("Brush Mode");
    if (ImGui::RadioButton("Sculpt", terrainTool == TerrainTool::Sculpt)) terrainTool = TerrainTool::Sculpt;
    ImGui::SameLine();
    if (ImGui::RadioButton("Paint", terrainTool == TerrainTool::Paint)) {
        terrainTool = TerrainTool::Paint;
        terrainSampling = false;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Tree Paint", terrainTool == TerrainTool::TreePaint)) {
        terrainTool = TerrainTool::TreePaint;
        terrainSampling = false;
        terrainError = nullptr;
    }
    if (terrainTool == TerrainTool::TreePaint) {
        if (ImGui::InputTextWithHint("Tree Model", "Asset path (.glb or .gltf)",
                                    treeAssetPath, sizeof(treeAssetPath))) terrainError = nullptr;
        ImGui::TextWrapped("Click the landscape to place the selected model upright.");
        ImGui::EndDisabled();
        if (terrainError) ImGui::TextWrapped("%s", terrainError);
        ImGui::PopID();
        return;
    }
    const bool painting = terrainTool == TerrainTool::Paint;
    if (painting) {
        const auto layer = [&](const char* label, TerrainPaint target) {
            if (ImGui::RadioButton(label, terrainPaint == target)) terrainPaint = target;
        };
        layer("Base", TerrainPaint::Base);
        ImGui::SameLine();
        layer("Grass", TerrainPaint::Grass);
        ImGui::SameLine();
        layer("Dirt", TerrainPaint::Dirt);
    } else {
        const auto brush = [&](const char* label, TerrainBrush mode) {
            if (ImGui::RadioButton(label, terrainBrush == mode)) {
                terrainBrush = mode;
                terrainSampling = false;
            }
        };
        brush("Raise", TerrainBrush::Raise);
        ImGui::SameLine();
        brush("Lower", TerrainBrush::Lower);
        brush("Smooth", TerrainBrush::Smooth);
        ImGui::SameLine();
        brush("Flatten", TerrainBrush::Flatten);
    }
    ImGui::DragFloat("Radius (m)", &terrainRadius, 0.1f, 0.25f, 512.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::DragFloat("Strength", &terrainStrength, 0.01f, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (!painting) {
        if (ImGui::Button(terrainSampling ? "Cancel Sampling" : "Sample Height")) terrainSampling = !terrainSampling;
        if (terrainSampling) ImGui::TextWrapped("Click the landscape to sample a height for Flatten.");
        if (terrainBrush == TerrainBrush::Flatten) {
            ImGui::Text("Flatten target: %.3f m (world Z)", terrainFlattenHeight.value_or(entity.origin.z));
        }
    }
    ImGui::TextWrapped("Drag across joined tiles to %s. The surface previews live; collision updates on release. "
                       "Esc cancels the stroke.%s", painting ? "paint" : "sculpt",
                       painting ? " Paint Base to remove Grass and Dirt." : " Alt-click samples the Flatten height.");
    if (ImGui::CollapsingHeader("Paint Layer Materials", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextWrapped("Press Enter to apply each value. Use project-relative texture paths. "
                           "Empty or unavailable textures use the layer tint.");
        const auto commit = [&](auto member, auto value) {
            terrainError = nullptr;
            if (field.*member == value) return;
            auto before = field;
            auto next = before;
            next.*member = value;
            terrainError = terrain.Commit(std::move(next));
            if (!terrainError) RecordTerrainChange(terrain, std::move(before));
        };
        const auto texture = [&](const char* label, std::string Heightfield::*member) {
            char path[512];
            std::snprintf(path, sizeof(path), "%s", (field.*member).c_str());
            if (ImGui::InputText(label, path, sizeof(path), ImGuiInputTextFlags_EnterReturnsTrue)) commit(member, path);
        };
        const auto tile = [&](const char* label, float Heightfield::*member) {
            char text[48];
            std::snprintf(text, sizeof(text), "%.9g", field.*member);
            if (!ImGui::InputText(label, text, sizeof(text), ImGuiInputTextFlags_EnterReturnsTrue)) return;
            char* end = nullptr;
            const float value = std::strtof(text, &end);
            if (end == text || *end || !std::isfinite(value)) {
                terrainError = "Enter a valid tile size in meters.";
                return;
            }
            commit(member, value);
        };
        texture("Grass Texture", &Heightfield::grassTexture);
        tile("Grass Tile (m)", &Heightfield::grassTileMeters);
        texture("Dirt Texture", &Heightfield::dirtTexture);
        tile("Dirt Tile (m)", &Heightfield::dirtTileMeters);
    }
    ImGui::EndDisabled();
    if (terrainError) ImGui::TextWrapped("%s", terrainError);
    if (ImGui::CollapsingHeader("Material (BSDF & PBR)")) DrawMaterialInspector(entity);
    ImGui::PopID();
}

void EditorUI::DrawFlatGroundConversion(CBaseEntity& entity, Scene& scene) {
    auto* mesh = entity.GetComponent<MeshRendererComponent>();
    if (!mesh || entity.modelPath.empty() || entity.modelMesh < 0 || entity.modelPrimitive < 0) return;

    const auto rotation = glm::normalize(glm::dquat(entity.Rotation()));
    const auto corner = [&](int i) {
        const glm::dvec3 native(i & 1 ? mesh->meshMax.x : mesh->meshMin.x,
                                i & 2 ? mesh->meshMax.y : mesh->meshMin.y,
                                i & 4 ? mesh->meshMax.z : mesh->meshMin.z);
        return rotation * (native * glm::dvec3(entity.scale));
    };
    auto lower = corner(0), upper = lower;
    for (int i = 1; i < 8; ++i) {
        const auto p = corner(i);
        lower = glm::min(lower, p);
        upper = glm::max(upper, p);
    }
    const auto extent = upper - lower;
    const char* unavailable = nullptr;
    // A float transform introduces a tiny vertical span even for a true 90-degree axis correction.
    if (!std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z) ||
        extent.x <= 0.0 || extent.y <= 0.0 || extent.z > 0.0001 + std::max(extent.x, extent.y) * 2e-7) {
        unavailable = "Only horizontal, flat glTF ground can be converted.";
    } else if (usesMaterialTextures(entity)) {
        unavailable = "Textured ground cannot be converted: landscape saves cannot restore its texture bindings.";
    }
    ImGui::BeginDisabled(unavailable != nullptr);
    const bool convert = ImGui::Button("Convert Flat Ground to Landscape");
    ImGui::EndDisabled();
    if (unavailable) ImGui::TextWrapped("%s", unavailable);
    else ImGui::SetItemTooltip("Replace this static mesh and collider with a sculptable landscape covering its world XY bounds.");
    if (!convert) return;

    auto field = flatHeightfield(glm::dvec2(extent));
    auto* terrain = entity.AddComponent<TerrainComponent>(*rendererRef, scene);
    const auto oldOrigin = entity.origin;
    entity.origin += glm::dvec3(lower.x, lower.y, lower.z + extent.z * 0.5);
    if (const auto* error = terrain->Commit(std::move(field))) {
        entity.origin = oldOrigin;
        entity.components.pop_back();
        AddLog(error);
        return;
    }
    // Commit replaced the tracked static body and render slot; the original glTF slot can still be shared by other draws.
    entity.modelPath.clear();
    entity.modelMesh = entity.modelPrimitive = -1;
    entity.assetPath.clear();
    entity.syncTransform = false;
    auto& components = entity.components;
    components.erase(std::remove_if(components.begin(), components.end(), [mesh](const auto& component) {
        return component.get() == mesh || dynamic_cast<TransformComponent*>(component.get());
    }), components.end());
    SelectTerrain(terrain);
}

void EditorUI::AddLandscapeTerrain(Scene& scene, const Camera& camera) {
    auto field = flatHeightfield(glm::dvec2(64.0));
    auto* entity = scene.CreateEntity("landscape_terrain");
    entity->targetName = "Landscape Terrain";
    entity->albedoColor = glm::vec3(0.36f, 0.42f, 0.32f);
    entity->roughness = 0.95f;
    entity->alphaMode = CBaseEntity::AlphaMode::Opaque;
    auto center = glm::dvec2(camera.Position) + glm::dvec2(camera.Front) * 32.0;
    if (camera.Front.z < -1e-6f) {
        const double distance = -camera.Position.z / camera.Front.z;
        if (distance > 0.0 && distance < 512.0) center = glm::dvec2(camera.Position + glm::dvec3(camera.Front) * distance);
    }
    entity->origin = glm::dvec3(center - field.size * 0.5, 0.0);
    auto* terrain = entity->AddComponent<TerrainComponent>(*rendererRef, scene);
    if (const auto* error = terrain->Commit(std::move(field))) {
        scene.DeleteEntity(entity->index);
        AddLog(error);
        return;
    }
    selectedObjectIndex = entity->index;
    SelectTerrain(terrain);
}
}
