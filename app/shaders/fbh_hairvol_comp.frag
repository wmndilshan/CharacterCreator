#version 330 core
// composite the low-resolution hair-mass volume (premultiplied RGBA) over the frame
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uVolTex;
uniform sampler2D uVolDepth;   // window depth of the first dense sample (1 = empty)
void main() {
    vec4 c = texture(uVolTex, vUV);
    if (c.a < 0.004) discard;
    // nearest-of-2x2 depth: hair in front of the body keeps its soft low-res edge, hair behind it is fully hidden
    ivec2 sz = textureSize(uVolDepth, 0);
    vec2 t = vUV * vec2(sz) - 0.5;
    ivec2 i0 = clamp(ivec2(floor(t)), ivec2(0), sz - 1), i1 = clamp(i0 + 1, ivec2(0), sz - 1);
    float d = min(min(texelFetch(uVolDepth, i0, 0).r, texelFetch(uVolDepth, ivec2(i1.x, i0.y), 0).r),
                  min(texelFetch(uVolDepth, ivec2(i0.x, i1.y), 0).r, texelFetch(uVolDepth, i1, 0).r));
    gl_FragDepth = d;
    FragColor = c;
}
