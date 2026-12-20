#include "assets.hpp"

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

const Texture *Assets::texture(const std::string &name) {
    if (name.empty()) return nullptr;
    auto it = cache_.find(name);
    if (it != cache_.end()) return &it->second;
    if (failed_.count(name)) return nullptr;

    std::string rel = manifest_["textures"][name].str();
    if (rel.empty()) {
        // pictures added by hand, without a manifest entry (e.g. the intro room)
        std::string extra = "gfx/extra/" + name + ".png";
        if (FILE *f = std::fopen(data_path(extra).c_str(), "rb")) {
            std::fclose(f);
            rel = extra;
        }
    }
    if (rel.empty()) {
        log_printf("texture '%s' is not in manifest.json", name.c_str());
        failed_[name] = true;
        return nullptr;
    }
    std::string path = data_path(rel);
    vita2d_texture *tex = vita2d_load_PNG_file(path.c_str());
    if (!tex) {
        log_printf("failed to load %s (out of memory or not a PNG?)", path.c_str());
        failed_[name] = true;
        return nullptr;
    }
    vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    Texture &t = cache_[name];
    t.tex = tex;
    t.w = static_cast<int>(vita2d_texture_get_width(tex));
    t.h = static_cast<int>(vita2d_texture_get_height(tex));
    t.scale = static_cast<float>(manifest_["scale"][name].num(1.0));
    if (t.scale <= 0.0f) t.scale = 1.0f;
    return &t;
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
