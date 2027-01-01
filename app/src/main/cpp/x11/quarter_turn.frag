#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Pixel for pixel, so that the phone turning the result by 270 degrees clockwise shows the frame.
layout(set = 0, binding = 0) uniform texture2D frame;
layout(location = 0) out vec4 color;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    color = texelFetch(frame, ivec2(at.y, textureSize(frame, 0).y - 1 - at.x), 0);
}
