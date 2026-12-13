#pragma once

#include "radio_engine.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fm {

struct OverlayState {
    bool   show = false;           // draw now (radio wheel open on the Custom song)
    double pos_s = 0, len_s = 0;   // song position / length, seconds
    float  x = 0, y = 0, w = 0, h = 0;   // bar rectangle, fractions of the game window
    float  text_size = 0.019f;     // time text height, fraction of the window height
    uint8_t fill[4] = {255, 140, 0, 255};     // RGBA, played part
    uint8_t back[4] = {255, 255, 255, 64};    // RGBA, rest of the bar
    // Volume: a vertical bar under the song bar, shown for a few seconds after a change.
    int    vol = 0;                // 0..100
    unsigned long long vol_ms = 0; // GetTickCount64() of the last change (0 = never)
    float  vol_hold_s = 2.0f;      // fully visible this long, then fades out
    float  vol_h = 0.085f;         // bar height, fraction of the window height
    // Shown for a few seconds above the song bar: "Source: <name>" after switching music source, or a
    // short message (e.g. a YouTube link added in game).
    std::string source;
    unsigned long long source_ms = 0;
    // "Now playing" card after skipping to another song: bottom left, above where the game shows the
    // vehicle's name. np_x = its left edge, np_y = its bottom edge (fractions of the screen).
    std::string np_title, np_artist;
    unsigned long long np_ms = 0;  // GetTickCount64() when it should show (0 = never)
    float np_hold_s = 4.0f;        // fully visible this long, then fades out over 0.5 s
    float np_x = 0.0165f, np_y = 0.695f;
    // Controls box (bottom left) while the radio wheel is open: title and (action, buttons) rows.
    bool wheel_open = false;
    bool xbox_names = false;      // button labels: Xbox (LT/RT) instead of PlayStation (L2/R2)
    int game_w = 0, game_h = 0;   // the game's output size (VISE's overlay draws in it); 0 = use the window
    std::string cur_title, cur_artist;   // the song now playing (centre block under the wheel)
    std::string controls_title;
    bool custom_branding = false;   // title gets the station logo and the word "controles"
    std::string vol_up, vol_down;   // button hints for the volume card ("~segure|@L|Y")
    std::vector<std::pair<std::string, std::string>> controls;
};

// The game's main window (null if not found).
void* overlay_game_window();
void overlay_start(LogFn log);
void overlay_stop();
void overlay_update(const OverlayState& s);

} // namespace fm
