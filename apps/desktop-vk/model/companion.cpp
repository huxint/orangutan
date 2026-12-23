#include "model/companion.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>

namespace orangutan::vkui {
namespace {

constexpr std::array<CompanionProfile, kMascotShapeCount> kProfiles{{
    {
        .id = CompanionId::oran,
        .key = "oran",
        .avatar_key = "sprout",
        .name = "Oran",
        .nickname = "Sprout",
        .role_title = "Personal Agent",
        .task_focus = "Coordinates workspace tasks and spins up dynamic specialist teams when needed",
        .greeting = "What are we working on today? Ask directly, or hand me a multi-step goal.",
        .accent = hex(0xEF6E38),
        .soft = hex(0xFDF0EA),
    },
    {
        .id = CompanionId::scout,
        .key = "scout",
        .avatar_key = "fox",
        .name = "Fox",
        .nickname = "Fox",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — alert fox",
        .greeting = "Ready to investigate and gather evidence.",
        .accent = hex(0xD99B1E),
        .soft = hex(0xFDF6E4),
    },
    {
        .id = CompanionId::moss,
        .key = "moss",
        .avatar_key = "cloud",
        .name = "Cloud",
        .nickname = "Cloud",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — fluffy cloud",
        .greeting = "Ready to distill notes and verify context.",
        .accent = hex(0x2F9E6E),
        .soft = hex(0xE8F7F0),
    },
    {
        .id = CompanionId::fern,
        .key = "fern",
        .avatar_key = "droplet",
        .name = "Droplet",
        .nickname = "Droplet",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — sky droplet",
        .greeting = "Ready to build and implement changes.",
        .accent = hex(0x3B82F6),
        .soft = hex(0xEBF3FF),
    },
    {
        .id = CompanionId::pebble,
        .key = "pebble",
        .avatar_key = "shield",
        .name = "Shield",
        .nickname = "Shield",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — stone shield",
        .greeting = "Ready to audit boundaries and review changes.",
        .accent = hex(0xDC4C3E),
        .soft = hex(0xFDEEEB),
    },
    {
        .id = CompanionId::pip,
        .key = "pip",
        .avatar_key = "spark",
        .name = "Spark",
        .nickname = "Spark",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — bouncy spark",
        .greeting = "Ready to track milestones and checks.",
        .accent = hex(0x7C56E5),
        .soft = hex(0xF2EEFD),
    },
    {
        .id = CompanionId::owl,
        .key = "owl",
        .avatar_key = "owl",
        .name = "Owl",
        .nickname = "Owl",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — wise owl",
        .greeting = "Ready to reason carefully through architecture and tradeoffs.",
        .accent = hex(0x1EA89C),
        .soft = hex(0xE6F7F5),
    },
    {
        .id = CompanionId::star,
        .key = "star",
        .avatar_key = "star",
        .name = "Star",
        .nickname = "Star",
        .role_title = "Specialist",
        .task_focus = "Dynamic specialist silhouette — plush star",
        .greeting = "Ready to explore creative ideas and polish details.",
        .accent = hex(0xE05586),
        .soft = hex(0xFCEBF2),
    },
}};

struct PaletteMeta {
  MascotPalette id;
  std::string_view key;
  std::string_view label;
  Color accent;
};

constexpr std::array<PaletteMeta, kMascotPaletteCount> kPalettes{{
    {MascotPalette::auto_default, "auto", "Auto", hex(0xEF6E38)},
    {MascotPalette::tangerine, "tangerine", "Tangerine", hex(0xF07039)},
    {MascotPalette::amber, "amber", "Amber", hex(0xEEB02A)},
    {MascotPalette::emerald, "emerald", "Emerald", hex(0x41B782)},
    {MascotPalette::sky, "sky", "Sky", hex(0x4791F3)},
    {MascotPalette::coral, "coral", "Coral", hex(0xE15546)},
    {MascotPalette::violet, "violet", "Violet", hex(0x8463EC)},
    {MascotPalette::teal, "teal", "Teal", hex(0x1EB5A6)},
    {MascotPalette::rose, "rose", "Rose", hex(0xE65D8D)},
    {MascotPalette::slate, "slate", "Slate", hex(0x5F708A)},
}};

struct AccessoryMeta {
  MascotAccessory id;
  std::string_view key;
  std::string_view label;
};

constexpr std::array<AccessoryMeta, kMascotAccessoryCount> kAccessories{{
    {MascotAccessory::none, "none", "None"},
    {MascotAccessory::sprout, "sprout", "Sprout"},
    {MascotAccessory::glasses, "glasses", "Glasses"},
    {MascotAccessory::visor, "visor", "Visor"},
    {MascotAccessory::halo, "halo", "Halo"},
    {MascotAccessory::antenna, "antenna", "Antenna"},
    {MascotAccessory::crown, "crown", "Crown"},
    {MascotAccessory::star_pin, "star_pin", "Star pin"},
}};

struct BehaviorMeta {
  MascotBehavior id;
  std::string_view key;
  std::string_view label;
};

constexpr std::array<BehaviorMeta, kMascotBehaviorCount> kBehaviors{{
    {MascotBehavior::balanced, "balanced", "Balanced"},
    {MascotBehavior::curious, "curious", "Curious"},
    {MascotBehavior::energetic, "energetic", "Energetic"},
    {MascotBehavior::calm, "calm", "Calm"},
    {MascotBehavior::alert, "alert", "Alert"},
    {MascotBehavior::playful, "playful", "Playful"},
}};

[[nodiscard]] bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0U; i < a.size(); ++i) {
    const unsigned char ca = static_cast<unsigned char>(a[i]);
    const unsigned char cb = static_cast<unsigned char>(b[i]);
    const unsigned char la = (ca >= 'A' && ca <= 'Z') ? static_cast<unsigned char>(ca - 'A' + 'a') : ca;
    const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<unsigned char>(cb - 'A' + 'a') : cb;
    if (la != lb) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::uint64_t fnv1a_lower(std::string_view text) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  for (const char ch : text) {
    const unsigned char uc = static_cast<unsigned char>(ch);
    const unsigned char lc = (uc >= 'A' && uc <= 'Z') ? static_cast<unsigned char>(uc - 'A' + 'a') : uc;
    h ^= lc;
    h *= 1099511628211ULL;
  }
  return h;
}

[[nodiscard]] std::uint64_t splitmix64(std::uint64_t x) noexcept {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

}  // namespace

const CompanionProfile& companion_profile(CompanionId id) noexcept {
  const auto idx = static_cast<std::size_t>(id);
  return kProfiles[idx < kProfiles.size() ? idx : 0U];
}

std::optional<CompanionId> parse_avatar_style(std::string_view key) noexcept {
  if (key.empty()) {
    return std::nullopt;
  }
  for (const auto& p : kProfiles) {
    if (iequals_ascii(key, p.avatar_key) || iequals_ascii(key, p.key)) {
      return p.id;
    }
  }
  if (iequals_ascii(key, "leader") || iequals_ascii(key, "default") || iequals_ascii(key, "buddy")) {
    return CompanionId::oran;
  }
  return std::nullopt;
}

std::string_view avatar_style_key(CompanionId id) noexcept {
  return companion_profile(id).avatar_key;
}

std::string_view avatar_style_label(CompanionId id) noexcept {
  return companion_profile(id).nickname;
}

std::optional<MascotPalette> parse_mascot_palette(std::string_view key) noexcept {
  if (key.empty()) {
    return std::nullopt;
  }
  for (const auto& p : kPalettes) {
    if (iequals_ascii(key, p.key)) {
      return p.id;
    }
  }
  return std::nullopt;
}

std::string_view mascot_palette_key(MascotPalette palette) noexcept {
  const auto idx = static_cast<std::size_t>(palette);
  return kPalettes[idx < kPalettes.size() ? idx : 0U].key;
}

std::string_view mascot_palette_label(MascotPalette palette) noexcept {
  const auto idx = static_cast<std::size_t>(palette);
  return kPalettes[idx < kPalettes.size() ? idx : 0U].label;
}

Color mascot_palette_accent(MascotPalette palette, CompanionId fallback_shape) noexcept {
  if (palette == MascotPalette::auto_default) {
    return companion_profile(fallback_shape).accent;
  }
  const auto idx = static_cast<std::size_t>(palette);
  if (idx < kPalettes.size()) {
    return kPalettes[idx].accent;
  }
  return companion_profile(fallback_shape).accent;
}

std::optional<MascotAccessory> parse_mascot_accessory(std::string_view key) noexcept {
  if (key.empty()) {
    return std::nullopt;
  }
  for (const auto& a : kAccessories) {
    if (iequals_ascii(key, a.key)) {
      return a.id;
    }
  }
  if (iequals_ascii(key, "star")) {
    return MascotAccessory::star_pin;
  }
  return std::nullopt;
}

std::string_view mascot_accessory_key(MascotAccessory accessory) noexcept {
  const auto idx = static_cast<std::size_t>(accessory);
  return kAccessories[idx < kAccessories.size() ? idx : 0U].key;
}

std::string_view mascot_accessory_label(MascotAccessory accessory) noexcept {
  const auto idx = static_cast<std::size_t>(accessory);
  return kAccessories[idx < kAccessories.size() ? idx : 0U].label;
}

std::optional<MascotBehavior> parse_mascot_behavior(std::string_view key) noexcept {
  if (key.empty()) {
    return std::nullopt;
  }
  for (const auto& b : kBehaviors) {
    if (iequals_ascii(key, b.key)) {
      return b.id;
    }
  }
  return std::nullopt;
}

std::string_view mascot_behavior_key(MascotBehavior behavior) noexcept {
  const auto idx = static_cast<std::size_t>(behavior);
  return kBehaviors[idx < kBehaviors.size() ? idx : 0U].key;
}

std::string_view mascot_behavior_label(MascotBehavior behavior) noexcept {
  const auto idx = static_cast<std::size_t>(behavior);
  return kBehaviors[idx < kBehaviors.size() ? idx : 0U].label;
}

std::string format_appearance_spec(const MascotAppearance& app) {
  return std::format("{}:{}:{}:{}",
                     avatar_style_key(app.shape),
                     mascot_palette_key(app.palette),
                     mascot_accessory_key(app.accessory),
                     mascot_behavior_key(app.behavior));
}

MascotAppearance parse_appearance_spec(std::string_view spec, MascotAppearance fallback) noexcept {
  if (spec.empty()) {
    return fallback;
  }
  std::array<std::string_view, 4U> parts{};
  std::size_t count = 0U;
  std::size_t pos = 0U;
  while (pos <= spec.size() && count < parts.size()) {
    const std::size_t sep = spec.find(':', pos);
    if (sep == std::string_view::npos) {
      parts[count++] = spec.substr(pos);
      break;
    }
    parts[count++] = spec.substr(pos, sep - pos);
    pos = sep + 1U;
  }
  MascotAppearance out = fallback;
  if (count >= 1U) {
    if (const auto s = parse_avatar_style(parts[0])) {
      out.shape = *s;
    }
  }
  if (count >= 2U) {
    if (const auto p = parse_mascot_palette(parts[1])) {
      out.palette = *p;
    }
  }
  if (count >= 3U) {
    if (const auto a = parse_mascot_accessory(parts[2])) {
      out.accessory = *a;
    }
  }
  if (count >= 4U) {
    if (const auto b = parse_mascot_behavior(parts[3])) {
      out.behavior = *b;
    }
  }
  return out;
}

Color appearance_accent(const MascotAppearance& app) noexcept {
  return mascot_palette_accent(app.palette, app.shape);
}

CompanionId avatar_for_dynamic_name(std::string_view name, std::string_view explicit_avatar) noexcept {
  if (const auto explicit_id = parse_avatar_style(explicit_avatar); explicit_id.has_value()) {
    return *explicit_id;
  }
  if (const auto direct_id = parse_avatar_style(name); direct_id.has_value()) {
    return *direct_id;
  }
  if (name.empty()) {
    return CompanionId::scout;
  }
  constexpr std::array<CompanionId, 7U> kSpecialistStyles{
      CompanionId::scout,
      CompanionId::moss,
      CompanionId::fern,
      CompanionId::pebble,
      CompanionId::pip,
      CompanionId::owl,
      CompanionId::star,
  };
  return kSpecialistStyles[static_cast<std::size_t>(fnv1a_lower(name) % kSpecialistStyles.size())];
}

MascotAppearance appearance_for_dynamic_name(std::string_view name,
                                             std::string_view explicit_avatar,
                                             std::string_view explicit_color,
                                             std::string_view explicit_accessory,
                                             std::string_view explicit_behavior) noexcept {
  const std::uint64_t seed = fnv1a_lower(name.empty() ? std::string_view{"specialist"} : name);
  const std::uint64_t h_pal = splitmix64(seed ^ 0x11A2B3C4D5E6F701ULL);
  const std::uint64_t h_acc = splitmix64(seed ^ 0x22B3C4D5E6F70812ULL);
  const std::uint64_t h_beh = splitmix64(seed ^ 0x33C4D5E6F7081923ULL);

  MascotAppearance app{};
  app.shape = avatar_for_dynamic_name(name, explicit_avatar);

  if (const auto p = parse_mascot_palette(explicit_color); p.has_value()) {
    app.palette = *p;
  } else {
    // 9 studio palettes (indices 1..9) spread deterministically across dynamic specialists.
    app.palette = static_cast<MascotPalette>(1U + (h_pal % 9U));
  }

  if (const auto a = parse_mascot_accessory(explicit_accessory); a.has_value()) {
    app.accessory = *a;
  } else {
    // Weighted toward distinct studio accessories while keeping ~20% clean silhouettes.
    constexpr std::array<MascotAccessory, 9U> kDynamicAccessories{
        MascotAccessory::none,
        MascotAccessory::none,
        MascotAccessory::glasses,
        MascotAccessory::visor,
        MascotAccessory::halo,
        MascotAccessory::antenna,
        MascotAccessory::crown,
        MascotAccessory::star_pin,
        MascotAccessory::sprout,
    };
    app.accessory = kDynamicAccessories[static_cast<std::size_t>(h_acc % kDynamicAccessories.size())];
  }

  if (const auto b = parse_mascot_behavior(explicit_behavior); b.has_value()) {
    app.behavior = *b;
  } else {
    app.behavior = static_cast<MascotBehavior>(h_beh % kMascotBehaviorCount);
  }
  return app;
}

}  // namespace orangutan::vkui
