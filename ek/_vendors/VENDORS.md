# Third-party code

Every entry is vendored at a pinned commit. Record the commit, licence and any
local patch here before (or in the same change as) vendoring or editing it.
A credits file generated from this list ships with every build.

| Library            | Folder     | Used for                  | Ships in                  | Licence                          | Commit / version | Local patches |
| ------------------ | ---------- | ------------------------- | ------------------------- | -------------------------------- | ---------------- | ------------- |
| sp.h               | `sp/`      | standard library          | runtime + tools           | MIT                              | copied 2026-11-19, commit not recorded | see below |
| Box2D              | `box2d/`   | 2D physics                | runtime                   | MIT                              | not vendored yet | none          |
| Box3D              | `box3d/`   | 3D physics                | runtime                   | MIT                              | not vendored yet | none          |
| volk               | `volk/`    | Vulkan loading            | runtime (Vulkan builds)   | MIT                              | `VOLK_HEADER_VERSION` 358, commit not recorded | none |
| Vulkan headers     | `vulkan/`  | Vulkan API                | runtime (Vulkan builds)   | Apache-2.0 or MIT                | 1.4.358 (C headers + `vk_video/` only) | none |
| Wayland protocols  | `wayland/` | Wayland protocol descriptions; `ek/platform/linux/ek_wayland_protocols.h` is made from them by `tools/wayland/protocols.py` | runtime (Linux) | MIT (in each file; their notices are copied into the generated header) | wayland 1.26.0 (`wayland.xml`), wayland-protocols 1.49 (the rest) | none |
| X11 headers        | `X11/`     | declarations for the X11 window system (Xlib, Xutil, XKB, Xcursor, XInput 2, RandR, Xrender, Xfixes, Xge, keysyms): only the 24 files the backend includes | runtime (Linux; libraries load at runtime) | MIT / X11 (in each file; `Xatom.h` is generated) | libx11 1.8.14, xorgproto 2026.1, libxi 1.8.4, libxrandr 1.5.5, libxcursor 1.2.3, libxrender 0.9.13, libxfixes 6.0.2, libxext (Xge.h) | none |
| kb_text_shape.h    | `kb/`      | segmentation, shaping     | runtime                   | zlib                             | v2.32, commit not recorded | none |
| stb_truetype.h     | `stb/`     | font parsing (outlines, metrics); its rasterizer is our tests' reference | runtime | public domain or MIT | v1.28, commit not recorded | none |
| Noto Sans, Sans Bold, Sans Mono, Sans Arabic, Sans Devanagari | `fonts/` | built-in fonts; script and fallback tests | runtime data (`data/fonts/`) | SIL OFL 1.1 (`fonts/OFL.txt`) | unhinted TTF, notofonts.github.io @ 28b15b4b (2024-11-21); versions 2.015, 2.015, 2.014, 2.013, 2.007 | none |
| Latin Modern Math | `fonts/` | built-in OpenType `MATH` font (`ek_font_math`, LaTeX typesetting) | runtime data (`data/fonts/`) | GUST Font License (LPPL 1.3c; `fonts/GUST-FONT-LICENSE.txt`, shipped beside it; unmodified, so no rename) | `latinmodern-math.otf` v1.959 (TeX Live `lm-math`) | none |
| qoa.h              | `qo/`      | QOA decoding (frame API) and encoding (`ek_audioconv`, tests) | runtime + tools | MIT                | copied 2026-11-23, commit not recorded | none |
| dr_wav.h           | `dr/`      | WAV decoding              | runtime + tools           | public domain or MIT-0           | v0.14.7 (dev), commit not recorded | none |
| dr_mp3.h           | `dr/`      | MP3 decoding              | runtime                   | public domain or MIT-0           | v0.7.5 (dev), commit not recorded | none |
| dr_flac.h          | `dr/`      | FLAC decoding             | not used yet              | public domain or MIT-0           | v0.13.5 (dev), commit not recorded | none |
| stb_vorbis.h       | `stb/`     | Ogg Vorbis decoding       | runtime + tools           | public domain or MIT             | v1.25, commit not recorded | none |
| stb_image.h        | `stb/`     | image decoding            | runtime (desktop; web later) + tools | public domain or MIT  | v2.34, commit not recorded | none |
| stb_image_write.h  | `stb/`     | PNG writing (screenshots) | runtime (desktop; web later) + tools | public domain or MIT  | v1.19, commit not recorded | none |
| minih264e.h        | `minih264/` | H.264 encoding (video capture: `.mov`, `.mp4`) | runtime (desktop capture) | CC0 1.0 (public domain; `minih264/LICENSE`) | lieff/minih264 @ 207dee34 (2026-11-16) | see below |
| pl_mpeg.h          | `pl_mpeg/` | MPEG-1 video + MP2 audio decoding (video playback) | runtime | MIT (in the header) | phoboslab/pl_mpeg @ c871f2be (2025-12-30) | see below |
| cgltf.h            | `../../tools/cook/_vendors/cgltf/` | glTF import               | tools                     | MIT                              | v1.15            | none          |
| slangc             | `../../tools/bin/` | shader compiling     | tools (binary, not committed) | confirm before shipping      | not installed    | none          |
| OpenXR loader      | (later)    | VR                        | runtime (VR builds)       | Apache-2.0                       | later            | none          |

## Local patches

Each patch is a unified diff in `patches/<library>/`, numbered in the order applied, made against the file as it
was before that patch. Re-apply them in order after updating a library; offer the general ones upstream.

| Library | Patch | What and why | Upstream |
| ------- | ----- | ------------ | -------- |
| sp.h | [0001-mem-fill-memset](patches/sp/0001-mem-fill-memset.patch) | `sp_mem_fill`, `sp_mem_fill_u8`, `sp_mem_zero`: one `memset` for byte fills and a doubling copy for longer patterns, instead of one (indirect) `memcpy` call per repetition. Zeroing 48 KB was 49 152 calls; 20 000 quads a frame cost ~4 ms in arena pushes. | to offer |
| sp.h | [0002-wasm-futex](patches/sp/0002-wasm-futex.patch) | `sp_sys_futex_wait/wake/wake_all` on wasm with threads (`__wasm_atomics__`): `memory.atomic.wait32/notify`. Was a no-op returning false, so sp's mutex, condition variable and semaphore couldn't block on wasm. | to offer |
| sp.h | [0003-wasm-tls](patches/sp/0003-wasm-tls.patch) | On wasm, `sp_tls_block` (sp's whole TLS there) is `SP_THREAD_LOCAL`, and `sp_tls_once` is an atomic 0/1/2 state machine instead of a plain flag. Both were shared across threads. | to offer |
| minih264e.h | [0001-null-neighbour-offset](patches/minih264/0001-null-neighbour-offset.patch) | Guard `left + 16` / `top + 16` when a macroblock neighbour is missing (`NULL`): offsetting `NULL` is UB and stops dev builds under UBSan. | to offer |
| minih264e.h | [0002-null-chroma-dc-offset](patches/minih264/0002-null-chroma-dc-offset.patch) | Guard `left + 4` / `top + 4` and `left += 8` / `top += 8` in chroma DC prediction (SSE2, NEON, plain C) when `left`/`top` is `NULL` (UBSan pointer-overflow). | to offer |
| minih264e.h | [0003-arm64-msvc-clz](patches/minih264/0003-arm64-msvc-clz.patch) | Skip its own `__clz` on ARM64 Windows, where the compiler declares one (Windows on ARM builds failed with a redefinition). | to offer |
| pl_mpeg.h | [0001-seek-byterate-div0](patches/pl_mpeg/0001-seek-byterate-div0.patch) | Guard `duration` and `packet->pts - cur_time` against zero/near-zero division and clamp `offset` in `plm_demux_seek`: dividing by `0.0` produced `±inf` cast to `long` (UBSan). | to offer |

Pristine hashes before patch 0001 (2026-11-20): `sp.h` ca2bba87201c…d301, `sp_http.h` 4485c1ee1eb9…960d,
`sp_glob.h` 307747ad80e1…0754 (sha256).
