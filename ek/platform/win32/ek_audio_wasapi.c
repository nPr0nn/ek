// WASAPI audio output (ek_platform_audio.h): shared mode, event-driven.
//
// Everything COM happens on the audio thread (one multithreaded apartment):
// it opens the default render endpoint, asks for float stereo at the desc's
// rate with AUTOCONVERTPCM (Windows resamples and converts), and fills the
// buffer each time the device signals. An IMMNotificationClient flags
// default-device changes (headphones plugged in, the user picking another
// output) and wakes the thread, which reopens on the new default; a lost
// device (AUDCLNT_E_DEVICE_INVALIDATED) does the same. The thread asks MMCSS
// for "Pro Audio" scheduling through avrt.dll, loaded at runtime.

#define COBJMACROS
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>

// Our own copies of the GUIDs (no uuid.lib, no INITGUID games).
static const GUID ek_clsid_mmdevice_enumerator = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID ek_iid_mmdevice_enumerator = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID ek_iid_audio_client = { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const GUID ek_iid_audio_render_client = { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const GUID ek_iid_mm_notification_client = { 0x7991EEC9, 0x7E89, 0x4D85, { 0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0 } };
static const GUID ek_iid_unknown = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID ek_subtype_float = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

enum { EK_WASAPI_OPENING = 0, EK_WASAPI_OPEN, EK_WASAPI_FAILED };

typedef struct ek_wasapi ek_wasapi_t;

// The notification client: a COM object whose vtable is ours.
typedef struct {
  IMMNotificationClient iface;
  ek_wasapi_t *s;
} ek_wasapi_notify_t;

struct ek_wasapi {
  ek_audio_device_t *d;
  HANDLE event;             // the device's "buffer has room", and our wake-up
  sp_atomic_u32_t state;    // EK_WASAPI_*: the first open's outcome, for lane 0
  sp_atomic_u32_t changed;  // the default device changed: reopen
  IMMDeviceEnumerator *enumerator;
  IAudioClient *client;
  IAudioRenderClient *render;
  UINT32 buffer_frames;
  ek_wasapi_notify_t notify;
  bool notifying;
};

static HRESULT STDMETHODCALLTYPE ek_wasapi_notify_query(IMMNotificationClient *self, REFIID riid, void **out) {
  if (IsEqualGUID(riid, &ek_iid_unknown) || IsEqualGUID(riid, &ek_iid_mm_notification_client)) {
    *out = self;
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ek_wasapi_notify_ref(IMMNotificationClient *self) {
  (void)self;
  return 1; // lives in the backend's state, which outlives the registration
}

static HRESULT STDMETHODCALLTYPE ek_wasapi_notify_state(IMMNotificationClient *self, LPCWSTR id, DWORD state) {
  (void)self;
  (void)id;
  (void)state;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE ek_wasapi_notify_device(IMMNotificationClient *self, LPCWSTR id) {
  (void)self;
  (void)id;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE ek_wasapi_notify_default(IMMNotificationClient *self, EDataFlow flow, ERole role,
                                                          LPCWSTR id) {
  (void)id;
  if (flow == eRender && role == eConsole) {
    ek_wasapi_t *s = ((ek_wasapi_notify_t *)self)->s;
    sp_atomic_u32_store(&s->changed, 1, SP_ATOMIC_RELEASE);
    SetEvent(s->event);
  }
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE ek_wasapi_notify_property(IMMNotificationClient *self, LPCWSTR id, const PROPERTYKEY key) {
  (void)self;
  (void)id;
  (void)key;
  return S_OK;
}

static const IMMNotificationClientVtbl ek_wasapi_notify_vtbl = {
  ek_wasapi_notify_query,  ek_wasapi_notify_ref,    ek_wasapi_notify_ref,     ek_wasapi_notify_state,
  ek_wasapi_notify_device, ek_wasapi_notify_device, ek_wasapi_notify_default, ek_wasapi_notify_property,
};

static void ek_wasapi_close_client(ek_wasapi_t *s) {
  if (s->client) IAudioClient_Stop(s->client);
  if (s->render) IAudioRenderClient_Release(s->render);
  if (s->client) IAudioClient_Release(s->client);
  s->render = NULL;
  s->client = NULL;
}

// Opens the default endpoint and starts it. False: nothing left open.
static bool ek_wasapi_open_client(ek_wasapi_t *s) {
  ek_audio_device_t *d = s->d;
  IMMDevice *device = NULL;
  HRESULT hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(s->enumerator, eRender, eConsole, &device);
  if (FAILED(hr)) return false;
  hr = IMMDevice_Activate(device, &ek_iid_audio_client, CLSCTX_ALL, NULL, (void **)&s->client);
  IMMDevice_Release(device);
  if (FAILED(hr)) {
    s->client = NULL;
    return false;
  }
  WAVEFORMATEXTENSIBLE wfx = {
    .Format = { .wFormatTag = WAVE_FORMAT_EXTENSIBLE, .nChannels = 2, .nSamplesPerSec = d->desc.rate,
                .nAvgBytesPerSec = d->desc.rate * 8, .nBlockAlign = 8, .wBitsPerSample = 32,
                .cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX) },
    .Samples = { .wValidBitsPerSample = 32 },
    .dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT,
    .SubFormat = ek_subtype_float,
  };
  // Three periods of buffer, in 100 ns units.
  REFERENCE_TIME duration = (REFERENCE_TIME)((u64)d->desc.period_frames * 3u * 10000000u / d->desc.rate);
  DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
  hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, flags, duration, 0, &wfx.Format, NULL);
  if (SUCCEEDED(hr)) hr = IAudioClient_SetEventHandle(s->client, s->event);
  if (SUCCEEDED(hr)) hr = IAudioClient_GetBufferSize(s->client, &s->buffer_frames);
  if (SUCCEEDED(hr)) hr = IAudioClient_GetService(s->client, &ek_iid_audio_render_client, (void **)&s->render);
  BYTE *data = NULL;
  if (SUCCEEDED(hr)) hr = IAudioRenderClient_GetBuffer(s->render, s->buffer_frames, &data);
  if (SUCCEEDED(hr)) hr = IAudioRenderClient_ReleaseBuffer(s->render, s->buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
  if (SUCCEEDED(hr)) hr = IAudioClient_Start(s->client);
  if (FAILED(hr)) {
    EK_LOG(EK_LOG_INFO, "audio", "wasapi: the default device refused float stereo at {} Hz ({})",
           sp_fmt_uint(d->desc.rate), sp_fmt_uint((u32)hr));
    ek_wasapi_close_client(s);
    return false;
  }
  d->format.latency_frames = s->buffer_frames;
  return true;
}

// What the device has room for, mixed now. False: the device is gone.
static bool ek_wasapi_fill(ek_wasapi_t *s) {
  UINT32 padding = 0;
  HRESULT hr = IAudioClient_GetCurrentPadding(s->client, &padding);
  if (FAILED(hr)) return false;
  UINT32 frames = s->buffer_frames - EK_MIN(padding, s->buffer_frames);
  if (!frames) return true;
  BYTE *data = NULL;
  hr = IAudioRenderClient_GetBuffer(s->render, frames, &data);
  if (FAILED(hr)) return hr != AUDCLNT_E_DEVICE_INVALIDATED;
  ek_audio_device_pull(s->d, (f32 *)(void *)data, frames);
  hr = IAudioRenderClient_ReleaseBuffer(s->render, frames, 0);
  return hr != AUDCLNT_E_DEVICE_INVALIDATED;
}

static void ek_wasapi_main(void *arg) {
  ek_audio_device_t *d = arg;
  ek_wasapi_t *s = d->state;
  HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
  // Pro-audio scheduling, where avrt.dll exists.
  void *avrt = ek_platform_library_open("avrt.dll");
  typedef HANDLE(WINAPI * ek_av_set_t)(LPCWSTR, LPDWORD);
  typedef BOOL(WINAPI * ek_av_revert_t)(HANDLE);
  ek_av_set_t av_set = avrt ? (ek_av_set_t)ek_platform_library_symbol(avrt, "AvSetMmThreadCharacteristicsW") : NULL;
  ek_av_revert_t av_revert = avrt ? (ek_av_revert_t)ek_platform_library_symbol(avrt, "AvRevertMmThreadCharacteristics") : NULL;
  DWORD task = 0;
  HANDLE mmcss = av_set ? av_set(L"Pro Audio", &task) : NULL;

  bool ok = SUCCEEDED(CoCreateInstance(&ek_clsid_mmdevice_enumerator, NULL, CLSCTX_ALL, &ek_iid_mmdevice_enumerator,
                                       (void **)&s->enumerator));
  if (ok) {
    s->notify = (ek_wasapi_notify_t){ .iface = { .lpVtbl = (IMMNotificationClientVtbl *)&ek_wasapi_notify_vtbl }, .s = s };
    s->notifying = SUCCEEDED(IMMDeviceEnumerator_RegisterEndpointNotificationCallback(s->enumerator, &s->notify.iface));
    ok = ek_wasapi_open_client(s);
  }
  sp_atomic_u32_store(&s->state, ok ? EK_WASAPI_OPEN : EK_WASAPI_FAILED, SP_ATOMIC_RELEASE);

  while (ok && !sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) {
    WaitForSingleObject(s->event, 100);
    if (sp_atomic_u32_load(&d->quit, SP_ATOMIC_ACQUIRE)) break;
    bool reopen = sp_atomic_u32_exchange(&s->changed, 0, SP_ATOMIC_ACQ_REL) != 0;
    if (!reopen && s->client && !ek_wasapi_fill(s)) reopen = true;
    if (reopen || !s->client) {
      if (s->client) EK_LOG(EK_LOG_INFO, "audio", "wasapi: the output device changed; reopening");
      ek_wasapi_close_client(s);
      if (!ek_wasapi_open_client(s)) Sleep(200); // no device right now: try again soon
    }
  }

  ek_wasapi_close_client(s);
  if (s->notifying) IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(s->enumerator, &s->notify.iface);
  if (s->enumerator) IMMDeviceEnumerator_Release(s->enumerator);
  if (mmcss && av_revert) av_revert(mmcss);
  if (avrt) ek_platform_library_close(avrt);
  if (SUCCEEDED(co)) CoUninitialize();
}

static bool ek_wasapi_open(ek_audio_device_t *d) {
  if (d->input) return false; // capture: not yet (the null input stands in)
  ek_wasapi_t *s = EK_PUSH(d->arena, ek_wasapi_t);
  if (!s) return false;
  d->state = s;
  s->d = d;
  s->event = CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!s->event) return false;
  d->format = (ek_audio_format_t){ .rate = d->desc.rate, .period_frames = d->desc.period_frames };
  if (!ek_platform_thread_start(&d->thread, ek_wasapi_main, d, "ek audio")) {
    CloseHandle(s->event);
    return false;
  }
  // The thread opens the device; wait (at most 2 s) for how that went.
  u64 start = ek_platform_time_ns();
  u32 state;
  while ((state = sp_atomic_u32_load(&s->state, SP_ATOMIC_ACQUIRE)) == EK_WASAPI_OPENING &&
         ek_platform_time_ns() - start < 2000000000ull) {
    ek_platform_sleep_ns(1000000);
  }
  if (state != EK_WASAPI_OPEN) {
    sp_atomic_u32_store(&d->quit, 1, SP_ATOMIC_RELEASE);
    SetEvent(s->event);
    ek_platform_thread_join(&d->thread);
    CloseHandle(s->event);
    return false;
  }
  return true;
}

static void ek_wasapi_close(ek_audio_device_t *d) {
  ek_wasapi_t *s = d->state;
  SetEvent(s->event); // wake it: quit is set
  ek_platform_thread_join(&d->thread);
  CloseHandle(s->event);
}

static const ek_audio_backend_t ek_audio_wasapi = { "wasapi", ek_wasapi_open, ek_wasapi_close, NULL };
