#version 460
layout(location=0) out vec2 vUV;
layout(location=1) out flat uint vIndex;

layout(std430, binding=0) readonly buffer Positions { vec4 pos[]; };

layout(push_constant) uniform PC { 
    float size; 
    uint offset;
} pc;

// Generate a quad per particle using vertex index
const vec2 corners[4] = vec2[4](
    vec2(-1, -1), 
    vec2( 1, -1), 
    vec2(-1,  1), 
    vec2( 1,  1)
);

void main(){
    uint particleIndex = gl_VertexIndex / 4u;
    uint cornerIndex = gl_VertexIndex % 4u;
    
    // Get particle position (already in clip space -1 to 1)
    vec3 particlePos = pos[particleIndex].xyz;
    
    // Create billboard quad
    vec2 corner = corners[cornerIndex];
    vUV = corner;  // Pass UV for fragment shader
    vIndex = particleIndex;
    
    // Position vertex (particle position + billboard offset)
    gl_Position = vec4(particlePos.xy + corner * pc.size, particlePos.z, 1.0);
}