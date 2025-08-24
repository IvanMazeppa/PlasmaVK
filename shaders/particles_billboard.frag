#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

void main() {
    float r = length(vUV);                  // 0 at center, 1 at circle edge
    float alpha = 1.0 - smoothstep(0.6, 1.0, r);  // 1 inside, 0 outside, soft edge
    vec3  col = vec3(1.0, 0.95, 0.25);      // “yellow”
    outColor  = vec4(col * alpha, alpha);   // premultiplied output
}
