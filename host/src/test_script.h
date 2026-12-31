#pragma once
#include "java/game_java.h"
#include <chrono>
#include <deque>
#include <functional>
#include <string>
#include <vector>

// Test scripts (--script FILE): drive the game without a person, to check whole flows end to end.
// One step per line; '#' starts a comment. Coordinates are framebuffer pixels, or fractions of the
// framebuffer when both numbers are at most 1.
//   wait S                          pause S seconds
//   waitcolor X Y RRGGBB TOL S      wait (at most S seconds) until the pixel at X,Y is within TOL of the color;
//                                   if it never is, the script stops and the game quits (no blind taps)
//   if X Y RRGGBB TOL S             the same wait, for a screen only some launches show: if the color shows,
//     ...                           the steps up to the matching 'end' run; if not, they are skipped
//   end
//   tap X Y                         touch and release
//   drag X1 Y1 X2 Y2 [S]            touch, move there over S seconds (default 0.6), release
//   wheel X Y DY                    scroll DY notches with the mouse at X,Y, like a real mouse wheel (up zooms in)
//   magnify M                       a trackpad pinch of M (as macOS reports it: > 0 spreads the fingers, zooms in)
//   window minimize|restore         minimize or restore the window for real (the game pauses and resumes)
//   window blur|focus               tell the game its window lost or regained focus
//   window size W H                 resize the window to W x H points (the game lays itself out again)
//   window about                    open the About window as the app menu does, log what it shows, close it
//   window manage                   choose Manage The Thumbsons in the app menu; the window logs what it shows and
//                                   closes itself with its Done button
//   window mods [JSON]              choose Mods… in the app menu; the window logs what it shows, then closes itself,
//                                   or gathers the changes JSON gives ({"event":ID,"mods":{"donuts":N},"clear":true,"skip":H})
//                                   and presses Apply and Restart
//   video FILE [FLAGS]              ask for a video the way the game does (FILE in the game's content folder;
//                                   FLAGS bit 0 = skippable). The game is told when it ends, as on Android.
//   dump NAME                       save the next frame as NAME.bmp in the frames folder (logs/frames, or
//                                   --frames-dir)
//   stats NAME                      log how long the frames since the last 'stats' (or the start) took to draw
//   pick LABEL                      answer the next picker with the choice called LABEL (or an index)
//   text STRING                     answer the next text box
//   alert N                         press button N (0 = first) on the next pop-up
//   back                            the Back button
//   quit                            quit the way Cmd+Q does
class TestScript {
public:
    struct Hooks {
        std::function<void(int, int, int)> press;                 // x, y, pointer id
        std::function<void(int, int, int, int, int)> move;        // x, y, previous x, previous y, pointer id
        std::function<void(int, int, int)> release;               // x, y, pointer id
        std::function<void()> back;
        std::function<void()> quit;
        std::function<void(int, int, float)> wheel;               // x, y, notches (positive = up)
        std::function<void(float)> magnify;                       // trackpad pinch amount
        std::function<void(const std::string&)> window;           // minimize, restore, blur, focus
        std::function<void(const std::string&, int)> video;      // a video request, as the game makes one
        std::function<bool(int, int, unsigned char*)> readPixel;  // top-left origin, RGBA
        std::function<void(const std::string&)> dump;
        std::function<void(const std::string&)> stats;            // log the frame times since the last one
    };

    // follow: keep reading steps appended to the file while the game runs (--script-follow), to drive it live.
    bool load(const std::string& path, Hooks hooks, bool follow = false);
    bool active() const { return loaded_; }
    void beforeFrame(int w, int h);  // runs steps and touch gestures
    void afterRender(int w, int h);  // color waits and frame dumps (the frame is complete here)
    // An answer for one of the game's dialogs; false if the script has none queued for its kind (yet).
    bool answer(const GameJava::Dialog& d, int& index, std::string& text);

private:
    using Clock = std::chrono::steady_clock;
    enum Gesture { NONE, TAP, DRAG };

    bool loaded_ = false;
    Hooks h_;
    std::vector<std::vector<std::string>> lines_;
    size_t pos_ = 0;
    Clock::time_point waitUntil_{};

    size_t matchingEnd(size_t from) const;  // the step after the 'end' that closes the block starting at 'from'
    void parseLine(std::string line);
    bool readNew();  // parse the complete lines added to the file since the last read

    std::string path_;
    bool follow_ = false;
    std::streamoff readOffset_ = 0;
    std::string partial_;
    std::chrono::steady_clock::time_point nextPoll_{};

    bool colorWait_ = false;
    bool colorOptional_ = false;  // an 'if': on timeout, skip to skipTo_ instead of stopping
    size_t skipTo_ = 0;
    std::string cx_, cy_;
    unsigned char color_[3] = {0, 0, 0};
    int tol_ = 0;
    Clock::time_point colorDeadline_{}, colorLog_{}, nextSample_{};

    Gesture gesture_ = NONE;
    int x1_ = 0, y1_ = 0, x2_ = 0, y2_ = 0, lastX_ = 0, lastY_ = 0, frames_ = 0;
    double secs_ = 0;
    Clock::time_point start_{};

    std::deque<std::string> picks_, texts_;
    std::deque<int> alerts_;
    std::string dumpName_;
};
