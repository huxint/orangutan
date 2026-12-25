-- Shared project policy. Package builds only inherit compiler discovery.

rule("oran.build")
    on_load(function (target)
        -- GCC requires explicit reflection support for core enum wire names.
        target:add("cxxflags",
            "-freflection",
            "-fdiagnostics-color=always",
            "-fdiagnostics-show-template-tree",
            "-pipe",
            "-fno-plt",
            "-fno-common",
            "-fmacro-prefix-map=" .. os.projectdir() .. "=.",
            { force = true }
        )

        -- Xmake's build.optimization.lto policy emits serial `-flto` on GCC; drive
        -- GCC parallel LTO partitions directly via `-flto=auto` in release builds.
        target:set("policy", "build.optimization.lto", false)
        if has_config("lto") and is_mode("release") then
            target:add("cflags", "-flto=auto", { force = true })
            target:add("cxxflags", "-flto=auto", { force = true })
            target:add("ldflags", "-flto=auto", { force = true })
            target:add("shflags", "-flto=auto", { force = true })
        end
        local sanitizers = has_config("sanitizers") and is_mode("debug")
        target:set("policy", "build.sanitizer.address", sanitizers)
        target:set("policy", "build.sanitizer.undefined", sanitizers)
        if sanitizers then
            target:add("cxxflags", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all", { force = true })
        end

        if has_config("hardened") then
            target:add("cxxflags",
                "-D_FORTIFY_SOURCE=3",
                "-fstack-protector-strong",
                "-fcf-protection",
                "-fstack-clash-protection",
                { force = true }
            )
        end
        if has_config("analyze") then
            -- docs/BUILD_SYSTEM.md and docs/rules/critical-rules.md#C18 own the analyzer option.
            target:add("cxxflags",
                "-fanalyzer",
                "-Werror=analyzer-null-dereference",
                "-Werror=analyzer-use-after-free",
                "-Werror=analyzer-double-free",
                "-Werror=analyzer-malloc-leak",
                "-Werror=analyzer-tainted-allocation-size",
                "-Werror=analyzer-tainted-array-index",
                "-Werror=analyzer-out-of-bounds",
                "-Werror=analyzer-write-to-string-literal",
                "-Werror=analyzer-fd-leak",
                "-Werror=analyzer-fd-use-without-check",
                { force = true }
            )
        end
    end)

    after_config(function (target)
        -- Mirror compile-time optimization flags on GCC LTO final link invocations.
        if has_config("lto") and is_mode("release") then
            local optimize = target:get("optimize")
            if optimize then
                import("core.tool.compiler")
                local opt_flags = compiler.map_flags("cxx", "optimize", optimize)
                target:add("ldflags", opt_flags)
                target:add("shflags", opt_flags)
            end
        end
    end)
rule_end()
