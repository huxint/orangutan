#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <print>
#include <ranges>
#include <string>
#include <string_view>

#include "app/host_sdl.hpp"
#include "model/agent_bridge.hpp"
#include "model/settings_registry.hpp"

namespace {

using namespace orangutan::vkui;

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
               "  --conversation <id>     Initial conversation ID (e.g. room-desktop, room-iui)\n"
               "  --settings <page>       Open Settings overlay sheet on startup "
               "(appearance|chat|providers|models|permissions|memory|storage|shortcuts|about)\n"
               "  --inspector-tab <tab>   Initial right inspector tab: activity|context|members (or legacy "
               "threads|team|coding|handbook|computer|files|routines)\n"
               "  --inspector             Start with the right inspector docked open\n"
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
  if (v == "activity" || v == "coding" || v == "threads") {
    return InspectorTab::coding;
  }
  if (v == "context" || v == "handbook") {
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
    } else if (a == "--inspector") {
      opts.show_inspector = true;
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
      opts.explicit_view = true;
    } else if (a == "--conversation" && i + 1 < argc) {
      opts.conversation_id = argv[++i];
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
      opts.show_inspector = true;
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
      opts.explicit_size = true;
    } else if (a == "--height" && i + 1 < argc) {
      const auto parsed = parse_number<int>(argv[++i]);
      if (!parsed) {
        std::println(stderr, "Invalid --height value");
        return false;
      }
      opts.height = static_cast<std::uint32_t>(std::clamp(*parsed, 480, 4320));
      opts.explicit_size = true;
    } else {
      std::println(stderr, "Unknown or incomplete option: {}", a);
      return false;
    }
  }
  return true;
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
  if (!opts.conversation_id.empty()) {
    const auto snap = bridge.snapshot();
    const bool found = snap && std::ranges::any_of(snap->conversations, [&](const ConversationSummary& c) {
                         return c.id == opts.conversation_id;
                       });
    if (!found) {
      std::println(stderr, "Unknown --conversation '{}'", opts.conversation_id);
      bridge.stop();
      return 1;
    }
    bridge.select_conversation(opts.conversation_id);
  }
  if (opts.showcase && opts.stream_cut > 0.0F) {
    bridge.apply_showcase_stream_cut(opts.stream_cut);
  }

  const int rc = !opts.screenshot_path.empty() ? run_offscreen_capture(bridge, opts) : run_sdl_window(bridge, opts);
  bridge.stop();
  return rc;
}
