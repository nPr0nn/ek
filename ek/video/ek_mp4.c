// MP4 and QuickTime files (ek_video.h): ISO/IEC 14496-12 boxes for one H.264
// video track and one audio track (PCM 'sowt' in .mov, or AAC-LC 'mp4a' +
// 'esds' in .mp4/.mov). Samples are kept as they come (coded bytes in one
// non-chaining arena, their table in another); finish writes faststart: ftyp,
// moov (index first, built in two passes once its size fixes mdat's start),
// then mdat with every sample in order. Pure. Unity fragment.

#define EK_MP4_VIDEO_SCALE 90000u // video ticks a second (MPEG's clock): durations round to 11 us

typedef struct {
  const u8 *data;
  u32 size;
  u32 duration; // video: ticks; PCM: frames; AAC: samples per access unit (1024)
  bool key;
  bool audio;
} ek_mp4_sample_t;

struct ek_mp4 {
  ek_mp4_desc_t d;
  ek_arena_t *data;  // sample bytes (length-prefixed NAL units, PCM, AAC)
  ek_arena_t *table; // ek_mp4_sample_t, contiguous in file order
  ek_mp4_sample_t *samples;
  u64 count, video, audio; // total samples; video frames; total audio PCM frames
  u64 audio_samples;       // AAC access units (or PCM chunks)
  u64 audio_bytes;         // total audio payload bytes (for esds bitrate)
  u32 audio_max_bytes;     // largest AAC access unit
  u64 ticks;               // video ticks so far (always equals sum of video sample durations)
  f64 seconds;             // video seconds so far (durations round from running total: no drift)
  u8 sps[256], pps[256];
  u32 sps_len, pps_len;
  ek_arena_t *box; // ftyp, moov and mdat header while finishing
};

ek_mp4_t *ek_mp4_create(const ek_mp4_desc_t *desc) {
  // Non-chaining reservations: samples[], multi-NAL frames and box patching need contiguous spans.
  if (ek_platform_vm_reserve_limit() < EK_GB(16)) return NULL;
  ek_arena_t *data = ek_arena_create_pro(EK_GB(16), 0);
  ek_arena_t *table = ek_arena_create_pro(EK_GB(1), 0);
  ek_arena_t *box = ek_arena_create_pro(EK_GB(1), 0);
  if (!data || !table || !box) {
    if (data) ek_arena_destroy(data);
    if (table) ek_arena_destroy(table);
    if (box) ek_arena_destroy(box);
    return NULL;
  }
  ek_mp4_t *m = EK_PUSH(box, ek_mp4_t);
  m->d = *desc;
  if (!m->d.audio_rate || !m->d.audio_channels) {
    m->d.audio_rate = 0;
    m->d.audio_codec = EK_MP4_AUDIO_NONE;
  } else if (m->d.audio_codec == EK_MP4_AUDIO_NONE) {
    m->d.audio_codec = m->d.quicktime ? EK_MP4_AUDIO_PCM : EK_MP4_AUDIO_AAC;
  }
  if (!m->d.quicktime && m->d.audio_codec == EK_MP4_AUDIO_PCM) {
    m->d.audio_rate = 0; // PCM in .mp4 plays almost nowhere
    m->d.audio_codec = EK_MP4_AUDIO_NONE;
  }
  m->data = data;
  m->table = table;
  m->box = box;
  m->samples = (ek_mp4_sample_t *)ek_arena_push(table, 0, 8);
  return m;
}

void ek_mp4_destroy(ek_mp4_t *m) {
  if (!m) return;
  ek_arena_destroy(m->data);
  ek_arena_destroy(m->table);
  ek_arena_destroy(m->box); // m lives here: last
}

u64 ek_mp4_video_frames(const ek_mp4_t *m) {
  return m->video;
}

static ek_mp4_sample_t *ek_mp4_push(ek_mp4_t *m) {
  ek_mp4_sample_t *s = EK_PUSH(m->table, ek_mp4_sample_t);
  if (s) m->count++;
  return s;
}

bool ek_mp4_video(ek_mp4_t *m, sp_mem_slice_t annex_b, f64 seconds, bool key) {
  if (seconds < 0.0) seconds = 0.0;
  const u8 *b = annex_b.data;
  u64 n = annex_b.len, i = 0, start = UINT64_MAX;
  u64 pos0 = ek_arena_pos(m->data);
  u8 *out = NULL;
  u64 out_len = 0;
  // NAL units between start codes (00 00 01, or 00 00 00 01): SPS and PPS go
  // to the sample description; the rest, 4-byte length first, to the sample.
  for (;;) {
    bool at_code = i + 2u < n && b[i] == 0 && b[i + 1u] == 0 && b[i + 2u] == 1;
    if (at_code || i >= n) {
      if (start != UINT64_MAX) {
        u64 end = i;
        // Strip leading zeros of the next start code and any Annex B trailing_zero_8bits.
        while (end > start && b[end - 1u] == 0) end--;
        u64 len = end > start ? end - start : 0;
        u8 type = len ? (u8)(b[start] & 0x1Fu) : 0u;
        if (type == 7u && len <= sizeof(m->sps)) {
          EK_MEM_COPY(m->sps, b + start, len);
          m->sps_len = (u32)len;
        } else if (type == 8u && len <= sizeof(m->pps)) {
          EK_MEM_COPY(m->pps, b + start, len);
          m->pps_len = (u32)len;
        } else if (len) {
          if (out_len + len + 4u > UINT32_MAX) {
            ek_arena_pop_to(m->data, pos0);
            return false;
          }
          u8 *o = ek_arena_push_no_zero(m->data, len + 4u, 1);
          if (!o) {
            ek_arena_pop_to(m->data, pos0);
            return false;
          }
          if (!out) out = o;
          o[0] = (u8)(len >> 24), o[1] = (u8)(len >> 16), o[2] = (u8)(len >> 8), o[3] = (u8)len;
          EK_MEM_COPY(o + 4, b + start, len);
          out_len += len + 4u;
        }
      }
      if (i >= n) break;
      i += 3u;
      start = i;
      continue;
    }
    i++;
  }
  if (!out) return true; // only parameter sets: nothing to show
  ek_mp4_sample_t *s = ek_mp4_push(m);
  if (!s) {
    ek_arena_pop_to(m->data, pos0);
    return false;
  }
  m->seconds += seconds;
  u64 target = (u64)(m->seconds * (f64)EK_MP4_VIDEO_SCALE + 0.5);
  u64 dur = target > m->ticks ? target - m->ticks : 1u;
  if (dur > UINT32_MAX) dur = UINT32_MAX;
  *s = (ek_mp4_sample_t){ .data = out, .size = (u32)out_len, .duration = (u32)dur, .key = key };
  m->ticks += dur;
  m->video++;
  return true;
}

bool ek_mp4_audio(ek_mp4_t *m, const s16 *pcm, u64 frames) {
  if (m->d.audio_codec != EK_MP4_AUDIO_PCM || !m->d.audio_rate || !frames) return true;
  u64 bytes = 0;
  if (!ek_mul_ok(frames, (u64)m->d.audio_channels * 2u, &bytes) || bytes > UINT32_MAX || frames > UINT32_MAX) return false;
  u8 *o = ek_arena_push_no_zero(m->data, bytes, 2);
  ek_mp4_sample_t *s = o ? ek_mp4_push(m) : NULL;
  if (!s) return false;
  EK_MEM_COPY(o, pcm, bytes); // little-endian s16: QuickTime's 'sowt'
  *s = (ek_mp4_sample_t){ .data = o, .size = (u32)bytes, .duration = (u32)frames, .audio = true };
  m->audio += frames;
  m->audio_samples++;
  m->audio_bytes += bytes;
  return true;
}

bool ek_mp4_audio_aac(ek_mp4_t *m, sp_mem_slice_t aac_frame, u32 samples) {
  if (m->d.audio_codec != EK_MP4_AUDIO_AAC || !m->d.audio_rate || !aac_frame.len || !samples) return true;
  if (aac_frame.len > UINT32_MAX) return false;
  u8 *o = ek_arena_push_no_zero(m->data, aac_frame.len, 1);
  ek_mp4_sample_t *s = o ? ek_mp4_push(m) : NULL;
  if (!s) return false;
  EK_MEM_COPY(o, aac_frame.data, aac_frame.len);
  *s = (ek_mp4_sample_t){ .data = o, .size = (u32)aac_frame.len, .duration = samples, .audio = true };
  m->audio += samples;
  m->audio_samples++;
  m->audio_bytes += aac_frame.len;
  if (aac_frame.len > m->audio_max_bytes) m->audio_max_bytes = (u32)aac_frame.len;
  return true;
}

// ---------------------------------------------------------------------------
// Boxes, big-endian, into the box arena (contiguous: non-chaining reservation).

typedef struct {
  ek_arena_t *a;
  u8 *base;
} ek_mp4_out_t;

static u8 *ek_mp4_bytes(ek_mp4_out_t *o, u64 n) {
  return ek_arena_push_no_zero(o->a, n, 1);
}
static void ek_mp4_u8(ek_mp4_out_t *o, u32 v) {
  *ek_mp4_bytes(o, 1) = (u8)v;
}
static void ek_mp4_u16(ek_mp4_out_t *o, u32 v) {
  u8 *p = ek_mp4_bytes(o, 2);
  p[0] = (u8)(v >> 8), p[1] = (u8)v;
}
static void ek_mp4_u24(ek_mp4_out_t *o, u32 v) {
  u8 *p = ek_mp4_bytes(o, 3);
  p[0] = (u8)(v >> 16), p[1] = (u8)(v >> 8), p[2] = (u8)v;
}
static void ek_mp4_u32(ek_mp4_out_t *o, u32 v) {
  u8 *p = ek_mp4_bytes(o, 4);
  p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v;
}
static void ek_mp4_u64(ek_mp4_out_t *o, u64 v) {
  ek_mp4_u32(o, (u32)(v >> 32));
  ek_mp4_u32(o, (u32)v);
}
static void ek_mp4_tag(ek_mp4_out_t *o, const char *t) {
  EK_MEM_COPY(ek_mp4_bytes(o, 4), t, 4);
}
static void ek_mp4_zeros(ek_mp4_out_t *o, u32 n) {
  EK_MEM_SET(ek_mp4_bytes(o, n), 0, n);
}
static u64 ek_mp4_here(ek_mp4_out_t *o) {
  return (u64)((u8 *)ek_arena_push_no_zero(o->a, 0, 1) - o->base);
}
// A box: its size patched at the end.
static u64 ek_mp4_open(ek_mp4_out_t *o, const char *tag) {
  u64 at = ek_mp4_here(o);
  ek_mp4_u32(o, 0);
  ek_mp4_tag(o, tag);
  return at;
}
static u64 ek_mp4_open_full(ek_mp4_out_t *o, const char *tag, u32 version, u32 flags) {
  u64 at = ek_mp4_open(o, tag);
  ek_mp4_u32(o, version << 24 | flags);
  return at;
}
static void ek_mp4_close(ek_mp4_out_t *o, u64 at) {
  u64 size = ek_mp4_here(o) - at;
  u8 *p = o->base + at;
  p[0] = (u8)(size >> 24), p[1] = (u8)(size >> 16), p[2] = (u8)(size >> 8), p[3] = (u8)size;
}
static void ek_mp4_matrix(ek_mp4_out_t *o) {
  const u32 m[9] = { 0x00010000u, 0, 0, 0, 0x00010000u, 0, 0, 0, 0x40000000u };
  for (u32 i = 0; i < 9; i++) ek_mp4_u32(o, m[i]);
}

static void ek_mp4_hdlr(ek_mp4_out_t *o, bool qt, const char *component, const char *type, const char *name) {
  u64 b = ek_mp4_open_full(o, "hdlr", 0, 0);
  if (qt) ek_mp4_tag(o, component);
  else ek_mp4_u32(o, 0);
  ek_mp4_tag(o, type);
  ek_mp4_zeros(o, 12);
  u32 len = (u32)sp_cstr_len(name);
  if (qt) ek_mp4_u8(o, len); // QuickTime: a counted string; ISO: null-terminated
  EK_MEM_COPY(ek_mp4_bytes(o, len), name, len);
  if (!qt) ek_mp4_u8(o, 0);
  ek_mp4_close(o, b);
}

// One track: its samples (video or sound), one chunk each at the offsets the data lands at.
static void ek_mp4_trak(ek_mp4_t *m, ek_mp4_out_t *o, bool audio, u32 id, u64 data_at, bool wide, u32 movie_duration) {
  bool qt = m->d.quicktime;
  bool aac = audio && m->d.audio_codec == EK_MP4_AUDIO_AAC;
  u32 scale = audio ? m->d.audio_rate : EK_MP4_VIDEO_SCALE;
  u64 media = audio ? m->audio : m->ticks;
  u64 trak = ek_mp4_open(o, "trak");
  u64 b = ek_mp4_open_full(o, "tkhd", 0, 3); // enabled, in the movie
  ek_mp4_u32(o, 0), ek_mp4_u32(o, 0), ek_mp4_u32(o, id), ek_mp4_u32(o, 0), ek_mp4_u32(o, movie_duration);
  ek_mp4_zeros(o, 8);
  ek_mp4_u16(o, 0), ek_mp4_u16(o, audio ? 1u : 0u), ek_mp4_u16(o, audio ? 0x0100u : 0u), ek_mp4_u16(o, 0);
  ek_mp4_matrix(o);
  ek_mp4_u32(o, audio ? 0u : m->d.width << 16), ek_mp4_u32(o, audio ? 0u : m->d.height << 16);
  ek_mp4_close(o, b);
  // AAC priming delay: skip the encoder's lookahead samples so A/V stays sample-exact.
  if (aac && m->d.aac_delay && m->audio > m->d.aac_delay) {
    u64 edts = ek_mp4_open(o, "edts");
    b = ek_mp4_open_full(o, "elst", 0, 0);
    ek_mp4_u32(o, 1);
    ek_mp4_u32(o, movie_duration);
    ek_mp4_u32(o, m->d.aac_delay);
    ek_mp4_u16(o, 1), ek_mp4_u16(o, 0);
    ek_mp4_close(o, b);
    ek_mp4_close(o, edts);
  }
  u64 mdia = ek_mp4_open(o, "mdia");
  b = ek_mp4_open_full(o, "mdhd", 0, 0);
  ek_mp4_u32(o, 0), ek_mp4_u32(o, 0), ek_mp4_u32(o, scale), ek_mp4_u32(o, (u32)EK_MIN(media, 0xFFFFFFFFull));
  ek_mp4_u16(o, 0x55C4u), ek_mp4_u16(o, 0); // language "und"
  ek_mp4_close(o, b);
  ek_mp4_hdlr(o, qt, "mhlr", audio ? "soun" : "vide", audio ? "SoundHandler" : "VideoHandler");
  u64 minf = ek_mp4_open(o, "minf");
  if (audio) {
    b = ek_mp4_open_full(o, "smhd", 0, 0);
    ek_mp4_u32(o, 0);
  } else {
    b = ek_mp4_open_full(o, "vmhd", 0, 1);
    ek_mp4_zeros(o, 8);
  }
  ek_mp4_close(o, b);
  if (qt) ek_mp4_hdlr(o, qt, "dhlr", "url ", "DataHandler");
  u64 dinf = ek_mp4_open(o, "dinf");
  u64 dref = ek_mp4_open_full(o, "dref", 0, 0);
  ek_mp4_u32(o, 1);
  b = ek_mp4_open_full(o, "url ", 0, 1); // the data is in this file
  ek_mp4_close(o, b);
  ek_mp4_close(o, dref);
  ek_mp4_close(o, dinf);
  u64 stbl = ek_mp4_open(o, "stbl");
  u64 stsd = ek_mp4_open_full(o, "stsd", 0, 0);
  ek_mp4_u32(o, 1);
  if (aac) {
    // ISO/IEC 14496-14 AudioSampleEntry ('mp4a') + MPEG-4 Elementary Stream Descriptor ('esds').
    b = ek_mp4_open(o, "mp4a");
    ek_mp4_zeros(o, 6), ek_mp4_u16(o, 1);
    ek_mp4_zeros(o, 8);
    ek_mp4_u16(o, m->d.audio_channels), ek_mp4_u16(o, 16), ek_mp4_u16(o, 0), ek_mp4_u16(o, 0);
    ek_mp4_u32(o, m->d.audio_rate << 16);
    u64 esds = ek_mp4_open_full(o, "esds", 0, 0);
    u32 asc_len = m->d.aac_config_len ? EK_MIN(m->d.aac_config_len, 8u) : 2u;
    u8 default_asc[2] = { 0x11, 0x90 }; // AAC-LC, 48 kHz, stereo
    const u8 *asc = m->d.aac_config_len ? m->d.aac_config : default_asc;
    u32 avg_bps = m->audio ? (u32)(m->audio_bytes * 8ull * m->d.audio_rate / m->audio) : 192000u;
    u32 max_bps = m->audio_max_bytes ? (u32)((u64)m->audio_max_bytes * 8ull * m->d.audio_rate / EK_AAC_FRAME_SAMPLES) : avg_bps;
    max_bps = EK_MAX(max_bps, avg_bps);
    ek_mp4_u8(o, 0x03), ek_mp4_u8(o, 23u + asc_len); // ES_Descriptor
    ek_mp4_u16(o, id), ek_mp4_u8(o, 0);
    ek_mp4_u8(o, 0x04), ek_mp4_u8(o, 15u + asc_len); // DecoderConfigDescriptor
    ek_mp4_u8(o, 0x40), ek_mp4_u8(o, 0x15), ek_mp4_u24(o, 0); // MPEG-4 Audio, AudioStream
    ek_mp4_u32(o, max_bps), ek_mp4_u32(o, avg_bps);
    ek_mp4_u8(o, 0x05), ek_mp4_u8(o, asc_len); // DecoderSpecificInfo (AudioSpecificConfig)
    EK_MEM_COPY(ek_mp4_bytes(o, asc_len), asc, asc_len);
    ek_mp4_u8(o, 0x06), ek_mp4_u8(o, 1), ek_mp4_u8(o, 0x02); // SLConfigDescriptor (MP4)
    ek_mp4_close(o, esds);
    ek_mp4_close(o, b);
  } else if (audio) { // QuickTime's SoundDescription v0, little-endian 16-bit PCM
    b = ek_mp4_open(o, "sowt");
    ek_mp4_zeros(o, 6), ek_mp4_u16(o, 1);
    ek_mp4_u16(o, 0), ek_mp4_u16(o, 0), ek_mp4_u32(o, 0);
    ek_mp4_u16(o, m->d.audio_channels), ek_mp4_u16(o, 16), ek_mp4_u16(o, 0), ek_mp4_u16(o, 0);
    ek_mp4_u32(o, m->d.audio_rate << 16);
    ek_mp4_close(o, b);
  } else {
    b = ek_mp4_open(o, "avc1");
    ek_mp4_zeros(o, 6), ek_mp4_u16(o, 1);
    ek_mp4_zeros(o, 16);
    ek_mp4_u16(o, m->d.width), ek_mp4_u16(o, m->d.height);
    ek_mp4_u32(o, 0x00480000u), ek_mp4_u32(o, 0x00480000u), ek_mp4_u32(o, 0), ek_mp4_u16(o, 1);
    u8 *name = ek_mp4_bytes(o, 32);
    EK_MEM_SET(name, 0, 32);
    name[0] = 2, name[1] = 'e', name[2] = 'k';
    ek_mp4_u16(o, 0x0018u), ek_mp4_u16(o, 0xFFFFu);
    u64 avcc = ek_mp4_open(o, "avcC");
    ek_mp4_u8(o, 1), ek_mp4_u8(o, m->sps[1]), ek_mp4_u8(o, m->sps[2]);
    ek_mp4_u8(o, m->sps[3]), ek_mp4_u8(o, 0xFFu), ek_mp4_u8(o, 0xE1u);
    ek_mp4_u16(o, m->sps_len), EK_MEM_COPY(ek_mp4_bytes(o, m->sps_len), m->sps, m->sps_len);
    ek_mp4_u8(o, 1), ek_mp4_u16(o, m->pps_len), EK_MEM_COPY(ek_mp4_bytes(o, m->pps_len), m->pps, m->pps_len);
    ek_mp4_close(o, avcc);
    // BT.709 colour description (ek_yuv.c encodes BT.709 limited range; minih264e writes no VUI).
    u64 colr = ek_mp4_open(o, "colr");
    ek_mp4_tag(o, qt ? "nclc" : "nclx");
    ek_mp4_u16(o, 1), ek_mp4_u16(o, 1), ek_mp4_u16(o, 1); // BT.709 primaries, transfer, matrix
    if (!qt) ek_mp4_u8(o, 0);                             // limited range (full_range_flag = 0)
    ek_mp4_close(o, colr);
    ek_mp4_close(o, b);
  }
  ek_mp4_close(o, stsd);
  // Times: runs of equal durations (video and AAC), or one per PCM frame.
  b = ek_mp4_open_full(o, "stts", 0, 0);
  u64 count_at = ek_mp4_here(o);
  ek_mp4_u32(o, 0);
  u32 runs = 0;
  if (audio && !aac) {
    ek_mp4_u32(o, (u32)m->audio), ek_mp4_u32(o, 1);
    runs = 1;
  } else {
    u32 run = 0, dur = 0;
    for (u64 i = 0; i < m->count; i++) {
      const ek_mp4_sample_t *s = &m->samples[i];
      if (s->audio != audio) continue;
      if (run && s->duration == dur) {
        run++;
        continue;
      }
      if (run) ek_mp4_u32(o, run), ek_mp4_u32(o, dur), runs++;
      run = 1, dur = s->duration;
    }
    if (run) ek_mp4_u32(o, run), ek_mp4_u32(o, dur), runs++;
  }
  u8 *cp = o->base + count_at;
  cp[0] = (u8)(runs >> 24), cp[1] = (u8)(runs >> 16), cp[2] = (u8)(runs >> 8), cp[3] = (u8)runs;
  ek_mp4_close(o, b);
  // Key frames (video).
  if (!audio) {
    b = ek_mp4_open_full(o, "stss", 0, 0);
    u32 keys = 0, n = 0;
    for (u64 i = 0; i < m->count; i++) keys += !m->samples[i].audio && m->samples[i].key;
    ek_mp4_u32(o, keys);
    for (u64 i = 0; i < m->count; i++) {
      if (m->samples[i].audio) continue;
      n++;
      if (m->samples[i].key) ek_mp4_u32(o, n);
    }
    ek_mp4_close(o, b);
  }
  // Chunks: one per sample (video and AAC); PCM chunks hold that block's frames.
  b = ek_mp4_open_full(o, "stsc", 0, 0);
  count_at = ek_mp4_here(o);
  ek_mp4_u32(o, 0);
  runs = 0;
  u32 chunk = 0, last = UINT32_MAX;
  for (u64 i = 0; i < m->count; i++) {
    const ek_mp4_sample_t *s = &m->samples[i];
    if (s->audio != audio) continue;
    chunk++;
    u32 per = (audio && !aac) ? s->duration : 1u;
    if (per != last) ek_mp4_u32(o, chunk), ek_mp4_u32(o, per), ek_mp4_u32(o, 1), runs++, last = per;
  }
  cp = o->base + count_at;
  cp[0] = (u8)(runs >> 24), cp[1] = (u8)(runs >> 16), cp[2] = (u8)(runs >> 8), cp[3] = (u8)runs;
  ek_mp4_close(o, b);
  b = ek_mp4_open_full(o, "stsz", 0, 0);
  if (audio && !aac) {
    ek_mp4_u32(o, m->d.audio_channels * 2u), ek_mp4_u32(o, (u32)m->audio);
  } else {
    ek_mp4_u32(o, 0), ek_mp4_u32(o, (u32)(audio ? m->audio_samples : m->video));
    for (u64 i = 0; i < m->count; i++) {
      if (m->samples[i].audio == audio) ek_mp4_u32(o, m->samples[i].size);
    }
  }
  ek_mp4_close(o, b);
  // Where each chunk is: 64-bit offsets once any chunk passes 4 GB.
  b = ek_mp4_open_full(o, wide ? "co64" : "stco", 0, 0);
  ek_mp4_u32(o, chunk);
  u64 at = data_at;
  for (u64 i = 0; i < m->count; i++) {
    const ek_mp4_sample_t *s = &m->samples[i];
    if (s->audio == audio) {
      if (wide) ek_mp4_u64(o, at);
      else ek_mp4_u32(o, (u32)at);
    }
    at += s->size;
  }
  ek_mp4_close(o, b);
  ek_mp4_close(o, stbl);
  ek_mp4_close(o, minf);
  ek_mp4_close(o, mdia);
  ek_mp4_close(o, trak);
}

static u64 ek_mp4_build_moov(ek_mp4_t *m, ek_mp4_out_t *o, u64 data_at, bool wide) {
  u64 ms_video = m->ticks * 1000ull / EK_MP4_VIDEO_SCALE;
  u64 audio_dur = m->d.audio_codec == EK_MP4_AUDIO_AAC && m->audio > m->d.aac_delay ? m->audio - m->d.aac_delay : m->audio;
  u64 ms_audio = m->d.audio_rate ? (audio_dur * 1000ull / m->d.audio_rate) : 0u;
  u32 mv_video = (u32)EK_MIN(ms_video, 0xFFFFFFFFull);
  u32 mv_audio = (u32)EK_MIN(ms_audio, 0xFFFFFFFFull);
  u32 movie = EK_MAX(mv_video, mv_audio);
  u64 moov = ek_mp4_open(o, "moov");
  u64 b = ek_mp4_open_full(o, "mvhd", 0, 0);
  ek_mp4_u32(o, 0), ek_mp4_u32(o, 0), ek_mp4_u32(o, 1000), ek_mp4_u32(o, movie);
  ek_mp4_u32(o, 0x00010000u), ek_mp4_u16(o, 0x0100u), ek_mp4_zeros(o, 10);
  ek_mp4_matrix(o);
  ek_mp4_zeros(o, 24);
  ek_mp4_u32(o, m->audio ? 3u : 2u); // the next track's id
  ek_mp4_close(o, b);
  ek_mp4_trak(m, o, false, 1, data_at, wide, mv_video);
  if (m->audio) ek_mp4_trak(m, o, true, 2, data_at, wide, mv_audio);
  ek_mp4_close(o, moov);
  return ek_mp4_here(o);
}

bool ek_mp4_finish(ek_mp4_t *m, ek_mp4_write_fn *write, void *user) {
  if (!m->video || m->sps_len <= 3u || !m->pps_len) return false;
  u64 payload = 0;
  for (u64 i = 0; i < m->count; i++) payload += m->samples[i].size;
  bool large = payload + 8u > 0xFFFFFFFFull;
  u64 mdat_hdr = large ? 16u : 8u;

  u64 start = ek_arena_pos(m->box);
  ek_mp4_out_t o = { .a = m->box, .base = ek_arena_push_no_zero(m->box, 0, 16) };
  bool qt = m->d.quicktime;
  // ftyp
  u64 b = ek_mp4_open(&o, "ftyp");
  ek_mp4_tag(&o, qt ? "qt  " : "isom");
  ek_mp4_u32(&o, 0x200);
  if (qt) {
    ek_mp4_tag(&o, "qt  ");
  } else {
    ek_mp4_tag(&o, "isom"), ek_mp4_tag(&o, "iso2"), ek_mp4_tag(&o, "avc1"), ek_mp4_tag(&o, "mp41");
  }
  ek_mp4_close(&o, b);
  u64 ftyp_len = ek_mp4_here(&o);
  u8 ftyp_buf[64];
  EK_MEM_COPY(ftyp_buf, o.base, ftyp_len);

  // Faststart: build moov first so its size fixes mdat's offset, then rebuild moov with exact offsets.
  bool wide = large;
  u64 moov_len = 0, data_at = 0;
  for (u32 pass = 0; pass < 3; pass++) {
    ek_arena_pop_to(m->box, start);
    o.base = ek_arena_push_no_zero(m->box, 0, 16);
    moov_len = ek_mp4_build_moov(m, &o, data_at, wide);
    u64 next_data_at = ftyp_len + moov_len + mdat_hdr;
    bool need_wide = (next_data_at + payload) > 0xFFFFFFFFull;
    if (pass > 0 && next_data_at == data_at && need_wide == wide) break;
    data_at = next_data_at;
    wide = need_wide;
  }

  // Write ftyp, moov, mdat header, and all samples in order.
  if (!write(user, ftyp_buf, ftyp_len)) return false;
  if (!write(user, o.base, moov_len)) return false;

  u8 mdat_buf[16];
  if (large) {
    u64 total = payload + 16u;
    mdat_buf[0] = 0, mdat_buf[1] = 0, mdat_buf[2] = 0, mdat_buf[3] = 1;
    EK_MEM_COPY(mdat_buf + 4, "mdat", 4);
    for (u32 k = 0; k < 8; k++) mdat_buf[8 + k] = (u8)(total >> (56 - k * 8));
  } else {
    u32 total = (u32)(payload + 8u);
    mdat_buf[0] = (u8)(total >> 24), mdat_buf[1] = (u8)(total >> 16), mdat_buf[2] = (u8)(total >> 8), mdat_buf[3] = (u8)total;
    EK_MEM_COPY(mdat_buf + 4, "mdat", 4);
  }
  if (!write(user, mdat_buf, mdat_hdr)) return false;
  for (u64 i = 0; i < m->count; i++) {
    if (!write(user, m->samples[i].data, m->samples[i].size)) return false;
  }
  return true;
}
