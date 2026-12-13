#pragma once
// Spotify through the game's own sound: Windows records the Spotify app's audio (process loopback,
// Windows 10 2004+ / 11), its mixer volume is turned down to almost nothing so it isn't heard directly,
// and the recording, turned back up, goes into Custom's game feed like local music (car, speakers,
// direction, muffling, distance). Only the Spotify desktop app; a browser player plays directly.

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

// Spotify's mixer volume while it is recorded (-66 dB: not heard next to the game).
constexpr float kSpotifyQuietVolume = 0.0005f;

void spotcap_start(LogFn log);
void spotcap_stop();
// on: record Spotify into the game feed now; gain: Custom's volume factor (0..1).
void spotcap_set(bool on, float gain);
// True once a recording of Spotify works (false: not available, Spotify plays directly instead).
bool spotcap_ok();
// Extra loudness for Spotify through the game, in dB (Spotify evens out loudness, so it is quieter).
void spotcap_set_boost_db(float db);
// True if recording Spotify was tried and doesn't work here: Spotify then plays directly (full volume).
bool spotcap_failed();

} // namespace fm
