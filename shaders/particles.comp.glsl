#version 460
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Positions { vec4 pos[]; };
layout(std430, binding = 1) buffer Velocities { vec4 vel[]; };

layout(push_constant) uniform PC {
    float dt;
    uint  count;
} pc;

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.count) return;

    // Get position and velocity in 3D
    vec3 p = pos[i].xyz;
    vec3 v = vel[i].xyz;

    // Update position with velocity
    p += v * pc.dt;

    // Apply damping
    v *= 0.999;

    // Wrap positions in 3D space (box boundary)
    p.x = mod(p.x + 2.0, 4.0) - 2.0;  // Wrap X in [-2, 2]
    p.y = mod(p.y + 2.0, 4.0) - 2.0;  // Wrap Y in [-2, 2]
    p.z = mod(p.z + 2.0, 4.0) - 2.0;  // Wrap Z in [-2, 2]

    // Store updated values
    pos[i] = vec4(p, 1.0);
    vel[i] = vec4(v, 0.0);
}