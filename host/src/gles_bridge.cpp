#include "gles_bridge.h"
#include "host_paths.h"
#include <climits>
#include <cstdlib>
#include <unistd.h>
#include <mach-o/dyld.h>
#include <SDL3/SDL.h>
#include <log.h>
#include <stdexcept>
#include <vector>
#include <cstring>
#include <dlfcn.h>

namespace {
const char* const kAnglePlatform = "ANGLE_DEFAULT_PLATFORM";
SDL_Window* g_window = nullptr;
SDL_GLContext g_ctx = nullptr;
typedef void (*PFN_glReadPixels)(int, int, int, int, unsigned, unsigned, void*);
}

namespace GlesBridge {

void initVideo() {
    static bool done = false;
    if(done)
        return;
    // Use ANGLE (OpenGL ES on Metal) instead of Apple's deprecated desktop OpenGL. The app carries it in
    // Contents/Frameworks (HostPaths::angleDir). ANGLE has to be asked for Metal: left to choose, it draws through
    // that same old OpenGL, which waits for the graphics chip at nearly every draw (a full town ran at 20 frames a
    // second). It reads this when the display opens; one already set (a test) stays.
    setenv(kAnglePlatform, "metal", 0);
    std::string angle = HostPaths::angleDir();
    std::string glesPath = angle + "/libGLESv2.dylib";
    std::string eglPath = angle + "/libEGL.dylib";
    // ANGLE's install names are "./libGLESv2.dylib" / "./libEGL.dylib" (relative to the working directory),
    // so libEGL can't find its libGLESv2 dependency on its own. Load libGLESv2 by absolute path first; dyld
    // then matches the dependency by install name.
    if(!dlopen(glesPath.c_str(), RTLD_NOW | RTLD_GLOBAL))
        throw std::runtime_error(std::string("Could not load ANGLE libGLESv2: ") + dlerror());
    if(!dlopen(eglPath.c_str(), RTLD_NOW | RTLD_GLOBAL))
        throw std::runtime_error(std::string("Could not load ANGLE libEGL: ") + dlerror());
    // SDL3 reads both library paths from the environment, through its own copy of it that it snapshots on
    // the first SDL call. Set them in the process environment before any SDL call, and in SDL's copy too.
    setenv("SDL_VIDEO_GL_DRIVER", glesPath.c_str(), 1);
    setenv("SDL_VIDEO_EGL_DRIVER", eglPath.c_str(), 1);
    SDL_Environment* sdlEnv = SDL_GetEnvironment();
    SDL_SetEnvironmentVariable(sdlEnv, "SDL_VIDEO_GL_DRIVER", glesPath.c_str(), true);
    SDL_SetEnvironmentVariable(sdlEnv, "SDL_VIDEO_EGL_DRIVER", eglPath.c_str(), true);
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
    SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");

    if(!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
        throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
    done = true;
}

SDL_Window* open(const Options& opts) {
    initVideo();

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if(opts.fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN;
    if(opts.hidden)
        flags |= SDL_WINDOW_HIDDEN;
    std::string why;
    auto create = [&] {
        g_window = SDL_CreateWindow(opts.title.c_str(), opts.width, opts.height, flags);
        if(!g_window) {
            why = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
            return false;
        }
        g_ctx = SDL_GL_CreateContext(g_window);
        if(!g_ctx) {
            why = std::string("Could not create OpenGL ES context: ") + SDL_GetError();
            SDL_DestroyWindow(g_window);
            g_window = nullptr;
            return false;
        }
        return true;
    };
    if(!create()) {
        // Slower, but it plays: ANGLE's own choice.
        const char* asked = getenv(kAnglePlatform);
        Log::warn("GLES", "Can't draw with %s (%s): trying ANGLE's own choice", asked ? asked : "ANGLE", why.c_str());
        unsetenv(kAnglePlatform);
        if(!create())
            throw std::runtime_error(why);
    }
    SDL_GL_MakeCurrent(g_window, g_ctx);
    SDL_GL_SetSwapInterval(1);

    typedef const unsigned char* (*PFN_glGetString)(unsigned);
    auto glGetString = (PFN_glGetString)SDL_GL_GetProcAddress("glGetString");
    if(glGetString) {
        Log::info("GLES", "Renderer: %s", glGetString(0x1F01));
        Log::info("GLES", "Version:  %s", glGetString(0x1F02));
    }
    return g_window;
}

void* getProcAddress(const char* name) {
    return (void*)SDL_GL_GetProcAddress(name);
}

void swap() {
    SDL_GL_SwapWindow(g_window);
}

void drawableSize(int& w, int& h) {
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

bool dumpFramePNG(const std::string& path, int w, int h) {
    auto glReadPixels = (PFN_glReadPixels)SDL_GL_GetProcAddress("glReadPixels");
    if(!glReadPixels)
        return false;
    std::vector<unsigned char> px((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, px.data());
    // GL rows are bottom-up; flip.
    std::vector<unsigned char> flipped(px.size());
    for(int y = 0; y < h; y++)
        memcpy(&flipped[(size_t)y * w * 4], &px[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
    SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ABGR8888, flipped.data(), w * 4);
    if(!s)
        return false;
    bool ok = SDL_SaveBMP(s, path.c_str());  // converted to PNG by the caller with sips
    SDL_DestroySurface(s);
    return ok;
}

bool readPixel(int x, int y, unsigned char rgba[4]) {
    auto glReadPixels = (PFN_glReadPixels)SDL_GL_GetProcAddress("glReadPixels");
    int w = 0, h = 0;
    drawableSize(w, h);
    if(!glReadPixels || x < 0 || y < 0 || x >= w || y >= h)
        return false;
    glReadPixels(x, h - 1 - y, 1, 1, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, rgba);
    return true;
}

void close() {
    if(g_ctx)
        SDL_GL_DestroyContext(g_ctx);
    if(g_window)
        SDL_DestroyWindow(g_window);
    g_ctx = nullptr;
    g_window = nullptr;
    SDL_Quit();
}

}  // namespace GlesBridge
