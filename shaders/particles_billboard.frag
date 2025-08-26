#version 460
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

void main() {
    // Distance from center of billboard  
    vec2 centerOffset = vUV - 0.5;
    float r = length(centerOffset);

    // Create more spherical appearance
    float sphereRadius = 0.45;
    if (r > sphereRadius) discard;

    // 3D sphere lighting calculation
    float z = sqrt(sphereRadius * sphereRadius - r * r);
    vec3 normal = normalize(vec3(centerOffset, z));
    
    // Simple lighting (light from upper-left)
    vec3 lightDir = normalize(vec3(-0.3, 0.7, 1.0));
    float lighting = max(0.3, dot(normal, lightDir));
    
    // Fluid colors (water-like blue with slight variation)
    vec3 fluidColor = vec3(0.15, 0.6, 0.9); // Base cyan-blue
    vec3 highlightColor = vec3(0.8, 0.95, 1.0); // Bright highlight
    
    // Mix colors based on lighting  
    vec3 particleColor = mix(fluidColor, highlightColor, lighting * 0.7);
    
    // Add subtle fresnel effect for realism
    float fresnel = pow(1.0 - z / sphereRadius, 2.0);
    particleColor = mix(particleColor, highlightColor, fresnel * 0.3);
    
    // Smooth alpha falloff for soft edges
    float alpha = smoothstep(sphereRadius, sphereRadius - 0.1, r) * 0.8;
    
    outColor = vec4(particleColor, alpha);
}