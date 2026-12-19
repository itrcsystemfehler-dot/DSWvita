// Deep Space Waifu Vita - shared definitions
#pragma once

#include <string>

// Everything that comes from the player's own copy of the game lives here.
// The VPK itself ships no game content.
#define DSW_DATA_DIR "ux0:data/DeepSpaceWaifu/"

constexpr int SCREEN_W = 960;
constexpr int SCREEN_H = 544;

// Version of the data layout written by tools/extractor. Bump on breaking changes.
constexpr int DATA_FORMAT_VERSION = 1;

void log_open();
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log_close();

// Finds the folder that holds manifest.json. Besides the expected
// ux0:data/DeepSpaceWaifu/ it accepts the usual copy mistakes (folder nested
// one level too deep, the whole "ux0" or "out" folder copied into data/ ...)
// so the game still starts. Returns false if none of them has a manifest.
bool locate_data_root();
const std::string &data_root();
std::string data_path(const std::string &relative);

// Up to max_entries names inside a folder ("name/" for folders), for the
// "data not found" screen.
std::string list_dir(const std::string &path, int max_entries);
bool file_exists(const std::string &path);
bool read_file(const std::string &path, std::string &out);
bool write_file(const std::string &path, const std::string &data);
