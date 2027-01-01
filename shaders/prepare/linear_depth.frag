/* linear_depth.frag -- The depth buffer as the view depths of the G-buffer, for what reads them after a forward frame
 */

#version 330 core

#include <wrap/view.glsl>

layout(location = 0) out float FragDepth;

uniform highp sampler2D uDepthTex;  // the depth buffer itself

void main()
{
    float depth = texelFetch(uDepthTex, ivec2(gl_FragCoord.xy), 0).r;
    FragDepth = depth < 1.0 ? V_LinearizeDepth(depth) : 65504.0;    // (the sky: what R3D_TARGET_DEPTH is cleared to)
}
