#include "test_script.h"
#include <log.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {

const char* TAG = "Script";

bool isFraction(const std::string& a, const std::string& b) {
    return atof(a.c_str()) <= 1.0 && atof(b.c_str()) <= 1.0;
}
int coord(const std::string& v, int size, bool frac) {
    double d = atof(v.c_str());
    return (int)std::lround(frac ? d * size : d);
}
std::string lower(std::string s) {
    for(auto& c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if(a == std::string::npos)
        return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

}  // namespace

void TestScript::parseLine(std::string line) {
    auto hash = line.find('#');
    if(hash != std::string::npos)
        line = line.substr(0, hash);
    std::istringstream ss(line);
    std::vector<std::string> toks;
    std::string t;
    while(ss >> t)
        toks.push_back(t);
    if(toks.empty())
        return;
    if((toks[0] == "pick" || toks[0] == "text" || toks[0] == "stats") && toks.size() > 2) {
        // The rest of the line is one answer, or a name.
        std::string rest = trim(line.substr(line.find(toks[0]) + toks[0].size()));
        toks.resize(1);
        toks.push_back(rest);
    }
    lines_.push_back(toks);
}

bool TestScript::readNew() {
    std::ifstream f(path_, std::ios::binary);
    if(!f)
        return false;
    f.seekg(0, std::ios::end);
    std::streamoff size = f.tellg();
    if(size > readOffset_) {
        std::string chunk((size_t)(size - readOffset_), '\0');
        f.seekg(readOffset_);
        f.read(&chunk[0], (std::streamsize)chunk.size());
        readOffset_ = size;
        partial_ += chunk;
        size_t nl;
        while((nl = partial_.find('\n')) != std::string::npos) {
            parseLine(partial_.substr(0, nl));
            partial_.erase(0, nl + 1);
        }
    }
    return true;
}

bool TestScript::load(const std::string& path, Hooks hooks, bool follow) {
    path_ = path;
    follow_ = follow;
    if(!readNew()) {
        Log::error(TAG, "Can't read the script %s", path.c_str());
        return false;
    }
    if(!follow_ && !partial_.empty()) {
        parseLine(partial_);  // a last line without a newline
        partial_.clear();
    }
    int depth = 0;
    for(auto& l : lines_) {
        if(l[0] == "if")
            depth++;
        else if(l[0] == "end" && --depth < 0)
            break;
    }
    if(depth != 0 && !follow_) {
        Log::error(TAG, "%s: every 'if' needs one 'end'", path.c_str());
        lines_.clear();
        return false;
    }
    h_ = std::move(hooks);
    loaded_ = true;
    waitUntil_ = Clock::now();
    Log::info(TAG, "Loaded %zu steps from %s%s", lines_.size(), path.c_str(),
              follow_ ? " (following: steps added to the file later run too)" : "");
    return true;
}

void TestScript::beforeFrame(int w, int h) {
    if(!loaded_)
        return;
    auto now = Clock::now();
    if(gesture_ == TAP) {
        // Down on one frame, up a few frames later, like a finger.
        if(++frames_ >= 3) {
            h_.release(x1_, y1_, 0);
            gesture_ = NONE;
        }
        return;
    }
    if(gesture_ == DRAG) {
        double t = std::chrono::duration<double>(now - start_).count() / std::max(0.05, secs_);
        t = std::min(t, 1.0);
        int x = (int)std::lround(x1_ + (x2_ - x1_) * t), y = (int)std::lround(y1_ + (y2_ - y1_) * t);
        if(x != lastX_ || y != lastY_) {
            h_.move(x, y, lastX_, lastY_, 0);
            lastX_ = x;
            lastY_ = y;
        }
        if(t >= 1.0) {
            h_.release(x, y, 0);
            gesture_ = NONE;
        }
        return;
    }
    if(colorWait_)
        return;
    if(follow_ && pos_ >= lines_.size() && now >= nextPoll_) {
        nextPoll_ = now + std::chrono::milliseconds(200);
        readNew();
    }
    while(pos_ < lines_.size() && now >= waitUntil_) {
        const auto& L = lines_[pos_++];
        const std::string& op = L[0];
        auto arg = [&](size_t i) { return i < L.size() ? L[i] : std::string(); };
        if(op == "wait") {
            double s = atof(arg(1).c_str());
            waitUntil_ = now + std::chrono::milliseconds((long long)(s * 1000));
            Log::info(TAG, "wait %.1fs", s);
            return;
        } else if(op == "tap" && L.size() >= 3) {
            bool frac = isFraction(L[1], L[2]);
            x1_ = coord(L[1], w, frac);
            y1_ = coord(L[2], h, frac);
            Log::info(TAG, "tap %d,%d", x1_, y1_);
            h_.press(x1_, y1_, 0);
            gesture_ = TAP;
            frames_ = 0;
            return;
        } else if(op == "drag" && L.size() >= 5) {
            bool frac = isFraction(L[1], L[2]) && isFraction(L[3], L[4]);
            x1_ = coord(L[1], w, frac);
            y1_ = coord(L[2], h, frac);
            x2_ = coord(L[3], w, frac);
            y2_ = coord(L[4], h, frac);
            secs_ = L.size() > 5 ? atof(L[5].c_str()) : 0.6;
            Log::info(TAG, "drag %d,%d -> %d,%d over %.1fs", x1_, y1_, x2_, y2_, secs_);
            h_.press(x1_, y1_, 0);
            lastX_ = x1_;
            lastY_ = y1_;
            start_ = now;
            gesture_ = DRAG;
            return;
        } else if((op == "waitcolor" || op == "if") && L.size() >= 6) {
            colorOptional_ = op == "if";
            if(colorOptional_)
                skipTo_ = matchingEnd(pos_);
            cx_ = L[1];
            cy_ = L[2];
            unsigned v = (unsigned)strtoul(L[3].c_str(), nullptr, 16);
            color_[0] = (v >> 16) & 0xFF;
            color_[1] = (v >> 8) & 0xFF;
            color_[2] = v & 0xFF;
            tol_ = atoi(L[4].c_str());
            colorDeadline_ = now + std::chrono::milliseconds((long long)(atof(L[5].c_str()) * 1000));
            colorLog_ = now;
            colorWait_ = true;
            Log::info(TAG, "%s %s,%s %s (+-%d) up to %ss", op.c_str(), cx_.c_str(), cy_.c_str(), L[3].c_str(), tol_,
                      L[5].c_str());
            return;
        } else if(op == "wheel" && L.size() >= 4) {
            bool frac = isFraction(L[1], L[2]);
            int x = coord(L[1], w, frac), y = coord(L[2], h, frac);
            float dy = (float)atof(L[3].c_str());
            Log::info(TAG, "wheel %d,%d %+.1f", x, y, dy);
            if(h_.wheel)
                h_.wheel(x, y, dy);
            return;  // one step per frame, so the game sees the fingers move between notches
        } else if(op == "magnify" && L.size() >= 2) {
            float m = (float)atof(L[1].c_str());
            Log::info(TAG, "magnify %+.2f", m);
            if(h_.magnify)
                h_.magnify(m);
            return;  // one step per frame, like the gesture's events
        } else if(op == "video" && L.size() >= 2) {
            int flags = L.size() >= 3 ? atoi(L[2].c_str()) : 0;
            Log::info(TAG, "video %s (flags %d)", L[1].c_str(), flags);
            if(h_.video)
                h_.video(L[1], flags);
            return;
        } else if(op == "window" && L.size() >= 2) {
            std::string what = L[1];
            for(size_t i = 2; i < L.size(); i++)  // "size W H": the window's new size, in points
                what += " " + L[i];
            Log::info(TAG, "window %s", what.c_str());
            if(h_.window)
                h_.window(what);
            return;
        } else if(op == "end") {
            // The end of an 'if' whose screen showed: carry on.
        } else if(op == "dump") {
            dumpName_ = arg(1);
        } else if(op == "stats") {
            if(h_.stats)
                h_.stats(arg(1));
        } else if(op == "pick") {
            picks_.push_back(arg(1));
        } else if(op == "text") {
            texts_.push_back(arg(1));
        } else if(op == "alert") {
            alerts_.push_back(atoi(arg(1).c_str()));
        } else if(op == "back") {
            Log::info(TAG, "back");
            h_.back();
            return;
        } else if(op == "quit") {
            Log::info(TAG, "quit");
            h_.quit();
            return;
        } else {
            Log::warn(TAG, "Unknown or incomplete step: %s", op.c_str());
        }
    }
}

void TestScript::afterRender(int w, int h) {
    if(!loaded_)
        return;
    if(!dumpName_.empty()) {
        h_.dump(dumpName_);
        Log::info(TAG, "dump %s", dumpName_.c_str());
        dumpName_.clear();
    }
    if(!colorWait_)
        return;
    auto now = Clock::now();
    if(now < nextSample_)
        return;  // reading a pixel back stalls the GPU, so a few times a second is plenty
    nextSample_ = now + std::chrono::milliseconds(250);
    bool frac = isFraction(cx_, cy_);
    unsigned char px[4] = {0, 0, 0, 0};
    bool ok = h_.readPixel(coord(cx_, w, frac), coord(cy_, h, frac), px);
    bool match = ok && std::abs(px[0] - color_[0]) <= tol_ && std::abs(px[1] - color_[1]) <= tol_ &&
                 std::abs(px[2] - color_[2]) <= tol_;
    if(match) {
        Log::info(TAG, "%s matched (%02X%02X%02X)", colorOptional_ ? "if" : "waitcolor", px[0], px[1], px[2]);
        colorWait_ = false;
    } else if(now >= colorDeadline_ && colorOptional_) {
        Log::info(TAG, "if: not showing (the pixel is %02X%02X%02X), skipping %zu steps", px[0], px[1], px[2],
                  skipTo_ - pos_);
        colorWait_ = false;
        pos_ = skipTo_;
    } else if(now >= colorDeadline_) {
        // The screen isn't what the next steps expect: stop rather than tap blind.
        Log::warn(TAG, "waitcolor timed out (the pixel is %02X%02X%02X): stopping the script", px[0], px[1], px[2]);
        colorWait_ = false;
        pos_ = lines_.size();
        h_.dump("script-stopped");
        h_.quit();
    } else if(now - colorLog_ >= std::chrono::seconds(5)) {
        Log::info(TAG, "waitcolor: %02X%02X%02X so far", px[0], px[1], px[2]);
        colorLog_ = now;
    }
}

size_t TestScript::matchingEnd(size_t from) const {
    int depth = 1;
    for(size_t i = from; i < lines_.size(); i++) {
        if(lines_[i][0] == "if")
            depth++;
        else if(lines_[i][0] == "end" && --depth == 0)
            return i + 1;
    }
    return lines_.size();
}

bool TestScript::answer(const GameJava::Dialog& d, int& index, std::string& text) {
    if(!loaded_)
        return false;
    switch(d.kind) {
    case GameJava::Dialog::ALERT:
        if(alerts_.empty())
            return false;
        index = alerts_.front();
        alerts_.pop_front();
        if(index < 0 || index >= (int)d.buttons.size())
            index = 0;
        Log::info(TAG, "pop-up: pressing \"%s\"", d.buttons.empty() ? "" : d.buttons[index].c_str());
        return true;
    case GameJava::Dialog::KEYBOARD:
        if(texts_.empty())
            return false;
        text = texts_.front();
        texts_.pop_front();
        Log::info(TAG, "text box: typing \"%s\"", text.c_str());
        return true;
    case GameJava::Dialog::PICKER: {
        if(picks_.empty())
            return false;
        std::string want = lower(trim(picks_.front()));
        picks_.pop_front();
        index = -1;
        for(size_t i = 0; i < d.choices.size(); i++)
            if(lower(trim(d.choices[i])) == want) {
                index = (int)i;
                break;
            }
        if(index < 0 && !want.empty() && std::all_of(want.begin(), want.end(), [](char c) { return isdigit((unsigned char)c); })) {
            int n = atoi(want.c_str());
            if(n >= 0 && n < (int)d.choices.size())
                index = n;
        }
        if(index < 0) {
            Log::warn(TAG, "picker: no choice called \"%s\"; keeping choice %d", want.c_str(), d.selected);
            index = d.selected;
        } else {
            Log::info(TAG, "picker: choosing \"%s\" (#%d)", d.choices[index].c_str(), index);
        }
        return true;
    }
    default:
        return false;
    }
}
