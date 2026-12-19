#pragma once
#include <string>

struct SDL_Window;

// Opens the game window with a real OpenGL ES 2 context, provided by ANGLE on Metal,
// and exposes it to the Android engine as "libGLESv2.so".
namespace GlesBridge {
    struct Options {
        int width = 1600;
        int height = 900;
        bool fullscreen = false;
        bool hidden = false;   // for headless probing
        std::string title = "The Thumbsons";
    };
    // Starts SDL's video with ANGLE: the app object, its menus and the Dock icon, but no window yet. open() calls
    // it too; calling it earlier lets other windows (setup) appear before the game's.
    void initVideo();
    SDL_Window* open(const Options& opts);
    void* getProcAddress(const char* name);
    void swap();
    void drawableSize(int& w, int& h);
    bool dumpFramePNG(const std::string& path, int w, int h);  // reads back the current frame
    bool readPixel(int x, int y, unsigned char rgba[4]);       // one pixel of the current frame (top-left origin)
    void close();
}
