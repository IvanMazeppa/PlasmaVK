#version 460
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

void main() {
    // Distance from center of billboard
    vec2 centerOffset = vUV - 0.5;
    float r = length(centerOffset);

    // Soft circular falloff
    float alpha = smoothstep(0.5, 0.35, r); // Sharper edge for better visibility

    // Discard fragments outside circle (performance optimization)
    if (alpha < 0.01) discard;

    // Slight color variation based on position for visual interest
    vec3 particleColor = vec3(1.0, 0.95, 0.2); // Base yellow

    // Add subtle glow effect
    float glow = exp(-r * 4.0) * 0.3;
    particleColor += vec3(glow, glow * 0.8, 0.0);

    outColor = vec4(particleColor, alpha);
}