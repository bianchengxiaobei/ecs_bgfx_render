#ifndef HBG_LIGHTMAP_SETS_SC
#define HBG_LIGHTMAP_SETS_SC

// Per-pass group metadata mirrors the asset::LightmapSet used by the renderer:
// index is local to u_pass_lightmapGroupParams.x, x = packed layer stride,
// y = has direction layers, z = has shadow-mask layers.
vec4 hbgLightmapSetParams(int lightmapSet)
{
    if (lightmapSet == 1) return u_pass_lightmapSetParams[1];
    if (lightmapSet == 2) return u_pass_lightmapSetParams[2];
    if (lightmapSet == 3) return u_pass_lightmapSetParams[3];
    if (lightmapSet == 4) return u_pass_lightmapSetParams[4];
    if (lightmapSet == 5) return u_pass_lightmapSetParams[5];
    if (lightmapSet == 6) return u_pass_lightmapSetParams[6];
    if (lightmapSet == 7) return u_pass_lightmapSetParams[7];
    return u_pass_lightmapSetParams[0];
}

#endif // HBG_LIGHTMAP_SETS_SC