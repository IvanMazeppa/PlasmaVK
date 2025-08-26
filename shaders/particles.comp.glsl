#version 460
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Positions { vec4 pos[]; };
layout(std430, binding = 1) buffer Velocities { vec4 vel[]; };

layout(push_constant) uniform PC {
    float dt;
    uint shapeType;     // 0=sphere, 1=torus, 2=cube
    float shapeRadius;  // Main radius parameter
    float restitution;  // bounce factor (0.0 = no bounce, 1.0 = perfect bounce)
    float particleSize; // Billboard size multiplier
} pc;

void confine(inout vec3 pos, inout vec3 vel) {
    if (pc.shapeType == 0u) {
        // Sphere confinement
        float len = length(pos);
        if (len > pc.shapeRadius) {
            vec3 n = normalize(pos);
            pos = n * pc.shapeRadius * 0.99;
            vel = reflect(vel, n) * pc.restitution;
            
            // Add slight randomness
            vec3 seed = pos * 1234.5;
            vec3 noise = sin(seed) * 0.01;
            vel += noise;
        }
    } else if (pc.shapeType == 1u) {
        // Torus confinement (simplified)
        float majorR = pc.shapeRadius;
        float minorR = majorR * 0.3; // Minor radius as fraction of major
        
        float xyLen = length(pos.xy);
        if (xyLen < 0.001) xyLen = 0.001;
        float distFromCenter = sqrt((xyLen - majorR) * (xyLen - majorR) + pos.z * pos.z);
        if (distFromCenter > minorR) {
            vec3 n;
            n.xy = (pos.xy / xyLen) * (xyLen - majorR);
            n.z = pos.z;
            n = normalize(n);
            pos = pos - (distFromCenter - minorR * 0.99) * n;
            vel = reflect(vel, n) * pc.restitution;
        }
    } else {
        // Cube confinement
        float halfSize = pc.shapeRadius;
        for (int i = 0; i < 3; i++) {
            if (abs(pos[i]) > halfSize) {
                float sign = pos[i] > 0.0 ? 1.0 : -1.0;
                pos[i] = sign * halfSize * 0.99;
                vel[i] = -vel[i] * pc.restitution;
            }
        }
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

    // Add slight random energy to prevent stopping
    vec3 seed = p * 1000.0 + vec3(pc.dt * 100.0);
    vec3 energy = sin(seed) * 0.001;
    v += energy;

    // Confine particles within sphere
    confine(p, v);

    // Store updated values
    pos[i] = vec4(p, 1.0);
    vel[i] = vec4(v, 0.0);
}