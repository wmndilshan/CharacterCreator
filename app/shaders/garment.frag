#version 330 core
// Physically inspired fabric shader matching clo3d CharacterShaders + Intel HD 2000 efficiency:
//   - Woven/knit/denim twill structure with warp/weft yarn slub mottling (moiré-free via fwidth fade)
//   - Screen-space derivative micro-normal weave bump mapping
//   - Pattern generator (solid, stripes, check, heather marl)
//   - Screen-space fold cavity darkening + body-contact AO from vClearance + inner-lining backface contrast
//   - Charlie-like grazing fibre sheen + GGX microfacet specular + ACES filmic tone curve
in vec3 vWorldPos;
in vec3 vNrm;
in vec2 vUv;
in vec3 vToCam;
in float vStrain;
in float vClearance;
in float vFoldAO;

uniform int uStrainView;
out vec4 FragColor;

uniform vec3 uColor;      // sRGB
uniform vec4 uFabric;     // x roughness, y sheen, z weave strength, w weave repeat (mm)
uniform int uWeave;       // 0 none, 1 knit, 2 3/1 denim twill, 3 plain, 4 satin, 5 herringbone, 6 rib, 7 leather, 8 mesh
uniform float uMetalFabric;   // metal thread or foil; keeps weave and print
uniform float uOpacity;
uniform float uRelief;        // height of the threads, 1 = as woven
uniform float uGrainRad;      // threads turned against the pattern piece
uniform float uMetallic;
uniform float uFoldShading;
uniform int uClothPattern;    // 0 solid, 1 stripes, 2 check, 3 heather
uniform vec3 uPatternColor;   // sRGB
uniform float uPatternScaleM; // metres
uniform float uPatternAngleRad;
uniform int uSareeMode;
uniform int uSareeFamily;
uniform vec3 uSareeBody, uSareeSecondary, uSareeBorder, uSareePallu, uSareeZari;
uniform vec4 uSareeLayout, uSareeWidths, uSareeMotif, uSareeOptions;
uniform vec3 uKeyDir, uKeyColor, uFillDir, uFillColor, uRimDir, uRimColor;
uniform float uAmbientStrength;

const float PI = 3.14159265359;

#include "cc_lighting.glsl"

vec3 ACESFilm(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
float hash21(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float valueNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1.0, 0.0)), f.x),
               mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float aaStep(float edge, float x) { float w = fwidth(x) * 0.8 + 1e-5; return smoothstep(edge - w, edge + w, x); }
float aaBand(float x, float a, float b) { return aaStep(a, x) * (1.0 - aaStep(b, x)); }
vec3 srgbToLinear(vec3 c) { return pow(clamp(c, 0.0, 1.0), vec3(2.2)); }
float shapeFlower(vec2 q) { float a = atan(q.y, q.x); return 1.0 - aaStep(0.30 + 0.17 * cos(5.0 * a), length(q)); }
float shapeDiamond(vec2 q, float r) { return 1.0 - aaStep(r, abs(q.x) + abs(q.y)); }
float shapeDot(vec2 q, float r) { return 1.0 - aaStep(r, length(q)); }
float shapeRing(vec2 q, float r, float w) { return aaBand(length(q), r - w, r + w); }
float shapeMango(vec2 q) { vec2 c = q - vec2(0.0, -0.08); float r = length(c); float a = atan(c.x, -c.y); return 1.0 - aaStep(0.26 * (0.55 + 0.45 * cos(0.5 * a)), r); }
vec2 motifCell(vec2 uv, float spacing, float scale, int symmetry, out vec2 cell) {
    vec2 g = uv / spacing;
    cell = floor(g);
    if (symmetry == 2 && mod(cell.x, 2.0) > 0.5) { g.y += 0.5; cell = floor(g); }
    vec2 q = (fract(g) - 0.5) * spacing / max(scale, 1e-4);
    if (symmetry == 1) q.x = abs(q.x);
    return q;
}
vec3 sareeSurface(vec2 uv, out float zari) {
    float L = uSareeLayout.x, W = uSareeLayout.y, palluU = uSareeLayout.z;
    float bw = uSareeWidths.x, iw = uSareeWidths.y, ig = uSareeWidths.z, endB = uSareeWidths.w;
    float scale = uSareeMotif.x, spacing = uSareeMotif.y, zs = uSareeMotif.z, seed = uSareeMotif.w;
    int palluDesign = int(uSareeOptions.x + 0.5), sym = int(uSareeOptions.y + 0.5);
    bool showB = uSareeOptions.z > 0.5, showM = uSareeOptions.w > 0.5;
    vec3 body = srgbToLinear(uSareeBody), sec = srgbToLinear(uSareeSecondary), bord = srgbToLinear(uSareeBorder);
    vec3 pal = srgbToLinear(uSareePallu), zc = srgbToLinear(uSareeZari) * 0.55;
    float u = uv.x, v = uv.y;
    float topVisible = aaStep(uSareeLayout.w, u);
    float dEdge = mix(v, min(v, W - v), topVisible);
    float inPallu = aaStep(palluU, u);
    vec3 c = body;
    zari = 0.0;
    vec2 cell;
    if (uSareeFamily == 4) c = mix(body, sec, smoothstep(0.0, L, u));
    if (showM) {
        if (uSareeFamily == 0) {
            vec2 q = motifCell(uv, spacing * 1.6, scale * 0.5, sym, cell);
            float m = shapeDiamond(q, 0.35) * step(0.35, hash21(cell + seed));
            zari = max(zari, m);
        } else if (uSareeFamily == 1) {
            vec2 q = motifCell(uv, spacing, scale, sym, cell);
            float h = hash21(cell + seed * 0.37);
            float m = h > 0.5 ? shapeFlower(q) : shapeMango(q);
            c = mix(c, sec, m);
            zari = max(zari, shapeDot(q, 0.07) * m);
        } else if (uSareeFamily == 2) {
            vec2 g = uv / spacing;
            float d = min(abs(fract(g.x + g.y) - 0.5), abs(fract(g.x - g.y) - 0.5));
            float line = 1.0 - aaStep(0.06, d);
            vec2 q = motifCell(uv, spacing, scale, sym, cell);
            c = mix(c, sec, max(line, shapeDiamond(q, 0.18)));
        } else if (uSareeFamily == 4) {
            vec2 q = motifCell(uv, spacing, scale, 0, cell);
            float h = hash21(cell + seed * 0.71);
            float m = shapeRing(q + vec2(h - 0.5, fract(h * 7.0) - 0.5) * 0.4, 0.28 + 0.12 * h, 0.04) * step(0.3, h);
            c = mix(c, mix(sec, body * 0.4, 0.5), m);
        }
    }
    if (inPallu > 0.0) {
        vec3 pc = (uSareeFamily == 4) ? mix(pal, sec, smoothstep(palluU, L, u)) : pal;
        float pz = 0.0;
        float pu = u - palluU;
        if (showM) {
            if (palluDesign == 1) {
                float t = fract(pu / (spacing * 0.8));
                pz = aaBand(t, 0.10, 0.22) + aaBand(t, 0.30, 0.34);
            } else if (palluDesign == 2) {
                vec2 q = motifCell(vec2(pu, v), spacing * 0.7, scale * 0.8, 1, cell);
                pz = shapeDiamond(q, 0.42) * (1.0 - shapeDiamond(q, 0.25));
            } else {
                vec2 q = motifCell(vec2(pu, v), spacing * 1.4, scale * 2.0, sym, cell);
                pz = uSareeFamily == 1 ? shapeFlower(q) : max(shapeMango(q), shapeRing(q, 0.42, 0.03));
            }
        }
        float endBand = aaStep(L - endB, u);
        float endMotif = aaBand(fract((L - u) / (endB * 0.25)), 0.2, 0.8) * shapeDiamond(vec2(fract(v / (endB * 0.5)) - 0.5, 0.0), 0.3);
        pz = max(pz, endBand * (0.55 + 0.45 * endMotif));
        c = mix(c, pc, inPallu);
        if (uSareeFamily == 1 || uSareeFamily == 4) c = mix(c, sec, pz * inPallu * 0.8);
        else zari = max(zari, pz * inPallu);
    }
    if (showB) {
        float inBorder = 1.0 - aaStep(bw, dEdge);
        float t = dEdge / max(bw, 1e-4);
        float bz = 0.0;
        if (uSareeFamily == 0) {
            float tri = abs(fract(u / (bw * 0.6)) - 0.5) * 2.0;
            bz = aaBand(t, 0.30 + 0.30 * tri, 0.70) + aaBand(t, 0.78, 0.84) + aaBand(t, 0.90, 0.95);
        } else if (uSareeFamily == 1) {
            vec2 q = vec2(fract(u / (bw * 0.9)) - 0.5, t - 0.5) * vec2(bw * 0.9 / (bw * 0.6), 1.0 / 0.6);
            float m = shapeFlower(q);
            bz = aaBand(t, 0.86, 0.92);
            c = mix(c, mix(bord, sec, m), inBorder);
        } else if (uSareeFamily == 2) {
            float ch = abs(fract(u / (bw * 0.5) + t) - 0.5);
            bz = aaBand(ch, 0.0, 0.12) * aaBand(t, 0.15, 0.85);
        } else if (uSareeFamily == 3) {
            bz = aaBand(t, 0.78, 0.88);
        } else {
            float st = aaBand(t, 0.0, 0.35) + aaBand(t, 0.55, 0.65);
            c = mix(c, mix(bord, sec, aaBand(t, 0.55, 0.65)), inBorder * st);
            bz = 0.0;
        }
        if (uSareeFamily != 1 && uSareeFamily != 4) c = mix(c, bord, inBorder);
        zari = max(zari, bz * inBorder);
        if (iw > 0.0) zari = max(zari, aaBand(dEdge, bw + ig, bw + ig + iw));
    }
    zari = clamp(zari * zs, 0.0, 1.0);
    return mix(c, zc, zari);
}

// Size of a pixel on the cloth, from the distance and the smooth normal. The derivative of the pattern coordinates jumps from
// triangle to triangle (each is stretched its own way), and the threads then faded in patches.
float gPixelM = 0.001;

// Returns height [0..1] for micro-normal bump & modulates albedo for authentic yarn/weave contrast
vec3 evalWeaveAlbedo(vec3 albedo, vec2 uvM, out float hgt, out float detailMask) {
    hgt = 0.5;
    detailMask = 0.0;
    if (uWeave == 0 || uFabric.z <= 1e-4) return albedo;
    vec2 p = uvM * (1000.0 / max(uFabric.w, 0.2));
    float fw = gPixelM * 1000.0 / max(uFabric.w, 0.2);   // repeats per pixel
    detailMask = (1.0 - smoothstep(0.14, 0.42, fw)) * clamp(uFabric.z, 0.0, 1.0);
    float s = uFabric.z;
    if (uWeave == 1) { // Knit: interlocking vertical wales + subtle heather
        float wale = 0.5 + 0.5 * cos(2.0 * PI * p.x);
        float course = 0.5 + 0.5 * cos(2.0 * PI * p.y * 1.45);
        hgt = mix(0.5, 0.65 * wale + 0.35 * course, detailMask);
        float slub = valueNoise(vec2(uvM.x * 160.0, uvM.y * 50.0));
        return albedo * (1.0 - 0.32 * detailMask * wale + 0.08 * s * (slub - 0.5));
    } else if (uWeave == 2) { // 3/1 Denim twill: diagonal ridges + undyed weft threads + yarn slub
        float ridge = 0.5 + 0.5 * cos(2.0 * PI * (p.x + p.y) * 0.55);
        float weft = smoothstep(0.55, 0.98, ridge) * detailMask;
        hgt = mix(0.5, ridge, detailMask);
        vec3 weftCol = vec3(0.56, 0.57, 0.61);
        vec3 a = mix(albedo, weftCol, 0.42 * weft);
        float slub = valueNoise(vec2(uvM.x * 140.0, uvM.y * 10.0)) * 0.65 + valueNoise(vec2(uvM.x * 380.0, uvM.y * 28.0)) * 0.35;
        return a * (1.0 + 0.38 * s * (slub - 0.5));
#ifdef FABRIC_SPECIAL   // a program of its own: these cost plain cloth a quarter of the frame rate on small GPUs
    } else if (uWeave == 4) { // Satin: long floats, a fine line across them, no visible crossing
        float line = 0.5 + 0.5 * cos(2.0 * PI * p.x), tie = smoothstep(0.86, 1.0, 0.5 + 0.5 * cos(2.0 * PI * (p.y * 0.2 + floor(p.x) * 0.4)));
        hgt = mix(0.5, 0.5 + 0.35 * line - 0.3 * tie, detailMask);
        return albedo * (1.0 + s * 0.10 * (valueNoise(vec2(uvM.x * 420.0, uvM.y * 9.0)) - 0.5) - 0.18 * detailMask * tie);
    } else if (uWeave == 5) { // Herringbone: twill that turns back every half repeat
        float zz = abs(fract(p.x) - 0.5) * 2.0;
        float r = 0.5 + 0.5 * cos(2.0 * PI * (p.y * 3.0 + zz * 1.5));
        hgt = mix(0.5, r, detailMask);
        return mix(albedo, albedo * 0.45 + vec3(0.03), 0.75 * detailMask * smoothstep(0.35, 0.75, r)) * (1.0 + 0.16 * s * (valueNoise(uvM * 260.0) - 0.5));
    } else if (uWeave == 6) { // Rib / corduroy: rounded cords with a deep groove
        float x = abs(fract(p.x) - 0.5) * 2.0, cord = sqrt(max(0.0, 1.0 - x * x));
        hgt = mix(0.5, cord, detailMask);
        return albedo * (1.0 - detailMask * 0.62 * (1.0 - cord)) * (1.0 + 0.10 * s * (valueNoise(vec2(uvM.x * 900.0, uvM.y * 220.0)) - 0.5));
    } else if (uWeave == 7) { // Leather: irregular cells
        vec2 g = floor(p), f = fract(p);
        float d1 = 9.0, d2 = 9.0;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            vec2 o = vec2(x, y), c = o + vec2(hash21(g + o), hash21(g + o + 31.7)) - f;
            float d = dot(c, c);
            if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
        }
        float edge = smoothstep(0.02, 0.30, sqrt(d2) - sqrt(d1));
        hgt = mix(0.5, edge, detailMask);
        return albedo * (1.0 - 0.45 * detailMask * (1.0 - edge)) * (1.0 + 0.22 * s * (valueNoise(uvM * 38.0) - 0.5));
    } else if (uWeave == 8) { // Net: the holes are cut in main()
        vec2 q = abs(fract(p) - 0.5) * 2.0;
        float th = max(q.x, q.y);
        hgt = mix(0.5, th, detailMask);
        return albedo * (1.0 - 0.3 * detailMask * (1.0 - th));
#endif
    } else { // Plain weave: crisp warp/weft over-under
        float c = cos(2.0 * PI * p.x) * cos(2.0 * PI * p.y);
        hgt = mix(0.5, 0.5 + 0.5 * c, detailMask);
        return albedo * (1.0 - 0.28 * detailMask * (0.5 + 0.5 * c));
    }
}

#ifdef FABRIC_SPECIAL
// one thread system of a flannel plaid: broad band of the cloth colour, broad band of the second one, thin lines in both
vec3 plaidThread(float t, vec3 a, vec3 b) {
    float f = fract(t);
    vec3 c = mix(b, a, aaBand(f, 0.0, 0.40));
    c = mix(c, b, 0.85 * (aaBand(f, 0.07, 0.10) + aaBand(f, 0.30, 0.33)));
    c = mix(c, a, 0.85 * (aaBand(f, 0.53, 0.56) + aaBand(f, 0.84, 0.87)));
    return mix(c, vec3(0.62, 0.58, 0.60), 0.75 * aaBand(f, 0.192, 0.208) + 0.55 * aaBand(f, 0.692, 0.708));
}
#endif

void main() {
    vec3 V = normalize(vToCam);
    vec3 geomN = normalize(vNrm);
    bool frontFace = dot(geomN, V) >= 0.0;
    // The smooth normal and the triangle disagree along folds and outlines. Only cloth that clearly faces away shows its
    // inside; the rest keeps its outer side, with the normal turned just far enough to face the camera (no black cracks).
    float facing = dot(geomN, V);
    frontFace = frontFace || facing > -0.25;
    vec3 N = frontFace ? (facing < 0.05 ? normalize(geomN + V * (0.05 - facing)) : geomN) : -geomN;

    vec3 albedo = srgbToLinear(uColor);
    float zari = 0.0;
    if (uSareeMode == 1 && uStrainView == 0) albedo = sareeSurface(vUv, zari);
    if (uMetallic < 0.5 && uSareeMode == 0) albedo *= mix(1.0, 0.65, smoothstep(0.42, 0.92, dot(albedo, vec3(0.333))));
    if (!frontFace && uMetallic < 0.5) albedo *= (uSareeMode == 1 ? 0.82 : 0.56); // softer inside saree folds, strong sleeve/skirt lining

    if (uStrainView == 1) {
        float s = clamp(vStrain, 0.0, 0.2);
        vec3 c = s < 0.05 ? mix(vec3(0.10, 0.25, 0.90), vec3(0.15, 0.80, 0.30), s / 0.05)
               : s < 0.10 ? mix(vec3(0.15, 0.80, 0.30), vec3(0.95, 0.85, 0.15), (s - 0.05) / 0.05)
                          : mix(vec3(0.95, 0.85, 0.15), vec3(0.90, 0.10, 0.10), (s - 0.10) / 0.10);
        albedo = pow(c, vec3(2.2));
    } else if (uMetallic < 0.5) {
        float ca = cos(uPatternAngleRad), sa = sin(uPatternAngleRad);
        vec2 pr = vec2(ca * vUv.x - sa * vUv.y, sa * vUv.x + ca * vUv.y);
        if (uClothPattern == 1 && uSareeMode == 0) { // crisp woven stripes
            float period = max(uPatternScaleM, 0.004);
            float m = aaBand(fract(pr.x / period), 0.0, 0.32);
            albedo = mix(albedo, srgbToLinear(uPatternColor), m);
        } else if (uClothPattern == 2 && uSareeMode == 0) { // tartan / gingham check
            float period = max(uPatternScaleM, 0.004);
            float mx = aaBand(fract(pr.x / period), 0.0, 0.30);
            float my = aaBand(fract(pr.y / period), 0.0, 0.30);
            vec3 pc = srgbToLinear(uPatternColor);
            albedo = mix(albedo, mix(albedo, pc, 0.58), max(mx, my));
#ifdef FABRIC_SPECIAL
        } else if (uClothPattern == 4 && uSareeMode == 0) { // dots, every second row shifted
            vec2 g = pr / max(uPatternScaleM, 0.004);
            g.x += 0.5 * mod(floor(g.y), 2.0);
            albedo = mix(albedo, srgbToLinear(uPatternColor), 1.0 - aaStep(0.24, length(fract(g) - 0.5)));
        } else if (uClothPattern == 5 && uSareeMode == 0) { // plaid: dyed threads both ways, crossing in a 2/2 twill
            vec2 g = pr / max(uPatternScaleM, 0.004);
            vec3 other = srgbToLinear(uPatternColor), warp = plaidThread(g.x, albedo, other), weft = plaidThread(g.y, albedo, other);
            float tw = (pr.x + pr.y) / 0.0016, near = 1.0 - smoothstep(0.25, 0.7, fwidth(tw));
            albedo = mix(warp, weft, mix(0.5, smoothstep(0.35, 0.65, abs(fract(tw) * 2.0 - 1.0)), near));
#endif
        } else if (uClothPattern == 3 && uSareeMode == 0) { // marled heather
            float h = valueNoise(vUv * (120.0 / max(uPatternScaleM * 40.0, 0.3)));
            albedo = mix(albedo, srgbToLinear(uPatternColor), 0.28 * h);
        }
        float wHgt = 0.5, dMask = 0.0;
        gPixelM = max(length(dFdx(V)), length(dFdy(V))) * length(vToCam) / max(abs(dot(N, V)), 0.22);
        float cg = cos(uGrainRad), sg = sin(uGrainRad);
        vec2 wuv = vec2(cg * vUv.x - sg * vUv.y, sg * vUv.x + cg * vUv.y);
        albedo = evalWeaveAlbedo(albedo, wuv, wHgt, dMask);
#ifdef FABRIC_SPECIAL
        if (uWeave == 8) {   // from far away the holes are too small to cut: the cloth gets sheer instead
            vec2 np = wuv * (1000.0 / max(uFabric.w, 0.2)), q = abs(fract(np) - 0.5) * 2.0;
            float hole = 1.0 - smoothstep(0.62, 0.72, max(q.x, q.y)), fine = 1.0 - smoothstep(0.25, 0.6, max(fwidth(np.x), fwidth(np.y)));
            if (hole * fine > 0.5) discard;
            if (fine <= 0.5 && fract(dot(floor(gl_FragCoord.xy), vec2(0.5, 0.25))) < 0.4) discard;
        }
#endif
        if (dMask > 0.02 && dot(N, V) > 0.12) {
            // Derivative tangent-free bump from weave height (guarded against grazing det singularities)
            vec3 dPdx = dFdx(vWorldPos), dPdy = dFdy(vWorldPos);
            float dHdx = dFdx(wHgt), dHdy = dFdy(wHgt);
            vec3 r1 = cross(dPdy, N), r2 = cross(N, dPdx);
            float det = dot(dPdx, r1);
            if (abs(det) > 1e-5) {
                vec3 surfGrad = sign(det) * (dHdx * r1 + dHdy * r2) / abs(det);
                float sgL = length(surfGrad);
                if (sgL > 2.5) surfGrad *= (2.5 / sgL);
                float nFade = smoothstep(0.12, 0.35, dot(N, V));
                N = normalize(N - surfGrad * (0.0022 * uRelief * dMask * nFade));
            }
        }
    }

    float rough = clamp(uFabric.x, 0.28, 1.0);
    rough = mix(rough, min(rough, 0.36), zari);
    float effMetal = clamp(max(max(uMetallic, uMetalFabric), zari * 0.72), 0.0, 1.0);
    float a2 = rough * rough * rough * rough;
    float NdotV = max(dot(N, V), 1e-4);
    vec3 dirs[3] = vec3[3](normalize(uKeyDir), normalize(uFillDir), normalize(uRimDir));
    vec3 cols[3] = vec3[3](uKeyColor, uFillColor, uRimColor);
    vec3 Lo = vec3(0.0);
    vec3 Ngc = frontFace ? geomN : -geomN;
    float keyVis = ccKeyShadow(vWorldPos, Ngc, dirs[0]);   // 1.0 exactly when shadows are off
    for (int i = 0; i < 3; ++i) {
        vec3 L = dirs[i];
        float ndl = dot(N, L);
        float wrap = clamp((ndl + 0.14) / 1.14, 0.0, 1.0);
        vec3 H = normalize(L + V);
        float ndh = max(dot(N, H), 0.0);
        float d = ndh * ndh * (a2 - 1.0) + 1.0;
        float D = a2 / max(PI * d * d, 1e-6);
        float f0 = mix(0.035, 1.0, effMetal);
        float F = f0 + (1.0 - f0) * pow(1.0 - max(dot(V, H), 0.0), 5.0);
        float vis = 0.25 / max(NdotV * max(ndl, 0.0) + 0.05, 0.05);
        float spec = D * F * vis * max(ndl, 0.0) * mix(0.28 * smoothstep(0.02, 0.18, NdotV), 1.0, effMetal);
        // Soft velvety fibre sheen (attenuated at extreme silhouette/pleat-wall zero crossings)
        float fresnelFade = smoothstep(0.03, 0.28, NdotV);
        float sheen = uFabric.y * pow(1.0 - NdotV, 2.6) * fresnelFade * clamp(ndl + 0.35, 0.0, 1.0) * 0.42;
        vec3 specCol = mix(vec3(1.0), albedo, effMetal);
        vec3 sheenCol = mix(albedo, vec3(1.0), 0.18);
        Lo += (albedo / PI * wrap * (1.0 - effMetal) + specCol * spec + sheenCol * sheen) * (cols[i] * (i == 0 ? keyVis : 1.0));
    }

    float hemi = 0.5 * N.y + 0.5;
    // Smooth vertex fold concavity AO (wireframe-free drapery valleys) + body-proximity contact shadow
    float foldAO = mix(1.0, clamp(vFoldAO, 0.65, 1.0), clamp(uFoldShading, 0.0, 1.5));
    float contactAO = mix(0.93, 1.0, smoothstep(0.0, 0.014, vClearance));
    float silCav = mix(0.90, 1.0, smoothstep(0.0, 0.50, NdotV));
    float cav = foldAO * contactAO * silCav;

    vec3 ambient = mix(vec3(0.17, 0.16, 0.16), vec3(0.32, 0.34, 0.38), hemi) * albedo * uAmbientStrength * cav * mix(1.0, 2.2, effMetal);
    vec3 color = ccToneMap(ambient + Lo * cav);
    vec3 s1 = sqrt(clamp(color, 0.0, 1.0));
    FragColor = vec4((uOutputSrgb != 0) ? ccLinearToSrgb(color) : s1 * (1.135 - 0.135 * s1), mix(min(1.0, uOpacity * 1.7), uOpacity, smoothstep(0.0, 0.7, NdotV)));   // sheer cloth is denser seen edge on
}
