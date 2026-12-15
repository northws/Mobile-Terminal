#version 450
vec2 vertices[] = vec2[](vec2(-0.9, -0.9), vec2(0.9, -0.9), vec2(0.0, 0.9));
void main() { gl_Position = vec4(vertices[gl_VertexIndex], 0.0, 1.0); }
