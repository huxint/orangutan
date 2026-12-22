-- Personal Agent host executable (built by default) plus opt-in channel hosts.
local root = os.projectdir()

target("orangutan")
    set_kind("binary")
    set_group("oran-apps")
    set_default(true)
    add_includedirs(path.join(root, "include"))
    add_files(path.join(root, "apps/personal/*.cpp"))
    add_deps("oran-bootstrap")
    add_packages("nlohmann_json", "libsodium")
    set_pcxxheader(path.join(root, "include/oran/_pch.hpp"))
target_end()

-- Opt-in pure C++26 + Vulkan native Personal Agent desktop application.
-- Layered static libraries enforce compile-time module boundaries:
--   desktop-vk-core  : pure value models, ASTs, layouts, shaping, preferences (zero GPU/SDL/runtime)
--   desktop-vk-ui    : Vulkan 1.0 renderer, FreeType/HarfBuzz atlas, SDF draw list, widget toolkit
--   desktop-vk-model : agent runtime bridge, workspace scanner, showcase fixtures (zero UI/GPU)
--   desktop-vk-view  : modular screen views, chrome bars, overlays
--   orangutan-desktop: shell orchestrator, SDL3 host loop, CLI entry point
local vk_root = path.join(root, "apps/desktop-vk")

target("desktop-vk-core")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_includedirs(vk_root, { public = true })
    add_includedirs(path.join(root, "include"), { public = false })
    add_files(
        path.join(vk_root, "ui/stream_reveal.cpp"),
        path.join(vk_root, "ui/text_editor.cpp"),
        path.join(vk_root, "text/text_shaping.cpp"),
        path.join(vk_root, "doc/math_ast.cpp"),
        path.join(vk_root, "doc/math_layout.cpp"),
        path.join(vk_root, "doc/mermaid_ast.cpp"),
        path.join(vk_root, "doc/mermaid_layout.cpp"),
        path.join(vk_root, "doc/iui_ast.cpp"),
        path.join(vk_root, "doc/iui_layout.cpp"),
        path.join(vk_root, "doc/markdown_ast.cpp"),
        path.join(vk_root, "doc/markdown_layout.cpp"),
        path.join(vk_root, "model/companion.cpp"),
        path.join(vk_root, "model/parallel_run_ops.cpp"),
        path.join(vk_root, "model/prefs.cpp"),
        path.join(vk_root, "model/settings_registry.cpp")
    )
    add_packages("nlohmann_json")
target_end()

target("desktop-vk-ui")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_deps("desktop-vk-core")
    add_sysincludedirs("/usr/include/freetype2", "/usr/include/harfbuzz", "/usr/include/libpng16")
    add_cxxflags("--embed-dir=" .. path.join(vk_root, "fonts"), { force = true })
    add_files(
        path.join(vk_root, "gfx/vk_renderer.cpp"),
        path.join(vk_root, "text/embedded_fonts.cpp"),
        path.join(vk_root, "text/font_atlas.cpp"),
        path.join(vk_root, "ui/primitives.cpp"),
        path.join(vk_root, "ui/ui_ctx.cpp"),
        path.join(vk_root, "ui/widgets.cpp"),
        path.join(vk_root, "doc/markdown_render.cpp")
    )
    add_syslinks("freetype", "harfbuzz", "fontconfig", "png16", "dl", { public = true })
target_end()

target("desktop-vk-model")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_includedirs(path.join(root, "include"), path.join(root, "apps/personal"))
    add_deps("desktop-vk-core", "oran-bootstrap")
    add_packages("nlohmann_json", "libsodium")
    add_files(
        path.join(vk_root, "model/desktop_store.cpp"),
        path.join(vk_root, "model/agent_bridge.cpp"),
        path.join(vk_root, "model/agent_bridge_workspace.cpp"),
        path.join(vk_root, "model/agent_bridge_showcase.cpp"),
        path.join(root, "apps/personal/local_provider.cpp"),
        path.join(root, "apps/personal/reminders.cpp")
    )
    set_pcxxheader(path.join(root, "include/oran/_pch.hpp"))
target_end()

target("desktop-vk-view")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_deps("desktop-vk-ui")
    add_files(path.join(vk_root, "view/*.cpp"))
target_end()

target("orangutan-desktop")
    set_kind("binary")
    set_group("oran-apps")
    set_default(false)
    add_deps("desktop-vk-view", "desktop-vk-model")
    add_files(path.join(vk_root, "app/*.cpp"))
    add_syslinks("SDL3")
target_end()

target("oran-telegram")
    set_kind("binary")
    set_group("oran-apps")
    set_default(false)
    add_includedirs(path.join(root, "include"))
    add_files(path.join(root, "apps/telegram/*.cpp"))
    add_deps("oran-bootstrap")
    add_packages("nlohmann_json", "cmark", "libsodium")
    set_pcxxheader(path.join(root, "include/oran/_pch.hpp"))
target_end()

target("oran-qq-login")
    set_kind("binary")
    set_group("oran-apps")
    set_default(false)
    add_includedirs(path.join(root, "include"))
    add_files(path.join(root, "apps/qq/main.cpp"), path.join(root, "apps/qq/login.cpp"))
    add_deps("oran-bootstrap")
    add_packages("nlohmann_json", "libsodium", "libqrencode")
    set_pcxxheader(path.join(root, "include/oran/_pch.hpp"))
target_end()
