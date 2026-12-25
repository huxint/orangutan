#include "gfx/vk_renderer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <format>
#include <limits>
#include <string_view>

#include <png.h>

#include "gfx/shaders_spv.hpp"

namespace orangutan::vkui {
namespace {

struct PushConstants {
  float width;
  float height;
  float target_is_srgb;
  float dpr;
  float corner_radius_px;
  float mask_pass;
  float pad0;
  float pad1;
};

[[nodiscard]] bool
write_rgba_png(const std::string& path, std::uint32_t w, std::uint32_t h, const std::uint8_t* rgba, std::string& err) {
  std::FILE* fp = std::fopen(path.c_str(), "wb");
  if (fp == nullptr) {
    err = std::format("failed to open output PNG '{}'", path);
    return false;
  }
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (png == nullptr) {
    std::fclose(fp);
    err = "png_create_write_struct failed";
    return false;
  }
  png_infop info = png_create_info_struct(png);
  if (info == nullptr) {
    png_destroy_write_struct(&png, nullptr);
    std::fclose(fp);
    err = "png_create_info_struct failed";
    return false;
  }
  if (setjmp(png_jmpbuf(png)) != 0) {
    png_destroy_write_struct(&png, &info);
    std::fclose(fp);
    err = "libpng write error";
    return false;
  }

  png_init_io(png, fp);
  png_set_IHDR(png,
               info,
               w,
               h,
               8,
               PNG_COLOR_TYPE_RGBA,
               PNG_INTERLACE_NONE,
               PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, info);

  std::vector<png_const_bytep> rows(h);
  for (std::uint32_t y = 0; y < h; ++y) {
    rows[y] = rgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
  }
  png_write_image(png, const_cast<png_bytepp>(rows.data()));
  png_write_end(png, nullptr);
  png_destroy_write_struct(&png, &info);
  std::fclose(fp);
  return true;
}

[[nodiscard]] float srgb_to_linear_channel(float c) noexcept {
  if (c <= 0.04045F) {
    return c / 12.92F;
  }
  return std::pow((c + 0.055F) / 1.055F, 2.4F);
}

[[nodiscard]] std::uint32_t extract_max_image_dim_2d(const VkPhysicalDeviceProperties& props) noexcept {
#if __has_include(<vulkan/vulkan.h>)
  return std::max(props.limits.maxImageDimension2D, 2048U);
#else
  std::uint32_t dims[2]{0U, 0U};
  std::memcpy(dims, props.limitsAndSparse, sizeof(dims));
  return dims[1] >= 2048U ? dims[1] : 4096U;
#endif
}

template <typename Fn>
bool load_inst_fn(const VkApi& vk, VkInstance inst, const char* name, Fn& out) {
  out = reinterpret_cast<Fn>(vk.get_instance_proc_addr(inst, name));
  return out != nullptr;
}

template <typename Fn>
bool load_dev_fn(const VkApi& vk, VkDevice dev, const char* name, Fn& out) {
  out = reinterpret_cast<Fn>(vk.get_device_proc_addr(dev, name));
  return out != nullptr;
}

}  // namespace

VkRenderer::~VkRenderer() {
  shutdown();
}

VkExtent2D VkRenderer::query_window_pixel_extent() const noexcept {
  if (surface_hooks_.query_pixel_extent) {
    return surface_hooks_.query_pixel_extent();
  }
  return VkExtent2D{0U, 0U};
}

bool VkRenderer::load_global_api(PFN_vkGetInstanceProcAddr gipa, std::string& err) {
  if (gipa == nullptr) {
    err = "vkGetInstanceProcAddr is null";
    return false;
  }
  vk_.get_instance_proc_addr = gipa;
  if (!load_inst_fn(vk_, VK_NULL_HANDLE, "vkCreateInstance", vk_.create_instance) ||
      !load_inst_fn(vk_,
                    VK_NULL_HANDLE,
                    "vkEnumerateInstanceLayerProperties",
                    vk_.enumerate_instance_layer_properties)) {
    err = "failed to load global Vulkan entry points";
    return false;
  }
  return true;
}

bool VkRenderer::load_instance_api(std::string& err) {
  const bool ok =
      load_inst_fn(vk_, instance_, "vkDestroyInstance", vk_.destroy_instance) &&
      load_inst_fn(vk_, instance_, "vkEnumeratePhysicalDevices", vk_.enumerate_physical_devices) &&
      load_inst_fn(vk_, instance_, "vkGetPhysicalDeviceProperties", vk_.get_physical_device_properties) &&
      load_inst_fn(vk_,
                   instance_,
                   "vkGetPhysicalDeviceQueueFamilyProperties",
                   vk_.get_physical_device_queue_family_properties) &&
      load_inst_fn(vk_, instance_, "vkGetPhysicalDeviceMemoryProperties", vk_.get_physical_device_memory_properties) &&
      load_inst_fn(vk_, instance_, "vkCreateDevice", vk_.create_device) &&
      load_inst_fn(vk_, instance_, "vkGetDeviceProcAddr", vk_.get_device_proc_addr);
  if (!ok) {
    err = "failed to load Vulkan instance functions";
    return false;
  }
  if (!offscreen_) {
    const bool surf_ok = load_inst_fn(vk_,
                                      instance_,
                                      "vkGetPhysicalDeviceSurfaceSupportKHR",
                                      vk_.get_physical_device_surface_support_khr) &&
                         load_inst_fn(vk_,
                                      instance_,
                                      "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
                                      vk_.get_physical_device_surface_capabilities_khr) &&
                         load_inst_fn(vk_,
                                      instance_,
                                      "vkGetPhysicalDeviceSurfaceFormatsKHR",
                                      vk_.get_physical_device_surface_formats_khr) &&
                         load_inst_fn(vk_,
                                      instance_,
                                      "vkGetPhysicalDeviceSurfacePresentModesKHR",
                                      vk_.get_physical_device_surface_present_modes_khr) &&
                         load_inst_fn(vk_, instance_, "vkDestroySurfaceKHR", vk_.destroy_surface_khr);
    if (!surf_ok) {
      err = "failed to load VK_KHR_surface functions";
      return false;
    }
  }
  return true;
}

bool VkRenderer::load_device_api(std::string& err) {
  const bool ok = load_dev_fn(vk_, device_, "vkDestroyDevice", vk_.destroy_device) &&
                  load_dev_fn(vk_, device_, "vkGetDeviceQueue", vk_.get_device_queue) &&
                  load_dev_fn(vk_, device_, "vkDeviceWaitIdle", vk_.device_wait_idle) &&
                  load_dev_fn(vk_, device_, "vkCreateBuffer", vk_.create_buffer) &&
                  load_dev_fn(vk_, device_, "vkDestroyBuffer", vk_.destroy_buffer) &&
                  load_dev_fn(vk_, device_, "vkGetBufferMemoryRequirements", vk_.get_buffer_memory_requirements) &&
                  load_dev_fn(vk_, device_, "vkBindBufferMemory", vk_.bind_buffer_memory) &&
                  load_dev_fn(vk_, device_, "vkCreateImage", vk_.create_image) &&
                  load_dev_fn(vk_, device_, "vkDestroyImage", vk_.destroy_image) &&
                  load_dev_fn(vk_, device_, "vkGetImageMemoryRequirements", vk_.get_image_memory_requirements) &&
                  load_dev_fn(vk_, device_, "vkBindImageMemory", vk_.bind_image_memory) &&
                  load_dev_fn(vk_, device_, "vkAllocateMemory", vk_.allocate_memory) &&
                  load_dev_fn(vk_, device_, "vkFreeMemory", vk_.free_memory) &&
                  load_dev_fn(vk_, device_, "vkMapMemory", vk_.map_memory) &&
                  load_dev_fn(vk_, device_, "vkUnmapMemory", vk_.unmap_memory) &&
                  load_dev_fn(vk_, device_, "vkCreateImageView", vk_.create_image_view) &&
                  load_dev_fn(vk_, device_, "vkDestroyImageView", vk_.destroy_image_view) &&
                  load_dev_fn(vk_, device_, "vkCreateSampler", vk_.create_sampler) &&
                  load_dev_fn(vk_, device_, "vkDestroySampler", vk_.destroy_sampler) &&
                  load_dev_fn(vk_, device_, "vkCreateShaderModule", vk_.create_shader_module) &&
                  load_dev_fn(vk_, device_, "vkDestroyShaderModule", vk_.destroy_shader_module) &&
                  load_dev_fn(vk_, device_, "vkCreateRenderPass", vk_.create_render_pass) &&
                  load_dev_fn(vk_, device_, "vkDestroyRenderPass", vk_.destroy_render_pass) &&
                  load_dev_fn(vk_, device_, "vkCreateFramebuffer", vk_.create_framebuffer) &&
                  load_dev_fn(vk_, device_, "vkDestroyFramebuffer", vk_.destroy_framebuffer) &&
                  load_dev_fn(vk_, device_, "vkCreateDescriptorSetLayout", vk_.create_descriptor_set_layout) &&
                  load_dev_fn(vk_, device_, "vkDestroyDescriptorSetLayout", vk_.destroy_descriptor_set_layout) &&
                  load_dev_fn(vk_, device_, "vkCreatePipelineLayout", vk_.create_pipeline_layout) &&
                  load_dev_fn(vk_, device_, "vkDestroyPipelineLayout", vk_.destroy_pipeline_layout) &&
                  load_dev_fn(vk_, device_, "vkCreateGraphicsPipelines", vk_.create_graphics_pipelines) &&
                  load_dev_fn(vk_, device_, "vkDestroyPipeline", vk_.destroy_pipeline) &&
                  load_dev_fn(vk_, device_, "vkCreateDescriptorPool", vk_.create_descriptor_pool) &&
                  load_dev_fn(vk_, device_, "vkDestroyDescriptorPool", vk_.destroy_descriptor_pool) &&
                  load_dev_fn(vk_, device_, "vkAllocateDescriptorSets", vk_.allocate_descriptor_sets) &&
                  load_dev_fn(vk_, device_, "vkUpdateDescriptorSets", vk_.update_descriptor_sets) &&
                  load_dev_fn(vk_, device_, "vkCreateCommandPool", vk_.create_command_pool) &&
                  load_dev_fn(vk_, device_, "vkDestroyCommandPool", vk_.destroy_command_pool) &&
                  load_dev_fn(vk_, device_, "vkAllocateCommandBuffers", vk_.allocate_command_buffers) &&
                  load_dev_fn(vk_, device_, "vkResetCommandBuffer", vk_.reset_command_buffer) &&
                  load_dev_fn(vk_, device_, "vkBeginCommandBuffer", vk_.begin_command_buffer) &&
                  load_dev_fn(vk_, device_, "vkEndCommandBuffer", vk_.end_command_buffer) &&
                  load_dev_fn(vk_, device_, "vkCmdBeginRenderPass", vk_.cmd_begin_render_pass) &&
                  load_dev_fn(vk_, device_, "vkCmdEndRenderPass", vk_.cmd_end_render_pass) &&
                  load_dev_fn(vk_, device_, "vkCmdBindPipeline", vk_.cmd_bind_pipeline) &&
                  load_dev_fn(vk_, device_, "vkCmdBindDescriptorSets", vk_.cmd_bind_descriptor_sets) &&
                  load_dev_fn(vk_, device_, "vkCmdPushConstants", vk_.cmd_push_constants) &&
                  load_dev_fn(vk_, device_, "vkCmdSetViewport", vk_.cmd_set_viewport) &&
                  load_dev_fn(vk_, device_, "vkCmdSetScissor", vk_.cmd_set_scissor) &&
                  load_dev_fn(vk_, device_, "vkCmdDraw", vk_.cmd_draw) &&
                  load_dev_fn(vk_, device_, "vkCmdPipelineBarrier", vk_.cmd_pipeline_barrier) &&
                  load_dev_fn(vk_, device_, "vkCmdCopyBufferToImage", vk_.cmd_copy_buffer_to_image) &&
                  load_dev_fn(vk_, device_, "vkCmdCopyImageToBuffer", vk_.cmd_copy_image_to_buffer) &&
                  load_dev_fn(vk_, device_, "vkCreateSemaphore", vk_.create_semaphore) &&
                  load_dev_fn(vk_, device_, "vkDestroySemaphore", vk_.destroy_semaphore) &&
                  load_dev_fn(vk_, device_, "vkCreateFence", vk_.create_fence) &&
                  load_dev_fn(vk_, device_, "vkDestroyFence", vk_.destroy_fence) &&
                  load_dev_fn(vk_, device_, "vkWaitForFences", vk_.wait_for_fences) &&
                  load_dev_fn(vk_, device_, "vkResetFences", vk_.reset_fences) &&
                  load_dev_fn(vk_, device_, "vkQueueSubmit", vk_.queue_submit) &&
                  load_dev_fn(vk_, device_, "vkQueueWaitIdle", vk_.queue_wait_idle);
  if (!ok) {
    err = "failed to load Vulkan device functions";
    return false;
  }
  if (!offscreen_) {
    const bool sc_ok = load_dev_fn(vk_, device_, "vkCreateSwapchainKHR", vk_.create_swapchain_khr) &&
                       load_dev_fn(vk_, device_, "vkDestroySwapchainKHR", vk_.destroy_swapchain_khr) &&
                       load_dev_fn(vk_, device_, "vkGetSwapchainImagesKHR", vk_.get_swapchain_images_khr) &&
                       load_dev_fn(vk_, device_, "vkAcquireNextImageKHR", vk_.acquire_next_image_khr) &&
                       load_dev_fn(vk_, device_, "vkQueuePresentKHR", vk_.queue_present_khr);
    if (!sc_ok) {
      err = "failed to load VK_KHR_swapchain functions";
      return false;
    }
  }
  return true;
}

bool VkRenderer::create_instance(const std::vector<const char*>& extensions, bool enable_validation, std::string& err) {
  std::vector<const char*> layers;
  if (enable_validation) {
    std::uint32_t count = 0;
    vk_.enumerate_instance_layer_properties(&count, nullptr);
    std::vector<VkLayerProperties> avail(count);
    vk_.enumerate_instance_layer_properties(&count, avail.data());
    for (const auto& l : avail) {
      if (std::string_view{l.layerName} == "VK_LAYER_KHRONOS_validation") {
        layers.push_back("VK_LAYER_KHRONOS_validation");
        validation_active_ = true;
        break;
      }
    }
  }

  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "Orangutan Personal Agent";
  app.applicationVersion = VK_MAKE_API_VERSION(0, 2, 0, 0);
  app.pEngineName = "OrangutanVkUI";
  app.engineVersion = VK_MAKE_API_VERSION(0, 2, 0, 0);
  app.apiVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);

  VkInstanceCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ci.pApplicationInfo = &app;
  ci.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
  ci.ppEnabledLayerNames = layers.data();
  ci.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
  ci.ppEnabledExtensionNames = extensions.data();

  const VkResult r = vk_.create_instance(&ci, nullptr, &instance_);
  if (r != VK_SUCCESS) {
    err = std::format("vkCreateInstance failed ({})", static_cast<int>(r));
    return false;
  }
  return load_instance_api(err);
}

std::vector<VkRenderer::DeviceCandidate> VkRenderer::rank_physical_devices(bool require_present) const {
  std::uint32_t dev_count = 0;
  vk_.enumerate_physical_devices(instance_, &dev_count, nullptr);
  if (dev_count == 0) {
    return {};
  }
  std::vector<VkPhysicalDevice> devices(dev_count);
  vk_.enumerate_physical_devices(instance_, &dev_count, devices.data());

  std::vector<DeviceCandidate> candidates;
  candidates.reserve(dev_count);
  for (VkPhysicalDevice pd : devices) {
    std::uint32_t qcount = 0;
    vk_.get_physical_device_queue_family_properties(pd, &qcount, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(qcount);
    vk_.get_physical_device_queue_family_properties(pd, &qcount, qprops.data());

    std::uint32_t found_family = std::numeric_limits<std::uint32_t>::max();
    for (std::uint32_t i = 0; i < qcount; ++i) {
      if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
        continue;
      }
      if (require_present) {
        VkBool32 present = VK_FALSE;
        vk_.get_physical_device_surface_support_khr(pd, i, surface_, &present);
        if (present == VK_FALSE) {
          continue;
        }
      }
      found_family = i;
      break;
    }
    if (found_family == std::numeric_limits<std::uint32_t>::max()) {
      continue;
    }

    VkPhysicalDeviceProperties props{};
    vk_.get_physical_device_properties(pd, &props);
    int score = 10;
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
      score = 100;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
      score = 80;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) {
      score = 50;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
      score = 20;
    }
    candidates.push_back(DeviceCandidate{
        .pd = pd,
        .graphics_family = found_family,
        .score = score,
        .device_name = props.deviceName,
        .api_version = std::format("{}.{}.{}",
                                   (props.apiVersion >> 22U) & 0x7FU,
                                   (props.apiVersion >> 12U) & 0x3FFU,
                                   props.apiVersion & 0xFFFU),
        .driver_version = std::format("{}.{}.{}",
                                      (props.driverVersion >> 22U) & 0x3FFU,
                                      (props.driverVersion >> 14U) & 0xFFU,
                                      props.driverVersion & 0x3FFFU),
        .max_image_dim_2d = extract_max_image_dim_2d(props),
    });
  }
  std::ranges::stable_sort(candidates, [](const DeviceCandidate& a, const DeviceCandidate& b) noexcept {
    return a.score > b.score;
  });
  return candidates;
}

bool VkRenderer::create_device_for_candidate(const DeviceCandidate& cand, bool require_present, std::string& err) {
  physical_device_ = cand.pd;
  graphics_family_ = cand.graphics_family;
  device_name_ = cand.device_name;
  api_version_ = cand.api_version;
  driver_version_ = cand.driver_version;
  max_image_dim_2d_ = cand.max_image_dim_2d;
  device_lost_ = false;
  vk_.get_physical_device_memory_properties(physical_device_, &mem_props_);

  const float prio = 1.0F;
  VkDeviceQueueCreateInfo qci{};
  qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  qci.queueFamilyIndex = graphics_family_;
  qci.queueCount = 1;
  qci.pQueuePriorities = &prio;

  std::vector<const char*> dev_exts;
  if (require_present) {
    dev_exts.push_back("VK_KHR_swapchain");
  }

  VkDeviceCreateInfo dci{};
  dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = static_cast<std::uint32_t>(dev_exts.size());
  dci.ppEnabledExtensionNames = dev_exts.data();

  const VkResult r = vk_.create_device(physical_device_, &dci, nullptr, &device_);
  if (r != VK_SUCCESS) {
    err = std::format("vkCreateDevice({}) failed ({})", cand.device_name, static_cast<int>(r));
    return false;
  }
  if (!load_device_api(err)) {
    return false;
  }
  vk_.get_device_queue(device_, graphics_family_, 0, &graphics_queue_);
  return true;
}

std::uint32_t VkRenderer::find_memory_type(std::uint32_t type_bits, VkFlags required_props) const {
  for (std::uint32_t i = 0; i < mem_props_.memoryTypeCount; ++i) {
    if ((type_bits & (1U << i)) != 0U && (mem_props_.memoryTypes[i].propertyFlags & required_props) == required_props) {
      return i;
    }
  }
  return std::numeric_limits<std::uint32_t>::max();
}

bool VkRenderer::create_buffer(VkDeviceSize size,
                               VkFlags usage,
                               VkFlags mem_props,
                               VkBuffer& buf,
                               VkDeviceMemory& mem) {
  VkBufferCreateInfo bci{};
  bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bci.size = size;
  bci.usage = usage;
  bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vk_.create_buffer(device_, &bci, nullptr, &buf) != VK_SUCCESS) {
    buf = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements req{};
  vk_.get_buffer_memory_requirements(device_, buf, &req);
  const auto mt = find_memory_type(req.memoryTypeBits, mem_props);
  if (mt == std::numeric_limits<std::uint32_t>::max()) {
    vk_.destroy_buffer(device_, buf, nullptr);
    buf = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryAllocateInfo mai{};
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = mt;
  if (vk_.allocate_memory(device_, &mai, nullptr, &mem) != VK_SUCCESS) {
    vk_.destroy_buffer(device_, buf, nullptr);
    buf = VK_NULL_HANDLE;
    mem = VK_NULL_HANDLE;
    return false;
  }
  if (vk_.bind_buffer_memory(device_, buf, mem, 0) != VK_SUCCESS) {
    vk_.destroy_buffer(device_, buf, nullptr);
    vk_.free_memory(device_, mem, nullptr);
    buf = VK_NULL_HANDLE;
    mem = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

void VkRenderer::destroy_atlas_resources() {
  if (device_ == VK_NULL_HANDLE) {
    return;
  }
  for (auto& f : frames_) {
    if (f.atlas_staging_mapped != nullptr && f.atlas_staging_mem != VK_NULL_HANDLE && vk_.unmap_memory != nullptr) {
      vk_.unmap_memory(device_, f.atlas_staging_mem);
      f.atlas_staging_mapped = nullptr;
    }
    if (f.atlas_staging_buf != VK_NULL_HANDLE && vk_.destroy_buffer != nullptr) {
      vk_.destroy_buffer(device_, f.atlas_staging_buf, nullptr);
      f.atlas_staging_buf = VK_NULL_HANDLE;
    }
    if (f.atlas_staging_mem != VK_NULL_HANDLE && vk_.free_memory != nullptr) {
      vk_.free_memory(device_, f.atlas_staging_mem, nullptr);
      f.atlas_staging_mem = VK_NULL_HANDLE;
    }
  }
  if (atlas_view_ != VK_NULL_HANDLE && vk_.destroy_image_view != nullptr) {
    vk_.destroy_image_view(device_, atlas_view_, nullptr);
    atlas_view_ = VK_NULL_HANDLE;
  }
  if (atlas_image_ != VK_NULL_HANDLE && vk_.destroy_image != nullptr) {
    vk_.destroy_image(device_, atlas_image_, nullptr);
    atlas_image_ = VK_NULL_HANDLE;
  }
  if (atlas_mem_ != VK_NULL_HANDLE && vk_.free_memory != nullptr) {
    vk_.free_memory(device_, atlas_mem_, nullptr);
    atlas_mem_ = VK_NULL_HANDLE;
  }
  atlas_width_ = 0U;
  atlas_height_ = 0U;
  atlas_staging_bytes_ = 0U;
  atlas_initialized_ = false;
}

bool VkRenderer::create_atlas_resources(std::uint32_t w, std::uint32_t h, std::string& err) {
  const std::uint32_t clamped_w = std::clamp(w, 64U, max_image_dim_2d_);
  const std::uint32_t clamped_h = std::clamp(h, 64U, max_image_dim_2d_);

  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.format = VK_FORMAT_R8_UNORM;
  ici.extent = VkExtent3D{clamped_w, clamped_h, 1U};
  ici.mipLevels = 1U;
  ici.arrayLayers = 1U;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (vk_.create_image(device_, &ici, nullptr, &atlas_image_) != VK_SUCCESS) {
    atlas_image_ = VK_NULL_HANDLE;
    err = "failed to create glyph atlas VkImage";
    return false;
  }

  VkMemoryRequirements req{};
  vk_.get_image_memory_requirements(device_, atlas_image_, &req);
  const auto mt = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mt == std::numeric_limits<std::uint32_t>::max()) {
    destroy_atlas_resources();
    err = "no device-local memory type for glyph atlas";
    return false;
  }
  VkMemoryAllocateInfo mai{};
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = mt;
  if (vk_.allocate_memory(device_, &mai, nullptr, &atlas_mem_) != VK_SUCCESS ||
      vk_.bind_image_memory(device_, atlas_image_, atlas_mem_, 0) != VK_SUCCESS) {
    destroy_atlas_resources();
    err = "failed to allocate/bind glyph atlas memory";
    return false;
  }

  VkImageViewCreateInfo ivci{};
  ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  ivci.image = atlas_image_;
  ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  ivci.format = VK_FORMAT_R8_UNORM;
  ivci.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vk_.create_image_view(device_, &ivci, nullptr, &atlas_view_) != VK_SUCCESS) {
    destroy_atlas_resources();
    err = "failed to create glyph atlas image view";
    return false;
  }

  if (atlas_sampler_ == VK_NULL_HANDLE) {
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxAnisotropy = 1.0F;
    if (vk_.create_sampler(device_, &sci, nullptr, &atlas_sampler_) != VK_SUCCESS) {
      destroy_atlas_resources();
      err = "failed to create glyph atlas sampler";
      return false;
    }
  }

  const VkDeviceSize atlas_bytes = static_cast<VkDeviceSize>(clamped_w) * clamped_h;
  const std::uint32_t frame_count = active_frame_count();
  for (std::uint32_t i = 0U; i < frame_count; ++i) {
    auto& f = frames_[i];
    if (!create_buffer(atlas_bytes,
                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       f.atlas_staging_buf,
                       f.atlas_staging_mem) ||
        vk_.map_memory(device_, f.atlas_staging_mem, 0, atlas_bytes, 0, &f.atlas_staging_mapped) != VK_SUCCESS) {
      destroy_atlas_resources();
      err = "failed to create per-frame glyph atlas staging buffer";
      return false;
    }
  }

  atlas_width_ = clamped_w;
  atlas_height_ = clamped_h;
  atlas_staging_bytes_ = atlas_bytes;
  atlas_initialized_ = false;
  return true;
}

void VkRenderer::update_atlas_descriptors() {
  VkDescriptorImageInfo dii{};
  dii.sampler = atlas_sampler_;
  dii.imageView = atlas_view_;
  dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

  const std::uint32_t frame_count = active_frame_count();
  for (std::uint32_t i = 0U; i < frame_count; ++i) {
    auto& f = frames_[i];
    if (f.desc_set == VK_NULL_HANDLE) {
      continue;
    }
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = f.desc_set;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &dii;
    vk_.update_descriptor_sets(device_, 1, &write, 0, nullptr);
  }
}

bool VkRenderer::ensure_atlas_resources(const AtlasUploadView& atlas) {
  const std::uint32_t target_w = std::clamp(atlas.width, 64U, max_image_dim_2d_);
  const std::uint32_t target_h = std::clamp(atlas.height, 64U, max_image_dim_2d_);
  if (atlas_image_ != VK_NULL_HANDLE && atlas_width_ == target_w && atlas_height_ == target_h) {
    return true;
  }
  if (vk_.device_wait_idle(device_) != VK_SUCCESS) {
    device_lost_ = true;
    return false;
  }
  destroy_atlas_resources();
  std::string err;
  if (!create_atlas_resources(target_w, target_h, err)) {
    return false;
  }
  update_atlas_descriptors();
  return true;
}

bool VkRenderer::ensure_instance_capacity(FrameSync& f, std::uint32_t needed) {
  if (needed <= f.instance_capacity && f.instance_buf != VK_NULL_HANDLE) {
    return true;
  }
  const std::uint32_t target_cap = std::bit_ceil(std::max(needed, kInitialInstances));
  const VkDeviceSize new_bytes = static_cast<VkDeviceSize>(target_cap) * sizeof(UiInstance);

  VkBuffer new_buf{VK_NULL_HANDLE};
  VkDeviceMemory new_mem{VK_NULL_HANDLE};
  void* new_mapped{nullptr};
  if (!create_buffer(new_bytes,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     new_buf,
                     new_mem) ||
      vk_.map_memory(device_, new_mem, 0, new_bytes, 0, &new_mapped) != VK_SUCCESS) {
    if (new_buf != VK_NULL_HANDLE) {
      vk_.destroy_buffer(device_, new_buf, nullptr);
    }
    if (new_mem != VK_NULL_HANDLE) {
      vk_.free_memory(device_, new_mem, nullptr);
    }
    return false;
  }

  // Precondition: caller waited on f.in_flight.
  if (f.instance_mapped != nullptr && f.instance_mem != VK_NULL_HANDLE) {
    vk_.unmap_memory(device_, f.instance_mem);
  }
  if (f.instance_buf != VK_NULL_HANDLE) {
    vk_.destroy_buffer(device_, f.instance_buf, nullptr);
  }
  if (f.instance_mem != VK_NULL_HANDLE) {
    vk_.free_memory(device_, f.instance_mem, nullptr);
  }

  f.instance_buf = new_buf;
  f.instance_mem = new_mem;
  f.instance_mapped = new_mapped;
  f.instance_capacity = target_cap;

  VkDescriptorBufferInfo dbi{};
  dbi.buffer = f.instance_buf;
  dbi.offset = 0;
  dbi.range = new_bytes;

  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = f.desc_set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  write.pBufferInfo = &dbi;
  vk_.update_descriptor_sets(device_, 1, &write, 0, nullptr);
  return true;
}

bool VkRenderer::recreate_signaled_fence(FrameSync& f) {
  if (device_ == VK_NULL_HANDLE) {
    return false;
  }
  if (f.in_flight != VK_NULL_HANDLE && vk_.destroy_fence != nullptr) {
    vk_.destroy_fence(device_, f.in_flight, nullptr);
    f.in_flight = VK_NULL_HANDLE;
  }
  VkFenceCreateInfo fnci{};
  fnci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  fnci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
  if (vk_.create_fence(device_, &fnci, nullptr, &f.in_flight) != VK_SUCCESS) {
    f.in_flight = VK_NULL_HANDLE;
    device_lost_ = true;
    return false;
  }
  return true;
}

bool VkRenderer::recreate_pending_semaphores() {
  if (device_ == VK_NULL_HANDLE) {
    return false;
  }
  const std::uint32_t frame_count = active_frame_count();
  VkSemaphoreCreateInfo smci{};
  smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  for (std::uint32_t i = 0U; i < frame_count; ++i) {
    auto& f = frames_[i];
    if (!f.acquire_sem_pending) {
      continue;
    }
    if (f.image_available != VK_NULL_HANDLE && vk_.destroy_semaphore != nullptr) {
      vk_.destroy_semaphore(device_, f.image_available, nullptr);
      f.image_available = VK_NULL_HANDLE;
    }
    if (vk_.create_semaphore(device_, &smci, nullptr, &f.image_available) != VK_SUCCESS) {
      f.image_available = VK_NULL_HANDLE;
      device_lost_ = true;
      return false;
    }
    f.acquire_sem_pending = false;
  }
  return true;
}

void VkRenderer::destroy_render_pass_and_pipelines() {
  if (device_ == VK_NULL_HANDLE) {
    return;
  }
  if (mask_pipeline_ != VK_NULL_HANDLE && vk_.destroy_pipeline != nullptr) {
    vk_.destroy_pipeline(device_, mask_pipeline_, nullptr);
    mask_pipeline_ = VK_NULL_HANDLE;
  }
  if (pipeline_ != VK_NULL_HANDLE && vk_.destroy_pipeline != nullptr) {
    vk_.destroy_pipeline(device_, pipeline_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
  }
  if (render_pass_ != VK_NULL_HANDLE && vk_.destroy_render_pass != nullptr) {
    vk_.destroy_render_pass(device_, render_pass_, nullptr);
    render_pass_ = VK_NULL_HANDLE;
  }
}

bool VkRenderer::create_render_pass_and_pipelines(VkFormat target_format,
                                                  VkImageLayout final_layout,
                                                  std::string& err) {
  color_format_ = target_format;
  target_is_srgb_ = (target_format == VK_FORMAT_B8G8R8A8_SRGB || target_format == VK_FORMAT_R8G8B8A8_SRGB);

  VkAttachmentDescription color_att{};
  color_att.format = color_format_;
  color_att.samples = VK_SAMPLE_COUNT_1_BIT;
  color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  color_att.finalLayout = final_layout;

  VkAttachmentReference color_ref{};
  color_ref.attachment = 0;
  color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color_ref;

  std::array<VkSubpassDependency, 2> deps{};
  deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  deps[0].dstSubpass = 0;
  deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].srcAccessMask = 0;
  deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

  std::uint32_t dep_count = 1U;
  if (final_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
    // Synchronize offscreen color writes with the subsequent vkCmdCopyImageToBuffer readback.
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dep_count = 2U;
  }

  VkRenderPassCreateInfo rpci{};
  rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  rpci.attachmentCount = 1;
  rpci.pAttachments = &color_att;
  rpci.subpassCount = 1;
  rpci.pSubpasses = &subpass;
  rpci.dependencyCount = dep_count;
  rpci.pDependencies = deps.data();
  if (vk_.create_render_pass(device_, &rpci, nullptr, &render_pass_) != VK_SUCCESS) {
    render_pass_ = VK_NULL_HANDLE;
    err = "failed to create Vulkan render pass";
    return false;
  }

  VkShaderModule vert_mod{VK_NULL_HANDLE};
  VkShaderModule frag_mod{VK_NULL_HANDLE};
  VkShaderModuleCreateInfo vci{};
  vci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  vci.codeSize = kUiVertSpv.size() * sizeof(std::uint32_t);
  vci.pCode = kUiVertSpv.data();
  VkShaderModuleCreateInfo fci{};
  fci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  fci.codeSize = kUiFragSpv.size() * sizeof(std::uint32_t);
  fci.pCode = kUiFragSpv.data();
  if (vk_.create_shader_module(device_, &vci, nullptr, &vert_mod) != VK_SUCCESS ||
      vk_.create_shader_module(device_, &fci, nullptr, &frag_mod) != VK_SUCCESS) {
    if (vert_mod != VK_NULL_HANDLE) {
      vk_.destroy_shader_module(device_, vert_mod, nullptr);
    }
    if (frag_mod != VK_NULL_HANDLE) {
      vk_.destroy_shader_module(device_, frag_mod, nullptr);
    }
    destroy_render_pass_and_pipelines();
    err = "failed to create SPIR-V shader modules";
    return false;
  }

  std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert_mod;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag_mod;
  stages[1].pName = "main";

  VkPipelineVertexInputStateCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

  VkPipelineInputAssemblyStateCreateInfo ia{};
  ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

  VkPipelineViewportStateCreateInfo vp{};
  vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  vp.viewportCount = 1;
  vp.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo rs{};
  rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
  rs.lineWidth = 1.0F;

  VkPipelineMultisampleStateCreateInfo ms{};
  ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  VkPipelineColorBlendAttachmentState cba{};
  cba.blendEnable = VK_TRUE;
  cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.colorBlendOp = VK_BLEND_OP_ADD;
  cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.alphaBlendOp = VK_BLEND_OP_ADD;
  cba.colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

  VkPipelineColorBlendStateCreateInfo cb{};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.logicOp = VK_LOGIC_OP_COPY;
  cb.attachmentCount = 1;
  cb.pAttachments = &cba;

  std::array<VkDynamicState, 2> dyn_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  ds.dynamicStateCount = static_cast<std::uint32_t>(dyn_states.size());
  ds.pDynamicStates = dyn_states.data();

  VkGraphicsPipelineCreateInfo gpci{};
  gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  gpci.stageCount = static_cast<std::uint32_t>(stages.size());
  gpci.pStages = stages.data();
  gpci.pVertexInputState = &vi;
  gpci.pInputAssemblyState = &ia;
  gpci.pViewportState = &vp;
  gpci.pRasterizationState = &rs;
  gpci.pMultisampleState = &ms;
  gpci.pColorBlendState = &cb;
  gpci.pDynamicState = &ds;
  gpci.layout = pipeline_layout_;
  gpci.renderPass = render_pass_;
  gpci.subpass = 0;

  const VkResult pipe_res = vk_.create_graphics_pipelines(device_, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline_);
  VkResult mask_pipe_res = VK_SUCCESS;
  if (pipe_res == VK_SUCCESS && alpha_mode_ != CompositeAlphaMode::opaque) {
    VkPipelineColorBlendAttachmentState mask_cba{};
    mask_cba.blendEnable = VK_TRUE;
    mask_cba.colorBlendOp = VK_BLEND_OP_ADD;
    mask_cba.alphaBlendOp = VK_BLEND_OP_ADD;
    if (alpha_mode_ == CompositeAlphaMode::pre_multiplied) {
      // Exact premultiplied window corner cutout: (dst.rgb, dst.a) *= winMask
      mask_cba.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
      mask_cba.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      mask_cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      mask_cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      mask_cba.colorWriteMask =
          VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    } else {
      // Exact straight/post-multiplied window corner cutout: dst.rgb unchanged, dst.a *= winMask
      mask_cba.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
      mask_cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
      mask_cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      mask_cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      mask_cba.colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
    }
    VkPipelineColorBlendStateCreateInfo mask_cb = cb;
    mask_cb.pAttachments = &mask_cba;
    VkGraphicsPipelineCreateInfo mask_gpci = gpci;
    mask_gpci.pColorBlendState = &mask_cb;
    mask_pipe_res = vk_.create_graphics_pipelines(device_, VK_NULL_HANDLE, 1, &mask_gpci, nullptr, &mask_pipeline_);
  }
  vk_.destroy_shader_module(device_, vert_mod, nullptr);
  vk_.destroy_shader_module(device_, frag_mod, nullptr);
  if (pipe_res != VK_SUCCESS || mask_pipe_res != VK_SUCCESS) {
    destroy_render_pass_and_pipelines();
    err = "failed to create Vulkan graphics pipeline";
    return false;
  }
  return true;
}

bool VkRenderer::create_core_resources(VkFormat target_format, VkImageLayout final_layout, std::string& err) {
  std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
  bindings[0].binding = 0;
  bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  bindings[0].descriptorCount = 1;
  bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

  bindings[1].binding = 1;
  bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  bindings[1].descriptorCount = 1;
  bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

  VkDescriptorSetLayoutCreateInfo dslci{};
  dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  dslci.bindingCount = static_cast<std::uint32_t>(bindings.size());
  dslci.pBindings = bindings.data();
  if (vk_.create_descriptor_set_layout(device_, &dslci, nullptr, &desc_layout_) != VK_SUCCESS) {
    err = "failed to create descriptor set layout";
    return false;
  }

  VkPushConstantRange pcr{};
  pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pcr.offset = 0;
  pcr.size = sizeof(PushConstants);

  VkPipelineLayoutCreateInfo plci{};
  plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  plci.setLayoutCount = 1;
  plci.pSetLayouts = &desc_layout_;
  plci.pushConstantRangeCount = 1;
  plci.pPushConstantRanges = &pcr;
  if (vk_.create_pipeline_layout(device_, &plci, nullptr, &pipeline_layout_) != VK_SUCCESS) {
    err = "failed to create pipeline layout";
    return false;
  }

  if (!create_render_pass_and_pipelines(target_format, final_layout, err)) {
    return false;
  }

  if (!create_atlas_resources(kDefaultAtlasWidth, kDefaultAtlasHeight, err)) {
    return false;
  }

  VkCommandPoolCreateInfo cpci{};
  cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  cpci.queueFamilyIndex = graphics_family_;
  if (vk_.create_command_pool(device_, &cpci, nullptr, &cmd_pool_) != VK_SUCCESS) {
    err = "failed to create Vulkan command pool";
    return false;
  }

  const std::uint32_t frame_count = active_frame_count();
  std::array<VkDescriptorPoolSize, 2> pool_sizes{{
      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, frame_count},
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, frame_count},
  }};
  VkDescriptorPoolCreateInfo dpci{};
  dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  dpci.maxSets = frame_count;
  dpci.poolSizeCount = static_cast<std::uint32_t>(pool_sizes.size());
  dpci.pPoolSizes = pool_sizes.data();
  if (vk_.create_descriptor_pool(device_, &dpci, nullptr, &desc_pool_) != VK_SUCCESS) {
    err = "failed to create descriptor pool";
    return false;
  }

  for (std::uint32_t i = 0; i < frame_count; ++i) {
    auto& f = frames_[i];
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = cmd_pool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    if (vk_.allocate_command_buffers(device_, &cbai, &f.cmd) != VK_SUCCESS) {
      err = "failed to allocate command buffer";
      return false;
    }

    VkSemaphoreCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fnci{};
    fnci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fnci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (!offscreen_) {
      if (vk_.create_semaphore(device_, &smci, nullptr, &f.image_available) != VK_SUCCESS) {
        err = "failed to create acquire semaphore";
        return false;
      }
    }
    if (vk_.create_fence(device_, &fnci, nullptr, &f.in_flight) != VK_SUCCESS) {
      err = "failed to create frame fence";
      return false;
    }

    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = desc_pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &desc_layout_;
    if (vk_.allocate_descriptor_sets(device_, &dsai, &f.desc_set) != VK_SUCCESS) {
      err = "failed to allocate descriptor set";
      return false;
    }

    if (!ensure_instance_capacity(f, kInitialInstances)) {
      err = "failed to create per-frame instance SSBO";
      return false;
    }
  }
  update_atlas_descriptors();
  return true;
}

bool VkRenderer::create_swapchain(std::uint32_t w, std::uint32_t h, std::string& err) {
  VkSurfaceCapabilitiesKHR caps{};
  if (vk_.get_physical_device_surface_capabilities_khr(physical_device_, surface_, &caps) != VK_SUCCESS) {
    err = "failed to query Vulkan surface capabilities";
    return false;
  }

  std::uint32_t fmt_count = 0;
  if (vk_.get_physical_device_surface_formats_khr(physical_device_, surface_, &fmt_count, nullptr) != VK_SUCCESS ||
      fmt_count == 0U) {
    err = "no Vulkan surface formats available";
    return false;
  }
  std::vector<VkSurfaceFormatKHR> formats(fmt_count);
  if (vk_.get_physical_device_surface_formats_khr(physical_device_, surface_, &fmt_count, formats.data()) !=
      VK_SUCCESS) {
    err = "failed to enumerate Vulkan surface formats";
    return false;
  }

  VkSurfaceFormatKHR chosen = formats[0];
  bool pinned_existing = false;
  if (render_pass_ != VK_NULL_HANDLE) {
    for (const auto& f : formats) {
      if (f.format == color_format_) {
        chosen = f;
        pinned_existing = true;
        break;
      }
    }
  }
  if (!pinned_existing) {
    for (const auto& f : formats) {
      if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) {
        chosen = f;
        break;
      }
    }
  }

  std::uint32_t pm_count = 0;
  vk_.get_physical_device_surface_present_modes_khr(physical_device_, surface_, &pm_count, nullptr);
  std::vector<VkPresentModeKHR> modes(pm_count);
  vk_.get_physical_device_surface_present_modes_khr(physical_device_, surface_, &pm_count, modes.data());
  // Prefer VK_PRESENT_MODE_FIFO_KHR (always supported, tear-free, vsync-paced; avoids idle MAILBOX spin).
  const VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
  present_mode_name_ = "FIFO";
  static_cast<void>(modes);

  if (caps.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
    extent_ = caps.currentExtent;
  } else {
    extent_.width = std::clamp(w, caps.minImageExtent.width, caps.maxImageExtent.width);
    extent_.height = std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height);
  }
  extent_.width = std::max(extent_.width, 1U);
  extent_.height = std::max(extent_.height, 1U);

  std::uint32_t img_count = caps.minImageCount + 1U;
  if (caps.maxImageCount > 0U && img_count > caps.maxImageCount) {
    img_count = caps.maxImageCount;
  }

  using CompositeAlphaBit = decltype(VkSwapchainCreateInfoKHR::compositeAlpha);
  CompositeAlphaBit composite_alpha = static_cast<CompositeAlphaBit>(VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
  CompositeAlphaMode chosen_alpha_mode = CompositeAlphaMode::opaque;
  if (window_transparency_requested_) {
    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0U) {
      composite_alpha = static_cast<CompositeAlphaBit>(VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);
      chosen_alpha_mode = CompositeAlphaMode::pre_multiplied;
    } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0U) {
      composite_alpha = static_cast<CompositeAlphaBit>(VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR);
      chosen_alpha_mode = CompositeAlphaMode::post_multiplied;
    } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0U) {
      composite_alpha = static_cast<CompositeAlphaBit>(VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR);
      chosen_alpha_mode = CompositeAlphaMode::pre_multiplied;
    }
  }

  const bool alpha_changed = (render_pass_ != VK_NULL_HANDLE && chosen_alpha_mode != alpha_mode_);
  const bool format_changed = (render_pass_ != VK_NULL_HANDLE && chosen.format != color_format_);
  alpha_mode_ = chosen_alpha_mode;

  destroy_swapchain_attachments();
  VkSwapchainKHR old_swapchain = swapchain_;

  VkSwapchainCreateInfoKHR sci{};
  sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  sci.surface = surface_;
  sci.minImageCount = img_count;
  sci.imageFormat = chosen.format;
  sci.imageColorSpace = chosen.colorSpace;
  sci.imageExtent = extent_;
  sci.imageArrayLayers = 1U;
  sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  sci.preTransform = caps.currentTransform;
  sci.compositeAlpha = composite_alpha;
  sci.presentMode = present_mode;
  sci.clipped = VK_TRUE;
  sci.oldSwapchain = old_swapchain;

  VkSwapchainKHR new_swapchain{VK_NULL_HANDLE};
  const VkResult sc_res = vk_.create_swapchain_khr(device_, &sci, nullptr, &new_swapchain);
  if (old_swapchain != VK_NULL_HANDLE) {
    vk_.destroy_swapchain_khr(device_, old_swapchain, nullptr);
    swapchain_ = VK_NULL_HANDLE;
  }
  if (sc_res != VK_SUCCESS) {
    err = "failed to create Vulkan swapchain";
    return false;
  }
  swapchain_ = new_swapchain;

  std::uint32_t sc_count = 0;
  if (vk_.get_swapchain_images_khr(device_, swapchain_, &sc_count, nullptr) != VK_SUCCESS || sc_count == 0U) {
    err = "failed to query swapchain images";
    return false;
  }
  swapchain_images_.resize(sc_count);
  if (vk_.get_swapchain_images_khr(device_, swapchain_, &sc_count, swapchain_images_.data()) != VK_SUCCESS) {
    err = "failed to retrieve swapchain images";
    return false;
  }

  if (render_pass_ == VK_NULL_HANDLE) {
    if (!create_core_resources(chosen.format, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, err)) {
      return false;
    }
  } else if (format_changed || alpha_changed) {
    destroy_render_pass_and_pipelines();
    if (!create_render_pass_and_pipelines(chosen.format, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, err)) {
      return false;
    }
  }

  swapchain_views_.resize(sc_count, VK_NULL_HANDLE);
  framebuffers_.resize(sc_count, VK_NULL_HANDLE);
  present_semaphores_.resize(sc_count, VK_NULL_HANDLE);

  VkSemaphoreCreateInfo smci{};
  smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

  for (std::uint32_t i = 0; i < sc_count; ++i) {
    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = swapchain_images_[i];
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = chosen.format;
    ivci.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vk_.create_image_view(device_, &ivci, nullptr, &swapchain_views_[i]) != VK_SUCCESS) {
      err = "failed to create swapchain image view";
      return false;
    }

    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = render_pass_;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &swapchain_views_[i];
    fbci.width = extent_.width;
    fbci.height = extent_.height;
    fbci.layers = 1;
    if (vk_.create_framebuffer(device_, &fbci, nullptr, &framebuffers_[i]) != VK_SUCCESS) {
      err = "failed to create swapchain framebuffer";
      return false;
    }

    if (vk_.create_semaphore(device_, &smci, nullptr, &present_semaphores_[i]) != VK_SUCCESS) {
      err = "failed to create per-image present semaphore";
      return false;
    }
  }
  swapchain_dirty_ = false;
  return true;
}

void VkRenderer::destroy_swapchain_attachments() {
  if (device_ == VK_NULL_HANDLE) {
    return;
  }
  if (vk_.destroy_semaphore != nullptr) {
    for (auto sem : present_semaphores_) {
      if (sem != VK_NULL_HANDLE) {
        vk_.destroy_semaphore(device_, sem, nullptr);
      }
    }
  }
  present_semaphores_.clear();
  if (vk_.destroy_framebuffer != nullptr) {
    for (auto fb : framebuffers_) {
      if (fb != VK_NULL_HANDLE) {
        vk_.destroy_framebuffer(device_, fb, nullptr);
      }
    }
  }
  framebuffers_.clear();
  if (vk_.destroy_image_view != nullptr) {
    for (auto iv : swapchain_views_) {
      if (iv != VK_NULL_HANDLE) {
        vk_.destroy_image_view(device_, iv, nullptr);
      }
    }
  }
  swapchain_views_.clear();
  swapchain_images_.clear();
}

void VkRenderer::destroy_swapchain() {
  if (device_ == VK_NULL_HANDLE) {
    return;
  }
  destroy_swapchain_attachments();
  if (swapchain_ != VK_NULL_HANDLE && vk_.destroy_swapchain_khr != nullptr) {
    vk_.destroy_swapchain_khr(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
  }
}

bool VkRenderer::recreate_swapchain(std::uint32_t w, std::uint32_t h) {
  if (offscreen_ || device_ == VK_NULL_HANDLE || device_lost_ || w == 0U || h == 0U) {
    return false;
  }
  if (vk_.device_wait_idle(device_) != VK_SUCCESS) {
    device_lost_ = true;
    return false;
  }
  if (!recreate_pending_semaphores()) {
    return false;
  }
  std::string err;
  return create_swapchain(w, h, err);
}

bool VkRenderer::create_offscreen_target(std::uint32_t w, std::uint32_t h, std::string& err) {
  extent_ = VkExtent2D{std::max(w, 1U), std::max(h, 1U)};

  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.format = VK_FORMAT_R8G8B8A8_UNORM;
  ici.extent = VkExtent3D{extent_.width, extent_.height, 1U};
  ici.mipLevels = 1U;
  ici.arrayLayers = 1U;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (vk_.create_image(device_, &ici, nullptr, &offscreen_image_) != VK_SUCCESS) {
    err = "failed to create offscreen VkImage";
    return false;
  }

  VkMemoryRequirements req{};
  vk_.get_image_memory_requirements(device_, offscreen_image_, &req);
  const auto mt = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mt == std::numeric_limits<std::uint32_t>::max()) {
    err = "no memory type for offscreen image";
    return false;
  }
  VkMemoryAllocateInfo mai{};
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = mt;
  if (vk_.allocate_memory(device_, &mai, nullptr, &offscreen_mem_) != VK_SUCCESS ||
      vk_.bind_image_memory(device_, offscreen_image_, offscreen_mem_, 0) != VK_SUCCESS) {
    err = "failed to bind offscreen image memory";
    return false;
  }

  VkImageViewCreateInfo ivci{};
  ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  ivci.image = offscreen_image_;
  ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
  ivci.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vk_.create_image_view(device_, &ivci, nullptr, &offscreen_view_) != VK_SUCCESS) {
    err = "failed to create offscreen image view";
    return false;
  }

  alpha_mode_ = CompositeAlphaMode::post_multiplied;
  if (!create_core_resources(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, err)) {
    return false;
  }

  VkFramebufferCreateInfo fbci{};
  fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fbci.renderPass = render_pass_;
  fbci.attachmentCount = 1;
  fbci.pAttachments = &offscreen_view_;
  fbci.width = extent_.width;
  fbci.height = extent_.height;
  fbci.layers = 1;
  if (vk_.create_framebuffer(device_, &fbci, nullptr, &offscreen_fb_) != VK_SUCCESS) {
    err = "failed to create offscreen framebuffer";
    return false;
  }

  const VkDeviceSize read_bytes = static_cast<VkDeviceSize>(extent_.width) * extent_.height * 4ULL;
  if (!create_buffer(read_bytes,
                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     readback_buf_,
                     readback_mem_)) {
    err = "failed to create offscreen readback buffer";
    return false;
  }
  return true;
}

bool VkRenderer::init_window(WindowSurfaceHooks hooks,
                             bool enable_validation,
                             std::string& error_out,
                             bool enable_transparency) {
  offscreen_ = false;
  device_lost_ = false;
  surface_hooks_ = std::move(hooks);
  window_transparency_requested_ = enable_transparency;

  if (!load_global_api(surface_hooks_.get_instance_proc_addr, error_out)) {
    return false;
  }
  if (surface_hooks_.instance_extensions.empty() || !surface_hooks_.create_surface) {
    error_out = "incomplete window surface hooks";
    return false;
  }
  if (!create_instance(surface_hooks_.instance_extensions, enable_validation, error_out)) {
    return false;
  }
  if (!surface_hooks_.create_surface(instance_, surface_, error_out) || surface_ == VK_NULL_HANDLE) {
    if (error_out.empty()) {
      error_out = "failed to create Vulkan window surface";
    }
    return false;
  }

  const auto candidates = rank_physical_devices(true);
  if (candidates.empty()) {
    error_out = "no suitable Vulkan graphics/present device found";
    return false;
  }

  const VkExtent2D init_ext = query_window_pixel_extent();
  const std::uint32_t w = std::max(init_ext.width, 1U);
  const std::uint32_t h = std::max(init_ext.height, 1U);

  std::string last_err;
  for (const DeviceCandidate& cand : candidates) {
    std::string cand_err;
    if (create_device_for_candidate(cand, true, cand_err) && create_swapchain(w, h, cand_err)) {
      return true;
    }
    last_err = std::format("{}: {}", cand.device_name, cand_err);
    destroy_device_resources();
  }
  error_out = last_err.empty() ? "failed to initialize Vulkan window device" : last_err;
  return false;
}

bool VkRenderer::init_offscreen(std::uint32_t width,
                                std::uint32_t height,
                                bool enable_validation,
                                std::string& error_out) {
  offscreen_ = true;
  device_lost_ = false;
  dl_vulkan_ = ::dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (dl_vulkan_ == nullptr) {
    dl_vulkan_ = ::dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  }
  if (dl_vulkan_ == nullptr) {
    error_out = "failed to dlopen libvulkan.so.1";
    return false;
  }
  auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(::dlsym(dl_vulkan_, "vkGetInstanceProcAddr"));
  if (!load_global_api(gipa, error_out)) {
    return false;
  }
  if (!create_instance({}, enable_validation, error_out)) {
    return false;
  }
  const auto candidates = rank_physical_devices(false);
  if (candidates.empty()) {
    error_out = "no suitable Vulkan offscreen device found";
    return false;
  }
  std::string last_err;
  for (const DeviceCandidate& cand : candidates) {
    std::string cand_err;
    if (create_device_for_candidate(cand, false, cand_err) && create_offscreen_target(width, height, cand_err)) {
      return true;
    }
    last_err = std::format("{}: {}", cand.device_name, cand_err);
    destroy_device_resources();
  }
  error_out = last_err.empty() ? "failed to initialize Vulkan offscreen device" : last_err;
  return false;
}

bool VkRenderer::upload_atlas_if_dirty(FrameSync& f, const AtlasUploadView& atlas, bool& did_upload) {
  did_upload = false;
  if (!atlas.dirty && atlas_initialized_) {
    return true;
  }
  if (f.atlas_staging_mapped == nullptr || f.atlas_staging_buf == VK_NULL_HANDLE || atlas_width_ == 0U ||
      atlas_height_ == 0U || atlas.width == 0U) {
    return false;
  }

  const std::uint32_t src_rows_total = static_cast<std::uint32_t>(atlas.pixels.size() / atlas.width);
  const std::uint32_t max_rows = std::min({atlas_height_, atlas.height, src_rows_total});
  const std::uint32_t y0 = atlas_initialized_ ? std::min(atlas.dirty_row_start, max_rows) : 0U;
  const std::uint32_t y1 = atlas_initialized_ ? std::min(atlas.dirty_row_end, max_rows) : max_rows;
  if (y1 <= y0) {
    did_upload = atlas_initialized_;
    return true;
  }

  const std::size_t dst_row_offset = static_cast<std::size_t>(y0) * static_cast<std::size_t>(atlas_width_);
  const std::size_t avail_dst_bytes = dst_row_offset < static_cast<std::size_t>(atlas_staging_bytes_)
                                          ? (static_cast<std::size_t>(atlas_staging_bytes_) - dst_row_offset)
                                          : 0U;
  const std::uint32_t max_dst_rows = static_cast<std::uint32_t>(avail_dst_bytes / atlas_width_);
  const std::uint32_t copy_rows = std::min(y1 - y0, max_dst_rows);
  if (copy_rows == 0U) {
    return true;
  }

  // Precondition: caller waited on f.in_flight; image barrier below orders transfer before fragment sampling.
  auto* dst_base = static_cast<std::uint8_t*>(f.atlas_staging_mapped) + dst_row_offset;
  if (atlas.width == atlas_width_) {
    const std::size_t copy_bytes = static_cast<std::size_t>(copy_rows) * static_cast<std::size_t>(atlas_width_);
    std::memcpy(dst_base, atlas.pixels.data() + dst_row_offset, copy_bytes);
  } else {
    const std::size_t row_copy = std::min(atlas.width, atlas_width_);
    for (std::uint32_t r = 0U; r < copy_rows; ++r) {
      const std::uint8_t* src_row =
          atlas.pixels.data() + static_cast<std::size_t>(y0 + r) * static_cast<std::size_t>(atlas.width);
      std::uint8_t* dst_row = dst_base + static_cast<std::size_t>(r) * static_cast<std::size_t>(atlas_width_);
      std::memcpy(dst_row, src_row, row_copy);
      if (row_copy < atlas_width_) {
        std::memset(dst_row + row_copy, 0, atlas_width_ - row_copy);
      }
    }
  }

  VkImageMemoryBarrier to_dst{};
  to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  to_dst.oldLayout = atlas_initialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
  to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_dst.image = atlas_image_;
  to_dst.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  to_dst.srcAccessMask = atlas_initialized_ ? VK_ACCESS_SHADER_READ_BIT : 0;
  to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

  vk_.cmd_pipeline_barrier(f.cmd,
                           atlas_initialized_ ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                              : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0,
                           0,
                           nullptr,
                           0,
                           nullptr,
                           1,
                           &to_dst);

  VkBufferImageCopy region{};
  region.bufferOffset = static_cast<VkDeviceSize>(dst_row_offset);
  region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageOffset = VkOffset3D{0, static_cast<std::int32_t>(y0), 0};
  region.imageExtent = VkExtent3D{atlas_width_, copy_rows, 1U};
  vk_.cmd_copy_buffer_to_image(f.cmd,
                               f.atlas_staging_buf,
                               atlas_image_,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               1,
                               &region);

  VkImageMemoryBarrier to_read{};
  to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  to_read.image = atlas_image_;
  to_read.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

  vk_.cmd_pipeline_barrier(f.cmd,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                           0,
                           0,
                           nullptr,
                           0,
                           nullptr,
                           1,
                           &to_read);

  did_upload = true;
  return true;
}

void VkRenderer::record_ui_pass(const FrameSync& f,
                                VkFramebuffer framebuffer,
                                const FrameView& frame,
                                std::uint32_t count,
                                bool apply_srgb_clear) {
  VkClearValue clear{};
  clear.color.float32[0] = apply_srgb_clear ? srgb_to_linear_channel(frame.clear_rgba[0]) : frame.clear_rgba[0];
  clear.color.float32[1] = apply_srgb_clear ? srgb_to_linear_channel(frame.clear_rgba[1]) : frame.clear_rgba[1];
  clear.color.float32[2] = apply_srgb_clear ? srgb_to_linear_channel(frame.clear_rgba[2]) : frame.clear_rgba[2];
  clear.color.float32[3] = 1.0F;

  VkRenderPassBeginInfo rpbi{};
  rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rpbi.renderPass = render_pass_;
  rpbi.framebuffer = framebuffer;
  rpbi.renderArea = VkRect2D{{0, 0}, extent_};
  rpbi.clearValueCount = 1;
  rpbi.pClearValues = &clear;

  vk_.cmd_begin_render_pass(f.cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
  const float corner_r_px = frame.window_corner_radius_px;
  const bool apply_corner_mask = (corner_r_px > 0.5F && mask_pipeline_ != VK_NULL_HANDLE);
  if (count > 0U || apply_corner_mask) {
    const VkViewport vp{0.0F, 0.0F, static_cast<float>(extent_.width), static_cast<float>(extent_.height), 0.0F, 1.0F};
    const VkRect2D sc{{0, 0}, extent_};
    vk_.cmd_set_viewport(f.cmd, 0, 1, &vp);
    vk_.cmd_set_scissor(f.cmd, 0, 1, &sc);
    vk_.cmd_bind_descriptor_sets(f.cmd,
                                 VK_PIPELINE_BIND_POINT_GRAPHICS,
                                 pipeline_layout_,
                                 0,
                                 1,
                                 &f.desc_set,
                                 0,
                                 nullptr);
    const float srgb_flag = apply_srgb_clear ? 1.0F : 0.0F;
    if (count > 0U) {
      vk_.cmd_bind_pipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
      const PushConstants pc{
          static_cast<float>(extent_.width),
          static_cast<float>(extent_.height),
          srgb_flag,
          frame.dpr,
          0.0F,
          0.0F,
          0.0F,
          0.0F,
      };
      vk_.cmd_push_constants(f.cmd,
                             pipeline_layout_,
                             VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                             0,
                             sizeof(pc),
                             &pc);
      vk_.cmd_draw(f.cmd, 6U, count, 0U, 0U);
    }
    if (apply_corner_mask) {
      vk_.cmd_bind_pipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mask_pipeline_);
      const PushConstants mask_pc{
          static_cast<float>(extent_.width),
          static_cast<float>(extent_.height),
          srgb_flag,
          frame.dpr,
          corner_r_px,
          1.0F,
          0.0F,
          0.0F,
      };
      vk_.cmd_push_constants(f.cmd,
                             pipeline_layout_,
                             VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                             0,
                             sizeof(mask_pc),
                             &mask_pc);
      vk_.cmd_draw(f.cmd, 6U, 1U, 0U, 0U);
    }
  }
  vk_.cmd_end_render_pass(f.cmd);
}

void VkRenderer::on_resize(std::uint32_t width, std::uint32_t height) {
  if (width > 0U && height > 0U &&
      (swapchain_ == VK_NULL_HANDLE || width != extent_.width || height != extent_.height)) {
    swapchain_dirty_ = true;
  }
}

bool VkRenderer::sync_swapchain(std::uint32_t width, std::uint32_t height) {
  if (offscreen_ || device_ == VK_NULL_HANDLE || device_lost_ || width == 0U || height == 0U) {
    return false;
  }
  if (!swapchain_dirty_ && swapchain_ != VK_NULL_HANDLE && width == extent_.width && height == extent_.height) {
    return true;
  }
  return recreate_swapchain(width, height);
}

VkRenderer::PresentStatus
VkRenderer::render_frame(const FrameView& frame, const AtlasUploadView& atlas, bool* atlas_uploaded_out) {
  if (atlas_uploaded_out != nullptr) {
    *atlas_uploaded_out = false;
  }
  if (offscreen_ || device_ == VK_NULL_HANDLE || device_lost_) {
    return PresentStatus::error;
  }
  if (swapchain_dirty_ || swapchain_ == VK_NULL_HANDLE) {
    const VkExtent2D ext = query_window_pixel_extent();
    if (ext.width == 0U || ext.height == 0U) {
      return PresentStatus::skipped;
    }
    if (!recreate_swapchain(ext.width, ext.height)) {
      return PresentStatus::error;
    }
    return PresentStatus::resized;
  }

  auto& f = frames_[frame_index_];
  const VkResult wait_res =
      vk_.wait_for_fences(device_, 1, &f.in_flight, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
  if (wait_res != VK_SUCCESS) {
    if (wait_res == VK_ERROR_DEVICE_LOST) {
      device_lost_ = true;
    }
    return PresentStatus::error;
  }

  if (!ensure_atlas_resources(atlas)) {
    return PresentStatus::error;
  }

  // Grow instance SSBO before acquiring a swapchain image so OOM never leaves an acquired image/semaphore pending.
  const auto count = static_cast<std::uint32_t>(frame.instances.size());
  if (count > 0U && !ensure_instance_capacity(f, count)) {
    return PresentStatus::error;
  }

  std::uint32_t img_index = 0;
  const VkResult acq = vk_.acquire_next_image_khr(device_,
                                                  swapchain_,
                                                  std::numeric_limits<std::uint64_t>::max(),
                                                  f.image_available,
                                                  VK_NULL_HANDLE,
                                                  &img_index);
  if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
    const VkExtent2D ext = query_window_pixel_extent();
    if (ext.width == 0U || ext.height == 0U) {
      return PresentStatus::skipped;
    }
    if (!recreate_swapchain(ext.width, ext.height)) {
      return PresentStatus::error;
    }
    // Never submit a FrameView laid out for the previous swapchain size into the new extent.
    return PresentStatus::resized;
  }
  if (acq == VK_ERROR_DEVICE_LOST) {
    device_lost_ = true;
    return PresentStatus::error;
  }
  if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
    swapchain_dirty_ = true;
    return PresentStatus::skipped;
  }
  f.acquire_sem_pending = true;

  if (count > 0U) {
    std::memcpy(f.instance_mapped, frame.instances.data(), static_cast<std::size_t>(count) * sizeof(UiInstance));
  }

  if (vk_.reset_command_buffer(f.cmd, 0) != VK_SUCCESS) {
    swapchain_dirty_ = true;
    return PresentStatus::error;
  }

  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (vk_.begin_command_buffer(f.cmd, &bi) != VK_SUCCESS) {
    swapchain_dirty_ = true;
    return PresentStatus::error;
  }

  bool did_upload = false;
  if (!upload_atlas_if_dirty(f, atlas, did_upload)) {
    static_cast<void>(vk_.end_command_buffer(f.cmd));
    swapchain_dirty_ = true;
    return PresentStatus::error;
  }

  record_ui_pass(f, framebuffers_[img_index], frame, count, target_is_srgb_);

  if (vk_.end_command_buffer(f.cmd) != VK_SUCCESS) {
    swapchain_dirty_ = true;
    return PresentStatus::error;
  }

  // Reset fence immediately before queue_submit so earlier failures never leave f.in_flight unsignaled.
  if (vk_.reset_fences(device_, 1, &f.in_flight) != VK_SUCCESS) {
    swapchain_dirty_ = true;
    return PresentStatus::error;
  }

  VkSemaphore present_sem = present_semaphores_[img_index];
  const VkFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.waitSemaphoreCount = 1;
  si.pWaitSemaphores = &f.image_available;
  si.pWaitDstStageMask = &wait_stage;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &f.cmd;
  si.signalSemaphoreCount = 1;
  si.pSignalSemaphores = &present_sem;
  const VkResult sub_res = vk_.queue_submit(graphics_queue_, 1, &si, f.in_flight);
  if (sub_res != VK_SUCCESS) {
    if (sub_res == VK_ERROR_DEVICE_LOST) {
      device_lost_ = true;
    } else {
      static_cast<void>(recreate_signaled_fence(f));
      swapchain_dirty_ = true;
    }
    return PresentStatus::error;
  }
  f.acquire_sem_pending = false;

  if (did_upload) {
    atlas_initialized_ = true;
    if (atlas_uploaded_out != nullptr) {
      *atlas_uploaded_out = true;
    }
  }

  VkPresentInfoKHR pi{};
  pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pi.waitSemaphoreCount = 1;
  pi.pWaitSemaphores = &present_sem;
  pi.swapchainCount = 1;
  pi.pSwapchains = &swapchain_;
  pi.pImageIndices = &img_index;
  const VkResult pres = vk_.queue_present_khr(graphics_queue_, &pi);
  if (pres == VK_ERROR_DEVICE_LOST) {
    device_lost_ = true;
    return PresentStatus::error;
  }
  if (pres == VK_ERROR_OUT_OF_DATE_KHR) {
    swapchain_dirty_ = true;
  } else if (pres == VK_SUBOPTIMAL_KHR) {
    const VkExtent2D ext = query_window_pixel_extent();
    if (ext.width > 0U && ext.height > 0U && (ext.width != extent_.width || ext.height != extent_.height)) {
      swapchain_dirty_ = true;
    }
  }

  frame_index_ = (frame_index_ + 1U) % active_frame_count();
  return PresentStatus::ok;
}

bool VkRenderer::render_offscreen_png(const FrameView& frame,
                                      const AtlasUploadView& atlas,
                                      const std::string& png_path,
                                      std::string& error_out,
                                      bool* atlas_uploaded_out) {
  if (atlas_uploaded_out != nullptr) {
    *atlas_uploaded_out = false;
  }
  if (!offscreen_ || device_ == VK_NULL_HANDLE || device_lost_) {
    error_out = "renderer is not initialized in offscreen mode";
    return false;
  }

  auto& f = frames_[0];
  const VkResult wait_res =
      vk_.wait_for_fences(device_, 1, &f.in_flight, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
  if (wait_res != VK_SUCCESS) {
    if (wait_res == VK_ERROR_DEVICE_LOST) {
      device_lost_ = true;
    }
    error_out = "vkWaitForFences failed before offscreen render";
    return false;
  }

  if (!ensure_atlas_resources(atlas)) {
    error_out = "failed to prepare GPU glyph atlas resources";
    return false;
  }

  const auto count = static_cast<std::uint32_t>(frame.instances.size());
  if (count > 0U && !ensure_instance_capacity(f, count)) {
    error_out = "failed to resize instance SSBO";
    return false;
  }

  if (count > 0U) {
    std::memcpy(f.instance_mapped, frame.instances.data(), static_cast<std::size_t>(count) * sizeof(UiInstance));
  }

  if (vk_.reset_command_buffer(f.cmd, 0) != VK_SUCCESS) {
    error_out = "vkResetCommandBuffer failed in offscreen render";
    return false;
  }

  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (vk_.begin_command_buffer(f.cmd, &bi) != VK_SUCCESS) {
    error_out = "vkBeginCommandBuffer failed in offscreen render";
    return false;
  }

  bool did_upload = false;
  if (!upload_atlas_if_dirty(f, atlas, did_upload)) {
    static_cast<void>(vk_.end_command_buffer(f.cmd));
    error_out = "failed to record glyph atlas upload in offscreen render";
    return false;
  }

  record_ui_pass(f, offscreen_fb_, frame, count, false);

  VkBufferImageCopy copy{};
  copy.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = VkExtent3D{extent_.width, extent_.height, 1U};
  vk_.cmd_copy_image_to_buffer(f.cmd, offscreen_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_buf_, 1, &copy);

  if (vk_.end_command_buffer(f.cmd) != VK_SUCCESS) {
    error_out = "vkEndCommandBuffer failed in offscreen render";
    return false;
  }

  if (vk_.reset_fences(device_, 1, &f.in_flight) != VK_SUCCESS) {
    error_out = "vkResetFences failed in offscreen render";
    return false;
  }

  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &f.cmd;
  const VkResult sub_res = vk_.queue_submit(graphics_queue_, 1, &si, f.in_flight);
  if (sub_res != VK_SUCCESS) {
    if (sub_res == VK_ERROR_DEVICE_LOST) {
      device_lost_ = true;
    } else {
      static_cast<void>(recreate_signaled_fence(f));
    }
    error_out = "vkQueueSubmit failed in offscreen render";
    return false;
  }

  if (did_upload) {
    atlas_initialized_ = true;
    if (atlas_uploaded_out != nullptr) {
      *atlas_uploaded_out = true;
    }
  }

  const VkResult done_res =
      vk_.wait_for_fences(device_, 1, &f.in_flight, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
  if (done_res != VK_SUCCESS) {
    if (done_res == VK_ERROR_DEVICE_LOST) {
      device_lost_ = true;
    }
    error_out = "vkWaitForFences failed after offscreen render";
    return false;
  }

  void* mapped = nullptr;
  const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent_.width) * extent_.height * 4ULL;
  if (vk_.map_memory(device_, readback_mem_, 0, bytes, 0, &mapped) != VK_SUCCESS) {
    error_out = "failed to map readback buffer";
    return false;
  }
  const bool ok =
      write_rgba_png(png_path, extent_.width, extent_.height, static_cast<const std::uint8_t*>(mapped), error_out);
  vk_.unmap_memory(device_, readback_mem_);
  return ok;
}

void VkRenderer::destroy_device_resources() {
  if (device_ != VK_NULL_HANDLE) {
    if (vk_.device_wait_idle != nullptr) {
      static_cast<void>(vk_.device_wait_idle(device_));
    }
    destroy_swapchain();

    for (auto& f : frames_) {
      if (f.instance_mapped != nullptr && f.instance_mem != VK_NULL_HANDLE && vk_.unmap_memory != nullptr) {
        vk_.unmap_memory(device_, f.instance_mem);
        f.instance_mapped = nullptr;
      }
      if (f.instance_buf != VK_NULL_HANDLE && vk_.destroy_buffer != nullptr) {
        vk_.destroy_buffer(device_, f.instance_buf, nullptr);
        f.instance_buf = VK_NULL_HANDLE;
      }
      if (f.instance_mem != VK_NULL_HANDLE && vk_.free_memory != nullptr) {
        vk_.free_memory(device_, f.instance_mem, nullptr);
        f.instance_mem = VK_NULL_HANDLE;
      }
      f.instance_capacity = 0U;
      if (f.in_flight != VK_NULL_HANDLE && vk_.destroy_fence != nullptr) {
        vk_.destroy_fence(device_, f.in_flight, nullptr);
        f.in_flight = VK_NULL_HANDLE;
      }
      if (f.image_available != VK_NULL_HANDLE && vk_.destroy_semaphore != nullptr) {
        vk_.destroy_semaphore(device_, f.image_available, nullptr);
        f.image_available = VK_NULL_HANDLE;
      }
      f.cmd = VK_NULL_HANDLE;
      f.desc_set = VK_NULL_HANDLE;
      f.acquire_sem_pending = false;
    }

    destroy_atlas_resources();
    if (atlas_sampler_ != VK_NULL_HANDLE && vk_.destroy_sampler != nullptr) {
      vk_.destroy_sampler(device_, atlas_sampler_, nullptr);
      atlas_sampler_ = VK_NULL_HANDLE;
    }

    if (offscreen_fb_ != VK_NULL_HANDLE && vk_.destroy_framebuffer != nullptr) {
      vk_.destroy_framebuffer(device_, offscreen_fb_, nullptr);
      offscreen_fb_ = VK_NULL_HANDLE;
    }
    if (offscreen_view_ != VK_NULL_HANDLE && vk_.destroy_image_view != nullptr) {
      vk_.destroy_image_view(device_, offscreen_view_, nullptr);
      offscreen_view_ = VK_NULL_HANDLE;
    }
    if (offscreen_image_ != VK_NULL_HANDLE && vk_.destroy_image != nullptr) {
      vk_.destroy_image(device_, offscreen_image_, nullptr);
      offscreen_image_ = VK_NULL_HANDLE;
    }
    if (offscreen_mem_ != VK_NULL_HANDLE && vk_.free_memory != nullptr) {
      vk_.free_memory(device_, offscreen_mem_, nullptr);
      offscreen_mem_ = VK_NULL_HANDLE;
    }
    if (readback_buf_ != VK_NULL_HANDLE && vk_.destroy_buffer != nullptr) {
      vk_.destroy_buffer(device_, readback_buf_, nullptr);
      readback_buf_ = VK_NULL_HANDLE;
    }
    if (readback_mem_ != VK_NULL_HANDLE && vk_.free_memory != nullptr) {
      vk_.free_memory(device_, readback_mem_, nullptr);
      readback_mem_ = VK_NULL_HANDLE;
    }

    if (desc_pool_ != VK_NULL_HANDLE && vk_.destroy_descriptor_pool != nullptr) {
      vk_.destroy_descriptor_pool(device_, desc_pool_, nullptr);
      desc_pool_ = VK_NULL_HANDLE;
    }
    if (cmd_pool_ != VK_NULL_HANDLE && vk_.destroy_command_pool != nullptr) {
      vk_.destroy_command_pool(device_, cmd_pool_, nullptr);
      cmd_pool_ = VK_NULL_HANDLE;
    }
    destroy_render_pass_and_pipelines();
    if (pipeline_layout_ != VK_NULL_HANDLE && vk_.destroy_pipeline_layout != nullptr) {
      vk_.destroy_pipeline_layout(device_, pipeline_layout_, nullptr);
      pipeline_layout_ = VK_NULL_HANDLE;
    }
    if (desc_layout_ != VK_NULL_HANDLE && vk_.destroy_descriptor_set_layout != nullptr) {
      vk_.destroy_descriptor_set_layout(device_, desc_layout_, nullptr);
      desc_layout_ = VK_NULL_HANDLE;
    }

    if (vk_.destroy_device != nullptr) {
      vk_.destroy_device(device_, nullptr);
    }
    device_ = VK_NULL_HANDLE;
  }
  physical_device_ = VK_NULL_HANDLE;
  graphics_queue_ = VK_NULL_HANDLE;
  atlas_initialized_ = false;
  device_lost_ = false;
}

void VkRenderer::shutdown() {
  destroy_device_resources();

  if (surface_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE && vk_.destroy_surface_khr != nullptr) {
    vk_.destroy_surface_khr(instance_, surface_, nullptr);
    surface_ = VK_NULL_HANDLE;
  }
  if (instance_ != VK_NULL_HANDLE && vk_.destroy_instance != nullptr) {
    vk_.destroy_instance(instance_, nullptr);
    instance_ = VK_NULL_HANDLE;
  }
  if (dl_vulkan_ != nullptr) {
    ::dlclose(dl_vulkan_);
    dl_vulkan_ = nullptr;
  }
  surface_hooks_ = {};
}

}  // namespace orangutan::vkui
