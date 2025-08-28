#version 460 core

layout(location=0) out vec4 outColor;

// set=0 (compute SSBO reused in fragment for brick skipping)
layout(std430, set=0, binding=2) readonly buffer BrickOccupancy { uint bits[]; };

// set=1 (sampled 3D textures)  
layout(set=1, binding=0) uniform sampler3D rhoTex;
layout(set=1, binding=1) uniform sampler3D tempTex;

layout(push_constant) uniform PC {
  mat4 invViewProj;         // reconstruct ray from NDC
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

// brick addressing (linear index into 4x4x4 = 64 bits)
bool brickOccupied(ivec3 b, int bricksPerAxis)
{
    if(any(lessThan(b, ivec3(0))) || any(greaterThanEqual(b, ivec3(bricksPerAxis)))) return false;
    int idx = (b.z * bricksPerAxis + b.y) * bricksPerAxis + b.x; // [0..63]
    int word = idx >> 5; int bit = idx & 31;
    uint m = 1u << bit;
    return (bits[word] & m) != 0u;
}

// Compute next brick boundary along the ray (3D DDA in brick space)
float marchToNextBrick(vec3 pTex, vec3 dTex, float brickVoxelsPerAxis)
{
    // pTex, dTex in [0,1] texture space. Convert to brick space
    vec3 pB = pTex * brickVoxelsPerAxis;    // [0..N)
    vec3 dB = dTex * brickVoxelsPerAxis;
    vec3 cell = floor(pB);

    vec3 tMax, tDelta;
    for(int i=0;i<3;i++){
        float dir = dB[i];
        float next = dir > 0.0 ? (cell[i] + 1.0) : cell[i];
        tMax[i]   = (next - pB[i]) / max(abs(dir), 1e-6);
        tDelta[i] = 1.0 / max(abs(dir), 1e-6);
    }
    // choose shortest axis to hit next boundary
    float m = min(tMax.x, min(tMax.y, tMax.z));
    return max(m, 0.0);
}

vec3 toneMapACES(vec3 x){
    // simple ACES approx
    const float a=2.51,b=0.03,c=2.43,d=0.59,e=0.14; return clamp((x*(a*x+b))/(x*(c*x+d)+e), 0.0, 1.0);
}

void main()
{
    // reconstruct NDC (pixel center) → world ray
    vec2 ndc = vec2((gl_FragCoord.x*2.0)/gl_FragCoord.w - 1.0,
                    (gl_FragCoord.y*2.0)/gl_FragCoord.w - 1.0);
    vec4 np = vec4(ndc, 0.0, 1.0);
    vec4 fp = vec4(ndc, 1.0, 1.0);
    vec3 nearW = (pc.invViewProj * np).xyz; nearW /= max((pc.invViewProj * np).w, 1e-6);
    vec3 farW  = (pc.invViewProj * fp).xyz; farW  /= max((pc.invViewProj * fp).w, 1e-6);
    vec3 ro = nearW; vec3 rd = normalize(farW - nearW);

    // intersect volume AABB
    vec2 tt = intersectAABB(ro, rd, pc.volMin, pc.volMax);
    if(tt.y <= max(tt.x, 0.0)){ discard; }
    
    float t = max(tt.x, 0.0);
    float tEnd = tt.y;

    // precompute transforms world→texture
    vec3 volSize = pc.volMax - pc.volMin; // world size
    vec3 w2t = 1.0 / volSize;            // world to [0,1]

    // brick parameters
    const float VOL_RES = 256.0; // match M1
    float vox2tex = 1.0 / VOL_RES;
    float brickVox = VOL_RES;    // voxels per axis (here 256)
    int bricksPerAxis = pc.brickRes;

    vec3 radiance = vec3(0.0);
    float Tr = 1.0; // transmittance

    int steps = 0;
    while(t < tEnd && steps < pc.maxSteps && Tr > 1e-3){
        vec3 pW = ro + rd * t;                 // world
        vec3 pT = (pW - pc.volMin) * w2t;      // [0..1]

        // brick empty-space skipping
        ivec3 b = ivec3(floor(pT * float(bricksPerAxis)));
        if(false && !brickOccupied(b, bricksPerAxis)){  // Temporarily disabled for debugging
            // advance to next brick boundary in texture space
            vec3 dT = normalize(rd) * (pc.stepBase * w2t); // rough tex‑space step dir
            float dtBrick = marchToNextBrick(pT, dT, float(bricksPerAxis));
            t += dtBrick * length(volSize); // convert tex step to world
            continue;
        }

        // sample fields
        float rho  = texture(rhoTex,  pT).r;      // density
        float temp = texture(tempTex, pT).r;      // temperature proxy

        // local step size: smaller where denser/hotter (optional)
        float ds = pc.stepBase * mix(1.0, 0.5, clamp(rho*2.0, 0.0, 1.0));

        // emission‑absorption (front‑to‑back)
        float sigma_t = pc.kappa * rho;            // extinction
        float tau = sigma_t * ds;                  // optical depth
        float A = exp(-tau);                       // Beer‑Lambert transmittance
        float alpha = 1.0 - A;                     // opacity of this step

        // simple blackbody‑ish coloring: temp→RGB ramp
        vec3 heat = vec3(clamp(temp*1.2,0,1), clamp(temp*0.6,0,1), clamp(0.2+temp*0.1,0,1));
        vec3 emission = heat * rho;                // scale by density

        radiance += Tr * emission * alpha;         // accumulate
        Tr *= A;                                   // attenuate

        t += ds;
        steps++;
    }

    // Auto-exposure: adjust based on radiance luminance
    float luminance = dot(radiance, vec3(0.2126, 0.7152, 0.0722));
    float adaptedExposure = pc.exposure;
    if (pc.autoExposure > 0.0) {
        adaptedExposure = pc.targetLuminance / max(luminance, 0.001);
        adaptedExposure = mix(pc.exposure, adaptedExposure, pc.autoExposure);
    }
    
    vec3 color = toneMapACES(radiance * adaptedExposure);
    float alpha = 1.0 - Tr;
    
    // DEBUG: Force alpha=1.0 to eliminate transmittance issues
    outColor = vec4(color, 1.0);
    return;
    
    // For premultiplied alpha blending: multiply color by alpha
    outColor = vec4(color * alpha, alpha);
}