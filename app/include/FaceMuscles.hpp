#pragma once
// The facial muscles of Edit Facial. A muscle moves the expression channels its anatomy drives (FACS, action units, lids,
// jaw); the map in the panel, its sliders, the command bridge and the agent all use this table.
// L and R are the character's sides: L is on the right of the screen when the character looks at you.
#include "AnatomyController.hpp"

#include <string>
#include <vector>

namespace fb {

struct FaceMuscle {
    const char* name;
    const char* motion;              // what dragging it does
    int mirror;                      // the same muscle on the other side (itself in the middle)
    float cx, cy, rx, ry;            // place on the map picture (0..1), for the plain map and the control names
};
constexpr int kFaceMuscleCount = 19;
extern const FaceMuscle kFaceMuscles[kFaceMuscleCount];
int faceMuscleIndex(const std::string& name);    // case-insensitive, -1 unknown

struct MuscleControl {
    const char* label;
    float* value;
    float lo, hi;
};
// the channels a muscle drives; with symmetry the two sides share one control (value is the L side, mirror the R side)
struct MuscleControls { std::vector<MuscleControl> own; std::vector<float*> mirror; };
MuscleControls faceMuscleControls(ExpressionParams& ex, int muscle, bool symmetric);

// moves a muscle: up > 0 lifts / contracts it upwards, side > 0 pulls it outwards. In units of its full range.
void moveFaceMuscle(ExpressionParams& ex, int muscle, float up, float side, bool symmetric);
void resetFaceMuscle(ExpressionParams& ex, int muscle, bool symmetric);

}  // namespace fb
