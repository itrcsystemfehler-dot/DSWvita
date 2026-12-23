#include "pack.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __vita__
#include <psp2/io/fcntl.h>
#endif

namespace {
constexpr uint32_t kVersion = 1;
constexpr size_t kFileRow = 32, kEntryRow = 32, kHead = 20;

uint32_t u32(const unsigned char *p) {
    return p[0] | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint16_t u16(const unsigned char *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
}  // namespace

Packs::~Packs() {
    for (File &f : files_) close_file(f);
}

#ifdef __vita__
bool Packs::open_file(File &f) {
    if (f.handle) return true;
    if (f.bad) return false;
    SceUID fd = sceIoOpen(f.path.c_str(), SCE_O_RDONLY, 0);
    if (fd < 0) return false;
    f.handle = static_cast<intptr_t>(fd) + 1;
    return true;
}
void Packs::close_file(File &f) {
    if (f.handle) sceIoClose(static_cast<SceUID>(f.handle - 1));
    f.handle = 0;
}
bool Packs::read_at(File &f, uint32_t offset, unsigned char *to, uint32_t n) {
    uint32_t got = 0;
    while (got < n) {
        int r = sceIoPread(static_cast<SceUID>(f.handle - 1), to + got, n - got, static_cast<SceOff>(offset) + got);
        if (r <= 0) return false;
        got += static_cast<uint32_t>(r);
    }
    return true;
}
#else
bool Packs::open_file(File &f) {
    if (f.handle) return true;
    if (f.bad) return false;
    f.handle = reinterpret_cast<intptr_t>(std::fopen(f.path.c_str(), "rb"));
    return f.handle != 0;
}
void Packs::close_file(File &f) {
    if (f.handle) std::fclose(reinterpret_cast<FILE *>(f.handle));
    f.handle = 0;
}
bool Packs::read_at(File &f, uint32_t offset, unsigned char *to, uint32_t n) {
    FILE *h = reinterpret_cast<FILE *>(f.handle);
    return std::fseek(h, static_cast<long>(offset), SEEK_SET) == 0 && std::fread(to, 1, n, h) == n;
}
#endif

bool Packs::open(const std::string &dir, std::string &message) {
    for (File &f : files_) close_file(f);
    files_.clear();
    entries_.clear();
    names_.clear();
    File index;
    index.path = dir + "index.dswi";
    unsigned char head[kHead];
    if (!open_file(index)) {
        message = "no packs/index.dswi: single pictures are used";
        return false;
    }
    std::vector<unsigned char> body;
    bool ok = read_at(index, 0, head, kHead) && std::memcmp(head, "DSWI", 4) == 0 && u32(head + 4) == kVersion;
    uint32_t nfiles = 0, nentries = 0, total = 0;
    if (ok) {
        build_ = u32(head + 8);
        nfiles = u16(head + 12);
        nentries = u16(head + 14);
        total = u32(head + 16);
        ok = nfiles <= 255 && total >= kHead + nfiles * kFileRow + nentries * kEntryRow && total < 8u * 1024 * 1024;
    }
    if (ok) {
        body.resize(total - kHead);
        ok = body.empty() || read_at(index, kHead, body.data(), static_cast<uint32_t>(body.size()));
    }
    close_file(index);
    if (!ok) {
        message = "packs/index.dswi is broken: single pictures are used";
        return false;
    }
    const unsigned char *p = body.data();
    for (uint32_t i = 0; i < nfiles; i++, p += kFileRow) {
        File f;
        const char *n = reinterpret_cast<const char *>(p);
        f.path = dir + std::string(n, strnlen(n, 28));
        f.size = u32(p + 28);
        files_.push_back(f);
    }
    const unsigned char *rows = p;
    names_.assign(reinterpret_cast<const char *>(rows + nentries * kEntryRow),
                  body.size() - nfiles * kFileRow - nentries * kEntryRow);
    names_.push_back('\0');
    entries_.reserve(nentries);
    for (uint32_t i = 0; i < nentries; i++, p += kEntryRow) {
        PackEntry e;
        e.name = u32(p);
        e.offset = u32(p + 4);
        e.stored = u32(p + 8);
        e.size = u32(p + 12);
        e.w = u16(p + 16);
        e.h = u16(p + 18);
        e.codec = p[20];
        e.lz4 = p[21];
        e.file = p[22];
        e.crc = u32(p + 24);
        const size_t blocks = static_cast<size_t>((e.w + 3) / 4) * ((e.h + 3) / 4);
        const bool sane = e.name < names_.size() && e.file < files_.size() && e.w && e.h && e.stored && e.size &&
                          e.size <= 64u * 1024 * 1024 && e.stored <= files_[e.file].size &&
                          e.offset <= files_[e.file].size - e.stored && (e.lz4 || e.stored == e.size) &&
                          (e.codec == PackEntry::Png || (e.codec == PackEntry::Bc1 && e.size == blocks * 8) ||
                           (e.codec == PackEntry::Bc3 && e.size == blocks * 16));
        if (!sane) {
            entries_.clear();
            files_.clear();
            message = "packs/index.dswi is broken: single pictures are used";
            return false;
        }
        entries_.push_back(e);
    }
    message = "packs: " + std::to_string(nentries) + " pictures in " + std::to_string(nfiles) + " files";
    // The files stay open. A missing one, or one of another build (only half
    // of the folder copied), is left out: its pictures come from the PNGs.
    for (File &f : files_) {
        unsigned char h[16];
        if (!open_file(f)) {
            f.bad = true;
        } else if (!read_at(f, 0, h, 16) || std::memcmp(h, "DSWP", 4) != 0 || u32(h + 4) != kVersion ||
                   u32(h + 8) != build_ || u32(h + 12) != f.size) {
            close_file(f);
            f.bad = true;
        }
        if (f.bad) message += "; not usable: " + f.path;
    }
    return true;
}

const PackEntry *Packs::find(const std::string &name) const {
    auto it = std::lower_bound(entries_.begin(), entries_.end(), name, [this](const PackEntry &e, const std::string &n) {
        return std::strcmp(names_.c_str() + e.name, n.c_str()) < 0;
    });
    if (it == entries_.end() || name != names_.c_str() + it->name || files_[it->file].bad) return nullptr;
    return &*it;
}

unsigned char *Packs::read_stored(const PackEntry &e) {
    File &f = files_[e.file];
    unsigned char *buf = static_cast<unsigned char *>(std::malloc(e.stored));
    if (!buf) return nullptr;
    // second try with the file opened again: an open file can stop working
    // while the console sleeps
    for (int attempt = 0; attempt < 2; attempt++) {
        if (open_file(f) && read_at(f, e.offset, buf, e.stored)) return buf;
        close_file(f);
    }
    std::free(buf);
    return nullptr;
}

unsigned char *Packs::unpack(const PackEntry &e, unsigned char *stored) {
    if (!stored || !e.lz4) return stored;
    unsigned char *out = static_cast<unsigned char *>(std::malloc(e.size));
    if (out && !bc::lz4(stored, e.stored, out, e.size)) {
        std::free(out);
        out = nullptr;
    }
    std::free(stored);
    return out;
}

namespace bc {

bool lz4(const unsigned char *src, size_t src_n, unsigned char *dst, size_t n) {
    const unsigned char *s = src, *send = src + src_n;
    unsigned char *d = dst, *dend = dst + n;
    while (s < send) {
        const unsigned token = *s++;
        size_t len = token >> 4;
        if (len == 15) {
            unsigned b;
            do {
                if (s >= send) return false;
                b = *s++;
                len += b;
            } while (b == 255);
        }
        if (len > static_cast<size_t>(send - s) || len > static_cast<size_t>(dend - d)) return false;
        std::memcpy(d, s, len);
        s += len;
        d += len;
        if (s == send) break;  // the last sequence has no match
        if (send - s < 2) return false;
        const size_t dist = s[0] | (static_cast<size_t>(s[1]) << 8);
        s += 2;
        len = token & 15;
        if (len == 15) {
            unsigned b;
            do {
                if (s >= send) return false;
                b = *s++;
                len += b;
            } while (b == 255);
        }
        len += 4;
        if (!dist || dist > static_cast<size_t>(d - dst) || len > static_cast<size_t>(dend - d)) return false;
        const unsigned char *m = d - dist;
        if (dist >= len) {
            std::memcpy(d, m, len);
            d += len;
        } else if (dist == 1) {
            std::memset(d, *m, len);
            d += len;
        } else {
            while (len--) *d++ = *m++;
        }
    }
    return d == dend;
}

namespace {
unsigned pow2(unsigned x) {
    unsigned r = 1;
    while (r < x) r *= 2;
    return r;
}
// The picture's block grid, cut into squares as wide as its shorter side
// (rounded up to a power of two); inside a square the blocks are in Z order,
// y in the lowest bit. The squares follow each other along the longer side.
struct Grid {
    unsigned bw, bh, side, squares;
    Grid(unsigned w, unsigned h) {
        bw = (w + 3) / 4;
        bh = (h + 3) / 4;
        side = std::min(std::max(1u, pow2(w) / 4), std::max(1u, pow2(h) / 4));
        squares = (std::max(bw, bh) + side - 1) / side;
    }
    static unsigned spread(unsigned x) {
        x &= 0xffff;
        x = (x | (x << 8)) & 0x00ff00ff;
        x = (x | (x << 4)) & 0x0f0f0f0f;
        x = (x | (x << 2)) & 0x33333333;
        return (x | (x << 1)) & 0x55555555;
    }
    size_t at(unsigned x, unsigned y) const {
        const size_t square = x / side + y / side;  // one of the two is 0
        return square * side * side + (spread(y & (side - 1)) | (spread(x & (side - 1)) << 1));
    }
};

void colours(const unsigned char *p, unsigned char c[4][3]) {
    const unsigned a = u16(p), b = u16(p + 2);
    const unsigned v[2] = {a, b};
    for (int i = 0; i < 2; i++) {
        const unsigned r = v[i] >> 11, g = (v[i] >> 5) & 63, l = v[i] & 31;
        c[i][0] = static_cast<unsigned char>(r << 3 | r >> 2);
        c[i][1] = static_cast<unsigned char>(g << 2 | g >> 4);
        c[i][2] = static_cast<unsigned char>(l << 3 | l >> 2);
    }
    for (int k = 0; k < 3; k++) {  // always the four colour kind (the tool writes no other)
        c[2][k] = static_cast<unsigned char>((2 * c[0][k] + c[1][k]) / 3);
        c[3][k] = static_cast<unsigned char>((c[0][k] + 2 * c[1][k]) / 3);
    }
}
}  // namespace

size_t swizzled_size(unsigned w, unsigned h, unsigned codec) {
    const Grid g(w, h);
    return static_cast<size_t>(g.squares) * g.side * g.side * (codec == PackEntry::Bc1 ? 8 : 16);
}

unsigned char *swizzle(const unsigned char *blocks, unsigned w, unsigned h, unsigned codec) {
    const Grid g(w, h);
    const size_t n = codec == PackEntry::Bc1 ? 8 : 16;
    unsigned char *out = static_cast<unsigned char *>(std::calloc(1, swizzled_size(w, h, codec)));
    if (!out) return nullptr;
    for (unsigned y = 0; y < g.bh; y++)
        for (unsigned x = 0; x < g.bw; x++, blocks += n) std::memcpy(out + g.at(x, y) * n, blocks, n);
    return out;
}

unsigned char *to_rgba(const unsigned char *blocks, unsigned w, unsigned h, unsigned codec, bool swizzled) {
    const Grid g(w, h);
    const size_t n = codec == PackEntry::Bc1 ? 8 : 16;
    unsigned char *out = static_cast<unsigned char *>(std::malloc(static_cast<size_t>(w) * h * 4));
    if (!out) return nullptr;
    for (unsigned y = 0; y < g.bh; y++)
        for (unsigned x = 0; x < g.bw; x++) {
            const unsigned char *p = blocks + (swizzled ? g.at(x, y) : static_cast<size_t>(y) * g.bw + x) * n;
            unsigned alpha[8];
            uint64_t abits = 0;
            if (n == 16) {
                const unsigned a = p[0], b = p[1];
                alpha[0] = a;
                alpha[1] = b;
                if (a > b) {
                    for (unsigned i = 1; i < 7; i++) alpha[i + 1] = ((7 - i) * a + i * b) / 7;
                } else {
                    for (unsigned i = 1; i < 5; i++) alpha[i + 1] = ((5 - i) * a + i * b) / 5;
                    alpha[6] = 0;
                    alpha[7] = 255;
                }
                for (int i = 0; i < 6; i++) abits |= static_cast<uint64_t>(p[2 + i]) << (8 * i);
                p += 8;
            }
            unsigned char c[4][3];
            colours(p, c);
            const uint32_t bits = u32(p + 4);
            for (unsigned k = 0; k < 16; k++) {
                const unsigned px = x * 4 + k % 4, py = y * 4 + k / 4;
                if (px >= w || py >= h) continue;
                unsigned char *q = out + (static_cast<size_t>(py) * w + px) * 4;
                std::memcpy(q, c[(bits >> (2 * k)) & 3], 3);
                q[3] = n == 16 ? static_cast<unsigned char>(alpha[(abits >> (3 * k)) & 7]) : 255;
            }
        }
    return out;
}

}  // namespace bc
