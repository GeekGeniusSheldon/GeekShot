// The scene's colour as a storage image's format (gpu/vk/rt_scene_format.h): the game's B10G11R11, or with SCENE_RGBA16F the
// RGBA16F scene buffer of Native HDR. The same linear light either way, past 1 included (the tone map runs after); a pass that
// writes the scene keeps its alpha as it was (the B10G11R11 build reads 1 there).
#ifdef SCENE_RGBA16F
#define RT_SCENE_FORMAT rgba16f
#else
#define RT_SCENE_FORMAT r11f_g11f_b10f
#endif
