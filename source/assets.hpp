// Loads textures/sounds that the extractor put into ux0:data/DeepSpaceWaifu/
#pragma once

#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <vita2d.h>

#include "json.hpp"
#include "pack.hpp"

struct Texture {
    vita2d_texture *tex = nullptr;
    int w = 0;
    int h = 0;
    float scale = 1.0f;  // exported size / original game size (images may be shrunk)
    // The picture's empty border was cut off (trims.hpp): it fills only the
    // part cx, cy (from the bottom left), cw, ch of the rectangle Unity gives it.
    bool cut = false;
    float cx = 0, cy = 0, cw = 1, ch = 1;
    // Looks below each other in the texture (fx.hpp); h is the height of one.
    int frames = 1;

    // Unity's rectangle (screen centre x, y, size w x h, y down, turned by rad
    // clockwise) -> the rectangle of the picture itself. Negative w: mirrored.
    void place(float &x, float &y, float &w, float &h, float rad) const;

    // Alpha at pixel (x, y) in texture space, 0 when out of range.
    unsigned alpha_at(int x, int y) const;
};

class Assets {
public:
    // Reads manifest.json. Returns false (with a message) when the data folder
    // is missing or was made by an incompatible extractor version.
    bool load_manifest(std::string &error);

    // Lazy texture lookup by manifest name. Returns nullptr when unknown or
    // when the file cannot be decoded, so callers draw a placeholder instead.
    const Texture *texture(const std::string &name);
    // Same, but the name is matched case-insensitively (stage and menu data
    // spell some sprite names differently from the manifest). Resolved names
    // are cached, so this is cheap enough to call for every sprite each frame.
    const Texture *find_texture(const std::string &name);
    std::string sound_path(const std::string &name) const;
    std::string music_path(const std::string &name) const;

    // Background loading: request() decodes the picture on a worker thread
    // while the game keeps drawing (loading screens stay animated). poll()
    // takes the finished ones; texture() of a requested picture waits for it,
    // so a picture never shows up late.
    // keep: the picture stays loaded between stages (HUD)
    void request(const std::string &name, bool keep = false);
    // Stage pictures loaded while the menu is still shown (a girl was chosen):
    // they survive unload_level_textures(). While free memory is short they
    // are dropped instead of loaded; the stage loads them itself later.
    void prefetch(const std::string &name);
    void drop_prefetch();  // another girl: the prefetched pictures go again
    void end_prefetch();   // the stage started: they are normal pictures now
    bool waiting_for(const std::string &name) const;  // requested, not loaded yet
    // One log line: pictures loaded since the last call, time spent reading
    // the files, decoding them and making textures, free memory.
    void log_load_stats(const char *what);
    // Without waiting: the picture when it is loaded, otherwise it is
    // requested in the background and nullptr comes back for now.
    const Texture *texture_now(const std::string &name);
    void poll();
    bool busy();
    int requested_total() const { return requested_total_; }
    int requested_done() const { return requested_done_; }
    ~Assets();

    // Frees every texture except those listed as persistent (UI, player ship).
    void unload_level_textures();
    void mark_persistent(const std::string &name);

    const Json &manifest() const { return manifest_; }

private:
    Json manifest_;
    std::unordered_map<std::string, Texture> cache_;  // element pointers stay valid on insert
    std::unordered_map<std::string, std::string> lower_names_;  // lower-case -> manifest name
    std::unordered_map<std::string, const Texture *> resolved_;  // find_texture() results
    std::map<std::string, bool> persistent_;
    std::map<std::string, bool> failed_;

    std::string texture_path(const std::string &name);
    // The picture packs (packs/index.dswi). A packed picture never touches its
    // PNG; that one is only read when the pack cannot be read.
    Packs packs_;
    bool soft_bc_ = false;  // packs/software.txt: DXT pictures become RGBA on the CPU
    std::string fallback_path(const std::string &name) const;
    std::set<std::string> extra_;  // files in gfx/extra
    bool extra_listed_ = false;
    void list_extra();
    std::string resolve(const std::string &raw) const;
    void store(const std::string &name, vita2d_texture *tex, int frames = 1);
    void worker();
    struct Job {
        std::string name, path;
        int fx = 0;               // fx::kind: the worker makes a prismatic picture of it
        std::string mask;         // its second picture
        const PackEntry *pack = nullptr, *mask_pack = nullptr;  // where they are packed
        unsigned codec = 0;       // PackEntry::Bc1 / Bc3: rgba holds swizzled blocks, 0: RGBA
        float col[3] = {1, 1, 1};
        unsigned char *rgba = nullptr;  // decoded on the worker thread (malloc, freed after the upload)
        size_t bytes = 0;
        unsigned w = 0, h = 0;
    };
    // the queues between the threads (a kernel lightweight mutex on the Vita)
    struct QueueLock {
        QueueLock();
        ~QueueLock();
        void lock();
        void unlock();
        alignas(8) unsigned char work[64];
        std::mutex m;  // host builds
    };
    QueueLock lock_;
    QueueLock io_lock_;  // reading files: one thread at a time
    static void nap();  // 2 ms
    std::deque<Job> todo_;
    std::vector<Job> done_;
    size_t done_bytes_ = 0;
    size_t inflight_bytes_ = 0;  // being decoded right now (all workers)
    std::set<std::string> pending_;  // requested, not yet in cache_ (main thread only)
    std::set<std::string> pinned_;   // prefetched (main thread only)
    std::set<std::string> discard_;  // being decoded but no longer wanted
    void request_impl(const std::string &raw, bool keep, bool pin);
    // load statistics: the workers add under lock_, the main thread reads
    unsigned long long st_read_us_ = 0, st_open_us_ = 0, st_decode_us_ = 0, st_upload_us_ = 0;
    unsigned long long st_file_bytes_ = 0, st_pixel_bytes_ = 0;
    int st_pictures_ = 0, st_dropped_ = 0, st_pack_bad_ = 0;
    // two decoders: PNG reading is slow, and the card and the CPU work
    // better side by side (host: std::thread, Vita: kernel threads)
    static constexpr int kWorkers = 2;
    std::thread thread_[kWorkers];
    int vita_thread_[kWorkers] = {-1, -1};
    bool started_ = false;
    bool stop_ = false;
    void start_worker();
    static vita2d_texture *upload(const Job &j);
    static vita2d_texture *upload_blocks(const Job &j);
    unsigned char *read_packed(const PackEntry &e, unsigned long long *read_us = nullptr);
    unsigned char *load_rgba(const PackEntry *e, const std::string &path, unsigned &w, unsigned &h);
    void apply_fx(Job &j);
    bool load_packed(Job &j, unsigned long long *read_us = nullptr);

public:
    void run_worker() { worker(); }

private:
    int requested_total_ = 0, requested_done_ = 0;
};
