#version 460

layout(location = 0) out vec4 vertexColor;

void main()
{
    const vec2 positions[3] = vec2[](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));
    gl_Position = vec4(positions[gl_VertexIndex], 0, 1);
    vertexColor = gl_DrawID == 0 ? vec4(1, 0, 0, 1) : vec4(0, 1, 0, 1);
}
