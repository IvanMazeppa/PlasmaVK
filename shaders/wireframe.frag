#version 460

layout(location = 0) out vec4 fragColor;

void main() {
    // Bright wireframe color
    fragColor = vec4(0.8, 0.9, 1.0, 0.8); // Light blue with transparency
}