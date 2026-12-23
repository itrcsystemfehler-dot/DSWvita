# Picture packs

`ux0:data/DeepSpaceWaifu/packs/` holds `index.dswi` and 23 `*.dswp` files:
`common`, `menu`, `stage_01` to `stage_20` and `rest`. Every picture is stored
once, 2695 in all. The packs are game data and do not belong in the repo.
All numbers are little endian. Reader: `source/pack.hpp`, `source/pack.cpp`.

## index.dswi

| Offset | Type | Meaning |
|---|---|---|
| 0 | char[4] | `DSWI` |
| 4 | u32 | version, 1 |
| 8 | u32 | build number, the same in every pack |
| 12 | u16 | number of packs |
| 14 | u16 | number of pictures |
| 16 | u32 | size of this file |

Then one 32 byte row per pack: char[28] file name (zero padded), u32 file size.
Then one 32 byte row per picture, sorted by name (byte order):

| Offset | Type | Meaning |
|---|---|---|
| 0 | u32 | name, offset into the names |
| 4 | u32 | offset in the pack (multiple of 16) |
| 8 | u32 | bytes stored |
| 12 | u32 | bytes after unpacking |
| 16, 18 | u16 | width, height in pixels |
| 20 | u8 | 0 PNG file, 1 BC1/DXT1 (opaque), 3 BC3/DXT5 |
| 21 | u8 | 1: LZ4 block, 0: stored as it is |
| 22 | u8 | pack number |
| 23 | u8 | 0 |
| 24 | u32 | CRC-32 of the stored bytes (the reader does not check it) |
| 28 | u32 | 0 |

Then the names, each ending with a zero byte. A name is the key in
manifest.json, or the file name without `.png` for gfx/extra.

## *.dswp

16 bytes: `DSWP`, u32 version, u32 build number, u32 file size. Then the data.

BC data is in the usual DDS order: 4x4 blocks row by row, ceil(w/4) x ceil(h/4),
no mipmaps, alpha not premultiplied. The reader puts the blocks into the GPU's
order (`bc::swizzle`). If the console needs another order, only code changes and
the packs stay as they are.

## In the loader

* A picture in a pack is read from it. Its PNG is the fallback when the index or
  a pack is missing, belongs to another build or cannot be read.
* The two effect pictures (`CARDFX_*`, `PRISMFX_*`) need RGBA and are unpacked
  by the CPU. Pictures whose pixels the code reads (`PLAYER_*`) are stored as PNG.
* An empty file `packs/software.txt` makes the CPU unpack all pictures to RGBA:
  slower and with today's memory use, for comparing when a picture looks wrong.
* **A PNG replaced later in gfx/ or gfx/extra/ has no effect** while a pack has a
  picture of that name. An update has to bring new packs, or leave them out.

## Not tested

The code under `#ifdef __vita__` has never been compiled or run:
`Assets::upload_blocks` and the sceIo part of pack.cpp. Points to check first:

1. `upload_blocks` takes memory with `vita2d_create_empty_texture_format` and sets
   `gxm_tex` up anew with `sceGxmTextureInitSwizzledArbitrary` (mip count 0, as
   vitaGL does). A refusal is logged and falls back to RGBA; wrong looking
   pictures are not noticed by the code.
2. Colour order (`UBC1_1BGR`, `UBC3_ABGR`) and pictures whose sides are no power of two.
3. vita2d rounds each texture up to 256 KB of video memory.
