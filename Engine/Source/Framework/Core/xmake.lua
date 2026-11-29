target("ya-foundation-core")
    set_kind(ya_target_kind())
    ya_std_module("YA_CORE_API")
    -- Export contract (default hidden, explicit export): compile this shared
    -- module's own TUs with hidden default visibility, so only declarations
    -- carrying YA_CORE_API (resolved to YA_API_EXPORT) stay in the export
    -- table. A consumer that references an unannotated Core symbol fails to
    -- link with "undefined symbol", which points at the declaration that needs
    -- the macro. Applied on the compile-flag axis rather than set_symbols()
    -- because xmake's "symbols" axis is shared with debug info (-g): setting it
    -- to "hidden" would also drop -g in debug builds.
    add_cxflags("-fvisibility=hidden")
    add_cxxflags("-fvisibility-inlines-hidden")
    add_includedirs("./0_include", { public = true })
    add_files("**.cpp")
    -- StackTrace: one interface (Core/StackTrace.h), four models, exactly one compiled. Which one is a build
    -- decision, so no caller sees a difference and nothing branches at runtime.
    local stacktrace = ya_stacktrace_model()
    for _, model in ipairs({"std", "boost", "execinfo", "noop"}) do
        if model ~= stacktrace then
            remove_files("StackTrace." .. model:sub(1, 1):upper() .. model:sub(2) .. ".cpp")
        end
    end
    if stacktrace == "boost" then
        add_packages("boost")
    end
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_deps("utility.cc", "log.cc", "reflects-core", { public = true })
    add_packages("asio", "cxxopts", "glm", "nlohmann_json", { public = true })
    add_packages("libsdl3")
    if is_plat("windows") then
        -- GetProcessMemoryInfo (Core/Os/OsMemory.cpp). Modern SDKs export it
        -- from kernel32, older ones only from psapi; linking both is harmless.
        add_syslinks("psapi")
    end
