// SPDX-License-Identifier: GPL-3.0-or-later
#version 460

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(std430, binding = 0) buffer SmokeOutput {
    uint words[];
} smoke_output;

void main()
{
    uint index = gl_GlobalInvocationID.x;
    uint mixed = index * 0x01020305u + 0x2468ace0u;
    smoke_output.words[index] = mixed ^ 0x13579bdfu;
}
