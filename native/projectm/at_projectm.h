/*
 * at_projectm: a small C API over libprojectM 4 (LGPL-2.1, loaded as its own shared library) for AudioTastic's
 * MilkDrop-style visualisation plugin (UI-11).
 *
 * Each instance owns a hidden OpenGL 3.3 core context (Windows: WGL on a hidden window + GLEW; macOS: CGL; Linux:
 * EGL, surfaceless or with a small pbuffer) and an off-screen framebuffer. projectM renders into that framebuffer
 * (projectM is patched to draw its final image into the framebuffer bound when the frame starts, see
 * patch_projectm.cmake), and the pixels are handed back as 32-bit BGRA, rows top to bottom. Nothing depends on the
 * UI toolkit's own renderer, and the same frames serve the player's window and casting to a TV.
 *
 * Threading: an instance may be used from any thread, but only from one thread at a time. Every call makes the
 * instance's context current for its duration and releases it afterwards.
 */
#ifndef AT_PROJECTM_H
#define AT_PROJECTM_H

#ifdef _WIN32
#  define AT_PM_EXPORT __declspec(dllexport)
#else
#  define AT_PM_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Raise when the API below changes; the .NET side checks it (ProjectMNative.ApiVersionExpected). */
#define AT_PM_API_VERSION 1

typedef struct at_pm at_pm;

AT_PM_EXPORT int at_pm_api_version(void);

/* projectM's version, e.g. "4.1.8" (static storage). */
AT_PM_EXPORT const char* at_pm_projectm_version(void);

/* Creates the context, the framebuffer and a projectM instance of width x height pixels. Returns NULL on failure
 * and writes a message to error (UTF-8, always terminated when error_size > 0). */
AT_PM_EXPORT at_pm* at_pm_create(int width, int height, char* error, int error_size);
AT_PM_EXPORT void at_pm_destroy(at_pm* pm);

/* The last error of this instance (empty when none); valid until the next call on it. */
AT_PM_EXPORT const char* at_pm_last_error(at_pm* pm);

/* Changes the frame size. Returns 1 on success, 0 on failure (see at_pm_last_error). */
AT_PM_EXPORT int at_pm_resize(at_pm* pm, int width, int height);

/* Adds audio: frames x channels interleaved floats (1 or 2 channels; more are mixed down by the caller). */
AT_PM_EXPORT void at_pm_add_pcm(at_pm* pm, const float* samples, unsigned int frames, int channels);

/* Renders one frame and copies it into bgra (width * height * 4 bytes, top row first). width and height must match
 * the instance's size. Returns 1 on success, 0 on failure. */
AT_PM_EXPORT int at_pm_render(at_pm* pm, unsigned char* bgra, int width, int height);

/* Loads a .milk preset (UTF-8 path). smooth = 1 blends from the current preset. Returns 1 when projectM accepted it;
 * a preset that fails to compile is reported later through at_pm_take_failure. */
AT_PM_EXPORT int at_pm_load_preset(at_pm* pm, const char* path, int smooth);

/* Folders projectM searches for textures that presets name (UTF-8 paths). */
AT_PM_EXPORT void at_pm_set_texture_paths(at_pm* pm, const char* const* paths, int count);

/* Behaviour. preset_seconds: how long a preset plays before projectM asks for the next one. */
AT_PM_EXPORT void at_pm_set_timing(at_pm* pm, double preset_seconds, double soft_cut_seconds);
AT_PM_EXPORT void at_pm_set_hard_cuts(at_pm* pm, int enabled, double min_seconds, float sensitivity);
AT_PM_EXPORT void at_pm_set_beat_sensitivity(at_pm* pm, float sensitivity);
AT_PM_EXPORT void at_pm_set_preset_locked(at_pm* pm, int locked);
AT_PM_EXPORT void at_pm_set_fps(at_pm* pm, int fps);
AT_PM_EXPORT void at_pm_set_mesh_size(at_pm* pm, int width, int height);

/* projectM asked for the next preset since the last call: 0 = no, 1 = yes (smooth), 2 = yes (hard cut). */
AT_PM_EXPORT int at_pm_take_switch_request(at_pm* pm);

/* A preset failed to load since the last call: copies "<file>: <message>" into buffer and returns 1, else 0. */
AT_PM_EXPORT int at_pm_take_failure(at_pm* pm, char* buffer, int buffer_size);

#ifdef __cplusplus
}
#endif

#endif
