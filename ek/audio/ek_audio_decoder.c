// Streamed sounds, decoded as a voice plays them (ek_audio.h). The audio
// thread calls read and seek; start runs on lane 0 before the play command.

bool ek_audio_decoder_start(ek_audio_decoder_t *d, const ek_audio_sound_t *sound) {
  d->sound = sound;
  d->next = 0;
  d->vorbis = d->mp3 = NULL;
  d->qoa_frame = UINT32_MAX;
  d->qoa_have = 0;
  if (sound->codec == EK_AUDIO_VORBIS) {
    d->vorbis = ek_vorbis_open(sound->file, d->mem, (u32)EK_AUDIO_DECODER_MEMORY);
    return d->vorbis != NULL;
  }
  if (sound->codec == EK_AUDIO_MP3) {
    d->mp3 = ek_mp3_open(sound->file, &sound->table, d->mem);
    return d->mp3 != NULL;
  }
  return sound->codec == EK_AUDIO_QOA && d->qoa_samples;
}

u32 ek_audio_decoder_read(ek_audio_decoder_t *d, s16 *out, u32 frames) {
  const ek_audio_info_t *info = &d->sound->info;
  u32 ch = info->channels;
  if (d->vorbis) {
    u32 n = ek_vorbis_read(d->vorbis, out, frames, ch);
    d->next += n;
    return n;
  }
  if (d->mp3) {
    u32 n = ek_mp3_read(d->mp3, out, (u32)EK_MIN((u64)frames, info->frames - EK_MIN(d->next, info->frames)));
    d->next += n;
    return n;
  }
  u32 got = 0;
  while (got < frames && d->next < info->frames) {
    u32 f = (u32)(d->next / EK_QOA_FRAME);
    if (f != d->qoa_frame) {
      if (ek_qoa_decode_frames(d->sound->file, info, f, 1, d->qoa_samples) != EK_OK) break;
      d->qoa_frame = f;
      d->qoa_have = (u32)EK_MIN((u64)EK_QOA_FRAME, info->frames - (u64)f * EK_QOA_FRAME);
    }
    u32 at = (u32)(d->next - (u64)f * EK_QOA_FRAME);
    u32 n = EK_MIN(d->qoa_have - at, frames - got);
    EK_MEM_COPY(out + (u64)got * ch, d->qoa_samples + (u64)at * ch, (u64)n * ch * sizeof(s16));
    got += n;
    d->next += n;
  }
  return got;
}

bool ek_audio_decoder_seek(ek_audio_decoder_t *d, u64 frame) {
  if (frame > d->sound->info.frames) return false;
  if (d->vorbis && !ek_vorbis_seek(d->vorbis, frame)) return false;
  if (d->mp3 && !ek_mp3_seek(d->mp3, frame)) return false;
  d->next = frame;
  return true;
}
