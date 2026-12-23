// Pictures packed into a few big files: packs/index.dswi names every picture
// and says where it lies in which packs/*.dswp. Opening a file on the memory
// card costs about 0.13 s, whatever its size, so a stage of 150 PNGs spent its
// loading time opening them. The format is described in docs/packs.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct PackEntry {
    enum Codec : uint8_t { Png = 0, Bc1 = 1, Bc3 = 3 };
    uint32_t name = 0;    // offset into the names
    uint32_t offset = 0;  // in the pack file
    uint32_t stored = 0;  // bytes in the file
    uint32_t size = 0;    // bytes after unpacking
    uint16_t w = 0, h = 0;
    uint8_t codec = 0;
    uint8_t lz4 = 0;  // 1: LZ4 block, 0: stored as it is
    uint8_t file = 0;
    uint8_t zero = 0;
    uint32_t crc = 0;  // CRC-32 of the stored bytes (checked by the PC tool)
};

class Packs {
public:
    ~Packs();
    // Reads dir + "index.dswi". false: no packs (or broken ones), the single
    // PNGs are used. dir ends with '/'.
    bool open(const std::string &dir, std::string &message);
    // nullptr when the picture is in no usable pack
    const PackEntry *find(const std::string &name) const;
    // The unpacked bytes (malloc, e.size of them), nullptr on an error.
    // One thread at a time in read_stored(); unpack() from any thread.
    unsigned char *read_stored(const PackEntry &e);
    static unsigned char *unpack(const PackEntry &e, unsigned char *stored);  // takes stored
    size_t count() const { return entries_.size(); }

private:
    struct File {
        std::string path;
        uint32_t size = 0;
        intptr_t handle = 0;  // SceUID + 1 or FILE *, 0: not open
        bool bad = false;
    };
    std::vector<File> files_;
    std::vector<PackEntry> entries_;  // sorted by name (strcmp)
    std::string names_;
    uint32_t build_ = 0;
    bool open_file(File &f);
    void close_file(File &f);
    static bool read_at(File &f, uint32_t offset, unsigned char *to, uint32_t n);
};

namespace bc {
// LZ4 block -> exactly n bytes; false when the data is broken
bool lz4(const unsigned char *src, size_t src_n, unsigned char *dst, size_t n);
// bytes of a picture in the GPU's block order (sceGxmTextureInitSwizzledArbitrary)
size_t swizzled_size(unsigned w, unsigned h, unsigned codec);
// blocks row by row -> the GPU's block order (malloc)
unsigned char *swizzle(const unsigned char *blocks, unsigned w, unsigned h, unsigned codec);
// -> RGBA (malloc); swizzled: the blocks are in the GPU's order
unsigned char *to_rgba(const unsigned char *blocks, unsigned w, unsigned h, unsigned codec, bool swizzled);
}  // namespace bc
