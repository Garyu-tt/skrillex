// SPDX-License-Identifier: GPL-3.0-or-later
#version 460

const vec2 smoke_positions[3] = vec2[](
    vec2(-0.72,  0.62),
    vec2( 0.00, -0.70),
    vec2( 0.72,  0.62)
);

const vec3 smoke_colors[3] = vec3[](
    vec3(0.98, 0.22, 0.70),
    vec3(0.12, 0.92, 0.96),
    vec3(1.00, 0.82, 0.16)
);

layout(location = 0) out vec3 vertex_color;

void main()
{
    gl_Position = vec4(smoke_positions[gl_VertexID], 0.0, 1.0);
    vertex_color = smoke_colors[gl_VertexID];
}
