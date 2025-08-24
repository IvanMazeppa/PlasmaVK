#version 460
layout(std430, binding = 0) readonly buffer Positions { vec4 pos[]; };

layout(push_constant) uniform PC {
    float size;    // half-size in clip space (for now)
    uint  offset;  // start index (use 0 for now)
} pc;

layout(location=0) out vec2 vUV;

void main(){
    uint id = gl_InstanceIndex + pc.offset;
    vec2 c = pos[id].xy;

    // triangle strip: 0..3 => (-1,-1),(1,-1),(-1,1),(1,1)
    vec2 corner = vec2((gl_VertexIndex & 1) != 0 ? 1.0 : -1.0,
    (gl_VertexIndex & 2) != 0 ? 1.0 : -1.0);

    vec2 p = c + corner * pc.size;
    gl_Position = vec4(p, 0.0, 1.0);

    vUV = corner * 0.5 + 0.5; // 0..1
}
