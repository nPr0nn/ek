// What the frame loop calls when the engine is built with EK_NO_VIDEO (no
// capture, no playback: ek/video, ek_capture_api.c and ek_video_api.c are left
// out). Programs that use ek_capture_* or ek_video_* don't link.
//
// Unity fragment after ek_api.c.

static void ek_capture_init(ek_t *e) { (void)e; }
static void ek_capture_apply_size(ek_t *e) { (void)e; }
static void ek_capture_frame_begin(ek_t *e) { (void)e; }
static void ek_capture_frame_end(ek_t *e) { (void)e; }
static void ek_video_api_tick(ek_t *e) { (void)e; }
static void ek_video_api_upload(ek_t *e) { (void)e; }
static void ek_video_api_shutdown(ek_t *e) { (void)e; }
void ek_capture_stop(ek_t *e) { (void)e; }
