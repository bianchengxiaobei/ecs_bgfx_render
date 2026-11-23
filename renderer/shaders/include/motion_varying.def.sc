vec3 a_position : POSITION;
vec4 a_texcoord2 : TEXCOORD2;
vec4 a_texcoord3 : TEXCOORD3;
vec3 a_texcoord4 : TEXCOORD4;

vec4 v_currentClip : TEXCOORD0 = vec4(0.0, 0.0, 0.0, 1.0);
vec4 v_prevClip    : TEXCOORD1 = vec4(0.0, 0.0, 0.0, 1.0);
