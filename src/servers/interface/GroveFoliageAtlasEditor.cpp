#include "servers/interface/GroveFoliageAtlasEditor.hpp"

#include "servers/rendering/RenderingServer.hpp"
#include <crescendo/VirtualFileSystem.hpp>

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <set>
#include <string>
#include <utility>

namespace Crescendo {
namespace {

constexpr std::size_t MaxAtlasUndo = 64;

bool Finite(double value) { return std::isfinite(value); }

bool Fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

bool EndsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

bool LooksLikeId(std::string_view value) {
    if (value.empty() || value.size() > 64) return false;
    for (const char c : value) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

std::string StripProjectPrefix(std::string_view path) {
    constexpr std::string_view prefix = "project://";
    if (path.rfind(prefix, 0) == 0) path.remove_prefix(prefix.size());
    return std::string(path);
}

bool IsImagePath(std::string_view path) {
    const std::string lower = [&]() {
        std::string text(path);
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }();
    return EndsWith(lower, ".png") || EndsWith(lower, ".jpg") || EndsWith(lower, ".jpeg");
}

std::string SanitizeId(std::string_view input, const char* fallback) {
    std::string result;
    result.reserve(std::min<std::size_t>(input.size(), 48));
    for (const char c : input) {
        if (result.size() >= 48) break;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            result.push_back(c);
        } else if (c == ' ' || c == '.' || c == '/') {
            if (!result.empty() && result.back() != '_') result.push_back('_');
        }
    }
    while (!result.empty() && result.back() == '_') result.pop_back();
    if (result.empty()) result = fallback;
    return result;
}

std::string UniqueId(const Grove::FoliageAtlas& atlas, std::string base) {
    if (base.size() > 48) base.resize(48);
    if (base.empty()) base = "region";
    const auto used = [&](const std::string& candidate) {
        for (const auto& region : atlas.regions) if (region.id == candidate) return true;
        return false;
    };
    if (!used(base)) return base;
    for (int suffix = 2; suffix < 100000; ++suffix) {
        const std::string tail = "_" + std::to_string(suffix);
        std::string prefix = base;
        if (prefix.size() + tail.size() > 64) prefix.resize(64 - tail.size());
        const std::string candidate = prefix + tail;
        if (!used(candidate)) return candidate;
    }
    return base;
}

void Checkerboard(ImDrawList* draw, const ImVec2& min, const ImVec2& max) {
    constexpr int cells = 12;
    const float cw = (max.x - min.x) / static_cast<float>(cells);
    const float ch = (max.y - min.y) / static_cast<float>(cells);
    for (int y = 0; y < cells; ++y) {
        for (int x = 0; x < cells; ++x) {
            const ImU32 color = ((x + y) & 1) ? IM_COL32(48, 52, 60, 255) : IM_COL32(64, 69, 78, 255);
            draw->AddRectFilled(ImVec2(min.x + x * cw, min.y + y * ch),
                                ImVec2(min.x + (x + 1) * cw, min.y + (y + 1) * ch), color);
        }
    }
}

} // namespace

GroveFoliageAtlasEditor::GroveFoliageAtlasEditor() = default;
GroveFoliageAtlasEditor::~GroveFoliageAtlasEditor() = default;

void GroveFoliageAtlasEditor::Reset() {
    atlas_.reset();
    path_.clear();
    textureWidth_ = 0;
    textureHeight_ = 0;
    textureError_.clear();
    selected_ = -1;
    dirty_ = false;
    undo_.clear();
    redo_.clear();
    interactionBefore_.reset();
    interactionActive_ = false;
    message_.clear();
    atlasPathInput_.clear();
    atlasIdBuffer_.clear();
    atlasNameBuffer_.clear();
    texturePathInput_.clear();
    regionIdBuffer_.clear();
    regionIdBufferIndex_ = -1;
    textureChoices_.clear();
    zoom_ = 1.0f;
    pan_ = {0.0f, 0.0f};
    panning_ = false;
    dragMode_ = 0;
    dragRegion_ = -1;
    dragHandle_ = -1;
}

const Grove::FoliageAtlasRegion* GroveFoliageAtlasEditor::SelectedRegion() const {
    if (!atlas_ || selected_ < 0 || selected_ >= static_cast<int>(atlas_->regions.size())) return nullptr;
    return &atlas_->regions[static_cast<std::size_t>(selected_)];
}

bool GroveFoliageAtlasEditor::SelectRegion(int index) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size())) return false;
    selected_ = index;
    return true;
}

bool GroveFoliageAtlasEditor::SelectRegionById(std::string_view id) {
    if (!atlas_) return false;
    for (std::size_t i = 0; i < atlas_->regions.size(); ++i) {
        if (atlas_->regions[i].id == id) {
            selected_ = static_cast<int>(i);
            return true;
        }
    }
    return false;
}

GroveFoliageAtlasEditor::Snapshot GroveFoliageAtlasEditor::Capture() const {
    Snapshot snapshot;
    if (atlas_) snapshot.atlas = *atlas_;
    snapshot.selected = selected_;
    return snapshot;
}

void GroveFoliageAtlasEditor::TrimUndo() {
    if (undo_.size() > MaxAtlasUndo) undo_.erase(undo_.begin(), undo_.begin() + static_cast<std::ptrdiff_t>(undo_.size() - MaxAtlasUndo));
}

void GroveFoliageAtlasEditor::PushUndoSnapshot(const Snapshot& before) {
    undo_.push_back(before);
    TrimUndo();
    redo_.clear();
}

bool GroveFoliageAtlasEditor::FinishMutation(const Grove::FoliageAtlas& before, int beforeSelected) {
    if (!atlas_) return false;
    if (atlas_->ToJson() == before.ToJson()) return false;
    if (!interactionActive_) PushUndoSnapshot({before, beforeSelected});
    dirty_ = true;
    return true;
}

void GroveFoliageAtlasEditor::BeginInteraction() {
    if (!atlas_ || interactionActive_) return;
    interactionBefore_ = Capture();
    interactionActive_ = true;
}

void GroveFoliageAtlasEditor::EndInteraction() {
    if (!interactionActive_) return;
    interactionActive_ = false;
    if (interactionBefore_ && atlas_ && atlas_->ToJson() != interactionBefore_->atlas.ToJson()) {
        PushUndoSnapshot(*interactionBefore_);
        dirty_ = true;
    }
    interactionBefore_.reset();
}

void GroveFoliageAtlasEditor::RefreshTextureInfo() {
    textureError_.clear();
    if (!atlas_) {
        textureWidth_ = 0;
        textureHeight_ = 0;
        return;
    }
    textureWidth_ = atlas_->textureWidth;
    textureHeight_ = atlas_->textureHeight;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string error;
    if (Grove::ReadFoliageAtlasTextureInfo(atlas_->texture, width, height, &error)) {
        textureWidth_ = width;
        textureHeight_ = height;
        textureError_.clear();
    } else {
        textureError_ = error;
    }
}

std::string GroveFoliageAtlasEditor::MakeUniqueRegionId(const std::string& base) const {
    if (!atlas_) return base;
    return UniqueId(*atlas_, base);
}

double GroveFoliageAtlasEditor::MinRegionU() const {
    const double inset = atlas_ ? atlas_->uvInset : 0.0;
    const double pixel = textureWidth_ > 0 ? 1.0 / static_cast<double>(textureWidth_) : 0.0;
    return std::max({0.0001, 2.0 * inset + 0.0001, pixel});
}

double GroveFoliageAtlasEditor::MinRegionV() const {
    const double inset = atlas_ ? atlas_->uvInset : 0.0;
    const double pixel = textureHeight_ > 0 ? 1.0 / static_cast<double>(textureHeight_) : 0.0;
    return std::max({0.0001, 2.0 * inset + 0.0001, pixel});
}

bool GroveFoliageAtlasEditor::Load(std::string_view atlasPath, std::string* error) {
    const auto loaded = Grove::LoadFoliageAtlas(atlasPath);
    if (!loaded) {
        message_ = loaded.error;
        return Fail(error, loaded.error);
    }
    atlas_ = *loaded.atlas;
    auto& vfs = VirtualFileSystem::Get();
    std::string resolveError;
    const std::string canonical = vfs.CanonicalProjectReference(atlasPath, &resolveError);
    path_ = canonical.empty() ? StripProjectPrefix(atlasPath) : StripProjectPrefix(canonical);
    selected_ = atlas_->regions.empty() ? -1 : 0;
    undo_.clear();
    redo_.clear();
    interactionBefore_.reset();
    interactionActive_ = false;
    dirty_ = false;
    panning_ = false;
    dragMode_ = 0;
    dragRegion_ = -1;
    dragHandle_ = -1;
    zoom_ = 1.0f;
    pan_ = {0.0f, 0.0f};
    RefreshTextureInfo();
    atlasPathInput_ = path_;
    atlasIdBuffer_ = atlas_->id;
    atlasNameBuffer_ = atlas_->name;
    texturePathInput_ = atlas_->texture;
    regionIdBufferIndex_ = -1;
    EnsureIdleInputSync();
    message_ = "Loaded foliage atlas '" + path_ + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::NewFromTexture(std::string_view texturePath, std::string* error) {
    auto& vfs = VirtualFileSystem::Get();
    std::string resolveError;
    const std::string canonical = vfs.CanonicalProjectReference(texturePath, &resolveError);
    if (canonical.empty()) return Fail(error, "Could not resolve texture path: " + resolveError);
    const std::string relative = StripProjectPrefix(canonical);
    if (!IsImagePath(relative)) return Fail(error, "Foliage atlas texture must be a project-relative .png, .jpg, or .jpeg asset.");
    uint32_t width = 0;
    uint32_t height = 0;
    std::string infoError;
    if (!Grove::ReadFoliageAtlasTextureInfo(relative, width, height, &infoError))
        return Fail(error, infoError);
    Grove::FoliageAtlas atlas;
    const std::filesystem::path filePath(relative);
    const std::string stem = filePath.stem().string();
    atlas.id = SanitizeId(stem, "foliage_atlas");
    atlas.name = stem.empty() ? "Foliage Atlas" : stem + " foliage atlas";
    atlas.texture = relative;
    atlas.textureWidth = width;
    atlas.textureHeight = height;
    atlas.alphaCutoff = 0.45f;
    atlas.doubleSided = true;
    atlas.paddingPixels = 4;
    atlas.uvInset = 0.01;
    Grove::FoliageAtlasRegion region;
    region.id = "default";
    region.u0 = 0.0;
    region.v0 = 0.0;
    region.u1 = 1.0;
    region.v1 = 1.0;
    region.pivotU = 0.5;
    region.pivotV = 1.0;
    const double aspect = height > 0 ? static_cast<double>(width) / static_cast<double>(height) : 1.0;
    region.width = std::clamp(aspect, 0.001, 100.0);
    region.height = 1.0;
    region.weight = 1.0;
    region.allowRotation = true;
    region.allowMirror = true;
    region.enabled = true;
    atlas.regions.push_back(region);
    std::string validateError;
    if (!atlas.Validate(&validateError)) return Fail(error, validateError);
    atlas_ = std::move(atlas);
    path_.clear();
    selected_ = 0;
    undo_.clear();
    redo_.clear();
    interactionBefore_.reset();
    interactionActive_ = false;
    dirty_ = true;
    textureWidth_ = width;
    textureHeight_ = height;
    textureError_.clear();
    atlasPathInput_.clear();
    atlasIdBuffer_ = atlas_->id;
    atlasNameBuffer_ = atlas_->name;
    texturePathInput_ = atlas_->texture;
    regionIdBufferIndex_ = -1;
    zoom_ = 1.0f;
    pan_ = {0.0f, 0.0f};
    EnsureIdleInputSync();
    message_ = "Created new foliage atlas from '" + relative + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::SetTexturePath(std::string_view texturePath, std::string* error) {
    if (!atlas_) return Fail(error, "No atlas is loaded.");
    auto& vfs = VirtualFileSystem::Get();
    std::string resolveError;
    const std::string canonical = vfs.CanonicalProjectReference(texturePath, &resolveError);
    if (canonical.empty()) return Fail(error, "Could not resolve texture path: " + resolveError);
    const std::string relative = StripProjectPrefix(canonical);
    if (!IsImagePath(relative)) return Fail(error, "Texture must be a .png, .jpg, or .jpeg asset.");
    uint32_t width = 0;
    uint32_t height = 0;
    std::string infoError;
    if (!Grove::ReadFoliageAtlasTextureInfo(relative, width, height, &infoError))
        return Fail(error, infoError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    Grove::FoliageAtlas candidate = *atlas_;
    candidate.texture = relative;
    candidate.textureWidth = width;
    candidate.textureHeight = height;
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    *atlas_ = std::move(candidate);
    textureWidth_ = width;
    textureHeight_ = height;
    textureError_.clear();
    FinishMutation(before, beforeSelected);
    texturePathInput_ = relative;
    message_ = "Set atlas texture to '" + relative + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::Save(std::string* error) {
    if (path_.empty()) return Fail(error, "Atlas path is empty. Enter a .groveatlas.json path before saving.");
    return SaveAs(path_, error);
}

bool GroveFoliageAtlasEditor::SaveAs(std::string_view atlasPath, std::string* error) {
    if (!atlas_) return Fail(error, "No atlas is loaded.");
    auto& vfs = VirtualFileSystem::Get();
    std::string resolveError;
    const std::string canonical = vfs.CanonicalProjectReference(atlasPath, &resolveError);
    if (canonical.empty()) return Fail(error, "Could not resolve atlas path: " + resolveError);
    const std::string relative = StripProjectPrefix(canonical);
    if (!EndsWith(relative, ".groveatlas.json"))
        return Fail(error, "Foliage atlas path must end in .groveatlas.json.");
    Grove::FoliageAtlas candidate = *atlas_;
    if (textureWidth_ > 0 && textureHeight_ > 0) {
        candidate.textureWidth = textureWidth_;
        candidate.textureHeight = textureHeight_;
    }
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    if (!candidate.Save(relative, &validateError)) return Fail(error, validateError);
    *atlas_ = std::move(candidate);
    path_ = relative;
    atlasPathInput_ = path_;
    dirty_ = false;
    texturePathInput_ = atlas_->texture;
    message_ = "Saved foliage atlas '" + path_ + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::SetAtlasProperties(std::string id, std::string name, float alphaCutoff,
                                                 bool doubleSided, uint32_t paddingPixels, double uvInset,
                                                 std::string* error) {
    if (!atlas_) return Fail(error, "No atlas is loaded.");
    if (!LooksLikeId(id)) return Fail(error, "Atlas id must be 1 to 64 ASCII letters, digits, '_' or '-'.");
    if (name.size() > 128 || name.find('\0') != std::string::npos)
        return Fail(error, "Atlas name must be at most 128 UTF-8 characters.");
    if (!std::isfinite(alphaCutoff) || alphaCutoff <= 0.0f || alphaCutoff > 1.0f)
        return Fail(error, "Alpha cutoff must be in (0, 1].");
    if (paddingPixels > 64) return Fail(error, "Padding must be in [0, 64] pixels.");
    if (!Finite(uvInset) || uvInset < 0.0 || uvInset > 0.25)
        return Fail(error, "UV inset must be in [0, 0.25].");
    Grove::FoliageAtlas candidate = *atlas_;
    candidate.id = std::move(id);
    candidate.name = std::move(name);
    candidate.alphaCutoff = alphaCutoff;
    candidate.doubleSided = doubleSided;
    candidate.paddingPixels = paddingPixels;
    candidate.uvInset = uvInset;
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    FinishMutation(before, beforeSelected);
    message_ = "Updated atlas metadata.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::CreateRegion(double u0, double v0, double u1, double v1, std::string* error) {
    if (!atlas_) return Fail(error, "No atlas is loaded.");
    if (!Finite(u0) || !Finite(v0) || !Finite(u1) || !Finite(v1))
        return Fail(error, "Region coordinates must be finite.");
    if (atlas_->regions.size() >= Grove::MaxFoliageAtlasRegions)
        return Fail(error, "Foliage atlas already has the maximum of 64 regions.");
    double loU = std::min(u0, u1);
    double hiU = std::max(u0, u1);
    double loV = std::min(v0, v1);
    double hiV = std::max(v0, v1);
    loU = std::clamp(loU, 0.0, 1.0);
    hiU = std::clamp(hiU, 0.0, 1.0);
    loV = std::clamp(loV, 0.0, 1.0);
    hiV = std::clamp(hiV, 0.0, 1.0);
    const double minU = MinRegionU();
    const double minV = MinRegionV();
    if (hiU - loU < minU || hiV - loV < minV)
        return Fail(error, "Region is too small for the texture, UV inset, or padding.");
    Grove::FoliageAtlas candidate = *atlas_;
    Grove::FoliageAtlasRegion region;
    region.id = UniqueId(candidate, "region_" + std::to_string(candidate.regions.size() + 1));
    region.u0 = loU;
    region.v0 = loV;
    region.u1 = hiU;
    region.v1 = hiV;
    region.pivotU = 0.5;
    region.pivotV = 1.0;
    double aspect = 1.0;
    if (textureWidth_ > 0 && textureHeight_ > 0) {
        const double pixelW = (hiU - loU) * static_cast<double>(textureWidth_);
        const double pixelH = (hiV - loV) * static_cast<double>(textureHeight_);
        if (pixelH > 0.0) aspect = pixelW / pixelH;
    }
    region.width = std::clamp(aspect, 0.001, 100.0);
    region.height = 1.0;
    region.weight = 1.0;
    region.allowRotation = true;
    region.allowMirror = true;
    region.enabled = true;
    candidate.regions.push_back(region);
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    selected_ = static_cast<int>(atlas_->regions.size()) - 1;
    FinishMutation(before, beforeSelected);
    message_ = "Created region '" + SelectedRegion()->id + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::CreateRegionFromPixels(double x0, double y0, double x1, double y1, std::string* error) {
    if (textureWidth_ == 0 || textureHeight_ == 0)
        return Fail(error, "Texture dimensions are unknown; cannot create a region from pixels.");
    if (!Finite(x0) || !Finite(y0) || !Finite(x1) || !Finite(y1))
        return Fail(error, "Pixel coordinates must be finite.");
    return CreateRegion(x0 / static_cast<double>(textureWidth_), y0 / static_cast<double>(textureHeight_),
                        x1 / static_cast<double>(textureWidth_), y1 / static_cast<double>(textureHeight_), error);
}

bool GroveFoliageAtlasEditor::SetRegionBounds(int index, double u0, double v0, double u1, double v1, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (!Finite(u0) || !Finite(v0) || !Finite(u1) || !Finite(v1))
        return Fail(error, "Region bounds must be finite.");
    double loU = std::clamp(std::min(u0, u1), 0.0, 1.0);
    double hiU = std::clamp(std::max(u0, u1), 0.0, 1.0);
    double loV = std::clamp(std::min(v0, v1), 0.0, 1.0);
    double hiV = std::clamp(std::max(v0, v1), 0.0, 1.0);
    if (hiU - loU < MinRegionU() || hiV - loV < MinRegionV())
        return Fail(error, "Region must stay within [0, 1] and be large enough for the texture/UV inset.");
    Grove::FoliageAtlas candidate = *atlas_;
    auto& region = candidate.regions[static_cast<std::size_t>(index)];
    region.u0 = loU;
    region.v0 = loV;
    region.u1 = hiU;
    region.v1 = hiV;
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    FinishMutation(before, beforeSelected);
    message_ = "Updated region bounds.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::MoveRegion(int index, double du, double dv, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (!Finite(du) || !Finite(dv)) return Fail(error, "Offset must be finite.");
    const auto& region = atlas_->regions[static_cast<std::size_t>(index)];
    const double width = region.u1 - region.u0;
    const double height = region.v1 - region.v0;
    double dx = du;
    double dy = dv;
    if (width < 1.0) dx = std::clamp(du, -region.u0, 1.0 - region.u1);
    else if (width > 1.0) dx = 0.0;
    if (height < 1.0) dy = std::clamp(dv, -region.v0, 1.0 - region.v1);
    else if (height > 1.0) dy = 0.0;
    return SetRegionBounds(index, region.u0 + dx, region.v0 + dy, region.u1 + dx, region.v1 + dy, error);
}

bool GroveFoliageAtlasEditor::ResizeRegion(int index, int corner, double u, double v, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (!Finite(u) || !Finite(v)) return Fail(error, "Resize target must be finite.");
    const auto& region = atlas_->regions[static_cast<std::size_t>(index)];
    double u0 = region.u0;
    double v0 = region.v0;
    double u1 = region.u1;
    double v1 = region.v1;
    const double minU = MinRegionU();
    const double minV = MinRegionV();
    const double cu = std::clamp(u, 0.0, 1.0);
    const double cv = std::clamp(v, 0.0, 1.0);
    switch (corner) {
        case 0: // top-left
            u0 = std::clamp(cu, 0.0, u1 - minU);
            v0 = std::clamp(cv, 0.0, v1 - minV);
            break;
        case 1: // top-right
            u1 = std::clamp(cu, u0 + minU, 1.0);
            v0 = std::clamp(cv, 0.0, v1 - minV);
            break;
        case 2: // bottom-right
            u1 = std::clamp(cu, u0 + minU, 1.0);
            v1 = std::clamp(cv, v0 + minV, 1.0);
            break;
        case 3: // bottom-left
            u0 = std::clamp(cu, 0.0, u1 - minU);
            v1 = std::clamp(cv, v0 + minV, 1.0);
            break;
        default:
            return Fail(error, "Resize corner must be 0 (TL), 1 (TR), 2 (BR) or 3 (BL).");
    }
    return SetRegionBounds(index, u0, v0, u1, v1, error);
}

bool GroveFoliageAtlasEditor::SetRegionPivot(int index, double pivotU, double pivotV, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (!Finite(pivotU) || !Finite(pivotV)) return Fail(error, "Pivot must be finite.");
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    auto& region = atlas_->regions[static_cast<std::size_t>(index)];
    region.pivotU = std::clamp(pivotU, 0.0, 1.0);
    region.pivotV = std::clamp(pivotV, 0.0, 1.0);
    FinishMutation(before, beforeSelected);
    message_ = "Updated region pivot.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::SetRegionProperties(int index, double width, double height, double weight,
                                                  bool enabled, bool allowRotation, bool allowMirror,
                                                  std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (!Finite(width) || width < 0.001 || width > 100.0 ||
        !Finite(height) || height < 0.001 || height > 100.0)
        return Fail(error, "Physical card size must be in [0.001, 100] metres.");
    if (!Finite(weight) || weight < 0.0 || weight > 1000000.0)
        return Fail(error, "Region weight must be in [0, 1000000].");
    Grove::FoliageAtlas candidate = *atlas_;
    auto& region = candidate.regions[static_cast<std::size_t>(index)];
    region.width = width;
    region.height = height;
    region.weight = weight;
    region.enabled = enabled;
    region.allowRotation = allowRotation;
    region.allowMirror = allowMirror;
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    FinishMutation(before, beforeSelected);
    message_ = "Updated region properties.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::RenameRegion(int index, std::string id, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (!LooksLikeId(id))
        return Fail(error, "Region id must be 1 to 64 ASCII letters, digits, '_' or '-'.");
    for (std::size_t i = 0; i < atlas_->regions.size(); ++i) {
        if (static_cast<int>(i) != index && atlas_->regions[i].id == id)
            return Fail(error, "Region id '" + id + "' is already in use.");
    }
    Grove::FoliageAtlas candidate = *atlas_;
    candidate.regions[static_cast<std::size_t>(index)].id = id;
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    FinishMutation(before, beforeSelected);
    message_ = "Renamed region to '" + id + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::DuplicateRegion(int index, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (atlas_->regions.size() >= Grove::MaxFoliageAtlasRegions)
        return Fail(error, "Foliage atlas already has the maximum of 64 regions.");
    Grove::FoliageAtlas candidate = *atlas_;
    Grove::FoliageAtlasRegion copy = candidate.regions[static_cast<std::size_t>(index)];
    copy.id = UniqueId(candidate, copy.id + "_copy");
    candidate.regions.insert(candidate.regions.begin() + index + 1, copy);
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    selected_ = index + 1;
    FinishMutation(before, beforeSelected);
    message_ = "Duplicated region as '" + atlas_->regions[static_cast<std::size_t>(selected_)].id + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::DeleteRegion(int index, std::string* error) {
    if (!atlas_ || index < 0 || index >= static_cast<int>(atlas_->regions.size()))
        return Fail(error, "Invalid region index.");
    if (atlas_->regions.size() <= 1)
        return Fail(error, "An atlas must retain at least one region.");
    Grove::FoliageAtlas candidate = *atlas_;
    const std::string removed = candidate.regions[static_cast<std::size_t>(index)].id;
    candidate.regions.erase(candidate.regions.begin() + index);
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    selected_ = std::clamp(index - 1, 0, static_cast<int>(atlas_->regions.size()) - 1);
    FinishMutation(before, beforeSelected);
    message_ = "Deleted region '" + removed + "'.";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::SliceGrid(int columns, int rows, uint32_t paddingPixels, bool replaceExisting,
                                        std::string* error) {
    if (!atlas_) return Fail(error, "No atlas is loaded.");
    if (columns < 1 || columns > 8 || rows < 1 || rows > 8)
        return Fail(error, "Grid dimensions must be between 1 and 8.");
    if (paddingPixels > 64) return Fail(error, "Padding must be in [0, 64] pixels.");
    if (textureWidth_ == 0 || textureHeight_ == 0)
        return Fail(error, "Texture dimensions are unknown; load the atlas texture before slicing.");
    Grove::FoliageAtlas candidate = *atlas_;
    if (replaceExisting) candidate.regions.clear();
    const std::size_t newCount = static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows);
    if (candidate.regions.size() + newCount > Grove::MaxFoliageAtlasRegions)
        return Fail(error, "Grid slicing would exceed the maximum of 64 regions.");
    const double padU = static_cast<double>(paddingPixels) / static_cast<double>(textureWidth_);
    const double padV = static_cast<double>(paddingPixels) / static_cast<double>(textureHeight_);
    const double minU = MinRegionU();
    const double minV = MinRegionV();
    std::vector<Grove::FoliageAtlasRegion> added;
    added.reserve(newCount);
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < columns; ++col) {
            const double u0 = static_cast<double>(col) / columns + padU * 0.5;
            const double u1 = static_cast<double>(col + 1) / columns - padU * 0.5;
            const double v0 = static_cast<double>(row) / rows + padV * 0.5;
            const double v1 = static_cast<double>(row + 1) / rows - padV * 0.5;
            if (u1 - u0 < minU || v1 - v0 < minV)
                return Fail(error, "Slicing padding leaves grid cells smaller than the texture/UV inset minimum.");
            Grove::FoliageAtlas idProbe = candidate;
            idProbe.regions.insert(idProbe.regions.end(), added.begin(), added.end());
            Grove::FoliageAtlasRegion region;
            region.id = UniqueId(idProbe, "cell_" + std::to_string(row) + "_" + std::to_string(col));
            region.u0 = u0;
            region.v0 = v0;
            region.u1 = u1;
            region.v1 = v1;
            region.pivotU = 0.5;
            region.pivotV = 1.0;
            const double pixelW = (u1 - u0) * static_cast<double>(textureWidth_);
            const double pixelH = (v1 - v0) * static_cast<double>(textureHeight_);
            region.width = std::clamp(pixelH > 0.0 ? pixelW / pixelH : 1.0, 0.001, 100.0);
            region.height = 1.0;
            region.weight = 1.0;
            region.allowRotation = true;
            region.allowMirror = true;
            region.enabled = true;
            added.push_back(region);
        }
    }
    const std::size_t firstIndex = candidate.regions.size();
    candidate.regions.insert(candidate.regions.end(), added.begin(), added.end());
    std::string validateError;
    if (!candidate.Validate(&validateError)) return Fail(error, validateError);
    const Grove::FoliageAtlas before = *atlas_;
    const int beforeSelected = selected_;
    *atlas_ = std::move(candidate);
    selected_ = static_cast<int>(std::min(firstIndex, atlas_->regions.size() - 1));
    FinishMutation(before, beforeSelected);
    message_ = "Sliced " + std::to_string(newCount) + " grid region(s).";
    if (error) error->clear();
    return true;
}

bool GroveFoliageAtlasEditor::Undo() {
    EndInteraction();
    if (undo_.empty()) return false;
    redo_.push_back(Capture());
    const Snapshot restored = undo_.back();
    undo_.pop_back();
    atlas_ = restored.atlas;
    selected_ = std::clamp(restored.selected, 0, static_cast<int>(atlas_->regions.size()) - 1);
    dirty_ = true;
    RefreshTextureInfo();
    message_ = "Undo.";
    return true;
}

bool GroveFoliageAtlasEditor::Redo() {
    EndInteraction();
    if (redo_.empty()) return false;
    undo_.push_back(Capture());
    TrimUndo();
    const Snapshot restored = redo_.back();
    redo_.pop_back();
    atlas_ = restored.atlas;
    selected_ = std::clamp(restored.selected, 0, static_cast<int>(atlas_->regions.size()) - 1);
    dirty_ = true;
    RefreshTextureInfo();
    message_ = "Redo.";
    return true;
}

std::vector<std::string> GroveFoliageAtlasEditor::Diagnostics() const {
    std::vector<std::string> lines;
    if (!atlas_) {
        lines.push_back("INFO: No atlas loaded.");
        return lines;
    }
    std::string error;
    if (!atlas_->Validate(&error)) lines.push_back("ERROR: " + error);
    if (!textureError_.empty()) lines.push_back("ERROR: Texture: " + textureError_);
    if (textureWidth_ == 0 || textureHeight_ == 0)
        lines.push_back("WARNING: Texture dimensions are unknown; pixel bounds cannot be verified.");
    if (atlas_->textureWidth > 0 && atlas_->textureHeight > 0 &&
        (atlas_->textureWidth != textureWidth_ || atlas_->textureHeight != textureHeight_))
        lines.push_back("WARNING: Cached texture dimensions differ from the loaded texture.");
    double totalWeight = 0.0;
    for (const auto& region : atlas_->regions) {
        if (region.enabled) totalWeight += region.weight;
        if (region.enabled && region.weight <= 0.0)
            lines.push_back("WARNING: Enabled region '" + region.id + "' has zero weight and will not be selected.");
        if (textureWidth_ > 0 && textureHeight_ > 0 &&
            (region.u1 > region.u0) && (region.v1 > region.v0)) {
            const double pixelW = (region.u1 - region.u0) * static_cast<double>(textureWidth_);
            const double pixelH = (region.v1 - region.v0) * static_cast<double>(textureHeight_);
            if (pixelW < 1.0 || pixelH < 1.0)
                lines.push_back("ERROR: Region '" + region.id + "' is smaller than one texture pixel.");
        }
    }
    if (!(totalWeight > 0.0)) lines.push_back("ERROR: No enabled region has positive selection weight.");
    for (std::size_t i = 0; i < atlas_->regions.size(); ++i) {
        const auto& a = atlas_->regions[i];
        for (std::size_t j = i + 1; j < atlas_->regions.size(); ++j) {
            const auto& b = atlas_->regions[j];
            const double overlapU = std::min(a.u1, b.u1) - std::max(a.u0, b.u0);
            const double overlapV = std::min(a.v1, b.v1) - std::max(a.v0, b.v0);
            if (overlapU > 1e-5 && overlapV > 1e-5)
                lines.push_back("WARNING: Regions '" + a.id + "' and '" + b.id + "' overlap.");
        }
    }
    if (lines.empty()) lines.push_back("INFO: Atlas is valid and ready for generation.");
    return lines;
}

void GroveFoliageAtlasEditor::EnsureIdleInputSync() {
    if (ImGui::GetCurrentContext() && ImGui::IsAnyItemActive()) return;
    if (atlasPathInput_ != path_) atlasPathInput_ = path_;
    if (atlas_) {
        if (atlasIdBuffer_ != atlas_->id) atlasIdBuffer_ = atlas_->id;
        if (atlasNameBuffer_ != atlas_->name) atlasNameBuffer_ = atlas_->name;
        if (texturePathInput_ != atlas_->texture) texturePathInput_ = atlas_->texture;
        const auto* selected = SelectedRegion();
        if (selected_ != regionIdBufferIndex_ ||
            (selected && regionIdBuffer_ != selected->id)) {
            regionIdBuffer_ = selected ? selected->id : std::string();
            regionIdBufferIndex_ = selected_;
        }
    }
}

void GroveFoliageAtlasEditor::DrawTextureBrowser() {
    if (!ImGui::BeginPopupModal("Browse Project Textures##GroveAtlas", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (textureChoices_.empty()) {
        auto& vfs = VirtualFileSystem::Get();
        std::string error;
        const auto entries = vfs.ListDirectory("project://assets", true, &error);
        std::vector<std::string> choices;
        choices.reserve(entries.size());
        for (const auto& entry : entries) {
            if (entry.isDirectory) continue;
            const std::string relative = StripProjectPrefix(entry.resourceId);
            if (!IsImagePath(relative)) continue;
            choices.push_back(relative);
        }
        std::sort(choices.begin(), choices.end());
        if (choices.size() > 256) choices.resize(256);
        textureChoices_ = std::move(choices);
    }
    if (textureChoices_.empty()) {
        ImGui::TextDisabled("No PNG/JPEG textures found under project://assets.");
    } else {
        ImGui::TextDisabled("Select a texture from project://assets");
        ImGui::BeginChild("##AtlasTextureChoices", ImVec2(420.0f, 280.0f), true);
        for (const auto& choice : textureChoices_) {
            if (ImGui::Selectable(choice.c_str())) {
                texturePathInput_ = choice;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndChild();
    }
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void GroveFoliageAtlasEditor::DrawCanvas(RenderingServer& renderer, const ImVec2& size,
                                         const std::string& selectedGroupId,
                                         const std::function<void(const std::string&)>& onAssign,
                                         const std::function<void()>& onSaved) {
    (void)selectedGroupId;
    (void)onAssign;
    (void)onSaved;
    ImGui::BeginChild("##AtlasCanvasArea", size, true, ImGuiWindowFlags_NoScrollbar);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 canvasSize(std::max(120.0f, avail.x), std::max(160.0f, avail.y - 24.0f));
    ImGui::InvisibleButton("##AtlasCanvas", canvasSize,
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 canvasMin = origin;
    const ImVec2 canvasMax(origin.x + canvasSize.x, origin.y + canvasSize.y);
    draw->AddRectFilled(canvasMin, canvasMax, IM_COL32(18, 21, 26, 255));
    draw->AddRect(canvasMin, canvasMax, IM_COL32(70, 82, 96, 255));

    if (!atlas_) {
        draw->AddText(ImVec2(canvasMin.x + 16.0f, canvasMin.y + 16.0f), IM_COL32(170, 180, 190, 255),
                      "Load or create a foliage atlas to begin.");
        ImGui::EndChild();
        return;
    }

    double aspect = 1.0;
    if (textureWidth_ > 0 && textureHeight_ > 0)
        aspect = static_cast<double>(textureWidth_) / static_cast<double>(textureHeight_);
    else if (atlas_->textureWidth > 0 && atlas_->textureHeight > 0)
        aspect = static_cast<double>(atlas_->textureWidth) / static_cast<double>(atlas_->textureHeight);
    const float fitW = std::max(32.0f, canvasSize.x * 0.92f);
    const float fitH = std::max(32.0f, canvasSize.y * 0.92f);
    float baseW = fitW;
    float baseH = fitW / static_cast<float>(aspect);
    if (baseH > fitH) {
        baseH = fitH;
        baseW = fitH * static_cast<float>(aspect);
    }
    const float imageW = baseW * zoom_;
    const float imageH = baseH * zoom_;
    const ImVec2 center((canvasMin.x + canvasMax.x) * 0.5f + pan_.x, (canvasMin.y + canvasMax.y) * 0.5f + pan_.y);
    const ImVec2 imageMin(center.x - imageW * 0.5f, center.y - imageH * 0.5f);
    const ImVec2 imageMax(center.x + imageW * 0.5f, center.y + imageH * 0.5f);
    const auto toScreen = [&](double u, double v) {
        return ImVec2(imageMin.x + static_cast<float>(u) * imageW, imageMin.y + static_cast<float>(v) * imageH);
    };
    const auto toUv = [&](const ImVec2& position) {
        return glm::dvec2((static_cast<double>(position.x) - imageMin.x) / imageW,
                          (static_cast<double>(position.y) - imageMin.y) / imageH);
    };

    void* textureId = renderer.getImGuiTextureID(atlas_->texture);
    draw->PushClipRect(canvasMin, canvasMax, true);
    Checkerboard(draw, imageMin, imageMax);
    if (textureId) {
        draw->AddImage((ImTextureID)textureId, imageMin, imageMax);
    } else {
        draw->AddText(ImVec2(imageMin.x + 8.0f, imageMin.y + 8.0f), IM_COL32(240, 140, 120, 255),
                      textureError_.empty() ? "Texture unavailable" : textureError_.c_str());
    }

    const auto selectedRegion = SelectedRegion();
    const ImU32 selectedColor = IM_COL32(247, 197, 110, 255);
    const ImU32 normalColor = IM_COL32(127, 216, 158, 235);
    const ImU32 disabledColor = IM_COL32(130, 140, 150, 190);
    for (std::size_t i = 0; i < atlas_->regions.size(); ++i) {
        const auto& region = atlas_->regions[i];
        const bool selected = static_cast<int>(i) == selected_;
        const ImU32 color = !region.enabled ? disabledColor : (selected ? selectedColor : normalColor);
        const ImVec2 p0 = toScreen(region.u0, region.v0);
        const ImVec2 p1 = toScreen(region.u1, region.v1);
        if (selected) draw->AddRectFilled(p0, p1, IM_COL32(247, 197, 110, 26));
        draw->AddRect(p0, p1, color, 0.0f, 0, selected ? 2.5f : 1.5f);
        const std::string label = region.id + "  w=" + std::to_string(static_cast<int>(std::lround(region.weight * 100.0))) + "%";
        draw->AddText(ImVec2(p0.x + 3.0f, p0.y + 3.0f), color, label.c_str());
    }

    const auto handlePositions = [&](const Grove::FoliageAtlasRegion& region) {
        const double midU = (region.u0 + region.u1) * 0.5;
        const double midV = (region.v0 + region.v1) * 0.5;
        return std::array<ImVec2, 8>{{
            toScreen(region.u0, region.v0), toScreen(midU, region.v0),
            toScreen(region.u1, region.v0), toScreen(region.u1, midV),
            toScreen(region.u1, region.v1), toScreen(midU, region.v1),
            toScreen(region.u0, region.v1), toScreen(region.u0, midV),
        }};
    };
    std::array<ImVec2, 8> handles{};
    ImVec2 pivotScreen{};
    if (selectedRegion) {
        handles = handlePositions(*selectedRegion);
        for (const auto& handle : handles) draw->AddRectFilled(ImVec2(handle.x - 4.0f, handle.y - 4.0f),
                                                               ImVec2(handle.x + 4.0f, handle.y + 4.0f), selectedColor);
        const double pivotU = selectedRegion->u0 + selectedRegion->pivotU * (selectedRegion->u1 - selectedRegion->u0);
        const double pivotV = selectedRegion->v0 + selectedRegion->pivotV * (selectedRegion->v1 - selectedRegion->v0);
        pivotScreen = toScreen(pivotU, pivotV);
        draw->AddCircleFilled(pivotScreen, 5.5f, IM_COL32(255, 190, 110, 255));
        draw->AddCircle(pivotScreen, 8.0f, selectedColor, 16, 1.5f);
        draw->AddLine(ImVec2(pivotScreen.x - 10.0f, pivotScreen.y), ImVec2(pivotScreen.x + 10.0f, pivotScreen.y), selectedColor);
        draw->AddLine(ImVec2(pivotScreen.x, pivotScreen.y - 10.0f), ImVec2(pivotScreen.x, pivotScreen.y + 10.0f), selectedColor);
    }

    // Pan and zoom.
    if (hovered && io.MouseWheel != 0.0f) {
        zoom_ = std::clamp(zoom_ * std::exp(io.MouseWheel * 0.12f), 0.25f, 8.0f);
    }
    if ((hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle))) ||
        panning_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            panning_ = true;
            pan_.x += io.MouseDelta.x;
            pan_.y += io.MouseDelta.y;
        } else {
            panning_ = false;
        }
    }

    const auto hitRegion = [&](const ImVec2& position) {
        for (int i = static_cast<int>(atlas_->regions.size()) - 1; i >= 0; --i) {
            const auto& region = atlas_->regions[static_cast<std::size_t>(i)];
            const ImVec2 p0 = toScreen(region.u0, region.v0);
            const ImVec2 p1 = toScreen(region.u1, region.v1);
            if (position.x >= p0.x && position.x <= p1.x && position.y >= p0.y && position.y <= p1.y) return i;
        }
        return -1;
    };

    if (hovered && !panning_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (selectedRegion) {
            const float pdx = mouse.x - pivotScreen.x;
            const float pdy = mouse.y - pivotScreen.y;
            if (pdx * pdx + pdy * pdy <= 11.0f * 11.0f) {
                dragMode_ = 4;
                dragRegion_ = selected_;
                BeginInteraction();
            } else {
                int hitHandle = -1;
                float best = 11.0f * 11.0f;
                for (int i = 0; i < 8; ++i) {
                    const float dx = mouse.x - handles[static_cast<std::size_t>(i)].x;
                    const float dy = mouse.y - handles[static_cast<std::size_t>(i)].y;
                    const float distance = dx * dx + dy * dy;
                    if (distance <= best) {
                        best = distance;
                        hitHandle = i;
                    }
                }
                if (hitHandle >= 0) {
                    dragMode_ = 3;
                    dragRegion_ = selected_;
                    dragHandle_ = hitHandle;
                    BeginInteraction();
                }
            }
        }
        if (dragMode_ == 0) {
            const int hit = hitRegion(mouse);
            if (hit >= 0) {
                selected_ = hit;
                dragMode_ = 2;
                dragRegion_ = hit;
                dragStartMouse_ = mouse;
                BeginInteraction();
            } else {
                selected_ = -1;
                dragMode_ = 1;
                dragRegion_ = -1;
                dragStartMouse_ = mouse;
                dragStartUv_ = toUv(mouse);
                BeginInteraction();
            }
        }
    }

    if (dragMode_ != 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const glm::dvec2 uv = toUv(mouse);
        if (dragMode_ == 2) {
            if (imageW > 1.0f && imageH > 1.0f) {
                std::string ignored;
                MoveRegion(dragRegion_, io.MouseDelta.x / imageW, io.MouseDelta.y / imageH, &ignored);
            }
        } else if (dragMode_ == 3) {
            if (atlas_ && dragRegion_ >= 0 && dragRegion_ < static_cast<int>(atlas_->regions.size())) {
                const auto region = atlas_->regions[static_cast<std::size_t>(dragRegion_)];
                double u0 = region.u0;
                double v0 = region.v0;
                double u1 = region.u1;
                double v1 = region.v1;
                const bool left = dragHandle_ == 0 || dragHandle_ == 6 || dragHandle_ == 7;
                const bool right = dragHandle_ == 2 || dragHandle_ == 3 || dragHandle_ == 4;
                const bool top = dragHandle_ == 0 || dragHandle_ == 1 || dragHandle_ == 2;
                const bool bottom = dragHandle_ == 4 || dragHandle_ == 5 || dragHandle_ == 6;
                if (left) u0 = std::clamp(uv.x, 0.0, u1 - MinRegionU());
                if (right) u1 = std::clamp(uv.x, u0 + MinRegionU(), 1.0);
                if (top) v0 = std::clamp(uv.y, 0.0, v1 - MinRegionV());
                if (bottom) v1 = std::clamp(uv.y, v0 + MinRegionV(), 1.0);
                std::string ignored;
                SetRegionBounds(dragRegion_, u0, v0, u1, v1, &ignored);
            }
        } else if (dragMode_ == 4) {
            if (atlas_ && dragRegion_ >= 0 && dragRegion_ < static_cast<int>(atlas_->regions.size())) {
                const auto& region = atlas_->regions[static_cast<std::size_t>(dragRegion_)];
                const double spanU = std::max(region.u1 - region.u0, 1e-6);
                const double spanV = std::max(region.v1 - region.v0, 1e-6);
                std::string ignored;
                SetRegionPivot(dragRegion_, (uv.x - region.u0) / spanU, (uv.y - region.v0) / spanV, &ignored);
            }
        }
    }

    if (dragMode_ == 1 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const glm::dvec2 uv = toUv(mouse);
        const ImVec2 a = toScreen(std::min(dragStartUv_.x, uv.x), std::min(dragStartUv_.y, uv.y));
        const ImVec2 b = toScreen(std::max(dragStartUv_.x, uv.x), std::max(dragStartUv_.y, uv.y));
        draw->AddRectFilled(a, b, IM_COL32(127, 216, 158, 42));
        draw->AddRect(a, b, IM_COL32(127, 216, 158, 255), 0.0f, 0, 1.5f);
    }

    if (dragMode_ != 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if (dragMode_ == 1) {
            const float dx = mouse.x - dragStartMouse_.x;
            const float dy = mouse.y - dragStartMouse_.y;
            if (std::abs(dx) >= 4.0f && std::abs(dy) >= 4.0f) {
                const glm::dvec2 end = toUv(mouse);
                std::string error;
                if (!CreateRegion(dragStartUv_.x, dragStartUv_.y, end.x, end.y, &error)) message_ = error;
            }
        }
        EndInteraction();
        dragMode_ = 0;
        dragRegion_ = -1;
        dragHandle_ = -1;
    }

    draw->PopClipRect();
    const std::string info = "Zoom " + std::to_string(static_cast<int>(zoom_ * 100.0f)) + "%  |  " +
        std::to_string(atlas_->regions.size()) + " region(s)";
    draw->AddText(ImVec2(canvasMin.x + 8.0f, canvasMax.y - 18.0f), IM_COL32(170, 180, 190, 235), info.c_str());
    ImGui::SetCursorScreenPos(ImVec2(canvasMin.x, canvasMax.y + 2.0f));
    ImGui::TextDisabled("Left drag: draw / move / resize | Pivot: amber circle | Right/Middle: pan | Wheel: zoom");
    ImGui::EndChild();
}

void GroveFoliageAtlasEditor::DrawRegionPreview(RenderingServer& renderer, const ImVec2& size) {
    ImGui::BeginChild("##AtlasRegionPreview", size, true, ImGuiWindowFlags_NoScrollbar);
    ImGui::TextDisabled("Selected Region Preview");
    const auto* region = SelectedRegion();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float side = std::max(32.0f, std::min(std::min(avail.x, avail.y - 4.0f), 132.0f));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 min(pos.x, pos.y);
    const ImVec2 max(min.x + side, min.y + side);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRect(min, max, IM_COL32(78, 90, 105, 255));
    if (!region || !atlas_) {
        draw->AddText(ImVec2(min.x + 6.0f, min.y + 6.0f), IM_COL32(160, 170, 180, 255), "No region selected");
        ImGui::EndChild();
        return;
    }
    Checkerboard(draw, min, max);
    void* textureId = renderer.getImGuiTextureID(atlas_->texture);
    if (textureId) {
        draw->AddImage((ImTextureID)textureId, min, max,
                       ImVec2(static_cast<float>(region->u0), static_cast<float>(region->v0)),
                       ImVec2(static_cast<float>(region->u1), static_cast<float>(region->v1)));
    } else {
        draw->AddText(ImVec2(min.x + 6.0f, min.y + 6.0f), IM_COL32(240, 140, 120, 255), "Texture unavailable");
    }
    // Draw region border and pivot in the cropped preview.
    draw->AddRect(min, max, IM_COL32(247, 197, 110, 255), 0.0f, 0, 1.5f);
    const ImVec2 pivot(min.x + static_cast<float>(region->pivotU) * side,
                       min.y + static_cast<float>(region->pivotV) * side);
    draw->AddLine(ImVec2(pivot.x - 6.0f, pivot.y), ImVec2(pivot.x + 6.0f, pivot.y), IM_COL32(255, 190, 110, 255));
    draw->AddLine(ImVec2(pivot.x, pivot.y - 6.0f), ImVec2(pivot.x, pivot.y + 6.0f), IM_COL32(255, 190, 110, 255));
    draw->AddCircle(pivot, 4.0f, IM_COL32(255, 190, 110, 255));
    ImGui::Dummy(ImVec2(side, side));
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::Text("id: %s", region->id.c_str());
    ImGui::Text("UV: [%.3f, %.3f, %.3f, %.3f]", region->u0, region->v0, region->u1, region->v1);
    if (textureWidth_ > 0 && textureHeight_ > 0) {
        ImGui::Text("Pixels: [%d, %d] to [%d, %d]",
                    static_cast<int>(std::lround(region->u0 * textureWidth_)),
                    static_cast<int>(std::lround(region->v0 * textureHeight_)),
                    static_cast<int>(std::lround(region->u1 * textureWidth_)),
                    static_cast<int>(std::lround(region->v1 * textureHeight_)));
        ImGui::Text("Size: %.0f x %.0f px",
                    (region->u1 - region->u0) * textureWidth_,
                    (region->v1 - region->v0) * textureHeight_);
    } else {
        ImGui::TextDisabled("Pixel dimensions unavailable");
    }
    ImGui::Text("Physical: %.2f x %.2f m", region->width, region->height);
    ImGui::Text("Pivot: [%.2f, %.2f]", region->pivotU, region->pivotV);
    ImGui::EndGroup();
    ImGui::EndChild();
}

void GroveFoliageAtlasEditor::DrawRegionDetails() {
    if (!atlas_) return;
    const auto* region = SelectedRegion();
    if (!region) {
        ImGui::TextDisabled("Select a region or drag on the canvas to create one.");
        return;
    }
    const int index = selected_;
    ImGui::SetNextItemWidth(150.0f);
    ImGui::InputText("Region ID##AtlasRegionId", &regionIdBuffer_);
    ImGui::SameLine();
    if (ImGui::SmallButton("Rename")) {
        std::string error;
        if (RenameRegion(index, regionIdBuffer_, &error)) {
            const auto* renamed = SelectedRegion();
            regionIdBuffer_ = renamed ? renamed->id : regionIdBuffer_;
        } else {
            message_ = error;
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Duplicate")) {
        std::string error;
        if (!DuplicateRegion(index, &error)) message_ = error;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Delete")) {
        std::string error;
        if (!DeleteRegion(index, &error)) message_ = error;
    }
    region = SelectedRegion();
    if (!region) return;

    bool enabled = region->enabled;
    bool allowRotation = region->allowRotation;
    bool allowMirror = region->allowMirror;
    double width = region->width;
    double height = region->height;
    double weight = region->weight;
    double pivotU = region->pivotU;
    double pivotV = region->pivotV;
    double u0 = region->u0, v0 = region->v0, u1 = region->u1, v1 = region->v1;
    constexpr double minWidth = 0.001;
    constexpr double maxWidth = 100.0;
    constexpr double minWeight = 0.0;
    constexpr double maxWeight = 1000000.0;
    constexpr double zero = 0.0;
    constexpr double one = 1.0;
    std::string error;
    bool propertiesChanged = false;
    if (ImGui::Checkbox("Enabled", &enabled)) propertiesChanged = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Allow Rotation", &allowRotation)) propertiesChanged = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Allow Mirror", &allowMirror)) propertiesChanged = true;
    if (propertiesChanged) {
        if (!SetRegionProperties(index, width, height, weight, enabled, allowRotation, allowMirror, &error))
            message_ = error;
    }
    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::DragScalar("Width (m)", ImGuiDataType_Double, &width, 0.01, &minWidth, &maxWidth, "%.2f")) {
        if (!SetRegionProperties(index, width, height, weight, enabled, allowRotation,
                                 allowMirror, &error)) message_ = error;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::DragScalar("Height (m)", ImGuiDataType_Double, &height, 0.01, &minWidth, &maxWidth, "%.2f")) {
        if (!SetRegionProperties(index, width, height, weight, enabled, allowRotation,
                                 allowMirror, &error)) message_ = error;
    }
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragScalar("Weight", ImGuiDataType_Double, &weight, 0.05, &minWeight, &maxWeight, "%.2f")) {
        if (!SetRegionProperties(index, width, height, weight, enabled, allowRotation,
                                 allowMirror, &error)) message_ = error;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    if (ImGui::DragScalar("Pivot U", ImGuiDataType_Double, &pivotU, 0.01, &zero, &one, "%.3f")) {
        if (!SetRegionPivot(index, pivotU, pivotV, &error)) message_ = error;
    }
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragScalar("Pivot V", ImGuiDataType_Double, &pivotV, 0.01, &zero, &one, "%.3f")) {
        if (!SetRegionPivot(index, pivotU, pivotV, &error)) message_ = error;
    }
    ImGui::TextDisabled("Normalized UV bounds");
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragScalar("U0##RegionU0", ImGuiDataType_Double, &u0, 0.002, &zero, &one, "%.4f")) {
        if (!SetRegionBounds(index, u0, v0, u1, v1, &error)) message_ = error;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragScalar("V0##RegionV0", ImGuiDataType_Double, &v0, 0.002, &zero, &one, "%.4f")) {
        if (!SetRegionBounds(index, u0, v0, u1, v1, &error)) message_ = error;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragScalar("U1##RegionU1", ImGuiDataType_Double, &u1, 0.002, &zero, &one, "%.4f")) {
        if (!SetRegionBounds(index, u0, v0, u1, v1, &error)) message_ = error;
    }
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::DragScalar("V1##RegionV1", ImGuiDataType_Double, &v1, 0.002, &zero, &one, "%.4f")) {
        if (!SetRegionBounds(index, u0, v0, u1, v1, &error)) message_ = error;
    }
}

void GroveFoliageAtlasEditor::DrawDiagnostics() {
    ImGui::SeparatorText("Validation & Diagnostics");
    const auto lines = Diagnostics();
    for (const auto& line : lines) {
        ImVec4 color(0.76f, 0.83f, 0.88f, 1.0f);
        if (line.rfind("ERROR:", 0) == 0) color = ImVec4(1.0f, 0.45f, 0.4f, 1.0f);
        else if (line.rfind("WARNING:", 0) == 0) color = ImVec4(1.0f, 0.78f, 0.36f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextWrapped("%s", line.c_str());
        ImGui::PopStyleColor();
    }
}

void GroveFoliageAtlasEditor::Draw(RenderingServer& renderer, const std::string& selectedFoliageGroupId,
                                   bool* open, const std::function<void(const std::string&)>& onAssign,
                                   const std::function<void()>& onSaved) {
    ImGui::SetNextWindowSize(ImVec2(1300.0f, 840.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Grove Foliage Atlas", open)) {
        ImGui::End();
        return;
    }
    EnsureIdleInputSync();

    if (ImGui::Button("Undo")) Undo();
    ImGui::SameLine();
    if (ImGui::Button("Redo")) Redo();
    ImGui::SameLine();
    if (ImGui::Button("Fit View")) {
        zoom_ = 1.0f;
        pan_ = {0.0f, 0.0f};
    }
    ImGui::SameLine();
    if (atlas_ && Dirty()) ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.36f, 1.0f), "Unsaved changes");
    else if (atlas_) ImGui::TextDisabled("Saved");
    if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());

    // Atlas file controls.
    ImGui::SetNextItemWidth(520.0f);
    ImGui::InputText("Atlas File", &atlasPathInput_);
    ImGui::SameLine();
    if (ImGui::Button("Load Atlas")) {
        std::string error;
        if (Load(atlasPathInput_, &error)) {
            onSaved();
        } else {
            message_ = error;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Save Atlas")) {
        std::string error;
        const std::string target = atlasPathInput_.empty() ? path_ : atlasPathInput_;
        if (SaveAs(target, &error)) {
            onSaved();
        } else {
            message_ = error;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Save & Assign")) {
        std::string error;
        const std::string target = atlasPathInput_.empty() ? path_ : atlasPathInput_;
        if (!SaveAs(target, &error)) {
            message_ = error;
        } else if (selectedFoliageGroupId.empty()) {
            message_ = "Select a foliage group before assigning the atlas.";
        } else {
            onSaved();
            onAssign(path_);
            message_ = "Saved and assigned '" + path_ + "' to '" + selectedFoliageGroupId + "'.";
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Editing: %s", selectedFoliageGroupId.empty() ? "(no foliage group selected)" : selectedFoliageGroupId.c_str());

    // Texture controls and browser.
    ImGui::SetNextItemWidth(520.0f);
    ImGui::InputText("Texture", &texturePathInput_);
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        textureChoices_.clear();
        ImGui::OpenPopup("Browse Project Textures##GroveAtlas");
    }
    DrawTextureBrowser();
    ImGui::SameLine();
    if (ImGui::Button("Apply Texture")) {
        std::string error;
        if (atlas_) {
            if (!SetTexturePath(texturePathInput_, &error)) message_ = error;
        } else {
            if (NewFromTexture(texturePathInput_, &error)) {}
            else message_ = error;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("New Atlas From Texture")) {
        std::string error;
        if (NewFromTexture(texturePathInput_, &error)) {}
        else message_ = error;
    }
    if (textureWidth_ > 0 && textureHeight_ > 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("%u x %u px", textureWidth_, textureHeight_);
    }

    if (!atlas_) {
        ImGui::Separator();
        ImGui::TextWrapped("Enter or browse to a project PNG/JPEG texture and choose 'New Atlas From Texture', or enter a .groveatlas.json path and choose 'Load Atlas'.");
        DrawDiagnostics();
        ImGui::End();
        return;
    }

    // Atlas metadata controls (applied explicitly to avoid invalid intermediate states).
    float alphaCutoff = atlas_->alphaCutoff;
    int padding = static_cast<int>(atlas_->paddingPixels);
    double uvInset = atlas_->uvInset;
    bool doubleSided = atlas_->doubleSided;
    ImGui::SetNextItemWidth(150.0f);
    ImGui::InputText("ID", &atlasIdBuffer_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(190.0f);
    ImGui::InputText("Name", &atlasNameBuffer_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::DragFloat("Cutoff", &alphaCutoff, 0.01f, 0.01f, 1.0f, "%.2f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(65.0f);
    ImGui::DragInt("Pad", &padding, 1, 0, 64);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(75.0f);
    ImGui::DragScalar("Inset", ImGuiDataType_Double, &uvInset, 0.002, nullptr, nullptr, "%.3f");
    ImGui::SameLine();
    ImGui::Checkbox("2-Sided", &doubleSided);
    ImGui::SameLine();
    if (ImGui::Button("Apply Metadata")) {
        std::string error;
        if (!SetAtlasProperties(atlasIdBuffer_, atlasNameBuffer_, alphaCutoff, doubleSided,
                                static_cast<uint32_t>(std::clamp(padding, 0, 64)), uvInset, &error)) {
            message_ = error;
        }
    }

    // Grid slicing controls.
    static int sliceColumns = 2;
    static int sliceRows = 2;
    static int slicePadding = 4;
    static bool replaceOnSlice = false;
    ImGui::SetNextItemWidth(70.0f);
    ImGui::DragInt("Grid Columns", &sliceColumns, 1, 1, 8);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::DragInt("Grid Rows", &sliceRows, 1, 1, 8);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(75.0f);
    ImGui::DragInt("Slice Padding", &slicePadding, 1, 0, 64);
    ImGui::SameLine();
    ImGui::Checkbox("Replace Existing", &replaceOnSlice);
    ImGui::SameLine();
    if (ImGui::Button("Slice Grid")) {
        std::string error;
        if (!SliceGrid(sliceColumns, sliceRows, static_cast<uint32_t>(std::clamp(slicePadding, 0, 64)),
                       replaceOnSlice, &error)) {
            message_ = error;
        }
    }

    const ImVec2 workAvail = ImGui::GetContentRegionAvail();
    const float rightWidth = std::clamp(workAvail.x * 0.40f, 360.0f, 520.0f);
    const float canvasWidth = std::max(240.0f, workAvail.x - rightWidth - ImGui::GetStyle().ItemSpacing.x);
    DrawCanvas(renderer, ImVec2(canvasWidth, workAvail.y), selectedFoliageGroupId, onAssign, onSaved);
    ImGui::SameLine();
    ImGui::BeginChild("##AtlasRightPanel", ImVec2(rightWidth, workAvail.y), true);
    ImGui::SeparatorText("Regions");
    ImGui::BeginChild("##AtlasRegionList", ImVec2(0.0f, 108.0f), true);
    for (std::size_t i = 0; i < atlas_->regions.size(); ++i) {
        const auto& region = atlas_->regions[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string label = region.id + (region.enabled ? "" : " (disabled)") +
            "  w=" + std::to_string(region.weight) + "  " +
            std::to_string(static_cast<int>(std::lround(region.width * 100.0))) + "x" +
            std::to_string(static_cast<int>(std::lround(region.height * 100.0)));
        if (ImGui::Selectable(label.c_str(), static_cast<int>(i) == selected_)) SelectRegion(static_cast<int>(i));
        ImGui::PopID();
    }
    ImGui::EndChild();
    DrawRegionDetails();
    DrawRegionPreview(renderer, ImVec2(0.0f, 168.0f));
    DrawDiagnostics();
    ImGui::EndChild();
    ImGui::End();
}

} // namespace Crescendo
