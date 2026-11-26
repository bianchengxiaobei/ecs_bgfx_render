$input v_pickColor

#include "common/common.sc"

void main()
{
    gl_FragColor = vec4(v_pickColor.rgb, 1.0);
}
