#version 460
layout(location=0) in vec2 vUV;
layout(location=0) out vec4 outCol;

void main(){
    float r = length(vUV);
    if (r>1.0) discard;
    float alpha = smoothstep(1.0, 0.6, r);
    vec3 color = vec3(1.0, 0.9, 0.3);  // temp: will drive by speed later
    outCol = vec4(color*alpha, alpha); // premultiplied
}
