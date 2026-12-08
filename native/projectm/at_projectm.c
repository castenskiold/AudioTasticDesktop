/* UI-11: see at_projectm.h. */
#include "at_projectm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <GL/glew.h>
#  include <GL/wglew.h>
#elif defined(__APPLE__)
#  define GL_SILENCE_DEPRECATION
#  include <OpenGL/OpenGL.h>
#  include <OpenGL/gl3.h>
#else
#  define GL_GLEXT_PROTOTYPES
#  include <EGL/egl.h>
#  include <EGL/eglext.h>
#  include <GL/gl.h>
#  include <GL/glext.h>
#endif

#include <projectM-4/projectM.h>

struct at_pm
{
#if defined(_WIN32)
    HWND window;
    HDC dc;
    HGLRC context;
#elif defined(__APPLE__)
    CGLContextObj context;
#else
    EGLDisplay display;
    EGLContext context;
    EGLSurface surface; /* EGL_NO_SURFACE when the driver allows surfaceless contexts */
#endif
    projectm_handle projectm;
    GLuint framebuffer;
    GLuint color;
    int width;
    int height;
    unsigned char* row; /* one row, for flipping the read-back image */
    int switch_request;  /* 0 none, 1 smooth, 2 hard cut */
    int has_failure;
    char failure[1024];
    char error[512];
};

static void set_error(char* buffer, int size, const char* message)
{
    if (buffer != NULL && size > 0)
    {
        snprintf(buffer, (size_t)size, "%s", message);
    }
}

/* ---- the platform's hidden context ------------------------------------------------------------------------- */

#if defined(_WIN32)

static const wchar_t* WindowClass = L"AudioTasticProjectM";

static int create_context(at_pm* pm, char* error, int error_size)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = WindowClass;
    RegisterClassW(&wc); /* fails harmlessly when already registered */

    pm->window = CreateWindowExW(0, WindowClass, L"", WS_OVERLAPPEDWINDOW, 0, 0, 16, 16, NULL, NULL, instance, NULL);
    if (pm->window == NULL)
    {
        set_error(error, error_size, "could not create the hidden window for OpenGL");
        return 0;
    }
    pm->dc = GetDC(pm->window);

    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cAlphaBits = 8;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    int format = ChoosePixelFormat(pm->dc, &pfd);
    if (format == 0 || !SetPixelFormat(pm->dc, format, &pfd))
    {
        set_error(error, error_size, "no OpenGL pixel format");
        return 0;
    }

    /* A legacy context first, only to load wglCreateContextAttribsARB. */
    HGLRC legacy = wglCreateContext(pm->dc);
    if (legacy == NULL || !wglMakeCurrent(pm->dc, legacy))
    {
        set_error(error, error_size, "could not create an OpenGL context");
        return 0;
    }
    glewExperimental = GL_TRUE;
    glewInit();
    if (wglCreateContextAttribsARB == NULL)
    {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(legacy);
        set_error(error, error_size, "OpenGL 3.3 is not available (no graphics driver with modern OpenGL)");
        return 0;
    }
    const int attributes[] = {
        WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
        WGL_CONTEXT_MINOR_VERSION_ARB, 3,
        WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
        0};
    pm->context = wglCreateContextAttribsARB(pm->dc, NULL, attributes);
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(legacy);
    if (pm->context == NULL || !wglMakeCurrent(pm->dc, pm->context))
    {
        set_error(error, error_size, "OpenGL 3.3 core is not available");
        return 0;
    }
    /* GLEW's function pointers are process-wide; load them for the core context (GLEW 2 handles core profiles). */
    glewExperimental = GL_TRUE;
    GLenum glew = glewInit();
    while (glGetError() != GL_NO_ERROR)
    {
        /* glewInit may leave GL_INVALID_ENUM behind on core profiles */
    }
    if (glew != GLEW_OK)
    {
        set_error(error, error_size, "GLEW could not load the OpenGL functions");
        return 0;
    }
    return 1;
}

static int acquire(at_pm* pm)
{
    return wglMakeCurrent(pm->dc, pm->context) ? 1 : 0;
}

static void release(at_pm* pm)
{
    (void)pm;
    wglMakeCurrent(NULL, NULL);
}

static void destroy_context(at_pm* pm)
{
    if (pm->context != NULL)
    {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(pm->context);
    }
    if (pm->dc != NULL)
    {
        ReleaseDC(pm->window, pm->dc);
    }
    if (pm->window != NULL)
    {
        DestroyWindow(pm->window);
    }
}

#elif defined(__APPLE__)

static int create_context(at_pm* pm, char* error, int error_size)
{
    CGLPixelFormatAttribute attributes[] = {
        kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
        kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
        kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8,
        kCGLPFAAllowOfflineRenderers,
        (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj format = NULL;
    GLint count = 0;
    if (CGLChoosePixelFormat(attributes, &format, &count) != kCGLNoError || format == NULL)
    {
        set_error(error, error_size, "no OpenGL 3.2 core pixel format");
        return 0;
    }
    CGLError result = CGLCreateContext(format, NULL, &pm->context);
    CGLDestroyPixelFormat(format);
    if (result != kCGLNoError || CGLSetCurrentContext(pm->context) != kCGLNoError)
    {
        set_error(error, error_size, "could not create an OpenGL context");
        return 0;
    }
    return 1;
}

static int acquire(at_pm* pm)
{
    return CGLSetCurrentContext(pm->context) == kCGLNoError ? 1 : 0;
}

static void release(at_pm* pm)
{
    (void)pm;
    CGLSetCurrentContext(NULL);
}

static void destroy_context(at_pm* pm)
{
    if (pm->context != NULL)
    {
        CGLSetCurrentContext(NULL);
        CGLDestroyContext(pm->context);
    }
}

#else

static int create_context(at_pm* pm, char* error, int error_size)
{
    pm->display = EGL_NO_DISPLAY;
    pm->surface = EGL_NO_SURFACE;
    /* Prefer Mesa's surfaceless platform (no X11 or Wayland needed, e.g. in CI); else the default display. */
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get_platform_display != NULL)
    {
        pm->display = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    }
    if (pm->display == EGL_NO_DISPLAY || !eglInitialize(pm->display, NULL, NULL))
    {
        pm->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (pm->display == EGL_NO_DISPLAY || !eglInitialize(pm->display, NULL, NULL))
        {
            set_error(error, error_size, "no EGL display");
            return 0;
        }
    }
    if (!eglBindAPI(EGL_OPENGL_API))
    {
        set_error(error, error_size, "EGL has no desktop OpenGL");
        return 0;
    }
    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, EGL_DONT_CARE,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    if (!eglChooseConfig(pm->display, config_attributes, &config, 1, &count) || count < 1)
    {
        set_error(error, error_size, "no EGL configuration for OpenGL");
        return 0;
    }
    const EGLint context_attributes[] = {
        EGL_CONTEXT_MAJOR_VERSION_KHR, 3,
        EGL_CONTEXT_MINOR_VERSION_KHR, 3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR,
        EGL_NONE};
    pm->context = eglCreateContext(pm->display, config, EGL_NO_CONTEXT, context_attributes);
    if (pm->context == EGL_NO_CONTEXT)
    {
        set_error(error, error_size, "OpenGL 3.3 core is not available");
        return 0;
    }
    if (!eglMakeCurrent(pm->display, EGL_NO_SURFACE, EGL_NO_SURFACE, pm->context))
    {
        /* No surfaceless contexts: a tiny pbuffer instead (we render into our own framebuffer anyway). */
        const EGLint pbuffer_attributes[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        pm->surface = eglCreatePbufferSurface(pm->display, config, pbuffer_attributes);
        if (pm->surface == EGL_NO_SURFACE || !eglMakeCurrent(pm->display, pm->surface, pm->surface, pm->context))
        {
            set_error(error, error_size, "could not make the OpenGL context current");
            return 0;
        }
    }
    return 1;
}

static int acquire(at_pm* pm)
{
    return eglMakeCurrent(pm->display, pm->surface, pm->surface, pm->context) ? 1 : 0;
}

static void release(at_pm* pm)
{
    eglMakeCurrent(pm->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

static void destroy_context(at_pm* pm)
{
    if (pm->display != EGL_NO_DISPLAY)
    {
        eglMakeCurrent(pm->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (pm->surface != EGL_NO_SURFACE)
        {
            eglDestroySurface(pm->display, pm->surface);
        }
        if (pm->context != EGL_NO_CONTEXT)
        {
            eglDestroyContext(pm->display, pm->context);
        }
        /* The display is shared by the process; eglTerminate would end other instances' contexts. */
    }
}

#endif

/* ---- shared ------------------------------------------------------------------------------------------------- */

static void on_switch_requested(bool is_hard_cut, void* user_data)
{
    at_pm* pm = (at_pm*)user_data;
    pm->switch_request = is_hard_cut ? 2 : 1;
}

static void on_switch_failed(const char* preset_filename, const char* message, void* user_data)
{
    at_pm* pm = (at_pm*)user_data;
    snprintf(pm->failure, sizeof pm->failure, "%s: %s", preset_filename != NULL ? preset_filename : "(preset)",
             message != NULL ? message : "could not be loaded");
    pm->has_failure = 1;
}

/* (Re)creates the colour buffer and framebuffer for the current size; the context must be current. */
static int make_framebuffer(at_pm* pm)
{
    if (pm->framebuffer != 0)
    {
        glDeleteFramebuffers(1, &pm->framebuffer);
        glDeleteRenderbuffers(1, &pm->color);
        pm->framebuffer = 0;
        pm->color = 0;
    }
    glGenRenderbuffers(1, &pm->color);
    glBindRenderbuffer(GL_RENDERBUFFER, pm->color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, pm->width, pm->height);
    glGenFramebuffers(1, &pm->framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, pm->framebuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, pm->color);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    free(pm->row);
    pm->row = (unsigned char*)malloc((size_t)pm->width * 4);
    if (status != GL_FRAMEBUFFER_COMPLETE || pm->row == NULL)
    {
        set_error(pm->error, sizeof pm->error, "the off-screen framebuffer is incomplete");
        return 0;
    }
    return 1;
}

AT_PM_EXPORT int at_pm_api_version(void)
{
    return AT_PM_API_VERSION;
}

AT_PM_EXPORT const char* at_pm_projectm_version(void)
{
    /* projectm_get_version_string() reports the top-level CMake project's version when projectM is built as a
     * subproject, so the build passes the projectM tag instead. */
#ifdef AT_PROJECTM_VERSION
    return AT_PROJECTM_VERSION;
#else
    return "?";
#endif
}

AT_PM_EXPORT at_pm* at_pm_create(int width, int height, char* error, int error_size)
{
    if (width <= 0 || height <= 0)
    {
        set_error(error, error_size, "the size must be positive");
        return NULL;
    }
    at_pm* pm = (at_pm*)calloc(1, sizeof(at_pm));
    if (pm == NULL)
    {
        set_error(error, error_size, "out of memory");
        return NULL;
    }
    pm->width = width;
    pm->height = height;
    if (!create_context(pm, error, error_size))
    {
        destroy_context(pm);
        free(pm);
        return NULL;
    }
    pm->projectm = projectm_create();
    if (pm->projectm == NULL)
    {
        set_error(error, error_size, "projectM could not start (it needs OpenGL 3.3)");
        destroy_context(pm);
        free(pm);
        return NULL;
    }
    projectm_set_window_size(pm->projectm, (size_t)width, (size_t)height);
    projectm_set_preset_switch_requested_event_callback(pm->projectm, on_switch_requested, pm);
    projectm_set_preset_switch_failed_event_callback(pm->projectm, on_switch_failed, pm);
    if (!make_framebuffer(pm))
    {
        set_error(error, error_size, pm->error);
        at_pm_destroy(pm);
        return NULL;
    }
    release(pm);
    return pm;
}

AT_PM_EXPORT void at_pm_destroy(at_pm* pm)
{
    if (pm == NULL)
    {
        return;
    }
    if (acquire(pm))
    {
        if (pm->projectm != NULL)
        {
            projectm_destroy(pm->projectm);
        }
        if (pm->framebuffer != 0)
        {
            glDeleteFramebuffers(1, &pm->framebuffer);
            glDeleteRenderbuffers(1, &pm->color);
        }
    }
    destroy_context(pm);
    free(pm->row);
    free(pm);
}

AT_PM_EXPORT const char* at_pm_last_error(at_pm* pm)
{
    return pm != NULL ? pm->error : "";
}

AT_PM_EXPORT int at_pm_resize(at_pm* pm, int width, int height)
{
    if (pm == NULL || width <= 0 || height <= 0)
    {
        return 0;
    }
    if (width == pm->width && height == pm->height)
    {
        return 1;
    }
    if (!acquire(pm))
    {
        set_error(pm->error, sizeof pm->error, "could not make the OpenGL context current");
        return 0;
    }
    pm->width = width;
    pm->height = height;
    projectm_set_window_size(pm->projectm, (size_t)width, (size_t)height);
    int ok = make_framebuffer(pm);
    release(pm);
    return ok;
}

AT_PM_EXPORT void at_pm_add_pcm(at_pm* pm, const float* samples, unsigned int frames, int channels)
{
    if (pm == NULL || samples == NULL || frames == 0)
    {
        return;
    }
    projectm_pcm_add_float(pm->projectm, samples, frames, channels == 1 ? PROJECTM_MONO : PROJECTM_STEREO);
}

AT_PM_EXPORT int at_pm_render(at_pm* pm, unsigned char* bgra, int width, int height)
{
    if (pm == NULL || bgra == NULL || width != pm->width || height != pm->height)
    {
        return 0;
    }
    if (!acquire(pm))
    {
        set_error(pm->error, sizeof pm->error, "could not make the OpenGL context current");
        return 0;
    }
    /* projectM (patched) draws its final image into the framebuffer bound here. */
    glBindFramebuffer(GL_FRAMEBUFFER, pm->framebuffer);
    glViewport(0, 0, width, height);
    projectm_opengl_render_frame(pm->projectm);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, pm->framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, bgra);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLenum gl_error = glGetError();
    release(pm);

    /* OpenGL's rows run bottom to top: flip them, and make the image opaque (presets leave alpha undefined). */
    size_t stride = (size_t)width * 4;
    for (int y = 0; y < height / 2; y++)
    {
        unsigned char* top = bgra + (size_t)y * stride;
        unsigned char* bottom = bgra + (size_t)(height - 1 - y) * stride;
        memcpy(pm->row, top, stride);
        memcpy(top, bottom, stride);
        memcpy(bottom, pm->row, stride);
    }
    for (size_t i = 3; i < stride * (size_t)height; i += 4)
    {
        bgra[i] = 255;
    }
    if (gl_error != GL_NO_ERROR)
    {
        snprintf(pm->error, sizeof pm->error, "OpenGL error 0x%04X while rendering", (unsigned)gl_error);
    }
    return 1;
}

AT_PM_EXPORT int at_pm_load_preset(at_pm* pm, const char* path, int smooth)
{
    if (pm == NULL || path == NULL || !acquire(pm))
    {
        return 0;
    }
    projectm_load_preset_file(pm->projectm, path, smooth != 0);
    release(pm);
    return 1;
}

AT_PM_EXPORT void at_pm_set_texture_paths(at_pm* pm, const char* const* paths, int count)
{
    if (pm == NULL || !acquire(pm))
    {
        return;
    }
    projectm_set_texture_search_paths(pm->projectm, (const char**)paths, count > 0 ? (size_t)count : 0);
    release(pm);
}

AT_PM_EXPORT void at_pm_set_timing(at_pm* pm, double preset_seconds, double soft_cut_seconds)
{
    if (pm == NULL)
    {
        return;
    }
    projectm_set_preset_duration(pm->projectm, preset_seconds);
    projectm_set_soft_cut_duration(pm->projectm, soft_cut_seconds);
}

AT_PM_EXPORT void at_pm_set_hard_cuts(at_pm* pm, int enabled, double min_seconds, float sensitivity)
{
    if (pm == NULL)
    {
        return;
    }
    projectm_set_hard_cut_enabled(pm->projectm, enabled != 0);
    projectm_set_hard_cut_duration(pm->projectm, min_seconds);
    projectm_set_hard_cut_sensitivity(pm->projectm, sensitivity);
}

AT_PM_EXPORT void at_pm_set_beat_sensitivity(at_pm* pm, float sensitivity)
{
    if (pm != NULL)
    {
        projectm_set_beat_sensitivity(pm->projectm, sensitivity);
    }
}

AT_PM_EXPORT void at_pm_set_preset_locked(at_pm* pm, int locked)
{
    if (pm != NULL)
    {
        projectm_set_preset_locked(pm->projectm, locked != 0);
    }
}

AT_PM_EXPORT void at_pm_set_fps(at_pm* pm, int fps)
{
    if (pm != NULL && fps > 0)
    {
        projectm_set_fps(pm->projectm, fps);
    }
}

AT_PM_EXPORT void at_pm_set_mesh_size(at_pm* pm, int width, int height)
{
    if (pm == NULL || width <= 0 || height <= 0 || !acquire(pm))
    {
        return;
    }
    projectm_set_mesh_size(pm->projectm, (size_t)width, (size_t)height);
    release(pm);
}

AT_PM_EXPORT int at_pm_take_switch_request(at_pm* pm)
{
    if (pm == NULL)
    {
        return 0;
    }
    int request = pm->switch_request;
    pm->switch_request = 0;
    return request;
}

AT_PM_EXPORT int at_pm_take_failure(at_pm* pm, char* buffer, int buffer_size)
{
    if (pm == NULL || !pm->has_failure)
    {
        return 0;
    }
    set_error(buffer, buffer_size, pm->failure);
    pm->has_failure = 0;
    return 1;
}
