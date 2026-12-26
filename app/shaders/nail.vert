#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec3 aUv;   // across [-1, 1], along (0 cuticle, 1 finger tip, 2 end of the free edge), 1 = toe
uniform mat4 uModel, uView, uProj;
uniform vec3 uCamPos;
uniform int uHideToes;
out vec3 vPos, vNrm, vToCam, vUv;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vPos = wp.xyz;
    vNrm = aNrm;
    vToCam = uCamPos - wp.xyz;
    vUv = aUv;
    gl_Position = (uHideToes == 1 && aUv.z > 0.5) ? vec4(0.0, 0.0, 2.0, 1.0) : uProj * (uView * wp);
}
