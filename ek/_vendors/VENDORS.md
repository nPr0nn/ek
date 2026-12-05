# Third-party code

Every entry is vendored at a pinned commit. Record the commit, licence and any
local patch here before (or in the same change as) vendoring or editing it.
A credits file generated from this list ships with every build.

| Library            | Folder     | Used for                  | Ships in                  | Licence                          | Commit / version | Local patches |
| ------------------ | ---------- | ------------------------- | ------------------------- | -------------------------------- | ---------------- | ------------- |
| sp.h               | `sp/`      | standard library          | runtime + tools           | MIT                              | copied 2026-11-19, commit not recorded | see below |
| Box2D              | `box2d/`   | 2D physics                | runtime                   | MIT                              | not vendored yet | none          |
| Box3D              | `box3d/`   | 3D physics                | runtime                   | MIT                              | not vendored yet | none          |
| Vulkan headers     | `vulkan/`  | Vulkan API; the backend's function tables (`ek/gpu/vulkan/ek_vk_fns.h/.c`) are generated from the same tag's `registry/vk.xml` (not vendored: `tools/vulkan/vk_fns.py VK_XML`) | runtime (Vulkan builds) | Apache-2.0 or MIT | KhronosGroup/Vulkan-Headers v1.4.358 (C headers + `vk_video/` only) | none |
| Wayland protocols  | `wayland/` | Wayland protocol descriptions; `ek/platform/linux/ek_wayland_protocols.h` is made from them by `tools/wayland/protocols.py` | runtime (Linux) | MIT (in each file; their notices are copied into the generated header) | wayland 1.26.0 (`wayland.xml`), wayland-protocols 1.49 (the rest) | none |
| X11 headers        | `X11/`     | declarations for the X11 window system (Xlib, Xutil, XKB, Xcursor, XInput 2, RandR, Xrender, Xfixes, Xge, keysyms): only the 24 files the backend includes | runtime (Linux; libraries load at runtime) | MIT / X11 (in each file; `Xatom.h` is generated) | libx11 1.8.14, xorgproto 2026.1, libxi 1.8.4, libxrandr 1.5.5, libxcursor 1.2.3, libxrender 0.9.13, libxfixes 6.0.2, libxext (Xge.h) | none |
| kb_text_shape.h    | `kb/`      | segmentation, shaping     | runtime                   | zlib                             | v2.32, commit not recorded | 0001–0015 |
| stb_truetype.h     | `stb/`     | font parsing (outlines, metrics); its rasterizer is our tests' reference | runtime | public domain or MIT | v1.28, commit not recorded | none |
| Noto Sans, Sans Bold, Sans Mono, Sans Arabic, Sans Devanagari | `fonts/` | built-in fonts; script and fallback tests | runtime data (`data/fonts/`) | SIL OFL 1.1 (`fonts/OFL.txt`) | unhinted TTF, notofonts.github.io @ 28b15b4b (2024-11-21); versions 2.015, 2.015, 2.014, 2.013, 2.007 | none |
| Latin Modern Math | `fonts/` | built-in OpenType `MATH` font (`ek_font_math`, LaTeX typesetting) | runtime data (`data/fonts/`) | GUST Font License (LPPL 1.3c; `fonts/GUST-FONT-LICENSE.txt`, shipped beside it; unmodified, so no rename) | `latinmodern-math.otf` v1.959 (TeX Live `lm-math`) | none |
| dr_wav.h           | `dr/`      | WAV decoding              | runtime + tools           | public domain or MIT-0           | v0.14.7 (dev), commit not recorded | none |
| dr_mp3.h           | `dr/`      | MP3 decoding              | runtime                   | public domain or MIT-0           | v0.7.5 (dev), commit not recorded | none |
| stb_vorbis.h       | `stb/`     | Ogg Vorbis decoding       | runtime + tools           | public domain or MIT             | v1.25, commit not recorded | none |
| stb_image.h        | `stb/`     | image decoding            | runtime (desktop; web later) + tools | public domain or MIT  | v2.34, commit not recorded | none |
| stb_image_write.h  | `stb/`     | PNG writing (screenshots) | runtime (desktop; web later) + tools | public domain or MIT  | v1.19, commit not recorded | none |
| minih264e.h        | `minih264/` | H.264 encoding (video capture: `.mov`, `.mp4`) | runtime (desktop capture) | CC0 1.0 (public domain; `minih264/LICENSE`) | lieff/minih264 @ 207dee34 (2026-11-16) | see below |
| pl_mpeg.h          | `pl_mpeg/` | MPEG-1 video + MP2 audio decoding (video playback) | runtime | MIT (in the header) | phoboslab/pl_mpeg @ c871f2be (2025-12-30) | see below |
| cgltf.h            | `cgltf/`   | glTF import (`ek/cook/ek_cook.c`) | the builder's cooker, never games | MIT                              | v1.15            | none          |
| slangc             | `../../tools/bin/` | shader compiling     | tools (binary, not committed) | confirm before shipping      | not installed    | none          |
| OpenXR loader      | (later)    | VR                        | runtime (VR builds)       | Apache-2.0                       | later            | none          |

## Local patches

Each patch is a unified diff in `_patches/<library>/`, numbered in the order applied, made against the file as it
was before that patch. Re-apply them in order after updating a library; offer the general ones upstream.

| Library | Patch | What and why | Upstream |
| ------- | ----- | ------------ | -------- |
| sp.h | [0001-mem-fill-memset](_patches/sp/0001-mem-fill-memset.patch) | `sp_mem_fill`, `sp_mem_fill_u8`, `sp_mem_zero`: one `memset` for byte fills and a doubling copy for longer patterns, instead of one (indirect) `memcpy` call per repetition. Zeroing 48 KB was 49 152 calls; 20 000 quads a frame cost ~4 ms in arena pushes. | to offer |
| sp.h | [0002-wasm-futex](_patches/sp/0002-wasm-futex.patch) | `sp_sys_futex_wait/wake/wake_all` on wasm with threads (`__wasm_atomics__`): `memory.atomic.wait32/notify`. Was a no-op returning false, so sp's mutex, condition variable and semaphore couldn't block on wasm. | to offer |
| sp.h | [0003-wasm-tls](_patches/sp/0003-wasm-tls.patch) | On wasm, `sp_tls_block` (sp's whole TLS there) is `SP_THREAD_LOCAL`, and `sp_tls_once` is an atomic 0/1/2 state machine instead of a plain flag. Both were shared across threads. | to offer |
| minih264e.h | [0001-null-neighbour-offset](_patches/minih264/0001-null-neighbour-offset.patch) | Guard `left + 16` / `top + 16` when a macroblock neighbour is missing (`NULL`): offsetting `NULL` is UB and stops dev builds under UBSan. | to offer |
| minih264e.h | [0002-null-chroma-dc-offset](_patches/minih264/0002-null-chroma-dc-offset.patch) | Guard `left + 4` / `top + 4` and `left += 8` / `top += 8` in chroma DC prediction (SSE2, NEON, plain C) when `left`/`top` is `NULL` (UBSan pointer-overflow). | to offer |
| minih264e.h | [0003-arm64-msvc-clz](_patches/minih264/0003-arm64-msvc-clz.patch) | Skip its own `__clz` on ARM64 Windows, where the compiler declares one (Windows on ARM builds failed with a redefinition). | to offer |
| pl_mpeg.h | [0001-seek-byterate-div0](_patches/pl_mpeg/0001-seek-byterate-div0.patch) | Guard `duration` and `packet->pts - cur_time` against zero/near-zero division and clamp `offset` in `plm_demux_seek`: dividing by `0.0` produced `±inf` cast to `long` (UBSan). | to offer |
| kb_text_shape.h | [0001-variation-bounds](_patches/kb/0001-variation-bounds.patch) | Item variation stores: outer, inner and region indices (from device tables, HVAR, MVAR) checked against the store; LONG_WORDS rows (HVAR uses them: HarfBuzz's `hvar-long-deltas.ttf` read 32 K deltas) read and checked, half-word bytes checked too, no more words than regions. fvar with more than 32 axes, another axis record size or short instances, and avar without one map per fvar axis or with maps past the table: read as absent. NaN normalized coordinates map to 0. | to offer |
| kb_text_shape.h | [0002-typed-marks](_patches/kb/0002-typed-marks.patch) | The font check skipped any subtable whose first byte was already checked, so an offset into other data (or an offset of 0, pointing at its own parent) was read as a subtable nobody checked. Each checked object now records its kind and parameter (lookup type, mark class count) at its start; it is skipped only for the same kind, else checked again (bounds only: the bytes are swapped once). Value records are always checked (their device offsets depend on the parent), and not unpacked when out of bounds. Scratch memory grows to 4 bytes per byte of the blob. | to offer |
| kb_text_shape.h | [0003-axis-ranges](_patches/kb/0003-axis-ranges.patch) | fvar axes must have min ≤ default ≤ max, or the font isn't variable (normalizing divided by zero; inf converted to int). | to offer |
| kb_text_shape.h | [0004-no-rewrite-when-shared](_patches/kb/0004-no-rewrite-when-shared.patch) | The feature check clips and sorts lookup indices in place; checked again over bytes that belong to another object (0002), it rejects the font instead of rewriting them. Normalized coordinate vectors hold 32 entries, 0 past the font's axes, so a store naming more axes than fvar reads zeros (replaces 0001's region-count rewrite, which had the same problem). | to offer |
| kb_text_shape.h | [0005-feature-index](_patches/kb/0005-feature-index.patch) | Langsys feature indices are checked against the feature list (an empty feature past its end). | to offer |
| kb_text_shape.h | [0006-null-offsets](_patches/kb/0006-null-offsets.patch) | Chained context format 2 class definitions and anchor device tables with offset 0 are none, as the shaper reads them; the check followed them to the parent, which 0002 then rejected (three of HarfBuzz's test fonts). | to offer |
| kb_text_shape.h | [0007-name-strings](_patches/kb/0007-name-strings.patch) | name records whose string lies outside the table read as empty (kb hashes the full name when it builds a shaping configuration). | to offer |
| kb_text_shape.h | [0008-class-bounds](_patches/kb/0008-class-bounds.patch) | ClassDef format 1 tested the glyph id where it meant the class before indexing a 1024-class bitmap (stack overflow); GDEF glyph classes past 15 no longer shift `1 << Class` out of range. | to offer |
| kb_text_shape.h | [0009-checked-counts](_patches/kb/0009-checked-counts.patch) | Chained context format 3 and reverse chain substitutions read their counts unchecked to size the bounds check; each count is now read through the check before what it counts. | to offer |
| kb_text_shape.h | [0010-short-tables](_patches/kb/0010-short-tables.patch) | A table shorter than its header is dropped (GSUB and GPOS headers were read anyway); a chained rule with an input count of 0 (it includes the first glyph) rejects the font instead of reading `Input[-1]`. | to offer |
| kb_text_shape.h | [0011-classes-and-counts](_patches/kb/0011-classes-and-counts.patch) | GDEF glyph classes past 4 read as none (`1 << Class` again); FeatureVariations' 32-bit record count must fit the table (4 billion iterations). | to offer |
| kb_text_shape.h | [0012-rule-and-record-counts](_patches/kb/0012-rule-and-record-counts.patch) | Sequence rules with a glyph count of 0 reject the font (`GlyphCount - 1` wrapped); PairPos format 2's Class1Count × Class2Count records must fit the table before they are checked one by one. | to offer |
| kb_text_shape.h | [0013-class-rule-count](_patches/kb/0013-class-rule-count.patch) | 0012's glyph count check for class sequence rules. | to offer |
| kb_text_shape.h | [0014-coverage-indexes](_patches/kb/0014-coverage-indexes.patch) | A glyph whose coverage index is past the subtable's array (substitutes, sets, value and entry/exit records, mark and base arrays) is not covered, as in HarfBuzz; a mark class past MarkClassCount finds no anchor; a ligature component without an anchor takes no mark (a null anchor was read); extensions of extensions are rejected (GSUB looped forever, GPOS recursed); chained class rule set indexes are bounded. | to offer |
| kb_text_shape.h | [0015-gdef-sets-and-pref](_patches/kb/0015-gdef-sets-and-pref.patch) | Lookups read GDEF's mark glyph sets in GDEF 1.0 and 1.1 (which have none: past the header) and in formats other than 1 (unchecked); an Indic pref substitution matching on the first post-base glyph wrote through a null pointer. | to offer |

Pristine hashes before patch 0001 (2026-11-20): `sp.h` ca2bba87201c…d301, `sp_http.h` 4485c1ee1eb9…960d,
`sp_glob.h` 307747ad80e1…0754 (sha256).
`kb_text_shape.h` before patch 0001 (2026-12-03): a938d2ec156d…fe65 (sha256).
