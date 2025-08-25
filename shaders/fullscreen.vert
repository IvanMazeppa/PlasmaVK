#version 450

// Fullscreen triangle for volumetric raymarch pass
// Generates a large triangle that covers the entire screen

layout(location = 0) out vec2 fragUV;

void main() {
    // Generate fullscreen triangle vertices
    // Vertex 0: (-1, -1)  Vertex 1: (3, -1)  Vertex 2: (-1, 3)
    // This creates a triangle that covers the entire screen efficiently
    
    vec2 positions[3] = vec2[](
        vec2(-1.0, -1.0),
        vec2( 3.0, -1.0), 
        vec2(-1.0,  3.0)
    );
    
    vec2 uvs[3] = vec2[](
        vec2(0.0, 0.0),
        vec2(2.0, 0.0),
        vec2(0.0, 2.0)
    );
    
    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
    fragUV = uvs[gl_VertexIndex];
}