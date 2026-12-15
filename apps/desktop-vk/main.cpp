#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>

#include "agent_bridge.hpp"
#include "font_atlas.hpp"
#include "primitives.hpp"
#include "ui_app.hpp"
#include "vk_renderer.hpp"
#include "widgets.hpp"

namespace {

using namespace orangutan::vkui;

struct LaunchOptions {
  std::string workspace_path{"."};
  std::string state_dir{};
  std::string config_path{};
  std::string screenshot_path{};
  NavView initial_view{NavView::chat};
  InspectorTab inspector_tab{InspectorTab::coding};
  bool show_inspector{true};
  UsageRange usage_range{UsageRange::d7};
  UsageMetric usage_metric{UsageMetric::tokens};
  std::uint32_t width{1440U};
  std::uint32_t height{900U};
  bool dark_mode{false};
  bool explicit_theme{false};
  bool demo_mode{true};
  bool showcase{false};
  bool palette_open{false};
  std::optional<SettingsPage> initial_settings_page{};
  bool validate{false};
  bool help{false};
  float screenshot_time{0.0F};
  float stream_cut{-1.0F};
  std::optional<StreamRevealStyle> stream_reveal{};
};

void print_help() {
  std::println("Orangutan Native Desktop (Pure C++26 + Vulkan)\n"
               "\n"
               "Usage:\n"
               "  orangutan-desktop [options]\n"
               "\n"
               "Options:\n"
               "  --workspace <dir>       Workspace root directory (default: current directory)\n"
               "  --state-dir <dir>       Private SQLite state directory (alias: --state)\n"
               "  --config <file>         Provider config JSON (omit for zero-credential local demo)\n"
               "  --demo                  Force zero-credential local demo provider\n"
               "  --light                 Start in light theme (default)\n"
               "  --dark                  Start in dark theme\n"
               "  --theme light|dark      Initial theme\n"
               "  --view <name>           Initial view: "
               "chat|tasks|routines|agents|usage|files|memory\n"
               "  --settings <page>       Open Settings overlay sheet on startup "
               "(appearance|chat|providers|models|permissions|memory|storage|shortcuts|about)\n"
               "  --inspector-tab <tab>   Initial right inspector tab: threads|context|team (or legacy "
               "coding|handbook|computer|members|files|routines)\n"
               "  --no-inspector          Start with the right inspector collapsed\n"
               "  --usage-range <range>   Token usage time range: 24h|7d|30d (default: 7d)\n"
               "  --usage-metric <m>      Token usage metric: tokens|cost (default: tokens)\n"
               "  --width <px>            Window/offscreen width (default: 1440)\n"
               "  --height <px>           Window/offscreen height (default: 900)\n"
               "  --screenshot <out.png>  Render an offscreen Vulkan frame directly to PNG and exit\n"
               "  --time <sec>            Advance animation clock before offscreen PNG capture\n"
               "  --stream-cut <0..1>     Truncate showcase Markdown message at fraction and mark streaming\n"
               "  --stream-reveal <mode>  Streaming text reveal style: blur_in|pixel_trail (default: blur_in)\n"
               "  --showcase              Populate realistic multi-agent workspace showcase state\n"
               "  --palette               Open the Ctrl+K Command Palette on startup\n"
               "  --validate              Enable VK_LAYER_KHRONOS_validation if available\n"
               "  --help, -h              Show this help");
}

template <typename T>
[[nodiscard]] std::optional<T> parse_number(std::string_view text) noexcept {
  T value{};
  const auto* begin = text.data();
  const auto* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return value;
}

[[nodiscard]] std::optional<NavView> parse_view(std::string_view v) noexcept {
  if (v == "chat" || v == "chats") {
    return NavView::chat;
  }
  if (v == "agents" || v == "companions") {
    return NavView::agents;
  }
  if (v == "usage") {
    return NavView::usage;
  }
  if (v == "tasks" || v == "threads") {
    return NavView::tasks;
  }
  if (v == "memory" || v == "handbook") {
    return NavView::memory;
  }
  if (v == "routines" || v == "reminders") {
    return NavView::routines;
  }
  if (v == "files" || v == "workspace") {
    return NavView::files;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<InspectorTab> parse_inspector_tab(std::string_view v) noexcept {
  if (v == "coding" || v == "threads") {
    return InspectorTab::coding;
  }
  if (v == "handbook" || v == "context") {
    return InspectorTab::handbook;
  }
  if (v == "computer") {
    return InspectorTab::computer;
  }
  if (v == "members" || v == "team") {
    return InspectorTab::members;
  }
  if (v == "files") {
    return InspectorTab::files;
  }
  if (v == "routines") {
    return InspectorTab::routines;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<UsageRange> parse_usage_range(std::string_view v) noexcept {
  if (v == "24h") {
    return UsageRange::h24;
  }
  if (v == "7d") {
    return UsageRange::d7;
  }
  if (v == "30d") {
    return UsageRange::d30;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<UsageMetric> parse_usage_metric(std::string_view v) noexcept {
  if (v == "tokens") {
    return UsageMetric::tokens;
  }
  if (v == "cost") {
    return UsageMetric::cost;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<StreamRevealStyle> parse_stream_reveal(std::string_view v) noexcept {
  if (v == "blur_in" || v == "blur-in" || v == "blur") {
    return StreamRevealStyle::blur_in;
  }
  if (v == "pixel_trail" || v == "pixel-trail" || v == "pixel") {
    return StreamRevealStyle::pixel_trail;
  }
  return std::nullopt;
}

[[nodiscard]] bool parse_args(int argc, char** argv, LaunchOptions& opts) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view a = argv[i];
    if (a == "-h" || a == "--help") {
      opts.help = true;
      return true;
    }
    if (a == "--demo") {
      opts.demo_mode = true;
    } else if (a == "--showcase") {
      opts.showcase = true;
    } else if (a == "--palette") {
      opts.palette_open = true;
    } else if (a == "--validate") {
      opts.validate = true;
    } else if (a == "--dark") {
      opts.dark_mode = true;
      opts.explicit_theme = true;
    } else if (a == "--light") {
      opts.dark_mode = false;
      opts.explicit_theme = true;
    } else if (a == "--no-inspector") {
      opts.show_inspector = false;
    } else if (a == "--workspace" && i + 1 < argc) {
      opts.workspace_path = argv[++i];
    } else if ((a == "--state" || a == "--state-dir") && i + 1 < argc) {
      opts.state_dir = argv[++i];
    } else if (a == "--config" && i + 1 < argc) {
      opts.config_path = argv[++i];
      opts.demo_mode = false;
    } else if (a == "--theme" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      if (val != "light" && val != "dark") {
        std::println(stderr, "Invalid --theme '{}': expected light|dark", val);
        return false;
      }
      opts.dark_mode = (val == "dark");
      opts.explicit_theme = true;
    } else if (a == "--view" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_view(val);
      if (!parsed) {
        std::println(stderr, "Invalid --view '{}': expected chat|agents|usage|tasks|memory|routines|files", val);
        return false;
      }
      opts.initial_view = *parsed;
    } else if (a == "--settings" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_settings_page(val);
      if (!parsed) {
        std::println(stderr,
                     "Invalid --settings '{}': expected "
                     "appearance|chat|providers|models|permissions|memory|storage|shortcuts|about",
                     val);
        return false;
      }
      opts.initial_settings_page = *parsed;
    } else if (a == "--inspector-tab" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_inspector_tab(val);
      if (!parsed) {
        std::println(stderr,
                     "Invalid --inspector-tab '{}': expected threads|context|team (or legacy "
                     "coding|handbook|computer|members|files|routines)",
                     val);
        return false;
      }
      opts.inspector_tab = *parsed;
    } else if (a == "--usage-range" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_usage_range(val);
      if (!parsed) {
        std::println(stderr, "Invalid --usage-range '{}': expected 24h|7d|30d", val);
        return false;
      }
      opts.usage_range = *parsed;
    } else if (a == "--usage-metric" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_usage_metric(val);
      if (!parsed) {
        std::println(stderr, "Invalid --usage-metric '{}': expected tokens|cost", val);
        return false;
      }
      opts.usage_metric = *parsed;
    } else if (a == "--screenshot" && i + 1 < argc) {
      opts.screenshot_path = argv[++i];
    } else if (a == "--time" && i + 1 < argc) {
      const auto parsed = parse_number<float>(argv[++i]);
      if (!parsed) {
        std::println(stderr, "Invalid --time value");
        return false;
      }
      opts.screenshot_time = std::max(0.0F, *parsed);
    } else if (a == "--stream-cut" && i + 1 < argc) {
      const auto parsed = parse_number<float>(argv[++i]);
      if (!parsed || *parsed <= 0.0F || *parsed > 1.0F) {
        std::println(stderr, "Invalid --stream-cut value: expected (0, 1]");
        return false;
      }
      opts.stream_cut = *parsed;
    } else if (a == "--stream-reveal" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_stream_reveal(val);
      if (!parsed) {
        std::println(stderr, "Invalid --stream-reveal '{}': expected blur_in|pixel_trail", val);
        return false;
      }
      opts.stream_reveal = *parsed;
    } else if (a == "--width" && i + 1 < argc) {
      const auto parsed = parse_number<int>(argv[++i]);
      if (!parsed) {
        std::println(stderr, "Invalid --width value");
        return false;
      }
      opts.width = static_cast<std::uint32_t>(std::clamp(*parsed, 640, 7680));
    } else if (a == "--height" && i + 1 < argc) {
      const auto parsed = parse_number<int>(argv[++i]);
      if (!parsed) {
        std::println(stderr, "Invalid --height value");
        return false;
      }
      opts.height = static_cast<std::uint32_t>(std::clamp(*parsed, 480, 4320));
    } else {
      std::println(stderr, "Unknown or incomplete option: {}", a);
      return false;
    }
  }
  return true;
}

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
      .inspector_visible = opts.show_inspector && (persist_prefs ? prefs.inspector_visible : true),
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

      // Indigo rounded squircle (#5A67D8) with 2px breathing margin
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

      // Centered crisp white geometric 'O' ring
      const float d_ring = std::abs(std::hypot(px, py) - 14.5F) - 4.2F;
      const float ring_cov = std::clamp(0.5F - d_ring, 0.0F, 1.0F);

      const float r = 90.0F + (255.0F - 90.0F) * ring_cov;
      const float g = 103.0F + (255.0F - 103.0F) * ring_cov;
      const float b = 216.0F + (255.0F - 216.0F) * ring_cov;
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
    if (ly < kTitlebarHeight && app->is_titlebar_drag_point(lx, ly)) {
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

}  // namespace

int main(int argc, char** argv) {
  LaunchOptions opts;
  if (!parse_args(argc, argv, opts)) {
    return 1;
  }
  if (opts.help) {
    print_help();
    return 0;
  }

  AgentBridge bridge;
  std::string err;
  if (!bridge.start(
          AgentBridgeOptions{
              .workspace_path = opts.workspace_path,
              .state_dir = opts.state_dir,
              .config_path = opts.config_path,
              .demo_mode = opts.demo_mode,
          },
          err)) {
    std::println(stderr, "Agent runtime error: {}", err);
    return 1;
  }
  if (opts.showcase) {
    bridge.seed_showcase_state();
    if (opts.stream_cut > 0.0F) {
      bridge.apply_showcase_stream_cut(opts.stream_cut);
    }
  }

  // Headless pure Vulkan offscreen PNG capture path (zero display server required)
  if (!opts.screenshot_path.empty()) {
    VkRenderer renderer;
    if (!renderer.init_offscreen(opts.width, opts.height, opts.validate, err)) {
      std::println(stderr, "Vulkan offscreen init error: {}", err);
      bridge.stop();
      return 1;
    }

    FontAtlas atlas;
    if (!atlas.init(1.0F, renderer.max_image_dimension_2d())) {
      std::println(stderr, "FreeType2 font initialization failed");
      renderer.shutdown();
      bridge.stop();
      return 1;
    }

    DesktopApp app{bridge, build_ui_config(opts, opts.screenshot_time > 0.0F, renderer.info())};
    DrawList dl;
    const float w = static_cast<float>(opts.width);
    const float h = static_cast<float>(opts.height);
    if (opts.showcase && opts.stream_cut > 0.0F) {
      // Seed settled historical prefix on frame 1, then inject the trailing SSE delta at t=0
      // so offscreen screenshots verify both crisp history and active Blur in / Pixel trail frontiers.
      const float base_cut = std::max(0.05F, opts.stream_cut - 0.04F);
      bridge.apply_showcase_stream_cut(base_cut);
      app.render(dl, atlas, w, h, 1.0F);
      app.render(dl, atlas, w, h, 1.0F);
      bridge.apply_showcase_stream_cut(opts.stream_cut);
      app.render(dl, atlas, w, h, 1.0F);
    }
    if (opts.screenshot_time > 0.0F) {
      // Step deterministic 1/60s frames so springs, scrolls, and streaming reveal clocks converge accurately at --time T.
      constexpr float kStep = 1.0F / 60.0F;
      float elapsed = 0.0F;
      while (elapsed + 1e-4F < opts.screenshot_time) {
        const float dt = std::min(kStep, opts.screenshot_time - elapsed);
        app.tick(dt);
        app.render(dl, atlas, w, h, 1.0F);
        elapsed += dt;
      }
    }

    // Two-pass render: warm-up frame stabilizes bottom-pinned scroll bounds and glyph atlas,
    // followed by the final capture frame.
    app.render(dl, atlas, w, h, 1.0F);
    app.render(dl, atlas, w, h, 1.0F);

    if (!renderer.render_offscreen_png(dl, atlas, app.theme().bg, opts.screenshot_path, err)) {
      std::println(stderr, "Offscreen PNG render failed: {}", err);
      renderer.shutdown();
      bridge.stop();
      return 1;
    }

    std::println("Rendered Vulkan frame ({}x{}, device={}, validation={}) -> {}",
                 opts.width,
                 opts.height,
                 renderer.device_name(),
                 renderer.validation_enabled() ? "on" : "off",
                 opts.screenshot_path);
    renderer.shutdown();
    bridge.stop();
    return 0;
  }

  // Interactive native Wayland/X11 + Pure Vulkan window path
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::println(stderr, "SDL_Init failed: {}", SDL_GetError());
    bridge.stop();
    return 1;
  }

  const SDL_WindowFlags base_flags =
      SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_BORDERLESS;
  bool window_transparent = true;
  SDL_Window* window = SDL_CreateWindow("Orangutan — Agent Desktop",
                                        static_cast<int>(opts.width),
                                        static_cast<int>(opts.height),
                                        base_flags | SDL_WINDOW_TRANSPARENT);
  if (window == nullptr) {
    window_transparent = false;
    window = SDL_CreateWindow("Orangutan — Agent Desktop",
                              static_cast<int>(opts.width),
                              static_cast<int>(opts.height),
                              base_flags);
  }
  if (window == nullptr) {
    std::println(stderr, "SDL_CreateWindow failed: {}", SDL_GetError());
    SDL_Quit();
    bridge.stop();
    return 1;
  }
  apply_window_icon(window);
  SDL_SetWindowMinimumSize(window, 720, 520);
  SDL_StartTextInput(window);

  VkRenderer renderer;
  if (!renderer.init_window(window, opts.validate, err, window_transparent)) {
    std::println(stderr, "Vulkan init failed: {}", err);
    SDL_DestroyWindow(window);
    SDL_Quit();
    bridge.stop();
    return 1;
  }

  const bool system_dark = (SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK);
  const bool persist_prefs = !opts.showcase;
  const DesktopPreferences loaded_prefs = persist_prefs ? bridge.load_preferences() : DesktopPreferences{};

  FontAtlas atlas;
  if (!atlas.init(query_window_dpr(window) * snap_ui_zoom(loaded_prefs.ui_zoom), renderer.max_image_dimension_2d())) {
    std::println(stderr, "FreeType2 font init failed");
    renderer.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    bridge.stop();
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

  const std::uint32_t wake_event_type = SDL_RegisterEvents(1U);
  if (wake_event_type != static_cast<std::uint32_t>(-1)) {
    bridge.set_wake_callback([wake_event_type]() {
      SDL_Event ev{};
      ev.type = wake_event_type;
      static_cast<void>(SDL_PushEvent(&ev));
    });
  }

  {
    SystemCursors cursors;
    DrawList dl;
    auto last_tick = std::chrono::steady_clock::now();

    while (running) {
      auto handle_event = [&](const SDL_Event& ev) {
        switch (ev.type) {
          case SDL_EVENT_QUIT:
          case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            running = false;
            break;
          case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
          case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
          case SDL_EVENT_WINDOW_RESIZED: {
            int pw = 0;
            int ph = 0;
            SDL_GetWindowSizeInPixels(window, &pw, &ph);
            if (pw > 0 && ph > 0) {
              renderer.on_resize(static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(ph));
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
          case SDL_EVENT_MOUSE_MOTION:
            app.on_modifiers_changed((SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            app.on_mouse_move(ev.motion.x / app.ui_zoom(), ev.motion.y / app.ui_zoom());
            break;
          case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.button == SDL_BUTTON_LEFT) {
              app.on_modifiers_changed((SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
              app.on_mouse_down(ev.button.x / app.ui_zoom(), ev.button.y / app.ui_zoom());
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
        // Only reset the tick clock after a genuine idle sleep; preserve real dt during live resize / input bursts.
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

      for (int attempt = 0; attempt < 2; ++attempt) {
        const float logical_w = static_cast<float>(renderer.width()) / eff_dpr;
        const float logical_h = static_cast<float>(renderer.height()) / eff_dpr;
        app.render(dl, atlas, logical_w, logical_h, eff_dpr);
        cursors.apply(app.desired_cursor());
        if (renderer.render_frame(dl, atlas, app.theme().bg) != VkRenderer::PresentStatus::resized) {
          break;
        }
      }
      const float frame_ms =
          std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frame_start).count();
      app.record_frame_time_ms(frame_ms);
    }
  }

  app.flush_preferences();
  bridge.set_wake_callback(nullptr);
  static_cast<void>(SDL_SetWindowHitTest(window, nullptr, nullptr));
  SDL_StopTextInput(window);
  renderer.shutdown();
  SDL_DestroyWindow(window);
  SDL_Quit();
  bridge.stop();
  return 0;
}
