// QOA (ek_qoa.h), from the specification at qoaformat.org.
//
// Bit for bit what the reference (qoa.h, 2023) writes and reads: the unit
// tests keep a hash of its output. Where the reference overflows `int` (the
// predictor's sum, the encoder's division and weight penalty, on loud or
// hostile input), we do the same arithmetic in u32, which wraps where the
// reference's undefined behaviour happened to: identical bytes, nothing for
// UBSan to catch.

static const s32 ek_qoa_quant[17] = {
  7, 7, 7, 5, 5, 3, 3, 1, // -8..-1
  0,                      //  0
  0, 2, 2, 4, 4, 6, 6, 6, //  1..8
};

// round((s + 1) ^ 2.75), and the rounded .16 reciprocals the encoder divides with.
static const s32 ek_qoa_scale_recip[16] = { 65536, 9363, 3121, 1457, 781, 475, 311, 216, 156, 117, 90, 71, 57, 47, 39, 32 };

// round_ties_away(scalefactor * {0.75, -0.75, 2.5, -2.5, 4.5, -4.5, 7, -7})
static const s32 ek_qoa_dequant[16][8] = {
  { 1, -1, 3, -3, 5, -5, 7, -7 },
  { 5, -5, 18, -18, 32, -32, 49, -49 },
  { 16, -16, 53, -53, 95, -95, 147, -147 },
  { 34, -34, 113, -113, 203, -203, 315, -315 },
  { 63, -63, 210, -210, 378, -378, 588, -588 },
  { 104, -104, 345, -345, 621, -621, 966, -966 },
  { 158, -158, 528, -528, 950, -950, 1477, -1477 },
  { 228, -228, 760, -760, 1368, -1368, 2128, -2128 },
  { 316, -316, 1053, -1053, 1895, -1895, 2947, -2947 },
  { 422, -422, 1405, -1405, 2529, -2529, 3934, -3934 },
  { 548, -548, 1828, -1828, 3290, -3290, 5117, -5117 },
  { 696, -696, 2320, -2320, 4176, -4176, 6496, -6496 },
  { 868, -868, 2893, -2893, 5207, -5207, 8099, -8099 },
  { 1064, -1064, 3548, -3548, 6386, -6386, 9933, -9933 },
  { 1286, -1286, 4288, -4288, 7718, -7718, 12005, -12005 },
  { 1536, -1536, 5120, -5120, 9216, -9216, 14336, -14336 },
};

static inline u64 ek_qoa_load(const u8 *p) {
  u64 v;
  EK_MEM_COPY(&v, p, 8);
  return EK_BSWAP64(v);
}

static inline void ek_qoa_store(u8 *p, u64 v) {
  v = EK_BSWAP64(v);
  EK_MEM_COPY(p, &v, 8);
}

// Rarely taken: most samples are in range.
static inline s32 ek_qoa_clamp_s16(s32 v) {
  if ((u32)(v + 32768) > 65535u) return v < -32768 ? -32768 : 32767;
  return v;
}

// sum(weights * history) >> 13, wrapping at 32 bits.
static inline s32 ek_qoa_predict(s32 h0, s32 h1, s32 h2, s32 h3, s32 w0, s32 w1, s32 w2, s32 w3) {
  u32 sum = (u32)w0 * (u32)h0 + (u32)w1 * (u32)h1 + (u32)w2 * (u32)h2 + (u32)w3 * (u32)h3;
  return (s32)sum >> 13;
}

// The weight step: + or - residual / 16, by the sign of each history sample.
#define EK_QOA_STEP(w, h, delta) ((w) = (s32)((u32)(w) + ((h) < 0 ? (u32)0 - (u32)(delta) : (u32)(delta))))

// ---------------------------------------------------------------------------
// Encoder

u64 ek_qoa_max_frame_size(u32 channels) {
  return EK_QOA_FRAME_SIZE(channels, EK_QOA_SLICES_PER_FRAME);
}

void ek_qoa_encode_start(ek_qoa_desc_t *desc) {
  // Weights {0, 0, -1, 2} predict the first milliseconds well; no history.
  for (u32 c = 0; c < EK_QOA_MAX_CHANNELS; c++) {
    desc->lms[c] = (ek_qoa_lms_t){ .weights = { 0, 0, -(1 << 13), 1 << 14 } };
  }
}

static bool ek_qoa_desc_ok(const ek_qoa_desc_t *desc) {
  return desc->channels >= 1 && desc->channels <= EK_QOA_MAX_CHANNELS && desc->rate >= 1 && desc->rate <= EK_QOA_MAX_RATE;
}

u64 ek_qoa_encode_header(const ek_qoa_desc_t *desc, u8 *out, u64 out_cap) {
  if (out_cap < EK_QOA_HEADER_SIZE) return 0;
  ek_qoa_store(out, (u64)0x716f6166u << 32 | desc->samples); // "qoaf"
  return EK_QOA_HEADER_SIZE;
}

// The best of the 16 scalefactors for one slice: every one is tried (the last
// slice's best first, the likeliest to win) and the one with the least squared
// error, plus a penalty on large weights, wins. Returns the slice; lms and *sf
// become the winner's.
static u64 ek_qoa_encode_slice(const s16 *in, u32 stride, u32 len, ek_qoa_lms_t *lms, s32 *sf) {
  u64 best_rank = UINT64_MAX, best_slice = 0;
  ek_qoa_lms_t best_lms = *lms;
  s32 best_sf = 0;
  for (s32 i = 0; i < 16; i++) {
    s32 scale = (i + *sf) & 15;
    s32 h0 = lms->history[0], h1 = lms->history[1], h2 = lms->history[2], h3 = lms->history[3];
    s32 w0 = lms->weights[0], w1 = lms->weights[1], w2 = lms->weights[2], w3 = lms->weights[3];
    s32 recip = ek_qoa_scale_recip[scale];
    const s32 *dequant = ek_qoa_dequant[scale];
    u64 slice = (u64)scale, rank = 0;
    for (u32 k = 0; k < len; k++) {
      s32 sample = in[(u64)k * stride];
      s32 predicted = ek_qoa_predict(h0, h1, h2, h3, w0, w1, w2, w3);
      s32 residual = sample - predicted;
      // residual / scalefactor, rounded, and away from zero for small values
      s32 scaled = (s32)((u32)residual * (u32)recip + (1u << 15)) >> 16;
      scaled += ((residual > 0) - (residual < 0)) - ((scaled > 0) - (scaled < 0));
      s32 quantized = ek_qoa_quant[EK_CLAMP(scaled, -8, 8) + 8];
      s32 dequantized = dequant[quantized];
      s32 reconstructed = ek_qoa_clamp_s16(predicted + dequantized);
      // Weights grown too large make pops and clicks: they cost extra.
      u32 weight_sq = (u32)w0 * (u32)w0 + (u32)w1 * (u32)w1 + (u32)w2 * (u32)w2 + (u32)w3 * (u32)w3;
      s32 penalty = ((s32)weight_sq >> 18) - 0x8ff;
      if (penalty < 0) penalty = 0;
      s64 error = sample - reconstructed;
      rank += (u64)(error * error) + (u64)(penalty * penalty);
      if (rank > best_rank) break;
      s32 delta = dequantized >> 4;
      EK_QOA_STEP(w0, h0, delta);
      EK_QOA_STEP(w1, h1, delta);
      EK_QOA_STEP(w2, h2, delta);
      EK_QOA_STEP(w3, h3, delta);
      h0 = h1, h1 = h2, h2 = h3, h3 = reconstructed;
      slice = slice << 3 | (u64)quantized;
    }
    if (rank < best_rank) {
      best_rank = rank;
      best_slice = slice;
      best_lms = (ek_qoa_lms_t){ .history = { h0, h1, h2, h3 }, .weights = { w0, w1, w2, w3 } };
      best_sf = scale;
    }
  }
  *lms = best_lms;
  *sf = best_sf;
  return best_slice << ((EK_QOA_SLICE_LEN - len) * 3u); // a short last slice keeps its unused bits zero, at the end
}

u64 ek_qoa_encode_frame(ek_qoa_desc_t *desc, const s16 *samples, u32 count, u8 *out, u64 out_cap) {
  if (!ek_qoa_desc_ok(desc) || count == 0 || count > EK_QOA_FRAME) return 0;
  u32 channels = desc->channels;
  u32 slices = (count + EK_QOA_SLICE_LEN - 1u) / EK_QOA_SLICE_LEN;
  u64 size = EK_QOA_FRAME_SIZE(channels, slices);
  if (out_cap < size) return 0;
  ek_qoa_store(out, (u64)channels << 56 | (u64)desc->rate << 32 | (u64)count << 16 | size);
  u8 *p = out + 8;
  for (u32 c = 0; c < channels; c++) {
    u64 history = 0, weights = 0;
    for (u32 i = 0; i < 4; i++) {
      history = history << 16 | ((u32)desc->lms[c].history[i] & 0xFFFFu);
      weights = weights << 16 | ((u32)desc->lms[c].weights[i] & 0xFFFFu);
    }
    ek_qoa_store(p, history);
    ek_qoa_store(p + 8, weights);
    p += 16;
  }
  s32 sf[EK_QOA_MAX_CHANNELS] = { 0 };
  for (u32 at = 0; at < count; at += EK_QOA_SLICE_LEN) {
    u32 len = EK_MIN(EK_QOA_SLICE_LEN, count - at);
    for (u32 c = 0; c < channels; c++) {
      ek_qoa_store(p, ek_qoa_encode_slice(samples + (u64)at * channels + c, channels, len, &desc->lms[c], &sf[c]));
      p += 8;
    }
  }
  return size;
}

sp_mem_slice_t ek_qoa_encode(ek_arena_t *arena, const s16 *samples, u64 count, u32 channels, u32 rate) {
  ek_qoa_desc_t desc = { .channels = channels, .rate = rate, .samples = (u32)count };
  if (!count || count > UINT32_MAX || !ek_qoa_desc_ok(&desc)) return (sp_mem_slice_t){ 0 };
  u64 frames = (count + EK_QOA_FRAME - 1u) / EK_QOA_FRAME;
  u64 slices = (count + EK_QOA_SLICE_LEN - 1u) / EK_QOA_SLICE_LEN;
  u64 bytes = EK_QOA_HEADER_SIZE + frames * (8u + 16u * channels) + slices * 8u * channels;
  u8 *out = ek_arena_push(arena, bytes, 16);
  if (!out) return (sp_mem_slice_t){ 0 };
  ek_qoa_encode_start(&desc);
  u64 p = ek_qoa_encode_header(&desc, out, bytes);
  for (u64 at = 0; at < count; at += EK_QOA_FRAME) {
    u32 len = (u32)EK_MIN((u64)EK_QOA_FRAME, count - at);
    p += ek_qoa_encode_frame(&desc, samples + at * channels, len, out + p, bytes - p);
  }
  EK_ASSERT(p == bytes);
  return (sp_mem_slice_t){ .data = out, .len = p };
}

// ---------------------------------------------------------------------------
// Decoder

ek_err_t ek_qoa_read_frame_header(sp_mem_slice_t bytes, ek_qoa_frame_t *frame) {
  *frame = (ek_qoa_frame_t){ 0 };
  if (bytes.len < 8) return EK_ERR_INVALID_DATA;
  u64 header = ek_qoa_load(bytes.data);
  ek_qoa_frame_t f = {
    .channels = (u32)(header >> 56),
    .rate = (u32)(header >> 32) & 0xFFFFFFu,
    .samples = (u32)(header >> 16) & 0xFFFFu,
    .size = (u32)header & 0xFFFFu,
  };
  if (f.channels > EK_QOA_MAX_CHANNELS) return EK_ERR_UNSUPPORTED; // the format allows up to 255
  if (!f.channels || !f.rate || !f.samples || f.samples > EK_QOA_FRAME) return EK_ERR_INVALID_DATA;
  // The size is the one the layout gives: the reference never writes another.
  u64 slices = (f.samples + EK_QOA_SLICE_LEN - 1u) / EK_QOA_SLICE_LEN;
  if (f.size != EK_QOA_FRAME_SIZE(f.channels, slices) || f.size > bytes.len) return EK_ERR_INVALID_DATA;
  *frame = f;
  return EK_OK;
}

ek_err_t ek_qoa_decode_header(sp_mem_slice_t file, ek_qoa_desc_t *desc) {
  *desc = (ek_qoa_desc_t){ 0 };
  if (file.len < EK_QOA_MIN_FILE_SIZE) return EK_ERR_INVALID_DATA;
  u64 header = ek_qoa_load(file.data);
  if (header >> 32 != 0x716f6166u) return EK_ERR_INVALID_DATA; // "qoaf"
  u64 frame = ek_qoa_load(file.data + 8);
  u32 channels = (u32)(frame >> 56), rate = (u32)(frame >> 32) & 0xFFFFFFu;
  if (!channels || !rate) return EK_ERR_INVALID_DATA;
  if (channels > EK_QOA_MAX_CHANNELS) return EK_ERR_UNSUPPORTED;
  *desc = (ek_qoa_desc_t){ .channels = channels, .rate = rate, .samples = (u32)header };
  return EK_OK;
}

ek_err_t ek_qoa_decode_frame(ek_qoa_desc_t *desc, sp_mem_slice_t bytes, s16 *out, u64 out_cap, ek_qoa_frame_t *frame) {
  ek_err_t err = ek_qoa_read_frame_header(bytes, frame);
  if (err != EK_OK) return err;
  u32 channels = frame->channels, count = frame->samples;
  if (desc->samples && (channels != desc->channels || frame->rate != desc->rate)) return EK_ERR_INVALID_DATA;
  if (out_cap < (u64)count * channels) return EK_ERR_INVALID_ARGUMENT;
  desc->channels = channels;
  desc->rate = frame->rate;

  const u8 *p = bytes.data + 8;
  for (u32 c = 0; c < channels; c++) {
    u64 history = ek_qoa_load(p), weights = ek_qoa_load(p + 8);
    p += 16;
    for (u32 i = 0; i < 4; i++) {
      desc->lms[c].history[i] = (s16)(u16)(history >> 48);
      desc->lms[c].weights[i] = (s16)(u16)(weights >> 48);
      history <<= 16;
      weights <<= 16;
    }
  }
  // Slices are interleaved by channel: decode them in file order, each
  // channel's predictor kept in registers for its 20 samples.
  for (u32 at = 0; at < count; at += EK_QOA_SLICE_LEN) {
    u32 len = EK_MIN(EK_QOA_SLICE_LEN, count - at);
    for (u32 c = 0; c < channels; c++) {
      u64 slice = ek_qoa_load(p);
      p += 8;
      const s32 *dequant = ek_qoa_dequant[slice >> 60];
      slice <<= 4;
      ek_qoa_lms_t *lms = &desc->lms[c];
      s32 h0 = lms->history[0], h1 = lms->history[1], h2 = lms->history[2], h3 = lms->history[3];
      s32 w0 = lms->weights[0], w1 = lms->weights[1], w2 = lms->weights[2], w3 = lms->weights[3];
      s16 *o = out + (u64)at * channels + c;
      for (u32 k = 0; k < len; k++) {
        s32 predicted = ek_qoa_predict(h0, h1, h2, h3, w0, w1, w2, w3);
        s32 dequantized = dequant[slice >> 61];
        slice <<= 3;
        s32 reconstructed = ek_qoa_clamp_s16(predicted + dequantized);
        o[(u64)k * channels] = (s16)reconstructed;
        s32 delta = dequantized >> 4;
        EK_QOA_STEP(w0, h0, delta);
        EK_QOA_STEP(w1, h1, delta);
        EK_QOA_STEP(w2, h2, delta);
        EK_QOA_STEP(w3, h3, delta);
        h0 = h1, h1 = h2, h2 = h3, h3 = reconstructed;
      }
      *lms = (ek_qoa_lms_t){ .history = { h0, h1, h2, h3 }, .weights = { w0, w1, w2, w3 } };
    }
  }
  return EK_OK;
}

// Walks a file's frames: the samples per channel they hold, and whether they
// all keep the first frame's channels and rate with every frame but the last
// full (the layout ek_qoa_decode and fixed-offset seeking need). Stops at the
// first bad frame: *end says where.
static ek_err_t ek_qoa_scan(sp_mem_slice_t file, const ek_qoa_desc_t *desc, u64 *samples, u64 *end) {
  u64 at = EK_QOA_HEADER_SIZE, total = 0;
  bool short_seen = false;
  ek_err_t err = EK_OK;
  while (at < file.len) {
    ek_qoa_frame_t f;
    err = ek_qoa_read_frame_header((sp_mem_slice_t){ .data = file.data + at, .len = file.len - at }, &f);
    if (err != EK_OK) break;
    if (f.channels != desc->channels || f.rate != desc->rate) {
      err = desc->samples ? EK_ERR_INVALID_DATA : EK_ERR_UNSUPPORTED;
      break;
    }
    if (short_seen || (desc->samples && total + f.samples > desc->samples)) {
      err = EK_ERR_INVALID_DATA;
      break;
    }
    short_seen = f.samples < EK_QOA_FRAME;
    total += f.samples;
    at += f.size;
    if (desc->samples && total == desc->samples) break;
  }
  if (err == EK_OK && (total == 0 || (desc->samples && total != desc->samples))) err = EK_ERR_INVALID_DATA;
  *samples = total;
  *end = at;
  return err;
}

ek_err_t ek_qoa_decode(ek_arena_t *arena, sp_mem_slice_t file, ek_qoa_desc_t *desc, s16 **samples) {
  *samples = NULL;
  ek_err_t err = ek_qoa_decode_header(file, desc);
  if (err != EK_OK) return err;
  u64 total = 0, end = 0;
  err = ek_qoa_scan(file, desc, &total, &end);
  if (err == EK_ERR_UNSUPPORTED || total == 0) return err == EK_OK ? EK_ERR_INVALID_DATA : err;
  u64 bytes;
  if (!ek_mul_ok(total * desc->channels, sizeof(s16), &bytes)) return EK_ERR_OUT_OF_MEMORY;
  s16 *out = ek_arena_push(arena, bytes, 16);
  if (!out) return EK_ERR_OUT_OF_MEMORY;
  // A file cut short still gives the frames before the cut, with the error.
  u64 at = EK_QOA_HEADER_SIZE, done = 0;
  while (done < total) {
    ek_qoa_frame_t f;
    ek_err_t e = ek_qoa_decode_frame(desc, (sp_mem_slice_t){ .data = file.data + at, .len = end - at },
                                     out + done * desc->channels, (total - done) * desc->channels, &f);
    if (e != EK_OK) break;
    done += f.samples;
    at += f.size;
  }
  desc->samples = (u32)done;
  *samples = out;
  return err;
}

// ---------------------------------------------------------------------------
// Sounds (ek_audio.h): QOA files the mixer plays, mono or stereo.

ek_err_t ek_qoa_info(sp_mem_slice_t file, ek_audio_info_t *info) {
  *info = (ek_audio_info_t){ 0 };
  ek_qoa_desc_t desc;
  ek_err_t err = ek_qoa_decode_header(file, &desc);
  if (err != EK_OK) return err;
  if (desc.channels > 2) return EK_ERR_UNSUPPORTED;
  u64 frames = desc.samples;
  if (!frames) { // a stream: its frames say how long it is
    u64 end;
    err = ek_qoa_scan(file, &desc, &frames, &end);
    if (err != EK_OK) return err;
  }
  *info = (ek_audio_info_t){ .channels = desc.channels, .rate = desc.rate, .frames = frames };
  return EK_OK;
}

u32 ek_qoa_frame_count(const ek_audio_info_t *info) {
  return (u32)((info->frames + EK_QOA_FRAME - 1) / EK_QOA_FRAME);
}

ek_err_t ek_qoa_decode_frames(sp_mem_slice_t file, const ek_audio_info_t *info, u32 first, u32 count, s16 *out) {
  // Every frame but the last is full, so frame i starts at a fixed offset.
  u64 frame_size = EK_QOA_FRAME_SIZE(info->channels, EK_QOA_SLICES_PER_FRAME);
  ek_qoa_desc_t desc = { .channels = info->channels, .rate = info->rate, .samples = UINT32_MAX }; // nonzero: every frame must match
  for (u32 f = first; f < first + count; f++) {
    u64 offset = EK_QOA_HEADER_SIZE + (u64)f * frame_size;
    if (offset >= file.len) return EK_ERR_INVALID_DATA;
    sp_mem_slice_t bytes = { .data = file.data + offset, .len = file.len - offset };
    ek_qoa_frame_t frame;
    u64 at = (u64)(f - first) * EK_QOA_FRAME * info->channels;
    ek_err_t err = ek_qoa_decode_frame(&desc, bytes, out + at, (u64)EK_QOA_FRAME * info->channels, &frame);
    if (err != EK_OK) return err;
    u64 expect = EK_MIN((u64)EK_QOA_FRAME, info->frames - (u64)f * EK_QOA_FRAME);
    if (frame.samples != expect) return EK_ERR_INVALID_DATA;
  }
  return EK_OK;
}
