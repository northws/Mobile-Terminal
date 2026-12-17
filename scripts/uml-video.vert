#version 450

layout(push_constant) uniform Crop {
    vec4 rect;
} crop;

layout(location = 0) out vec2 uv;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(2.0 * p - 1.0, 0.0, 1.0);
    uv = crop.rect.xy + p * crop.rect.zw;
}
