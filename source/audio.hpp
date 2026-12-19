// Small software mixer on top of sceAudioOut: one streamed Ogg music track
// plus a few one-shot sound effects, all decoded with libvorbisfile.
#pragma once

#include <string>

namespace audio {

bool init();
void shutdown();

// Streams an .ogg file in a loop. Playing the same path again is a no-op.
void play_music(const std::string &path);
void stop_music();

// Decodes the file once and keeps it in memory; returns a handle or -1.
int load_sound(const std::string &path);
void play_sound(int handle, float volume = 1.0f);

void set_music_volume(float v);
void set_sound_volume(float v);

}  // namespace audio
