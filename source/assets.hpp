// Loads textures/sounds that the extractor put into ux0:data/DeepSpaceWaifu/
#pragma once

#include <map>
#include <string>
#include <unordered_map>

#include <vita2d.h>

#include "json.hpp"

struct Texture {
    vita2d_texture *tex = nullptr;
    int w = 0;
    int h = 0;
    float scale = 1.0f;  // exported size / original game size (images may be shrunk)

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
};
