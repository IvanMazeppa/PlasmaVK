#version 460
layout(local_size_x=256) in;

struct Particle { vec4 pos; vec4 vel; };

layout(std430, binding=0) buffer Particles { Particle p[]; };

layout(push_constant) uniform PC {
    float dt;
    vec3 bounds;   // half-extent, e.g. (5,5,5)
} pc;

void main(){
    uint i = gl_GlobalInvocationID.x;
    p[i].pos.xyz += p[i].vel.xyz * pc.dt;

    // bounce on AABB
    for (int a=0;a<3;a++){
        if (p[i].pos[a] < -pc.bounds[a]) { p[i].pos[a] = -pc.bounds[a]; p[i].vel[a]*=-1.0; }
        if (p[i].pos[a] >  pc.bounds[a]) { p[i].pos[a] =  pc.bounds[a]; p[i].vel[a]*=-1.0; }
    }
}
