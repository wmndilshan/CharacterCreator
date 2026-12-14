#version 330 core
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uTex;
uniform int uUseTex;
uniform vec4 uColor;
uniform float uAlpha;
uniform float uSplitX;   // < 0: blend everywhere; otherwise photo is shown only where vUV.x < uSplitX
void main() {
    if (uUseTex == 1) {
        if (uSplitX >= 0.0 && vUV.x > uSplitX) discard;
        vec3 c = texture(uTex, vUV).rgb;
        FragColor = vec4(c, (uSplitX >= 0.0) ? 1.0 : uAlpha);
    } else {
        FragColor = uColor;
    }
}
