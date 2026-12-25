#include "app/host_sdl.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include "app/shell.hpp"
#include "gfx/vk_renderer.hpp"
#include "text/font_atlas.hpp"
#include "ui/primitives.hpp"

namespace orangutan::vkui {
namespace {

[[nodiscard]] UiConfig build_ui_config(const LaunchOptions& opts,
                                       bool animate,
                                       RendererInfo renderer_info,
                                       bool persist_prefs = false,
                                       DesktopPreferences prefs = {},
                                       bool system_dark = false,
                                       bool window_transparent = true) {
  if (!persist_prefs) {
    prefs.theme = opts.dark_mode ? ThemeMode::dark : ThemeMode::light;
    prefs.animate_companions = animate;
    prefs.inspector_visible = opts.show_inspector;
  }
  if (opts.stream_reveal.has_value()) {
    prefs.stream_reveal = *opts.stream_reveal;
  }
  const bool eff_dark = opts.explicit_theme
                            ? opts.dark_mode
                            : (prefs.theme == ThemeMode::system ? system_dark : (prefs.theme == ThemeMode::dark));
  return UiConfig{
      .dark_mode = eff_dark,
      .explicit_theme = opts.explicit_theme,
      .system_dark = system_dark,
      .animate_companions = persist_prefs ? prefs.animate_companions : animate,
      .persist_preferences = persist_prefs,
      .window_transparent = window_transparent,
      .initial_prefs = std::move(prefs),
      .initial_view = opts.initial_view,
      .explicit_view = opts.explicit_view,
      .initial_conversation_id = opts.conversation_id,
      .inspector_visible = opts.show_inspector || (persist_prefs && prefs.inspector_visible),
      .initial_inspector_tab = opts.inspector_tab,
      .initial_usage_range = opts.usage_range,
      .initial_usage_metric = opts.usage_metric,
      .palette_open = opts.palette_open,
      .initial_settings_page = opts.initial_settings_page,
      .renderer_info = std::move(renderer_info),
  };
}

void apply_window_icon(SDL_Window* window) {
  constexpr int kIconSize = 64;
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kIconSize * kIconSize * 4), 0U);

  for (int y = 0; y < kIconSize; ++y) {
    for (int x = 0; x < kIconSize; ++x) {
      const float px = static_cast<float>(x) + 0.5F - 32.0F;
      const float py = static_cast<float>(y) + 0.5F - 32.0F;

      constexpr float kHalf = 30.0F;
      constexpr float kCornerR = 14.0F;
      const float qx = std::abs(px) - (kHalf - kCornerR);
      const float qy = std::abs(py) - (kHalf - kCornerR);
      const float d_box =
          std::hypot(std::max(qx, 0.0F), std::max(qy, 0.0F)) + std::min(std::max(qx, qy), 0.0F) - kCornerR;
      const float bg_cov = std::clamp(0.5F - d_box, 0.0F, 1.0F);
      if (bg_cov <= 0.0F) {
        continue;
      }

      const float d_ring = std::abs(std::hypot(px, py) - 14.5F) - 4.2F;
      const float ring_cov = std::clamp(0.5F - d_ring, 0.0F, 1.0F);

      const float grad_t = std::clamp(static_cast<float>(y) / static_cast<float>(kIconSize - 1), 0.0F, 1.0F);
      const float bg_r = 243.0F + (234.0F - 243.0F) * grad_t;
      const float bg_g = 119.0F + (88.0F - 119.0F) * grad_t;
      const float bg_b = 75.0F + (42.0F - 75.0F) * grad_t;
      const float r = bg_r + (255.0F - bg_r) * ring_cov;
      const float g = bg_g + (255.0F - bg_g) * ring_cov;
      const float b = bg_b + (255.0F - bg_b) * ring_cov;
      const float a = 255.0F * bg_cov;

      const std::size_t off = static_cast<std::size_t>((y * kIconSize + x) * 4);
      pixels[off + 0U] = static_cast<std::uint8_t>(std::clamp(std::lround(r), 0L, 255L));
      pixels[off + 1U] = static_cast<std::uint8_t>(std::clamp(std::lround(g), 0L, 255L));
      pixels[off + 2U] = static_cast<std::uint8_t>(std::clamp(std::lround(b), 0L, 255L));
      pixels[off + 3U] = static_cast<std::uint8_t>(std::clamp(std::lround(a), 0L, 255L));
    }
  }

  SDL_Surface* icon = SDL_CreateSurfaceFrom(kIconSize, kIconSize, SDL_PIXELFORMAT_RGBA32, pixels.data(), kIconSize * 4);
  if (icon != nullptr) {
    static_cast<void>(SDL_SetWindowIcon(window, icon));
    SDL_DestroySurface(icon);
  }
}

SDL_HitTestResult SDLCALL window_hit_test(SDL_Window* win, const SDL_Point* area, void* data) {
  if (win == nullptr || area == nullptr) {
    return SDL_HITTEST_NORMAL;
  }

  int w = 0;
  int h = 0;
  SDL_GetWindowSize(win, &w, &h);
  const bool maximized = (SDL_GetWindowFlags(win) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)) != 0;

  if (!maximized) {
    constexpr int kResizeMargin = 6;
    constexpr int kCornerMargin = 12;
    const bool left = area->x < kResizeMargin;
    const bool right = area->x >= w - kResizeMargin;
    const bool top = area->y < kResizeMargin;
    const bool bottom = area->y >= h - kResizeMargin;
    const bool near_left = area->x < kCornerMargin;
    const bool near_right = area->x >= w - kCornerMargin;
    const bool near_top = area->y < kCornerMargin;
    const bool near_bottom = area->y >= h - kCornerMargin;

    if ((top && near_left) || (left && near_top)) {
      return SDL_HITTEST_RESIZE_TOPLEFT;
    }
    if ((top && near_right) || (right && near_top)) {
      return SDL_HITTEST_RESIZE_TOPRIGHT;
    }
    if ((bottom && near_right) || (right && near_bottom)) {
      return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    }
    if ((bottom && near_left) || (left && near_bottom)) {
      return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    }
    if (top) {
      return SDL_HITTEST_RESIZE_TOP;
    }
    if (bottom) {
      return SDL_HITTEST_RESIZE_BOTTOM;
    }
    if (left) {
      return SDL_HITTEST_RESIZE_LEFT;
    }
    if (right) {
      return SDL_HITTEST_RESIZE_RIGHT;
    }
  }

  if (const auto* app = static_cast<const DesktopApp*>(data); app != nullptr) {
    const float z = std::max(0.5F, app->ui_zoom());
    const float lx = static_cast<float>(area->x) / z;
    const float ly = static_cast<float>(area->y) / z;
    if (ly < kTopDragBandHeight && app->is_titlebar_drag_point(lx, ly)) {
      return SDL_HITTEST_DRAGGABLE;
    }
  }

  return SDL_HITTEST_NORMAL;
}

[[nodiscard]] float query_window_dpr(SDL_Window* window) noexcept {
  const float density = SDL_GetWindowPixelDensity(window);
  if (density > 0.5F) {
    return std::clamp(density, 0.75F, 4.0F);
  }
  int lw = 0;
  int lh = 0;
  int pw = 0;
  int ph = 0;
  SDL_GetWindowSize(window, &lw, &lh);
  SDL_GetWindowSizeInPixels(window, &pw, &ph);
  if (lw > 0 && pw > 0) {
    return std::clamp(static_cast<float>(pw) / static_cast<float>(lw), 0.75F, 4.0F);
  }
  const float scale = SDL_GetWindowDisplayScale(window);
  return scale > 0.5F ? scale : 1.0F;
}

[[nodiscard]] KeyEvent translate_sdl_key(const SDL_KeyboardEvent& kev) noexcept {
  KeyEvent out{};
  out.ctrl = ((kev.mod & SDL_KMOD_CTRL) != 0) || ((kev.mod & SDL_KMOD_GUI) != 0);
  out.shift = (kev.mod & SDL_KMOD_SHIFT) != 0;
  out.alt = (kev.mod & SDL_KMOD_ALT) != 0;

  switch (kev.key) {
    case SDLK_LEFT:
      out.code = KeyCode::left;
      return out;
    case SDLK_RIGHT:
      out.code = KeyCode::right;
      return out;
    case SDLK_UP:
      out.code = KeyCode::up;
      return out;
    case SDLK_DOWN:
      out.code = KeyCode::down;
      return out;
    case SDLK_HOME:
      out.code = KeyCode::home;
      return out;
    case SDLK_END:
      out.code = KeyCode::end;
      return out;
    case SDLK_PAGEUP:
      out.code = KeyCode::page_up;
      return out;
    case SDLK_PAGEDOWN:
      out.code = KeyCode::page_down;
      return out;
    case SDLK_BACKSPACE:
      out.code = KeyCode::backspace;
      return out;
    case SDLK_DELETE:
      out.code = KeyCode::del;
      return out;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
      out.code = KeyCode::enter;
      return out;
    case SDLK_TAB:
      out.code = KeyCode::tab;
      return out;
    case SDLK_ESCAPE:
      out.code = KeyCode::escape;
      return out;
    case SDLK_F11:
      out.code = KeyCode::f11;
      return out;
    default:
      break;
  }

  if (kev.key >= SDLK_A && kev.key <= SDLK_Z) {
    out.code = KeyCode::character;
    out.ch = static_cast<char>('a' + (kev.key - SDLK_A));
  } else if (kev.key >= SDLK_0 && kev.key <= SDLK_9) {
    out.code = KeyCode::character;
    out.ch = static_cast<char>('0' + (kev.key - SDLK_0));
  } else if (kev.key == SDLK_COMMA) {
    out.code = KeyCode::character;
    out.ch = ',';
  } else if (kev.key == SDLK_EQUALS || kev.key == SDLK_KP_PLUS) {
    out.code = KeyCode::character;
    out.ch = '=';
  } else if (kev.key == SDLK_MINUS || kev.key == SDLK_KP_MINUS) {
    out.code = KeyCode::character;
    out.ch = '-';
  }
  return out;
}

class SystemCursors {
public:
  SystemCursors() noexcept {
    cursors_[static_cast<std::size_t>(CursorKind::arrow)] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    cursors_[static_cast<std::size_t>(CursorKind::pointer)] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    cursors_[static_cast<std::size_t>(CursorKind::ibeam)] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
    cursors_[static_cast<std::size_t>(CursorKind::ew_resize)] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
  }

  ~SystemCursors() noexcept {
    for (SDL_Cursor* cursor : cursors_) {
      if (cursor != nullptr) {
        SDL_DestroyCursor(cursor);
      }
    }
  }

  SystemCursors(const SystemCursors&) = delete;
  SystemCursors& operator=(const SystemCursors&) = delete;

  void apply(CursorKind kind) noexcept {
    if (kind == active_) {
      return;
    }
    active_ = kind;
    const auto idx = static_cast<std::size_t>(kind);
    if (idx < cursors_.size() && cursors_[idx] != nullptr) {
      static_cast<void>(SDL_SetCursor(cursors_[idx]));
    }
  }

private:
  std::array<SDL_Cursor*, 4> cursors_{};
  CursorKind active_{CursorKind::arrow};
};

[[nodiscard]] FrameView make_frame_view(const DrawList& dl, Color clear_color) noexcept {
  return FrameView{
      .instances = dl.instances(),
      .dpr = dl.dpr(),
      .window_corner_radius_px = dl.window_corner_radius_px(),
      .clear_rgba = {clear_color.r, clear_color.g, clear_color.b, clear_color.a},
  };
}

[[nodiscard]] AtlasUploadView make_atlas_upload_view(const FontAtlas& atlas) noexcept {
  return AtlasUploadView{
      .width = atlas.width(),
      .height = atlas.height(),
      .pixels = atlas.pixels(),
      .dirty = atlas.dirty(),
      .dirty_row_start = atlas.dirty_row_start(),
      .dirty_row_end = atlas.dirty_row_end(),
  };
}

[[nodiscard]] WindowSurfaceHooks make_sdl_surface_hooks(SDL_Window* window, std::string& err_out) {
  WindowSurfaceHooks hooks{};
  hooks.get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
  Uint32 ext_count = 0;
  const char* const* sdl_exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);
  if (sdl_exts == nullptr || ext_count == 0U) {
    err_out = std::format("SDL_Vulkan_GetInstanceExtensions failed: {}", SDL_GetError());
    return hooks;
  }
  hooks.instance_extensions.assign(sdl_exts, sdl_exts + ext_count);
  hooks.create_surface = [window](VkInstance instance, VkSurfaceKHR& surface_out, std::string& err) -> bool {
    if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface_out)) {
      err = std::format("SDL_Vulkan_CreateSurface failed: {}", SDL_GetError());
      return false;
    }
    return true;
  };
  hooks.query_pixel_extent = [window]() -> VkExtent2D {
    int pw = 0;
    int ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    return VkExtent2D{
        static_cast<std::uint32_t>(std::max(pw, 0)),
        static_cast<std::uint32_t>(std::max(ph, 0)),
    };
  };
  return hooks;
}

/// Thread-safe, coalescing bridge from Asio wake notifications to the SDL event queue.
/// Held via `shared_ptr` so a callback copied before `set_wake_callback(nullptr)` cannot touch
/// destroyed stack state or call `SDL_PushEvent` concurrently with / after `SDL_Quit()`.
struct SdlWakeGate {
  std::atomic<bool> sdl_alive{true};
  std::atomic<bool> wake_pending{false};
  std::mutex push_mu{};
  std::uint32_t event_type{0U};

  explicit SdlWakeGate(std::uint32_t type) noexcept : event_type{type} {}

  void push() noexcept {
    if (!sdl_alive.load(std::memory_order_acquire)) {
      return;
    }
    if (wake_pending.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    std::lock_guard lock{push_mu};
    if (!sdl_alive.load(std::memory_order_acquire)) {
      return;
    }
    SDL_Event ev{};
    ev.type = event_type;
    if (!SDL_PushEvent(&ev)) {
      wake_pending.store(false, std::memory_order_release);
    }
  }

  void consume() noexcept {
    wake_pending.store(false, std::memory_order_release);
  }

  void shutdown() noexcept {
    std::lock_guard lock{push_mu};
    sdl_alive.store(false, std::memory_order_release);
  }
};

}  // namespace

int run_offscreen_capture(AgentBridge& bridge, const LaunchOptions& opts) {
  std::string err;
  VkRenderer renderer;
  if (!renderer.init_offscreen(opts.width, opts.height, opts.validate, err)) {
    std::println(stderr, "Vulkan offscreen init error: {}", err);
    return 1;
  }

  FontAtlas atlas;
  if (!atlas.init(1.0F, renderer.max_image_dimension_2d())) {
    std::println(stderr, "FreeType2 font initialization failed");
    renderer.shutdown();
    return 1;
  }

  DesktopApp app{bridge, build_ui_config(opts, opts.screenshot_time > 0.0F, renderer.info())};
  DrawList dl;
  const float w = static_cast<float>(opts.width);
  const float h = static_cast<float>(opts.height);
  if (opts.showcase && opts.stream_cut > 0.0F) {
    const float base_cut = std::max(0.05F, opts.stream_cut - 0.04F);
    bridge.apply_showcase_stream_cut(base_cut);
    app.render(dl, atlas, w, h, 1.0F);
    app.render(dl, atlas, w, h, 1.0F);
    bridge.apply_showcase_stream_cut(opts.stream_cut);
    app.render(dl, atlas, w, h, 1.0F);
  }
  if (opts.screenshot_time > 0.0F) {
    constexpr float kStep = 1.0F / 60.0F;
    float elapsed = 0.0F;
    while (elapsed + 1e-4F < opts.screenshot_time) {
      const float dt = std::min(kStep, opts.screenshot_time - elapsed);
      app.tick(dt);
      app.render(dl, atlas, w, h, 1.0F);
      elapsed += dt;
    }
  }

  app.render(dl, atlas, w, h, 1.0F);
  app.render(dl, atlas, w, h, 1.0F);

  bool atlas_uploaded = false;
  if (!renderer.render_offscreen_png(make_frame_view(dl, app.theme().bg),
                                     make_atlas_upload_view(atlas),
                                     opts.screenshot_path,
                                     err,
                                     &atlas_uploaded)) {
    std::println(stderr, "Offscreen PNG render failed: {}", err);
    renderer.shutdown();
    return 1;
  }
  if (atlas_uploaded) {
    atlas.clear_dirty();
  }

  std::println("Rendered Vulkan frame ({}x{}, device={}, validation={}) -> {}",
               opts.width,
               opts.height,
               renderer.device_name(),
               renderer.validation_enabled() ? "on" : "off",
               opts.screenshot_path);
  renderer.shutdown();
  return 0;
}

int run_sdl_window(AgentBridge& bridge, const LaunchOptions& opts) {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::println(stderr, "SDL_Init failed: {}", SDL_GetError());
    return 1;
  }

  const bool system_dark = (SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK);
  const bool persist_prefs = !opts.showcase;
  const DesktopPreferences loaded_prefs = persist_prefs ? bridge.load_preferences() : DesktopPreferences{};

  const int init_w =
      (!opts.explicit_size && persist_prefs && PrefBounds::kWindowWidth.contains(loaded_prefs.window_width))
          ? static_cast<int>(loaded_prefs.window_width)
          : static_cast<int>(opts.width);
  const int init_h =
      (!opts.explicit_size && persist_prefs && PrefBounds::kWindowHeight.contains(loaded_prefs.window_height))
          ? static_cast<int>(loaded_prefs.window_height)
          : static_cast<int>(opts.height);

  const SDL_WindowFlags base_flags =
      SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_BORDERLESS;
  bool window_transparent = true;
  SDL_Window* window =
      SDL_CreateWindow("Orangutan — Agent Desktop", init_w, init_h, base_flags | SDL_WINDOW_TRANSPARENT);
  if (window == nullptr) {
    window_transparent = false;
    window = SDL_CreateWindow("Orangutan — Agent Desktop", init_w, init_h, base_flags);
  }
  if (window == nullptr) {
    std::println(stderr, "SDL_CreateWindow failed: {}", SDL_GetError());
    SDL_Quit();
    return 1;
  }
  apply_window_icon(window);
  SDL_SetWindowMinimumSize(window,
                           static_cast<int>(PrefBounds::kWindowWidth.min),
                           static_cast<int>(PrefBounds::kWindowHeight.min));
  if (!opts.explicit_size && persist_prefs && loaded_prefs.window_maximized) {
    static_cast<void>(SDL_MaximizeWindow(window));
  }
  SDL_StartTextInput(window);

  std::string err;
  VkRenderer renderer;
  WindowSurfaceHooks surface_hooks = make_sdl_surface_hooks(window, err);
  if (!err.empty() || !renderer.init_window(std::move(surface_hooks), opts.validate, err, window_transparent)) {
    std::println(stderr, "Vulkan init failed: {}", err);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  FontAtlas atlas;
  if (!atlas.init(query_window_dpr(window) * snap_ui_zoom(loaded_prefs.ui_zoom), renderer.max_image_dimension_2d())) {
    std::println(stderr, "FreeType2 font init failed");
    renderer.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  DesktopApp app{bridge,
                 build_ui_config(opts,
                                 true,
                                 renderer.info(),
                                 persist_prefs,
                                 loaded_prefs,
                                 system_dark,
                                 renderer.supports_window_transparency())};
  bool running = true;
  app.set_window_callbacks([window]() { static_cast<void>(SDL_MinimizeWindow(window)); },
                           [window]() {
                             if ((SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0) {
                               static_cast<void>(SDL_RestoreWindow(window));
                             } else {
                               static_cast<void>(SDL_MaximizeWindow(window));
                             }
                           },
                           [&running]() { running = false; },
                           [window]() -> bool {
                             return (SDL_GetWindowFlags(window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)) != 0;
                           });
  static_cast<void>(SDL_SetWindowHitTest(window, window_hit_test, &app));
  app.set_clipboard_callback(
      [](std::string_view text) {
        const std::string nul_terminated{text};
        static_cast<void>(SDL_SetClipboardText(nul_terminated.c_str()));
      },
      []() -> std::string {
        char* clip = SDL_GetClipboardText();
        if (clip == nullptr) {
          return {};
        }
        std::string out{clip};
        SDL_free(clip);
        return out;
      });
  app.set_open_url_callback([](std::string_view url) {
    const std::string nul_terminated{url};
    static_cast<void>(SDL_OpenURL(nul_terminated.c_str()));
  });
  app.set_primary_selection_callback([](std::string_view text) {
    const std::string nul_terminated{text};
    static_cast<void>(SDL_SetPrimarySelectionText(nul_terminated.c_str()));
  });
  app.set_toggle_fullscreen_callback([window]() {
    const bool is_fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    static_cast<void>(SDL_SetWindowFullscreen(window, !is_fs));
  });

  std::shared_ptr<SdlWakeGate> wake_gate;
  if (const std::uint32_t wake_event_type = SDL_RegisterEvents(1U); wake_event_type != static_cast<std::uint32_t>(-1)) {
    wake_gate = std::make_shared<SdlWakeGate>(wake_event_type);
    bridge.set_wake_callback([wake_gate]() { wake_gate->push(); });
  }

  {
    SystemCursors cursors;
    DrawList dl;
    auto last_tick = std::chrono::steady_clock::now();
    SDL_Rect last_ime_area{0, 0, 0, 0};

    while (running) {
      auto handle_event = [window, &renderer, &app, &running, &wake_gate](const SDL_Event& ev) {
        if (wake_gate && ev.type == wake_gate->event_type) {
          wake_gate->consume();
          return;
        }
        switch (ev.type) {
          case SDL_EVENT_QUIT:
          case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            running = false;
            break;
          case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
          case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
          case SDL_EVENT_WINDOW_RESIZED:
          case SDL_EVENT_WINDOW_MAXIMIZED:
          case SDL_EVENT_WINDOW_RESTORED: {
            int pw = 0;
            int ph = 0;
            SDL_GetWindowSizeInPixels(window, &pw, &ph);
            if (pw > 0 && ph > 0) {
              renderer.on_resize(static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(ph));
            }
            int lw = 0;
            int lh = 0;
            SDL_GetWindowSize(window, &lw, &lh);
            const bool is_max = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
            const bool is_fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
            if (!is_fs && lw > 0 && lh > 0) {
              app.on_window_geometry_changed(lw, lh, is_max);
            }
            break;
          }
          case SDL_EVENT_WINDOW_FOCUS_GAINED:
            app.on_window_focus_changed(true);
            break;
          case SDL_EVENT_WINDOW_FOCUS_LOST:
            app.on_window_focus_changed(false);
            break;
          case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            app.on_mouse_leave();
            break;
          case SDL_EVENT_SYSTEM_THEME_CHANGED:
            app.on_system_theme_changed(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK);
            break;
          case SDL_EVENT_DROP_FILE:
            if (ev.drop.data != nullptr) {
              app.on_file_dropped(ev.drop.data);
            }
            break;
          case SDL_EVENT_MOUSE_MOTION:
            app.on_modifiers_changed((SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            app.on_mouse_move(ev.motion.x / app.ui_zoom(), ev.motion.y / app.ui_zoom());
            break;
          case SDL_EVENT_MOUSE_BUTTON_DOWN:
            app.on_modifiers_changed((SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            if (ev.button.button == SDL_BUTTON_LEFT) {
              app.on_mouse_down(ev.button.x / app.ui_zoom(), ev.button.y / app.ui_zoom());
            } else if (ev.button.button == SDL_BUTTON_RIGHT) {
              app.on_right_click(ev.button.x / app.ui_zoom(), ev.button.y / app.ui_zoom());
            } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
              std::string primary;
              if (char* ptxt = SDL_GetPrimarySelectionText(); ptxt != nullptr) {
                primary = ptxt;
                SDL_free(ptxt);
              }
              app.on_middle_click(ev.button.x / app.ui_zoom(), ev.button.y / app.ui_zoom(), primary);
            }
            break;
          case SDL_EVENT_MOUSE_BUTTON_UP:
            if (ev.button.button == SDL_BUTTON_LEFT) {
              app.on_modifiers_changed((SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
              app.on_mouse_up(ev.button.x / app.ui_zoom(), ev.button.y / app.ui_zoom());
            }
            break;
          case SDL_EVENT_MOUSE_WHEEL: {
            app.on_modifiers_changed((SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            const float dir = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
            app.on_mouse_wheel(ev.wheel.y * dir, ev.wheel.x * dir);
            break;
          }
          case SDL_EVENT_TEXT_INPUT:
            if (ev.text.text != nullptr) {
              app.on_text_input(ev.text.text);
            }
            break;
          case SDL_EVENT_TEXT_EDITING:
            app.on_text_editing(ev.edit.text != nullptr ? ev.edit.text : "");
            break;
          case SDL_EVENT_KEY_DOWN: {
            const KeyEvent key_ev = translate_sdl_key(ev.key);
            app.on_modifiers_changed(key_ev.shift);
            if (key_ev.code != KeyCode::none) {
              app.on_key_down(key_ev);
            }
            break;
          }
          case SDL_EVENT_KEY_UP:
            app.on_modifiers_changed((ev.key.mod & SDL_KMOD_SHIFT) != 0);
            break;
          default:
            break;
        }
      };

      const bool minimized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
      const int wait_ms = minimized ? 250 : app.next_wait_timeout_ms(atlas);
      SDL_Event ev{};
      const auto before_wait = std::chrono::steady_clock::now();
      if (wait_ms > 0) {
        if (SDL_WaitEventTimeout(&ev, wait_ms)) {
          handle_event(ev);
        }
        const auto after_wait = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(after_wait - before_wait).count() > 0.05F) {
          last_tick = after_wait - std::chrono::milliseconds(16);
        }
      }
      while (SDL_PollEvent(&ev)) {
        handle_event(ev);
      }
      if (!running) {
        break;
      }

      if ((SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0) {
        continue;
      }

      const auto frame_start = std::chrono::steady_clock::now();
      const float dt = std::clamp(std::chrono::duration<float>(frame_start - last_tick).count(), 0.004F, 0.05F);
      last_tick = frame_start;

      app.tick(dt);

      int pw = 0;
      int ph = 0;
      SDL_GetWindowSizeInPixels(window, &pw, &ph);
      if (pw <= 0 || ph <= 0) {
        continue;
      }
      if (!renderer.sync_swapchain(static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(ph))) {
        continue;
      }

      const float zoom = app.ui_zoom();
      const float eff_dpr = query_window_dpr(window) * zoom;
      atlas.set_dpr(eff_dpr);

      std::uint32_t rendered_w = 0U;
      std::uint32_t rendered_h = 0U;
      for (int attempt = 0; attempt < 2; ++attempt) {
        const std::uint32_t cur_w = renderer.width();
        const std::uint32_t cur_h = renderer.height();
        if (attempt == 0 || cur_w != rendered_w || cur_h != rendered_h) {
          const float logical_w = static_cast<float>(cur_w) / eff_dpr;
          const float logical_h = static_cast<float>(cur_h) / eff_dpr;
          // On a same-frame resize retry, re-layout without advancing motion springs a second time.
          app.render(dl, atlas, logical_w, logical_h, eff_dpr, attempt == 0);
          rendered_w = cur_w;
          rendered_h = cur_h;
          cursors.apply(app.desired_cursor());
        }
        bool atlas_uploaded = false;
        const auto status =
            renderer.render_frame(make_frame_view(dl, app.theme().bg), make_atlas_upload_view(atlas), &atlas_uploaded);
        if (atlas_uploaded) {
          atlas.clear_dirty();
        }
        if (status != VkRenderer::PresentStatus::resized) {
          break;
        }
      }
      if (const auto ime_rect = app.ime_caret_rect(); ime_rect.has_value()) {
        const SDL_Rect next_ime{
            static_cast<int>(std::lround(ime_rect->x * zoom)),
            static_cast<int>(std::lround(ime_rect->y * zoom)),
            std::max(2, static_cast<int>(std::lround(ime_rect->w * zoom))),
            std::max(14, static_cast<int>(std::lround(ime_rect->h * zoom))),
        };
        if (next_ime.x != last_ime_area.x || next_ime.y != last_ime_area.y || next_ime.w != last_ime_area.w ||
            next_ime.h != last_ime_area.h) {
          last_ime_area = next_ime;
          static_cast<void>(SDL_SetTextInputArea(window, &next_ime, 0));
        }
      }
      if (app.consume_attention_request()) {
        static_cast<void>(SDL_FlashWindow(window, SDL_FLASH_BRIEFLY));
      }
      const float frame_ms =
          std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frame_start).count();
      app.record_frame_time_ms(frame_ms);
    }
  }

  app.flush_preferences();
  // Drain any in-flight Asio wake push and forbid new SDL_PushEvent calls before SDL_Quit().
  if (wake_gate) {
    wake_gate->shutdown();
  }
  bridge.set_wake_callback(nullptr);
  static_cast<void>(SDL_SetWindowHitTest(window, nullptr, nullptr));
  SDL_StopTextInput(window);
  renderer.shutdown();
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}

/// Thread-safe, coalescing bridge from Asio wake notifications to the SDL event queue.
/// Held via `shared_ptr` so a callback copied before `set_wake_callback(nullptr)` cannot touch
/// destroyed stack state or call `SDL_PushEvent` concurrently with / after `SDL_Quit()`.
struct SdlWakeGate {
  std::atomic<bool> sdl_alive{true};
  std::atomic<bool> wake_pending{false};
  std::mutex push_mu{};
  std::uint32_t event_type{0U};

  explicit SdlWakeGate(std::uint32_t type) noexcept : event_type{type} {}

  void push() noexcept {
    if (!sdl_alive.load(std::memory_order_acquire)) {
      return;
    }
    if (wake_pending.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    std::lock_guard lock{push_mu};
    if (!sdl_alive.load(std::memory_order_acquire)) {
      return;
    }
    SDL_Event ev{};
    ev.type = event_type;
    if (!SDL_PushEvent(&ev)) {
      wake_pending.store(false, std::memory_order_release);
    }
  }

  void consume() noexcept {
    wake_pending.store(false, std::memory_order_release);
  }

  void shutdown() noexcept {
    std::lock_guard lock{push_mu};
    sdl_alive.store(false, std::memory_order_release);
  }
};

}  // namespace orangutan::vkui
