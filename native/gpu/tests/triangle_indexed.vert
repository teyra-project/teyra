#version 450
layout(location = 0) out vec4 vertex_color;
void main() {
    vec2 positions[3] = vec2[3](
        vec2(-0.75, -0.75),
        vec2(0.75, -0.75),
        vec2(0.0, 0.75));
    vertex_color = vec4(1.0, 0.0, 1.0, 1.0);
    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
}
