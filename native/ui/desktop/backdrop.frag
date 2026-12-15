#version 450
// SDL GPU fragment conventions. The source is the quad's normal texture.
// box.xy is the source origin and box.zw is the extent of the filter.
// pass = (horizontal, radius, destination x, destination y).
layout(set = 2, binding = 0) uniform sampler2D pixels;
layout(set = 3, binding = 0, std140) uniform Params {
    ivec4 box;
    ivec4 pass;
};
layout(location = 0) out vec4 outputColor;

void main() {
    ivec2 point = ivec2(gl_FragCoord.xy) - pass.zw;
    int edge = pass.x == 1 ? point.x : point.y;
    int extent = pass.x == 1 ? box.z : box.w;
    int low = max(-pass.y, -edge);
    int high = min(pass.y, extent - 1 - edge);
    ivec2 axis = ivec2(pass.x, 1 - pass.x);
    uvec4 sum = uvec4(0);
    for (int i = low; i <= high; ++i) {
        vec4 sampleColor = texelFetch(pixels, point + box.xy + axis * i, 0);
        sum += uvec4(sampleColor * 255.0 + 0.5);
    }
    // Match the integer rounding of each separate CPU pass, alpha included.
    uint count = uint(high - low + 1);
    outputColor = vec4((sum + count / 2u) / count) * (1.0 / 255.0);
}
