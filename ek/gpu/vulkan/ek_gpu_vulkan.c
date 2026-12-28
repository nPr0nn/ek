// Vulkan backend: Linux, Steam Deck, Android, Quest, optionally Windows.
//
// Needs Vulkan 1.3 with dynamic rendering and synchronization2, so passes map
// straight onto vkCmdBeginRendering with no VkRenderPass objects. The Vulkan
// loader library opens at runtime (nothing links against it), once for the
// process (ek_gpu_loader_open); every command is called through the tables in
// ek_vk_fns.h, which ek_gpu_t keeps: no globals.

#if defined(EK_WSI_X11)
  #define VK_USE_PLATFORM_XLIB_KHR
#endif
#if defined(EK_WSI_WAYLAND)
  #define VK_USE_PLATFORM_WAYLAND_KHR // vulkan_wayland.h needs no Wayland header: wl_display and wl_surface stay opaque
#endif
#if defined(EK_WSI_WIN32)
  #define VK_USE_PLATFORM_WIN32_KHR // windows.h is in already, through sp.h
#endif
#include "gpu/vulkan/ek_vk_fns.h"
#include "gpu/vulkan/ek_vk_fns.c"
#include "gpu/ek_gpu_pack.h"

// Frame slots: a frame on the CPU and one on the GPU, and where frame memory is copied to the GPU's own a third, for
// the one being copied (with two, a frame took (CPU + copy + draw) / 2; now the longest of them).
#define EK_VK_FRAMES_IN_FLIGHT 3u // the most; ek_gpu_t.frame_slots are used
#define EK_VK_MAX_SWAPCHAIN_IMAGES 16u
#define EK_VK_MAX_SHADERS 256u
#define EK_VK_MAX_PIPELINES 256u
#define EK_VK_MAX_TEXTURES EK_GPU_MAX_TEXTURES
#define EK_VK_MAX_SAMPLERS 64u
#define EK_VK_MAX_BUFFERS 64u
#define EK_VK_EMPTY_BUFFER 256u // what bindings 3 and 4 see with no global buffer
#define EK_VK_TEXTURE_SETS 4096u  // distinct group 1 sets per frame, and as many group 2 sets
#define EK_VK_SET_CACHE 256u      // a frame's group 1 (and group 2) sets, by hash of their handles
#define EK_VK_BUFFER_SETS 1024u   // group 0 sets with bound buffers (ek_gpu_bind_buffers) per frame
#define EK_VK_BUFFER_SET_CACHE 128u
#define EK_VK_SET0_BINDINGS (5u + EK_GPU_BOUND_BUFFERS)
#define EK_VK_DEFERRED (EK_VK_MAX_TEXTURES + EK_VK_MAX_BUFFERS) // destroyed ones waiting for frames in flight: all at once
#define EK_VK_MAX_ENTRY_NAME 64u
// Longest a frame waits for the GPU or the presentation engine. A compositor
// that stops taking frames (window on a sleeping monitor, hidden, minimized)
// would otherwise block the loop for good; a timeout skips the frame instead,
// so events keep flowing.
#define EK_VK_FRAME_WAIT_NS 100000000ull

// Plain SPIR-V is one module with all its entry points; a shader pack (ek_gpu_pack.h) one module per entry point,
// found by the hash of its name.
typedef struct {
  VkShaderModule modules[EK_GPU_SHADER_PACK_MAX_ENTRIES];
  u64 entries[EK_GPU_SHADER_PACK_MAX_ENTRIES];
  u32 count; // 0: modules[0] has every entry point
} ek_vk_shader_t;

typedef struct {
  VkPipeline pipeline;
  bool compute;
} ek_vk_pipeline_t;

typedef struct {
  VkImage image;
  VkImageView view;
  VkExtent2D extent;
  VkImageLayout layout; // as of the last recorded command
  VkDeviceMemory memory; // ours to free (user textures); the swapchain owns its images
  bool swapchain;        // a swapchain or headless image: presented, never sampled
  bool depth;            // a depth format: depth aspect, depth attachment layout
  u32 samples;           // 0 or 1: single-sampled; 4: a multisampled target, never sampled
  u32 mips;              // levels (0 counts as 1: the swapchain's)
  ek_gpu_format_t format;
  u32 bindless; // its place in the bindless texture array, + 1 (0: none)
  u64 bytes;
} ek_vk_texture_t;

typedef struct {
  VkSampler sampler;
} ek_vk_sampler_t;

typedef struct {
  VkBuffer buffer;
  VkDeviceMemory memory;
  u64 size, bytes; // as asked for, and what it takes
} ek_vk_buffer_t;

// A texture or buffer destroyed while frames may still read it.
typedef struct {
  VkImage image;
  VkImageView view;
  VkBuffer buffer;
  VkDeviceMemory memory;
  u64 safe; // frames submitted when it was destroyed
  u32 bindless; // its place in the bindless texture array, + 1 (0: none): free again with it
  u64 bytes;
} ek_vk_deferred_t;

// Group 1 is the texture slots, the depth texture, then the raw slots; group 2 the slots' samplers then the comparison
// sampler (the layout Shokado gives textures and samplers: set by kind, numbered from 0).
#define EK_VK_SAMPLER_BINDINGS (EK_GPU_TEXTURE_SLOTS + 1u)
#define EK_VK_TEXTURE_BINDINGS (EK_GPU_TEXTURE_SLOTS + 1u + EK_GPU_RAW_SLOTS)

typedef struct {
  u32 handles[EK_VK_TEXTURE_BINDINGS]; // textures, the depth texture and raw ones; or samplers and the comparison sampler
  VkDescriptorSet set;
} ek_vk_set_cache_t;

// A group 0 set with bound buffers (ek_gpu_bind_buffers), the rest as the frame's own set.
typedef struct {
  u32 handles[EK_GPU_BOUND_BUFFERS];
  VkDescriptorSet set;
} ek_vk_buffer_set_t;

// GPU time: a timestamp before and after each pass, at most this many a frame (later passes go untimed). Passes, not
// the command buffer: the last pass waits for the window's image, which is not the GPU's work (ek_gpu_frame_time).
#define EK_VK_TIMESTAMPS 512u
// The stages that read frame memory.
#define EK_VK_FRAME_READERS                                                            \
  (VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |       \
   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)

struct ek_gpu_cmd {
  ek_gpu_t *gpu;
  VkCommandBuffer cb;
  bool in_pass;
  // This frame slot's transient memory, persistently mapped, and the
  // descriptor set that points at it.
  u8 *transient_data;
  sp_atomic_u64_t transient_used;
  VkDescriptorSet set;
  // Groups 1 and 2: sets from the frame's pool, reset with it.
  VkDescriptorPool texture_sets;
  ek_vk_set_cache_t texture_cache[EK_VK_SET_CACHE], sampler_cache[EK_VK_SET_CACHE];
  VkDescriptorSet bound_textures, bound_samplers;
  bool bound_bindless;
  bool warned_sets;
  // Group 0: the frame's set, or one with bound buffers from the frame's pool (reset with it); the dynamic offsets
  // of the last ek_gpu_bind.
  VkDescriptorPool buffer_sets;
  ek_vk_buffer_set_t buffer_cache[EK_VK_BUFFER_SET_CACHE];
  VkDescriptorSet set_current;
  u32 offsets[2];
  bool warned_buffer_sets;
  bool compute_waits; // the next dispatch waits for what came before (draws, the frame before): a barrier
  u32 timestamps, timestamp_count; // this frame's first query in the pool, and those written
  u32 zone;                        // what the next dispatches are timed as (ek_gpu_zone)
  u8 span_zones[EK_VK_TIMESTAMPS / 2]; // each timed span's zone (passes: 0)
  // The pass in progress: its targets (colours, resolves, depth; left
  // sampleable at the end when they can be) and size.
  ek_gpu_texture_h targets[EK_GPU_MAX_COLOR_TARGETS * 2 + 1];
  u32 target_count;
  VkExtent2D extent;
};

typedef struct {
  VkCommandPool pool;
  ek_gpu_cmd_t cmd;
  VkSemaphore image_acquired;
  VkFence done;
  VkBuffer transient;              // frame memory as the CPU writes it
  VkDeviceMemory transient_memory;
  // Its twin in the GPU's own memory, what shaders and index fetches read; the same buffer where the CPU and the GPU
  // share memory. copy_cb copies what the frame used, on the copy queue: while the frame before still draws. (Shaders
  // that read system memory over PCIe do it in the middle of drawing: the GPU then waits on the link.)
  VkBuffer frame_buffer;
  VkDeviceMemory frame_memory; // the twin's, if there is one
  VkCommandPool copy_pool;     // the copy queue's
  VkCommandBuffer copy_cb;
  VkSemaphore copied;          // the copy queue's signal to the frame's commands
  bool copy_timed;             // copy_times holds the slot's last copy
  VkBuffer global[EK_GPU_GLOBAL_BUFFERS]; // what this slot's set 0 bindings 3 and 4 point at
  u32 timed;      // timestamps this slot's last frame wrote (two a pass), read when the slot comes round again
} ek_vk_frame_t;

struct ek_gpu {
  ek_vk_loader_t vkl;       // the loader's commands (a copy: the engine owns the library)
  ek_vk_instance_fns_t vki; // the instance's
  ek_vk_device_fns_t vk;    // the device's, straight to the driver
  VkInstance instance;
  VkDebugUtilsMessengerEXT messenger;
  VkSurfaceKHR surface;
  VkPhysicalDevice physical;
  VkDevice device;
  u32 queue_family;
  VkQueue queue;
  u32 timestamp_bits;       // the queue family's valid timestamp bits (0: none)
  VkQueryPool timestamps;   // EK_VK_TIMESTAMPS a frame slot; VK_NULL_HANDLE without them
  f32 timestamp_period;     // nanoseconds a tick
  f32 frame_ms;             // the GPU time of the last frame read back
  f32 zone_ms[EK_GPU_ZONES]; // its dispatches' part by zone (ek_gpu_zone)
  bool integrated;          // an integrated GPU
  // Vulkan Video H.264 hardware encode (VK_KHR_video_encode_h264), probed at device init.
  bool video_encode_supported;
  bool present_wait_exts; // the picked device has VK_KHR_present_id and VK_KHR_present_wait
  bool stats_ext;         // the picked device has VK_KHR_pipeline_executable_properties
  u32 video_encode_family;
  VkQueue video_encode_queue;
  // Frame memory's copies go through this queue (VK_NULL_HANDLE: the graphics queue); copy_times has two a frame slot.
  VkQueue copy_queue;
  u32 copy_family, copy_index; // UINT32_MAX: none
  u32 copy_timestamp_bits;
  VkQueryPool copy_times;
  f32 copy_ms;
  bool video_transfer_dedicated;
  u32 video_transfer_family;
  u32 video_transfer_index;
  VkQueue video_transfer_queue;
  VkDescriptorSetLayout set_layout; // set 0: the per-draw uniform and storage bindings
  VkDescriptorSetLayout texture_layout; // set 1: the slots' sampled images and the depth texture
  VkDescriptorSetLayout sampler_layout; // set 2: their samplers and the comparison sampler
  VkPipelineLayout pipeline_layout;     // sets 0, 1, 2
  VkDescriptorPool descriptor_pool;
  // Bindless textures (ek_gpu_bindless): set 3, two arrays, updated as textures come and go; its pipeline layout
  // is sets 0 to 3, so bound and bindless pipelines share sets 0 to 2.
  bool bindless;
  VkDescriptorSetLayout bindless_layout;
  VkPipelineLayout bindless_pipeline_layout;
  VkDescriptorPool bindless_pool;
  VkDescriptorSet bindless_set;
  u16 bindless_free[EK_GPU_BINDLESS_TEXTURES]; // free places, a stack
  u32 bindless_free_count;

  VkSurfaceFormatKHR surface_format;
  bool transparent;
  bool warned_alpha;
  VkSwapchainKHR swapchain;
  u32 requested_width, requested_height; // window size the swapchain was built for
  bool swapchain_dirty;
  u32 image_count;
  u32 image_index;
  ek_gpu_texture_h images[EK_VK_MAX_SWAPCHAIN_IMAGES];
  // One per image, not per frame: a queued present still waits on its semaphore.
  VkSemaphore render_done[EK_VK_MAX_SWAPCHAIN_IMAGES];

  ek_vk_frame_t frames[EK_VK_FRAMES_IN_FLIGHT];
  u32 frame_slots;
  bool frame_twins; // frame memory has a copy in the GPU's own (ek_vk_frame_t.frame_buffer)
  u32 frame;
  bool in_frame; // between ek_gpu_frame_begin and ek_gpu_frame_end
  f32 max_anisotropy; // 0: samplerAnisotropy is off
  bool acquired; // this frame has an image (ek_gpu_frame_acquire)

  ek_gpu_present_t present;
  VkPresentModeKHR present_mode; // what the swapchain got

  // Headless: one offscreen image per frame slot stands in for the swapchain.
  bool headless;
  VkDeviceMemory offscreen_memory[EK_VK_FRAMES_IN_FLIGHT];

  // Screenshots: requested for the next frame_end, which copies its image into
  // the readback buffer and remembers its slot until the read.
  bool can_read_back; // the images allow copies out
  bool warned_read_back;
  bool shot_requested;
  bool shot_pending;
  bool shot_in_flight; // the copy's frame hasn't been waited on yet: reading it waits on its fence
  bool shot_again;   // read already this frame: a second reader (a screenshot and the capture) gets it too
  u32 shot_slot;
  VkExtent2D shot_extent;
  VkBuffer readback;
  VkDeviceMemory readback_memory;
  u8 *readback_data;
  u64 readback_size;

  // Asynchronous readback ring for live video capture (4 slots: never stalls the GPU).
  bool rb_requested;
  u64 rb_req_tag;
  u32 rb_head, rb_tail, rb_count;
  struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    u8 *data;
    u64 size;
    VkExtent2D extent;
    bool bgra, opaque;
    u64 tag;
    u64 submit_id;
    u32 frame_slot;
  } rb[4];

  // ek_gpu_texture_read's copies.
  struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    u8 *data;
    u64 size;
    VkExtent2D extent;
    ek_gpu_texture_h texture;
    ek_gpu_buffer_h source; // a buffer read (texture 0): source_size bytes of it from source_offset
    u64 source_offset, source_size;
    u32 state; // ek_vk_read_state_t
    u32 generation;
    bool bgra, opaque, dropped; // dropped: freed while the GPU was still at it
    u64 submit_id;
    u32 frame_slot;
  } reads[EK_GPU_READS];

  ek_pool_t shader_pool;
  ek_vk_shader_t *shaders;
  ek_pool_t pipeline_pool;
  ek_vk_pipeline_t *pipelines;
  ek_pool_t texture_pool;
  ek_vk_texture_t *textures;
  ek_pool_t sampler_pool;
  ek_vk_sampler_t *samplers;
  ek_pool_t buffer_pool;
  ek_vk_buffer_t *buffers;
  ek_gpu_buffer_h global[EK_GPU_GLOBAL_BUFFERS]; // ek_gpu_set_global_buffer's; 0: empty
  ek_vk_buffer_t empty;
  // The depth slot's defaults (ek_gpu_texture_bindings_t).
  ek_gpu_texture_h default_depth;
  ek_gpu_sampler_h default_compare;

  // Uploads: their own command buffer, waited on, through a staging buffer
  // that grows to the largest write.
  VkCommandPool upload_pool;
  VkCommandBuffer upload_cb;
  VkFence upload_fence;
  VkBuffer staging;
  VkDeviceMemory staging_memory;
  u8 *staging_data;
  u64 staging_size;

  u64 frames_submitted;
  // Pacing (VK_KHR_present_id + VK_KHR_present_wait): presents carry ids; ek_gpu_frame_pace waits for one to be on
  // screen before the next frame reads its input.
  bool present_wait;   // the device has both
  bool no_pacing;      // EK_PRESENT_WAIT=0: only watch, to compare
  bool shader_stats;   // EK_SHADER_STATS=1, kept where the device has VK_KHR_pipeline_executable_properties
  u64 present_next;    // the next present's id (only grows)
  u64 present_last;    // the last present that went through (0: none on this swapchain)
  u64 present_shown;   // the newest id known to be on screen
  ek_vk_deferred_t deferred[EK_VK_DEFERRED];
  u32 deferred_count;

  ek_gpu_memory_t memory;
  u64 most; // ek_gpu_desc_t.most
};

static const c8 *ek_vk_result_name(VkResult r) {
  switch (r) {
    case VK_SUCCESS:                        return "VK_SUCCESS";
    case VK_NOT_READY:                      return "VK_NOT_READY";
    case VK_TIMEOUT:                        return "VK_TIMEOUT";
    case VK_INCOMPLETE:                     return "VK_INCOMPLETE";
    case VK_SUBOPTIMAL_KHR:                 return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY:       return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:     return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:    return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:              return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_LAYER_NOT_PRESENT:        return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT:    return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT:      return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER:      return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_SURFACE_LOST_KHR:         return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR:          return "VK_ERROR_OUT_OF_DATE_KHR";
    default:                                return "VkResult (unnamed)";
  }
}

// For calls that only fail when the device is gone or out of memory: nothing
// to recover, so stop with the reason.
#define EK_VK_CHECK(call)                                                                       \
  do {                                                                                          \
    VkResult ek_vk_r_ = (call);                                                                 \
    if (ek_vk_r_ != VK_SUCCESS) {                                                               \
      EK_FATAL("gpu", "{} failed: {} ({})", sp_fmt_cstr(#call),                                 \
               sp_fmt_cstr(ek_vk_result_name(ek_vk_r_)), sp_fmt_int(ek_vk_r_));                 \
    }                                                                                           \
  } while (0)

static VkFormat ek_vk_format(ek_gpu_format_t format) {
  switch (format) {
    case EK_GPU_FORMAT_RGBA8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case EK_GPU_FORMAT_RGBA8_SRGB:  return VK_FORMAT_R8G8B8A8_SRGB;
    case EK_GPU_FORMAT_BGRA8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
    case EK_GPU_FORMAT_BGRA8_SRGB:  return VK_FORMAT_B8G8R8A8_SRGB;
    case EK_GPU_FORMAT_R8_UNORM:    return VK_FORMAT_R8_UNORM;
    case EK_GPU_FORMAT_RGBA16_FLOAT:  return VK_FORMAT_R16G16B16A16_SFLOAT;
    case EK_GPU_FORMAT_DEPTH32_FLOAT: return VK_FORMAT_D32_SFLOAT;
    case EK_GPU_FORMAT_UNDEFINED:   break;
  }
  return VK_FORMAT_UNDEFINED;
}

static ek_gpu_format_t ek_vk_format_from_vk(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM: return EK_GPU_FORMAT_RGBA8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB:  return EK_GPU_FORMAT_RGBA8_SRGB;
    case VK_FORMAT_B8G8R8A8_UNORM: return EK_GPU_FORMAT_BGRA8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB:  return EK_GPU_FORMAT_BGRA8_SRGB;
    default:                       return EK_GPU_FORMAT_UNDEFINED;
  }
}

static VkCompareOp ek_vk_compare(ek_gpu_compare_t compare) {
  switch (compare) {
    case EK_GPU_COMPARE_LESS:          return VK_COMPARE_OP_LESS;
    case EK_GPU_COMPARE_LESS_EQUAL:    return VK_COMPARE_OP_LESS_OR_EQUAL;
    case EK_GPU_COMPARE_GREATER:       return VK_COMPARE_OP_GREATER;
    case EK_GPU_COMPARE_GREATER_EQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case EK_GPU_COMPARE_EQUAL:         return VK_COMPARE_OP_EQUAL;
    case EK_GPU_COMPARE_NOT_EQUAL:     return VK_COMPARE_OP_NOT_EQUAL;
    case EK_GPU_COMPARE_NEVER:         return VK_COMPARE_OP_NEVER;
    case EK_GPU_COMPARE_ALWAYS:
    case EK_GPU_COMPARE_NONE:
    case EK_GPU_COMPARE_COUNT:         break;
  }
  return VK_COMPARE_OP_ALWAYS;
}

static ek_vk_texture_t *ek_vk_texture(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  EK_ASSERT(ek_pool_alive(&gpu->texture_pool, texture.v));
  return &gpu->textures[ek_handle_index(texture.v)];
}

static bool ek_vk_has_extension(const VkExtensionProperties *exts, u32 count, const c8 *name) {
  for (u32 i = 0; i < count; i++) {
    if (sp_cstr_equal(exts[i].extensionName, name)) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Layout transitions. Each layout names the stages and accesses that touch an
// image in it; a transition waits for the old layout's work and blocks the new
// layout's.
static void ek_vk_layout_scope(VkImageLayout layout, VkPipelineStageFlags2 *stage, VkAccessFlags2 *access) {
  switch (layout) {
    case VK_IMAGE_LAYOUT_UNDEFINED:
      // Swapchain images arrive this way; waiting on color output chains the
      // transition after the acquire semaphore, which waits at that stage.
      *stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
      *access = VK_ACCESS_2_NONE;
      break;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
      *stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
      *access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
      break;
    case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
      *stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
      *access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      break;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
      // Presentation is ordered by the render_done semaphore, not by a stage.
      *stage = VK_PIPELINE_STAGE_2_NONE;
      *access = VK_ACCESS_2_NONE;
      break;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
      *stage = VK_PIPELINE_STAGE_2_COPY_BIT;
      *access = VK_ACCESS_2_TRANSFER_READ_BIT;
      break;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
      *stage = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT;
      *access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      break;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
      *stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
      *access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
      break;
    default:
      *stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      *access = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
      break;
  }
}

static void ek_vk_transition(const ek_vk_device_fns_t *vk, VkCommandBuffer cb, ek_vk_texture_t *tex, VkImageLayout layout) {
  if (tex->layout == layout) return;
  VkImageMemoryBarrier2 barrier = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
    .oldLayout = tex->layout,
    .newLayout = layout,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .image = tex->image,
    .subresourceRange = { tex->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, EK_MAX(tex->mips, 1u), 0, 1 },
  };
  ek_vk_layout_scope(tex->layout, &barrier.srcStageMask, &barrier.srcAccessMask);
  ek_vk_layout_scope(layout, &barrier.dstStageMask, &barrier.dstAccessMask);
  VkDependencyInfo dep = {
    .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
    .imageMemoryBarrierCount = 1,
    .pImageMemoryBarriers = &barrier,
  };
  vk->CmdPipelineBarrier2(cb, &dep);
  tex->layout = layout;
}

// ---------------------------------------------------------------------------
// Init

static VKAPI_ATTR VkBool32 VKAPI_CALL ek_vk_on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                       VkDebugUtilsMessageTypeFlagsEXT types,
                                                       const VkDebugUtilsMessengerCallbackDataEXT *data,
                                                       void *user) {
  (void)types;
  (void)user;
  // A vertex output no fragment input reads: valid, and how game programs (ek_render_program_create) work: they
  // declare the sprite varyings they use.
  if (data->pMessageIdName && sp_str_contains(sp_cstr_as_str(data->pMessageIdName), sp_str_lit("OutputNotConsumed"))) {
    return VK_FALSE;
  }
  ek_log_level_t level = severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT   ? EK_LOG_ERROR
                         : severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT ? EK_LOG_WARN
                                                                                       : EK_LOG_INFO;
  EK_LOG(level, "vulkan", "{}", sp_fmt_cstr(data->pMessage));
  return VK_FALSE;
}

static const c8 *ek_vk_surface_extension(ek_native_window_kind_t kind) {
  switch (kind) {
#if defined(EK_WSI_X11)
    case EK_NATIVE_WINDOW_X11: return VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
#endif
#if defined(EK_WSI_WAYLAND)
    case EK_NATIVE_WINDOW_WAYLAND: return VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
#endif
#if defined(EK_WSI_WIN32)
    case EK_NATIVE_WINDOW_WIN32: return VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#endif
    default: return NULL;
  }
}

static bool ek_vk_create_instance(ek_gpu_t *gpu, ek_arena_t *scratch, const ek_gpu_desc_t *desc) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  u32 ext_count = 0;
  gpu->vkl.EnumerateInstanceExtensionProperties(NULL, &ext_count, NULL);
  VkExtensionProperties *exts = EK_PUSH_ARRAY(scratch, VkExtensionProperties, ext_count);
  gpu->vkl.EnumerateInstanceExtensionProperties(NULL, &ext_count, exts);

  const c8 *wanted[3];
  u32 wanted_count = 0;
  if (!desc->headless) {
    wanted[wanted_count++] = VK_KHR_SURFACE_EXTENSION_NAME;
    wanted[wanted_count++] = ek_vk_surface_extension(desc->window.kind);
  }
  for (u32 i = 0; i < wanted_count; i++) {
    if (!ek_vk_has_extension(exts, ext_count, wanted[i])) {
      EK_LOG(EK_LOG_ERROR, "gpu", "Vulkan instance extension {} is missing", sp_fmt_cstr(wanted[i]));
      return false;
    }
  }

  const c8 *validation_layer = "VK_LAYER_KHRONOS_validation";
  bool validation = false;
  bool debug_utils = false;
  if (desc->validation) {
    u32 layer_count = 0;
    gpu->vkl.EnumerateInstanceLayerProperties(&layer_count, NULL);
    VkLayerProperties *layers = EK_PUSH_ARRAY(scratch, VkLayerProperties, layer_count);
    gpu->vkl.EnumerateInstanceLayerProperties(&layer_count, layers);
    for (u32 i = 0; i < layer_count; i++) {
      if (sp_cstr_equal(layers[i].layerName, validation_layer)) validation = true;
    }
    if (!validation) {
      EK_LOG(EK_LOG_WARN, "gpu", "validation asked for, but {} is not installed", sp_fmt_cstr(validation_layer));
    }
    debug_utils = ek_vk_has_extension(exts, ext_count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (debug_utils) wanted[wanted_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
  }

  VkDebugUtilsMessengerCreateInfoEXT messenger_info = {
    .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
    .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
    .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                   VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
    .pfnUserCallback = ek_vk_on_message,
  };
  VkApplicationInfo app = {
    .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
    .pApplicationName = "ek",
    .pEngineName = "ek",
    .apiVersion = VK_API_VERSION_1_3,
  };
  VkInstanceCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
    .pNext = debug_utils ? &messenger_info : NULL, // also covers instance create and destroy
    .pApplicationInfo = &app,
    .enabledLayerCount = validation ? 1u : 0u,
    .ppEnabledLayerNames = &validation_layer,
    .enabledExtensionCount = wanted_count,
    .ppEnabledExtensionNames = wanted,
  };
  VkResult r = gpu->vkl.CreateInstance(&info, NULL, &gpu->instance);
  if (r != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "vkCreateInstance failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
    return false;
  }
  ek_vk_load_instance(&gpu->vki, &gpu->vkl, gpu->instance);

  if (debug_utils) {
    vki->CreateDebugUtilsMessengerEXT(gpu->instance, &messenger_info, NULL, &gpu->messenger);
  }
  return true;
}

static bool ek_vk_create_surface(ek_gpu_t *gpu, const ek_gpu_desc_t *desc) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  VkResult r = VK_ERROR_INITIALIZATION_FAILED;
  switch (desc->window.kind) {
#if defined(EK_WSI_X11)
    case EK_NATIVE_WINDOW_X11: {
      VkXlibSurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
        .dpy = (Display *)desc->window.x11.display,
        .window = (Window)desc->window.x11.window,
      };
      r = vki->CreateXlibSurfaceKHR(gpu->instance, &info, NULL, &gpu->surface);
    } break;
#endif
#if defined(EK_WSI_WAYLAND)
    case EK_NATIVE_WINDOW_WAYLAND: {
      VkWaylandSurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = (struct wl_display *)desc->window.wayland.display,
        .surface = (struct wl_surface *)desc->window.wayland.surface,
      };
      r = vki->CreateWaylandSurfaceKHR(gpu->instance, &info, NULL, &gpu->surface);
    } break;
#endif
#if defined(EK_WSI_WIN32)
    case EK_NATIVE_WINDOW_WIN32: {
      VkWin32SurfaceCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
        .hinstance = (HINSTANCE)desc->window.win32.instance,
        .hwnd = (HWND)desc->window.win32.hwnd,
      };
      r = vki->CreateWin32SurfaceKHR(gpu->instance, &info, NULL, &gpu->surface);
    } break;
#endif
    default:
      break;
  }
  if (r != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create a window surface: {}", sp_fmt_cstr(ek_vk_result_name(r)));
    return false;
  }
  return true;
}

static bool ek_vk_can_present(ek_gpu_t *gpu, const ek_gpu_desc_t *desc, VkPhysicalDevice pd, u32 family) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  if (desc->headless) return true;
  VkBool32 surface_ok = VK_FALSE;
  vki->GetPhysicalDeviceSurfaceSupportKHR(pd, family, gpu->surface, &surface_ok);
  if (!surface_ok) return false;
  switch (desc->window.kind) {
#if defined(EK_WSI_X11)
    case EK_NATIVE_WINDOW_X11:
      return vki->GetPhysicalDeviceXlibPresentationSupportKHR(pd, family, (Display *)desc->window.x11.display,
                                                           (VisualID)desc->window.x11.visual_id);
#endif
#if defined(EK_WSI_WAYLAND)
    case EK_NATIVE_WINDOW_WAYLAND:
      return vki->GetPhysicalDeviceWaylandPresentationSupportKHR(pd, family, (struct wl_display *)desc->window.wayland.display);
#endif
#if defined(EK_WSI_WIN32)
    case EK_NATIVE_WINDOW_WIN32:
      return vki->GetPhysicalDeviceWin32PresentationSupportKHR(pd, family);
#endif
    default:
      return true;
  }
}

// ASCII case-insensitive substring search, for EK_GPU device names.
static bool ek_vk_name_has(const c8 *name, sp_str_t needle) {
  for (u32 start = 0; name[start]; start++) {
    u32 i = 0;
    while (i < needle.len && name[start + i]) {
      c8 a = name[start + i], b = needle.data[i];
      if (a >= 'A' && a <= 'Z') a = (c8)(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = (c8)(b - 'A' + 'a');
      if (a != b) break;
      i++;
    }
    if (i == needle.len) return true;
  }
  return false;
}

// The device with everything we need, preferring a discrete GPU unless
// desc->device asks for another.
static bool ek_vk_pick_device(ek_gpu_t *gpu, ek_arena_t *scratch, const ek_gpu_desc_t *desc) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  u32 count = 0;
  vki->EnumeratePhysicalDevices(gpu->instance, &count, NULL);
  VkPhysicalDevice *devices = EK_PUSH_ARRAY(scratch, VkPhysicalDevice, count);
  vki->EnumeratePhysicalDevices(gpu->instance, &count, devices);

  bool want_integrated = sp_str_equal_cstr(desc->device, "integrated");
  bool by_name = desc->device.len > 0 && !want_integrated && !sp_str_equal_cstr(desc->device, "discrete");
  bool name_matched = false;

  int best_score = -1;
  for (u32 i = 0; i < count; i++) {
    VkPhysicalDevice pd = devices[i];
    VkPhysicalDeviceProperties props;
    vki->GetPhysicalDeviceProperties(pd, &props);

    const c8 *missing = NULL;
    VkPhysicalDeviceVulkan11Features f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
    VkPhysicalDeviceVulkan13Features f13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .pNext = &f11 };
    VkPhysicalDeviceFeatures2 features = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13 };

    if (props.apiVersion < VK_API_VERSION_1_3) {
      missing = "Vulkan 1.3";
    } else {
      vki->GetPhysicalDeviceFeatures2(pd, &features);
      if (!f13.dynamicRendering) missing = "dynamicRendering";
      else if (!f13.synchronization2) missing = "synchronization2";
      else if (!f11.shaderDrawParameters) missing = "shaderDrawParameters"; // Slang's SV_VertexID needs it
    }

    bool has_video_enc_exts = false, has_present_wait = false, has_stats = false;
    if (!missing) {
      u32 ext_count = 0;
      vki->EnumerateDeviceExtensionProperties(pd, NULL, &ext_count, NULL);
      ek_temp_t temp = ek_temp_begin(scratch);
      VkExtensionProperties *exts = EK_PUSH_ARRAY(scratch, VkExtensionProperties, ext_count);
      vki->EnumerateDeviceExtensionProperties(pd, NULL, &ext_count, exts);
      if (!desc->headless && !ek_vk_has_extension(exts, ext_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        missing = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
      }
      has_present_wait = !desc->headless && ek_vk_has_extension(exts, ext_count, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
                         ek_vk_has_extension(exts, ext_count, VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
      has_stats = ek_vk_has_extension(exts, ext_count, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
      has_video_enc_exts = ek_vk_has_extension(exts, ext_count, VK_KHR_VIDEO_QUEUE_EXTENSION_NAME) &&
                           ek_vk_has_extension(exts, ext_count, VK_KHR_VIDEO_ENCODE_QUEUE_EXTENSION_NAME) &&
                           ek_vk_has_extension(exts, ext_count, VK_KHR_VIDEO_ENCODE_H264_EXTENSION_NAME);
#if defined(EK_NO_VIDEO)
      has_video_enc_exts = false;
#endif
      ek_temp_end(temp);
    }

    // One queue family that both draws and presents, plus optional Vulkan Video encode & transfer queues.
    u32 family = UINT32_MAX;
    u32 family_timestamps = 0;
    u32 vid_family = UINT32_MAX;
    u32 xfer_family = UINT32_MAX;
    u32 xfer_index = 0;
    u32 copy_family = UINT32_MAX, copy_index = 0, copy_bits = 0;
    if (!missing) {
      u32 family_count = 0;
      vki->GetPhysicalDeviceQueueFamilyProperties2(pd, &family_count, NULL);
      ek_temp_t temp = ek_temp_begin(scratch);
      VkQueueFamilyProperties2 *families = EK_PUSH_ARRAY(scratch, VkQueueFamilyProperties2, family_count);
      VkQueueFamilyVideoPropertiesKHR *vid_props = EK_PUSH_ARRAY(scratch, VkQueueFamilyVideoPropertiesKHR, family_count);
      for (u32 q = 0; q < family_count; q++) {
        vid_props[q] = (VkQueueFamilyVideoPropertiesKHR){ .sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR };
        families[q] = (VkQueueFamilyProperties2){
          .sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2,
          .pNext = has_video_enc_exts ? &vid_props[q] : NULL,
        };
      }
      vki->GetPhysicalDeviceQueueFamilyProperties2(pd, &family_count, families);
      for (u32 q = 0; q < family_count && family == UINT32_MAX; q++) {
        if ((families[q].queueFamilyProperties.queueFlags & VK_QUEUE_GRAPHICS_BIT) && ek_vk_can_present(gpu, desc, pd, q)) {
          family = q;
          family_timestamps = families[q].queueFamilyProperties.timestampValidBits;
        }
      }
      if (has_video_enc_exts && family != UINT32_MAX) {
        for (u32 q = 0; q < family_count; q++) {
          if ((families[q].queueFamilyProperties.queueFlags & VK_QUEUE_VIDEO_ENCODE_BIT_KHR) &&
              (vid_props[q].videoCodecOperations & VK_VIDEO_CODEC_OPERATION_ENCODE_H264_BIT_KHR)) {
            vid_family = q;
            break;
          }
        }
        if (vid_family != UINT32_MAX) {
          // Prefer a dedicated transfer family (different from graphics) so live capture never contends with rendering.
          for (u32 q = 0; q < family_count; q++) {
            if (q != family && (families[q].queueFamilyProperties.queueFlags & VK_QUEUE_TRANSFER_BIT)) {
              xfer_family = q;
              xfer_index = 0;
              break;
            }
          }
          if (xfer_family == UINT32_MAX && families[family].queueFamilyProperties.queueCount >= 2u) {
            xfer_family = family;
            xfer_index = 1u;
          }
        }
      }
      // Frame memory's copies: a family that only copies, and a queue of it the video encoder's thread doesn't use.
      for (u32 q = 0; q < family_count && copy_family == UINT32_MAX; q++) {
        const VkQueueFamilyProperties *fp = &families[q].queueFamilyProperties;
        VkQueueFlags other = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_VIDEO_DECODE_BIT_KHR | VK_QUEUE_VIDEO_ENCODE_BIT_KHR;
        if (!(fp->queueFlags & VK_QUEUE_TRANSFER_BIT) || (fp->queueFlags & other)) continue;
        u32 index = q == xfer_family ? 1u : 0u;
        if (fp->queueCount <= index) continue;
        copy_family = q;
        copy_index = index;
        copy_bits = fp->timestampValidBits;
      }
      ek_temp_end(temp);
      if (family == UINT32_MAX) missing = "a queue that draws and presents to the window";
    }

    if (missing) {
      EK_LOG(EK_LOG_INFO, "gpu", "skipping {}: no {}", sp_fmt_cstr(props.deviceName), sp_fmt_cstr(missing));
      continue;
    }

    int discrete = want_integrated ? 2 : 3;
    int integrated = want_integrated ? 3 : 2;
    int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? discrete
                : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? integrated
                : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 1
                                                                             : 0;
    if (by_name && ek_vk_name_has(props.deviceName, desc->device)) {
      score += 10;
      name_matched = true;
    }
    EK_LOG(EK_LOG_INFO, "gpu", "candidate: {}", sp_fmt_cstr(props.deviceName));
    if (score > best_score) {
      best_score = score;
      gpu->physical = pd;
      gpu->queue_family = family;
      gpu->timestamp_bits = family_timestamps;
      gpu->integrated = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
      gpu->video_encode_supported = vid_family != UINT32_MAX;
      gpu->present_wait_exts = has_present_wait;
      gpu->stats_ext = has_stats;
      gpu->video_encode_family = vid_family;
      gpu->video_transfer_dedicated = xfer_family != UINT32_MAX;
      gpu->video_transfer_family = xfer_family;
      gpu->video_transfer_index = xfer_index;
      gpu->copy_family = copy_family;
      gpu->copy_index = copy_index;
      gpu->copy_timestamp_bits = copy_bits;
    }
  }

  if (!gpu->physical) {
    EK_LOG(EK_LOG_ERROR, "gpu", "no Vulkan 1.3 device can draw to this window");
    return false;
  }
  if (by_name && !name_matched) {
    EK_LOG(EK_LOG_WARN, "gpu", "EK_GPU={}: no usable device has that in its name", sp_fmt_str(desc->device));
  }

  VkPhysicalDeviceProperties props;
  vki->GetPhysicalDeviceProperties(gpu->physical, &props);
  EK_LOG(EK_LOG_INFO, "gpu", "{} (Vulkan {}.{}.{})", sp_fmt_cstr(props.deviceName),
         sp_fmt_uint(VK_API_VERSION_MAJOR(props.apiVersion)), sp_fmt_uint(VK_API_VERSION_MINOR(props.apiVersion)),
         sp_fmt_uint(VK_API_VERSION_PATCH(props.apiVersion)));
  return true;
}

static bool ek_vk_create_device(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  f32 priorities[2] = { 1.0f, 0.5f };
  VkDeviceQueueCreateInfo queues[4];
  u32 queue_count = 0;
  bool shared_xfer = gpu->video_encode_supported && gpu->video_transfer_dedicated &&
                     gpu->video_transfer_family == gpu->queue_family;
  queues[queue_count++] = (VkDeviceQueueCreateInfo){
    .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
    .queueFamilyIndex = gpu->queue_family,
    .queueCount = shared_xfer ? 2u : 1u,
    .pQueuePriorities = priorities,
  };
  if (gpu->video_encode_supported) {
    queues[queue_count++] = (VkDeviceQueueCreateInfo){
      .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueFamilyIndex = gpu->video_encode_family,
      .queueCount = 1u,
      .pQueuePriorities = priorities,
    };
    if (gpu->video_transfer_dedicated && !shared_xfer &&
        gpu->video_transfer_family != gpu->video_encode_family) {
      queues[queue_count++] = (VkDeviceQueueCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = gpu->video_transfer_family,
        .queueCount = gpu->video_transfer_family == gpu->copy_family ? 2u : 1u, // ours is the second
        .pQueuePriorities = priorities,
      };
    }
  }
  if (gpu->copy_family != UINT32_MAX && !gpu->copy_index) {
    queues[queue_count++] = (VkDeviceQueueCreateInfo){
      .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueFamilyIndex = gpu->copy_family,
      .queueCount = 1u,
      .pQueuePriorities = priorities,
    };
  }
  VkPhysicalDeviceVulkan11Features f11 = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    .shaderDrawParameters = VK_TRUE,
  };
  // Bindless textures: descriptor indexing (core in 1.2, optional), with update-after-bind arrays big enough.
  VkPhysicalDeviceVulkan12Features f12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &f11,
                                           .hostQueryReset = VK_TRUE }; // every 1.3 device has it: the copies' times
  if (gpu->bindless) {
    VkPhysicalDeviceVulkan12Features have12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    VkPhysicalDeviceFeatures2 query = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &have12 };
    vki->GetPhysicalDeviceFeatures2(gpu->physical, &query);
    VkPhysicalDeviceVulkan12Properties limits = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES };
    VkPhysicalDeviceProperties2 props2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &limits };
    vki->GetPhysicalDeviceProperties2(gpu->physical, &props2);
    gpu->bindless = have12.shaderSampledImageArrayNonUniformIndexing && have12.descriptorBindingPartiallyBound &&
                    have12.descriptorBindingSampledImageUpdateAfterBind && have12.descriptorBindingUpdateUnusedWhilePending &&
                    have12.runtimeDescriptorArray && // Bento's handles index unsized arrays
                    limits.maxPerStageDescriptorUpdateAfterBindSampledImages >= EK_GPU_BINDLESS_TEXTURES &&
                    limits.maxPerStageDescriptorUpdateAfterBindSamplers >= EK_GPU_BINDLESS_SAMPLERS &&
                    limits.maxDescriptorSetUpdateAfterBindSampledImages >= EK_GPU_BINDLESS_TEXTURES &&
                    limits.maxDescriptorSetUpdateAfterBindSamplers >= EK_GPU_BINDLESS_SAMPLERS &&
                    limits.maxPerStageUpdateAfterBindResources >= EK_GPU_BINDLESS_TEXTURES + EK_GPU_BINDLESS_SAMPLERS + 8u;
    if (gpu->bindless) {
      f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
      f12.descriptorBindingPartiallyBound = VK_TRUE;
      f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
      f12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
      f12.runtimeDescriptorArray = VK_TRUE;
    }
  }
  EK_LOG(EK_LOG_DEBUG, "gpu", "bindless textures: {}", sp_fmt_cstr(gpu->bindless ? "yes" : "no"));
  VkPhysicalDeviceVulkan13Features f13 = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
    .pNext = &f12,
    .synchronization2 = VK_TRUE,
    .dynamicRendering = VK_TRUE,
  };
  VkPhysicalDeviceFeatures2 features = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13 };
  // Anisotropic filtering, where the device has it (nearly all do).
  VkPhysicalDeviceFeatures have;
  vki->GetPhysicalDeviceFeatures(gpu->physical, &have);
  if (have.samplerAnisotropy) {
    features.features.samplerAnisotropy = VK_TRUE;
    VkPhysicalDeviceProperties props;
    vki->GetPhysicalDeviceProperties(gpu->physical, &props);
    gpu->max_anisotropy = props.limits.maxSamplerAnisotropy;
  }
  // Knowing when a frame is on screen, to pace frames by it (see ek_gpu_frame_pace).
  VkPhysicalDevicePresentWaitFeaturesKHR present_wait = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR };
  VkPhysicalDevicePresentIdFeaturesKHR present_id = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR, .pNext = &present_wait };
  if (gpu->present_wait_exts) {
    VkPhysicalDeviceFeatures2 query = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &present_id };
    vki->GetPhysicalDeviceFeatures2(gpu->physical, &query);
    gpu->present_wait = present_id.presentId && present_wait.presentWait;
    present_id.pNext = &present_wait; // the query may not keep the chain's links as they were
    present_wait.pNext = NULL;
    if (gpu->present_wait) f11.pNext = &present_id;
  }
  // The driver's statistics of compiled shaders (EK_SHADER_STATS=1).
  VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR stats = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR,
  };
  const bool stats_wanted = gpu->shader_stats;
  if (gpu->shader_stats && gpu->stats_ext) {
    VkPhysicalDeviceFeatures2 query = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &stats };
    vki->GetPhysicalDeviceFeatures2(gpu->physical, &query);
    stats.pNext = NULL;
  }
  gpu->shader_stats = gpu->shader_stats && gpu->stats_ext && stats.pipelineExecutableInfo;
  if (gpu->shader_stats) {
    stats.pNext = f13.pNext;
    f13.pNext = &stats;
  } else if (stats_wanted) {
    EK_LOG(EK_LOG_WARN, "gpu", "EK_SHADER_STATS: this device has no VK_KHR_pipeline_executable_properties");
  }
  const c8 *exts[7];
  u32 ext_count = 0;
  if (gpu->shader_stats) exts[ext_count++] = VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME;
  if (!gpu->headless) exts[ext_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
  if (gpu->present_wait) {
    exts[ext_count++] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
    exts[ext_count++] = VK_KHR_PRESENT_WAIT_EXTENSION_NAME;
  }
  if (gpu->video_encode_supported) {
    exts[ext_count++] = VK_KHR_VIDEO_QUEUE_EXTENSION_NAME;
    exts[ext_count++] = VK_KHR_VIDEO_ENCODE_QUEUE_EXTENSION_NAME;
    exts[ext_count++] = VK_KHR_VIDEO_ENCODE_H264_EXTENSION_NAME;
  }
  VkDeviceCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
    .pNext = &features,
    .queueCreateInfoCount = queue_count,
    .pQueueCreateInfos = queues,
    .enabledExtensionCount = ext_count,
    .ppEnabledExtensionNames = exts,
  };
  VkResult r = vki->CreateDevice(gpu->physical, &info, NULL, &gpu->device);
  if (r != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "vkCreateDevice failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
    return false;
  }
  ek_vk_load_device(&gpu->vk, &gpu->vki, gpu->device); // its commands straight from the driver, no loader trampoline
  if (!gpu->headless) {
    EK_LOG(EK_LOG_DEBUG, "gpu", "{}", sp_fmt_cstr(!gpu->present_wait ? "frames queue as the driver likes (no VK_KHR_present_wait)"
                                                  : gpu->no_pacing  ? "present wait: watching only (EK_PRESENT_WAIT=0)"
                                                                    : "present wait: one frame queued at most"));
  }
  vk->GetDeviceQueue(gpu->device, gpu->queue_family, 0, &gpu->queue);
  if (gpu->copy_family != UINT32_MAX) vk->GetDeviceQueue(gpu->device, gpu->copy_family, gpu->copy_index, &gpu->copy_queue);
  if (gpu->video_encode_supported) {
    vk->GetDeviceQueue(gpu->device, gpu->video_encode_family, 0, &gpu->video_encode_queue);
    if (gpu->video_transfer_dedicated) {
      vk->GetDeviceQueue(gpu->device, gpu->video_transfer_family, gpu->video_transfer_index, &gpu->video_transfer_queue);
    }
    EK_LOG(EK_LOG_INFO, "gpu", "Vulkan Video H.264 hardware encode available (queue family {})",
           sp_fmt_uint(gpu->video_encode_family));
  }
  return true;
}

// sRGB first, so shaders write linear colour and the hardware encodes it.
static bool ek_vk_pick_surface_format(ek_gpu_t *gpu, ek_arena_t *scratch) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  if (gpu->headless) {
    VkFormatProperties props;
    vki->GetPhysicalDeviceFormatProperties(gpu->physical, VK_FORMAT_R8G8B8A8_SRGB, &props);
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if ((props.optimalTilingFeatures & need) != need) {
      EK_LOG(EK_LOG_ERROR, "gpu", "headless: the device can't render to RGBA8 sRGB images");
      return false;
    }
    gpu->surface_format = (VkSurfaceFormatKHR){ VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    gpu->can_read_back = true;
    return true;
  }
  u32 count = 0;
  vki->GetPhysicalDeviceSurfaceFormatsKHR(gpu->physical, gpu->surface, &count, NULL);
  VkSurfaceFormatKHR *formats = EK_PUSH_ARRAY(scratch, VkSurfaceFormatKHR, count);
  vki->GetPhysicalDeviceSurfaceFormatsKHR(gpu->physical, gpu->surface, &count, formats);

  const VkFormat preferred[] = {
    VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
  };
  for (u32 p = 0; p < EK_ARRAY_COUNT(preferred); p++) {
    for (u32 i = 0; i < count; i++) {
      if (formats[i].format == preferred[p] && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
        gpu->surface_format = formats[i];
        return true;
      }
    }
  }
  EK_LOG(EK_LOG_ERROR, "gpu", "the window offers no 8-bit RGBA or BGRA swapchain format");
  return false;
}

// Host-visible, coherent memory for transient data, cached on the CPU side when
// the device offers it. Measured on an RTX 4050 laptop, writing 960 KB of quads
// a frame: 0.16 ms into cached system memory, 0.70 ms into device-local memory
// through the BAR; the GPU reading that much over PCIe doesn't show.
static bool ek_vk_pick_memory(ek_gpu_t *gpu, u32 type_bits, VkMemoryPropertyFlags wanted, u32 *out) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  VkPhysicalDeviceMemoryProperties props;
  vki->GetPhysicalDeviceMemoryProperties(gpu->physical, &props);
  for (u32 i = 0; i < props.memoryTypeCount; i++) {
    if ((type_bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & wanted) == wanted) {
      *out = i;
      return true;
    }
  }
  return false;
}

static bool ek_vk_pick_host_memory(ek_gpu_t *gpu, u32 type_bits, u32 *out) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  VkPhysicalDeviceMemoryProperties props;
  vki->GetPhysicalDeviceMemoryProperties(gpu->physical, &props);
  const VkMemoryPropertyFlags wanted[] = {
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
  };
  for (u32 w = 0; w < EK_ARRAY_COUNT(wanted); w++) {
    for (u32 i = 0; i < props.memoryTypeCount; i++) {
      if ((type_bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & wanted[w]) == wanted[w]) {
        *out = i;
        return true;
      }
    }
  }
  return false;
}

static void ek_vk_free_deferred(ek_gpu_t *gpu, u64 age);

// The memory of a buffer or a texture. Where there is none, what was destroyed and waits for its frames goes first.
// counter: gpu->memory.buffers or .textures.
static VkDeviceMemory ek_vk_allocate(ek_gpu_t *gpu, const VkMemoryRequirements *req, u64 *counter) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  u32 type = 0;
  if (!ek_vk_pick_memory(gpu, req->memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &type) &&
      !ek_vk_pick_memory(gpu, req->memoryTypeBits, 0, &type)) {
    return VK_NULL_HANDLE;
  }
  VkMemoryAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req->size,
                                 .memoryTypeIndex = type };
  for (u32 tries = 0; tries < 2; tries++) {
    bool room = !gpu->most || gpu->memory.buffers + gpu->memory.textures + req->size <= gpu->most;
    if (room && vk->AllocateMemory(gpu->device, &alloc, NULL, &memory) == VK_SUCCESS) {
      *counter += req->size;
      gpu->memory.peak = EK_MAX(gpu->memory.peak, gpu->memory.buffers + gpu->memory.textures + gpu->memory.uploads);
      return memory;
    }
    if (!gpu->deferred_count || gpu->in_frame) break; // the frame being recorded may use them yet
    EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));
    ek_vk_free_deferred(gpu, 0);
  }
  gpu->memory.refused++;
  return VK_NULL_HANDLE;
}

// A storage (and index) buffer in device memory (any memory if none is
// device-local); before it returns it is zero-filled, or starts with a copy of
// `from` (the rest is undefined).
static void ek_vk_upload_end(ek_gpu_t *gpu);
static VkCommandBuffer ek_vk_upload_begin(ek_gpu_t *gpu);
static void ek_vk_upload_barrier(const ek_vk_device_fns_t *vk, VkCommandBuffer cb, bool before);
static bool ek_vk_buffer_make(ek_gpu_t *gpu, u64 size, const ek_vk_buffer_t *from, ek_vk_buffer_t *out) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  *out = (ek_vk_buffer_t){0};
  VkBufferCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .size = size,
    .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
             VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, // reads copy out of it
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
  };
  if (vk->CreateBuffer(gpu->device, &info, NULL, &out->buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  vk->GetBufferMemoryRequirements(gpu->device, out->buffer, &req);
  out->memory = ek_vk_allocate(gpu, &req, &gpu->memory.buffers);
  if (!out->memory || vk->BindBufferMemory(gpu->device, out->buffer, out->memory, 0) != VK_SUCCESS) {
    if (out->memory) gpu->memory.buffers -= req.size;
    vk->DestroyBuffer(gpu->device, out->buffer, NULL);
    vk->FreeMemory(gpu->device, out->memory, NULL);
    *out = (ek_vk_buffer_t){0};
    return false;
  }
  out->size = size;
  out->bytes = req.size;
  VkCommandBuffer cb = ek_vk_upload_begin(gpu);
  if (from) {
    ek_vk_upload_barrier(vk, cb, true); // what frames before uploaded to it
    VkBufferCopy region = { .size = from->size };
    vk->CmdCopyBuffer(cb, from->buffer, out->buffer, 1, &region);
  } else {
    vk->CmdFillBuffer(cb, out->buffer, 0, VK_WHOLE_SIZE, 0);
  }
  ek_vk_upload_end(gpu);
  return true;
}

// Bindless textures: a set of two update-after-bind arrays, partly bound (places not written or freed are never
// read), as set 3 of a pipeline layout whose sets 0 to 2 are the bound pipelines'. Shokado's numbering: textures at
// binding 0, samplers at binding 2 (comparison samplers too: a sampler's place is its handle's index, so they never
// collide); binding 1 would be storage images, which we don't have.
static bool ek_vk_create_bindless(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  VkDescriptorSetLayoutBinding bindings[2] = {
    { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = EK_GPU_BINDLESS_TEXTURES,
      .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT },
    { .binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = EK_GPU_BINDLESS_SAMPLERS,
      .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT },
  };
  VkDescriptorBindingFlags bflags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                    VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
  VkDescriptorBindingFlags flags[2] = { bflags, bflags };
  VkDescriptorSetLayoutBindingFlagsCreateInfo flag_info = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, .bindingCount = 2, .pBindingFlags = flags,
  };
  VkDescriptorSetLayoutCreateInfo layout_info = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &flag_info,
    .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, .bindingCount = 2, .pBindings = bindings,
  };
  if (vk->CreateDescriptorSetLayout(gpu->device, &layout_info, NULL, &gpu->bindless_layout) != VK_SUCCESS) return false;
  VkDescriptorSetLayout layouts[4] = { gpu->set_layout, gpu->texture_layout, gpu->sampler_layout, gpu->bindless_layout };
  VkPipelineLayoutCreateInfo pipeline_info = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 4, .pSetLayouts = layouts,
  };
  if (vk->CreatePipelineLayout(gpu->device, &pipeline_info, NULL, &gpu->bindless_pipeline_layout) != VK_SUCCESS) return false;
  VkDescriptorPoolSize sizes[2] = {
    { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, EK_GPU_BINDLESS_TEXTURES },
    { VK_DESCRIPTOR_TYPE_SAMPLER, EK_GPU_BINDLESS_SAMPLERS },
  };
  VkDescriptorPoolCreateInfo pool_info = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
    .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = sizes,
  };
  if (vk->CreateDescriptorPool(gpu->device, &pool_info, NULL, &gpu->bindless_pool) != VK_SUCCESS) return false;
  VkDescriptorSetAllocateInfo alloc = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = gpu->bindless_pool,
    .descriptorSetCount = 1, .pSetLayouts = &gpu->bindless_layout,
  };
  if (vk->AllocateDescriptorSets(gpu->device, &alloc, &gpu->bindless_set) != VK_SUCCESS) return false;
  // Places handed out lowest first.
  gpu->bindless_free_count = EK_GPU_BINDLESS_TEXTURES;
  for (u32 i = 0; i < EK_GPU_BINDLESS_TEXTURES; i++) gpu->bindless_free[i] = (u16)(EK_GPU_BINDLESS_TEXTURES - 1u - i);
  return true;
}

// A texture's place in the bindless array, written with its view (0: none taken).
static u32 ek_vk_bindless_add(ek_gpu_t *gpu, VkImageView view) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (!gpu->bindless || !gpu->bindless_free_count) return 0;
  u32 place = gpu->bindless_free[--gpu->bindless_free_count];
  VkDescriptorImageInfo image = { .imageView = view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
  VkWriteDescriptorSet write = {
    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = gpu->bindless_set, .dstBinding = 0, .dstArrayElement = place,
    .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &image,
  };
  vk->UpdateDescriptorSets(gpu->device, 1, &write, 0, NULL);
  return place + 1u;
}

// The per-draw binding convention (ek_gpu.h): set 0 holds a dynamic uniform
// buffer and a dynamic storage buffer, both over the frame slot's transient
// buffer. The buffer has EK_GPU_STORAGE_RANGE of slack past its capacity, so
// a storage binding at any allocation's offset stays inside it.
static bool ek_vk_create_bindings(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  // Set 0: the uniform and storage bindings over transient memory, the whole of it, the global buffers, then the
  // bound buffers; every stage sees them (compute too).
  VkDescriptorSetLayoutBinding bindings[EK_VK_SET0_BINDINGS];
  for (u32 i = 0; i < EK_VK_SET0_BINDINGS; i++) {
    bindings[i] = (VkDescriptorSetLayoutBinding){
      .binding = i,
      .descriptorType = i == 0   ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC
                        : i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC
                                 : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .descriptorCount = 1,
      .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
    };
  }
  VkDescriptorSetLayoutCreateInfo set_info = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
    .bindingCount = (u32)EK_ARRAY_COUNT(bindings),
    .pBindings = bindings,
  };
  if (vk->CreateDescriptorSetLayout(gpu->device, &set_info, NULL, &gpu->set_layout) != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create the descriptor set layout");
    return false;
  }
  // Set 1: 8 sampled images, the depth texture (binding 8) and the raw ones; set 2: the 8 samplers and the comparison
  // sampler.
  VkDescriptorSetLayoutBinding texture_bindings[EK_VK_TEXTURE_BINDINGS], sampler_bindings[EK_VK_SAMPLER_BINDINGS];
  for (u32 i = 0; i < EK_VK_TEXTURE_BINDINGS; i++) {
    texture_bindings[i] = (VkDescriptorSetLayoutBinding){
      .binding = i, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
  }
  for (u32 i = 0; i < EK_VK_SAMPLER_BINDINGS; i++) {
    sampler_bindings[i] = (VkDescriptorSetLayoutBinding){
      .binding = i, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
  }
  VkDescriptorSetLayoutCreateInfo texture_info = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
    .bindingCount = EK_VK_TEXTURE_BINDINGS,
    .pBindings = texture_bindings,
  };
  VkDescriptorSetLayoutCreateInfo sampler_info = texture_info;
  sampler_info.bindingCount = EK_VK_SAMPLER_BINDINGS;
  sampler_info.pBindings = sampler_bindings;
  if (vk->CreateDescriptorSetLayout(gpu->device, &texture_info, NULL, &gpu->texture_layout) != VK_SUCCESS ||
      vk->CreateDescriptorSetLayout(gpu->device, &sampler_info, NULL, &gpu->sampler_layout) != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create the texture and sampler descriptor set layouts");
    return false;
  }
  VkDescriptorSetLayout layouts[3] = { gpu->set_layout, gpu->texture_layout, gpu->sampler_layout };
  VkPipelineLayoutCreateInfo layout_info = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
    .setLayoutCount = 3,
    .pSetLayouts = layouts,
  };
  if (vk->CreatePipelineLayout(gpu->device, &layout_info, NULL, &gpu->pipeline_layout) != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create the pipeline layout");
    return false;
  }
  if (gpu->bindless && !ek_vk_create_bindless(gpu)) {
    EK_LOG(EK_LOG_WARN, "gpu", "bindless textures could not be set up: textures bind 8 at a time");
    gpu->bindless = false;
  }
  VkDescriptorPoolSize sizes[] = {
    { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, EK_VK_FRAMES_IN_FLIGHT },
    { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, EK_VK_FRAMES_IN_FLIGHT },
    { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (1u + EK_GPU_GLOBAL_BUFFERS + EK_GPU_BOUND_BUFFERS) * EK_VK_FRAMES_IN_FLIGHT },
  };
  VkDescriptorPoolCreateInfo pool_info = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
    .maxSets = EK_VK_FRAMES_IN_FLIGHT,
    .poolSizeCount = (u32)EK_ARRAY_COUNT(sizes),
    .pPoolSizes = sizes,
  };
  if (vk->CreateDescriptorPool(gpu->device, &pool_info, NULL, &gpu->descriptor_pool) != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create the descriptor pool");
    return false;
  }

  if (!ek_vk_buffer_make(gpu, EK_VK_EMPTY_BUFFER, NULL, &gpu->empty)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create the empty global buffer");
    return false;
  }
  VkDeviceSize size = EK_GPU_TRANSIENT_BYTES + EK_GPU_STORAGE_RANGE;
  for (u32 i = 0; i < gpu->frame_slots; i++) {
    ek_vk_frame_t *f = &gpu->frames[i];
    VkBufferCreateInfo buffer_info = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = size,
      .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT, // in-frame uploads copy out of it
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vk->CreateBuffer(gpu->device, &buffer_info, NULL, &f->transient) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not create frame {} transient buffer", sp_fmt_uint(i));
      return false;
    }
    VkMemoryRequirements req;
    vk->GetBufferMemoryRequirements(gpu->device, f->transient, &req);
    u32 type = 0;
    if (!ek_vk_pick_host_memory(gpu, req.memoryTypeBits, &type)) {
      EK_LOG(EK_LOG_ERROR, "gpu", "no host-visible coherent memory for transient buffers");
      return false;
    }
    VkMemoryAllocateInfo alloc = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = type,
    };
    void *mapped = NULL;
    if (vk->AllocateMemory(gpu->device, &alloc, NULL, &f->transient_memory) != VK_SUCCESS ||
        vk->BindBufferMemory(gpu->device, f->transient, f->transient_memory, 0) != VK_SUCCESS ||
        vk->MapMemory(gpu->device, f->transient_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not allocate frame {} transient memory", sp_fmt_uint(i));
      return false;
    }
    f->cmd.transient_data = mapped;
    gpu->memory.uploads += req.size;
    f->frame_buffer = f->transient;
    if (gpu->frame_twins) {
      buffer_info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                          VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      u32 families[2] = { gpu->queue_family, gpu->copy_family };
      if (gpu->copy_queue) { // no ownership to hand over every frame
        buffer_info.sharingMode = VK_SHARING_MODE_CONCURRENT;
        buffer_info.queueFamilyIndexCount = 2;
        buffer_info.pQueueFamilyIndices = families;
      }
      VkBuffer twin = VK_NULL_HANDLE;
      if (vk->CreateBuffer(gpu->device, &buffer_info, NULL, &twin) == VK_SUCCESS) {
        vk->GetBufferMemoryRequirements(gpu->device, twin, &req);
        alloc.allocationSize = req.size;
        bool ok = ek_vk_pick_memory(gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &alloc.memoryTypeIndex) &&
                  vk->AllocateMemory(gpu->device, &alloc, NULL, &f->frame_memory) == VK_SUCCESS &&
                  vk->BindBufferMemory(gpu->device, twin, f->frame_memory, 0) == VK_SUCCESS;
        if (ok) {
          f->frame_buffer = twin;
          gpu->memory.uploads += req.size;
        } else { // no room for it: shaders read system memory
          EK_LOG(EK_LOG_WARN, "gpu", "no device memory for frame {}'s data: many sprites will draw slowly", sp_fmt_uint(i));
          vk->DestroyBuffer(gpu->device, twin, NULL);
          vk->FreeMemory(gpu->device, f->frame_memory, NULL);
          f->frame_memory = VK_NULL_HANDLE;
        }
      }
    }

    VkDescriptorPoolSize texture_sizes[] = {
      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, EK_VK_TEXTURE_SETS * EK_VK_TEXTURE_BINDINGS },
      { VK_DESCRIPTOR_TYPE_SAMPLER, EK_VK_TEXTURE_SETS * EK_VK_SAMPLER_BINDINGS },
    };
    VkDescriptorPoolCreateInfo texture_pool_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = EK_VK_TEXTURE_SETS * 2u,
      .poolSizeCount = (u32)EK_ARRAY_COUNT(texture_sizes),
      .pPoolSizes = texture_sizes,
    };
    if (vk->CreateDescriptorPool(gpu->device, &texture_pool_info, NULL, &f->cmd.texture_sets) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not create frame {} texture descriptor pool", sp_fmt_uint(i));
      return false;
    }
    VkDescriptorPoolSize buffer_sizes[] = {
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, EK_VK_BUFFER_SETS },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, EK_VK_BUFFER_SETS },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, EK_VK_BUFFER_SETS * (1u + EK_GPU_GLOBAL_BUFFERS + EK_GPU_BOUND_BUFFERS) },
    };
    VkDescriptorPoolCreateInfo buffer_pool_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = EK_VK_BUFFER_SETS,
      .poolSizeCount = (u32)EK_ARRAY_COUNT(buffer_sizes),
      .pPoolSizes = buffer_sizes,
    };
    if (vk->CreateDescriptorPool(gpu->device, &buffer_pool_info, NULL, &f->cmd.buffer_sets) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not create frame {} buffer descriptor pool", sp_fmt_uint(i));
      return false;
    }

    VkDescriptorSetAllocateInfo set_alloc = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = gpu->descriptor_pool,
      .descriptorSetCount = 1,
      .pSetLayouts = &gpu->set_layout,
    };
    if (vk->AllocateDescriptorSets(gpu->device, &set_alloc, &f->cmd.set) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not allocate frame {} descriptor set", sp_fmt_uint(i));
      return false;
    }
    VkDescriptorBufferInfo uniform = { f->frame_buffer, 0, EK_GPU_UNIFORM_RANGE };
    VkDescriptorBufferInfo storage = { f->frame_buffer, 0, EK_GPU_STORAGE_RANGE };
    VkDescriptorBufferInfo frame = { f->frame_buffer, 0, EK_GPU_TRANSIENT_BYTES };
    VkDescriptorBufferInfo global = { gpu->empty.buffer, 0, VK_WHOLE_SIZE };
    for (u32 g = 0; g < EK_GPU_GLOBAL_BUFFERS; g++) f->global[g] = gpu->empty.buffer;
    VkWriteDescriptorSet writes[] = {
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 3, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &global },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 4, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &global },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 2, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &frame },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &uniform },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 1, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, .pBufferInfo = &storage },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 5, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &global },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 6, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &global },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 7, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &global },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set, .dstBinding = 8, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &global },
    };
    _Static_assert(EK_GPU_BOUND_BUFFERS == 4u, "bindings 5 to 8 above");
    vk->UpdateDescriptorSets(gpu->device, (u32)EK_ARRAY_COUNT(writes), writes, 0, NULL);
  }
  return true;
}

static bool ek_vk_create_frames(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  u32 type = 0;
  VkPhysicalDeviceMemoryProperties memory;
  gpu->vki.GetPhysicalDeviceMemoryProperties(gpu->physical, &memory);
  gpu->frame_twins = ek_vk_pick_host_memory(gpu, ~0u, &type) &&
                     !(memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  gpu->frame_slots = gpu->frame_twins ? 3u : 2u;
  for (u32 i = 0; i < gpu->frame_slots; i++) {
    ek_vk_frame_t *f = &gpu->frames[i];
    VkCommandPoolCreateInfo pool_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, // reset whole every frame
      .queueFamilyIndex = gpu->queue_family,
    };
    VkSemaphoreCreateInfo sem_info = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkFenceCreateInfo fence_info = {
      .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
      .flags = VK_FENCE_CREATE_SIGNALED_BIT, // the first wait returns at once
    };
    if (vk->CreateCommandPool(gpu->device, &pool_info, NULL, &f->pool) != VK_SUCCESS ||
        vk->CreateSemaphore(gpu->device, &sem_info, NULL, &f->image_acquired) != VK_SUCCESS ||
        vk->CreateFence(gpu->device, &fence_info, NULL, &f->done) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not create frame {} resources", sp_fmt_uint(i));
      return false;
    }
    VkCommandBufferAllocateInfo cb_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = f->pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
    };
    bool ok = vk->AllocateCommandBuffers(gpu->device, &cb_info, &f->cmd.cb) == VK_SUCCESS;
    if (gpu->copy_queue) {
      pool_info.queueFamilyIndex = gpu->copy_family;
      ok = ok && vk->CreateCommandPool(gpu->device, &pool_info, NULL, &f->copy_pool) == VK_SUCCESS &&
           vk->CreateSemaphore(gpu->device, &sem_info, NULL, &f->copied) == VK_SUCCESS;
      cb_info.commandPool = f->copy_pool;
    }
    if (!ok || vk->AllocateCommandBuffers(gpu->device, &cb_info, &f->copy_cb) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "could not allocate frame {} command buffer", sp_fmt_uint(i));
      return false;
    }
    f->cmd.gpu = gpu;
  }
  if (gpu->timestamp_bits) { // GPU frame time; without it ek_gpu_frame_time says 0
    VkPhysicalDeviceProperties props;
    gpu->vki.GetPhysicalDeviceProperties(gpu->physical, &props);
    VkQueryPoolCreateInfo query_info = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                         .queryCount = EK_VK_TIMESTAMPS * EK_VK_FRAMES_IN_FLIGHT };
    if (props.limits.timestampPeriod > 0.0f && vk->CreateQueryPool(gpu->device, &query_info, NULL, &gpu->timestamps) == VK_SUCCESS) {
      gpu->timestamp_period = props.limits.timestampPeriod;
    } else {
      gpu->timestamps = VK_NULL_HANDLE;
    }
    query_info.queryCount = 2u * EK_VK_FRAMES_IN_FLIGHT;
    bool whole = (gpu->copy_queue ? gpu->copy_timestamp_bits : gpu->timestamp_bits) == 64u; // two ticks subtract
    if (gpu->timestamps && whole &&
        vk->CreateQueryPool(gpu->device, &query_info, NULL, &gpu->copy_times) != VK_SUCCESS) {
      gpu->copy_times = VK_NULL_HANDLE;
    }
  }

  VkCommandPoolCreateInfo upload_pool_info = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
    .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
    .queueFamilyIndex = gpu->queue_family,
  };
  VkFenceCreateInfo upload_fence_info = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
  if (vk->CreateCommandPool(gpu->device, &upload_pool_info, NULL, &gpu->upload_pool) != VK_SUCCESS ||
      vk->CreateFence(gpu->device, &upload_fence_info, NULL, &gpu->upload_fence) != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create the upload command pool");
    return false;
  }
  VkCommandBufferAllocateInfo upload_cb_info = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .commandPool = gpu->upload_pool,
    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
    .commandBufferCount = 1,
  };
  if (vk->AllocateCommandBuffers(gpu->device, &upload_cb_info, &gpu->upload_cb) != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not allocate the upload command buffer");
    return false;
  }

  return ek_vk_create_bindings(gpu);
}

struct ek_gpu_loader {
  ek_vk_loader_t vk;
};

ek_gpu_loader_t *ek_gpu_loader_open(ek_arena_t *arena) {
#if defined(EK_PLATFORM_WIN32)
  static const c8 *const names[] = { "vulkan-1.dll" };
#else
  static const c8 *const names[] = { "libvulkan.so.1", "libvulkan.so" };
#endif
  void *library = NULL;
  for (u32 i = 0; i < EK_ARRAY_COUNT(names) && !library; i++) library = ek_platform_library_open(names[i]);
  PFN_vkGetInstanceProcAddr get = library ? (PFN_vkGetInstanceProcAddr)ek_platform_library_symbol(library, "vkGetInstanceProcAddr") : NULL;
  if (!get) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not load the Vulkan loader ({})", sp_fmt_cstr(names[0]));
    if (library) ek_platform_library_close(library);
    return NULL;
  }
  ek_gpu_loader_t *loader = EK_PUSH(arena, ek_gpu_loader_t);
  loader->vk.library = library;
  ek_vk_load_loader(&loader->vk, get);
  return loader;
}

void ek_gpu_loader_close(ek_gpu_loader_t *loader) {
  if (loader && loader->vk.library) ek_platform_library_close(loader->vk.library);
  if (loader) *loader = (ek_gpu_loader_t){0};
}

u32 ek_gpu_window_kinds(const ek_gpu_loader_t *loader, ek_arena_t *scratch) {
  if (!loader) return 0;
  const ek_vk_loader_t *vkl = &loader->vk;
  u32 count = 0;
  if (vkl->EnumerateInstanceExtensionProperties(NULL, &count, NULL) != VK_SUCCESS || !count) return 0;
  ek_temp_t temp = ek_temp_begin(scratch);
  VkExtensionProperties *exts = EK_PUSH_ARRAY(scratch, VkExtensionProperties, count);
  u32 kinds = 0;
  if (vkl->EnumerateInstanceExtensionProperties(NULL, &count, exts) == VK_SUCCESS) {
    const ek_native_window_kind_t all[] = { EK_NATIVE_WINDOW_X11, EK_NATIVE_WINDOW_WAYLAND, EK_NATIVE_WINDOW_WIN32 };
    for (u32 i = 0; i < EK_ARRAY_COUNT(all); i++) {
      const c8 *name = ek_vk_surface_extension(all[i]);
      if (name && ek_vk_has_extension(exts, count, name)) kinds |= 1u << all[i];
    }
#if defined(EK_WSI_WAYLAND)
    if (!(kinds & (1u << EK_NATIVE_WINDOW_WAYLAND))) {
      EK_LOG(EK_LOG_DEBUG, "gpu", "no VK_KHR_wayland_surface: a Vulkan layer may hide it (RenderDoc's does)");
    }
#endif
  }
  ek_temp_end(temp);
  return kinds;
}

ek_gpu_t *ek_gpu_init(ek_arena_t *arena, ek_arena_t *scratch, const ek_gpu_desc_t *desc) {
  if (!desc->headless && !ek_vk_surface_extension(desc->window.kind)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "the Vulkan backend can't draw to this kind of window ({})",
           sp_fmt_int(desc->window.kind));
    return NULL;
  }

  if (!desc->loader) return NULL; // ek_gpu_loader_open said why
  const ek_vk_loader_t *vkl = &desc->loader->vk;
  u32 version = VK_API_VERSION_1_0;
  if (vkl->EnumerateInstanceVersion) vkl->EnumerateInstanceVersion(&version);
  if (version < VK_API_VERSION_1_3) {
    EK_LOG(EK_LOG_ERROR, "gpu", "Vulkan 1.3 needed, the loader has {}.{}",
           sp_fmt_uint(VK_API_VERSION_MAJOR(version)), sp_fmt_uint(VK_API_VERSION_MINOR(version)));
    return NULL;
  }

  ek_temp_t undo = ek_temp_begin(arena);
  ek_gpu_t *gpu = EK_PUSH(arena, ek_gpu_t);
  gpu->vkl = *vkl;
  gpu->transparent = desc->transparent && !desc->headless;
  gpu->headless = desc->headless;
  gpu->no_pacing = desc->no_pacing;
  gpu->shader_stats = desc->shader_stats; // wanted: ek_vk_create_device keeps it where the device has it
  gpu->most = desc->most;
  gpu->bindless = !desc->no_bindless; // wanted: ek_vk_create_device keeps it where the device has what it takes
  gpu->present = desc->present;
  gpu->present_mode = VK_PRESENT_MODE_MAX_ENUM_KHR; // none yet: the first swapchain logs its mode
  ek_pool_init(&gpu->shader_pool, arena, EK_VK_MAX_SHADERS);
  gpu->shaders = EK_PUSH_ARRAY(arena, ek_vk_shader_t, EK_VK_MAX_SHADERS);
  ek_pool_init(&gpu->pipeline_pool, arena, EK_VK_MAX_PIPELINES);
  gpu->pipelines = EK_PUSH_ARRAY(arena, ek_vk_pipeline_t, EK_VK_MAX_PIPELINES);
  ek_pool_init(&gpu->texture_pool, arena, EK_VK_MAX_TEXTURES);
  gpu->textures = EK_PUSH_ARRAY(arena, ek_vk_texture_t, EK_VK_MAX_TEXTURES);
  ek_pool_init(&gpu->sampler_pool, arena, EK_VK_MAX_SAMPLERS);
  gpu->samplers = EK_PUSH_ARRAY(arena, ek_vk_sampler_t, EK_VK_MAX_SAMPLERS);
  ek_pool_init(&gpu->buffer_pool, arena, EK_VK_MAX_BUFFERS);
  gpu->buffers = EK_PUSH_ARRAY(arena, ek_vk_buffer_t, EK_VK_MAX_BUFFERS);

  ek_temp_t temp = ek_temp_begin(scratch);
  bool ok = ek_vk_create_instance(gpu, scratch, desc) &&
            (desc->headless || ek_vk_create_surface(gpu, desc)) &&
            ek_vk_pick_device(gpu, scratch, desc) &&
            ek_vk_create_device(gpu) &&
            ek_vk_pick_surface_format(gpu, scratch) &&
            ek_vk_create_frames(gpu);
  ek_temp_end(temp);

  if (ok) {
    gpu->default_depth = ek_gpu_texture_create(gpu, &(ek_gpu_texture_desc_t){ .width = 1, .height = 1, .format = EK_GPU_FORMAT_DEPTH32_FLOAT });
    gpu->default_compare = ek_gpu_sampler_create(gpu, &(ek_gpu_sampler_desc_t){ .compare = EK_GPU_COMPARE_GREATER_EQUAL });
    ok = gpu->default_depth.v && gpu->default_compare.v;
  }
  if (!ok) {
    ek_gpu_shutdown(gpu);
    ek_temp_end(undo);
    return NULL;
  }
  if (gpu->headless) EK_LOG(EK_LOG_INFO, "gpu", "headless: drawing offscreen, nothing is presented");
  return gpu;
}

// ---------------------------------------------------------------------------
// Swapchain

static void ek_vk_swapchain_release_images(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  for (u32 i = 0; i < gpu->image_count; i++) {
    vk->DestroyImageView(gpu->device, ek_vk_texture(gpu, gpu->images[i])->view, NULL);
    if (gpu->headless) { // ours, not the swapchain's
      vk->DestroyImage(gpu->device, ek_vk_texture(gpu, gpu->images[i])->image, NULL);
      vk->FreeMemory(gpu->device, gpu->offscreen_memory[i], NULL);
      gpu->offscreen_memory[i] = VK_NULL_HANDLE;
    }
    ek_pool_free(&gpu->texture_pool, gpu->images[i].v);
    vk->DestroySemaphore(gpu->device, gpu->render_done[i], NULL);
    gpu->images[i] = (ek_gpu_texture_h){0};
    gpu->render_done[i] = VK_NULL_HANDLE;
  }
  gpu->image_count = 0;
}

// (Re)builds the swapchain for a window of width x height. False while the
// surface has no area; the old swapchain stays until a build succeeds.
static bool ek_vk_swapchain_build(ek_gpu_t *gpu, u32 width, u32 height) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  // shortcut: waits for the whole GPU; switch to retiring the old swapchain
  // per frame (VK_EXT_swapchain_maintenance1) if resizes ever hitch.
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));

  gpu->requested_width = width;
  gpu->requested_height = height;

  VkSurfaceCapabilitiesKHR caps;
  EK_VK_CHECK(vki->GetPhysicalDeviceSurfaceCapabilitiesKHR(gpu->physical, gpu->surface, &caps));

  VkExtent2D extent = caps.currentExtent;
  if (extent.width == UINT32_MAX) { // the surface takes its size from the swapchain (Wayland)
    extent.width = EK_CLAMP(width, caps.minImageExtent.width, caps.maxImageExtent.width);
    extent.height = EK_CLAMP(height, caps.minImageExtent.height, caps.maxImageExtent.height);
  }
  if (extent.width == 0 || extent.height == 0) return false;

  // One more than the minimum, so acquire never waits on the presentation engine.
  u32 min_images = caps.minImageCount + 1;
  if (caps.maxImageCount > 0) min_images = EK_MIN(min_images, caps.maxImageCount);

  // Opaque windows ignore alpha. Transparent ones want it honoured, premultiplied
  // first (what compositors expect); INHERIT leaves it to the window's visual.
  const VkCompositeAlphaFlagBitsKHR opaque_modes[] = {
    VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
    VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
  };
  const VkCompositeAlphaFlagBitsKHR transparent_modes[] = {
    VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
    VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
  };
  const VkCompositeAlphaFlagBitsKHR *alpha_modes = gpu->transparent ? transparent_modes : opaque_modes;
  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  for (u32 i = 0; i < EK_ARRAY_COUNT(opaque_modes); i++) {
    if (caps.supportedCompositeAlpha & (VkCompositeAlphaFlagsKHR)alpha_modes[i]) { // enums are signed on Windows
      alpha = alpha_modes[i];
      break;
    }
  }
  EK_LOG(EK_LOG_DEBUG, "gpu", "composite alpha {} (supported mask {})", sp_fmt_uint(alpha),
         sp_fmt_uint(caps.supportedCompositeAlpha));
  if (gpu->transparent && alpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR && !gpu->warned_alpha) {
    gpu->warned_alpha = true;
    EK_LOG(EK_LOG_WARN, "gpu", "transparent: the driver can only present this window opaque");
  }

  VkSwapchainCreateInfoKHR info = {
    .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
    .surface = gpu->surface,
    .minImageCount = min_images,
    .imageFormat = gpu->surface_format.format,
    .imageColorSpace = gpu->surface_format.colorSpace,
    .imageExtent = extent,
    .imageArrayLayers = 1,
    // Copies out for screenshots, where the surface allows them (nearly all do).
    .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                  (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u),
    .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .preTransform = caps.currentTransform,
    .compositeAlpha = alpha,
    .presentMode = VK_PRESENT_MODE_FIFO_KHR, // chosen below
    .clipped = VK_TRUE,
    .oldSwapchain = gpu->swapchain,
  };
  // The present mode asked for, or the next one down that the surface has.
  VkPresentModeKHR modes[16];
  u32 mode_count = EK_ARRAY_COUNT(modes);
  if (vki->GetPhysicalDeviceSurfacePresentModesKHR(gpu->physical, gpu->surface, &mode_count, modes) < 0) mode_count = 0;
  const VkPresentModeKHR wanted[3][3] = {
    { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_KHR },
    { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_KHR },
    { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR },
  };
  info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  bool found = false;
  for (u32 w = 0; w < 3 && !found; w++) {
    for (u32 m = 0; m < mode_count && !found; m++) {
      if (modes[m] == wanted[gpu->present][w]) {
        info.presentMode = modes[m];
        found = true;
      }
    }
  }
  if (info.presentMode != gpu->present_mode) {
    EK_LOG(EK_LOG_DEBUG, "gpu", "present mode {}", sp_fmt_cstr(info.presentMode == VK_PRESENT_MODE_FIFO_KHR ? "vsync"
                                 : info.presentMode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "immediate"));
  }
  gpu->present_mode = info.presentMode;
  gpu->can_read_back = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  EK_VK_CHECK(vk->CreateSwapchainKHR(gpu->device, &info, NULL, &swapchain));

  ek_vk_swapchain_release_images(gpu);
  vk->DestroySwapchainKHR(gpu->device, gpu->swapchain, NULL);
  gpu->swapchain = swapchain;
  gpu->present_last = gpu->present_shown = 0; // ids are the old swapchain's: nothing to wait for on this one

  VkImage images[EK_VK_MAX_SWAPCHAIN_IMAGES];
  u32 count = 0;
  EK_VK_CHECK(vk->GetSwapchainImagesKHR(gpu->device, swapchain, &count, NULL));
  if (count > EK_VK_MAX_SWAPCHAIN_IMAGES) {
    EK_FATAL("gpu", "the swapchain has {} images, at most {} supported", sp_fmt_uint(count),
             sp_fmt_uint(EK_VK_MAX_SWAPCHAIN_IMAGES));
  }
  EK_VK_CHECK(vk->GetSwapchainImagesKHR(gpu->device, swapchain, &count, images));

  for (u32 i = 0; i < count; i++) {
    VkImageViewCreateInfo view_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = images[i],
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = gpu->surface_format.format,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VkImageView view = VK_NULL_HANDLE;
    EK_VK_CHECK(vk->CreateImageView(gpu->device, &view_info, NULL, &view));
    VkSemaphoreCreateInfo sem_info = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    EK_VK_CHECK(vk->CreateSemaphore(gpu->device, &sem_info, NULL, &gpu->render_done[i]));

    u32 handle = ek_pool_alloc(&gpu->texture_pool);
    if (!handle) EK_FATAL("gpu", "texture pool full");
    gpu->textures[ek_handle_index(handle)] = (ek_vk_texture_t){
      .image = images[i],
      .view = view,
      .extent = extent,
      .layout = VK_IMAGE_LAYOUT_UNDEFINED,
      .swapchain = true,
    };
    gpu->images[i] = (ek_gpu_texture_h){ handle };
    gpu->image_count = i + 1;
  }

  gpu->swapchain_dirty = false;
  EK_LOG(EK_LOG_DEBUG, "gpu", "swapchain {}x{}, {} images", sp_fmt_uint(extent.width), sp_fmt_uint(extent.height),
         sp_fmt_uint(count));
  return true;
}

// Headless: one offscreen image per frame slot, sized width x height.
static bool ek_vk_offscreen_build(ek_gpu_t *gpu, u32 width, u32 height) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));
  ek_vk_swapchain_release_images(gpu);
  gpu->requested_width = width;
  gpu->requested_height = height;
  VkExtent2D extent = { width, height };
  for (u32 i = 0; i < gpu->frame_slots; i++) {
    VkImageCreateInfo image_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = gpu->surface_format.format,
      .extent = { width, height, 1 },
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage image = VK_NULL_HANDLE;
    if (vk->CreateImage(gpu->device, &image_info, NULL, &image) != VK_SUCCESS) {
      EK_LOG(EK_LOG_ERROR, "gpu", "headless: could not create a {}x{} image", sp_fmt_uint(width), sp_fmt_uint(height));
      return false;
    }
    VkMemoryRequirements req;
    vk->GetImageMemoryRequirements(gpu->device, image, &req);
    u32 type = 0;
    VkMemoryAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size };
    if (!ek_vk_pick_memory(gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &type) &&
        !ek_vk_pick_memory(gpu, req.memoryTypeBits, 0, &type)) {
      vk->DestroyImage(gpu->device, image, NULL);
      EK_LOG(EK_LOG_ERROR, "gpu", "headless: no memory type for the offscreen image");
      return false;
    }
    alloc.memoryTypeIndex = type;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (vk->AllocateMemory(gpu->device, &alloc, NULL, &memory) != VK_SUCCESS ||
        vk->BindImageMemory(gpu->device, image, memory, 0) != VK_SUCCESS) {
      vk->FreeMemory(gpu->device, memory, NULL);
      vk->DestroyImage(gpu->device, image, NULL);
      EK_LOG(EK_LOG_ERROR, "gpu", "headless: out of memory for a {}x{} image", sp_fmt_uint(width), sp_fmt_uint(height));
      return false;
    }
    VkImageViewCreateInfo view_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = gpu->surface_format.format,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VkImageView view = VK_NULL_HANDLE;
    EK_VK_CHECK(vk->CreateImageView(gpu->device, &view_info, NULL, &view));
    u32 handle = ek_pool_alloc(&gpu->texture_pool);
    if (!handle) EK_FATAL("gpu", "texture pool full");
    gpu->textures[ek_handle_index(handle)] = (ek_vk_texture_t){
      .image = image,
      .view = view,
      .extent = extent,
      .layout = VK_IMAGE_LAYOUT_UNDEFINED,
      .swapchain = true,
    };
    gpu->images[i] = (ek_gpu_texture_h){ handle };
    gpu->offscreen_memory[i] = memory;
    gpu->image_count = i + 1;
  }
  EK_LOG(EK_LOG_DEBUG, "gpu", "headless: offscreen images {}x{}", sp_fmt_uint(width), sp_fmt_uint(height));
  return true;
}

void ek_gpu_shutdown(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  if (gpu->device) {
    vk->DeviceWaitIdle(gpu->device);
    ek_vk_swapchain_release_images(gpu);
    if (gpu->swapchain) vk->DestroySwapchainKHR(gpu->device, gpu->swapchain, NULL); // not loaded when headless
    for (u32 i = 0; i < gpu->frame_slots; i++) {
      ek_vk_frame_t *f = &gpu->frames[i];
      vk->DestroyFence(gpu->device, f->done, NULL);
      vk->DestroySemaphore(gpu->device, f->image_acquired, NULL);
      vk->DestroyCommandPool(gpu->device, f->pool, NULL); // frees its command buffer
      vk->DestroyCommandPool(gpu->device, f->copy_pool, NULL);
      vk->DestroySemaphore(gpu->device, f->copied, NULL);
      if (f->frame_buffer != f->transient) vk->DestroyBuffer(gpu->device, f->frame_buffer, NULL);
      vk->FreeMemory(gpu->device, f->frame_memory, NULL);
      vk->DestroyBuffer(gpu->device, f->transient, NULL);
      vk->FreeMemory(gpu->device, f->transient_memory, NULL); // unmaps it
    }
    if (gpu->timestamps) vk->DestroyQueryPool(gpu->device, gpu->timestamps, NULL);
    if (gpu->copy_times) vk->DestroyQueryPool(gpu->device, gpu->copy_times, NULL);
    vk->DestroyBuffer(gpu->device, gpu->readback, NULL);
    vk->FreeMemory(gpu->device, gpu->readback_memory, NULL);
    for (u32 i = 0; i < 4u; i++) {
      vk->DestroyBuffer(gpu->device, gpu->rb[i].buffer, NULL);
      vk->FreeMemory(gpu->device, gpu->rb[i].memory, NULL);
    }
    for (u32 i = 0; i < EK_GPU_READS; i++) {
      vk->DestroyBuffer(gpu->device, gpu->reads[i].buffer, NULL);
      vk->FreeMemory(gpu->device, gpu->reads[i].memory, NULL);
    }
    for (u32 i = 0; i < gpu->deferred_count; i++) {
      vk->DestroyImageView(gpu->device, gpu->deferred[i].view, NULL);
      vk->DestroyImage(gpu->device, gpu->deferred[i].image, NULL);
      vk->DestroyBuffer(gpu->device, gpu->deferred[i].buffer, NULL);
      vk->FreeMemory(gpu->device, gpu->deferred[i].memory, NULL);
    }
    for (u32 i = 0; gpu->buffers && i < EK_VK_MAX_BUFFERS; i++) { // buffers the caller didn't destroy
      vk->DestroyBuffer(gpu->device, gpu->buffers[i].buffer, NULL);
      vk->FreeMemory(gpu->device, gpu->buffers[i].memory, NULL);
    }
    vk->DestroyBuffer(gpu->device, gpu->empty.buffer, NULL);
    vk->FreeMemory(gpu->device, gpu->empty.memory, NULL);
    gpu->deferred_count = 0;
    for (u32 i = 0; gpu->textures && i < EK_VK_MAX_TEXTURES; i++) { // user textures the game didn't destroy
      ek_vk_texture_t *t = &gpu->textures[i];
      if (t->image && !t->swapchain && t->memory) {
        vk->DestroyImageView(gpu->device, t->view, NULL);
        vk->DestroyImage(gpu->device, t->image, NULL);
        vk->FreeMemory(gpu->device, t->memory, NULL);
        *t = (ek_vk_texture_t){0};
      }
    }
    for (u32 i = 0; gpu->samplers && i < EK_VK_MAX_SAMPLERS; i++) vk->DestroySampler(gpu->device, gpu->samplers[i].sampler, NULL);
    vk->DestroyBuffer(gpu->device, gpu->staging, NULL);
    vk->FreeMemory(gpu->device, gpu->staging_memory, NULL);
    vk->DestroyFence(gpu->device, gpu->upload_fence, NULL);
    vk->DestroyCommandPool(gpu->device, gpu->upload_pool, NULL);
    for (u32 i = 0; i < gpu->frame_slots; i++) {
      vk->DestroyDescriptorPool(gpu->device, gpu->frames[i].cmd.texture_sets, NULL);
      vk->DestroyDescriptorPool(gpu->device, gpu->frames[i].cmd.buffer_sets, NULL);
    }
    vk->DestroyDescriptorSetLayout(gpu->device, gpu->texture_layout, NULL);
    vk->DestroyDescriptorSetLayout(gpu->device, gpu->sampler_layout, NULL);
    vk->DestroyDescriptorPool(gpu->device, gpu->descriptor_pool, NULL); // frees the sets
    vk->DestroyPipelineLayout(gpu->device, gpu->pipeline_layout, NULL);
    vk->DestroyDescriptorPool(gpu->device, gpu->bindless_pool, NULL);
    vk->DestroyPipelineLayout(gpu->device, gpu->bindless_pipeline_layout, NULL);
    vk->DestroyDescriptorSetLayout(gpu->device, gpu->bindless_layout, NULL);
    vk->DestroyDescriptorSetLayout(gpu->device, gpu->set_layout, NULL);
    vk->DestroyDevice(gpu->device, NULL);
  }
  if (gpu->instance) {
    if (gpu->surface) vki->DestroySurfaceKHR(gpu->instance, gpu->surface, NULL);
    if (gpu->messenger) vki->DestroyDebugUtilsMessengerEXT(gpu->instance, gpu->messenger, NULL);
    vki->DestroyInstance(gpu->instance, NULL);
  }
  *gpu = (ek_gpu_t){0};
}

// ---------------------------------------------------------------------------
// Resources

static VkShaderModule ek_vk_shader_module(ek_gpu_t *gpu, sp_mem_slice_t code) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  u32 magic = 0;
  if (code.len >= 4) sp_mem_copy(&magic, code.data, 4);
  if (code.len < 4 || code.len % 4 != 0 || ((uintptr_t)code.data & 3u) != 0 || magic != 0x07230203u) {
    EK_LOG(EK_LOG_ERROR, "gpu", "shader code is not SPIR-V ({} bytes)", sp_fmt_uint(code.len));
    return VK_NULL_HANDLE;
  }
  VkShaderModuleCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
    .codeSize = code.len,
    .pCode = (const u32 *)code.data,
  };
  VkShaderModule module = VK_NULL_HANDLE;
  VkResult r = vk->CreateShaderModule(gpu->device, &info, NULL, &module);
  if (r != VK_SUCCESS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "vkCreateShaderModule failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
    return VK_NULL_HANDLE;
  }
  return module;
}

static u32 ek_vk_pack_u32(sp_mem_slice_t code, u64 at) {
  u32 v = 0;
  sp_mem_copy(&v, code.data + at, 4);
  return v;
}

// A shader pack's entries into s, each checked against the bytes there are.
static bool ek_vk_shader_pack(ek_gpu_t *gpu, sp_mem_slice_t code, ek_vk_shader_t *s) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  u32 count = code.len >= 12 ? ek_vk_pack_u32(code, 8) : 0;
  bool ok = code.len >= 12 && ek_vk_pack_u32(code, 4) == EK_GPU_SHADER_PACK_VERSION && count >= 1 &&
            count <= EK_GPU_SHADER_PACK_MAX_ENTRIES;
  u64 at = 12;
  for (u32 i = 0; ok && i < count; i++) {
    u64 name_len = at + 4 <= code.len ? ek_vk_pack_u32(code, at) : code.len;
    u64 name_at = at + 4, code_at = name_at + ((name_len + 3u) & ~(u64)3u);
    u64 code_len = code_at + 4 <= code.len ? ek_vk_pack_u32(code, code_at) : code.len;
    ok = name_len >= 1 && name_len < EK_VK_MAX_ENTRY_NAME && code_at + 4 <= code.len && code_len <= code.len - code_at - 4;
    if (!ok) break;
    s->modules[i] = ek_vk_shader_module(gpu, (sp_mem_slice_t){ .data = code.data + code_at + 4, .len = code_len });
    s->entries[i] = sp_hash_bytes(code.data + name_at, name_len, 0);
    ok = s->modules[i] != VK_NULL_HANDLE;
    if (ok) s->count = i + 1;
    at = code_at + 4 + code_len;
  }
  if (!ok) {
    EK_LOG(EK_LOG_ERROR, "gpu", "shader pack is damaged ({} bytes)", sp_fmt_uint(code.len));
    for (u32 i = 0; i < s->count; i++) vk->DestroyShaderModule(gpu->device, s->modules[i], NULL);
    *s = (ek_vk_shader_t){0};
  }
  return ok;
}

ek_gpu_shader_h ek_gpu_shader_create(ek_gpu_t *gpu, const ek_gpu_shader_desc_t *desc) {
  sp_mem_slice_t code = desc->code;
  u32 magic = 0;
  if (code.len >= 4) sp_mem_copy(&magic, code.data, 4);
  ek_vk_shader_t s = {0};
  if (magic == EK_GPU_SHADER_PACK_MAGIC) {
    if (((uintptr_t)code.data & 3u) != 0 || !ek_vk_shader_pack(gpu, code, &s)) return (ek_gpu_shader_h){0};
  } else {
    s.modules[0] = ek_vk_shader_module(gpu, code);
    if (s.modules[0] == VK_NULL_HANDLE) return (ek_gpu_shader_h){0};
  }
  u32 handle = ek_pool_alloc(&gpu->shader_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "shader pool full ({} shaders)", sp_fmt_uint(EK_VK_MAX_SHADERS));
    for (u32 i = 0; i < EK_GPU_SHADER_PACK_MAX_ENTRIES; i++) {
      if (s.modules[i]) gpu->vk.DestroyShaderModule(gpu->device, s.modules[i], NULL);
    }
    return (ek_gpu_shader_h){0};
  }
  gpu->shaders[ek_handle_index(handle)] = s;
  return (ek_gpu_shader_h){ handle };
}

// A pipeline keeps what it needs from its shaders, so shaders can go right
// after pipeline creation.
void ek_gpu_shader_destroy(ek_gpu_t *gpu, ek_gpu_shader_h shader) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (!shader.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->shader_pool, shader.v));
  ek_vk_shader_t *s = &gpu->shaders[ek_handle_index(shader.v)];
  for (u32 i = 0; i < EK_GPU_SHADER_PACK_MAX_ENTRIES; i++) {
    if (s->modules[i]) vk->DestroyShaderModule(gpu->device, s->modules[i], NULL);
  }
  *s = (ek_vk_shader_t){0};
  ek_pool_free(&gpu->shader_pool, shader.v);
}

// The module with an entry point: the only one, or the pack's entry of that name.
static VkShaderModule ek_vk_shader_entry(ek_gpu_t *gpu, ek_gpu_shader_h shader, sp_str_t entry) {
  const ek_vk_shader_t *s = &gpu->shaders[ek_handle_index(shader.v)];
  if (s->count == 0) return s->modules[0];
  u64 hash = sp_hash_bytes(entry.data, entry.len, 0);
  for (u32 i = 0; i < s->count; i++) {
    if (s->entries[i] == hash) return s->modules[i];
  }
  return VK_NULL_HANDLE;
}

// Vulkan wants entry names null-terminated.
static bool ek_vk_entry_name(sp_str_t entry, c8 out[EK_VK_MAX_ENTRY_NAME]) {
  if (entry.len == 0 || entry.len >= EK_VK_MAX_ENTRY_NAME) return false;
  sp_mem_copy(out, entry.data, entry.len);
  out[entry.len] = '\0';
  return true;
}

// EK_SHADER_STATS=1: one line per compiled stage with every statistic the driver gives (VK_KHR_pipeline_executable_
// properties), to compare shaders: register counts say how many pixels a GPU keeps in flight.
static void ek_vk_log_shader_stats(ek_gpu_t *gpu, VkPipeline pipeline, const ek_gpu_pipeline_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  VkPipelineInfoKHR info = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, .pipeline = pipeline };
  VkPipelineExecutablePropertiesKHR execs[4];
  u32 exec_count = EK_ARRAY_COUNT(execs);
  for (u32 i = 0; i < exec_count; i++) execs[i] = (VkPipelineExecutablePropertiesKHR){ .sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR };
  if (vk->GetPipelineExecutablePropertiesKHR(gpu->device, &info, &exec_count, execs) < 0) return;
  for (u32 e = 0; e < exec_count; e++) {
    VkPipelineExecutableInfoKHR which = { .sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, .pipeline = pipeline, .executableIndex = e };
    VkPipelineExecutableStatisticKHR stats[24];
    u32 count = EK_ARRAY_COUNT(stats);
    for (u32 i = 0; i < count; i++) stats[i] = (VkPipelineExecutableStatisticKHR){ .sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR };
    if (vk->GetPipelineExecutableStatisticsKHR(gpu->device, &which, &count, stats) < 0) continue;
    for (u32 i = 0; i < count; i++) {
      const VkPipelineExecutableStatisticKHR *st = &stats[i];
      u64 value = st->format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR ? st->value.b32
                : st->format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR  ? (u64)st->value.i64
                : st->format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR ? st->value.u64
                                                                                     : (u64)st->value.f64;
      EK_LOG(EK_LOG_INFO, "gpu", "shader stats {} / {} ({}): {} = {}", sp_fmt_str(desc->vertex.entry),
             sp_fmt_str(desc->fragment.entry), sp_fmt_cstr(execs[e].name), sp_fmt_cstr(st->name), sp_fmt_uint(value));
    }
  }
}

ek_gpu_pipeline_h ek_gpu_pipeline_create(ek_gpu_t *gpu, const ek_gpu_pipeline_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  const ek_gpu_stage_t *stages[2] = { &desc->vertex, &desc->fragment };
  c8 entries[2][EK_VK_MAX_ENTRY_NAME];
  VkPipelineShaderStageCreateInfo stage_infos[2];
  bool has_depth = desc->depth_format != EK_GPU_FORMAT_UNDEFINED;
  if (has_depth && !ek_gpu_format_is_depth(desc->depth_format)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline depth format is not a depth format");
    return (ek_gpu_pipeline_h){0};
  }
  // No fragment shader: depth only.
  u32 stage_count = desc->fragment.shader.v || desc->color_count ? 2u : 1u;
  for (u32 i = 0; i < stage_count; i++) {
    if (!ek_pool_alive(&gpu->shader_pool, stages[i]->shader.v)) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline {} shader is not a live shader", sp_fmt_cstr(i == 0 ? "vertex" : "fragment"));
      return (ek_gpu_pipeline_h){0};
    }
    if (!ek_vk_entry_name(stages[i]->entry, entries[i])) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline entry point name must be 1 to {} bytes", sp_fmt_uint(EK_VK_MAX_ENTRY_NAME - 1));
      return (ek_gpu_pipeline_h){0};
    }
    VkShaderModule module = ek_vk_shader_entry(gpu, stages[i]->shader, stages[i]->entry);
    if (module == VK_NULL_HANDLE) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline {} shader has no entry point {}", sp_fmt_cstr(i == 0 ? "vertex" : "fragment"),
             sp_fmt_str(stages[i]->entry));
      return (ek_gpu_pipeline_h){0};
    }
    stage_infos[i] = (VkPipelineShaderStageCreateInfo){
      .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
      .stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT,
      .module = module,
      .pName = entries[i],
    };
  }

  if ((desc->color_count == 0 && !has_depth) || desc->color_count > EK_GPU_MAX_COLOR_TARGETS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline needs 1 to {} color targets, or 0 and depth", sp_fmt_uint(EK_GPU_MAX_COLOR_TARGETS));
    return (ek_gpu_pipeline_h){0};
  }
  u32 samples = desc->samples ? desc->samples : 1u;
  if (samples != 1 && samples != 4) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline sample count {}: 1 or 4", sp_fmt_uint(samples));
    return (ek_gpu_pipeline_h){0};
  }
  VkFormat color_formats[EK_GPU_MAX_COLOR_TARGETS];
  VkPipelineColorBlendAttachmentState blends[EK_GPU_MAX_COLOR_TARGETS];
  for (u32 i = 0; i < desc->color_count; i++) {
    color_formats[i] = ek_vk_format(desc->color_formats[i]);
    if (color_formats[i] == VK_FORMAT_UNDEFINED) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline color target {} has no format", sp_fmt_uint(i));
      return (ek_gpu_pipeline_h){0};
    }
    blends[i] = (VkPipelineColorBlendAttachmentState){
      .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                        VK_COLOR_COMPONENT_A_BIT,
    };
    if (desc->blend != EK_GPU_BLEND_NONE) {
      // Premultiplied colour throughout; alpha always accumulates coverage.
      VkBlendFactor src = desc->blend == EK_GPU_BLEND_MULTIPLY ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_ONE;
      VkBlendFactor dst = desc->blend == EK_GPU_BLEND_ADDITIVE ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      blends[i].blendEnable = VK_TRUE;
      blends[i].srcColorBlendFactor = src;
      blends[i].dstColorBlendFactor = dst;
      blends[i].colorBlendOp = VK_BLEND_OP_ADD;
      blends[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      blends[i].dstAlphaBlendFactor = desc->blend == EK_GPU_BLEND_ADDITIVE ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      blends[i].alphaBlendOp = VK_BLEND_OP_ADD;
    }
  }

  // No vertex input: shaders fetch their own vertices.
  VkPipelineVertexInputStateCreateInfo vertex_input = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
  VkPipelineInputAssemblyStateCreateInfo input_assembly = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
    .topology = desc->topology == EK_GPU_TOPOLOGY_LINES ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
  };
  VkPipelineViewportStateCreateInfo viewport = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
    .viewportCount = 1,
    .scissorCount = 1,
  };
  VkPipelineRasterizationStateCreateInfo raster = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
    .polygonMode = VK_POLYGON_MODE_FILL,
    .cullMode = desc->cull == EK_GPU_CULL_BACK    ? VK_CULL_MODE_BACK_BIT
                : desc->cull == EK_GPU_CULL_FRONT ? VK_CULL_MODE_FRONT_BIT
                                                  : VK_CULL_MODE_NONE,
    // The flipped viewport (ek_gpu_pass_begin) keeps y-up clip space's winding.
    .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
    .depthBiasEnable = desc->depth_bias != 0.0f || desc->depth_bias_slope != 0.0f,
    .depthBiasConstantFactor = desc->depth_bias,
    .depthBiasSlopeFactor = desc->depth_bias_slope,
    .lineWidth = 1.0f,
  };
  VkPipelineMultisampleStateCreateInfo multisample = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
    .rasterizationSamples = samples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT,
  };
  VkPipelineDepthStencilStateCreateInfo depth = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
    .depthTestEnable = has_depth && (desc->depth_compare != EK_GPU_COMPARE_NONE || desc->depth_write),
    .depthWriteEnable = has_depth && desc->depth_write,
    .depthCompareOp = ek_vk_compare(desc->depth_compare),
  };
  VkPipelineColorBlendStateCreateInfo blend = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
    .attachmentCount = desc->color_count,
    .pAttachments = blends,
  };
  VkDynamicState dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
  VkPipelineDynamicStateCreateInfo dynamic = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
    .dynamicStateCount = (u32)EK_ARRAY_COUNT(dynamic_states),
    .pDynamicStates = dynamic_states,
  };
  VkPipelineRenderingCreateInfo rendering = {
    .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
    .colorAttachmentCount = desc->color_count,
    .pColorAttachmentFormats = color_formats,
    .depthAttachmentFormat = has_depth ? ek_vk_format(desc->depth_format) : VK_FORMAT_UNDEFINED,
  };
  if (desc->bindless && !gpu->bindless) {
    EK_LOG(EK_LOG_WARN, "gpu", "ek_gpu_pipeline_create(.bindless): bindless textures are off on this device; check ek_gpu_bindless()");
  }
  VkGraphicsPipelineCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
    .pNext = &rendering,
    .flags = gpu->shader_stats ? VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR : 0,
    .stageCount = stage_count,
    .pStages = stage_infos,
    .pVertexInputState = &vertex_input,
    .pInputAssemblyState = &input_assembly,
    .pViewportState = &viewport,
    .pRasterizationState = &raster,
    .pMultisampleState = &multisample,
    .pDepthStencilState = &depth,
    .pColorBlendState = &blend,
    .pDynamicState = &dynamic,
    .layout = desc->bindless && gpu->bindless ? gpu->bindless_pipeline_layout : gpu->pipeline_layout,
  };

  u32 handle = ek_pool_alloc(&gpu->pipeline_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline pool full ({} pipelines)", sp_fmt_uint(EK_VK_MAX_PIPELINES));
    return (ek_gpu_pipeline_h){0};
  }
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkResult r = vk->CreateGraphicsPipelines(gpu->device, VK_NULL_HANDLE, 1, &info, NULL, &pipeline);
  if (r != VK_SUCCESS) {
    ek_pool_free(&gpu->pipeline_pool, handle);
    EK_LOG(EK_LOG_ERROR, "gpu", "vkCreateGraphicsPipelines failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
    return (ek_gpu_pipeline_h){0};
  }
  gpu->pipelines[ek_handle_index(handle)] = (ek_vk_pipeline_t){ .pipeline = pipeline };
  if (gpu->shader_stats) ek_vk_log_shader_stats(gpu, pipeline, desc);
  return (ek_gpu_pipeline_h){ handle };
}

static VkPipelineLayout ek_vk_bind_layout(ek_gpu_t *gpu);

ek_gpu_pipeline_h ek_gpu_compute_pipeline_create(ek_gpu_t *gpu, const ek_gpu_compute_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  c8 entry[EK_VK_MAX_ENTRY_NAME];
  if (!ek_pool_alive(&gpu->shader_pool, desc->compute.shader.v)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "compute pipeline shader is not a live shader");
    return (ek_gpu_pipeline_h){0};
  }
  if (!ek_vk_entry_name(desc->compute.entry, entry)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline entry point name must be 1 to {} bytes", sp_fmt_uint(EK_VK_MAX_ENTRY_NAME - 1));
    return (ek_gpu_pipeline_h){0};
  }
  VkShaderModule module = ek_vk_shader_entry(gpu, desc->compute.shader, desc->compute.entry);
  if (module == VK_NULL_HANDLE) {
    EK_LOG(EK_LOG_ERROR, "gpu", "compute shader has no entry point {}", sp_fmt_str(desc->compute.entry));
    return (ek_gpu_pipeline_h){0};
  }
  VkComputePipelineCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
    .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
               .module = module, .pName = entry },
    .layout = ek_vk_bind_layout(gpu), // the layout group 0 is bound through (its sets 0 to 2 are every pipeline's)
  };
  u32 handle = ek_pool_alloc(&gpu->pipeline_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline pool full ({} pipelines)", sp_fmt_uint(EK_VK_MAX_PIPELINES));
    return (ek_gpu_pipeline_h){0};
  }
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkResult r = vk->CreateComputePipelines(gpu->device, VK_NULL_HANDLE, 1, &info, NULL, &pipeline);
  if (r != VK_SUCCESS) {
    ek_pool_free(&gpu->pipeline_pool, handle);
    EK_LOG(EK_LOG_ERROR, "gpu", "vkCreateComputePipelines failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
    return (ek_gpu_pipeline_h){0};
  }
  gpu->pipelines[ek_handle_index(handle)] = (ek_vk_pipeline_t){ .pipeline = pipeline, .compute = true };
  return (ek_gpu_pipeline_h){ handle };
}

void ek_gpu_pipeline_destroy(ek_gpu_t *gpu, ek_gpu_pipeline_h pipeline) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (!pipeline.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->pipeline_pool, pipeline.v));
  // shortcut: waits for the GPU so no frame in flight still uses the pipeline;
  // switch to deferred deletion when resources churn at runtime.
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));
  vk->DestroyPipeline(gpu->device, gpu->pipelines[ek_handle_index(pipeline.v)].pipeline, NULL);
  ek_pool_free(&gpu->pipeline_pool, pipeline.v);
}

// ---------------------------------------------------------------------------
// Textures and samplers

// The upload command buffer: recorded, submitted and waited on in one go.
static VkCommandBuffer ek_vk_upload_begin(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  EK_VK_CHECK(vk->ResetCommandPool(gpu->device, gpu->upload_pool, 0));
  VkCommandBufferBeginInfo begin = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  EK_VK_CHECK(vk->BeginCommandBuffer(gpu->upload_cb, &begin));
  return gpu->upload_cb;
}

static void ek_vk_upload_end(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  EK_VK_CHECK(vk->EndCommandBuffer(gpu->upload_cb));
  VkCommandBufferSubmitInfo cb = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = gpu->upload_cb };
  VkSubmitInfo2 submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb };
  EK_VK_CHECK(vk->QueueSubmit2(gpu->queue, 1, &submit, gpu->upload_fence));
  EK_VK_CHECK(vk->WaitForFences(gpu->device, 1, &gpu->upload_fence, VK_TRUE, UINT64_MAX));
  EK_VK_CHECK(vk->ResetFences(gpu->device, 1, &gpu->upload_fence));
}

static bool ek_vk_staging_reserve(ek_gpu_t *gpu, u64 size) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (gpu->staging && gpu->staging_size >= size) return true;
  vk->DestroyBuffer(gpu->device, gpu->staging, NULL);
  vk->FreeMemory(gpu->device, gpu->staging_memory, NULL);
  gpu->staging = VK_NULL_HANDLE;
  gpu->staging_memory = VK_NULL_HANDLE;
  gpu->memory.uploads -= gpu->staging_size;
  gpu->staging_size = 0;
  u64 want = EK_MAX(size, (u64)EK_MB(4));
  VkBufferCreateInfo info = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                              .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
  if (vk->CreateBuffer(gpu->device, &info, NULL, &gpu->staging) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  vk->GetBufferMemoryRequirements(gpu->device, gpu->staging, &req);
  u32 type = 0;
  if (!ek_vk_pick_memory(gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                         &type)) {
    return false;
  }
  VkMemoryAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                 .memoryTypeIndex = type };
  void *mapped = NULL;
  if (vk->AllocateMemory(gpu->device, &alloc, NULL, &gpu->staging_memory) != VK_SUCCESS ||
      vk->BindBufferMemory(gpu->device, gpu->staging, gpu->staging_memory, 0) != VK_SUCCESS ||
      vk->MapMemory(gpu->device, gpu->staging_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
    return false;
  }
  gpu->staging_data = mapped;
  gpu->staging_size = want;
  gpu->memory.uploads += want;
  return true;
}

ek_gpu_texture_h ek_gpu_texture_create(ek_gpu_t *gpu, const ek_gpu_texture_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  VkFormat format = ek_vk_format(desc->format);
  if (format == VK_FORMAT_UNDEFINED || !desc->width || !desc->height || desc->width > 16384 || desc->height > 16384) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture {}x{}: bad size or format", sp_fmt_uint(desc->width), sp_fmt_uint(desc->height));
    return (ek_gpu_texture_h){0};
  }
  bool depth = ek_gpu_format_is_depth(desc->format);
  bool target = (desc->usage & EK_GPU_TEXTURE_RENDER_TARGET) || depth;
  u32 samples = desc->samples ? desc->samples : 1u;
  if (samples != 1 && samples != 4) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture sample count {}: 1 or 4", sp_fmt_uint(samples));
    return (ek_gpu_texture_h){0};
  }
  bool msaa = samples == 4;
  u32 mips = desc->mip_count ? desc->mip_count : 1u;
  if (mips > ek_gpu_mip_count(desc->width, desc->height) || (mips > 1 && (target || msaa))) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture {}x{} with {} levels: too many, or a render target", sp_fmt_uint(desc->width),
           sp_fmt_uint(desc->height), sp_fmt_uint(mips));
    return (ek_gpu_texture_h){0};
  }
  VkImageUsageFlags attachment = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  VkImageCreateInfo image_info = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = format,
    .extent = { desc->width, desc->height, 1 },
    .mipLevels = mips,
    .arrayLayers = 1,
    .samples = msaa ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    // Multisampled targets live and die inside passes.
    .usage = msaa ? attachment
                  : VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    (depth ? 0u : VK_IMAGE_USAGE_TRANSFER_SRC_BIT) | (target ? attachment : 0u),
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  u32 handle = 0;
  VkMemoryRequirements req = {0};
  if (vk->CreateImage(gpu->device, &image_info, NULL, &image) != VK_SUCCESS) goto fail;
  vk->GetImageMemoryRequirements(gpu->device, image, &req);
  memory = ek_vk_allocate(gpu, &req, &gpu->memory.textures);
  if (!memory) goto fail;
  if (vk->BindImageMemory(gpu->device, image, memory, 0) != VK_SUCCESS) goto fail;
  VkImageViewCreateInfo view_info = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
    .image = image,
    .viewType = VK_IMAGE_VIEW_TYPE_2D,
    .format = format,
    .subresourceRange = { depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 },
  };
  if (vk->CreateImageView(gpu->device, &view_info, NULL, &view) != VK_SUCCESS) goto fail;
  handle = ek_pool_alloc(&gpu->texture_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture pool full ({} textures)", sp_fmt_uint(EK_VK_MAX_TEXTURES));
    goto fail;
  }
  ek_vk_texture_t *tex = &gpu->textures[ek_handle_index(handle)];
  *tex = (ek_vk_texture_t){ .image = image, .view = view, .extent = { desc->width, desc->height },
                            .layout = VK_IMAGE_LAYOUT_UNDEFINED, .memory = memory, .format = desc->format,
                            .depth = depth, .samples = samples, .mips = mips, .bytes = req.size };
  if (samples <= 1) tex->bindless = ek_vk_bindless_add(gpu, view);
  if (msaa) return (ek_gpu_texture_h){ handle }; // undefined until its first pass clears it
  // Transparent black (depth 0), ready to sample.
  VkCommandBuffer cb = ek_vk_upload_begin(gpu);
  ek_vk_transition(&gpu->vk, cb, tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  if (depth) {
    VkClearDepthStencilValue zero = {0};
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
    vk->CmdClearDepthStencilImage(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
  } else {
    VkClearColorValue zero = {0};
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 };
    vk->CmdClearColorImage(cb, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
  }
  ek_vk_transition(&gpu->vk, cb, tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ek_vk_upload_end(gpu);
  return (ek_gpu_texture_h){ handle };

fail:
  EK_LOG(EK_LOG_ERROR, "gpu", "could not create a {}x{} texture", sp_fmt_uint(desc->width), sp_fmt_uint(desc->height));
  vk->DestroyImageView(gpu->device, view, NULL);
  vk->DestroyImage(gpu->device, image, NULL);
  vk->FreeMemory(gpu->device, memory, NULL);
  if (memory) gpu->memory.textures -= req.size;
  return (ek_gpu_texture_h){0};
}

bool ek_gpu_texture_write(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                          const void *texels) {
  return ek_gpu_texture_write_pro(gpu, texture, 0, x, y, width, height, texels);
}

bool ek_gpu_texture_write_pro(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 level, u32 x, u32 y, u32 width, u32 height,
                              const void *texels) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  EK_ASSERT(ek_pool_alive(&gpu->texture_pool, texture.v));
  ek_vk_texture_t *tex = ek_vk_texture(gpu, texture);
  if (level >= EK_MAX(tex->mips, 1u)) return false;
  u32 lw = EK_MAX(tex->extent.width >> level, 1u), lh = EK_MAX(tex->extent.height >> level, 1u);
  if (tex->swapchain || tex->depth || tex->samples > 1 || !width || !height || x > lw || y > lh || width > lw - x ||
      height > lh - y) {
    return false;
  }
  u64 size = (u64)width * height * ek_gpu_format_bytes(tex->format);
  if (!ek_vk_staging_reserve(gpu, size)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "no memory to stage a {}-byte texture write", sp_fmt_uint(size));
    return false;
  }
  // Frames in flight may sample it: let them finish first.
  EK_VK_CHECK(vk->QueueWaitIdle(gpu->queue));
  EK_MEM_COPY(gpu->staging_data, texels, size);
  VkCommandBuffer cb = ek_vk_upload_begin(gpu);
  ek_vk_transition(&gpu->vk, cb, tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy region = {
    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 },
    .imageOffset = { (s32)x, (s32)y, 0 },
    .imageExtent = { width, height, 1 },
  };
  vk->CmdCopyBufferToImage(cb, gpu->staging, tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ek_vk_transition(&gpu->vk, cb, tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ek_vk_upload_end(gpu);
  return true;
}

// Queues a destroyed texture or buffer until no frame can read it. A full queue waits for the GPU; what was destroyed
// since the frame being recorded began stays all the same, as its commands may use it.
static void ek_vk_defer(ek_gpu_t *gpu, const ek_vk_deferred_t *what) {
  if (gpu->deferred_count == EK_VK_DEFERRED) {
    EK_VK_CHECK(gpu->vk.DeviceWaitIdle(gpu->device));
    ek_vk_free_deferred(gpu, gpu->in_frame ? 1u : 0u);
  }
  if (gpu->deferred_count == EK_VK_DEFERRED) {
    EK_LOG(EK_LOG_ERROR, "gpu", "over {} textures and buffers destroyed in one frame: this one's memory is lost", sp_fmt_uint(EK_VK_DEFERRED));
    return;
  }
  gpu->deferred[gpu->deferred_count] = *what;
  gpu->deferred[gpu->deferred_count++].safe = gpu->frames_submitted;
}

void ek_gpu_texture_destroy(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  if (!texture.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->texture_pool, texture.v));
  ek_vk_texture_t *tex = ek_vk_texture(gpu, texture);
  EK_ASSERT(!tex->swapchain);
  ek_vk_defer(gpu, &(ek_vk_deferred_t){
    .image = tex->image, .view = tex->view, .memory = tex->memory, .bindless = tex->bindless, .bytes = tex->bytes,
  });
  *tex = (ek_vk_texture_t){0};
  ek_pool_free(&gpu->texture_pool, texture.v);
}

bool ek_gpu_texture_replace(ek_gpu_t *gpu, ek_gpu_texture_h dst, ek_gpu_texture_h src) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (!dst.v || !src.v || !ek_pool_alive(&gpu->texture_pool, dst.v) || !ek_pool_alive(&gpu->texture_pool, src.v)) return false;
  ek_vk_texture_t *a = ek_vk_texture(gpu, dst), *b = ek_vk_texture(gpu, src);
  if (a->swapchain || b->swapchain) return false;
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));
  ek_vk_texture_t tmp = *a;
  *a = *b;
  *b = tmp;
  ek_gpu_texture_destroy(gpu, src);
  return true;
}

void ek_gpu_texture_size(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 *width, u32 *height) {
  bool alive = ek_pool_alive(&gpu->texture_pool, texture.v);
  *width = alive ? ek_vk_texture(gpu, texture)->extent.width : 0;
  *height = alive ? ek_vk_texture(gpu, texture)->extent.height : 0;
}

ek_gpu_sampler_h ek_gpu_sampler_create(ek_gpu_t *gpu, const ek_gpu_sampler_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  VkFilter filter = desc->filter == EK_GPU_FILTER_NEAREST ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
  VkSamplerAddressMode mode = desc->wrap == EK_GPU_WRAP_REPEAT   ? VK_SAMPLER_ADDRESS_MODE_REPEAT
                              : desc->wrap == EK_GPU_WRAP_MIRROR ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT
                                                                 : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  VkSamplerCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
    .magFilter = filter,
    .minFilter = filter,
    .mipmapMode = desc->mipmaps && filter == VK_FILTER_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
    .addressModeU = mode,
    .addressModeV = mode,
    .addressModeW = mode,
    .compareEnable = desc->compare != EK_GPU_COMPARE_NONE,
    .compareOp = ek_vk_compare(desc->compare),
    .maxLod = desc->mipmaps ? VK_LOD_CLAMP_NONE : 0.0f,
  };
  // Anisotropy with mipmaps and linear filtering, when the device has it.
  if (desc->mipmaps && desc->anisotropy > 1 && filter == VK_FILTER_LINEAR && gpu->max_anisotropy > 1.0f) {
    info.anisotropyEnable = VK_TRUE;
    info.maxAnisotropy = EK_MIN((f32)EK_MIN(desc->anisotropy, 16u), gpu->max_anisotropy);
  }
  u32 handle = ek_pool_alloc(&gpu->sampler_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "sampler pool full ({} samplers)", sp_fmt_uint(EK_VK_MAX_SAMPLERS));
    return (ek_gpu_sampler_h){0};
  }
  if (vk->CreateSampler(gpu->device, &info, NULL, &gpu->samplers[ek_handle_index(handle)].sampler) != VK_SUCCESS) {
    ek_pool_free(&gpu->sampler_pool, handle);
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create a sampler");
    return (ek_gpu_sampler_h){0};
  }
  if (gpu->bindless) { // samplers are made once and kept: their place is their handle's index
    VkDescriptorImageInfo image = { .sampler = gpu->samplers[ek_handle_index(handle)].sampler };
    VkWriteDescriptorSet write = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = gpu->bindless_set,
      .dstBinding = 2u,
      .dstArrayElement = ek_handle_index(handle), .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
      .pImageInfo = &image,
    };
    vk->UpdateDescriptorSets(gpu->device, 1, &write, 0, NULL);
  }
  return (ek_gpu_sampler_h){ handle };
}

void ek_gpu_sampler_destroy(ek_gpu_t *gpu, ek_gpu_sampler_h sampler) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (!sampler.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->sampler_pool, sampler.v));
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device)); // shortcut: samplers are made once and kept
  ek_vk_sampler_t *s = &gpu->samplers[ek_handle_index(sampler.v)];
  vk->DestroySampler(gpu->device, s->sampler, NULL);
  s->sampler = VK_NULL_HANDLE;
  ek_pool_free(&gpu->sampler_pool, sampler.v);
}

// ---------------------------------------------------------------------------
// Frames

ek_gpu_memory_t ek_gpu_memory(const ek_gpu_t *gpu) { return gpu->memory; }

ek_gpu_buffer_h ek_gpu_buffer_create(ek_gpu_t *gpu, u64 size) {
  if (!size || size % 4u) {
    EK_LOG(EK_LOG_ERROR, "gpu", "buffer of {} bytes: the size must be a positive multiple of 4", sp_fmt_uint(size));
    return (ek_gpu_buffer_h){0};
  }
  u32 handle = ek_pool_alloc(&gpu->buffer_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "buffer pool full ({} buffers)", sp_fmt_uint(EK_VK_MAX_BUFFERS));
    return (ek_gpu_buffer_h){0};
  }
  if (!ek_vk_buffer_make(gpu, size, NULL, &gpu->buffers[ek_handle_index(handle)])) {
    EK_LOG(EK_LOG_ERROR, "gpu", "could not create a {}-byte buffer", sp_fmt_uint(size));
    ek_pool_free(&gpu->buffer_pool, handle);
    return (ek_gpu_buffer_h){0};
  }
  return (ek_gpu_buffer_h){ handle };
}

bool ek_gpu_buffer_write(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 offset, const void *data, u64 size) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  EK_ASSERT(ek_pool_alive(&gpu->buffer_pool, buffer.v));
  ek_vk_buffer_t *b = &gpu->buffers[ek_handle_index(buffer.v)];
  if (!size || size % 4u || offset % 4u || offset > b->size || size > b->size - offset) return false;
  if (!ek_vk_staging_reserve(gpu, size)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "no memory to stage a {}-byte buffer write", sp_fmt_uint(size));
    return false;
  }
  // Frames in flight may read it: let them finish first.
  EK_VK_CHECK(vk->QueueWaitIdle(gpu->queue));
  EK_MEM_COPY(gpu->staging_data, data, size);
  VkCommandBuffer cb = ek_vk_upload_begin(gpu);
  VkBufferCopy region = { .srcOffset = 0, .dstOffset = offset, .size = size };
  vk->CmdCopyBuffer(cb, gpu->staging, b->buffer, 1, &region);
  ek_vk_upload_end(gpu); // waited on: later submits see it
  return true;
}

// Frees a buffer's memory once no frame reads it any more.
static void ek_vk_buffer_retire(ek_gpu_t *gpu, const ek_vk_buffer_t *b) {
  ek_vk_defer(gpu, &(ek_vk_deferred_t){ .buffer = b->buffer, .memory = b->memory, .bytes = b->bytes });
}

bool ek_gpu_buffer_grow(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 size) {
  EK_ASSERT(!gpu->in_frame && ek_pool_alive(&gpu->buffer_pool, buffer.v));
  ek_vk_buffer_t *b = &gpu->buffers[ek_handle_index(buffer.v)], larger;
  EK_ASSERT(size % 4u == 0 && size >= b->size);
  EK_VK_CHECK(gpu->vk.QueueWaitIdle(gpu->queue)); // frames in flight may write it
  if (!ek_vk_buffer_make(gpu, size, b, &larger)) {
    EK_LOG(EK_LOG_WARN, "gpu", "no room for a buffer to grow to {} bytes", sp_fmt_uint(size));
    return false;
  }
  ek_vk_buffer_retire(gpu, b);
  *b = larger; // each frame's set gets it at the frame's next start
  return true;
}

void ek_gpu_buffer_destroy(ek_gpu_t *gpu, ek_gpu_buffer_h buffer) {
  if (!buffer.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->buffer_pool, buffer.v));
  for (u32 g = 0; g < EK_GPU_GLOBAL_BUFFERS; g++) {
    if (gpu->global[g].v == buffer.v) gpu->global[g] = (ek_gpu_buffer_h){0};
  }
  ek_vk_buffer_t *b = &gpu->buffers[ek_handle_index(buffer.v)];
  ek_vk_buffer_retire(gpu, b); // slots whose set still points at it get the empty buffer at their next start
  *b = (ek_vk_buffer_t){0};
  ek_pool_free(&gpu->buffer_pool, buffer.v);
}

void ek_gpu_set_global_buffer(ek_gpu_t *gpu, u32 slot, ek_gpu_buffer_h buffer) {
  EK_ASSERT(slot < EK_GPU_GLOBAL_BUFFERS);
  EK_ASSERT(!buffer.v || ek_pool_alive(&gpu->buffer_pool, buffer.v));
  gpu->global[slot] = buffer;
}

static ek_gpu_cmd_t *ek_vk_frame_start(ek_gpu_t *gpu, ek_vk_frame_t *f);

// Frees what was destroyed at least age submitted frames ago. frame_slots: no frame in flight reads it (the fence a
// slot just waited on covers the frames before). After DeviceWaitIdle: 0, or 1 while a frame is being recorded.
static void ek_vk_free_deferred(ek_gpu_t *gpu, u64 age) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  u32 kept = 0;
  for (u32 i = 0; i < gpu->deferred_count; i++) {
    ek_vk_deferred_t *d = &gpu->deferred[i];
    if (gpu->frames_submitted >= d->safe + age) {
      vk->DestroyImageView(gpu->device, d->view, NULL);
      vk->DestroyImage(gpu->device, d->image, NULL);
      vk->DestroyBuffer(gpu->device, d->buffer, NULL);
      vk->FreeMemory(gpu->device, d->memory, NULL);
      // The next buffer may get the very same handle: no slot may take it for the one its set points at.
      for (u32 f = 0; f < EK_VK_FRAMES_IN_FLIGHT && d->buffer; f++) {
        for (u32 g = 0; g < EK_GPU_GLOBAL_BUFFERS; g++) {
          if (gpu->frames[f].global[g] == d->buffer) gpu->frames[f].global[g] = VK_NULL_HANDLE;
        }
      }
      if (d->buffer) gpu->memory.buffers -= d->bytes;
      else gpu->memory.textures -= d->bytes;
      if (d->bindless) gpu->bindless_free[gpu->bindless_free_count++] = (u16)(d->bindless - 1u); // no frame reads it now
    } else {
      gpu->deferred[kept++] = *d;
    }
  }
  gpu->deferred_count = kept;
}

ek_gpu_cmd_t *ek_gpu_frame_begin(ek_gpu_t *gpu) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  ek_vk_frame_t *f = &gpu->frames[gpu->frame];
  EK_ASSERT(!f->cmd.in_pass && !gpu->in_frame);
  gpu->shot_again = false;
  VkResult wait = vk->WaitForFences(gpu->device, 1, &f->done, VK_TRUE, EK_VK_FRAME_WAIT_NS);
  if (wait == VK_TIMEOUT) return NULL; // the previous use of this slot still waits on its image
  EK_VK_CHECK(wait);
  gpu->in_frame = true;
  gpu->acquired = false;
  return ek_vk_frame_start(gpu, f);
}

bool ek_gpu_frame_acquire(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd, u32 width, u32 height) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  ek_vk_frame_t *f = &gpu->frames[gpu->frame];
  EK_ASSERT(cmd == &f->cmd && gpu->in_frame && !gpu->acquired);
  (void)cmd;
  if (width == 0 || height == 0) return false;
  if (gpu->headless) {
    if (!gpu->image_count || width != gpu->requested_width || height != gpu->requested_height) {
      if (!ek_vk_offscreen_build(gpu, width, height)) return false;
    }
    gpu->image_index = gpu->frame; // the slot's own image: its last use finished with the fence
    ek_vk_texture(gpu, gpu->images[gpu->image_index])->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    gpu->acquired = true;
    return true;
  }
  if (!gpu->swapchain || gpu->swapchain_dirty || width != gpu->requested_width || height != gpu->requested_height) {
    if (!ek_vk_swapchain_build(gpu, width, height)) return false;
  }

  u32 index = 0;
  VkResult r = vk->AcquireNextImageKHR(gpu->device, gpu->swapchain, EK_VK_FRAME_WAIT_NS, f->image_acquired,
                                     VK_NULL_HANDLE, &index);
  if (r == VK_TIMEOUT || r == VK_NOT_READY) return false; // no image came back in time: skip this frame
  if (r == VK_ERROR_OUT_OF_DATE_KHR) {
    gpu->swapchain_dirty = true;
    return false;
  }
  if (r == VK_SUBOPTIMAL_KHR) {
    gpu->swapchain_dirty = true; // still presentable: draw this frame, rebuild next
  } else if (r != VK_SUCCESS) {
    EK_FATAL("gpu", "vkAcquireNextImageKHR failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
  }
  EK_ASSERT(index < gpu->image_count);
  gpu->image_index = index;
  ek_vk_texture(gpu, gpu->images[index])->layout = VK_IMAGE_LAYOUT_UNDEFINED; // contents are undefined after acquire
  gpu->acquired = true;
  return true;
}

// Resets the slot and begins its command buffer. The frame always submits
// (with or without an image): the fence must get signalled again.
static ek_gpu_cmd_t *ek_vk_frame_start(ek_gpu_t *gpu, ek_vk_frame_t *f) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  // This slot's fence was waited on: a copy it made has landed. From here its
  // fence is reset until this frame submits, so waiting on it would never end
  // (a capture that stopped leaves its last copy unread, then a screenshot).
  if (gpu->shot_in_flight && &gpu->frames[gpu->shot_slot] == f) gpu->shot_in_flight = false;
  EK_VK_CHECK(vk->ResetFences(gpu->device, 1, &f->done));
  EK_VK_CHECK(vk->ResetDescriptorPool(gpu->device, f->cmd.texture_sets, 0));
  EK_VK_CHECK(vk->ResetDescriptorPool(gpu->device, f->cmd.buffer_sets, 0));
  EK_MEM_ZERO(f->cmd.buffer_cache, sizeof(f->cmd.buffer_cache));
  f->cmd.set_current = f->cmd.set;
  f->cmd.offsets[0] = f->cmd.offsets[1] = 0;
  f->cmd.compute_waits = true; // the frame before may still read what this one's compute writes
  EK_MEM_ZERO(f->cmd.texture_cache, sizeof(f->cmd.texture_cache));
  EK_MEM_ZERO(f->cmd.sampler_cache, sizeof(f->cmd.sampler_cache));
  f->cmd.bound_textures = f->cmd.bound_samplers = VK_NULL_HANDLE;
  f->cmd.bound_bindless = false;
  ek_vk_free_deferred(gpu, gpu->frame_slots);
  // The slot's set is idle (its fence was waited on): point bindings 3 and
  // 4 at the current global buffers.
  for (u32 g = 0; g < EK_GPU_GLOBAL_BUFFERS; g++) {
    VkBuffer global = gpu->global[g].v ? gpu->buffers[ek_handle_index(gpu->global[g].v)].buffer : gpu->empty.buffer;
    if (f->global[g] == global) continue;
    VkDescriptorBufferInfo info = { global, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet write = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = f->cmd.set,
                                   .dstBinding = 3u + g, .descriptorCount = 1,
                                   .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &info };
    vk->UpdateDescriptorSets(gpu->device, 1, &write, 0, NULL);
    f->global[g] = global;
  }
  sp_atomic_u64_store(&f->cmd.transient_used, 0, SP_ATOMIC_RELAXED); // the GPU is done with this slot
  EK_VK_CHECK(vk->ResetCommandPool(gpu->device, f->pool, 0));
  VkCommandBufferBeginInfo begin = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  EK_VK_CHECK(vk->BeginCommandBuffer(f->cmd.cb, &begin));
  if (gpu->timestamps) {
    u32 first = (u32)(f - gpu->frames) * EK_VK_TIMESTAMPS;
    if (f->timed >= 2) { // the slot's fence was waited on: its passes' times are in
      u64 ticks[EK_VK_TIMESTAMPS];
      if (vk->GetQueryPoolResults(gpu->device, gpu->timestamps, first, f->timed, sizeof(ticks), ticks, sizeof(u64),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        u64 mask = gpu->timestamp_bits >= 64 ? ~(u64)0 : ((u64)1 << gpu->timestamp_bits) - 1u, sum = 0;
        u64 zones[EK_GPU_ZONES] = {0};
        for (u32 q = 0; q + 1 < f->timed; q += 2) {
          u64 span = (ticks[q + 1] - ticks[q]) & mask;
          sum += span;
          zones[f->cmd.span_zones[q / 2]] += span;
        }
        f64 ms = (f64)gpu->timestamp_period * 1e-6;
        gpu->frame_ms = (f32)((f64)sum * ms);
        for (u32 z = 1; z < EK_GPU_ZONES; z++) gpu->zone_ms[z] = (f32)((f64)zones[z] * ms);
      }
    }
    vk->CmdResetQueryPool(f->cmd.cb, gpu->timestamps, first, EK_VK_TIMESTAMPS);
    f->timed = 0;
    f->cmd.timestamps = first;
    f->cmd.timestamp_count = 0;
    f->cmd.zone = 0;
  }
  return &f->cmd;
}

// The readback buffer, at least size bytes. Not in use: the last screenshot
// was read (its fence waited on) or is dropped here after a wait.
static bool ek_vk_readback_reserve(ek_gpu_t *gpu, u64 size) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (gpu->readback && gpu->readback_size >= size) return true;
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));
  vk->DestroyBuffer(gpu->device, gpu->readback, NULL);
  vk->FreeMemory(gpu->device, gpu->readback_memory, NULL);
  gpu->readback = VK_NULL_HANDLE;
  gpu->readback_memory = VK_NULL_HANDLE;
  gpu->readback_data = NULL;
  gpu->readback_size = 0;
  VkBufferCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .size = size,
    .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
  };
  if (vk->CreateBuffer(gpu->device, &info, NULL, &gpu->readback) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  vk->GetBufferMemoryRequirements(gpu->device, gpu->readback, &req);
  u32 type = 0;
  if (!ek_vk_pick_host_memory(gpu, req.memoryTypeBits, &type)) return false;
  VkMemoryAllocateInfo alloc = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
    .allocationSize = req.size,
    .memoryTypeIndex = type,
  };
  void *mapped = NULL;
  if (vk->AllocateMemory(gpu->device, &alloc, NULL, &gpu->readback_memory) != VK_SUCCESS ||
      vk->BindBufferMemory(gpu->device, gpu->readback, gpu->readback_memory, 0) != VK_SUCCESS ||
      vk->MapMemory(gpu->device, gpu->readback_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
    return false;
  }
  gpu->readback_data = mapped;
  gpu->readback_size = size;
  return true;
}

// Copies the frame's image into the readback buffer after everything drawn.
static void ek_vk_record_screenshot(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd, u32 index) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  gpu->shot_requested = false;
  if (!gpu->can_read_back) {
    if (!gpu->warned_read_back) {
      gpu->warned_read_back = true;
      EK_LOG(EK_LOG_WARN, "gpu", "screenshot: this surface's images can't be copied out");
    }
    return;
  }
  if (gpu->shot_pending && gpu->shot_in_flight) { // wait for an unread prior copy before overwriting the shared readback buffer
    EK_VK_CHECK(vk->WaitForFences(gpu->device, 1, &gpu->frames[gpu->shot_slot].done, VK_TRUE, UINT64_MAX));
  }
  gpu->shot_pending = gpu->shot_in_flight = false;
  ek_vk_texture_t *tex = ek_vk_texture(gpu, gpu->images[index]);
  u64 size = (u64)tex->extent.width * tex->extent.height * 4u;
  if (!ek_vk_readback_reserve(gpu, size)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "screenshot: no memory for a {}-byte readback buffer", sp_fmt_uint(size));
    return;
  }
  ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy region = {
    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
    .imageExtent = { tex->extent.width, tex->extent.height, 1 },
  };
  vk->CmdCopyImageToBuffer(cmd->cb, tex->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, gpu->readback, 1, &region);
  VkBufferMemoryBarrier2 to_host = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
    .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
    .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
    .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .buffer = gpu->readback,
    .size = VK_WHOLE_SIZE,
  };
  VkDependencyInfo dep = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &to_host };
  vk->CmdPipelineBarrier2(cmd->cb, &dep);
  gpu->shot_pending = gpu->shot_in_flight = true;
  gpu->shot_slot = gpu->frame;
  gpu->shot_extent = tex->extent;
}

void ek_gpu_set_present(ek_gpu_t *gpu, ek_gpu_present_t present) {
  if ((u32)present > EK_GPU_PRESENT_IMMEDIATE || present == gpu->present) return;
  gpu->present = present;
  gpu->swapchain_dirty = true;
}

u64 ek_gpu_frame_pace(ek_gpu_t *gpu, u32 queued) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (!gpu->present_wait || !gpu->present_last) return 0;
  if (!gpu->no_pacing && gpu->present_last > gpu->present_shown + queued) {
    VkResult r = vk->WaitForPresentKHR(gpu->device, gpu->swapchain, gpu->present_last - queued, EK_VK_FRAME_WAIT_NS);
    if (r == VK_SUCCESS) gpu->present_shown = gpu->present_last - queued;
    else if (r != VK_TIMEOUT && r != VK_SUBOPTIMAL_KHR) gpu->present_wait = false; // lost or out of date: stop pacing
  }
  // Newer ones already there, without waiting.
  while (gpu->present_wait && gpu->present_shown < gpu->present_last &&
         vk->WaitForPresentKHR(gpu->device, gpu->swapchain, gpu->present_shown + 1u, 0) == VK_SUCCESS) {
    gpu->present_shown++;
  }
  return gpu->present_shown;
}

u64 ek_gpu_frame_presented(ek_gpu_t *gpu) { return gpu->present_wait ? gpu->present_last : 0; }

bool ek_gpu_screenshot_waits(ek_gpu_t *gpu) {
  (void)gpu;
  return true;
}

void ek_gpu_screenshot_request(ek_gpu_t *gpu) {
  gpu->shot_requested = true;
  gpu->shot_again = false;
}

bool ek_gpu_screenshot_read(ek_gpu_t *gpu, ek_arena_t *arena, ek_gpu_image_t *out) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  *out = (ek_gpu_image_t){0};
  if (!gpu->shot_pending && !gpu->shot_again) return false;
  if (gpu->shot_pending && gpu->shot_in_flight) {
    EK_VK_CHECK(vk->WaitForFences(gpu->device, 1, &gpu->frames[gpu->shot_slot].done, VK_TRUE, UINT64_MAX));
  }
  gpu->shot_pending = gpu->shot_in_flight = false;
  gpu->shot_again = true;
  u32 w = gpu->shot_extent.width, h = gpu->shot_extent.height;
  u8 *px = ek_arena_push(arena, (u64)w * h * 4u, 16);
  const u8 *src = gpu->readback_data; // coherent memory: no invalidate needed
  VkFormat format = gpu->surface_format.format;
  bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
  bool opaque = !gpu->transparent; // the compositor ignores alpha: show what it shows
  for (u64 i = 0; i < (u64)w * h; i++) {
    const u8 *s = src + i * 4u;
    u8 *d = px + i * 4u;
    d[0] = bgra ? s[2] : s[0];
    d[1] = s[1];
    d[2] = bgra ? s[0] : s[2];
    d[3] = opaque ? 255u : s[3];
  }
  *out = (ek_gpu_image_t){ .rgba = px, .width = w, .height = h };
  return true;
}

// A host-visible buffer of at least size bytes in those fields; the GPU is done with the one that is there.
static bool ek_vk_host_buffer(ek_gpu_t *gpu, VkBuffer *buffer, VkDeviceMemory *memory, u8 **data, u64 *have, u64 size) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (*buffer && *have >= size) return true;
  EK_VK_CHECK(vk->DeviceWaitIdle(gpu->device));
  vk->DestroyBuffer(gpu->device, *buffer, NULL);
  vk->FreeMemory(gpu->device, *memory, NULL);
  *buffer = VK_NULL_HANDLE;
  *memory = VK_NULL_HANDLE;
  *data = NULL;
  *have = 0;
  VkBufferCreateInfo info = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .size = size,
    .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
  };
  if (vk->CreateBuffer(gpu->device, &info, NULL, buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  vk->GetBufferMemoryRequirements(gpu->device, *buffer, &req);
  u32 type = 0;
  if (!ek_vk_pick_host_memory(gpu, req.memoryTypeBits, &type)) return false;
  VkMemoryAllocateInfo alloc = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
    .allocationSize = req.size,
    .memoryTypeIndex = type,
  };
  void *mapped = NULL;
  if (vk->AllocateMemory(gpu->device, &alloc, NULL, memory) != VK_SUCCESS ||
      vk->BindBufferMemory(gpu->device, *buffer, *memory, 0) != VK_SUCCESS ||
      vk->MapMemory(gpu->device, *memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
    return false;
  }
  *data = mapped;
  *have = size;
  return true;
}

// One copy of an image into a host buffer, visible to the CPU once the frame's fence says so.
static void ek_vk_copy_out(ek_gpu_cmd_t *cmd, ek_vk_texture_t *tex, VkBuffer buffer) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy region = {
    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
    .imageExtent = { tex->extent.width, tex->extent.height, 1 },
  };
  vk->CmdCopyImageToBuffer(cmd->cb, tex->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
  VkBufferMemoryBarrier2 to_host = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
    .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
    .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
    .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .buffer = buffer,
    .size = VK_WHOLE_SIZE,
  };
  VkDependencyInfo dep = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &to_host };
  vk->CmdPipelineBarrier2(cmd->cb, &dep);
}

// One copy of a buffer range into a host buffer (after compute's writes: its barrier covers copies), visible to the
// CPU once the frame's fence says so.
static void ek_vk_copy_buffer_out(ek_gpu_cmd_t *cmd, VkBuffer src, u64 offset, u64 size, VkBuffer dst) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  VkMemoryBarrier2 before = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
    .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
    .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
  };
  VkDependencyInfo dep0 = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &before };
  vk->CmdPipelineBarrier2(cmd->cb, &dep0);
  VkBufferCopy region = { .srcOffset = offset, .dstOffset = 0, .size = size };
  vk->CmdCopyBuffer(cmd->cb, src, dst, 1, &region);
  VkBufferMemoryBarrier2 to_host = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
    .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
    .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
    .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .buffer = dst,
    .size = VK_WHOLE_SIZE,
  };
  VkDependencyInfo dep = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &to_host };
  vk->CmdPipelineBarrier2(cmd->cb, &dep);
}

// --- texture reads ---

typedef enum { EK_VK_READ_FREE = 0, EK_VK_READ_ASKED, EK_VK_READ_COPYING, EK_VK_READ_FAILED } ek_vk_read_state_t;

// Done once its frame's fence is known signalled: its slot was waited on by a later frame_begin (the frame after that
// one has been submitted, or is being made), or the fence says so (it is reset only by that wait). Two frames
// submitted after it are not enough: the slot is waited on at the next begin, and reading before then raced the GPU
// (the top rows of a window capture came back black on a busy machine).
static bool ek_vk_read_done(ek_gpu_t *gpu, u32 i) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  if (gpu->frames_submitted > gpu->reads[i].submit_id + gpu->frame_slots) return true;
  if (gpu->in_frame && gpu->frame == gpu->reads[i].frame_slot) return true; // its fence was waited on
  if (gpu->frames_submitted <= gpu->reads[i].submit_id) return false;       // not submitted yet
  // In the second frame after its own it is always done, whatever the number of slots: games feed readbacks to
  // their simulation at that age, and replays repeat only if it never varies. Three slots have to wait for it.
  if (gpu->frames_submitted >= gpu->reads[i].submit_id + 2u) {
    return vk->WaitForFences(gpu->device, 1, &gpu->frames[gpu->reads[i].frame_slot].done, VK_TRUE, EK_VK_FRAME_WAIT_NS) == VK_SUCCESS;
  }
  return vk->GetFenceStatus(gpu->device, gpu->frames[gpu->reads[i].frame_slot].done) == VK_SUCCESS;
}

static void ek_vk_record_reads(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd) {
  for (u32 i = 0; i < EK_GPU_READS; i++) {
    if (gpu->reads[i].dropped && ek_vk_read_done(gpu, i)) gpu->reads[i].dropped = false, gpu->reads[i].state = EK_VK_READ_FREE;
    if (gpu->reads[i].state != EK_VK_READ_ASKED) continue;
    if (gpu->reads[i].source.v) {
      if (!ek_pool_alive(&gpu->buffer_pool, gpu->reads[i].source.v) ||
          !ek_vk_host_buffer(gpu, &gpu->reads[i].buffer, &gpu->reads[i].memory, &gpu->reads[i].data, &gpu->reads[i].size,
                             gpu->reads[i].source_size)) {
        gpu->reads[i].state = EK_VK_READ_FAILED;
        continue;
      }
      ek_vk_copy_buffer_out(cmd, gpu->buffers[ek_handle_index(gpu->reads[i].source.v)].buffer, gpu->reads[i].source_offset,
                            gpu->reads[i].source_size, gpu->reads[i].buffer);
      gpu->reads[i].extent = (VkExtent2D){ (u32)(gpu->reads[i].source_size / 4u), 1 };
      gpu->reads[i].bgra = gpu->reads[i].opaque = false;
      gpu->reads[i].submit_id = gpu->frames_submitted;
      gpu->reads[i].frame_slot = gpu->frame;
      gpu->reads[i].state = EK_VK_READ_COPYING;
      continue;
    }
    bool window = !gpu->reads[i].texture.v;
    if (window && !gpu->acquired) continue; // the next frame that has an image
    if (window ? !gpu->can_read_back : !ek_pool_alive(&gpu->texture_pool, gpu->reads[i].texture.v)) {
      gpu->reads[i].state = EK_VK_READ_FAILED;
      continue;
    }
    ek_vk_texture_t *tex = ek_vk_texture(gpu, window ? gpu->images[gpu->image_index] : gpu->reads[i].texture);
    if (!ek_vk_host_buffer(gpu, &gpu->reads[i].buffer, &gpu->reads[i].memory, &gpu->reads[i].data, &gpu->reads[i].size,
                           (u64)tex->extent.width * tex->extent.height * 4u)) {
      gpu->reads[i].state = EK_VK_READ_FAILED;
      continue;
    }
    ek_vk_copy_out(cmd, tex, gpu->reads[i].buffer);
    if (!window) ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    VkFormat format = gpu->surface_format.format;
    gpu->reads[i].extent = tex->extent;
    gpu->reads[i].bgra = window && (format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM);
    gpu->reads[i].opaque = window && !gpu->transparent;
    gpu->reads[i].submit_id = gpu->frames_submitted;
    gpu->reads[i].frame_slot = gpu->frame;
    gpu->reads[i].state = EK_VK_READ_COPYING;
  }
}

u32 ek_gpu_texture_read(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  if (texture.v) {
    if (!ek_pool_alive(&gpu->texture_pool, texture.v)) return 0;
    const ek_vk_texture_t *tex = ek_vk_texture(gpu, texture);
    if (tex->depth || tex->samples > 1 || (tex->format != EK_GPU_FORMAT_RGBA8_SRGB && tex->format != EK_GPU_FORMAT_RGBA8_UNORM)) return 0;
  }
  for (u32 i = 0; i < EK_GPU_READS; i++) {
    if (gpu->reads[i].state != EK_VK_READ_FREE || gpu->reads[i].dropped) continue;
    gpu->reads[i].state = EK_VK_READ_ASKED;
    gpu->reads[i].texture = texture;
    gpu->reads[i].source = (ek_gpu_buffer_h){0};
    gpu->reads[i].generation = gpu->reads[i].generation % 0xFFFFu + 1u;
    return i + 1u + gpu->reads[i].generation * 256u;
  }
  return 0;
}

u32 ek_gpu_buffer_read(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 offset, u64 size) {
  if (!ek_pool_alive(&gpu->buffer_pool, buffer.v)) return 0;
  const ek_vk_buffer_t *b = &gpu->buffers[ek_handle_index(buffer.v)];
  if (!size || size % 4u || offset % 4u || offset > b->size || size > b->size - offset || size / 4u > UINT32_MAX) return 0;
  for (u32 i = 0; i < EK_GPU_READS; i++) {
    if (gpu->reads[i].state != EK_VK_READ_FREE || gpu->reads[i].dropped) continue;
    gpu->reads[i].state = EK_VK_READ_ASKED;
    gpu->reads[i].texture = (ek_gpu_texture_h){0};
    gpu->reads[i].source = buffer;
    gpu->reads[i].source_offset = offset;
    gpu->reads[i].source_size = size;
    gpu->reads[i].generation = gpu->reads[i].generation % 0xFFFFu + 1u;
    return i + 1u + gpu->reads[i].generation * 256u;
  }
  return 0;
}

// The ticket's slot, or EK_GPU_READS.
static u32 ek_vk_read_slot(ek_gpu_t *gpu, u32 ticket) {
  u32 i = (ticket & 255u) - 1u;
  return i < EK_GPU_READS && gpu->reads[i].generation == ticket >> 8 && gpu->reads[i].state != EK_VK_READ_FREE && !gpu->reads[i].dropped ? i : EK_GPU_READS;
}

ek_gpu_read_t ek_gpu_read_poll(ek_gpu_t *gpu, u32 ticket, u32 *width, u32 *height) {
  u32 i = ek_vk_read_slot(gpu, ticket);
  if (i == EK_GPU_READS || gpu->reads[i].state == EK_VK_READ_FAILED) return EK_GPU_READ_FAILED;
  if (gpu->reads[i].state != EK_VK_READ_COPYING || !ek_vk_read_done(gpu, i)) return EK_GPU_READ_PENDING;
  *width = gpu->reads[i].extent.width;
  *height = gpu->reads[i].extent.height;
  return EK_GPU_READ_READY;
}

bool ek_gpu_read_take(ek_gpu_t *gpu, u32 ticket, u8 *rgba) {
  u32 w, h, i = ek_vk_read_slot(gpu, ticket);
  if (ek_gpu_read_poll(gpu, ticket, &w, &h) != EK_GPU_READ_READY) return false;
  const u8 *src = gpu->reads[i].data; // coherent memory: no invalidate needed
  if (!gpu->reads[i].bgra && !gpu->reads[i].opaque) { // buffers: as they are
    EK_MEM_COPY(rgba, src, (u64)w * h * 4u);
    gpu->reads[i].state = EK_VK_READ_FREE;
    return true;
  }
  for (u64 k = 0; k < (u64)w * h * 4u; k += 4u) {
    rgba[k] = src[k + (gpu->reads[i].bgra ? 2u : 0u)];
    rgba[k + 1u] = src[k + 1u];
    rgba[k + 2u] = src[k + (gpu->reads[i].bgra ? 0u : 2u)];
    rgba[k + 3u] = gpu->reads[i].opaque ? 255u : src[k + 3u];
  }
  gpu->reads[i].state = EK_VK_READ_FREE;
  return true;
}

void ek_gpu_read_free(ek_gpu_t *gpu, u32 ticket) {
  u32 i = ek_vk_read_slot(gpu, ticket);
  if (i == EK_GPU_READS) return;
  if (gpu->reads[i].state == EK_VK_READ_COPYING && !ek_vk_read_done(gpu, i)) gpu->reads[i].dropped = true;
  else gpu->reads[i].state = EK_VK_READ_FREE;
}

static void ek_vk_record_readback(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd, u32 index) {
  gpu->rb_requested = false;
  if (!gpu->can_read_back || gpu->rb_count >= 4u) return;
  ek_vk_texture_t *tex = ek_vk_texture(gpu, gpu->images[index]);
  u64 size = (u64)tex->extent.width * tex->extent.height * 4u;
  u32 slot = gpu->rb_tail;
  if (!ek_vk_host_buffer(gpu, &gpu->rb[slot].buffer, &gpu->rb[slot].memory, &gpu->rb[slot].data, &gpu->rb[slot].size, size)) return;
  ek_vk_copy_out(cmd, tex, gpu->rb[slot].buffer);
  VkFormat format = gpu->surface_format.format;
  gpu->rb[slot].extent = tex->extent;
  gpu->rb[slot].bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
  gpu->rb[slot].opaque = !gpu->transparent;
  gpu->rb[slot].tag = gpu->rb_req_tag;
  gpu->rb[slot].submit_id = gpu->frames_submitted;
  gpu->rb[slot].frame_slot = gpu->frame;
  gpu->rb_tail = (gpu->rb_tail + 1u) & 3u;
  gpu->rb_count++;
}

bool ek_gpu_readback_request(ek_gpu_t *gpu, u64 tag) {
  if (!gpu->can_read_back || gpu->rb_count >= 4u) return false;
  gpu->rb_requested = true;
  gpu->rb_req_tag = tag;
  return true;
}

bool ek_gpu_readback_acquire(ek_gpu_t *gpu, ek_gpu_readback_t *out, bool wait) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  *out = (ek_gpu_readback_t){0};
  if (!gpu->rb_count) return false;
  u32 slot = gpu->rb_head;
  bool done = gpu->frames_submitted > gpu->rb[slot].submit_id + gpu->frame_slots || // as ek_vk_read_done
              (gpu->in_frame && gpu->frame == gpu->rb[slot].frame_slot);
  if (!done) {
    VkFence fence = gpu->frames[gpu->rb[slot].frame_slot].done;
    if (wait) {
      EK_VK_CHECK(vk->WaitForFences(gpu->device, 1, &fence, VK_TRUE, UINT64_MAX));
    } else if (vk->GetFenceStatus(gpu->device, fence) != VK_SUCCESS) {
      return false;
    }
  }
  *out = (ek_gpu_readback_t){
    .pixels = gpu->rb[slot].data,
    .width = gpu->rb[slot].extent.width,
    .height = gpu->rb[slot].extent.height,
    .bgra = gpu->rb[slot].bgra,
    .opaque = gpu->rb[slot].opaque,
    .tag = gpu->rb[slot].tag,
  };
  return true;
}

void ek_gpu_readback_release(ek_gpu_t *gpu) {
  if (!gpu->rb_count) return;
  gpu->rb_head = (gpu->rb_head + 1u) & 3u;
  gpu->rb_count--;
}

void ek_gpu_readback_discard(ek_gpu_t *gpu) {
  gpu->rb_requested = false;
  gpu->rb_head = gpu->rb_tail = gpu->rb_count = 0;
}

static void ek_vk_close_timing(ek_gpu_cmd_t *cmd);

// Frame memory into its twin: recorded when the frame's commands are complete (how much they use is known then), run
// before them. False: there is none, shaders read what the CPU wrote.
static bool ek_vk_copy_frame(ek_gpu_t *gpu, ek_vk_frame_t *f) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  u64 used = EK_MIN(sp_atomic_u64_load(&f->cmd.transient_used, SP_ATOMIC_RELAXED), EK_GPU_TRANSIENT_BYTES);
  if (f->frame_buffer == f->transient || !used) return false;
  if (gpu->copy_queue) EK_VK_CHECK(vk->ResetCommandPool(gpu->device, f->copy_pool, 0)); // else the frame's pool, reset with it
  VkCommandBufferBeginInfo begin = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  EK_VK_CHECK(vk->BeginCommandBuffer(f->copy_cb, &begin));
  if (gpu->copy_times) { // the slot's last copy ended before its fence
    u32 query = (u32)(f - gpu->frames) * 2u;
    u64 ticks[2];
    if (f->copy_timed && vk->GetQueryPoolResults(gpu->device, gpu->copy_times, query, 2, sizeof(ticks), ticks, sizeof(u64),
                                                 VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      gpu->copy_ms = (f32)((f64)(ticks[1] - ticks[0]) * (f64)gpu->timestamp_period * 1e-6);
    }
    vk->ResetQueryPool(gpu->device, gpu->copy_times, query, 2);
    vk->CmdWriteTimestamp2(f->copy_cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu->copy_times, query);
  }
  VkBufferCopy region = { .size = used };
  vk->CmdCopyBuffer(f->copy_cb, f->transient, f->frame_buffer, 1, &region);
  if (gpu->copy_times) {
    vk->CmdWriteTimestamp2(f->copy_cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu->copy_times, (u32)(f - gpu->frames) * 2u + 1u);
    f->copy_timed = true;
  }
  if (!gpu->copy_queue) { // the semaphore does this between queues
    VkMemoryBarrier2 barrier = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
      .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
      .dstStageMask = EK_VK_FRAME_READERS,
      .dstAccessMask = VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
    };
    VkDependencyInfo dep = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier };
    vk->CmdPipelineBarrier2(f->copy_cb, &dep);
  }
  EK_VK_CHECK(vk->EndCommandBuffer(f->copy_cb));
  return true;
}

// What waits for a frame's image and its frame memory, and the command buffers to submit: the copy goes to its own
// queue here, or before the frame's commands on theirs.
typedef struct {
  VkSemaphoreSubmitInfo waits[2];
  u32 wait_count;
  VkCommandBufferSubmitInfo cbs[2];
  u32 cb_count;
} ek_vk_submit_t;

static ek_vk_submit_t ek_vk_submit_begin(ek_gpu_t *gpu, ek_vk_frame_t *f) {
  ek_vk_submit_t s = {0};
  if (ek_vk_copy_frame(gpu, f)) {
    VkCommandBufferSubmitInfo copy = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = f->copy_cb };
    if (gpu->copy_queue) {
      VkSemaphoreSubmitInfo signal = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = f->copied,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
      };
      VkSubmitInfo2 submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &copy,
                               .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal };
      EK_VK_CHECK(gpu->vk.QueueSubmit2(gpu->copy_queue, 1, &submit, VK_NULL_HANDLE));
      signal.stageMask = EK_VK_FRAME_READERS;
      s.waits[s.wait_count++] = signal;
    } else {
      s.cbs[s.cb_count++] = copy;
    }
  }
  s.cbs[s.cb_count++] = (VkCommandBufferSubmitInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = f->cmd.cb };
  return s;
}

void ek_gpu_frame_end(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  ek_vk_frame_t *f = &gpu->frames[gpu->frame];
  EK_ASSERT(cmd == &f->cmd);
  EK_ASSERT(!cmd->in_pass);

  gpu->in_frame = false;
  ek_vk_close_timing(cmd); // a run of dispatches at the end
  f->timed = cmd->timestamp_count;
  u32 index = gpu->image_index;
  if (gpu->acquired && gpu->shot_requested) ek_vk_record_screenshot(gpu, cmd, index);
  if (gpu->acquired && gpu->rb_requested) ek_vk_record_readback(gpu, cmd, index);
  ek_vk_record_reads(gpu, cmd);
  ek_vk_submit_t s = ek_vk_submit_begin(gpu, f);
  if (gpu->headless || !gpu->acquired) {
    EK_VK_CHECK(vk->EndCommandBuffer(cmd->cb));
    VkSubmitInfo2 submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = s.wait_count,
                             .pWaitSemaphoreInfos = s.waits, .commandBufferInfoCount = s.cb_count, .pCommandBufferInfos = s.cbs };
    EK_VK_CHECK(vk->QueueSubmit2(gpu->queue, 1, &submit, f->done));
    gpu->frame = (gpu->frame + 1) % gpu->frame_slots;
    gpu->frames_submitted++;
    return;
  }
  ek_vk_transition(&cmd->gpu->vk, cmd->cb, ek_vk_texture(gpu, gpu->images[index]), VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
  EK_VK_CHECK(vk->EndCommandBuffer(cmd->cb));

  s.waits[s.wait_count++] = (VkSemaphoreSubmitInfo){
    .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
    .semaphore = f->image_acquired,
    .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
  };
  VkSemaphoreSubmitInfo signal = {
    .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
    .semaphore = gpu->render_done[index],
    .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
  };
  VkSubmitInfo2 submit = {
    .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
    .waitSemaphoreInfoCount = s.wait_count,
    .pWaitSemaphoreInfos = s.waits,
    .commandBufferInfoCount = s.cb_count,
    .pCommandBufferInfos = s.cbs,
    .signalSemaphoreInfoCount = 1,
    .pSignalSemaphoreInfos = &signal,
  };
  EK_VK_CHECK(vk->QueueSubmit2(gpu->queue, 1, &submit, f->done));

  u64 id = ++gpu->present_next;
  VkPresentIdKHR present_id = { .sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR, .swapchainCount = 1, .pPresentIds = &id };
  VkPresentInfoKHR present = {
    .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
    .pNext = gpu->present_wait ? &present_id : NULL,
    .waitSemaphoreCount = 1,
    .pWaitSemaphores = &gpu->render_done[index],
    .swapchainCount = 1,
    .pSwapchains = &gpu->swapchain,
    .pImageIndices = &index,
  };
  VkResult r = vk->QueuePresentKHR(gpu->queue, &present);
  if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) gpu->present_last = id;
  if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
    gpu->swapchain_dirty = true;
  } else if (r != VK_SUCCESS) {
    EK_FATAL("gpu", "vkQueuePresentKHR failed: {}", sp_fmt_cstr(ek_vk_result_name(r)));
  }

  gpu->frame = (gpu->frame + 1) % gpu->frame_slots;
  gpu->frames_submitted++;
}

f32 ek_gpu_copy_time(ek_gpu_t *gpu) {
  return gpu->copy_ms;
}

f32 ek_gpu_frame_time(ek_gpu_t *gpu) {
  return gpu->frame_ms;
}

f32 ek_gpu_zone_time(ek_gpu_t *gpu, u32 zone) {
  return zone && zone < EK_GPU_ZONES ? gpu->zone_ms[zone] : 0.0f;
}

bool ek_gpu_integrated(ek_gpu_t *gpu) {
  return gpu->integrated;
}

ek_gpu_texture_h ek_gpu_swapchain_texture(ek_gpu_t *gpu) {
  EK_ASSERT(gpu->image_index < gpu->image_count);
  return gpu->images[gpu->image_index];
}

ek_gpu_format_t ek_gpu_swapchain_format(ek_gpu_t *gpu) {
  return ek_vk_format_from_vk(gpu->surface_format.format);
}

sp_str_t ek_gpu_shader_extension(ek_gpu_t *gpu) {
  (void)gpu;
  return sp_str_lit(".spv");
}

// ---------------------------------------------------------------------------
// Commands

ek_gpu_transient_t ek_gpu_transient_alloc(ek_gpu_cmd_t *cmd, u64 size) {
  // A size past the frame's memory fails before it is rounded (near 2^64 the rounding wraps, and so would the sum).
  u64 aligned = size <= EK_GPU_TRANSIENT_BYTES ? (size + EK_GPU_TRANSIENT_ALIGN - 1) & ~(u64)(EK_GPU_TRANSIENT_ALIGN - 1) : 0;
  u64 offset = aligned ? sp_atomic_u64_add(&cmd->transient_used, aligned, SP_ATOMIC_RELAXED) : 0;
  if (aligned == 0 || offset > EK_GPU_TRANSIENT_BYTES - aligned) {
    EK_LOG(EK_LOG_ERROR, "gpu", "transient memory full: {} bytes asked, {} per frame", sp_fmt_uint(size),
           sp_fmt_uint(EK_GPU_TRANSIENT_BYTES));
    return (ek_gpu_transient_t){0};
  }
  return (ek_gpu_transient_t){ .data = cmd->transient_data + offset, .offset = offset, .size = size };
}

// The layout sets are bound through: with bindless, its layout (sets 0 to 3), whose sets 0 to 2 are the bound
// pipelines' too. Binding a lower set through a layout without set 3 would disturb a bound set 3.
static VkPipelineLayout ek_vk_bind_layout(ek_gpu_t *gpu) {
  return gpu->bindless ? gpu->bindless_pipeline_layout : gpu->pipeline_layout;
}

// Group 0 as it stands (the current set, the last offsets), for draws inside a pass or dispatches outside.
static void ek_vk_bind_set0(ek_gpu_cmd_t *cmd) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  vk->CmdBindDescriptorSets(cmd->cb, cmd->in_pass ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE,
                            ek_vk_bind_layout(cmd->gpu), 0, 1, &cmd->set_current, 2, cmd->offsets);
}

void ek_gpu_bind(ek_gpu_cmd_t *cmd, ek_gpu_transient_t uniform, ek_gpu_transient_t storage) {
  EK_ASSERT(uniform.size <= EK_GPU_UNIFORM_RANGE && storage.size <= EK_GPU_STORAGE_RANGE);
  cmd->offsets[0] = (u32)uniform.offset;
  cmd->offsets[1] = (u32)storage.offset;
  ek_vk_bind_set0(cmd);
}

void ek_gpu_bind_buffers(ek_gpu_cmd_t *cmd, const ek_gpu_buffer_h buffers[EK_GPU_BOUND_BUFFERS]) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  ek_gpu_t *gpu = cmd->gpu;
  u32 key[EK_GPU_BOUND_BUFFERS], any = 0, hash = 2166136261u;
  for (u32 i = 0; i < EK_GPU_BOUND_BUFFERS; i++) {
    EK_ASSERT(!buffers[i].v || ek_pool_alive(&gpu->buffer_pool, buffers[i].v));
    key[i] = buffers[i].v;
    any |= key[i];
    hash = (hash ^ key[i]) * 16777619u;
  }
  VkDescriptorSet set = cmd->set;
  if (any) {
    ek_vk_buffer_set_t *c = &cmd->buffer_cache[hash % EK_VK_BUFFER_SET_CACHE];
    if (c->set && sp_mem_is_equal(c->handles, key, sizeof(key))) {
      set = c->set;
    } else {
      VkDescriptorSetAllocateInfo alloc = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool = cmd->buffer_sets, .descriptorSetCount = 1,
                                            .pSetLayouts = &gpu->set_layout };
      if (vk->AllocateDescriptorSets(gpu->device, &alloc, &set) != VK_SUCCESS) {
        if (!cmd->warned_buffer_sets) {
          cmd->warned_buffer_sets = true;
          EK_LOG(EK_LOG_ERROR, "gpu", "more than {} sets of bound buffers in a frame; later binds are dropped",
                 sp_fmt_uint(EK_VK_BUFFER_SETS));
        }
        return;
      }
      // The frame's own bindings 0 to 4, then the buffers.
      VkCopyDescriptorSet copy = { .sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, .srcSet = cmd->set, .srcBinding = 0,
                                   .dstSet = set, .dstBinding = 0, .descriptorCount = 1 };
      VkCopyDescriptorSet copies[5];
      for (u32 b = 0; b < 5; b++) {
        copies[b] = copy;
        copies[b].srcBinding = copies[b].dstBinding = b;
      }
      VkDescriptorBufferInfo infos[EK_GPU_BOUND_BUFFERS];
      VkWriteDescriptorSet writes[EK_GPU_BOUND_BUFFERS];
      for (u32 i = 0; i < EK_GPU_BOUND_BUFFERS; i++) {
        infos[i] = (VkDescriptorBufferInfo){ key[i] ? gpu->buffers[ek_handle_index(key[i])].buffer : gpu->empty.buffer, 0,
                                             VK_WHOLE_SIZE };
        writes[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set,
                                            .dstBinding = 5u + i, .descriptorCount = 1,
                                            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &infos[i] };
      }
      vk->UpdateDescriptorSets(gpu->device, EK_GPU_BOUND_BUFFERS, writes, 5, copies);
      c->set = set;
      EK_MEM_COPY(c->handles, key, sizeof(key));
    }
  }
  if (set == cmd->set_current) return;
  cmd->set_current = set;
  ek_vk_bind_set0(cmd);
}

// Closes a timed span left open (a run of dispatches): timestamps come in pairs, begin and end.
static void ek_vk_close_timing(ek_gpu_cmd_t *cmd) {
  if (!(cmd->timestamp_count & 1u)) return;
  cmd->gpu->vk.CmdWriteTimestamp2(cmd->cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, cmd->gpu->timestamps,
                                  cmd->timestamps + cmd->timestamp_count++);
}

// Compute's ordering (ek_gpu_dispatch): before a run of dispatches, what came earlier (draws reading what compute
// will write, copies writing what it will read) finishes; after each, its writes reach every later reader.
static void ek_vk_compute_barrier(ek_gpu_cmd_t *cmd, bool before) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  VkMemoryBarrier2 barrier = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
    .srcStageMask = before ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
    .srcAccessMask = before ? VK_ACCESS_2_MEMORY_WRITE_BIT : VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
    .dstStageMask = before ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
                           : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT |
                               VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
    .dstAccessMask = before ? VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
                            : VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                                VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT |
                                VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT, // uploads after it too
  };
  VkDependencyInfo dep = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier };
  vk->CmdPipelineBarrier2(cmd->cb, &dep);
}

void ek_gpu_zone(ek_gpu_cmd_t *cmd, u32 zone) {
  EK_ASSERT(zone < EK_GPU_ZONES);
  cmd->zone = zone < EK_GPU_ZONES ? zone : 0u;
}

// What comes before a dispatch: the barrier it waits at, and its zone's timestamp.
static void ek_vk_dispatch_begin(ek_gpu_cmd_t *cmd) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(!cmd->in_pass && cmd->gpu->in_frame);
  if (cmd->compute_waits) {
    ek_vk_compute_barrier(cmd, true);
    cmd->compute_waits = false;
  }
  // A run of dispatches is timed like a pass: opened here, closed by another zone's, the next pass or the frame's end.
  if ((cmd->timestamp_count & 1u) && cmd->span_zones[cmd->timestamp_count / 2u] != cmd->zone) ek_vk_close_timing(cmd);
  if (cmd->gpu->timestamps && !(cmd->timestamp_count & 1u) && cmd->timestamp_count + 2u <= EK_VK_TIMESTAMPS) {
    cmd->span_zones[cmd->timestamp_count / 2u] = (u8)cmd->zone;
    vk->CmdWriteTimestamp2(cmd->cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, cmd->gpu->timestamps,
                           cmd->timestamps + cmd->timestamp_count++);
  }
}

void ek_gpu_dispatch(ek_gpu_cmd_t *cmd, u32 x, u32 y, u32 z) {
  if (!x || !y || !z) return;
  ek_vk_dispatch_begin(cmd);
  cmd->gpu->vk.CmdDispatch(cmd->cb, x, y, z);
  ek_vk_compute_barrier(cmd, false);
}

void ek_gpu_dispatch_indirect(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset) {
  EK_ASSERT(ek_pool_alive(&cmd->gpu->buffer_pool, buffer.v) && !(offset & 3u));
  ek_vk_dispatch_begin(cmd);
  cmd->gpu->vk.CmdDispatchIndirect(cmd->cb, cmd->gpu->buffers[ek_handle_index(buffer.v)].buffer, offset);
  ek_vk_compute_barrier(cmd, false);
}

// Earlier frames' shader reads (and earlier uploads) finish before the copy;
// the copy finishes before later shader reads. One memory barrier each way:
// queue order makes the first one cover frames already submitted.
static void ek_vk_upload_barrier(const ek_vk_device_fns_t *vk, VkCommandBuffer cb, bool before) {
  // Buffers are read by shaders, as indices and as dispatch arguments.
  VkPipelineStageFlags2 readers = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
  VkMemoryBarrier2 barrier = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
    .srcStageMask = before ? readers | VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_COPY_BIT,
    .srcAccessMask = before ? VK_ACCESS_2_TRANSFER_WRITE_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT,
    .dstStageMask = before ? VK_PIPELINE_STAGE_2_COPY_BIT : readers,
    .dstAccessMask = before ? VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT // read: a buffer that grows
                            : VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | // a dispatch may write what was just uploaded
                                  VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
  };
  VkDependencyInfo dep = { .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier };
  vk->CmdPipelineBarrier2(cb, &dep);
}

bool ek_gpu_texture_upload(ek_gpu_cmd_t *cmd, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                           ek_gpu_transient_t src) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  ek_gpu_t *gpu = cmd->gpu;
  EK_ASSERT(!cmd->in_pass && gpu->in_frame);
  EK_ASSERT(ek_pool_alive(&gpu->texture_pool, texture.v));
  ek_vk_texture_t *tex = ek_vk_texture(gpu, texture);
  u64 size = (u64)width * height * ek_gpu_format_bytes(tex->format);
  if (tex->swapchain || tex->depth || tex->samples > 1 || !width || !height || x > tex->extent.width ||
      y > tex->extent.height || width > tex->extent.width - x || height > tex->extent.height - y || !src.data ||
      src.size < size) {
    return false;
  }
  // The layout transition's barrier waits for earlier frames' sampling.
  ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy region = {
    .bufferOffset = src.offset,
    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
    .imageOffset = { (s32)x, (s32)y, 0 },
    .imageExtent = { width, height, 1 },
  };
  ek_vk_frame_t *f = &gpu->frames[gpu->frame];
  vk->CmdCopyBufferToImage(cmd->cb, f->transient, tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  return true;
}

bool ek_gpu_buffer_upload(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset, ek_gpu_transient_t src) {
  return ek_gpu_buffer_upload_regions(cmd, buffer, &(ek_gpu_buffer_region_t){ .src = src, .offset = offset }, 1);
}

bool ek_gpu_buffer_upload_regions(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, const ek_gpu_buffer_region_t *regions,
                                  u32 count) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  ek_gpu_t *gpu = cmd->gpu;
  EK_ASSERT(!cmd->in_pass && gpu->in_frame);
  EK_ASSERT(ek_pool_alive(&gpu->buffer_pool, buffer.v));
  ek_vk_buffer_t *b = &gpu->buffers[ek_handle_index(buffer.v)];
  for (u32 i = 0; i < count; i++) {
    u64 size = regions[i].src.size, offset = regions[i].offset;
    if (!regions[i].src.data || !size || size % 4u || offset % 4u || offset > b->size || size > b->size - offset) return false;
  }
  if (!count) return true;
  ek_vk_frame_t *f = &gpu->frames[gpu->frame];
  ek_vk_upload_barrier(vk, cmd->cb, true);
  VkBufferCopy copies[128];
  for (u32 i = 0, n = 0; i < count; i++) {
    copies[n++] = (VkBufferCopy){ .srcOffset = regions[i].src.offset, .dstOffset = regions[i].offset, .size = regions[i].src.size };
    if (n == EK_ARRAY_COUNT(copies) || i + 1u == count) {
      vk->CmdCopyBuffer(cmd->cb, f->transient, b->buffer, n, copies);
      n = 0;
    }
  }
  ek_vk_upload_barrier(vk, cmd->cb, false);
  return true;
}

void ek_gpu_pass_begin(ek_gpu_cmd_t *cmd, const ek_gpu_pass_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(!cmd->in_pass);
  EK_ASSERT(desc->color_count <= EK_GPU_MAX_COLOR_TARGETS && (desc->color_count > 0 || desc->depth.texture.v));

  const VkAttachmentLoadOp load_ops[] = {
    [EK_GPU_LOAD_CLEAR] = VK_ATTACHMENT_LOAD_OP_CLEAR,
    [EK_GPU_LOAD_LOAD] = VK_ATTACHMENT_LOAD_OP_LOAD,
    [EK_GPU_LOAD_DONT_CARE] = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
  };
  const VkAttachmentStoreOp store_ops[] = {
    [EK_GPU_STORE_STORE] = VK_ATTACHMENT_STORE_OP_STORE,
    [EK_GPU_STORE_DONT_CARE] = VK_ATTACHMENT_STORE_OP_DONT_CARE,
  };

  ek_gpu_t *gpu = cmd->gpu;
  VkRenderingAttachmentInfo colors[EK_GPU_MAX_COLOR_TARGETS];
  VkExtent2D extent = { UINT32_MAX, UINT32_MAX };
  cmd->target_count = 0;
  for (u32 i = 0; i < desc->color_count; i++) {
    const ek_gpu_color_target_t *target = &desc->colors[i];
    ek_vk_texture_t *tex = ek_vk_texture(gpu, target->texture);
    EK_ASSERT(!tex->depth);
    ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    colors[i] = (VkRenderingAttachmentInfo){
      .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView = tex->view,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .loadOp = load_ops[target->load],
      .storeOp = store_ops[target->store],
      .clearValue.color.float32 = { target->clear.r, target->clear.g, target->clear.b, target->clear.a },
    };
    if (target->resolve.v) {
      ek_vk_texture_t *res = ek_vk_texture(gpu, target->resolve);
      EK_ASSERT(tex->samples > 1 && res->samples <= 1 && !res->depth);
      EK_ASSERT(res->extent.width == tex->extent.width && res->extent.height == tex->extent.height);
      ek_vk_transition(&cmd->gpu->vk, cmd->cb, res, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      colors[i].resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
      colors[i].resolveImageView = res->view;
      colors[i].resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      cmd->targets[cmd->target_count++] = target->resolve;
    }
    cmd->targets[cmd->target_count++] = target->texture;
    extent.width = EK_MIN(extent.width, tex->extent.width);
    extent.height = EK_MIN(extent.height, tex->extent.height);
  }
  VkRenderingAttachmentInfo depth = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
  if (desc->depth.texture.v) {
    ek_vk_texture_t *tex = ek_vk_texture(gpu, desc->depth.texture);
    EK_ASSERT(tex->depth);
    ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    depth.imageView = tex->view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = load_ops[desc->depth.load];
    depth.storeOp = store_ops[desc->depth.store];
    depth.clearValue.depthStencil.depth = desc->depth.clear;
    cmd->targets[cmd->target_count++] = desc->depth.texture;
    extent.width = EK_MIN(extent.width, tex->extent.width);
    extent.height = EK_MIN(extent.height, tex->extent.height);
  }

  cmd->extent = extent;
  cmd->bound_textures = cmd->bound_samplers = VK_NULL_HANDLE;
  cmd->bound_bindless = false;
  cmd->set_current = cmd->set; // no bound buffers
  cmd->offsets[0] = cmd->offsets[1] = 0;
  VkRenderingInfo info = {
    .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
    .renderArea = { { 0, 0 }, extent },
    .layerCount = 1,
    .colorAttachmentCount = desc->color_count,
    .pColorAttachments = colors,
    .pDepthAttachment = desc->depth.texture.v ? &depth : NULL,
  };
  ek_vk_close_timing(cmd); // a run of dispatches before it
  if (cmd->gpu->timestamps && cmd->timestamp_count + 2u <= EK_VK_TIMESTAMPS) { // after the work before (and waits)
    cmd->span_zones[cmd->timestamp_count / 2u] = 0;
    vk->CmdWriteTimestamp2(cmd->cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, cmd->gpu->timestamps,
                           cmd->timestamps + cmd->timestamp_count++);
  }
  vk->CmdBeginRendering(cmd->cb, &info);

  // Vulkan's clip space is y-down; a negative-height viewport makes it y-up
  // like D3D, Metal and WebGPU, so shaders are the same on every backend.
  VkViewport viewport = {
    .x = 0.0f,
    .y = (f32)extent.height,
    .width = (f32)extent.width,
    .height = -(f32)extent.height,
    .minDepth = 0.0f,
    .maxDepth = 1.0f,
  };
  VkRect2D scissor = { { 0, 0 }, extent };
  vk->CmdSetViewport(cmd->cb, 0, 1, &viewport);
  vk->CmdSetScissor(cmd->cb, 0, 1, &scissor);
  cmd->in_pass = true;
}

void ek_gpu_pass_end(ek_gpu_cmd_t *cmd) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass);
  vk->CmdEndRendering(cmd->cb);
  cmd->in_pass = false;
  cmd->set_current = cmd->set;
  cmd->compute_waits = true; // its draws read what a later dispatch may write
  if (cmd->timestamp_count & 1u) {
    vk->CmdWriteTimestamp2(cmd->cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, cmd->gpu->timestamps,
                           cmd->timestamps + cmd->timestamp_count++);
  }
  // Texture targets are left ready to sample (ek_gpu.h's promise); swapchain
  // images and multisampled targets stay as they are.
  for (u32 i = 0; i < cmd->target_count; i++) {
    ek_vk_texture_t *tex = ek_vk_texture(cmd->gpu, cmd->targets[i]);
    if (!tex->swapchain && tex->samples <= 1) ek_vk_transition(&cmd->gpu->vk, cmd->cb, tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  cmd->target_count = 0;
}

void ek_gpu_bind_textures(ek_gpu_cmd_t *cmd, const ek_gpu_texture_h textures[EK_GPU_TEXTURE_SLOTS],
                          const ek_gpu_sampler_h samplers[EK_GPU_TEXTURE_SLOTS]) {
  ek_gpu_texture_bindings_t b = {0};
  EK_MEM_COPY(b.textures, textures, sizeof(b.textures));
  EK_MEM_COPY(b.samplers, samplers, sizeof(b.samplers));
  ek_gpu_bind_textures_pro(cmd, &b);
}

// A frame's set of one kind (group 1 textures, group 2 samplers) for these handles: found by hash, else made.
static VkDescriptorSet ek_vk_slot_set(ek_gpu_cmd_t *cmd, ek_vk_set_cache_t *cache, VkDescriptorSetLayout layout,
                                      const u32 *key, u32 count, bool samplers) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  ek_gpu_t *gpu = cmd->gpu;
  u32 hash = 2166136261u;
  for (u32 i = 0; i < count; i++) hash = (hash ^ key[i]) * 16777619u;
  ek_vk_set_cache_t *c = &cache[hash % EK_VK_SET_CACHE];
  if (c->set && sp_mem_is_equal(c->handles, key, count * sizeof(u32))) return c->set;
  VkDescriptorSetAllocateInfo alloc = {
    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
    .descriptorPool = cmd->texture_sets,
    .descriptorSetCount = 1,
    .pSetLayouts = &layout,
  };
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (vk->AllocateDescriptorSets(gpu->device, &alloc, &set) != VK_SUCCESS) {
    if (!cmd->warned_sets) {
      cmd->warned_sets = true;
      EK_LOG(EK_LOG_ERROR, "gpu", "more than {} texture sets in a frame; later binds are dropped",
             sp_fmt_uint(EK_VK_TEXTURE_SETS));
    }
    return VK_NULL_HANDLE;
  }
  VkDescriptorImageInfo infos[EK_VK_TEXTURE_BINDINGS];
  VkWriteDescriptorSet writes[EK_VK_TEXTURE_BINDINGS];
  for (u32 i = 0; i < count; i++) {
    if (samplers) {
      infos[i] = (VkDescriptorImageInfo){ .sampler = gpu->samplers[ek_handle_index(key[i])].sampler };
    } else {
      ek_vk_texture_t *tex = ek_vk_texture(gpu, (ek_gpu_texture_h){ key[i] });
      EK_ASSERT(tex->samples <= 1 && (i >= EK_GPU_TEXTURE_SLOTS || !tex->depth));
      infos[i] = (VkDescriptorImageInfo){ .imageView = tex->view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    }
    writes[i] = (VkWriteDescriptorSet){
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = set,
      .dstBinding = i,
      .descriptorCount = 1,
      .descriptorType = samplers ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
      .pImageInfo = &infos[i],
    };
  }
  vk->UpdateDescriptorSets(gpu->device, count, writes, 0, NULL);
  c->set = set;
  EK_MEM_COPY(c->handles, key, count * sizeof(u32));
  return set;
}

void ek_gpu_bind_textures_pro(ek_gpu_cmd_t *cmd, const ek_gpu_texture_bindings_t *bindings) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass);
  ek_gpu_t *gpu = cmd->gpu;
  u32 textures[EK_VK_TEXTURE_BINDINGS], samplers[EK_VK_SAMPLER_BINDINGS];
  for (u32 i = 0; i < EK_GPU_TEXTURE_SLOTS; i++) {
    EK_ASSERT(ek_pool_alive(&gpu->texture_pool, bindings->textures[i].v) &&
              ek_pool_alive(&gpu->sampler_pool, bindings->samplers[i].v));
    textures[i] = bindings->textures[i].v;
    samplers[i] = bindings->samplers[i].v;
  }
  ek_gpu_texture_h depth = bindings->depth.v ? bindings->depth : gpu->default_depth;
  ek_gpu_sampler_h depth_sampler = bindings->depth_sampler.v ? bindings->depth_sampler : gpu->default_compare;
  EK_ASSERT(ek_pool_alive(&gpu->texture_pool, depth.v) && ek_pool_alive(&gpu->sampler_pool, depth_sampler.v));
  EK_ASSERT(ek_vk_texture(gpu, depth)->depth && ek_vk_texture(gpu, depth)->samples <= 1);
  textures[EK_GPU_TEXTURE_SLOTS] = depth.v;
  samplers[EK_GPU_TEXTURE_SLOTS] = depth_sampler.v;
  for (u32 i = 0; i < EK_GPU_RAW_SLOTS; i++) {
    ek_gpu_texture_h raw = bindings->raw[i].v ? bindings->raw[i] : gpu->default_depth;
    EK_ASSERT(ek_pool_alive(&gpu->texture_pool, raw.v));
    textures[EK_GPU_TEXTURE_SLOTS + 1u + i] = raw.v;
  }
  VkDescriptorSet t = ek_vk_slot_set(cmd, cmd->texture_cache, gpu->texture_layout, textures, EK_VK_TEXTURE_BINDINGS, false);
  VkDescriptorSet s = ek_vk_slot_set(cmd, cmd->sampler_cache, gpu->sampler_layout, samplers, EK_VK_SAMPLER_BINDINGS, true);
  if (!t || !s) return;
  // Samplers change rarely: most binds are one set.
  if (t != cmd->bound_textures && s != cmd->bound_samplers) {
    VkDescriptorSet both[2] = { t, s };
    vk->CmdBindDescriptorSets(cmd->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, ek_vk_bind_layout(gpu), 1, 2, both, 0, NULL);
  } else if (t != cmd->bound_textures) {
    vk->CmdBindDescriptorSets(cmd->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, ek_vk_bind_layout(gpu), 1, 1, &t, 0, NULL);
  } else if (s != cmd->bound_samplers) {
    vk->CmdBindDescriptorSets(cmd->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, ek_vk_bind_layout(gpu), 2, 1, &s, 0, NULL);
  }
  cmd->bound_textures = t;
  cmd->bound_samplers = s;
}

bool ek_gpu_bindless(ek_gpu_t *gpu) {
  return gpu->bindless;
}

u32 ek_gpu_texture_index(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  if (!ek_pool_alive(&gpu->texture_pool, texture.v)) return 0;
  u32 place = ek_vk_texture(gpu, texture)->bindless;
  return place ? place - 1u : 0u;
}

u32 ek_gpu_sampler_index(ek_gpu_t *gpu, ek_gpu_sampler_h sampler) {
  (void)gpu;
  return ek_handle_index(sampler.v);
}

void ek_gpu_bind_bindless(ek_gpu_cmd_t *cmd) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass && cmd->gpu->bindless);
  if (cmd->bound_bindless) return;
  vk->CmdBindDescriptorSets(cmd->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, cmd->gpu->bindless_pipeline_layout, 3, 1,
                          &cmd->gpu->bindless_set, 0, NULL);
  cmd->bound_bindless = true;
}

void ek_gpu_set_viewport(ek_gpu_cmd_t *cmd, s32 x, s32 y, u32 width, u32 height) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass);
  // Flipped like the pass's (y-up clip space): its top edge at y.
  VkViewport v = { .x = (f32)x, .y = (f32)y + (f32)height, .width = (f32)width, .height = -(f32)height,
                   .minDepth = 0.0f, .maxDepth = 1.0f };
  vk->CmdSetViewport(cmd->cb, 0, 1, &v);
}

void ek_gpu_set_scissor(ek_gpu_cmd_t *cmd, s32 x, s32 y, u32 width, u32 height) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass);
  // Clamped to the pass: Vulkan wants a non-negative offset.
  s64 x0 = EK_MAX((s64)x, 0), y0 = EK_MAX((s64)y, 0);
  s64 x1 = EK_MIN((s64)x + (s64)width, (s64)cmd->extent.width), y1 = EK_MIN((s64)y + (s64)height, (s64)cmd->extent.height);
  VkRect2D r = { { (s32)x0, (s32)y0 }, { (u32)EK_MAX(x1 - x0, 0), (u32)EK_MAX(y1 - y0, 0) } };
  vk->CmdSetScissor(cmd->cb, 0, 1, &r);
}

void ek_gpu_set_pipeline(ek_gpu_cmd_t *cmd, ek_gpu_pipeline_h pipeline) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(ek_pool_alive(&cmd->gpu->pipeline_pool, pipeline.v));
  const ek_vk_pipeline_t *p = &cmd->gpu->pipelines[ek_handle_index(pipeline.v)];
  EK_ASSERT(p->compute == !cmd->in_pass && "render pipelines inside passes, compute pipelines outside");
  vk->CmdBindPipeline(cmd->cb, p->compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);
}

void ek_gpu_draw(ek_gpu_cmd_t *cmd, u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass);
  EK_ASSERT(first_instance == 0);
  vk->CmdDraw(cmd->cb, vertex_count, instance_count, first_vertex, first_instance);
}

void ek_gpu_set_index_buffer(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset, ek_gpu_index_t type) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass && offset % 4u == 0);
  ek_gpu_t *gpu = cmd->gpu;
  VkBuffer b = gpu->frames[gpu->frame].frame_buffer;
  if (buffer.v) {
    EK_ASSERT(ek_pool_alive(&gpu->buffer_pool, buffer.v));
    b = gpu->buffers[ek_handle_index(buffer.v)].buffer;
  }
  vk->CmdBindIndexBuffer(cmd->cb, b, offset, type == EK_GPU_INDEX_U16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}

void ek_gpu_draw_indexed(ek_gpu_cmd_t *cmd, u32 index_count, u32 instance_count, u32 first_index, s32 base_vertex) {
  const ek_vk_device_fns_t *vk = &cmd->gpu->vk;
  EK_ASSERT(cmd->in_pass);
  EK_ASSERT(base_vertex == 0);
  vk->CmdDrawIndexed(cmd->cb, index_count, instance_count, first_index, base_vertex, 0);
}

#if !defined(EK_NO_VIDEO)
#include "gpu/vulkan/ek_gpu_vulkan_video.c"
#endif
