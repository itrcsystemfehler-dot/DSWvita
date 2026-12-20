#include "audio.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

#include <psp2/audioout.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#include <vorbis/vorbisfile.h>

#include "common.hpp"

namespace audio {
namespace {

constexpr int OUT_RATE = 48000;
constexpr int GRAIN = 1024;  // frames per sceAudioOutOutput call
constexpr int MAX_VOICES = 12;

struct Sound {
    std::vector<int16_t> frames;  // interleaved stereo, 48 kHz
};

struct Voice {
    int sound = -1;
    size_t pos = 0;
    int volume = 0;  // 0..256
};

struct Music {
    OggVorbis_File vf;
    bool open = false;
    int channels = 2;
    long rate = OUT_RATE;
    int16_t buf[4096 * 2];
    int buf_frames = 0;
    double pos = 0.0;
};

SceKernelLwMutexWork g_lock;
SceUID g_thread = -1;
int g_port = -1;
volatile bool g_running = false;

std::vector<Sound> g_sounds;
Voice g_voices[MAX_VOICES];
Music g_music;
std::string g_music_path;       // currently playing
std::string g_pending_music;    // requested by the game thread
bool g_music_change = false;
int g_music_volume = 200;  // 0..256
int g_sound_volume = 256;

void lock() { sceKernelLockLwMutex(&g_lock, 1, nullptr); }
void unlock() { sceKernelUnlockLwMutex(&g_lock, 1); }

void close_music() {
    if (g_music.open) ov_clear(&g_music.vf);
    g_music.open = false;
    g_music.buf_frames = 0;
    g_music.pos = 0.0;
}

bool open_music(const std::string &path) {
    close_music();
    if (path.empty()) return false;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        log_printf("music: cannot open %s", path.c_str());
        return false;
    }
    if (ov_open_callbacks(f, &g_music.vf, nullptr, 0, OV_CALLBACKS_DEFAULT) != 0) {
        log_printf("music: %s is not an Ogg Vorbis file", path.c_str());
        fclose(f);
        return false;
    }
    vorbis_info *info = ov_info(&g_music.vf, -1);
    g_music.channels = info->channels;
    g_music.rate = info->rate;
    g_music.open = true;
    return true;
}

// Refills the decode buffer, looping at the end of the track.
bool refill_music() {
    char *dst = reinterpret_cast<char *>(g_music.buf);
    int want = static_cast<int>(sizeof(g_music.buf));
    int got = 0;
    int loops = 0;
    while (got < want) {
        int section;
        long n = ov_read(&g_music.vf, dst + got, want - got, 0, 2, 1, &section);
        if (n == 0) {
            if (++loops > 1) break;  // empty or broken file
            ov_raw_seek(&g_music.vf, 0);
            continue;
        }
        if (n < 0) continue;  // corrupt packet, skip
        got += static_cast<int>(n);
    }
    int frame_bytes = 2 * g_music.channels;
    g_music.buf_frames = got / frame_bytes;
    return g_music.buf_frames > 0;
}

inline int16_t clamp16(int v) {
    return static_cast<int16_t>(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
}

void mix(int16_t *out) {
    static int mixbuf[GRAIN * 2];
    memset(mixbuf, 0, sizeof(mixbuf));

    // The music belongs to this thread alone: it is opened and decoded
    // without the lock, so the game thread never waits for Vorbis or the
    // memory card when it starts a sound effect.
    lock();
    bool change = g_music_change;
    std::string next;
    if (change) {
        g_music_change = false;
        next = g_music_path = g_pending_music;
    }
    int music_volume = g_music_volume;
    unlock();
    if (change) open_music(next);
    if (g_music.open) {
        double step = static_cast<double>(g_music.rate) / OUT_RATE;
        int ch = g_music.channels;
        for (int i = 0; i < GRAIN; i++) {
            if (static_cast<int>(g_music.pos) >= g_music.buf_frames) {
                g_music.pos -= g_music.buf_frames;
                if (!refill_music()) {
                    close_music();
                    break;
                }
            }
            int idx = static_cast<int>(g_music.pos) * ch;
            int l = g_music.buf[idx];
            int r = ch > 1 ? g_music.buf[idx + 1] : l;
            mixbuf[i * 2] += (l * music_volume) >> 8;
            mixbuf[i * 2 + 1] += (r * music_volume) >> 8;
            g_music.pos += step;
        }
    }
    lock();
    for (Voice &v : g_voices) {
        if (v.sound < 0) continue;
        const std::vector<int16_t> &f = g_sounds[v.sound].frames;
        int vol = (v.volume * g_sound_volume) >> 8;
        for (int i = 0; i < GRAIN && v.pos + 1 < f.size(); i++, v.pos += 2) {
            mixbuf[i * 2] += (f[v.pos] * vol) >> 8;
            mixbuf[i * 2 + 1] += (f[v.pos + 1] * vol) >> 8;
        }
        if (v.pos + 1 >= f.size()) v.sound = -1;
    }
    unlock();

    for (int i = 0; i < GRAIN * 2; i++) out[i] = clamp16(mixbuf[i]);
}

int audio_thread(SceSize, void *) {
    static int16_t out[2][GRAIN * 2];
    int which = 0;
    while (g_running) {
        mix(out[which]);
        sceAudioOutOutput(g_port, out[which]);
        which ^= 1;
    }
    return sceKernelExitDeleteThread(0);
}

}  // namespace

bool init() {
    sceKernelCreateLwMutex(&g_lock, "dsw_audio", 0, 0, nullptr);
    g_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, GRAIN, OUT_RATE,
                                 SCE_AUDIO_OUT_MODE_STEREO);
    if (g_port < 0) {
        log_printf("audio: sceAudioOutOpenPort failed 0x%08X", g_port);
        return false;
    }
    int vols[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
    sceAudioOutSetVolume(g_port,
                         static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH |
                                                             SCE_AUDIO_VOLUME_FLAG_R_CH),
                         vols);
    g_running = true;
    // its own CPU core: the game runs on core 0
    g_thread = sceKernelCreateThread("dsw_audio", audio_thread, 0x10000100, 0x10000, 0, SCE_KERNEL_CPU_MASK_USER_1, nullptr);
    if (g_thread < 0 || sceKernelStartThread(g_thread, 0, nullptr) < 0) {
        log_printf("audio: cannot start thread");
        g_running = false;
        sceAudioOutReleasePort(g_port);
        g_port = -1;
        return false;
    }
    return true;
}

void shutdown() {
    if (g_port < 0) return;
    g_running = false;
    SceUInt timeout = 1000000;
    sceKernelWaitThreadEnd(g_thread, nullptr, &timeout);
    sceAudioOutReleasePort(g_port);
    g_port = -1;
    close_music();
}

void play_music(const std::string &path) {
    lock();
    if (path != g_music_path || (g_music_change && path != g_pending_music)) {
        g_pending_music = path;
        g_music_change = true;
    }
    unlock();
}

void stop_music() { play_music(""); }

int load_sound(const std::string &path) {
    if (path.empty()) return -1;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        log_printf("sound: cannot open %s", path.c_str());
        return -1;
    }
    OggVorbis_File vf;
    if (ov_open_callbacks(f, &vf, nullptr, 0, OV_CALLBACKS_DEFAULT) != 0) {
        fclose(f);
        log_printf("sound: %s is not an Ogg Vorbis file", path.c_str());
        return -1;
    }
    vorbis_info *info = ov_info(&vf, -1);
    int ch = info->channels;
    long rate = info->rate;
    std::vector<int16_t> raw;
    char buf[8192];
    int section;
    long n;
    while ((n = ov_read(&vf, buf, sizeof(buf), 0, 2, 1, &section)) != 0) {
        if (n < 0) continue;
        size_t old = raw.size();
        raw.resize(old + n / 2);
        memcpy(&raw[old], buf, static_cast<size_t>(n));
    }
    ov_clear(&vf);

    Sound s;
    size_t in_frames = raw.size() / ch;
    size_t out_frames = static_cast<size_t>(static_cast<double>(in_frames) * OUT_RATE / rate);
    s.frames.resize(out_frames * 2);
    for (size_t i = 0; i < out_frames; i++) {
        size_t src = static_cast<size_t>(static_cast<double>(i) * rate / OUT_RATE);
        if (src >= in_frames) src = in_frames - 1;
        int16_t l = raw[src * ch];
        int16_t r = ch > 1 ? raw[src * ch + 1] : l;
        s.frames[i * 2] = l;
        s.frames[i * 2 + 1] = r;
    }
    lock();
    g_sounds.push_back(std::move(s));
    int handle = static_cast<int>(g_sounds.size()) - 1;
    unlock();
    return handle;
}

void play_sound(int handle, float volume) {
    if (handle < 0 || g_port < 0) return;
    lock();
    // Take a free voice, otherwise steal the one that has played longest.
    Voice *pick = nullptr;
    for (Voice &v : g_voices) {
        if (v.sound < 0) {
            pick = &v;
            break;
        }
        if (!pick || v.pos > pick->pos) pick = &v;
    }
    pick->sound = handle;
    pick->pos = 0;
    pick->volume = static_cast<int>(volume * 256.0f);
    unlock();
}

void set_music_volume(float v) { g_music_volume = static_cast<int>(v * 256.0f); }
void set_sound_volume(float v) { g_sound_volume = static_cast<int>(v * 256.0f); }

}  // namespace audio
