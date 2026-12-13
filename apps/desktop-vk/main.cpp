#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <print>
#include <string>
#include <string_view>

#include <SDL3/SDL.h>

#include "agent_bridge.hpp"
#include "font_atlas.hpp"
#include "primitives.hpp"
#include "ui_app.hpp"
#include "vk_renderer.hpp"

namespace {

using namespace orangutan::vkui;

struct LaunchOptions {
  std::string workspace_path{"."};
  std::string state_dir;
  std::string config_path;
  std::string screenshot_path;
  NavView initial_view{NavView::chat};
  std::string initial_view_name{"chat"};
  InspectorTab inspector_tab{InspectorTab::coding};
  bool show_inspector{true};
  UsageRange usage_range{UsageRange::d7};
  UsageMetric usage_metric{UsageMetric::tokens};
  std::uint32_t width{1400U};
  std::uint32_t height{880U};
  bool dark_mode{false};
  bool demo_mode{true};
  bool showcase{false};
  bool validate{false};
  bool help{false};
  float screenshot_time{0.0F};
};

void print_help() {
  std::println(
      "Orangutan Native Desktop (Pure C++26 + Vulkan)\n"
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
      "chat|agents|companions|usage|tasks|memory|routines|reminders|files|settings\n"
      "  --inspector-tab <tab>   Initial right inspector tab: coding|handbook|computer|members|files|routines\n"
      "  --no-inspector          Start with the right inspector collapsed\n"
      "  --usage-range <range>   Token usage time range: 24h|7d|30d (default: 7d)\n"
      "  --usage-metric <m>      Token usage metric: tokens|cost (default: tokens)\n"
      "  --width <px>            Window/offscreen width (default: 1400)\n"
      "  --height <px>           Window/offscreen height (default: 880)\n"
      "  --screenshot <out.png>  Render one offscreen Vulkan frame directly to PNG and exit\n"
      "  --time <sec>            Advance animation clock before offscreen PNG capture\n"
      "  --showcase              Populate realistic multi-agent workspace showcase state\n"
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

[[nodiscard]] NavView parse_view(std::string_view v) noexcept {
  if (v == "companions" || v == "agents") {
    return NavView::companions;
  }
  if (v == "memory" || v == "handbook") {
    return NavView::memory;
  }
  if (v == "reminders" || v == "routines") {
    return NavView::reminders;
  }
  if (v == "settings") {
    return NavView::settings;
  }
  return NavView::chat;
}

[[nodiscard]] std::optional<InspectorTab> parse_inspector_tab(std::string_view v) noexcept {
  if (v == "coding") {
    return InspectorTab::coding;
  }
  if (v == "handbook") {
    return InspectorTab::handbook;
  }
  if (v == "computer") {
    return InspectorTab::computer;
  }
  if (v == "members") {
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
    } else if (a == "--validate") {
      opts.validate = true;
    } else if (a == "--dark") {
      opts.dark_mode = true;
    } else if (a == "--light") {
      opts.dark_mode = false;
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
      opts.dark_mode = val == "dark";
    } else if (a == "--view" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      opts.initial_view_name = std::string{val};
      opts.initial_view = parse_view(val);
    } else if (a == "--inspector-tab" && i + 1 < argc) {
      const std::string_view val = argv[++i];
      const auto parsed = parse_inspector_tab(val);
      if (!parsed) {
        std::println(stderr,
                     "Invalid --inspector-tab '{}': expected coding|handbook|computer|members|files|routines",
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

void copy_latest_assistant_message(const AgentBridge& bridge) {
  const auto snap = bridge.snapshot();
  for (auto it = snap.messages.rbegin(); it != snap.messages.rend(); ++it) {
    if (!it->is_user && !it->text.empty()) {
      static_cast<void>(SDL_SetClipboardText(it->text.c_str()));
      return;
    }
  }
}

[[nodiscard]] float query_window_dpr(SDL_Window* window) noexcept {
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
    if (!atlas.init(1.0F)) {
      std::println(stderr, "FreeType2 font initialization failed");
      renderer.shutdown();
      bridge.stop();
      return 1;
    }

    // Wave 2 `UiConfig` will also accept opts.inspector_tab, opts.show_inspector,
    // opts.usage_range, opts.usage_metric, and expanded opts.initial_view_name.
    DesktopApp app{bridge,
                   UiConfig{
                       .dark_mode = opts.dark_mode,
                       .animate_companions = opts.screenshot_time > 0.0F,
                       .initial_view = opts.initial_view,
                       .gpu_name = renderer.device_name(),
                   }};
    if (opts.screenshot_time > 0.0F) {
      app.tick(opts.screenshot_time);
    }
    DrawList dl;
    app.render(dl, atlas, static_cast<float>(opts.width), static_cast<float>(opts.height), 1.0F);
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

  SDL_Window* window = SDL_CreateWindow("Orangutan — Agent Desktop",
                                        static_cast<int>(opts.width),
                                        static_cast<int>(opts.height),
                                        SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (window == nullptr) {
    std::println(stderr, "SDL_CreateWindow failed: {}", SDL_GetError());
    SDL_Quit();
    bridge.stop();
    return 1;
  }
  SDL_SetWindowMinimumSize(window, 960, 620);
  SDL_StartTextInput(window);

  VkRenderer renderer;
  if (!renderer.init_window(window, opts.validate, err)) {
    std::println(stderr, "Vulkan init failed: {}", err);
    SDL_DestroyWindow(window);
    SDL_Quit();
    bridge.stop();
    return 1;
  }

  FontAtlas atlas;
  if (!atlas.init(query_window_dpr(window))) {
    std::println(stderr, "FreeType2 font init failed");
    renderer.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    bridge.stop();
    return 1;
  }

  // Wave 2 `UiConfig` will also receive opts.inspector_tab, opts.show_inspector,
  // opts.usage_range, opts.usage_metric, and expanded opts.initial_view_name.
  DesktopApp app{bridge,
                 UiConfig{
                     .dark_mode = opts.dark_mode,
                     .animate_companions = true,
                     .initial_view = opts.initial_view,
                     .gpu_name = renderer.device_name(),
                 }};

  DrawList dl;
  auto last_tick = std::chrono::steady_clock::now();
  bool running = true;

  while (running) {
    SDL_Event ev{};
    while (SDL_PollEvent(&ev)) {
      switch (ev.type) {
        case SDL_EVENT_QUIT:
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
          atlas.set_dpr(query_window_dpr(window));
          break;
        }
        case SDL_EVENT_MOUSE_MOTION:
          app.on_mouse_move(ev.motion.x, ev.motion.y);
          break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
          if (ev.button.button == SDL_BUTTON_LEFT) {
            app.on_mouse_down(ev.button.x, ev.button.y);
          }
          break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
          if (ev.button.button == SDL_BUTTON_LEFT) {
            app.on_mouse_up(ev.button.x, ev.button.y);
          }
          break;
        case SDL_EVENT_MOUSE_WHEEL: {
          const float dir = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
          app.on_mouse_wheel(ev.wheel.y * dir);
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
          const bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0;
          const bool shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
          const bool alt = (ev.key.mod & SDL_KMOD_ALT) != 0;
          const bool super_key = (ev.key.mod & SDL_KMOD_GUI) != 0;
          const bool cmd_or_ctrl = ctrl || super_key;
          static_cast<void>(alt);

          switch (ev.key.key) {
            case SDLK_BACKSPACE:
              app.on_backspace();
              break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
              app.on_enter(shift);
              break;
            case SDLK_ESCAPE:
              bridge.stop_active_turn();
              break;
            case SDLK_PAGEUP:
              app.on_mouse_wheel(6.0F);
              break;
            case SDLK_PAGEDOWN:
              app.on_mouse_wheel(-6.0F);
              break;
            case SDLK_V:
              if (cmd_or_ctrl) {
                if (char* clip = SDL_GetClipboardText()) {
                  app.on_paste(clip);
                  SDL_free(clip);
                }
              }
              break;
            case SDLK_C:
              if (cmd_or_ctrl && shift) {
                copy_latest_assistant_message(bridge);
              }
              break;
            case SDLK_DELETE:
            case SDLK_LEFT:
            case SDLK_RIGHT:
            case SDLK_UP:
            case SDLK_DOWN:
            case SDLK_HOME:
            case SDLK_END:
            case SDLK_TAB:
              // Reserved for Wave 2 `DesktopApp::on_key_down(key, ctrl, shift, alt)`.
              break;
            default:
              break;
          }
          break;
        }
        default:
          break;
      }
    }

    const auto now = std::chrono::steady_clock::now();
    const float dt = std::min(0.05F, std::chrono::duration<float>(now - last_tick).count());
    last_tick = now;
    app.tick(dt);

    int lw = static_cast<int>(opts.width);
    int lh = static_cast<int>(opts.height);
    SDL_GetWindowSize(window, &lw, &lh);
    const float dpr = query_window_dpr(window);
    atlas.set_dpr(dpr);

    app.render(dl, atlas, static_cast<float>(lw), static_cast<float>(lh), dpr);
    renderer.render_frame(dl, atlas, app.theme().bg);
    SDL_Delay(12);
  }

  SDL_StopTextInput(window);
  renderer.shutdown();
  SDL_DestroyWindow(window);
  SDL_Quit();
  bridge.stop();
  return 0;
}
