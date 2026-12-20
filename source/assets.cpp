#include "assets.hpp"

#include <chrono>
#include <cstdio>

#include <algorithm>
#include <cctype>

#include "common.hpp"

namespace {
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
}  // namespace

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

void Assets::store(const std::string &name, vita2d_texture *tex) {
    if (!tex) {
        log_printf("failed to load texture %s (out of memory or not a PNG?)", name.c_str());
        failed_[name] = true;
        return;
    }
    vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    Texture &t = cache_[name];
    t.tex = tex;
    t.w = static_cast<int>(vita2d_texture_get_width(tex));
    t.h = static_cast<int>(vita2d_texture_get_height(tex));
    t.scale = static_cast<float>(manifest_["scale"][name].num(1.0));
    if (t.scale <= 0.0f) t.scale = 1.0f;
}

const Texture *Assets::texture(const std::string &name) {
    if (name.empty()) return nullptr;
    auto it = cache_.find(name);
    if (it != cache_.end()) return &it->second;
    if (failed_.count(name)) return nullptr;
    if (pending_.count(name)) {
        // asked for in the background: wait for it instead of loading it twice
        while (pending_.count(name)) {
            {
                std::unique_lock<std::mutex> l(lock_);
                if (done_.empty()) wake_.wait_for(l, std::chrono::milliseconds(2));
            }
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

void Assets::request(const std::string &raw) {
    if (raw.empty()) return;
    auto low = lower_names_.find(lower(raw));
    const std::string &name = low == lower_names_.end() ? raw : low->second;
    if (cache_.count(name) || failed_.count(name) || pending_.count(name)) return;
    std::string path = texture_path(name);
    if (path.empty()) return;  // texture() logs it when it is really used
    if (!thread_.joinable()) thread_ = std::thread([this] { worker(); });
    pending_.insert(name);
    requested_total_++;
    {
        std::lock_guard<std::mutex> l(lock_);
        todo_.push_back({name, path, nullptr});
    }
    wake_.notify_all();
}

void Assets::poll() {
    std::vector<Job> got;
    {
        std::lock_guard<std::mutex> l(lock_);
        got.swap(done_);
    }
    for (Job &j : got) {
        pending_.erase(j.name);
        requested_done_++;
        store(j.name, j.tex);
    }
    if (pending_.empty()) requested_total_ = requested_done_ = 0;
}

bool Assets::busy() {
    poll();
    return !pending_.empty();
}

void Assets::worker() {
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> l(lock_);
            wake_.wait(l, [this] { return stop_ || !todo_.empty(); });
            if (stop_) return;
            j = todo_.front();
            todo_.pop_front();
        }
        j.tex = vita2d_load_PNG_file(j.path.c_str());
        {
            std::lock_guard<std::mutex> l(lock_);
            done_.push_back(std::move(j));
        }
        wake_.notify_all();
    }
}

Assets::~Assets() {
    {
        std::lock_guard<std::mutex> l(lock_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

const Texture *Assets::find_texture(const std::string &name) {
    if (name.empty()) return nullptr;
    auto r = resolved_.find(name);
    if (r != resolved_.end()) return r->second;
    auto it = lower_names_.find(lower(name));
    const Texture *t = texture(it == lower_names_.end() ? name : it->second);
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
    while (busy()) {
        std::unique_lock<std::mutex> l(lock_);
        if (done_.empty()) wake_.wait_for(l, std::chrono::milliseconds(2));
    }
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
