#version 460
layout(location=0) in  vec2 vUV;
layout(location=0) out vec4 outColor;

void main(){
    float r = length(vUV - 0.5);
    float alpha = smoothstep(0.5, 0.45, r); // soft round sprite
    outColor = vec4(1.0, 0.95, 0.2, alpha);
}
