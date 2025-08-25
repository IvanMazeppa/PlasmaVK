#version 450

// Volumetric raymarching shader for plasma effects
// Renders behind particles to create depth and atmosphere

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

// Push constants for camera and raymarch parameters  
layout(push_constant) uniform PC {
    mat4 invMVP;       // Inverse model-view-projection matrix
    vec4 cameraPos;    // Camera position in world space
    vec4 volumeParams; // x: density, y: step_size, z: max_steps, w: time
} pc;

// Input SSBOs for particle positions (same as mesh shader)
layout(set = 0, binding = 0) readonly buffer Positions {
    vec4 positions[];
};

// Simple noise function for plasma-like effects
float hash(vec3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float noise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    
    return mix(mix(mix(hash(i + vec3(0,0,0)), hash(i + vec3(1,0,0)), f.x),
                   mix(hash(i + vec3(0,1,0)), hash(i + vec3(1,1,0)), f.x), f.y),
               mix(mix(hash(i + vec3(0,0,1)), hash(i + vec3(1,0,1)), f.x),
                   mix(hash(i + vec3(0,1,1)), hash(i + vec3(1,1,1)), f.x), f.y), f.z);
}

// Plasma density function - creates swirling, electric-like patterns
float plasmaDensity(vec3 p, float time) {
    // Multi-scale noise for complex plasma structure
    float density = 0.0;
    
    // Large scale swirls
    density += 0.5 * noise(p * 0.8 + vec3(time * 0.3, 0, time * 0.2));
    
    // Medium detail
    density += 0.3 * noise(p * 2.5 + vec3(0, time * 0.5, time * 0.4));
    
    // Fine detail
    density += 0.2 * noise(p * 6.0 + vec3(time * 0.7, time * 0.3, 0));
    
    // Add some particle influence (simplified)
    float particleInfluence = 0.0;
    for (int i = 0; i < min(positions.length(), 100); i++) {
        vec3 particlePos = positions[i].xyz;
        float dist = length(p - particlePos);
        particleInfluence += exp(-dist * 3.0) * 0.1;
    }
    
    density += particleInfluence;
    
    // Falloff from center
    float centerDist = length(p) / 3.0;
    density *= exp(-centerDist * centerDist);
    
    return max(0.0, density);
}

// Plasma color based on density and temperature
vec3 plasmaColor(float density, vec3 rayPos, float time) {
    // Electric blue to white hot gradient
    vec3 coldColor = vec3(0.1, 0.3, 0.9);   // Cold plasma (blue)
    vec3 warmColor = vec3(0.5, 0.7, 1.0);   // Warm plasma (cyan)
    vec3 hotColor = vec3(1.0, 0.9, 0.8);    // Hot plasma (white-yellow)
    
    // Temperature based on density and noise
    float temp = density + 0.3 * noise(rayPos * 4.0 + time);
    temp = clamp(temp, 0.0, 1.0);
    
    vec3 color;
    if (temp < 0.5) {
        color = mix(coldColor, warmColor, temp * 2.0);
    } else {
        color = mix(warmColor, hotColor, (temp - 0.5) * 2.0);
    }
    
    // Add some flickering
    float flicker = 0.9 + 0.1 * sin(time * 10.0 + rayPos.x + rayPos.y);
    return color * flicker;
}

void main() {
    // Convert screen UV to NDC
    vec2 ndc = fragUV * 2.0 - 1.0;
    
    // Create ray from camera through pixel
    vec4 rayStart = pc.invMVP * vec4(ndc, 0.0, 1.0);
    vec4 rayEnd = pc.invMVP * vec4(ndc, 1.0, 1.0);
    rayStart.xyz /= rayStart.w;
    rayEnd.xyz /= rayEnd.w;
    
    vec3 rayOrigin = rayStart.xyz;
    vec3 rayDir = normalize(rayEnd.xyz - rayStart.xyz);
    
    // Raymarching parameters
    float stepSize = pc.volumeParams.y;
    int maxSteps = int(pc.volumeParams.z);
    float time = pc.volumeParams.w;
    
    vec3 currentPos = rayOrigin;
    vec4 color = vec4(0.0);
    
    // Raymarch through the volume
    for (int i = 0; i < maxSteps; i++) {
        // Sample density at current position
        float density = plasmaDensity(currentPos, time);
        
        if (density > 0.01) {
            // Calculate color contribution
            vec3 plasmaCol = plasmaColor(density, currentPos, time);
            float alpha = density * stepSize * pc.volumeParams.x; // density factor
            
            // Front-to-back blending
            color.rgb += plasmaCol * alpha * (1.0 - color.a);
            color.a += alpha * (1.0 - color.a);
            
            // Early exit if we're opaque enough
            if (color.a > 0.95) break;
        }
        
        currentPos += rayDir * stepSize;
        
        // Exit if we're too far from origin (volume bounds)
        if (length(currentPos) > 4.0) break;
    }
    
    outColor = color;
}