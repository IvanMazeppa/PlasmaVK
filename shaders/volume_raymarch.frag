#version 460 core

// Debug/triage fragment shader for volumetrics
// Select one mode by defining exactly one (via CMake/glslc -DDEBUG_MODE_*)
// Available: DEBUG_MODE_INTERSECT, DEBUG_MODE_SLICE, DEBUG_MODE_UV, DEBUG_MODE_PROC, DEBUG_MODE_VOLUME
// Default to VOLUME (full raymarch) if none were defined
#if !defined(DEBUG_MODE_SLICE) && !defined(DEBUG_MODE_UV) && !defined(DEBUG_MODE_PROC) && !defined(DEBUG_MODE_INTERSECT) && !defined(DEBUG_MODE_VOLUME)
#define DEBUG_MODE_VOLUME 1
#endif

layout(location=0) out vec4 outColor;
layout(location=0) in vec2 fragUV; // from fullscreen VS (0..2)

// set=0 (brick occupancy SSBO) kept for layout compatibility
layout(std430, set=0, binding=2) readonly buffer BrickOccupancy { uint bits[]; };

// set=1 (sampled 3D textures)
layout(set=1, binding=0) uniform sampler3D rhoTex;
layout(set=1, binding=1) uniform sampler3D tempTex;

layout(push_constant) uniform PC {
  mat4 invViewProj;         // reconstruct world from NDC
  vec3 camPos; float _pad0;
  vec3 volMin; float _pad1; // world AABB
  vec3 volMax; float stepBase;
  float kappa; float exposure; int maxSteps; int brickRes;
  float densityBoost; float targetLuminance; float _pad2; int debugMode; // runtime debug mode (visibility scaler)
} pc;

// --- helpers ---
vec2 intersectAABB(vec3 ro, vec3 rd, vec3 bmin, vec3 bmax)
{
    vec3 t0 = (bmin - ro) / rd; vec3 t1 = (bmax - ro) / rd;
    vec3 tsm = min(t0, t1); vec3 tbg = max(t0, t1);
    float tmin = max(max(tsm.x, tsm.y), tsm.z);
    float tmax = min(min(tbg.x, tbg.y), tbg.z);
    return vec2(tmin, tmax);
}

void main()
{
    // NDC from fullscreen VS (no gl_FragCoord)
    vec2 ndc = fragUV - 1.0;            // [-1..+1]
    vec4 np = pc.invViewProj * vec4(ndc, 0.0, 1.0);
    vec4 fp = pc.invViewProj * vec4(ndc, 1.0, 1.0);
    vec3 nearW = np.xyz / max(np.w, 1e-6);
    vec3 farW = fp.xyz / max(fp.w, 1e-6);
    vec3 ro = nearW;
    vec3 rd = normalize(farW - nearW);

    // AABB hit test
    vec2 tt = intersectAABB(ro, rd, pc.volMin, pc.volMax);
    if (tt.y <= max(tt.x, 0.0)) {
        // Ray miss: write transparent (premultiplied black) so background shows through
        outColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    float tEntry = max(tt.x, 0.0);
    float tExit = tt.y;

    // Map world to [0,1] texture space
    vec3 volSize = pc.volMax - pc.volMin;
    vec3 w2t = 1.0 / max(volSize, vec3(1e-6));
    float tNear = max(tt.x, 0.0);
    vec3 pW = ro + rd * tNear;
    vec3 pT = (pW - pc.volMin) * w2t;

    // Runtime debug modes: 0=INTERSECT,1=SLICE,2=UV,3=PROC,4=VOLUME
    if (pc.debugMode == 0) {
        // INTERSECT: linear depth in [tNear..tFar]
        float u = clamp(tNear / (tt.y + 1e-6), 0.0, 1.0);
        outColor = vec4(u, u, u, 1);
        return;
    } else if (pc.debugMode == 1) {
        // SLICE: mid-slice sample of rho
        float s = texture(rhoTex, vec3(pT.xy, 0.5)).r;
        s = clamp(s * 10.0, 0.0, 1.0);
        outColor = vec4(s, s, s, 1);
        return;
    } else if (pc.debugMode == 2) {
        // UV: show world->tex mapping
        outColor = vec4(pT, 1);
        return;
    } else if (pc.debugMode == 3) {
        // PROC: procedural fog ball
        // E) Minimal visible volume: procedural fog ball via a tiny march
        // March through the AABB segment [tNear..tFar] with fixed step size
        float tFar = tt.y;
        float ds = length(volSize) / 128.0;  // coarse but visible

        vec3 radiance = vec3(0.0);
        float Tr = 1.0;
        for (float t = tNear; t < tFar && Tr > 1e-3; t += ds) {
            vec3 pW = ro + rd * t;                    // world point
            vec3 pT2 = (pW - pc.volMin) * w2t;        // [0..1]
            float rho2 = step(length(pT2 - 0.5), 0.25); // unit sphere in texture space
            float sigma_t = 3.0 * rho2;               // extinction
            float tau = sigma_t * ds;
            float A = exp(-tau);
            float a = 1.0 - A;                        // local alpha
            vec3 emission = vec3(0.0, 1.0, 1.0) * rho2; // bright cyan
            radiance += Tr * emission * a;
            Tr *= A;
        }
        float alphaOut = 1.0 - Tr;
        outColor = vec4(radiance, alphaOut);          // premultiplied
        return;
    } else {
        // M2: Full volume raymarch using rhoTex (density) and tempTex (temperature)
        // - Extinction: sigma_t = pc.kappa * rho
        // - Emission:  simple temperature-based color; premultiplied alpha output
        // - Step size:  derived from pc.stepBase; no brick skipping yet (can be added)

        float tFar = tt.y;
        // Conservative constant step; caller can tune pc.stepBase
        float dsWorld = max(pc.stepBase, 1e-4);
        // Convert step in world space to an approximate step count across the segment
        int steps = clamp(int(ceil((tFar - tNear) / dsWorld)), 1, pc.maxSteps);
        float ds = (tFar - tNear) / float(steps);

        vec3 radiance = vec3(0.0);
        float Tr = 1.0; // transmittance

        // March front-to-back
        for (int i = 0; i < steps && Tr > 1e-3; ++i) {
            float t = tNear + (float(i) + 0.5) * ds;
            vec3 pW = ro + rd * t;                 // world position
            vec3 pT3 = (pW - pc.volMin) * w2t;     // [0..1] texture coords

            // Outside due to numeric issues -> break
            if (any(lessThan(pT3, vec3(0.0))) || any(greaterThan(pT3, vec3(1.0)))) break;

            // Sample density and temperature
            float rho = texture(rhoTex, pT3).r;  // density (R16F)
            float temp = texture(tempTex, pT3).r;  // accumulated temp (R16F)

            if (rho <= 1e-6) {
                continue; // empty
            }

            // Temperature average (avoid div by zero)
            float avgT = temp / max(rho, 1e-6);

            // Extinction for this step (scale density for visibility)
            float rhoEff = rho * max(pc.densityBoost, 1.0);
            float sigma_t = pc.kappa * rhoEff;       // extinction coefficient
            float tau = sigma_t * ds;                // optical thickness over step
            float A = exp(-tau);
            float a = 1.0 - A;                       // opacity contribution of this segment

            // Very simple emission from temperature: blue -> white ramp
            vec3 colorT = mix(vec3(0.1, 0.3, 1.0), vec3(1.0), clamp(avgT * 0.2, 0.0, 1.0));
            vec3 emission = colorT * rhoEff;         // denser -> brighter

            radiance += Tr * emission * a;
            Tr *= A;                                 // attenuate
        }

        float alphaOut = 1.0 - Tr;
        // Apply exposure; output is premultiplied
        outColor = vec4(radiance * pc.exposure, alphaOut);
        return;
    }}
