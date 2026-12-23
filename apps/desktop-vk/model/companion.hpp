#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "ui/theme.hpp"

namespace orangutan::vkui {

/// Procedural 2D SDF vector mascot silhouette variants (0..7).
enum class CompanionId : std::uint8_t {
  oran = 0,  ///< Rounded buddy ("sprout")
  scout,     ///< Alert fox ("fox")
  moss,      ///< Fluffy cloud puff ("cloud")
  fern,      ///< Specular water droplet ("droplet")
  pebble,    ///< Sculpted shield guardian ("shield")
  pip,       ///< Bouncy squircle ("spark")
  owl,       ///< Wise feathered owl ("owl")
  star,      ///< Plush rounded star ("star")
};

inline constexpr std::size_t kMascotShapeCount = 8U;

/// Studio color palette overriding a silhouette's base tint (0 = silhouette default).
enum class MascotPalette : std::uint8_t {
  auto_default = 0,
  tangerine,
  amber,
  emerald,
  sky,
  coral,
  violet,
  teal,
  rose,
  slate,
};

inline constexpr std::size_t kMascotPaletteCount = 10U;

/// Analytical SDF headgear / accessory layered onto any mascot silhouette.
enum class MascotAccessory : std::uint8_t {
  none = 0,
  sprout,
  glasses,
  visor,
  halo,
  antenna,
  crown,
  star_pin,
};

inline constexpr std::size_t kMascotAccessoryCount = 8U;

/// Distinct motion personality driving breathing, blinking, glances, tilts, and hops.
enum class MascotBehavior : std::uint8_t {
  balanced = 0,
  curious,
  energetic,
  calm,
  alert,
  playful,
};

inline constexpr std::size_t kMascotBehaviorCount = 6U;

/// Combinatorial identity for any personal or dynamic specialist mascot.
struct MascotAppearance {
  CompanionId shape{CompanionId::oran};
  MascotPalette palette{MascotPalette::auto_default};
  MascotAccessory accessory{MascotAccessory::sprout};
  MascotBehavior behavior{MascotBehavior::balanced};

  [[nodiscard]] constexpr bool operator==(const MascotAppearance&) const noexcept = default;

  [[nodiscard]] static constexpr MascotAppearance lead_default() noexcept {
    return MascotAppearance{
        .shape = CompanionId::oran,
        .palette = MascotPalette::tangerine,
        .accessory = MascotAccessory::sprout,
        .behavior = MascotBehavior::balanced,
    };
  }

  [[nodiscard]] static constexpr MascotAppearance from_legacy(CompanionId id) noexcept {
    return MascotAppearance{
        .shape = id,
        .palette = MascotPalette::auto_default,
        .accessory = (id == CompanionId::oran) ? MascotAccessory::sprout : MascotAccessory::none,
        .behavior = MascotBehavior::balanced,
    };
  }
};

/// Expressive animation mood for a vector mascot avatar.
enum class CompanionMood : std::uint8_t {
  idle = 0,
  thinking,
  working,
  guarding,
  celebrating,
};

/// Metadata and visual accent identity for each procedural mascot silhouette.
struct CompanionProfile {
  CompanionId id;
  std::string_view key;
  std::string_view avatar_key;
  std::string_view name;
  std::string_view nickname;
  std::string_view role_title;
  std::string_view task_focus;
  std::string_view greeting;
  Color accent;
  Color soft;
};

[[nodiscard]] const CompanionProfile& companion_profile(CompanionId id) noexcept;

/// Parse either semantic avatar keys ("sprout"|"fox"|"cloud"|"droplet"|"shield"|"spark"|"owl"|"star")
/// or legacy companion keys ("oran"|"scout"|"moss"|"fern"|"pebble"|"pip").
[[nodiscard]] std::optional<CompanionId> parse_avatar_style(std::string_view key) noexcept;
[[nodiscard]] std::string_view avatar_style_key(CompanionId id) noexcept;
[[nodiscard]] std::string_view avatar_style_label(CompanionId id) noexcept;

[[nodiscard]] std::optional<MascotPalette> parse_mascot_palette(std::string_view key) noexcept;
[[nodiscard]] std::string_view mascot_palette_key(MascotPalette palette) noexcept;
[[nodiscard]] std::string_view mascot_palette_label(MascotPalette palette) noexcept;
[[nodiscard]] Color mascot_palette_accent(MascotPalette palette, CompanionId fallback_shape) noexcept;

[[nodiscard]] std::optional<MascotAccessory> parse_mascot_accessory(std::string_view key) noexcept;
[[nodiscard]] std::string_view mascot_accessory_key(MascotAccessory accessory) noexcept;
[[nodiscard]] std::string_view mascot_accessory_label(MascotAccessory accessory) noexcept;

[[nodiscard]] std::optional<MascotBehavior> parse_mascot_behavior(std::string_view key) noexcept;
[[nodiscard]] std::string_view mascot_behavior_key(MascotBehavior behavior) noexcept;
[[nodiscard]] std::string_view mascot_behavior_label(MascotBehavior behavior) noexcept;

/// Canonical serialization (`"shape:palette:accessory:behavior"`) for SQLite/JSON persistence.
[[nodiscard]] std::string format_appearance_spec(const MascotAppearance& app);
[[nodiscard]] MascotAppearance parse_appearance_spec(std::string_view spec,
                                                     MascotAppearance fallback = MascotAppearance::lead_default()) noexcept;

/// Effective display accent for a combinatorial mascot appearance.
[[nodiscard]] Color appearance_accent(const MascotAppearance& app) noexcept;

/// Resolve a dynamic specialist's visual avatar silhouette.
[[nodiscard]] CompanionId avatar_for_dynamic_name(std::string_view name, std::string_view explicit_avatar = {}) noexcept;

/// Resolve a full combinatorial appearance + behavior for a dynamic specialist:
/// honors every explicit lead-chosen trait, and deterministically hashes omitted traits
/// across shapes, palettes, accessories, and motion personalities so teams look vividly distinct.
[[nodiscard]] MascotAppearance appearance_for_dynamic_name(std::string_view name,
                                                           std::string_view explicit_avatar = {},
                                                           std::string_view explicit_color = {},
                                                           std::string_view explicit_accessory = {},
                                                           std::string_view explicit_behavior = {}) noexcept;

}  // namespace orangutan::vkui
