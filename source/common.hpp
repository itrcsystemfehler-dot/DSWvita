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

std::string data_path(const std::string &relative);
bool file_exists(const std::string &path);
bool read_file(const std::string &path, std::string &out);
bool write_file(const std::string &path, const std::string &data);
