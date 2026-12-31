/* depth_copy.frag -- Writes a depth texture into the bound depth attachment, texel for texel
 *
 * Only where a blit into a layer of a texture array fails (r3d_gles_layer_blits, external/gles/glad.h).
 */

#version 330 core

uniform sampler2D uSourceTex;   // depth values: no compare mode, no filter

void main()
{
    gl_FragDepth = texelFetch(uSourceTex, ivec2(gl_FragCoord.xy), 0).r;
}
