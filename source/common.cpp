#include "common.hpp"

#include <cstdarg>
#include <cstdio>
#include <sys/stat.h>

static FILE *g_log = nullptr;

void log_open() {
    mkdir("ux0:data", 0777);
    mkdir("ux0:data/DeepSpaceWaifu", 0777);  // so users can see where the data belongs
    g_log = fopen(DSW_DATA_DIR "vita-log.txt", "w");
}

void log_printf(const char *fmt, ...) {
    if (!g_log) return;
    va_list args;
    va_start(args, fmt);
    vfprintf(g_log, fmt, args);
    va_end(args);
    fputc('\n', g_log);
    fflush(g_log);
}

void log_close() {
    if (g_log) fclose(g_log);
    g_log = nullptr;
}

std::string data_path(const std::string &relative) {
    return std::string(DSW_DATA_DIR) + relative;
}

bool file_exists(const std::string &path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

bool read_file(const std::string &path, std::string &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0) {
        fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(size));
    size_t got = size > 0 ? fread(&out[0], 1, out.size(), f) : 0;
    fclose(f);
    return got == out.size();
}

bool write_file(const std::string &path, const std::string &data) {
    std::string tmp = path + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        remove(tmp.c_str());
        return false;
    }
    remove(path.c_str());
    return rename(tmp.c_str(), path.c_str()) == 0;
}
