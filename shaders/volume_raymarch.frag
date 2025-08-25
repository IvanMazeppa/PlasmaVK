#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform PC {
    mat4 invMVP;
    vec4 cameraPos;
    vec4 volumeParams; // x: density, y: step_size, z: max_steps, w: time
} pc;

// Simplified noise for better performance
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

// Optimized plasma density (removed particle iteration!)
float plasmaDensity(vec3 p, float time) {
    float density = 0.0;

    // Multi-scale noise for plasma structure
    density += 0.5 * noise(p * 0.8 + vec3(time * 0.3, 0, time * 0.2));
    density += 0.3 * noise(p * 2.5 + vec3(0, time * 0.5, time * 0.4));
    density += 0.2 * noise(p * 6.0 + vec3(time * 0.7, time * 0.3, 0));

    // Center falloff for bounded volume
    float centerDist = length(p) / 3.0;
    density *= exp(-centerDist * centerDist);

    return max(0.0, density);
}

vec3 plasmaColor(float density, vec3 rayPos, float time) {
    // Color gradient for plasma
    vec3 coldColor = vec3(0.1, 0.3, 0.9);
    vec3 warmColor = vec3(0.5, 0.7, 1.0);
    vec3 hotColor = vec3(1.0, 0.9, 0.8);

    float temp = density + 0.3 * noise(rayPos * 4.0 + time);
    temp = clamp(temp, 0.0, 1.0);

    vec3 color = temp < 0.5
    ? mix(coldColor, warmColor, temp * 2.0)
    : mix(warmColor, hotColor, (temp - 0.5) * 2.0);

    // Flicker effect
    float flicker = 0.9 + 0.1 * sin(time * 10.0 + rayPos.x + rayPos.y);
    return color * flicker;
}

void main() {
    vec2 ndc = fragUV * 2.0 - 1.0;

    // Ray generation
    vec4 rayStart = pc.invMVP * vec4(ndc, 0.0, 1.0);
    vec4 rayEnd = pc.invMVP * vec4(ndc, 1.0, 1.0);
    rayStart.xyz /= rayStart.w;
    rayEnd.xyz /= rayEnd.w;

    vec3 rayOrigin = rayStart.xyz;
    vec3 rayDir = normalize(rayEnd.xyz - rayStart.xyz);

    // Raymarch parameters
    float stepSize = pc.volumeParams.y;
    int maxSteps = int(pc.volumeParams.z);
    float time = pc.volumeParams.w;
    float densityScale = pc.volumeParams.x * 0.5; // Reduce density for subtlety

    vec3 currentPos = rayOrigin;
    vec4 color = vec4(0.0);

    // Optimized raymarch loop
    for (int i = 0; i < maxSteps; i++) {
        float density = plasmaDensity(currentPos, time);

        if (density > 0.01) {
            vec3 plasmaCol = plasmaColor(density, currentPos, time);
            float alpha = density * stepSize * densityScale;

            // Front-to-back blending
            color.rgb += plasmaCol * alpha * (1.0 - color.a);
            color.a += alpha * (1.0 - color.a);

            // Early exit
            if (color.a > 0.95) break;
        }

        currentPos += rayDir * stepSize;

        // Volume bounds check
        if (length(currentPos) > 4.0) break;
    }

    // Reduce opacity for subtlety
    color.a *= 0.7;

    outColor = color;
}