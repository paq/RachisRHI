#version 450

layout(input_attachment_index = 0, set = 0, binding = 4) uniform subpassInput previousColor;
layout(set = 0, binding = 5) uniform sampler2D multiplier;
layout(location = 0) in vec4 vertexColor;
layout(location = 0) out vec4 outColor;

void main()
{
    outColor = subpassLoad(previousColor) * texture(multiplier, vec2(0.5)) * vertexColor;
}
