-- Personal Agent host executable (built by default) plus opt-in channel hosts.
local root = os.projectdir()

target("orangutan")
    set_kind("binary")
    set_group("oran-apps")
    set_default(true)
    add_includedirs(path.join(root, "include"))
    add_files(path.join(root, "apps/personal/*.cpp"))
    add_deps("oran-bootstrap")
    add_packages("nlohmann_json")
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
local vk_pch = path.join(vk_root, "_pch.hpp")

local function add_pkgconfig_or_fallback(target, find_package, pc_names, fallback_inc, fallback_link, public_inc)
    for _, pc_name in ipairs(pc_names) do
        local info = find_package("pkgconfig::" .. pc_name)
        if info then
            if info.sysincludedirs then
                target:add("sysincludedirs", info.sysincludedirs, { public = public_inc or false })
            end
            if info.includedirs then
                target:add("sysincludedirs", info.includedirs, { public = public_inc or false })
            end
            if info.linkdirs then
                target:add("linkdirs", info.linkdirs, { public = true })
            end
            if info.links then
                target:add("syslinks", info.links, { public = true })
            end
            return
        end
    end
    if fallback_inc then
        target:add("sysincludedirs", fallback_inc, { public = public_inc or false })
    end
    if fallback_link then
        target:add("syslinks", fallback_link, { public = true })
    end
end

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
        path.join(vk_root, "doc/*.cpp"),
        path.join(vk_root, "model/companion.cpp"),
        path.join(vk_root, "model/parallel_run_ops.cpp"),
        path.join(vk_root, "model/prefs.cpp"),
        path.join(vk_root, "model/settings_registry.cpp")
    )
    remove_files(path.join(vk_root, "doc/markdown_render*.cpp"))
    add_packages("nlohmann_json")
    set_pcxxheader(vk_pch)
target_end()

target("desktop-vk-ui")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_deps("desktop-vk-core")
    on_load(function (target)
        import("lib.detect.find_package")
        add_pkgconfig_or_fallback(target, find_package, { "freetype2" }, "/usr/include/freetype2", "freetype")
        add_pkgconfig_or_fallback(target, find_package, { "harfbuzz" }, "/usr/include/harfbuzz", "harfbuzz")
        add_pkgconfig_or_fallback(target, find_package, { "fontconfig" }, nil, "fontconfig")
        add_pkgconfig_or_fallback(target, find_package, { "libpng16", "libpng" }, "/usr/include/libpng16", "png16")
        target:add("syslinks", "dl", { public = true })
    end)
    add_cxxflags("--embed-dir=" .. path.join(vk_root, "fonts"), { force = true })
    add_files(
        path.join(vk_root, "gfx/*.cpp"),
        path.join(vk_root, "text/*.cpp"),
        path.join(vk_root, "ui/*.cpp"),
        path.join(vk_root, "doc/markdown_render*.cpp")
    )
    remove_files(
        path.join(vk_root, "text/text_shaping.cpp"),
        path.join(vk_root, "ui/stream_reveal.cpp"),
        path.join(vk_root, "ui/text_editor.cpp")
    )
    set_pcxxheader(vk_pch)
target_end()

target("desktop-vk-model")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_includedirs(path.join(root, "include"), path.join(root, "apps/personal"))
    add_deps("desktop-vk-core", "oran-bootstrap")
    add_packages("nlohmann_json")
    add_files(
        path.join(vk_root, "model/*.cpp"),
        path.join(root, "apps/personal/local_provider.cpp"),
        path.join(root, "apps/personal/reminders.cpp")
    )
    remove_files(
        path.join(vk_root, "model/companion.cpp"),
        path.join(vk_root, "model/parallel_run_ops.cpp"),
        path.join(vk_root, "model/prefs.cpp"),
        path.join(vk_root, "model/settings_registry.cpp")
    )
    set_pcxxheader(path.join(root, "include/oran/_pch.hpp"))
target_end()

target("desktop-vk-view")
    set_kind("static")
    set_group("oran-apps")
    set_default(false)
    add_deps("desktop-vk-ui", "desktop-vk-model")
    add_files(path.join(vk_root, "view/*.cpp"))
    set_pcxxheader(vk_pch)
target_end()

target("orangutan-desktop")
    set_kind("binary")
    set_group("oran-apps")
    set_default(false)
    add_deps("desktop-vk-view", "desktop-vk-model")
    add_files(path.join(vk_root, "app/*.cpp"))
    on_load(function (target)
        import("lib.detect.find_package")
        add_pkgconfig_or_fallback(target, find_package, { "sdl3" }, nil, "SDL3")
    end)
    set_pcxxheader(vk_pch)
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
