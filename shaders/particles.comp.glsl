#version 460
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Positions { vec4 pos[]; };   // xy = position, zw unused
layout(std430, binding = 1) buffer Velocities { vec4 vel[]; };  // xy = velocity

layout(push_constant) uniform PC {
    float dt;
    uint  count;
} pc;

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.count) return;

    vec2 p = pos[i].xy;
    vec2 v = vel[i].xy;

    // simple motion + light damping; wrap in [-1,1]
    p += v * pc.dt;
    v *= 0.999;
    p = mod(p + 1.0, 2.0) - 1.0;

    pos[i] = vec4(p, 0.0, 1.0);
    vel[i] = vec4(v, 0.0, 0.0);
}
