M1 — 3D fields from particles (ρ, T) + blur + occupancy
paste this to Claude/GPT-5
Context: Vulkan 1.4 app (PlasmaVK). Keep set=0 as-is:
  set=0: binding0=positions SSBO (vec4), binding1=velocities SSBO (vec4)
Add a new descriptor set=1 for volume:
  b0: combined image sampler rhoTex (R16F 3D)
  b1: combined image sampler tempTex (R16F 3D)
  b2: storage buffer brickOccupancy (uint32 bitmask)

Target res = 256³. Brick = 64³ voxels → (256/64)³ = 4³ bricks → 64 bits (fit in 2 uints). Keep it general though.

A) Resource creation (host, minimal)
- Create VkImage 3D (R16_SFLOAT) for rho & temp, usage: SAMPLED|STORAGE (if you want to write via compute) or SAMPLED|TRANSFER_DST (if staging).
- Create one VkSampler (linear, clamp).
- Create brickOccupancy SSBO (uint array sized for ceil((Nx/64)*(Ny/64)*(Nz/64)/32)).
- Update descriptor set=1 with:
  b0: rhoTex+sampler (combined)
  b1: tempTex+sampler (combined)
  b2: brick SSBO
- After any compute write: barrier compute→fragment (src=COMPUTE/SHADER_WRITE, dst=FRAGMENT/SAMPLED_READ).

B) Compute: splat particles → rho/temp
// shaders/splat_particles.comp
#version 460
layout(local_size_x=128) in;            // tune
layout(std430,set=0,binding=0) readonly buffer Pos { vec4 P[]; };
layout(set=1,binding=0,rgba16f) uniform writeonly image3D rhoImg;   // if using images
layout(set=1,binding=1,rgba16f) uniform writeonly image3D tempImg;  // or write to SSBO then copy
layout(push_constant) uniform PC { mat4 worldToTex; float temp0; float tempPow; float splatR; } pc;

void main(){
  uint i = gl_GlobalInvocationID.x;
  vec3 w = P[i].xyz;                     // world
  vec3 t = (pc.worldToTex * vec4(w,1)).xyz; // [0,1]^3
  // One-voxel splat (cheap). For nicer, distribute to 8 neighbors.
  ivec3 v = ivec3(t * imageSize(rhoImg));
  float r = length(w.xy);                // radial for temp profile
  float T = pc.temp0 * pow(max(r,1e-3), pc.tempPow);
  imageStore(rhoImg,  v, imageLoad(rhoImg,v)  + vec4(1,0,0,0)); // density += 1 (normalize later)
  imageStore(tempImg, v, imageLoad(tempImg,v) + vec4(T,0,0,0));
}

C) Compute: separable blur X/Y/Z on rho (and light blur on temp)
// shaders/blur_1d.comp  (param: axis=0/1/2)
#version 460
layout(local_size_x=8,local_size_y=8,local_size_z=8) in;
layout(set=1,binding=0,rgba16f) uniform  image3D srcImg;
layout(set=1,binding=1,rgba16f) uniform  image3D dstImg;
layout(push_constant) uniform PC { int axis; } pc;
const float k[3]=float[](0.25,0.5,0.25);
void main(){
  ivec3 sz=imageSize(srcImg), p=ivec3(gl_GlobalInvocationID.xyz); if(any(greaterThanEqual(p,sz))) return;
  vec4 c=vec4(0);
  for(int o=-1;o<=1;o++){
    ivec3 q=p;
    if(pc.axis==0) q.x=clamp(p.x+o,0,sz.x-1);
    if(pc.axis==1) q.y=clamp(p.y+o,0,sz.y-1);
    if(pc.axis==2) q.z=clamp(p.z+o,0,sz.z-1);
    c+=k[o+1]*imageLoad(srcImg,q);
  }
  imageStore(dstImg,p,c);
}

Run 3 passes per volume: X→tmp, Y→tmp, Z→dst. Repeat for rho; temp optional (weaker).

D) Compute: build brick occupancy (simple max-threshold)
// shaders/build_occupancy.comp
#version 460
layout(local_size_x=4,local_size_y=4,local_size_z=4) in; // one thread per brick voxel tile
layout(set=1,binding=0,rgba16f) uniform image3D rhoImg;
layout(std430,set=1,binding=2) buffer Occ { uint bits[]; };
layout(push_constant) uniform PC { ivec3 volSize; ivec3 brickSize; float thresh; } pc;

shared float localMax;
void main(){
  ivec3 brick = ivec3(gl_WorkGroupID);           // brick index
  ivec3 b0    = brick * pc.brickSize;
  localMax = 0;
  barrier();
  // scan this brick (each thread visits a subset)
  for(int z=gl_LocalInvocationID.z; z<pc.brickSize.z; z+=gl_WorkGroupSize.z)
  for(int y=gl_LocalInvocationID.y; y<pc.brickSize.y; y+=gl_WorkGroupSize.y)
  for(int x=gl_LocalInvocationID.x; x<pc.brickSize.x; x+=gl_WorkGroupSize.x){
    ivec3 p = b0 + ivec3(x,y,z);
    localMax = max(localMax, imageLoad(rhoImg,p).x);
  }
  barrier();
  // reduce to lane 0:
  if (all(equal(gl_LocalInvocationID, uvec3(0)))){
     uint idx = brick.x + pc.volSize.x/pc.brickSize.x * (brick.y + (pc.volSize.y/pc.brickSize.y)*brick.z);
     if(localMax > pc.thresh) atomicOr(bits[idx>>5], 1u << (idx & 31u));
  }
}

E) Host glue (very short)
- Add pipelines for the 3 compute shaders; dispatch:
  splat N=ceil(PARTICLE_COUNT/128)
  blur X/Y/Z (rho); (optional temp)
  occupancy with workgroups = volSize/brickSize
- After splat/blur/occupancy: vkCmdPipelineBarrier2 compute→fragment (SAMPLED_READ).
- UI: sliders for resolution (recreate), blur strength (repeat passes), occupancy threshold, temp0/tempPow.
- For worldToTex: build from your sphere AABB → [0,1]^3.

M2 — emission+absorption raymarch (stable, filmic)
paste this to Claude/GPT-5
Replace volume_frag with front-to-back emission + absorption.

A) Push constants / UBO (host & shader)
struct VolumePC {
  mat4 invViewProj;
  vec3 cameraPos; float stepBase;   // meters per step in world units
  float kappa;  float exposure; int maxSteps; int _pad;
};

B) Fragment shader (GLSL, minimal)
// shaders/volume_raymarch.frag
#version 460
layout(location=0) out vec4 outColor;
layout(push_constant) uniform PC { mat4 invViewProj; vec3 camPos; float stepBase; float kappa; float exposure; int maxSteps; } pc;
layout(set=1,binding=0) uniform sampler3D rhoTex;
layout(set=1,binding=1) uniform sampler3D tempTex;
layout(set=2,binding=0) uniform sampler  linearSamp;   // if using separate sampler (optional)

vec3 ndcToWorld(vec2 uv, float depth){ vec4 h=pc.invViewProj*vec4(uv*2-1, depth, 1); return (h.xyz/h.w); }

// 1D blackbody LUT: sampler1D blackbodyTex (optional). For now: map T to color quickly.
vec3 emission_rgb(float rho, float T){
    // simple tint: blue at high T, red at low T
    float t = clamp((T-1000.0)/10000.0,0.0,1.0);
    vec3 c = mix(vec3(1,0.4,0.2), vec3(0.6,0.8,1.0), t);
    return c * rho; // emissivity ∝ rho (first pass)
}

void main(){
  // Ray setup
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(rhoTex,0).xy); // if rendering full-screen; else use framebuffer size
  // Reconstruct ray: origin pc.camPos, direction through pixel
  vec3 p0 = ndcToWorld(uv, 0); 
  vec3 p1 = ndcToWorld(uv, 1);
  vec3 dir = normalize(p1 - p0);
  vec3 ro  = pc.camPos;

  // Intersect unit AABB in world (centered & scaled like your worldToTex inverse)
  // For now, assume volume AABB known: min/max in uniforms or constants
  vec3 boxMin = vec3(-1), boxMax = vec3(1);
  vec3 invD = 1.0/dir;
  vec3 t0 = (boxMin - ro)*invD, t1=(boxMax - ro)*invD;
  float tmin = max(max(min(t0.x,t1.x), min(t0.y,t1.y)), min(t0.z,t1.z));
  float tmax = min(min(max(t0.x,t1.x), max(t0.y,t1.y)), max(t0.z,t1.z));
  if(tmax<=max(tmin,0.0)) { outColor=vec4(0); return; }

  // March
  float t = max(tmin,0.0);
  vec3 L = vec3(0); float Tr=1.0;
  // Blue-noise jitter: hash fragCoord
  float jitter = fract(sin(dot(gl_FragCoord.xy,vec2(12.9898,78.233)))*43758.5453);
  t += jitter * pc.stepBase;

  for(int i=0;i<pc.maxSteps && t<tmax && Tr>1e-3;i++){
    vec3 P = ro + dir*t;
    // world→tex coords in [0,1]
    vec3 tc = (P - boxMin)/(boxMax-boxMin);
    float rho = texture(rhoTex, tc).r;
    float T   = texture(tempTex, tc).r;

    // trapezoid / midpoint
    float ds = pc.stepBase;
    float sigma_t = pc.kappa * rho;
    vec3 j = emission_rgb(rho,T);
    L += Tr * j * ds;
    Tr *= exp(-sigma_t * ds);
    t += ds;
  }

  vec3 hdr = L * pc.exposure;
  // Simple tonemap (ACES approx)
  vec3 a=hdr*(2.51*hdr+0.03), b=hdr*(2.43*hdr+0.59)+0.14;
  vec3 color = clamp(a/b,0.0,1.0);
  outColor = vec4(color, 1.0);
}

C) Host glue
- Add descriptor set=1 to the volume pipeline layout.
- Push VolumePC per-frame: invViewProj (from camera), camPos, stepBase (start ~0.01 * scene units), kappa (~1.0), exposure (~1.0), maxSteps (e.g., 256).
- After M1 compute passes: barrier compute→fragment (SHADER_WRITE→SAMPLED_READ).
- Dynamic rendering: draw full-screen triangle, bind set=1 and push constants.

UI: sliders for stepBase, maxSteps, kappa, exposure.
Validation: toggling exposure & kappa changes look; stepBase trades quality vs perf; no banding thanks to jitter.

tiny “do-now” checklist

 Create set=1 (rho/temp combined sampler3D + brick SSBO).

 Add 3 compute pipelines: splat_particles.comp, blur_1d.comp, build_occupancy.comp.

 Add worldToTex matrix (map your sphere AABB → [0,1]³) and pass to splat.

 Wire barrier compute→fragment.

 Replace fragment with the M2 integrator and push VolumePC.

 Add 4 UI sliders: resolution preset, blur strength, stepBase, kappa, plus exposure.