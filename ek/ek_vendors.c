// The vendored libraries' implementations, in one translation unit. The builder compiles this file once per target
// and mode and builds the engine (and unity programs) with -DEK_VENDORS_SEPARATE, so edits to the engine don't
// recompile third-party code. A one-file program that includes ek_engine.c directly pulls this file in at the end.

#include "base/ek_base.h"

// sp.h (declarations came in through ek_base.h)
#define SP_IMPLEMENTATION
#include "sp/sp.h"

#if !defined(EK_CORE_ONLY)

#include "base/ek_math.h"

// stb_image and stb_image_write (ek/image/ek_image_codec.c)
void *ek_image_malloc(u64 size);
void *ek_image_realloc(void *p, u64 size);
#define STBI_MALLOC(sz)        ek_image_malloc((u64)(sz))
#define STBI_REALLOC(p, newsz) ek_image_realloc((p), (u64)(newsz))
#define STBI_FREE(p)           ((void)(p))
#define STBI_ASSERT(x)         EK_ASSERT(x)
#define STBI_MAX_DIMENSIONS 65535
#ifndef STBI_NO_STDIO
  #define STBI_NO_STDIO
#endif
#ifndef STBI_NO_HDR
  #define STBI_NO_HDR
#endif
#ifndef STBI_NO_LINEAR
  #define STBI_NO_LINEAR
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

#define STBIW_MALLOC(sz)        ek_image_malloc((u64)(sz))
#define STBIW_REALLOC(p, newsz) ek_image_realloc((p), (u64)(newsz))
#define STBIW_FREE(p)           ((void)(p))
#define STBIW_ASSERT(x)         EK_ASSERT(x)
#ifndef STBI_WRITE_NO_STDIO
  #define STBI_WRITE_NO_STDIO
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"

// stb_truetype (ek/text/ek_truetype.c)
void *ek_tt_malloc(u64 size, void *arena);
u64   ek_tt_strlen(const c8 *s);
#define STBTT_ifloor(x)       ((int)ek_floorf((f32)(x)))
#define STBTT_iceil(x)        ((int)ek_ceilf((f32)(x)))
#define STBTT_sqrt(x)         ek_sqrtf((f32)(x))
#define STBTT_pow(x, y)       ek_powf((f32)(x), (f32)(y))
#define STBTT_fmod(x, y)      ek_fmodf((f32)(x), (f32)(y))
#define STBTT_cos(x)          ek_cosf((f32)(x))
#define STBTT_acos(x)         ek_acosf((f32)(x))
#define STBTT_fabs(x)         ek_absf((f32)(x))
#define STBTT_malloc(x, u)    ek_tt_malloc((u64)(x), (u))
#define STBTT_free(x, u)      ((void)(x), (void)(u))
#define STBTT_assert(x)       EK_ASSERT(x)
#define STBTT_strlen(x)       ek_tt_strlen(x)
#define STBTT_memcpy(d, s, n) EK_MEM_COPY((d), (s), (n))
#define STBTT_memset(d, v, n) EK_MEM_SET((d), (v), (n))
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"

// kb_text_shape (ek/text/ek_kb.c)
#ifndef KB_TEXT_SHAPE_NO_CRT
  #define KB_TEXT_SHAPE_NO_CRT
#endif
#define KBTS_MEMSET(d, v, n) EK_MEM_SET((d), (v), (n))
#define KBTS_MEMCPY(d, s, n) EK_MEM_COPY((d), (s), (n))
#define KB_TEXT_SHAPE_IMPLEMENTATION
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif
#include "kb/kb_text_shape.h"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// qoa (ek/audio/ek_qoa.c)
#ifndef QOA_NO_STDIO
  #define QOA_NO_STDIO
#endif
#define QOA_MALLOC(sz) ((void)(sz), (void *)0)
#define QOA_FREE(p)    ((void)(p))
#define QOA_IMPLEMENTATION
#include "qo/qoa.h"

// dr_wav (ek/audio/ek_wav.c)
#ifndef DR_WAV_NO_STDIO
  #define DR_WAV_NO_STDIO
#endif
#ifndef DR_WAV_NO_WCHAR
  #define DR_WAV_NO_WCHAR
#endif
#define DRWAV_PRIVATE static
#define DRWAV_ASSERT(x)                 EK_ASSERT(x)
#define DRWAV_MALLOC(sz)                ((void)(sz), (void *)0)
#define DRWAV_REALLOC(p, sz)            ((void)(p), (void)(sz), (void *)0)
#define DRWAV_FREE(p)                   ((void)(p))
#define DRWAV_COPY_MEMORY(dst, src, sz) EK_MEM_COPY((dst), (src), (sz))
#define DRWAV_ZERO_MEMORY(p, sz)        EK_MEM_ZERO((p), (sz))
#define DR_WAV_IMPLEMENTATION
#include "dr/dr_wav.h"

// dr_mp3 (ek/audio/ek_mp3.c)
#ifndef DR_MP3_NO_STDIO
  #define DR_MP3_NO_STDIO
#endif
#ifndef DR_MP3_NO_WCHAR
  #define DR_MP3_NO_WCHAR
#endif
#ifndef DR_MP3_NO_SIMD
  #define DR_MP3_NO_SIMD
#endif
#define DRMP3_PRIVATE static
#define DRMP3_ASSERT(x)                 EK_ASSERT(x)
#define DRMP3_MALLOC(sz)                ((void)(sz), (void *)0)
#define DRMP3_REALLOC(p, sz)            ((void)(p), (void)(sz), (void *)0)
#define DRMP3_FREE(p)                   ((void)(p))
#define DRMP3_COPY_MEMORY(dst, src, sz) EK_MEM_COPY((dst), (src), (sz))
#define DRMP3_MOVE_MEMORY(dst, src, sz) EK_MEM_MOVE((dst), (src), (sz))
#define DRMP3_CMP_MEMORY(a, b, sz)      __builtin_memcmp((a), (b), (__SIZE_TYPE__)(sz))
#define DRMP3_ZERO_MEMORY(p, sz)        EK_MEM_ZERO((p), (sz))
#define DR_MP3_IMPLEMENTATION
#include "dr/dr_mp3.h"

// stb_vorbis (ek/audio/ek_vorbis.c)
#include <stdlib.h>
#include <string.h>
#include <math.h>
#undef alloca // <stdlib.h> may define it
#define malloc(sz)  ((void)(sz), (void *)0)
#define free(p)     ((void)(p))
#define alloca(sz)  ((void)(sz), (void *)0)
#ifndef STB_VORBIS_NO_STDIO
  #define STB_VORBIS_NO_STDIO
#endif
#ifndef STB_VORBIS_NO_PUSHDATA_API
  #define STB_VORBIS_NO_PUSHDATA_API
#endif
#undef STB_VORBIS_HEADER_ONLY // the adapter brought in declarations only: now the rest
#include "stb/stb_vorbis.h"
// stb_vorbis leaves one-letter macros behind (its channel tables): out of the rest of the TU.
#undef L
#undef C
#undef R
#undef PLAYBACK_MONO
#undef PLAYBACK_LEFT
#undef PLAYBACK_RIGHT
#undef malloc
#undef free
#undef alloca
#undef CHECK // stb_vorbis's own; tests have one

#if !defined(EK_NO_VIDEO)

// pl_mpeg (ek/video/ek_mpeg1.c)
void *ek_plm_malloc(u64 size);
void *ek_plm_realloc(void *p, u64 size);
#ifndef PLM_NO_STDIO
  #define PLM_NO_STDIO
#endif
#define PLM_MALLOC(sz)        ek_plm_malloc((u64)(sz))
#define PLM_REALLOC(p, newsz) ek_plm_realloc((p), (u64)(newsz))
#define PLM_FREE(p)           ((void)(p))
#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg/pl_mpeg.h"

#if defined(EK_VIDEO_H264)
// minih264e (ek/video/ek_h264.c)
#ifndef H264E_MAX_THREADS
  #define H264E_MAX_THREADS 0
#endif
#define MINIH264_IMPLEMENTATION
#include "minih264/minih264e.h"
// What its implementation defines, gone again: the unity build may go on after it.
#undef ABS
#undef ADJUSTABLE
#undef ALIGN
#undef ALIGN_128BIT
#undef ALIGN2
#undef ALLOC
#undef ALPHA_OFS
#undef AVAIL
#undef AVAIL_L
#undef AVAIL_T
#undef AVAIL_TL
#undef AVAIL_TR
#undef BETA_OFS
#undef BS_BITS
#undef BS_CLOSE
#undef BS_OPEN
#undef BS_PUT
#undef CMP_1
#undef CMP_BETA
#undef CODE
#undef CODE8
#undef default_base_mode_flag
#undef dependency_id
#undef DQP_CHROMA
#undef h264e_bs_byte_align
#undef h264e_bs_byte_align_neon
#undef h264e_bs_flush
#undef h264e_bs_flush_neon
#undef h264e_bs_get_pos_bits
#undef h264e_bs_get_pos_bits_neon
#undef h264e_bs_init_bits
#undef h264e_bs_init_bits_neon
#undef h264e_bs_put_bits
#undef h264e_bs_put_bits_neon
#undef h264e_bs_put_golomb
#undef h264e_bs_put_golomb_neon
#undef h264e_bs_put_sgolomb
#undef h264e_bs_put_sgolomb_neon
#undef H264E_CONFIGS_COUNT
#undef h264e_copy_16x16
#undef h264e_copy_8x8
#undef h264e_copy_borders
#undef h264e_copy_borders_neon
#undef h264e_deblock_chroma
#undef h264e_deblock_luma
#undef h264e_denoise_run
#undef H264E_ENABLE_DENOISE
#undef H264E_ENABLE_NEON
#undef H264E_ENABLE_PLAIN_C
#undef H264E_ENABLE_SSE2
#undef h264e_intra_choose_4x4
#undef h264e_intra_predict_16x16
#undef h264e_intra_predict_chroma
#undef h264e_qpel_average_wh_align
#undef h264e_qpel_interpolate_chroma
#undef h264e_qpel_interpolate_luma
#undef h264e_quant_chroma_dc
#undef h264e_quant_luma_dc
#undef H264E_RATE_CONTROL_GOLDEN_FRAMES
#undef h264e_restrict
#undef h264e_sad_mb_unlaign_8x8
#undef h264e_sad_mb_unlaign_wh
#undef h264e_transform_add
#undef h264e_transform_sub_quant_dequant
#undef h264e_vlc_encode
#undef h264e_vlc_encode_neon
#undef HALFSUM
#undef IS_ALIGNED
#undef IS_NULL
#undef L0
#undef L1
#undef L2
#undef L3
#undef log2_max_frame_num_minus4
#undef MAP_NAME
#undef MAX
#undef MAX8X8_MODES
#undef MAX_LONG_TERM_FRAMES
#undef MAX_MV_CAND
#undef MB_FLAG_SLICE_START_DEBLOCK_2
#undef MB_FLAG_SVC_INTRA
#undef me_mv_cand_cost
#undef MIN
#undef minih264_cpuid
#undef MINIH264_ONLY_SIMD
#undef MIN_QP
#undef MM_LOAD_8TO16
#undef MM_LOAD_8TO16_2
#undef MM_LOAD_REG
#undef MUL_LAMBDA
#undef MV_GUARD
#undef MV_NA
#undef MVPRED_L
#undef MVPRED_MEDIAN
#undef MVPRED_U
#undef MVPRED_UR
#undef MV_RANGE
#undef NNZ_NA
#undef OFFS_DEQUANT_VECT
#undef OFFS_QUANT_VECT
#undef OFFS_RND_INTER
#undef OFFS_RND_INTRA
#undef OFFS_THR_1_OFF
#undef OFFS_THR2_INTER
#undef OFFS_THR_2_OFF
#undef OFFS_THR_INTER
#undef ONE_BILIN
#undef Q_BILIN
#undef QDQ_MODE_CHROMA
#undef QDQ_MODE_INTER
#undef QDQ_MODE_INTRA_16
#undef QDQ_MODE_INTRA_4
#undef quality_id
#undef SCALABLE_BASELINE
#undef SE
#undef SLICE_TYPE_I
#undef SLICE_TYPE_P
#undef SMOOTH
#undef SQR
#undef SQRP
#undef STARTCODE_4BYTES
#undef SUM_DIF
#undef SWAP
#undef SWAP32
#undef SWAP_XMM
#undef SWAP_XMM2
#undef T1
#undef TEST
#undef TR16
#undef TR32
#undef TR8
#undef TRANSFORM
#undef TRANSPOSE_BLOCK
#undef U
#undef U0
#undef U1
#undef U2
#undef U3
#undef U4
#undef U5
#undef U6
#undef U7
#undef UE
#undef uintptr_t
#undef UL
#undef UNZIGSAG_IN_QUANT
#undef VTEST
#endif // EK_VIDEO_H264

#endif // !EK_NO_VIDEO

#if !defined(EK_BASE_ONLY) && defined(EK_GPU_VULKAN)
// volk (ek/gpu/vulkan/ek_gpu_vulkan.c)
#if defined(EK_WSI_X11) && !defined(VK_USE_PLATFORM_XLIB_KHR)
  #define VK_USE_PLATFORM_XLIB_KHR
#endif
#if defined(EK_WSI_WAYLAND) && !defined(VK_USE_PLATFORM_WAYLAND_KHR)
  #define VK_USE_PLATFORM_WAYLAND_KHR
#endif
#if defined(EK_WSI_WIN32) && !defined(VK_USE_PLATFORM_WIN32_KHR)
  #define VK_USE_PLATFORM_WIN32_KHR
#endif
#define VOLK_IMPLEMENTATION
#include "volk/volk.h"
#endif

#endif // !EK_CORE_ONLY
