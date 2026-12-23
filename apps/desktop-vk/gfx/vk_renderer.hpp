#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gfx/vk_abi.hpp"
#include "text/font_atlas.hpp"
#include "ui/primitives.hpp"
#include "ui/theme.hpp"

struct SDL_Window;

namespace orangutan::vkui {

struct RendererInfo {
  std::string device_name{};
  std::string driver_version{};
  std::string api_version{};
  std::string present_mode{"FIFO"};
  bool validation{false};
};

class VkRenderer {
public:
  VkRenderer() = default;
  ~VkRenderer();

  VkRenderer(const VkRenderer&) = delete;
  VkRenderer& operator=(const VkRenderer&) = delete;

  bool init_window(SDL_Window* window,
                   bool enable_validation,
                   std::string& error_out,
                   bool enable_transparency = true);
  bool init_offscreen(std::uint32_t width, std::uint32_t height, bool enable_validation, std::string& error_out);

  /// Result of a single window frame submission (used to re-layout cleanly if swapchain resized mid-frame).
  enum class PresentStatus : std::uint8_t {
    ok = 0,
    resized,
    skipped,
    error,
  };

  /// Synchronize swapchain extent before UI layout so DrawList coordinates match Vulkan viewport 1:1.
  bool sync_swapchain(std::uint32_t width, std::uint32_t height);
  PresentStatus render_frame(const DrawList& dl, FontAtlas& atlas, Color clear_color);
  bool render_offscreen_png(const DrawList& dl,
                            FontAtlas& atlas,
                            Color clear_color,
                            const std::string& png_path,
                            std::string& error_out);

  void on_resize(std::uint32_t width, std::uint32_t height);
  void shutdown();

  [[nodiscard]] std::uint32_t width() const noexcept {
    return extent_.width;
  }
  [[nodiscard]] std::uint32_t height() const noexcept {
    return extent_.height;
  }
  [[nodiscard]] std::uint32_t max_image_dimension_2d() const noexcept {
    return max_image_dim_2d_;
  }
  [[nodiscard]] const std::string& device_name() const noexcept {
    return device_name_;
  }
  [[nodiscard]] RendererInfo info() const {
    return RendererInfo{
        .device_name = device_name_,
        .driver_version = driver_version_,
        .api_version = api_version_,
        .present_mode = present_mode_name_,
        .validation = validation_active_,
    };
  }
  [[nodiscard]] bool validation_enabled() const noexcept {
    return validation_active_;
  }
  [[nodiscard]] bool supports_window_transparency() const noexcept {
    return alpha_mode_ != CompositeAlphaMode::opaque;
  }

private:
  enum class CompositeAlphaMode : std::uint8_t {
    opaque = 0,
    pre_multiplied,
    post_multiplied,
  };

  static constexpr std::uint32_t kFramesInFlight = 2U;
  static constexpr std::uint32_t kInitialInstances = 65536U;

  struct FrameSync {
    VkCommandBuffer cmd{VK_NULL_HANDLE};
    VkSemaphore image_available{VK_NULL_HANDLE};
    VkFence in_flight{VK_NULL_HANDLE};
    VkBuffer instance_buf{VK_NULL_HANDLE};
    VkDeviceMemory instance_mem{VK_NULL_HANDLE};
    void* instance_mapped{nullptr};
    std::uint32_t instance_capacity{0U};
    VkBuffer atlas_staging_buf{VK_NULL_HANDLE};
    VkDeviceMemory atlas_staging_mem{VK_NULL_HANDLE};
    void* atlas_staging_mapped{nullptr};
    VkDescriptorSet desc_set{VK_NULL_HANDLE};
  };

  bool load_global_api(PFN_vkGetInstanceProcAddr gipa, std::string& err);
  bool load_instance_api(std::string& err);
  bool load_device_api(std::string& err);
  bool create_instance(const std::vector<const char*>& extensions, bool enable_validation, std::string& err);
  struct DeviceCandidate {
    VkPhysicalDevice pd{VK_NULL_HANDLE};
    std::uint32_t graphics_family{0U};
    int score{0};
    std::string device_name{};
    std::string api_version{};
    std::string driver_version{};
    std::uint32_t max_image_dim_2d{4096U};
  };
  [[nodiscard]] std::vector<DeviceCandidate> rank_physical_devices(bool require_present) const;
  bool create_device_for_candidate(const DeviceCandidate& cand, bool require_present, std::string& err);
  void destroy_device_resources();
  bool create_core_resources(VkFormat target_format, VkImageLayout final_layout, std::string& err);
  bool create_atlas_resources(std::uint32_t w, std::uint32_t h, std::string& err);
  void destroy_atlas_resources();
  void update_atlas_descriptors();
  bool ensure_atlas_resources(const FontAtlas& atlas);
  bool ensure_instance_capacity(FrameSync& f, std::uint32_t needed);
  bool create_swapchain(std::uint32_t w, std::uint32_t h, std::string& err);
  bool recreate_swapchain(std::uint32_t w, std::uint32_t h);
  void destroy_swapchain_attachments();
  void destroy_swapchain();
  bool create_offscreen_target(std::uint32_t w, std::uint32_t h, std::string& err);
  bool upload_atlas_if_dirty(FrameSync& f, FontAtlas& atlas);
  std::uint32_t find_memory_type(std::uint32_t type_bits, VkFlags required_props) const;
  bool create_buffer(VkDeviceSize size, VkFlags usage, VkFlags mem_props, VkBuffer& buf, VkDeviceMemory& mem);

  VkApi vk_{};
  void* dl_vulkan_{nullptr};
  SDL_Window* window_{nullptr};
  bool offscreen_{false};
  bool validation_active_{false};
  bool target_is_srgb_{false};
  bool swapchain_dirty_{false};
  bool window_transparency_requested_{false};
  CompositeAlphaMode alpha_mode_{CompositeAlphaMode::opaque};
  std::uint32_t max_image_dim_2d_{4096U};
  std::string device_name_;
  std::string driver_version_;
  std::string api_version_;
  std::string present_mode_name_{"FIFO"};

  VkInstance instance_{VK_NULL_HANDLE};
  VkSurfaceKHR surface_{VK_NULL_HANDLE};
  VkPhysicalDevice physical_device_{VK_NULL_HANDLE};
  VkDevice device_{VK_NULL_HANDLE};
  VkQueue graphics_queue_{VK_NULL_HANDLE};
  std::uint32_t graphics_family_{0U};
  VkPhysicalDeviceMemoryProperties mem_props_{};

  VkFormat color_format_{VK_FORMAT_B8G8R8A8_UNORM};
  VkExtent2D extent_{1280U, 820U};

  VkSwapchainKHR swapchain_{VK_NULL_HANDLE};
  std::vector<VkImage> swapchain_images_;
  std::vector<VkImageView> swapchain_views_;
  std::vector<VkFramebuffer> framebuffers_;
  std::vector<VkSemaphore> present_semaphores_;

  // Offscreen target resources
  VkImage offscreen_image_{VK_NULL_HANDLE};
  VkDeviceMemory offscreen_mem_{VK_NULL_HANDLE};
  VkImageView offscreen_view_{VK_NULL_HANDLE};
  VkFramebuffer offscreen_fb_{VK_NULL_HANDLE};
  VkBuffer readback_buf_{VK_NULL_HANDLE};
  VkDeviceMemory readback_mem_{VK_NULL_HANDLE};

  // Pipeline & descriptors
  VkRenderPass render_pass_{VK_NULL_HANDLE};
  VkDescriptorSetLayout desc_layout_{VK_NULL_HANDLE};
  VkPipelineLayout pipeline_layout_{VK_NULL_HANDLE};
  VkPipeline pipeline_{VK_NULL_HANDLE};
  VkPipeline mask_pipeline_{VK_NULL_HANDLE};
  VkDescriptorPool desc_pool_{VK_NULL_HANDLE};
  VkCommandPool cmd_pool_{VK_NULL_HANDLE};

  // Glyph atlas GPU resources (dynamically sized to match FontAtlas; per-FrameSync staging buffers)
  VkImage atlas_image_{VK_NULL_HANDLE};
  VkDeviceMemory atlas_mem_{VK_NULL_HANDLE};
  VkImageView atlas_view_{VK_NULL_HANDLE};
  VkSampler atlas_sampler_{VK_NULL_HANDLE};
  std::uint32_t atlas_width_{0U};
  std::uint32_t atlas_height_{0U};
  VkDeviceSize atlas_staging_bytes_{0U};
  bool atlas_initialized_{false};

  FrameSync frames_[kFramesInFlight]{};
  std::uint32_t frame_index_{0U};
};

}  // namespace orangutan::vkui
