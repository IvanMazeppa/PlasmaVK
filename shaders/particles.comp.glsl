#version 460
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Positions { vec4 pos[]; };
layout(std430, binding = 1) buffer Velocities { vec4 vel[]; };

layout(push_constant) uniform PC {
    float dt;
    float radius;
    float restitution;  // bounce factor (0.0 = no bounce, 1.0 = perfect bounce)
    // uint count;  // Removed - can calculate from buffer size if needed
} pc;

void confine(inout vec3 pos, inout vec3 vel) {
    // Sphere confinement with proper physics
    float len = length(pos);
    if (len > pc.radius) {
        vec3 n = normalize(pos);  // surface normal
        pos = n * pc.radius * 0.99;  // Place slightly inside surface to prevent sticking
        vel = reflect(vel, n) * pc.restitution;  // reflect with restitution
        
        // Add slight random perturbation to prevent perfect bouncing patterns
        // Simple pseudo-random using particle position as seed
        vec3 seed = pos * 1234.5;
        vec3 noise = sin(seed) * 0.01; // Very small random component
        vel += noise;
    }
}

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pos.length()) return;  // Use buffer length instead

    // Get position and velocity in 3D
    vec3 p = pos[i].xyz;
    vec3 v = vel[i].xyz;

    // Update position with velocity
    p += v * pc.dt;

    // Apply damping
    v *= 0.999;

    // Confine particles within sphere
    confine(p, v);

    // Store updated values
    pos[i] = vec4(p, 1.0);
    vel[i] = vec4(v, 0.0);
}