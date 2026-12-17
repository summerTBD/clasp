/*
 * miniaudio implementation translation unit.
 * The public header is miniaudio 0.11.26 (public domain / MIT-0).
 * stb_vorbis is included so Ogg Vorbis files can be decoded too.
 */
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
