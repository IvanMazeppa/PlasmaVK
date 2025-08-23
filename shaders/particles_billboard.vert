#version 460
layout(location=0) out vec2 vUV;

layout(std430, binding=0) readonly buffer Particles { vec4 pos[]; }; // only positions if you split
layout(push_constant) uniform PC { mat4 viewProj; float size; } pc;

// Generate a 2x2 quad in VS (no vertex buffer):
const vec2 corners[4] = vec2[4](vec2(-1,-1), vec2(1,-1), vec2(-1,1), vec2(1,1));
layout(location=0) out flat uint vIndex;

void main(){
    uint quad = gl_VertexIndex / 4u;
    uint corner = gl_VertexIndex % 4u;

    vec3 wpos = pos[quad].xyz;
    vec2 c = corners[corner];

    // camera-facing in view space
    vec4 vp = pc.viewProj * vec4(wpos,1.0);
    // approximate: expand in NDC, let frag kill corners with circle
    vUV = c;
    gl_Position = vp + vec4(c * pc.size * vp.w, 0.0, 0.0);
}
