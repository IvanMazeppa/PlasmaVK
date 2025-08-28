#version 450

// Fullscreen triangle VS (no gl_FragCoord dependence)
// Emits fragUV in [0..2] so the fragment can form NDC = fragUV - 1

layout(location = 0) out vec2 fragUV;

void main() {
    const vec2 positions[3] = vec2[](
        vec2(-1.0, -1.0),
        vec2( 3.0, -1.0),
        vec2(-1.0,  3.0)
    );

    const vec2 uv02[3] = vec2[](
        vec2(0.0, 0.0),
        vec2(2.0, 0.0),
        vec2(0.0, 2.0)
    );

    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
    fragUV = uv02[gl_VertexIndex];
}
