#version 450
#extension GL_EXT_shader_tile_image : require
layout(location = 0) tileImageEXT attachmentEXT before;
layout(location = 0) out vec4 color;
void main() { color = colorAttachmentReadEXT(before); }
