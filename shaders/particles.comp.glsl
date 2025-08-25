#version 460
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Positions { vec4 pos[]; };
layout(std430, binding = 1) buffer Velocities { vec4 vel[]; };

layout(push_constant) uniform PC {
    float dt;
    uint  count;
    uint  shapeType;    // 0=sphere, 1=torus, 2=cube
    float shapeParams[4]; // For sphere: radius, For torus: majorR, minorR, For cube: halfX, halfY, halfZ
} pc;

void confine(inout vec3 pos, inout vec3 vel, uint shapeType, float params[4]) {
    if (shapeType == 0u) {
        // Sphere: only bounce if trying to exit volume
        float rad = params[0];
        float len = length(pos);
        if (len > rad) {
            // Only bounce particles that are moving outward
            vec3 n = normalize(pos);
            pos = n * rad;                     // place on surface
            vel = reflect(vel, n) * 0.9;       // bounce inward with slight damping
        }
    } else if (shapeType == 1u) {
        // Torus: R=major radius in XY plane, r=minor radius
        float R = params[0];
        float r = params[1];
        // Flatten to XY and compute distance from torus centre line
        float xyLen = length(pos.xy);
        if (xyLen < 0.001) xyLen = 0.001; // Avoid division by zero
        float distFromCentre = sqrt((xyLen - R) * (xyLen - R) + pos.z * pos.z);
        if (distFromCentre > r) {
            // Normal direction: gradient of torus implicit surface
            vec3 n;
            n.xy = (pos.xy / xyLen) * (xyLen - R);
            n.z = pos.z;
            n = normalize(n);
            // Project position back to surface
            pos = pos - (distFromCentre - r) * n;
            vel = reflect(vel, n) * 0.8;
        }
    } else {
        // Cube: half-extents in params[0], params[1], params[2]
        vec3 halfExt = vec3(params[0], params[1], params[2]);
        // For each axis, clamp pos and reflect vel component
        for (int i = 0; i < 3; i++) {
            if (abs(pos[i]) > halfExt[i]) {
                float sign = pos[i] > 0.0 ? 1.0 : -1.0;
                pos[i] = sign * halfExt[i];
                vel[i] = -vel[i] * 0.8; // bounce with damping
            }
        }
    }
}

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

    // Confine particles within volume boundaries
    confine(p, v, pc.shapeType, pc.shapeParams);

    // Store updated values
    pos[i] = vec4(p, 1.0);
    vel[i] = vec4(v, 0.0);
}