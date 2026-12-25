#pragma once
// Every control of the face, in one table. The HD Face Control board, the muscle map, the sliders, the viewport, the command
// bridge ("face.rig") and the agent all move the face through these controls, so what one of them can do the others can too.
// L and R are the character's sides: L is on the right of the screen when the character looks at you.
#include "AnatomyController.hpp"

#include <string>
#include <vector>

namespace fb {

struct FaceControl {
    const char* id;          // "mouth.smile.L"
    const char* label;       // "Smile"
    const char* group;       // Brow, Eyes, Nose, Cheeks, Mouth, Lips, Jaw, Tongue, Neck, Ears, Head
    char side;               // 'L', 'R', or 'C' in the middle
    float lo, hi;
    const char* what;        // what it does at its high (and low) end
    enum Kind { Facs, Rig, Au, Field } kind;
    int k;                   // Facs / Au: channel, Rig: RigX
    float ExpressionParams::* field;
    const char* unit;        // "" or "deg"
};
const std::vector<FaceControl>& faceControls();
int faceControlIndex(const std::string& id);              // case-insensitive, -1 unknown; "mouth.smile" finds its L side
int faceControlMirror(int c);                             // the same control on the other side (itself in the middle)
float faceControlGet(const ExpressionParams& ex, int c);
void faceControlSet(ExpressionParams& ex, int c, float v, bool symmetric);   // clamps; symmetric also sets the mirror
void faceControlsReset(ExpressionParams& ex);             // everything in the table to rest (head pose included)

// names of the extra channels in project files ("rigx")
extern const char* const kRigXName[kRxCount];

// ---- wrinkles: 13 regions; each follows the expression (wrinkleAuto) and can be held by hand (ExpressionParams::wrinkle) ----
struct WrinkleRegion { const char* id; const char* label; const char* from; };
extern const WrinkleRegion kWrinkleRegion[kWrinkleRegions];
int wrinkleRegionIndex(const std::string& id);
void wrinkleAmounts(const ExpressionParams& ex, float out[kWrinkleRegions]);   // what is shown, 0..1.2

}  // namespace fb
