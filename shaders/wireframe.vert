#version 460

layout(location = 0) in vec3 position;

layout(push_constant) uniform PC {
    mat4 mvp;
    uint shapeType;
    float shapeParams[4];
} pc;

void main() {
    vec3 pos = position;
    
    // Scale wireframe geometry based on shape parameters
    if (pc.shapeType == 0u) {
        // Sphere: scale by radius
        pos *= pc.shapeParams[0];
    } else if (pc.shapeType == 1u) {
        // Torus: transform to torus coordinates
        float R = pc.shapeParams[0]; // major radius
        float r = pc.shapeParams[1]; // minor radius
        // Position is expected to be in parametric torus coords
        pos = vec3(
            (R + r * cos(position.y)) * cos(position.x),
            (R + r * cos(position.y)) * sin(position.x),
            r * sin(position.y)
        );
    } else {
        // Cube: scale by half-extents
        pos.x *= pc.shapeParams[0];
        pos.y *= pc.shapeParams[1]; 
        pos.z *= pc.shapeParams[2];
    }
    
    gl_Position = pc.mvp * vec4(pos, 1.0);
}