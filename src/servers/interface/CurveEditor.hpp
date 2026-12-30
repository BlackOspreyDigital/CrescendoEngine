#pragma once

#include <imgui.h>

#include <cstddef>
#include <string>
#include <vector>

#include <glm/vec2.hpp>

namespace Crescendo {

// Reusable normalized [0,1] x [0,1] piecewise-linear curve editor UI/helpers.
// Independent of Grove so animation, Flux and other authoring tools can reuse it.
enum class CurvePreset {
    Constant,
    Linear,
    EaseIn,
    EaseOut,
    Bell,
};

const char* CurvePresetName(CurvePreset preset);

bool ValidateCurve(const std::vector<glm::dvec2>& points, std::string* error = nullptr);
double EvaluateCurve(const std::vector<glm::dvec2>& points, double t);
bool AddCurvePoint(std::vector<glm::dvec2>& points, double x, double y, std::size_t maxPoints = 32);
bool RemoveCurvePoint(std::vector<glm::dvec2>& points, int index);
bool MoveCurvePoint(std::vector<glm::dvec2>& points, int index, double x, double y);
void ApplyCurvePreset(std::vector<glm::dvec2>& points, CurvePreset preset, double constantValue = 1.0, double endValue = 1.0);

struct CurveEditorState {
    int dragPoint = -1;
    int selectedPoint = -1;
};

struct CurveEditorOptions {
    ImVec2 size{240.0f, 112.0f};
    std::size_t maxPoints = 32;
    bool showPresets = true;
    bool showNumeric = true;
    bool showHint = true;
};

// Returns true when points were edited this frame. Undo/redo ownership stays
// with the caller so the component can be embedded in different editors.
bool DrawCurveEditor(const char* id, std::vector<glm::dvec2>& points, CurveEditorState& state,
                     const CurveEditorOptions& options = {});

} // namespace Crescendo
