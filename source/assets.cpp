#include "assets.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <png.h>
#ifdef __vita__
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#else
#include <dirent.h>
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

unsigned long long now_us() {
#ifdef __vita__
    return sceKernelGetProcessTimeWide();
#else
    return static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

// Free memory for textures (vita2d takes CDRAM first, then normal RAM).
size_t free_memory() {
#ifdef __vita__
    SceKernelFreeMemorySizeInfo info;
    std::memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (sceKernelGetFreeMemorySize(&info) < 0) return static_cast<size_t>(-1);
    return static_cast<size_t>(info.size_user) + static_cast<size_t>(info.size_cdram);
#else
    const char *mb = std::getenv("FREE_MB");  // host tests
    return mb ? static_cast<size_t>(std::atoi(mb)) << 20 : static_cast<size_t>(-1);
#endif
}

// A prefetched picture is only loaded when this much memory stays free
// afterwards (menu pages, render targets, the rest of the stage).
constexpr size_t kPrefetchReserve = 32u * 1024 * 1024;

// The whole file in one read (malloc), nullptr when it cannot be read.
// On the Vita straight through sceIo: newlib's stdio asks the memory card
// for a small block at a time, which made reading ten times slower than
// decoding (v19 log: 14.7 MB in about 40 s).
unsigned char *read_whole(const std::string &path, size_t &size, unsigned long long *open_us = nullptr) {
    size = 0;
    unsigned long long t0 = now_us();
#ifdef __vita__
    SceUID fd = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
    if (open_us) *open_us = now_us() - t0;
    if (fd < 0) return nullptr;
    SceOff n = sceIoLseek(fd, 0, SCE_SEEK_END);
    sceIoLseek(fd, 0, SCE_SEEK_SET);
    unsigned char *buf = n > 0 ? static_cast<unsigned char *>(std::malloc(static_cast<size_t>(n))) : nullptr;
    size_t got = 0;
    while (buf && got < static_cast<size_t>(n)) {
        int r = sceIoRead(fd, buf + got, static_cast<SceSize>(std::min<size_t>(static_cast<size_t>(n) - got, 8u << 20)));
        if (r <= 0) break;
        got += static_cast<size_t>(r);
    }
    sceIoClose(fd);
    if (buf && got != static_cast<size_t>(n)) {
        std::free(buf);
        buf = nullptr;
    }
    if (buf) size = static_cast<size_t>(n);
    return buf;
#else
    FILE *f = std::fopen(path.c_str(), "rb");
    if (open_us) *open_us = now_us() - t0;
    if (!f) return nullptr;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    unsigned char *buf = n > 0 ? static_cast<unsigned char *>(std::malloc(static_cast<size_t>(n))) : nullptr;
    if (buf && std::fread(buf, 1, static_cast<size_t>(n), f) != static_cast<size_t>(n)) {
        std::free(buf);
        buf = nullptr;
    }
    std::fclose(f);
    if (buf) size = static_cast<size_t>(n);
    return buf;
#endif
}

// RGBA pixels of PNG data in memory (malloc), nullptr when it cannot be read.
unsigned char *decode_png(const unsigned char *file, size_t size, unsigned &w, unsigned &h) {
    png_image img;
    std::memset(&img, 0, sizeof img);
    img.version = PNG_IMAGE_VERSION;
    unsigned char *rgba = nullptr;
    if (file && png_image_begin_read_from_memory(&img, file, size)) {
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

const TrimRow *find_trim(const std::string &name) {
    const TrimRow *end = kTrims + sizeof(kTrims) / sizeof(kTrims[0]);
    const TrimRow *it =
        std::lower_bound(kTrims, end, name, [](const TrimRow &r, const std::string &n) { return n.compare(r.name) > 0; });
    return it != end && name == it->name ? it : nullptr;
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
    std::string message;
    if (packs_.open(data_path("packs/"), message)) soft_bc_ = file_exists(data_path("packs/software.txt"));
    log_printf("%s%s", message.c_str(), soft_bc_ ? " (unpacked by the CPU: software.txt)" : "");
    return true;
}

std::string Assets::texture_path(const std::string &name) {
    std::string rel = manifest_["textures"][name].str();
    if (rel.empty()) {
        // pictures added by hand, without a manifest entry (e.g. the intro room)
        // the folder is read once: probing the card for every unknown name
        // stopped the menu while the loaders were reading
        if (!extra_listed_) {
            extra_listed_ = true;
            list_extra();
        }
        if (extra_.count(name + ".png")) rel = "gfx/extra/" + name + ".png";
    }
    return rel.empty() ? std::string() : data_path(rel);
}

// The PNG of a packed picture, without looking at the card.
std::string Assets::fallback_path(const std::string &name) const {
    std::string rel = manifest_["textures"][name].str();
    return data_path(rel.empty() ? "gfx/extra/" + name + ".png" : rel);
}

// The unpacked bytes of a packed picture (malloc).
unsigned char *Assets::read_packed(const PackEntry &e, unsigned long long *read_us) {
    io_lock_.lock();
    unsigned long long t0 = now_us();
    unsigned char *stored = packs_.read_stored(e);
    if (read_us) *read_us += now_us() - t0;
    io_lock_.unlock();
    return Packs::unpack(e, stored);
}

// RGBA of a picture wherever it is (malloc).
unsigned char *Assets::load_rgba(const PackEntry *e, const std::string &path, unsigned &w, unsigned &h) {
    if (e) {
        unsigned char *raw = read_packed(*e), *rgba = nullptr;
        if (raw && e->codec == PackEntry::Png) rgba = decode_png(raw, e->size, w, h);
        if (raw && e->codec != PackEntry::Png) {
            w = e->w;
            h = e->h;
            rgba = bc::to_rgba(raw, w, h, e->codec, false);
        }
        std::free(raw);
        if (rgba) return rgba;
    }
    size_t size = 0;
    io_lock_.lock();
    unsigned char *file = read_whole(path, size);
    io_lock_.unlock();
    unsigned char *rgba = decode_png(file, size, w, h);
    std::free(file);
    return rgba;
}

// Fills j from its pack; false: take the PNG.
bool Assets::load_packed(Job &j, unsigned long long *read_us) {
    if (!j.pack) return false;
    const PackEntry &e = *j.pack;
    unsigned char *raw = read_packed(e, read_us);
    if (!raw) return false;
    if (e.codec == PackEntry::Png) {
        j.rgba = decode_png(raw, e.size, j.w, j.h);
    } else {
        j.w = e.w;
        j.h = e.h;
        // the card and HUD diamond effects work on RGBA
        const bool rgba = j.fx || soft_bc_;
        j.codec = rgba ? 0 : e.codec;
        j.rgba = rgba ? bc::to_rgba(raw, j.w, j.h, e.codec, false) : bc::swizzle(raw, j.w, j.h, e.codec);
    }
    std::free(raw);
    if (!j.rgba) {
        j.codec = 0;
        return false;
    }
    j.bytes = j.codec ? bc::swizzled_size(j.w, j.h, j.codec) : static_cast<size_t>(j.w) * j.h * 4;
    return true;
}

void Assets::list_extra() {
    const std::string dir = data_path("gfx/extra");
#ifdef __vita__
    SceUID d = sceIoDopen(dir.c_str());
    if (d < 0) return;
    SceIoDirent e;
    std::memset(&e, 0, sizeof e);
    while (sceIoDread(d, &e) > 0) {
        if (!SCE_S_ISDIR(e.d_stat.st_mode)) extra_.insert(e.d_name);
        std::memset(&e, 0, sizeof e);
    }
    sceIoDclose(d);
#else
    if (DIR *d = opendir(dir.c_str())) {
        while (dirent *e = readdir(d)) extra_.insert(e->d_name);
        closedir(d);
    }
#endif
    log_printf("gfx/extra: %u pictures", static_cast<unsigned>(extra_.size()));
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
        discard_.erase(name);
        pinned_.erase(name);  // needed now: never dropped
        while (pending_.count(name)) {
            nap();
            poll();
        }
        it = cache_.find(name);
        return it != cache_.end() ? &it->second : nullptr;
    }

    Job j;
    j.pack = packs_.find(name);
    std::string path = j.pack ? fallback_path(name) : texture_path(name);
    if (path.empty()) {
        log_printf("texture '%s' is not in manifest.json", name.c_str());
        failed_[name] = true;
        return nullptr;
    }
    // read in one piece like the loaders (one reader at a time)
    if (!load_packed(j)) j.rgba = load_rgba(nullptr, path, j.w, j.h);
    store(name, j.rgba ? upload(j) : vita2d_load_PNG_file(path.c_str()));
    std::free(j.rgba);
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

void Assets::request(const std::string &raw, bool keep) { request_impl(raw, keep, false); }

void Assets::prefetch(const std::string &raw) { request_impl(raw, false, true); }

void Assets::request_impl(const std::string &raw, bool keep, bool pin) {
    if (raw.empty()) return;
    const std::string name = resolve(raw);
    if (keep) persistent_[name] = true;
    if (pin) {
        if (failed_.count(name)) return;
        pinned_.insert(name);
    } else if (pending_.count(name)) {
        pinned_.erase(name);  // wanted for sure now
    }
    discard_.erase(name);  // wanted again
    if (cache_.count(name) || failed_.count(name) || pending_.count(name)) return;
    std::string plain;
    const int kind = fx::kind(name, &plain);
    const std::string picture = kind ? resolve(plain) : name;
    const PackEntry *pack = packs_.find(picture);
    std::string path = pack ? fallback_path(picture) : texture_path(picture);
    if (path.empty()) {  // texture() logs it when it is really used
        pinned_.erase(name);
        return;
    }
    Job j;
    if (kind == 1) {
        const fx::Card *card = fx::card(plain);
        if (!card) {
            pinned_.erase(name);
            return;
        }
        if (card->mask) {
            j.mask_pack = packs_.find(card->mask);
            j.mask = j.mask_pack ? fallback_path(card->mask) : texture_path(card->mask);
            if (j.mask.empty()) {
                pinned_.erase(name);
                return;
            }
        }
        j.col[0] = card->r;
        j.col[1] = card->g;
        j.col[2] = card->b;
    }
    j.fx = kind;
    j.pack = pack;
    start_worker();
    if (!started_) {  // no loader thread: texture() loads it when needed
        pinned_.erase(name);
        return;
    }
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
        if (discard_.erase(j.name)) {  // given up while it was decoded
            std::free(j.rgba);
            continue;
        }
        if (j.rgba && pinned_.count(j.name) && free_memory() < j.bytes + kPrefetchReserve) {
            // not enough room next to the menu: the stage loads it later
            pinned_.erase(j.name);
            st_dropped_++;
            std::free(j.rgba);
            continue;
        }
        // a picture libpng's simple reader cannot read: the normal loader
        unsigned long long t0 = now_us();
        store(j.name, j.rgba ? upload(j) : vita2d_load_PNG_file(j.path.c_str()), j.rgba ? fx::frames(j.fx) : 1);
        st_upload_us_ += now_us() - t0;
        std::free(j.rgba);
    }
    if (pending_.empty()) requested_total_ = requested_done_ = 0;
}

bool Assets::busy() {
    poll();
    return !pending_.empty();
}

// DXT1/DXT5 straight to the GPU. vita2d only makes linear textures of its own
// formats, so it gives the memory and the texture is set up anew on it.
vita2d_texture *Assets::upload_blocks(const Job &j) {
#ifdef __vita__
    // The memory comes as a plain texture 2048 pixels (8 KB) wide, so even a
    // 16 MB picture stays below the 4096 rows vita2d allows.
    constexpr unsigned kRow = 2048;
    const unsigned rows = static_cast<unsigned>((j.bytes + kRow * 4 - 1) / (kRow * 4));
    vita2d_texture *t = vita2d_create_empty_texture_format(kRow, rows, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
    void *dst = t ? vita2d_texture_get_datap(t) : nullptr;
    if (dst) std::memcpy(dst, j.rgba, j.bytes);
    int err = dst ? sceGxmTextureInitSwizzledArbitrary(
                        &t->gxm_tex, dst,
                        j.codec == PackEntry::Bc1 ? SCE_GXM_TEXTURE_FORMAT_UBC1_1BGR : SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,
                        j.w, j.h, 0)
                  : -1;
    if (err >= 0) return t;
    if (t) vita2d_free_texture(t);
    static bool told = false;
    if (!told) log_printf("DXT texture %ux%u refused (0x%08X), using RGBA", j.w, j.h, static_cast<unsigned>(err));
    told = true;
#endif
    Job plain;
    plain.w = j.w;
    plain.h = j.h;
    plain.rgba = bc::to_rgba(j.rgba, j.w, j.h, j.codec, true);
    vita2d_texture *p = plain.rgba ? upload(plain) : nullptr;
    std::free(plain.rgba);
    return p;
}

vita2d_texture *Assets::upload(const Job &j) {
    if (j.codec) return upload_blocks(j);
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

// Makes the prismatic picture (fx.hpp) of a loaded one, on the loader thread.
void Assets::apply_fx(Job &j) {
    unsigned w = 0, h = 0, mw = 0, mh = 0;
    unsigned char *made = nullptr;
    if (j.fx == 1) {
        unsigned char *mask = j.mask.empty() ? nullptr : load_rgba(j.mask_pack, j.mask, mw, mh);
        if (mask || j.mask.empty()) made = fx::make_card(j.rgba, j.w, j.h, mask, mw, mh, j.col, w, h);
        std::free(mask);
    } else {
        made = fx::make_prism(j.rgba, j.w, j.h, w, h);
    }
    if (!made) {
        j.fx = 0;  // the plain picture
        return;
    }
    std::free(j.rgba);
    j.rgba = made;
    j.w = w;
    j.h = h;
    j.bytes = static_cast<size_t>(w) * h * 4;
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
        if (j.pack) {
            // room first: the size is known from the index
            const size_t bytes = j.pack->codec == PackEntry::Png || j.fx || soft_bc_
                                     ? static_cast<size_t>(j.pack->w) * j.pack->h * 4
                                     : bc::swizzled_size(j.pack->w, j.pack->h, j.pack->codec);
            for (;;) {
                lock_.lock();
                size_t used = done_bytes_ + inflight_bytes_;
                bool room = used == 0 || used + bytes <= kCap;
                bool quit = stop_;
                if (room || quit) inflight_bytes_ += bytes;
                lock_.unlock();
                if (room || quit) break;
                nap();
            }
            unsigned long long read_us = 0, t0 = now_us();
            // j.bytes stays 0 when the pack fails: the PNG way below counts anew
            const bool ok = load_packed(j, &read_us);
            if (ok && j.fx) apply_fx(j);
            unsigned long long all_us = now_us() - t0;
            lock_.lock();
            inflight_bytes_ -= bytes;
            if (ok) {
                st_read_us_ += read_us;
                st_decode_us_ += all_us - read_us;
                st_file_bytes_ += j.pack->stored;
                st_pixel_bytes_ += j.bytes;
                st_pictures_++;
                done_bytes_ += j.bytes;
                done_.push_back(std::move(j));
            }
            lock_.unlock();
            if (ok) continue;
            lock_.lock();
            st_pack_bad_++;  // logged by the main thread, the PNG is used
            lock_.unlock();
        }
        // Only the PNG decoding happens here; the texture is made on the main
        // thread (poll), because vita2d and the GPU memory are not meant to be
        // used from two threads.
        png_image img;
        std::memset(&img, 0, sizeof img);
        img.version = PNG_IMAGE_VERSION;
        // one read of the whole file, then decoding from memory (timed apart)
        size_t file_size = 0;
        unsigned long long open_us = 0;
        io_lock_.lock();  // one reader at a time: the card does not jump between files
        unsigned long long t0 = now_us();  // after the wait for the other loader
        unsigned char *file = read_whole(j.path, file_size, &open_us);
        unsigned long long t1 = now_us(), wait_us = 0;
        io_lock_.unlock();
        if (file && png_image_begin_read_from_memory(&img, file, file_size)) {
            img.format = PNG_FORMAT_RGBA;
            j.w = img.width;
            j.h = img.height;
            size_t bytes = static_cast<size_t>(PNG_IMAGE_SIZE(img));
            // wait for room (the main thread takes the finished ones)
            unsigned long long w0 = now_us();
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
            wait_us = now_us() - w0;
            j.bytes = bytes;
            // out of memory: the main thread loads it the normal way
            j.rgba = static_cast<unsigned char *>(std::malloc(j.bytes));
            if (j.rgba && !png_image_finish_read(&img, nullptr, j.rgba, 0, nullptr)) {
                std::free(j.rgba);
                j.rgba = nullptr;
            }
        }
        png_image_free(&img);
        std::free(file);
        unsigned long long t2 = now_us();
        const size_t counted = j.bytes;
        if (j.rgba && j.fx) apply_fx(j);
        lock_.lock();
        st_read_us_ += t1 - t0;
        st_open_us_ += open_us;
        st_decode_us_ += t2 - t1 - wait_us;
        st_file_bytes_ += file_size;
        st_pixel_bytes_ += j.bytes;
        st_pictures_++;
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
    if (pending_.count(name)) {
        // wanted on the screen now: ahead of pictures that are only preloaded
        lock_.lock();
        for (auto q = todo_.begin(); q != todo_.end(); ++q) {
            if (q->name != name) continue;
            if (q != todo_.begin()) {
                Job j = std::move(*q);
                todo_.erase(q);
                todo_.push_front(std::move(j));
            }
            break;
        }
        lock_.unlock();
        return nullptr;
    }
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
    poll();
    auto wanted = [this](const std::string &n) { return persistent_.count(n) || pinned_.count(n); };
    // pictures still waiting for a loader are dropped, those being decoded
    // right now are thrown away when they arrive (no waiting here)
    lock_.lock();
    for (auto it = todo_.begin(); it != todo_.end();) {
        if (wanted(it->name)) {
            ++it;
            continue;
        }
        pending_.erase(it->name);
        requested_total_ = std::max(0, requested_total_ - 1);
        it = todo_.erase(it);
    }
    lock_.unlock();
    for (const std::string &n : pending_)
        if (!wanted(n)) discard_.insert(n);
    // The GPU may still be reading textures used in the frame that was just
    // submitted, so wait for it before freeing anything.
    vita2d_wait_rendering_done();
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (wanted(it->first)) {
            ++it;
            continue;
        }
        vita2d_free_texture(it->second.tex);
        it = cache_.erase(it);
    }
    failed_.clear();
    resolved_.clear();  // it points into cache_
}

void Assets::drop_prefetch() {
    if (pinned_.empty()) return;
    poll();
    lock_.lock();
    for (auto it = todo_.begin(); it != todo_.end();) {
        if (!pinned_.count(it->name)) {
            ++it;
            continue;
        }
        pending_.erase(it->name);
        requested_total_ = std::max(0, requested_total_ - 1);
        it = todo_.erase(it);
    }
    lock_.unlock();
    bool waited = false;
    for (const std::string &n : pinned_) {
        if (pending_.count(n)) {
            discard_.insert(n);
            continue;
        }
        auto it = cache_.find(n);
        if (it == cache_.end() || persistent_.count(n)) continue;
        if (!waited) vita2d_wait_rendering_done();
        waited = true;
        vita2d_free_texture(it->second.tex);
        cache_.erase(it);
    }
    pinned_.clear();
    resolved_.clear();
}

void Assets::end_prefetch() { pinned_.clear(); }

bool Assets::waiting_for(const std::string &raw) const { return pending_.count(resolve(raw)) != 0; }

void Assets::log_load_stats(const char *what) {
    lock_.lock();
    unsigned long long rd = st_read_us_, op = st_open_us_, dec = st_decode_us_, fb = st_file_bytes_, pb = st_pixel_bytes_;
    int n = st_pictures_, bad = st_pack_bad_;
    st_pack_bad_ = 0;
    st_read_us_ = st_open_us_ = st_decode_us_ = st_file_bytes_ = st_pixel_bytes_ = 0;
    st_pictures_ = 0;
    lock_.unlock();
    size_t mem = free_memory();
    log_printf("load %s: %d pictures, files %.1f MB, pixels %.1f MB; read %.2f s (of it opening %.2f s), decode %.2f s "
               "(both loaders added), textures %.2f s; %d prefetched dropped; free memory %d MB",
               what, n, fb / 1048576.0, pb / 1048576.0, rd / 1e6, op / 1e6, dec / 1e6, st_upload_us_ / 1e6, st_dropped_,
               mem == static_cast<size_t>(-1) ? -1 : static_cast<int>(mem >> 20));
    if (bad) log_printf("packs: %d pictures could not be read, the PNGs were used", bad);
    st_upload_us_ = 0;
    st_dropped_ = 0;
}
