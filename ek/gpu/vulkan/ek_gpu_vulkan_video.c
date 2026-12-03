// Vulkan Video H.264 hardware encoder (VK_KHR_video_queue +
// VK_KHR_video_encode_queue + VK_KHR_video_encode_h264).
//
// Unity fragment included at the end of ek/gpu/vulkan/ek_gpu_vulkan.c.
// Encodes planar I420 frames into Annex B H.264 NALUs (with driver-generated
// SPS + PPS prepended on IDR keyframes) on the GPU's dedicated video encode
// queue, leaving the graphics queue untouched. Fails gracefully (returns NULL
// or false) on any driver limitation so ek_capture_api falls back to minih264e.

#define EK_VK_VIDEO_MAX_MEM_BINDS 16u
#define EK_VK_VIDEO_MAX_HEADERS   512u

struct ek_gpu_video_enc {
  ek_gpu_t *gpu;
  u32 width, height;
  u32 coded_w, coded_h;
  u32 gop;
  s32 qp;
  u32 frame_idx;
  u32 idr_id;
  u32 dpb_cur;      // 0 or 1: ping-pong DPB slot for IPPP
  bool dpb_active[2];
  bool session_reset;
  bool src_linear;
  bool src_ready;
  bool dpb_ready;
  bool use_const_qp;
  bool use_cabac;
  StdVideoH264ProfileIdc profile_idc;

  VkVideoSessionKHR session;
  VkDeviceMemory session_mem[EK_VK_VIDEO_MAX_MEM_BINDS];
  u32 session_mem_count;
  VkVideoSessionParametersKHR params;

  // Source NV12 image (linear host-mapped or optimal + staging transfer).
  VkImage src_image;
  VkDeviceMemory src_mem;
  VkImageView src_view;
  u8 *src_mapped;
  VkSubresourceLayout src_layout_y;
  VkSubresourceLayout src_layout_uv;
  VkBuffer staging_buf;
  VkDeviceMemory staging_mem;
  u8 *staging_mapped;
  VkCommandPool xfer_pool;
  VkCommandBuffer xfer_cb;
  VkSemaphore xfer_done;

  // 2-slot DPB image (2 array layers, 1 view per slot).
  VkImage dpb_image;
  VkDeviceMemory dpb_mem;
  VkImageView dpb_views[2];

  // Bitstream output buffer (host-visible + host-coherent).
  VkBuffer dst_buf;
  VkDeviceMemory dst_mem;
  u8 *dst_mapped;
  u64 dst_size;

  // Encode commands, synchronization and feedback query pool.
  VkCommandPool enc_pool;
  VkCommandBuffer enc_cb;
  VkFence enc_fence;
  VkQueryPool query_pool;

  // Cached Annex B SPS + PPS NALUs returned by the driver.
  u8 headers[EK_VK_VIDEO_MAX_HEADERS];
  u32 headers_len;

  // Contiguous CPU slice returned to ek_mp4_video (SPS+PPS + slice on IDR).
  u8 *out_buf;
  u64 out_cap;
};

bool ek_gpu_video_encode_supported(ek_gpu_t *gpu) {
  return gpu && gpu->video_encode_supported && gpu->video_encode_queue != VK_NULL_HANDLE;
}

static StdVideoH264LevelIdc ek_vk_video_pick_level(u32 coded_w, u32 coded_h, f32 fps) {
  u64 mbs = (u64)(coded_w / 16u) * (u64)(coded_h / 16u);
  u64 mbps = (u64)((f64)mbs * (f64)(fps > 1.0f ? fps : 60.0f));
  if (mbs <= 1620u && mbps <= 40500u) return STD_VIDEO_H264_LEVEL_IDC_3_0;
  if (mbs <= 3600u && mbps <= 108000u) return STD_VIDEO_H264_LEVEL_IDC_3_1;
  if (mbs <= 5120u && mbps <= 216000u) return STD_VIDEO_H264_LEVEL_IDC_3_2;
  if (mbs <= 8192u && mbps <= 245760u) return STD_VIDEO_H264_LEVEL_IDC_4_0;
  if (mbs <= 8704u && mbps <= 522240u) return STD_VIDEO_H264_LEVEL_IDC_4_2;
  if (mbs <= 22080u && mbps <= 589824u) return STD_VIDEO_H264_LEVEL_IDC_5_0;
  if (mbs <= 36864u && mbps <= 983040u) return STD_VIDEO_H264_LEVEL_IDC_5_1;
  return STD_VIDEO_H264_LEVEL_IDC_5_2;
}

static void ek_vk_video_pack_nv12(const u8 *y, const u8 *u, const u8 *v, u32 w, u32 h, u32 cw, u32 ch,
                                  u8 *dst_y, u64 stride_y, u8 *dst_uv, u64 stride_uv) {
  for (u32 row = 0; row < ch; row++) {
    u32 sy = row < h ? row : h - 1u;
    const u8 *src = y + (u64)sy * w;
    u8 *dst = dst_y + (u64)row * stride_y;
    EK_MEM_COPY(dst, src, w);
    if (cw > w) EK_MEM_SET(dst + w, src[w - 1u], cw - w);
  }
  u32 uw = w / 2u, uh = h / 2u, cuw = cw / 2u, cuh = ch / 2u;
  for (u32 row = 0; row < cuh; row++) {
    u32 sy = row < uh ? row : uh - 1u;
    const u8 *su = u + (u64)sy * uw;
    const u8 *sv = v + (u64)sy * uw;
    u8 *dst = dst_uv + (u64)row * stride_uv;
    for (u32 x = 0; x < uw; x++) {
      dst[x * 2u] = su[x];
      dst[x * 2u + 1u] = sv[x];
    }
    u8 lu = su[uw - 1u], lv = sv[uw - 1u];
    for (u32 x = uw; x < cuw; x++) {
      dst[x * 2u] = lu;
      dst[x * 2u + 1u] = lv;
    }
  }
}

static bool ek_vk_video_find_nv12(ek_gpu_t *gpu, const VkVideoProfileInfoKHR *profile, VkImageUsageFlags usage,
                                  bool prefer_linear, VkImageTiling *out_tiling, VkImageCreateFlags *out_flags) {
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  VkVideoProfileListInfoKHR list = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR,
    .profileCount = 1,
    .pProfiles = profile,
  };
  VkPhysicalDeviceVideoFormatInfoKHR info = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR,
    .pNext = &list,
    .imageUsage = usage,
  };
  u32 count = 0;
  if (vki->GetPhysicalDeviceVideoFormatPropertiesKHR(gpu->physical, &info, &count, NULL) != VK_SUCCESS || !count) {
    return false;
  }
  if (count > 32u) count = 32u;
  VkVideoFormatPropertiesKHR props[32];
  for (u32 i = 0; i < count; i++) {
    props[i] = (VkVideoFormatPropertiesKHR){ .sType = VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR };
  }
  if (vki->GetPhysicalDeviceVideoFormatPropertiesKHR(gpu->physical, &info, &count, props) != VK_SUCCESS) return false;
  bool found = false;
  for (u32 i = 0; i < count; i++) {
    if (props[i].format != VK_FORMAT_G8_B8R8_2PLANE_420_UNORM) continue;
    if (prefer_linear && props[i].imageTiling == VK_IMAGE_TILING_LINEAR) {
      *out_tiling = VK_IMAGE_TILING_LINEAR;
      *out_flags = props[i].imageCreateFlags;
      return true;
    }
    if (!found) {
      *out_tiling = props[i].imageTiling;
      *out_flags = props[i].imageCreateFlags;
      found = true;
    }
  }
  return found;
}

void ek_gpu_video_enc_destroy(ek_gpu_video_enc_t *enc) {
  const ek_vk_device_fns_t *vk = &enc->gpu->vk;
  if (!enc || !enc->gpu || !enc->gpu->device) return;
  VkDevice dev = enc->gpu->device;
  if (enc->enc_fence) vk->WaitForFences(dev, 1, &enc->enc_fence, VK_TRUE, 2000000000ull);
  if (enc->query_pool) vk->DestroyQueryPool(dev, enc->query_pool, NULL);
  if (enc->enc_fence) vk->DestroyFence(dev, enc->enc_fence, NULL);
  if (enc->enc_pool) vk->DestroyCommandPool(dev, enc->enc_pool, NULL);
  if (enc->xfer_done) vk->DestroySemaphore(dev, enc->xfer_done, NULL);
  if (enc->xfer_pool) vk->DestroyCommandPool(dev, enc->xfer_pool, NULL);
  if (enc->dst_mapped && enc->dst_mem) vk->UnmapMemory(dev, enc->dst_mem);
  if (enc->dst_buf) vk->DestroyBuffer(dev, enc->dst_buf, NULL);
  if (enc->dst_mem) vk->FreeMemory(dev, enc->dst_mem, NULL);
  if (enc->staging_mapped && enc->staging_mem) vk->UnmapMemory(dev, enc->staging_mem);
  if (enc->staging_buf) vk->DestroyBuffer(dev, enc->staging_buf, NULL);
  if (enc->staging_mem) vk->FreeMemory(dev, enc->staging_mem, NULL);
  for (u32 i = 0; i < 2u; i++) {
    if (enc->dpb_views[i]) vk->DestroyImageView(dev, enc->dpb_views[i], NULL);
  }
  if (enc->dpb_image) vk->DestroyImage(dev, enc->dpb_image, NULL);
  if (enc->dpb_mem) vk->FreeMemory(dev, enc->dpb_mem, NULL);
  if (enc->src_view) vk->DestroyImageView(dev, enc->src_view, NULL);
  if (enc->src_mapped && enc->src_mem) vk->UnmapMemory(dev, enc->src_mem);
  if (enc->src_image) vk->DestroyImage(dev, enc->src_image, NULL);
  if (enc->src_mem) vk->FreeMemory(dev, enc->src_mem, NULL);
  if (enc->params) vk->DestroyVideoSessionParametersKHR(dev, enc->params, NULL);
  if (enc->session) vk->DestroyVideoSessionKHR(dev, enc->session, NULL);
  for (u32 i = 0; i < enc->session_mem_count; i++) {
    if (enc->session_mem[i]) vk->FreeMemory(dev, enc->session_mem[i], NULL);
  }
  enc->gpu = NULL;
}

ek_gpu_video_enc_t *ek_gpu_video_enc_create(ek_gpu_t *gpu, ek_arena_t *arena, const ek_gpu_video_enc_desc_t *desc) {
  const ek_vk_device_fns_t *vk = &gpu->vk;
  const ek_vk_instance_fns_t *vki = &gpu->vki;
  if (!ek_gpu_video_encode_supported(gpu) || !arena || !desc) return NULL;
  if (desc->width < 16u || desc->height < 16u || (desc->width & 1u) || (desc->height & 1u)) return NULL;

  // Probe MAIN profile first, then BASELINE.
  StdVideoH264ProfileIdc profiles[2] = { STD_VIDEO_H264_PROFILE_IDC_MAIN, STD_VIDEO_H264_PROFILE_IDC_BASELINE };
  VkVideoEncodeH264ProfileInfoKHR h264_profile = { .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_PROFILE_INFO_KHR };
  VkVideoEncodeUsageInfoKHR usage_info = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_USAGE_INFO_KHR,
    .pNext = &h264_profile,
    .videoUsageHints = VK_VIDEO_ENCODE_USAGE_RECORDING_BIT_KHR,
    .videoContentHints = VK_VIDEO_ENCODE_CONTENT_RENDERED_BIT_KHR,
    .tuningMode = VK_VIDEO_ENCODE_TUNING_MODE_LOW_LATENCY_KHR,
  };
  VkVideoProfileInfoKHR profile = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR,
    .pNext = &usage_info,
    .videoCodecOperation = VK_VIDEO_CODEC_OPERATION_ENCODE_H264_BIT_KHR,
    .chromaSubsampling = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
    .lumaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR,
    .chromaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR,
  };
  VkVideoEncodeH264CapabilitiesKHR h264_caps = { .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_CAPABILITIES_KHR };
  VkVideoEncodeCapabilitiesKHR enc_caps = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_CAPABILITIES_KHR,
    .pNext = &h264_caps,
  };
  VkVideoCapabilitiesKHR caps = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR,
    .pNext = &enc_caps,
  };

  bool profile_ok = false;
  for (u32 p = 0; p < 2u; p++) {
    h264_profile.stdProfileIdc = profiles[p];
    if (vki->GetPhysicalDeviceVideoCapabilitiesKHR(gpu->physical, &profile, &caps) == VK_SUCCESS) {
      profile_ok = true;
      break;
    }
  }
  if (!profile_ok) return NULL;
  if (caps.maxDpbSlots < 2u || caps.maxActiveReferencePictures < 1u) return NULL;

  u32 gran_w = EK_MAX(16u, caps.pictureAccessGranularity.width);
  u32 gran_h = EK_MAX(16u, caps.pictureAccessGranularity.height);
  u32 coded_w = ((desc->width + gran_w - 1u) / gran_w) * gran_w;
  u32 coded_h = ((desc->height + gran_h - 1u) / gran_h) * gran_h;
  if (coded_w < caps.minCodedExtent.width || coded_h < caps.minCodedExtent.height ||
      coded_w > caps.maxCodedExtent.width || coded_h > caps.maxCodedExtent.height) {
    return NULL;
  }

  VkImageTiling src_tiling = VK_IMAGE_TILING_OPTIMAL, dpb_tiling = VK_IMAGE_TILING_OPTIMAL;
  VkImageCreateFlags src_flags = 0, dpb_flags = 0;
  if (!ek_vk_video_find_nv12(gpu, &profile, VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR, true, &src_tiling, &src_flags)) {
    return NULL;
  }
  if (!ek_vk_video_find_nv12(gpu, &profile, VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR, false, &dpb_tiling, &dpb_flags)) {
    return NULL;
  }
  bool src_linear = src_tiling == VK_IMAGE_TILING_LINEAR;
  if (!src_linear && !gpu->video_transfer_queue) {
    // Optimal tiling requires a dedicated transfer queue so the encoder thread never touches gpu->queue.
    return NULL;
  }

  ek_gpu_video_enc_t *enc = EK_PUSH(arena, ek_gpu_video_enc_t);
  enc->gpu = gpu;
  enc->width = desc->width;
  enc->height = desc->height;
  enc->coded_w = coded_w;
  enc->coded_h = coded_h;
  enc->gop = desc->gop ? desc->gop : 60u;
  enc->src_linear = src_linear;
  enc->profile_idc = h264_profile.stdProfileIdc;
  u32 q = desc->quality ? EK_CLAMP(desc->quality, 1u, 100u) : 70u;
  s32 qp = 51 - (s32)((q - 1u) * 37u / 99u); // 1 -> 51, 70 -> 25, 100 -> 14
  enc->qp = EK_CLAMP(qp, h264_caps.minQp > 0 ? h264_caps.minQp : 12, h264_caps.maxQp > 0 ? h264_caps.maxQp : 51);
  enc->use_const_qp = (enc_caps.rateControlModes & VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR) != 0;
  enc->use_cabac = (enc->profile_idc == STD_VIDEO_H264_PROFILE_IDC_MAIN) &&
                   ((h264_caps.stdSyntaxFlags & VK_VIDEO_ENCODE_H264_STD_ENTROPY_CODING_MODE_FLAG_SET_BIT_KHR) != 0);

  VkDevice dev = gpu->device;
  f32 fps = desc->fps > 1.0f ? desc->fps : 60.0f;
  StdVideoH264LevelIdc level = ek_vk_video_pick_level(coded_w, coded_h, fps);
  if (level > h264_caps.maxLevelIdc) level = h264_caps.maxLevelIdc;

  // 1. Video session + memory bindings.
  VkVideoEncodeH264SessionCreateInfoKHR h264_sess = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_CREATE_INFO_KHR,
    .useMaxLevelIdc = VK_TRUE,
    .maxLevelIdc = level,
  };
  VkVideoSessionCreateInfoKHR sess_info = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR,
    .pNext = &h264_sess,
    .queueFamilyIndex = gpu->video_encode_family,
    .pVideoProfile = &profile,
    .pictureFormat = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
    .maxCodedExtent = { coded_w, coded_h },
    .referencePictureFormat = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
    .maxDpbSlots = 2u,
    .maxActiveReferencePictures = 1u,
    .pStdHeaderVersion = &caps.stdHeaderVersion,
  };
  if (vk->CreateVideoSessionKHR(dev, &sess_info, NULL, &enc->session) != VK_SUCCESS) goto fail;

  u32 mem_count = 0;
  if (vk->GetVideoSessionMemoryRequirementsKHR(dev, enc->session, &mem_count, NULL) != VK_SUCCESS) goto fail;
  if (mem_count > EK_VK_VIDEO_MAX_MEM_BINDS) goto fail;
  if (mem_count > 0) {
    VkVideoSessionMemoryRequirementsKHR mem_reqs[EK_VK_VIDEO_MAX_MEM_BINDS];
    VkBindVideoSessionMemoryInfoKHR binds[EK_VK_VIDEO_MAX_MEM_BINDS];
    for (u32 i = 0; i < mem_count; i++) {
      mem_reqs[i] = (VkVideoSessionMemoryRequirementsKHR){ .sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR };
    }
    if (vk->GetVideoSessionMemoryRequirementsKHR(dev, enc->session, &mem_count, mem_reqs) != VK_SUCCESS) goto fail;
    for (u32 i = 0; i < mem_count; i++) {
      u32 mt = 0;
      if (!ek_vk_pick_memory(gpu, mem_reqs[i].memoryRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &mt) &&
          !ek_vk_pick_memory(gpu, mem_reqs[i].memoryRequirements.memoryTypeBits, 0, &mt)) {
        goto fail;
      }
      VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mem_reqs[i].memoryRequirements.size,
        .memoryTypeIndex = mt,
      };
      if (vk->AllocateMemory(dev, &ai, NULL, &enc->session_mem[i]) != VK_SUCCESS) goto fail;
      enc->session_mem_count = i + 1u;
      binds[i] = (VkBindVideoSessionMemoryInfoKHR){
        .sType = VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR,
        .memoryBindIndex = mem_reqs[i].memoryBindIndex,
        .memory = enc->session_mem[i],
        .memoryOffset = 0,
        .memorySize = mem_reqs[i].memoryRequirements.size,
      };
    }
    if (vk->BindVideoSessionMemoryKHR(dev, enc->session, mem_count, binds) != VK_SUCCESS) goto fail;
  }

  // 2. SPS & PPS + driver-encoded Annex B parameter headers.
  u32 fps_int = (u32)(fps + 0.5f);
  if (!fps_int) fps_int = 60u;
  StdVideoH264SequenceParameterSetVui vui = {
    .flags = {
      .video_signal_type_present_flag = 1,
      .video_full_range_flag = 0,
      .color_description_present_flag = 1,
      .timing_info_present_flag = 1,
      .fixed_frame_rate_flag = 0,
    },
    .video_format = 5, // unspecified
    .colour_primaries = 1, // BT.709
    .transfer_characteristics = 1,
    .matrix_coefficients = 1,
    .num_units_in_tick = 1u,
    .time_scale = fps_int * 2u,
  };
  bool crop = coded_w > enc->width || coded_h > enc->height;
  StdVideoH264SequenceParameterSet sps = {
    .flags = {
      .constraint_set0_flag = enc->profile_idc == STD_VIDEO_H264_PROFILE_IDC_BASELINE ? 1u : 0u,
      .constraint_set1_flag = 1u,
      .direct_8x8_inference_flag = 1u,
      .frame_mbs_only_flag = 1u,
      .frame_cropping_flag = crop ? 1u : 0u,
      .vui_parameters_present_flag = 1u,
    },
    .profile_idc = enc->profile_idc,
    .level_idc = level,
    .chroma_format_idc = STD_VIDEO_H264_CHROMA_FORMAT_IDC_420,
    .seq_parameter_set_id = 0,
    .log2_max_frame_num_minus4 = 4, // max_frame_num = 256
    .pic_order_cnt_type = STD_VIDEO_H264_POC_TYPE_2,
    .max_num_ref_frames = 1,
    .pic_width_in_mbs_minus1 = coded_w / 16u - 1u,
    .pic_height_in_map_units_minus1 = coded_h / 16u - 1u,
    .frame_crop_right_offset = crop ? (coded_w - enc->width) / 2u : 0u,
    .frame_crop_bottom_offset = crop ? (coded_h - enc->height) / 2u : 0u,
    .pSequenceParameterSetVui = &vui,
  };
  StdVideoH264PictureParameterSet pps = {
    .flags = {
      .deblocking_filter_control_present_flag = 1u,
      .entropy_coding_mode_flag = enc->use_cabac ? 1u : 0u,
    },
    .seq_parameter_set_id = 0,
    .pic_parameter_set_id = 0,
    .num_ref_idx_l0_default_active_minus1 = 0,
    .num_ref_idx_l1_default_active_minus1 = 0,
    .pic_init_qp_minus26 = (s8)(enc->qp - 26),
  };
  VkVideoEncodeH264SessionParametersAddInfoKHR h264_add = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_ADD_INFO_KHR,
    .stdSPSCount = 1,
    .pStdSPSs = &sps,
    .stdPPSCount = 1,
    .pStdPPSs = &pps,
  };
  VkVideoEncodeH264SessionParametersCreateInfoKHR h264_params = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_CREATE_INFO_KHR,
    .maxStdSPSCount = 1,
    .maxStdPPSCount = 1,
    .pParametersAddInfo = &h264_add,
  };
  VkVideoSessionParametersCreateInfoKHR params_info = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR,
    .pNext = &h264_params,
    .videoSession = enc->session,
  };
  if (vk->CreateVideoSessionParametersKHR(dev, &params_info, NULL, &enc->params) != VK_SUCCESS) goto fail;

  VkVideoEncodeH264SessionParametersGetInfoKHR h264_get = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_GET_INFO_KHR,
    .writeStdSPS = VK_TRUE,
    .writeStdPPS = VK_TRUE,
    .stdSPSId = 0,
    .stdPPSId = 0,
  };
  VkVideoEncodeSessionParametersGetInfoKHR get_info = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_GET_INFO_KHR,
    .pNext = &h264_get,
    .videoSessionParameters = enc->params,
  };
  VkVideoEncodeH264SessionParametersFeedbackInfoKHR h264_fb = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_FEEDBACK_INFO_KHR,
  };
  VkVideoEncodeSessionParametersFeedbackInfoKHR fb = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_FEEDBACK_INFO_KHR,
    .pNext = &h264_fb,
  };
  size_t hdr_size = sizeof(enc->headers);
  if (vk->GetEncodedVideoSessionParametersKHR(dev, &get_info, &fb, &hdr_size, enc->headers) != VK_SUCCESS ||
      hdr_size < 8u || hdr_size > sizeof(enc->headers)) {
    goto fail;
  }
  enc->headers_len = (u32)hdr_size;

  // 3. NV12 source image (+ staging buffer & transfer commands when optimal).
  VkVideoProfileListInfoKHR profile_list = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR,
    .profileCount = 1,
    .pProfiles = &profile,
  };
  u32 src_families[2] = { gpu->video_encode_family, gpu->video_transfer_family };
  bool concurrent = !src_linear && gpu->video_transfer_family != gpu->video_encode_family;
  VkImageCreateInfo src_ci = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = &profile_list,
    .flags = src_flags,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
    .extent = { coded_w, coded_h, 1u },
    .mipLevels = 1,
    .arrayLayers = 1,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = src_tiling,
    .usage = VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | (src_linear ? 0u : VK_IMAGE_USAGE_TRANSFER_DST_BIT),
    .sharingMode = concurrent ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = concurrent ? 2u : 0u,
    .pQueueFamilyIndices = concurrent ? src_families : NULL,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  if (vk->CreateImage(dev, &src_ci, NULL, &enc->src_image) != VK_SUCCESS) goto fail;
  VkMemoryRequirements src_req;
  vk->GetImageMemoryRequirements(dev, enc->src_image, &src_req);
  u32 src_mt = 0;
  VkMemoryPropertyFlags src_props = src_linear
      ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  if (!ek_vk_pick_memory(gpu, src_req.memoryTypeBits, src_props, &src_mt)) goto fail;
  VkMemoryAllocateInfo src_ai = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
    .allocationSize = src_req.size,
    .memoryTypeIndex = src_mt,
  };
  if (vk->AllocateMemory(dev, &src_ai, NULL, &enc->src_mem) != VK_SUCCESS ||
      vk->BindImageMemory(dev, enc->src_image, enc->src_mem, 0) != VK_SUCCESS) {
    goto fail;
  }
  if (src_linear) {
    void *p = NULL;
    if (vk->MapMemory(dev, enc->src_mem, 0, src_req.size, 0, &p) != VK_SUCCESS) goto fail;
    enc->src_mapped = p;
    VkImageSubresource sr0 = { .aspectMask = VK_IMAGE_ASPECT_PLANE_0_BIT };
    VkImageSubresource sr1 = { .aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT };
    vk->GetImageSubresourceLayout(dev, enc->src_image, &sr0, &enc->src_layout_y);
    vk->GetImageSubresourceLayout(dev, enc->src_image, &sr1, &enc->src_layout_uv);
  } else {
    u64 stg_size = (u64)coded_w * coded_h * 3u / 2u;
    VkBufferCreateInfo stg_ci = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = stg_size,
      .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vk->CreateBuffer(dev, &stg_ci, NULL, &enc->staging_buf) != VK_SUCCESS) goto fail;
    VkMemoryRequirements stg_req;
    vk->GetBufferMemoryRequirements(dev, enc->staging_buf, &stg_req);
    u32 stg_mt = 0;
    if (!ek_vk_pick_memory(gpu, stg_req.memoryTypeBits,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &stg_mt)) {
      goto fail;
    }
    VkMemoryAllocateInfo stg_ai = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = stg_req.size,
      .memoryTypeIndex = stg_mt,
    };
    void *p = NULL;
    if (vk->AllocateMemory(dev, &stg_ai, NULL, &enc->staging_mem) != VK_SUCCESS ||
        vk->BindBufferMemory(dev, enc->staging_buf, enc->staging_mem, 0) != VK_SUCCESS ||
        vk->MapMemory(dev, enc->staging_mem, 0, stg_size, 0, &p) != VK_SUCCESS) {
      goto fail;
    }
    enc->staging_mapped = p;
    VkCommandPoolCreateInfo xcp = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = gpu->video_transfer_family,
    };
    if (vk->CreateCommandPool(dev, &xcp, NULL, &enc->xfer_pool) != VK_SUCCESS) goto fail;
    VkCommandBufferAllocateInfo xca = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = enc->xfer_pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
    };
    if (vk->AllocateCommandBuffers(dev, &xca, &enc->xfer_cb) != VK_SUCCESS) goto fail;
    VkSemaphoreCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    if (vk->CreateSemaphore(dev, &sci, NULL, &enc->xfer_done) != VK_SUCCESS) goto fail;
  }

  VkImageViewCreateInfo src_vi = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
    .image = enc->src_image,
    .viewType = VK_IMAGE_VIEW_TYPE_2D,
    .format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
    .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
  };
  if (vk->CreateImageView(dev, &src_vi, NULL, &enc->src_view) != VK_SUCCESS) goto fail;

  // 4. 2-layer DPB image + 2 per-layer image views.
  VkImageCreateInfo dpb_ci = {
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = &profile_list,
    .flags = dpb_flags,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
    .extent = { coded_w, coded_h, 1u },
    .mipLevels = 1,
    .arrayLayers = 2,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = dpb_tiling,
    .usage = VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  if (vk->CreateImage(dev, &dpb_ci, NULL, &enc->dpb_image) != VK_SUCCESS) goto fail;
  VkMemoryRequirements dpb_req;
  vk->GetImageMemoryRequirements(dev, enc->dpb_image, &dpb_req);
  u32 dpb_mt = 0;
  if (!ek_vk_pick_memory(gpu, dpb_req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &dpb_mt) &&
      !ek_vk_pick_memory(gpu, dpb_req.memoryTypeBits, 0, &dpb_mt)) {
    goto fail;
  }
  VkMemoryAllocateInfo dpb_ai = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
    .allocationSize = dpb_req.size,
    .memoryTypeIndex = dpb_mt,
  };
  if (vk->AllocateMemory(dev, &dpb_ai, NULL, &enc->dpb_mem) != VK_SUCCESS ||
      vk->BindImageMemory(dev, enc->dpb_image, enc->dpb_mem, 0) != VK_SUCCESS) {
    goto fail;
  }
  for (u32 i = 0; i < 2u; i++) {
    VkImageViewCreateInfo dvi = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = enc->dpb_image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, i, 1 },
    };
    if (vk->CreateImageView(dev, &dvi, NULL, &enc->dpb_views[i]) != VK_SUCCESS) goto fail;
  }

  // 5. Bitstream destination buffer + CPU staging slice.
  u64 align_sz = EK_MAX((u64)caps.minBitstreamBufferSizeAlignment, 4096ull);
  u64 raw_dst = EK_MAX((u64)EK_MB(2), (u64)coded_w * coded_h * 2ull);
  enc->dst_size = (raw_dst + align_sz - 1ull) & ~(align_sz - 1ull);
  VkBufferCreateInfo dst_ci = {
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .pNext = &profile_list,
    .size = enc->dst_size,
    .usage = VK_BUFFER_USAGE_VIDEO_ENCODE_DST_BIT_KHR,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
  };
  if (vk->CreateBuffer(dev, &dst_ci, NULL, &enc->dst_buf) != VK_SUCCESS) goto fail;
  VkMemoryRequirements dst_req;
  vk->GetBufferMemoryRequirements(dev, enc->dst_buf, &dst_req);
  u32 dst_mt = 0;
  if (!ek_vk_pick_memory(gpu, dst_req.memoryTypeBits,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &dst_mt)) {
    goto fail;
  }
  VkMemoryAllocateInfo dst_ai = {
    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
    .allocationSize = dst_req.size,
    .memoryTypeIndex = dst_mt,
  };
  void *dst_p = NULL;
  if (vk->AllocateMemory(dev, &dst_ai, NULL, &enc->dst_mem) != VK_SUCCESS ||
      vk->BindBufferMemory(dev, enc->dst_buf, enc->dst_mem, 0) != VK_SUCCESS ||
      vk->MapMemory(dev, enc->dst_mem, 0, enc->dst_size, 0, &dst_p) != VK_SUCCESS) {
    goto fail;
  }
  enc->dst_mapped = dst_p;

  enc->out_cap = enc->dst_size + enc->headers_len;
  enc->out_buf = ek_arena_push(arena, enc->out_cap, 16);
  if (!enc->out_buf) goto fail;

  // 6. Encode command pool/buffer, fence and feedback query pool.
  VkCommandPoolCreateInfo ecp = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    .queueFamilyIndex = gpu->video_encode_family,
  };
  if (vk->CreateCommandPool(dev, &ecp, NULL, &enc->enc_pool) != VK_SUCCESS) goto fail;
  VkCommandBufferAllocateInfo eca = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .commandPool = enc->enc_pool,
    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
    .commandBufferCount = 1,
  };
  if (vk->AllocateCommandBuffers(dev, &eca, &enc->enc_cb) != VK_SUCCESS) goto fail;
  VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
  if (vk->CreateFence(dev, &fci, NULL, &enc->enc_fence) != VK_SUCCESS) goto fail;

  VkQueryPoolVideoEncodeFeedbackCreateInfoKHR qfb = {
    .sType = VK_STRUCTURE_TYPE_QUERY_POOL_VIDEO_ENCODE_FEEDBACK_CREATE_INFO_KHR,
    .pNext = &profile,
    .encodeFeedbackFlags = VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BUFFER_OFFSET_BIT_KHR |
                           VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BYTES_WRITTEN_BIT_KHR,
  };
  VkQueryPoolCreateInfo qci = {
    .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
    .pNext = &qfb,
    .queryType = VK_QUERY_TYPE_VIDEO_ENCODE_FEEDBACK_KHR,
    .queryCount = 1,
  };
  if (vk->CreateQueryPool(dev, &qci, NULL, &enc->query_pool) != VK_SUCCESS) goto fail;

  EK_LOG(EK_LOG_INFO, "gpu", "Vulkan Video H.264 encoder active ({}x{}, coded {}x{}, QP {}, {})",
         sp_fmt_uint(enc->width), sp_fmt_uint(enc->height), sp_fmt_uint(enc->coded_w), sp_fmt_uint(enc->coded_h),
         sp_fmt_int(enc->qp), sp_fmt_cstr(enc->src_linear ? "linear NV12" : "staged NV12"));
  return enc;

fail:
  ek_gpu_video_enc_destroy(enc);
  return NULL;
}

bool ek_gpu_video_enc_encode(ek_gpu_video_enc_t *enc, const u8 *y, const u8 *u, const u8 *v,
                             sp_mem_slice_t *out, bool *keyframe) {
  const ek_vk_device_fns_t *vk = &enc->gpu->vk;
  if (!enc || !enc->gpu || !y || !u || !v || !out || !keyframe) return false;
  ek_gpu_t *gpu = enc->gpu;
  VkDevice dev = gpu->device;

  // 1. Pack I420 -> NV12 into linear image or staging buffer.
  if (enc->src_linear) {
    ek_vk_video_pack_nv12(y, u, v, enc->width, enc->height, enc->coded_w, enc->coded_h,
                          enc->src_mapped + enc->src_layout_y.offset, enc->src_layout_y.rowPitch,
                          enc->src_mapped + enc->src_layout_uv.offset, enc->src_layout_uv.rowPitch);
  } else {
    u64 luma_bytes = (u64)enc->coded_w * enc->coded_h;
    ek_vk_video_pack_nv12(y, u, v, enc->width, enc->height, enc->coded_w, enc->coded_h,
                          enc->staging_mapped, enc->coded_w,
                          enc->staging_mapped + luma_bytes, enc->coded_w);
    vk->ResetCommandBuffer(enc->xfer_cb, 0);
    VkCommandBufferBeginInfo bi = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vk->BeginCommandBuffer(enc->xfer_cb, &bi) != VK_SUCCESS) return false;

    VkImageMemoryBarrier2 to_dst = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
      .srcAccessMask = VK_ACCESS_2_NONE,
      .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
      .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
      .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = enc->src_image,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VkDependencyInfo dep0 = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &to_dst,
    };
    vk->CmdPipelineBarrier2(enc->xfer_cb, &dep0);

    VkBufferImageCopy copies[2] = {
      {
        .bufferOffset = 0,
        .bufferRowLength = enc->coded_w,
        .bufferImageHeight = enc->coded_h,
        .imageSubresource = { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 },
        .imageExtent = { enc->coded_w, enc->coded_h, 1u },
      },
      {
        .bufferOffset = luma_bytes,
        .bufferRowLength = enc->coded_w / 2u,
        .bufferImageHeight = enc->coded_h / 2u,
        .imageSubresource = { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 },
        .imageExtent = { enc->coded_w / 2u, enc->coded_h / 2u, 1u },
      },
    };
    vk->CmdCopyBufferToImage(enc->xfer_cb, enc->staging_buf, enc->src_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, copies);

    VkImageMemoryBarrier2 to_enc = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
      .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_2_NONE,
      .dstAccessMask = VK_ACCESS_2_NONE,
      .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      .newLayout = VK_IMAGE_LAYOUT_VIDEO_ENCODE_SRC_KHR,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = enc->src_image,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VkDependencyInfo dep1 = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &to_enc,
    };
    vk->CmdPipelineBarrier2(enc->xfer_cb, &dep1);
    if (vk->EndCommandBuffer(enc->xfer_cb) != VK_SUCCESS) return false;

    VkCommandBufferSubmitInfo cbs = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .commandBuffer = enc->xfer_cb,
    };
    VkSemaphoreSubmitInfo sig = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = enc->xfer_done,
      .stageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
    };
    VkSubmitInfo2 sub = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cbs,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &sig,
    };
    if (vk->QueueSubmit2(gpu->video_transfer_queue, 1, &sub, VK_NULL_HANDLE) != VK_SUCCESS) return false;
    enc->src_ready = true;
  }

  // 2. Record H.264 encode command buffer.
  bool idr = (enc->frame_idx % enc->gop) == 0u;
  u32 cur_slot = enc->dpb_cur;
  u32 prev_slot = 1u - cur_slot;
  u32 frame_num = idr ? 0u : ((enc->frame_idx % enc->gop) & 255u);
  s32 poc = (s32)(frame_num * 2u);

  vk->ResetCommandBuffer(enc->enc_cb, 0);
  VkCommandBufferBeginInfo bi = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  if (vk->BeginCommandBuffer(enc->enc_cb, &bi) != VK_SUCCESS) return false;

  // Initial layout transitions on first frame.
  VkImageMemoryBarrier2 barriers[2];
  u32 nb = 0;
  if (!enc->dpb_ready) {
    barriers[nb++] = (VkImageMemoryBarrier2){
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
      .srcAccessMask = VK_ACCESS_2_NONE,
      .dstStageMask = VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR,
      .dstAccessMask = VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR | VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR,
      .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .newLayout = VK_IMAGE_LAYOUT_VIDEO_ENCODE_DPB_KHR,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = enc->dpb_image,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2 },
    };
    enc->dpb_ready = true;
  }
  if (enc->src_linear && !enc->src_ready) {
    barriers[nb++] = (VkImageMemoryBarrier2){
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
      .srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR,
      .dstAccessMask = VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR,
      .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .newLayout = VK_IMAGE_LAYOUT_VIDEO_ENCODE_SRC_KHR,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = enc->src_image,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    enc->src_ready = true;
  }
  if (nb > 0) {
    VkDependencyInfo dep = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount = nb,
      .pImageMemoryBarriers = barriers,
    };
    vk->CmdPipelineBarrier2(enc->enc_cb, &dep);
  }

  vk->CmdResetQueryPool(enc->enc_cb, enc->query_pool, 0, 1);

  // Reference slot descriptors.
  VkVideoPictureResourceInfoKHR dpb_res[2] = {
    {
      .sType = VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR,
      .codedOffset = { 0, 0 },
      .codedExtent = { enc->coded_w, enc->coded_h },
      .baseArrayLayer = 0,
      .imageViewBinding = enc->dpb_views[0],
    },
    {
      .sType = VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR,
      .codedOffset = { 0, 0 },
      .codedExtent = { enc->coded_w, enc->coded_h },
      .baseArrayLayer = 0,
      .imageViewBinding = enc->dpb_views[1],
    },
  };
  StdVideoEncodeH264ReferenceInfo setup_ref_std = {
    .primary_pic_type = idr ? STD_VIDEO_H264_PICTURE_TYPE_IDR : STD_VIDEO_H264_PICTURE_TYPE_P,
    .FrameNum = frame_num,
    .PicOrderCnt = poc,
  };
  VkVideoEncodeH264DpbSlotInfoKHR setup_dpb_ext = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_DPB_SLOT_INFO_KHR,
    .pStdReferenceInfo = &setup_ref_std,
  };
  VkVideoReferenceSlotInfoKHR setup_slot = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
    .pNext = &setup_dpb_ext,
    .slotIndex = (s32)cur_slot,
    .pPictureResource = &dpb_res[cur_slot],
  };

  u32 prev_frame_num = frame_num > 0u ? (frame_num - 1u) : 0u;
  StdVideoEncodeH264ReferenceInfo prev_ref_std = {
    .primary_pic_type = prev_frame_num == 0u ? STD_VIDEO_H264_PICTURE_TYPE_IDR : STD_VIDEO_H264_PICTURE_TYPE_P,
    .FrameNum = prev_frame_num,
    .PicOrderCnt = (s32)(prev_frame_num * 2u),
  };
  VkVideoEncodeH264DpbSlotInfoKHR prev_dpb_ext = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_DPB_SLOT_INFO_KHR,
    .pStdReferenceInfo = &prev_ref_std,
  };
  VkVideoReferenceSlotInfoKHR ref_slot = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
    .pNext = &prev_dpb_ext,
    .slotIndex = (s32)prev_slot,
    .pPictureResource = &dpb_res[prev_slot],
  };

  // Slots bound for BeginVideoCoding: setup target (slotIndex = -1 if not yet active) + active reference on P-frame.
  VkVideoReferenceSlotInfoKHR begin_slots[2];
  u32 begin_count = 0;
  begin_slots[begin_count++] = (VkVideoReferenceSlotInfoKHR){
    .sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
    .slotIndex = enc->dpb_active[cur_slot] ? (s32)cur_slot : -1,
    .pPictureResource = &dpb_res[cur_slot],
  };
  if (!idr && enc->dpb_active[prev_slot]) {
    begin_slots[begin_count++] = ref_slot;
  }

  VkVideoBeginCodingInfoKHR begin_vid = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR,
    .videoSession = enc->session,
    .videoSessionParameters = enc->params,
    .referenceSlotCount = begin_count,
    .pReferenceSlots = begin_slots,
  };
  vk->CmdBeginVideoCodingKHR(enc->enc_cb, &begin_vid);

  if (!enc->session_reset) {
    VkVideoEncodeRateControlInfoKHR rc = {
      .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_INFO_KHR,
      .rateControlMode = enc->use_const_qp ? VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR
                                           : VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DEFAULT_KHR,
    };
    VkVideoCodingControlInfoKHR ctrl = {
      .sType = VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR,
      .pNext = &rc,
      .flags = VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR | VK_VIDEO_CODING_CONTROL_ENCODE_RATE_CONTROL_BIT_KHR,
    };
    vk->CmdControlVideoCodingKHR(enc->enc_cb, &ctrl);
    enc->session_reset = true;
  }

  StdVideoEncodeH264ReferenceListsInfo ref_lists = {0};
  EK_MEM_SET(ref_lists.RefPicList0, (u8)STD_VIDEO_H264_NO_REFERENCE_PICTURE, sizeof(ref_lists.RefPicList0));
  EK_MEM_SET(ref_lists.RefPicList1, (u8)STD_VIDEO_H264_NO_REFERENCE_PICTURE, sizeof(ref_lists.RefPicList1));
  if (!idr) {
    ref_lists.num_ref_idx_l0_active_minus1 = 0;
    ref_lists.RefPicList0[0] = (u8)prev_slot;
  }

  StdVideoEncodeH264SliceHeader slice_hdr = {
    .first_mb_in_slice = 0,
    .slice_type = idr ? STD_VIDEO_H264_SLICE_TYPE_I : STD_VIDEO_H264_SLICE_TYPE_P,
    .slice_qp_delta = 0,
    .cabac_init_idc = STD_VIDEO_H264_CABAC_INIT_IDC_0,
    .disable_deblocking_filter_idc = STD_VIDEO_H264_DISABLE_DEBLOCKING_FILTER_IDC_DISABLED,
  };
  VkVideoEncodeH264NaluSliceInfoKHR slice_info = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_NALU_SLICE_INFO_KHR,
    .constantQp = enc->qp,
    .pStdSliceHeader = &slice_hdr,
  };
  StdVideoEncodeH264PictureInfo pic_std = {
    .flags = {
      .IdrPicFlag = idr ? 1u : 0u,
      .is_reference = 1u,
      .no_output_of_prior_pics_flag = 0u,
    },
    .seq_parameter_set_id = 0,
    .pic_parameter_set_id = 0,
    .idr_pic_id = (u16)(enc->idr_id & 0xFFFFu),
    .primary_pic_type = idr ? STD_VIDEO_H264_PICTURE_TYPE_IDR : STD_VIDEO_H264_PICTURE_TYPE_P,
    .frame_num = frame_num,
    .PicOrderCnt = poc,
    .pRefLists = idr ? NULL : &ref_lists,
  };
  VkVideoEncodeH264PictureInfoKHR pic_ext = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_PICTURE_INFO_KHR,
    .naluSliceEntryCount = 1,
    .pNaluSliceEntries = &slice_info,
    .pStdPictureInfo = &pic_std,
  };
  VkVideoEncodeInfoKHR enc_info = {
    .sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_INFO_KHR,
    .pNext = &pic_ext,
    .dstBuffer = enc->dst_buf,
    .dstBufferOffset = 0,
    .dstBufferRange = enc->dst_size,
    .srcPictureResource = {
      .sType = VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR,
      .codedOffset = { 0, 0 },
      .codedExtent = { enc->coded_w, enc->coded_h },
      .baseArrayLayer = 0,
      .imageViewBinding = enc->src_view,
    },
    .pSetupReferenceSlot = &setup_slot,
    .referenceSlotCount = idr ? 0u : 1u,
    .pReferenceSlots = idr ? NULL : &ref_slot,
  };

  vk->CmdBeginQuery(enc->enc_cb, enc->query_pool, 0, 0);
  vk->CmdEncodeVideoKHR(enc->enc_cb, &enc_info);
  vk->CmdEndQuery(enc->enc_cb, enc->query_pool, 0);

  VkVideoEndCodingInfoKHR end_vid = { .sType = VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
  vk->CmdEndVideoCodingKHR(enc->enc_cb, &end_vid);
  if (vk->EndCommandBuffer(enc->enc_cb) != VK_SUCCESS) return false;

  vk->ResetFences(dev, 1, &enc->enc_fence);
  VkCommandBufferSubmitInfo e_cbs = {
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
    .commandBuffer = enc->enc_cb,
  };
  VkSemaphoreSubmitInfo wait_info = {
    .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
    .semaphore = enc->xfer_done,
    .stageMask = VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR,
  };
  VkSubmitInfo2 e_sub = {
    .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
    .waitSemaphoreInfoCount = enc->src_linear ? 0u : 1u,
    .pWaitSemaphoreInfos = enc->src_linear ? NULL : &wait_info,
    .commandBufferInfoCount = 1,
    .pCommandBufferInfos = &e_cbs,
  };
  if (vk->QueueSubmit2(gpu->video_encode_queue, 1, &e_sub, enc->enc_fence) != VK_SUCCESS) return false;
  if (vk->WaitForFences(dev, 1, &enc->enc_fence, VK_TRUE, 2000000000ull) != VK_SUCCESS) return false;

  // 3. Read feedback query: [offset, bytes_written, status].
  u64 result[3] = {0};
  VkResult qr = vk->GetQueryPoolResults(
      dev, enc->query_pool, 0, 1, sizeof(result), result, sizeof(result),
      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_STATUS_BIT_KHR);
  if (qr != VK_SUCCESS || (VkQueryResultStatusKHR)result[2] != VK_QUERY_RESULT_STATUS_COMPLETE_KHR) return false;
  u64 bit_off = result[0], bit_len = result[1];
  if (!bit_len || bit_off + bit_len > enc->dst_size) return false;

  // 4. Copy Annex B output (+ SPS/PPS on IDR) into enc->out_buf.
  u64 total = 0;
  if (idr) {
    EK_MEM_COPY(enc->out_buf, enc->headers, enc->headers_len);
    total += enc->headers_len;
    enc->idr_id++;
  }
  if (total + bit_len > enc->out_cap) return false;
  EK_MEM_COPY(enc->out_buf + total, enc->dst_mapped + bit_off, bit_len);
  total += bit_len;

  enc->dpb_active[cur_slot] = true;
  enc->dpb_cur = prev_slot;
  enc->frame_idx++;
  *out = (sp_mem_slice_t){ enc->out_buf, total };
  *keyframe = idr;
  return true;
}
