// Scene-wide character lighting (cc::rendering::RenderFeatures), shared by the head, eyes, body skin and garments.
//
// 1. Key-light shadow: a directional shadow map with PCSS. Penumbra width in the map follows the blocker-to-receiver
//    distance times the light's angular size (uShadowLightSize = tan of its half angle), so contact shadows (eyelid on
//    eyeball, nose on lip) stay sharp and distant ones (chin on chest) soften, as under a real softbox.
// 2. Skin diffusion: the pre-integrated sphere LUT (Penner & Borshukov 2011) built on the CPU from the d'Eon & Luebke
//    six-Gaussian diffusion profile, indexed by N.L and the surface curvature in 1/mm.
// uShadowOn == 0 and uSkinModel == 0 leave every caller on its original (baseline) expression.
uniform int uShadowOn;
uniform sampler2DShadow uShadowMap;
uniform sampler2D uShadowDepth;
uniform mat4 uShadowVP;
uniform float uShadowTexel;        // metres per shadow texel
uniform float uShadowDepthRange;   // metres spanned by light-space depth 0..1
uniform float uShadowLightSize;
uniform float uShadowStrength;
uniform float uShadowMaxPenumbra;  // texels: kernel ceiling
uniform float uShadowMaxPenumbraMm; // widest penumbra radius in world space (mm)
uniform float uShadowRes;
uniform int uSkinModel;
uniform sampler2D uSkinLut;
uniform float uSkinLutMaxCurv;     // 1/mm at the LUT's top row
uniform float uPenumbraScatter;
uniform int uOutputSrgb;           // 1 = exact sRGB OETF in every character shader; 0 = each shader's legacy curve

// exact IEC 61966-2-1 sRGB encoding of tone-mapped linear colour. The legacy curves (pow 1/2.2 in face_pbr, a sqrt
// polynomial in body/garment, a sqrt mix in the eye) disagree by up to 3/255 in deep shadow, which showed at the
// face/neck weld once the chin cast a shadow on the neck.
vec3 ccLinearToSrgb(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

const vec2 kCcPoisson[16] = vec2[16](
    vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725), vec2(-0.09418410, -0.92938870), vec2(0.34495938, 0.29387760),
    vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464), vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379),
    vec2(0.44323325, -0.97511554), vec2(0.53742981, -0.47373420), vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
    vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590), vec2(0.19984126, 0.78641367), vec2(0.14383161, -0.14100790));

// interleaved gradient noise (Jimenez 2014): rotates the disc per pixel, so 16 taps read as smooth grain, not bands
float ccIGN(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

// visibility of the key light at world point P with geometric normal Ng (1 = lit)
float ccKeyShadow(vec3 P, vec3 Ng, vec3 L) {
    if (uShadowOn == 0) return 1.0;
    float ndl = clamp(dot(Ng, L), 0.0, 1.0);
    // normal offset: 1 texel facing the light, 3 at grazing angles where acne starts
    vec3 Po = P + Ng * (uShadowTexel * (1.0 + 2.0 * (1.0 - ndl)));
    vec4 c = uShadowVP * vec4(Po, 1.0);
    vec3 s = c.xyz / c.w * 0.5 + 0.5;
    if (s.x <= 0.0 || s.y <= 0.0 || s.x >= 1.0 || s.y >= 1.0 || s.z >= 1.0) return 1.0;
    float a = ccIGN(gl_FragCoord.xy) * 6.2831853;
    mat2 R = mat2(cos(a), sin(a), -sin(a), cos(a));
    float texel = 1.0 / uShadowRes;
    // widest penumbra in world space (the map's texels shrink with a close-up framing, so a texel cap would make the
    // same shadow sharper in a close-up than in a wide shot), bounded by the 16-tap kernel's texel ceiling
    float maxPen = clamp(uShadowMaxPenumbraMm * 0.001 / max(uShadowTexel, 1e-6), 1.0, max(uShadowMaxPenumbra, 1.0));
    // blocker search over the widest penumbra allowed
    float searchR = 0.5 * maxPen * texel;
    float blk = 0.0, nb = 0.0;
    for (int i = 0; i < 16; ++i) {
        float d = texture(uShadowDepth, s.xy + R * kCcPoisson[i] * searchR).r;
        if (d < s.z) { blk += d; nb += 1.0; }
    }
    if (nb < 0.5) return 1.0;
    blk /= nb;
    float dz = max(s.z - blk, 0.0) * uShadowDepthRange;                          // metres, receiver to blocker
    float pen = clamp(dz * uShadowLightSize / max(uShadowTexel, 1e-6), 1.0, maxPen);
    float vis = 0.0;
    for (int i = 0; i < 16; ++i) vis += texture(uShadowMap, vec3(s.xy + R * kCcPoisson[i] * (pen * texel), s.z));
    return mix(1.0, vis * (1.0 / 16.0), uShadowStrength);
}

// pre-integrated diffuse transfer for raw N.L and curvature (1/mm); replaces max(N.L, 0) for skin
vec3 ccSkinDiffuse(float ndlRaw, float curvPerMm) {
    vec2 uv = vec2(clamp(ndlRaw * 0.5 + 0.5, 0.0, 1.0), clamp(curvPerMm / max(uSkinLutMaxCurv, 1e-4), 0.0, 1.0));
    return texture(uSkinLut, uv).rgb;
}

// shadow penumbra on skin: red light's mean free path is several times green's and blue's, so partial shadow keeps more
// red. A per-channel exponent < 1 (1 and 0 stay fixed) approximates Penner's penumbra scattering; 0 = grey penumbra.
vec3 ccPenumbraRGB(float vis) {
    float k = uPenumbraScatter;
    return pow(vec3(clamp(vis, 0.0, 1.0)), vec3(1.0 / (1.0 + 0.50 * k), 1.0 / (1.0 + 0.15 * k), 1.0 / (1.0 + 0.05 * k)));
}

// surface curvature (1/mm) from screen-space derivatives of the interpolated geometric normal and position.
// Call in uniform control flow (derivatives).
float ccCurvatureFromDerivatives(vec3 Ng, vec3 P) {
    float dn = length(fwidth(Ng));
    float dp = length(fwidth(P));
    return clamp(dn / max(dp, 1e-6) * 0.001, 0.0, 1.0);
}
