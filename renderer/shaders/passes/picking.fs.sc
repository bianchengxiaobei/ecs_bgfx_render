#include "common/common.sc"

uniform vec4 u_pickId;
void main()
{
    gl_FragColor = u_pickId;
}
