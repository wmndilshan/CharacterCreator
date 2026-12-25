#pragma once
// The facial muscles of Edit Facial. A muscle moves the expression channels its anatomy drives (FACS, action units, lids,
// jaw) through the controls of FaceRig.hpp; the map on the character and in the panel, its sliders, the command bridge and the agent all use this table.
// L and R are the character's sides: L is on the right of the screen when the character looks at you.
#include "FaceRig.hpp"

#include <string>
#include <vector>

namespace fb {

struct FaceMuscle {
    const char* name;
    const char* motion;              // what dragging it does
    int mirror;                      // the same muscle on the other side (itself in the middle)
};
constexpr int kFaceMuscleCount = 24;
extern const FaceMuscle kFaceMuscles[kFaceMuscleCount];
int faceMuscleIndex(const std::string& name);    // case-insensitive, -1 unknown

// the controls (FaceRig.hpp indices) a muscle drives, the main one first
const std::vector<int>& faceMuscleControls(int muscle);

// moves a muscle: up > 0 lifts / contracts it upwards, side > 0 pulls it outwards. In units of its full range.
void moveFaceMuscle(ExpressionParams& ex, int muscle, float up, float side, bool symmetric);
void resetFaceMuscle(ExpressionParams& ex, int muscle, bool symmetric);

}  // namespace fb
