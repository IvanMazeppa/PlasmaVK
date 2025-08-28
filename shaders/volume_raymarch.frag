#version 460 core

// Debug/triage fragment shader for volumetrics
// Select one mode by defining exactly one (via CMake/glslc -DDEBUG_MODE_*)
// Available: DEBUG_MODE_INTERSECT, DEBUG_MODE_SLICE, DEBUG_MODE_UV, DEBUG_MODE_PROC
// Default to INTERSECT only if none were defined
#if !defined(DEBUG_MODE_SLICE) && !defined(DEBUG_MODE_UV) && !defined(DEBUG_MODE_PROC) && !defined(DEBUG_MODE_INTERSECT)
#define DEBUG_MODE_INTERSECT 1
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
  float autoExposure; float targetLuminance; float _pad2; float _pad3;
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
    vec3 farW  = fp.xyz / max(fp.w, 1e-6);
    vec3 ro = nearW;
    vec3 rd = normalize(farW - nearW);

    // AABB hit test
    vec2 tt = intersectAABB(ro, rd, pc.volMin, pc.volMax);
    if(tt.y <= max(tt.x, 0.0)){
        outColor = vec4(1,0,1,1); // magenta = ray miss
        return;
    }

    // Map world to [0,1] texture space
    vec3 volSize = pc.volMax - pc.volMin;
    vec3 w2t = 1.0 / max(volSize, vec3(1e-6));
    float tNear = max(tt.x, 0.0);
    vec3 pW = ro + rd * tNear;
    vec3 pT = (pW - pc.volMin) * w2t;

#if defined(DEBUG_MODE_INTERSECT)
    // A) Intersection visualizer: linear depth in [tNear..tFar]
    float u = clamp(tNear / (tt.y + 1e-6), 0.0, 1.0);
    outColor = vec4(u,u,u,1);
    return;
#elif defined(DEBUG_MODE_SLICE)
    // B-3) Constant mid-slice sample to prove sampling path
    float s = texture(rhoTex, vec3(pT.xy, 0.5)).r;
    outColor = vec4(s, s, s, 1);
    return;
#elif defined(DEBUG_MODE_UV)
    // B-4) World→Tex mapping sanity (show [0..1] heatmap)
    outColor = vec4(pT, 1);
    return;
#elif defined(DEBUG_MODE_PROC)
    // E) Minimal visible volume: procedural fog ball in texture space
    float rho = step(length(pT - 0.5), 0.25);
    outColor = vec4(vec3(rho), rho);  // premultiplied; alpha=1 in the ball
    return;
#else
    // Fallback to magenta if no mode selected
    outColor = vec4(1,0,1,1);
    return;
#endif
}
