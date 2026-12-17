/*
 * Small C ABI wrapper around miniaudio's high-level engine.
 *
 * miniaudio objects such as ma_engine and ma_sound are very large transparent
 * structs, so the wrapper allocates them here and exposes a tiny C API to clasp.
 */
#include "miniaudio.h"

#ifdef _WIN32
#include <windows.h>
static void clasp_ma_sleep_ms(unsigned int ms)
{
    Sleep(ms);
}
#else
#include <unistd.h>
static void clasp_ma_sleep_ms(unsigned int ms)
{
    usleep(ms * 1000u);
}
#endif

typedef struct ClaspMaOptions {
    int volume; /* 0..100 */
    int loop;   /* non-zero = loop forever */
} ClaspMaOptions;

/*
 * Play one file and return when it has finished (or immediately on failure).
 * A loop option intentionally does not return; terminate the player with
 * Ctrl+C. Returns the miniaudio result code (0 = MA_SUCCESS).
 */
int clasp_ma_play(const char *path, ClaspMaOptions options)
{
    ma_engine engine;
    ma_sound  sound;
    ma_result result;
    ma_uint32 flags = 0;

    if (path == NULL) return (int)MA_INVALID_ARGS;

    result = ma_engine_init(NULL, &engine);
    if (result != MA_SUCCESS) return (int)result;

    if (options.loop != 0) flags |= MA_SOUND_FLAG_LOOPING;
    result = ma_sound_init_from_file(&engine, path, flags, NULL, NULL, &sound);
    if (result != MA_SUCCESS) {
        ma_engine_uninit(&engine);
        return (int)result;
    }

    if (options.volume < 0) options.volume = 0;
    if (options.volume > 100) options.volume = 100;
    ma_engine_set_volume(&engine, (float)options.volume / 100.0f);

    result = ma_sound_start(&sound);
    if (result == MA_SUCCESS) {
        while (ma_sound_at_end(&sound) == 0)
            clasp_ma_sleep_ms(10);
    }

    ma_sound_uninit(&sound);
    ma_engine_uninit(&engine);
    return (int)result;
}
