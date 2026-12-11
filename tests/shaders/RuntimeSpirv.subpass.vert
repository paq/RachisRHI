#version 450

layout(set = 0, binding = 13) uniform Tint
{
    vec4 tint;
};

layout(location = 0) out vec4 vertexColor;

void main()
{
    const vec2 positions[3] = vec2[](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    vec2 pos = positions[gl_VertexIndex];
    gl_Position = vec4(pos.x, 0.5 * pos.y + 0.5, 0.0, 1.0);
    vertexColor = tint;
}
