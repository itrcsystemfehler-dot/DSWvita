#include "common.hpp"

#include <cstdarg>
#include <cstdio>
#include <dirent.h>
#include <sys/stat.h>

static FILE *g_log = nullptr;
static std::string g_root = DSW_DATA_DIR;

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

bool locate_data_root() {
    static const char *const kCandidates[] = {
        DSW_DATA_DIR,
        DSW_DATA_DIR "DeepSpaceWaifu/",
        DSW_DATA_DIR "data/DeepSpaceWaifu/",
        DSW_DATA_DIR "ux0/data/DeepSpaceWaifu/",
        DSW_DATA_DIR "out/ux0/data/DeepSpaceWaifu/",
        "ux0:data/data/DeepSpaceWaifu/",
        "ux0:data/ux0/data/DeepSpaceWaifu/",
        "ux0:data/out/ux0/data/DeepSpaceWaifu/",
        "ux0:ux0/data/DeepSpaceWaifu/",
        "ux0:out/ux0/data/DeepSpaceWaifu/",
        "ux0:DeepSpaceWaifu/",
        "ux0:data/deepspacewaifu/",
    };
    for (const char *dir : kCandidates) {
        std::string manifest = std::string(dir) + "manifest.json";
        bool found = file_exists(manifest);
        log_printf("looking for %s: %s", manifest.c_str(), found ? "found" : "no");
        if (found) {
            g_root = dir;
            if (g_root != DSW_DATA_DIR) {
                log_printf("NOTE: data is in %s instead of %s - it works, but moving it is cleaner",
                           dir, DSW_DATA_DIR);
            }
            return true;
        }
    }
    return false;
}

const std::string &data_root() { return g_root; }

std::string data_path(const std::string &relative) {
    return g_root + relative;
}

std::string list_dir(const std::string &path, int max_entries) {
    DIR *d = opendir(path.c_str());
    if (!d) return "(folder does not exist)";
    std::string out;
    int count = 0, total = 0;
    while (struct dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        total++;
        if (count >= max_entries) continue;
        std::string full = path + name;
        struct stat st;
        bool is_dir = stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        if (!out.empty()) out += ", ";
        out += name + (is_dir ? "/" : "");
        count++;
    }
    closedir(d);
    if (total == 0) return "(empty)";
    if (total > count) out += ", ... (" + std::to_string(total) + " entries)";
    return out;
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
