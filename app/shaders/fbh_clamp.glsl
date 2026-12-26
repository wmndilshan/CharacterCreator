// P11 X97: the one rendered-hair collision clamp, shared by fbh_strand_line, fbh_lock, fbh_shell and fbh_strand
// (#include). The CPU audit replica is fbh::clampRenderedPointHead in hair/include/fbhair/HairSim.hpp: keep both
// identical. Until P10 each shader carried its own copy and the CPU audit mirrored the close-up ribbon path (partial
// push, crease escapes) rather than the interactive line path the user sees.
//
// qh: point in head space (in/out), gh: the guide point it is skinned to (head space). Returns true if it moved.
// 1. body capsules (shoulders, torso), at most two passes;
// 2. union head+neck SDF volume: Newton projection along the stored normal, a second step with the normal re-sampled
//    where the first landed, radial escape if the projection went deeper, and if the point is still inside, a
//    bisection along guide -> point for the outermost clear position (the guide itself is kept clear by HairSim).
float fbhSdfAt(vec3 q, vec3 invExt, out vec3 nrm) {
    vec4 raw = texture(uHeadSdfVol, clamp((q - uHeadUnionMin) * invExt, vec3(0.0), vec3(1.0)) * uVolScale + uVolOff);
    nrm = raw.rgb * 2.0 - 1.0;
    return raw.a * uSdfSpan - uSdfBias;
}

float fbhCapsMin(vec3 q) {
    float best = 1e9;
    for (int ci = 0; ci < uBodyCapCount; ++ci) {
        vec3 ca = uBodyCapA[ci].xyz;
        vec3 ab = uBodyCapB[ci].xyz - ca;
        float tc = clamp(dot(q - ca, ab) * uBodyCapB[ci].w, 0.0, 1.0);
        best = min(best, length(q - (ca + ab * tc)) - uBodyCapA[ci].w);
    }
    return best;
}

uniform vec4 uSpineTop;   // head space; w = 1: the guides lie on the real posed body and its clothes (TorsoSurface.hpp)
uniform vec3 uSpineUp;
// The strands around a guide spread over the surface it lies on and not into it: nodeClr is how far the guide is above it.
bool fbhOnSurface(inout vec3 qh, vec3 Pg, float nodeClr) {
    if (uSpineTop.w < 0.5) return false;
    vec3 gh = (uHeadInvModel * vec4(Pg, 1.0)).xyz, a = gh - uSpineTop.xyz;
    float y = dot(a, uSpineUp);
    if (y > 0.0) return false;
    vec3 n = a - uSpineUp * y;
    n /= max(length(n), 1e-5);
    float over = dot(qh - gh, n) + max(nodeClr, 0.0) - 0.0018;
    if (over >= 0.0) return false;
    qh -= n * over;
    return true;
}

bool fbhUnionClamp(inout vec3 qh, vec3 Pg) {
    const float margin = 0.0018;
    bool moved = false;
    // Uniform-derived loop bounds keep cold fallback loops compact on Gen6 (<12 KB vs >32 KB L1 I-cache overflow)
    // while executing the exact same iteration counts (3 and 5) as the CPU audit replica.
    int n3 = uClampCounts.y;
    int n5 = uClampCounts.w;
    if (qh.y < uBodyTopY + 0.010) {
        // simultaneous (Jacobi) projection: the pushes of every penetrated capsule are summed, so a point in the valley
        // between overlapping capsules (spine, shoulder/torso) leaves along the valley instead of ping-ponging
        for (int pass = 0; pass < n3; ++pass) {
            vec3 push = vec3(0.0);
            for (int ci = 0; ci < uBodyCapCount; ++ci) {
                vec3 ca = uBodyCapA[ci].xyz;
                vec3 ab = uBodyCapB[ci].xyz - ca;
                float tc = clamp(dot(qh - ca, ab) * uBodyCapB[ci].w, 0.0, 1.0);
                vec3 dc = qh - (ca + ab * tc);
                float rm = uBodyCapA[ci].w + margin;
                float d2 = dot(dc, dc);
                if (d2 < rm * rm) {
                    float lc = sqrt(d2);
                    float cd = lc - uBodyCapA[ci].w;
                    vec3 cn = lc > 1e-6 ? (dc / lc) : vec3(0.0, 1.0, 0.0);
                    if ((ci == 1 || ci == 2) && cn.y < 0.15) cn = normalize(vec3(cn.x, max(0.25, abs(cn.y)), cn.z) + vec3(0.0, 1e-5, 0.0));
                    push += cn * (margin - cd);
                }
            }
            if (dot(push, push) == 0.0) break;
            qh += push;
            moved = true;
        }
        // still inside (the armpit rule's upward normal is not an exit under the shoulder capsules): outermost clear
        // point on the guide -> point segment
        if (moved && fbhCapsMin(qh) < -0.0005) {
            vec3 gh = (uHeadInvModel * vec4(Pg, 1.0)).xyz;
            float cg = fbhCapsMin(gh);
            if (cg > 0.0002) {
                float need = min(margin, 0.5 * cg);
                float lo = 0.0, hi = 1.0;
                for (int it = 0; it < n5; ++it) {
                    float mid = 0.5 * (lo + hi);
                    if (fbhCapsMin(mix(gh, qh, mid)) > need) lo = mid; else hi = mid;
                }
                qh = mix(gh, qh, lo);
            }
        }
    }
    vec3 invExt = uHeadUnionInvExt;
    vec3 uvw = (qh - uHeadUnionMin) * invExt;
    if (any(lessThanEqual(uvw, vec3(0.0))) || any(greaterThanEqual(uvw, vec3(1.0)))) return moved;
    vec3 n0;
    float sd = fbhSdfAt(qh, invExt, n0);
    if (sd >= margin - 0.0002) return moved;   // hysteresis: points the capsule pass left on the margin stay put
    vec3 hCenter = 0.5 * (uHeadUnionMin + uHeadUnionMax);
    vec3 rad = normalize(vec3(qh.x - hCenter.x, max(0.0, qh.y - hCenter.y) * 0.35, qh.z - hCenter.z + 0.012) + vec3(0.0, 1e-5, 0.0));
    float nl = length(n0);
    vec3 nrm = nl > 0.35 ? n0 / nl : rad;
    vec3 q1 = qh + nrm * (margin - sd);
    vec3 n1;
    float sd1 = fbhSdfAt(q1, invExt, n1);
    if (sd1 < margin && sd1 > sd) {
        float nl1 = length(n1);
        vec3 nrm1 = nl1 > 0.35 ? n1 / nl1 : nrm;
        if (dot(nrm, nrm1) < 0.2) {
            vec3 bis = normalize(nrm + nrm1 + rad * 0.25);
            vec3 qb = 0.5 * (qh + q1) + bis * (margin - min(sd, sd1) + 0.0015);
            vec3 nb;
            float sdb = fbhSdfAt(qb, invExt, nb);
            if (sdb > sd1) {
                q1 = qb; sd1 = sdb;
                float nlb = length(nb);
                if (sd1 < margin && nlb > 0.35) {
                    q1 += (nb / nlb) * (margin - sd1);
                    sd1 = fbhSdfAt(q1, invExt, n1);
                }
            }
        } else {
            q1 += nrm1 * (margin - sd1);
            sd1 = fbhSdfAt(q1, invExt, n1);
        }
    }
    if (sd1 < sd - 0.0001) {   // the projection went strictly deeper
        q1 = qh + rad * (margin - sd + 0.003);
        sd1 = fbhSdfAt(q1, invExt, n1);
    }
    if (sd1 < 0.0006) {
        // still below safe clearance (thin features or sharp rim/valley ridges): bisect back toward the guide point
        // (pushed cleanly outside first if the interpolated guide chord itself grazes the conservative volume)
        vec3 ga = (uHeadInvModel * vec4(Pg, 1.0)).xyz;
        vec3 ng;
        float sg = fbhSdfAt(ga, invExt, ng);
        if (sg < margin) {
            float nlg = length(ng);
            ga += (nlg > 0.35 ? ng / nlg : rad) * (margin + 0.0010 - sg);
            sg = fbhSdfAt(ga, invExt, ng);
        }
        vec3 dga = ga - q1;
        if (sg > 0.0004 && dot(dga, dga) < 0.001024) {
            float need = min(margin, 0.85 * sg);
            float lo = 0.0, hi = 1.0;
            for (int it = 0; it < n5; ++it) {
                float mid = 0.5 * (lo + hi);
                if (fbhSdfAt(mix(ga, q1, mid), invExt, ng) > need) lo = mid; else hi = mid;
            }
            q1 = mix(ga, q1, lo);
        } else {
            q1 += rad * (margin - sd1 + 0.001);
        }
    }
    qh = q1;
    if (qh.y < uBodyTopY + 0.010) {
        vec3 push = vec3(0.0);
        for (int ci = 0; ci < uBodyCapCount; ++ci) {
            vec3 ca = uBodyCapA[ci].xyz;
            vec3 ab = uBodyCapB[ci].xyz - ca;
            float tc = clamp(dot(qh - ca, ab) * uBodyCapB[ci].w, 0.0, 1.0);
            vec3 dc = qh - (ca + ab * tc);
            float rm = uBodyCapA[ci].w + margin;
            float d2 = dot(dc, dc);
            if (d2 < rm * rm) {
                float lc = sqrt(d2);
                float cd = lc - uBodyCapA[ci].w;
                vec3 cn = lc > 1e-6 ? (dc / lc) : vec3(0.0, 1.0, 0.0);
                if ((ci == 1 || ci == 2) && cn.y < 0.15) cn = normalize(vec3(cn.x, max(0.25, abs(cn.y)), cn.z) + vec3(0.0, 1e-5, 0.0));
                push += cn * (margin - cd);
            }
        }
        if (dot(push, push) > 0.0) {
            vec3 qp = qh + push;
            if (fbhSdfAt(qp, invExt, n1) > sd1) qh = qp;
        }
    }
    return true;
}
