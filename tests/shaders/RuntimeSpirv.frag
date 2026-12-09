#version 450

layout(constant_id = 3) const float colorScale = 1.0;

layout(push_constant) uniform Push
{
    vec4 bias;
};

layout(location = 0) in vec4 vertexColor;
layout(location = 0) out vec4 outputColor;

void main()
{
    outputColor = vertexColor * colorScale + bias;
}
