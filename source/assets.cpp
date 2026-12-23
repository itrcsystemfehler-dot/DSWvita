#include "assets.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <png.h>
#ifdef __vita__
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>

#include "common.hpp"
#include "fx.hpp"
#include "trims.hpp"

namespace {
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

const TrimRow *find_trim(const std::string &name) {
    const TrimRow *end = kTrims + sizeof(kTrims) / sizeof(kTrims[0]);
    const TrimRow *it =
        std::lower_bound(kTrims, end, name, [](const TrimRow &r, const std::string &n) { return n.compare(r.name) > 0; });
    return it != end && name == it->name ? it : nullptr;
}

// RGBA pixels of a PNG (malloc), nullptr when it cannot be read.
unsigned char *read_png(const std::string &path, unsigned &w, unsigned &h) {
    png_image img;
    std::memset(&img, 0, sizeof img);
    img.version = PNG_IMAGE_VERSION;
    unsigned char *rgba = nullptr;
    if (png_image_begin_read_from_file(&img, path.c_str())) {
        img.format = PNG_FORMAT_RGBA;
        w = img.width;
        h = img.height;
        rgba = static_cast<unsigned char *>(std::malloc(static_cast<size_t>(PNG_IMAGE_SIZE(img))));
        if (rgba && !png_image_finish_read(&img, nullptr, rgba, 0, nullptr)) {
            std::free(rgba);
            rgba = nullptr;
        }
    }
    png_image_free(&img);
    return rgba;
}
}  // namespace

void Texture::place(float &x, float &y, float &w, float &h, float rad) const {
    if (!cut) return;
    // from the middle of the full rectangle to the middle of the picture
    float ox = (cx + cw / 2 - 0.5f) * w, oy = -(cy + ch / 2 - 0.5f) * h;
    float c = std::cos(rad), s = std::sin(rad);
    x += ox * c - oy * s;
    y += ox * s + oy * c;
    w *= cw;
    h *= ch;
}

unsigned Texture::alpha_at(int x, int y) const {
    if (!tex || x < 0 || y < 0 || x >= w || y >= h) return 0;
    if (vita2d_texture_get_format(tex) != SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR) return 255;
    const unsigned char *data = static_cast<const unsigned char *>(vita2d_texture_get_datap(tex));
    unsigned stride = vita2d_texture_get_stride(tex);
    return data[y * stride + x * 4 + 3];
}

bool Assets::load_manifest(std::string &error) {
    std::string text;
    std::string path = data_path("manifest.json");
    if (!read_file(path, text)) {
        error = "Missing " + path;
        return false;
    }
    std::string parse_error;
    manifest_ = Json::parse(text, &parse_error);
    if (!manifest_.is_object()) {
        error = "manifest.json is broken: " + parse_error;
        return false;
    }
    int format = manifest_["format"].integer(0);
    if (format != DATA_FORMAT_VERSION) {
        error = "manifest.json has format " + std::to_string(format) + ", this build needs " +
                std::to_string(DATA_FORMAT_VERSION) + ". Run the matching extractor again.";
        return false;
    }
    lower_names_.clear();
    for (const auto &kv : manifest_["textures"].members()) lower_names_[lower(kv.first)] = kv.first;
    log_printf("manifest: %u textures, %u sounds, %u music tracks",
               static_cast<unsigned>(manifest_["textures"].size()),
               static_cast<unsigned>(manifest_["sounds"].size()),
               static_cast<unsigned>(manifest_["music"].size()));
    return true;
}

std::string Assets::texture_path(const std::string &name) {
    std::string rel = manifest_["textures"][name].str();
    if (rel.empty()) {
        // pictures added by hand, without a manifest entry (e.g. the intro room)
        std::string extra = "gfx/extra/" + name + ".png";
        if (FILE *f = std::fopen(data_path(extra).c_str(), "rb")) {
            std::fclose(f);
            rel = extra;
        }
    }
    return rel.empty() ? std::string() : data_path(rel);
}

void Assets::store(const std::string &name, vita2d_texture *tex, int frames) {
    if (!tex) {
        log_printf("failed to load texture %s (out of memory or not a PNG?)", name.c_str());
        failed_[name] = true;
        return;
    }
    vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    Texture &t = cache_[name];
    t.tex = tex;
    t.w = static_cast<int>(vita2d_texture_get_width(tex));
    t.frames = std::max(1, frames);
    t.h = static_cast<int>(vita2d_texture_get_height(tex)) / t.frames;
    const TrimRow *trim = find_trim(name);
    t.cut = trim != nullptr;
    if (trim) {
        t.cx = trim->x;
        t.cy = trim->y;
        t.cw = trim->w;
        t.ch = trim->h;
    }
    t.scale = static_cast<float>(manifest_["scale"][name].num(1.0));
    if (t.scale <= 0.0f) t.scale = 1.0f;
}

const Texture *Assets::texture(const std::string &name) {
    if (name.empty()) return nullptr;
    auto it = cache_.find(name);
    if (it != cache_.end()) return &it->second;
    if (failed_.count(name)) return nullptr;
    std::string plain;
    if (fx::kind(name, &plain)) {
        // made by the worker; without one the plain picture has to do
        request(name);
        if (!pending_.count(name)) return texture(resolve(plain));
    }
    if (pending_.count(name)) {
        // asked for in the background: wait for it instead of loading it twice
        while (pending_.count(name)) {
            nap();
            poll();
        }
        it = cache_.find(name);
        return it != cache_.end() ? &it->second : nullptr;
    }

    std::string path = texture_path(name);
    if (path.empty()) {
        log_printf("texture '%s' is not in manifest.json", name.c_str());
        failed_[name] = true;
        return nullptr;
    }
    store(name, vita2d_load_PNG_file(path.c_str()));
    it = cache_.find(name);
    return it != cache_.end() ? &it->second : nullptr;
}

// A manifest name as written wins; otherwise the same name in other case
// (girl_12 and GIRL_12 are different pictures).
std::string Assets::resolve(const std::string &raw) const {
    if (!manifest_["textures"][raw].str().empty()) return raw;
    auto low = lower_names_.find(lower(raw));
    return low == lower_names_.end() ? raw : low->second;
}

void Assets::request(const std::string &raw, bool keep) {
    if (raw.empty()) return;
    const std::string name = resolve(raw);
    if (keep) persistent_[name] = true;
    if (cache_.count(name) || failed_.count(name) || pending_.count(name)) return;
    std::string plain;
    const int kind = fx::kind(name, &plain);
    std::string path = texture_path(kind ? resolve(plain) : name);
    if (path.empty()) return;  // texture() logs it when it is really used
    Job j;
    if (kind == 1) {
        const fx::Card *card = fx::card(plain);
        if (!card) return;
        if (card->mask) {
            j.mask = texture_path(card->mask);
            if (j.mask.empty()) return;
        }
        j.col[0] = card->r;
        j.col[1] = card->g;
        j.col[2] = card->b;
    }
    j.fx = kind;
    start_worker();
    if (!started_) return;  // no loader thread: texture() loads it when needed
    pending_.insert(name);
    requested_total_++;
    lock_.lock();
    j.name = name;
    j.path = path;
    todo_.push_back(std::move(j));
    lock_.unlock();
}

void Assets::poll() {
    std::vector<Job> got;
    lock_.lock();
    got.swap(done_);
    done_bytes_ = 0;
    lock_.unlock();
    for (Job &j : got) {
        pending_.erase(j.name);
        requested_done_++;
        // a picture libpng's simple reader cannot read: the normal loader
        store(j.name, j.rgba ? upload(j) : vita2d_load_PNG_file(j.path.c_str()), j.rgba ? fx::frames(j.fx) : 1);
        std::free(j.rgba);
    }
    if (pending_.empty()) requested_total_ = requested_done_ = 0;
}

bool Assets::busy() {
    poll();
    return !pending_.empty();
}

vita2d_texture *Assets::upload(const Job &j) {
    vita2d_texture *t = vita2d_create_empty_texture_format(j.w, j.h, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
    if (!t) return nullptr;
    unsigned char *dst = static_cast<unsigned char *>(vita2d_texture_get_datap(t));
    unsigned stride = vita2d_texture_get_stride(t);
    if (!dst) return t;
    for (unsigned y = 0; y < j.h; y++)
        std::memcpy(dst + static_cast<size_t>(y) * stride, j.rgba + static_cast<size_t>(y) * j.w * 4, j.w * 4);
    return t;
}

#ifdef __vita__
namespace {
int worker_entry(SceSize, void *argp) {
    (*static_cast<Assets **>(argp))->run_worker();
    return sceKernelExitDeleteThread(0);
}
}  // namespace
#endif

#ifdef __vita__
Assets::QueueLock::QueueLock() {
    sceKernelCreateLwMutex(reinterpret_cast<SceKernelLwMutexWork *>(work), "dsw_loader_lock", 0, 0, nullptr);
}
Assets::QueueLock::~QueueLock() { sceKernelDeleteLwMutex(reinterpret_cast<SceKernelLwMutexWork *>(work)); }
void Assets::QueueLock::lock() { sceKernelLockLwMutex(reinterpret_cast<SceKernelLwMutexWork *>(work), 1, nullptr); }
void Assets::QueueLock::unlock() { sceKernelUnlockLwMutex(reinterpret_cast<SceKernelLwMutexWork *>(work), 1); }
void Assets::nap() { sceKernelDelayThread(2000); }
#else
Assets::QueueLock::QueueLock() {}
Assets::QueueLock::~QueueLock() {}
void Assets::QueueLock::lock() { m.lock(); }
void Assets::QueueLock::unlock() { m.unlock(); }
void Assets::nap() { std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
#endif

void Assets::start_worker() {
    if (started_) return;
    started_ = true;
#ifdef __vita__
    // libpng needs more stack than a default thread has. Core 2 is free (game
    // on core 0); the second decoder shares core 1 with the audio thread at a
    // lower priority, so the sound never waits for it.
    static const int kMask[kWorkers] = {SCE_KERNEL_CPU_MASK_USER_2, SCE_KERNEL_CPU_MASK_USER_1};
    static const int kPrio[kWorkers] = {0x10000100, 0x10000110};
    int running = 0;
    for (int i = 0; i < kWorkers; i++) {
        vita_thread_[i] = sceKernelCreateThread(i ? "dsw_loader2" : "dsw_loader", worker_entry, kPrio[i], 0x100000, 0,
                                                kMask[i], nullptr);
        Assets *self = this;
        if (vita_thread_[i] < 0 || sceKernelStartThread(vita_thread_[i], sizeof self, &self) < 0) {
            log_printf("loader: cannot start thread %d (0x%08X)", i, static_cast<unsigned>(vita_thread_[i]));
            vita_thread_[i] = -1;
        } else {
            running++;
        }
    }
    if (!running) started_ = false;
#else
    for (int i = 0; i < kWorkers; i++) thread_[i] = std::thread([this] { worker(); });
#endif
}

void Assets::worker() {
    // decoded pictures waiting for the main thread plus those being decoded
    // stay under ~40 MB (the newlib heap is shared with the game); one
    // picture alone may be bigger
    constexpr size_t kCap = 40u * 1024 * 1024;
    for (;;) {
        Job j;
        lock_.lock();
        bool stop = stop_, have = !todo_.empty();
        if (have) {
            j = std::move(todo_.front());
            todo_.pop_front();
        }
        lock_.unlock();
        if (stop) return;
        if (!have) {
            nap();
            continue;
        }
        // Only the PNG decoding happens here; the texture is made on the main
        // thread (poll), because vita2d and the GPU memory are not meant to be
        // used from two threads.
        png_image img;
        std::memset(&img, 0, sizeof img);
        img.version = PNG_IMAGE_VERSION;
        if (png_image_begin_read_from_file(&img, j.path.c_str())) {
            img.format = PNG_FORMAT_RGBA;
            j.w = img.width;
            j.h = img.height;
            size_t bytes = static_cast<size_t>(PNG_IMAGE_SIZE(img));
            // wait for room (the main thread takes the finished ones)
            for (;;) {
                lock_.lock();
                size_t used = done_bytes_ + inflight_bytes_;
                bool room = used == 0 || used + bytes <= kCap;
                if (room || stop_) inflight_bytes_ += bytes;
                bool quit = stop_;
                lock_.unlock();
                if (room || quit) break;
                nap();
            }
            j.bytes = bytes;
            // out of memory: the main thread loads it the normal way
            j.rgba = static_cast<unsigned char *>(std::malloc(j.bytes));
            if (j.rgba && !png_image_finish_read(&img, nullptr, j.rgba, 0, nullptr)) {
                std::free(j.rgba);
                j.rgba = nullptr;
            }
        }
        png_image_free(&img);
        const size_t counted = j.bytes;
        if (j.rgba && j.fx) {
            unsigned w = 0, h = 0, mw = 0, mh = 0;
            unsigned char *made = nullptr;
            if (j.fx == 1) {
                unsigned char *mask = j.mask.empty() ? nullptr : read_png(j.mask, mw, mh);
                if (mask || j.mask.empty()) made = fx::make_card(j.rgba, j.w, j.h, mask, mw, mh, j.col, w, h);
                std::free(mask);
            } else {
                made = fx::make_prism(j.rgba, j.w, j.h, w, h);
            }
            if (made) {
                std::free(j.rgba);
                j.rgba = made;
                j.w = w;
                j.h = h;
                j.bytes = static_cast<size_t>(w) * h * 4;
            } else {
                j.fx = 0;  // the plain picture
            }
        }
        lock_.lock();
        inflight_bytes_ -= counted;
        if (!j.rgba) j.bytes = 0;
        done_bytes_ += j.bytes;
        done_.push_back(std::move(j));
        lock_.unlock();
    }
}

Assets::~Assets() {
    lock_.lock();
    stop_ = true;
    lock_.unlock();
#ifdef __vita__
    for (int i = 0; i < kWorkers; i++) {
        if (vita_thread_[i] < 0) continue;
        SceUInt timeout = 1000000;
        sceKernelWaitThreadEnd(vita_thread_[i], nullptr, &timeout);
    }
#else
    for (int i = 0; i < kWorkers; i++)
        if (thread_[i].joinable()) thread_[i].join();
#endif
}

const Texture *Assets::texture_now(const std::string &raw) {
    if (raw.empty()) return nullptr;
    auto r = resolved_.find(raw);
    if (r != resolved_.end()) return r->second;
    const std::string name = resolve(raw);
    auto it = cache_.find(name);
    if (it != cache_.end()) {
        resolved_[raw] = &it->second;
        return &it->second;
    }
    if (failed_.count(name)) return nullptr;
    request(name);
    // no loader thread or not in the manifest: the normal (waiting) way
    if (!pending_.count(name)) return find_texture(raw);
    return nullptr;
}

const Texture *Assets::find_texture(const std::string &name) {
    if (name.empty()) return nullptr;
    auto r = resolved_.find(name);
    if (r != resolved_.end()) return r->second;
    const Texture *t = texture(resolve(name));
    resolved_[name] = t;
    return t;
}

std::string Assets::sound_path(const std::string &name) const {
    std::string rel = manifest_["sounds"][name].str();
    return rel.empty() ? std::string() : data_path(rel);
}

std::string Assets::music_path(const std::string &name) const {
    std::string rel = manifest_["music"][name].str();
    return rel.empty() ? std::string() : data_path(rel);
}

void Assets::mark_persistent(const std::string &name) {
    if (!name.empty()) persistent_[name] = true;
}

void Assets::unload_level_textures() {
    // The GPU may still be reading textures used in the frame that was just
    // submitted, so wait for it before freeing anything.
    while (busy()) nap();
    vita2d_wait_rendering_done();
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (persistent_.count(it->first)) {
            ++it;
            continue;
        }
        vita2d_free_texture(it->second.tex);
        it = cache_.erase(it);
    }
    failed_.clear();
    resolved_.clear();  // it points into cache_
}
