target("ya-foundation-core")
    set_kind(ya_target_kind())
    ya_std_module("YA_CORE_API")
    add_includedirs("./0_include", { public = true })
    add_files("**.cpp")
    -- One interface, two models, exactly one implementation compiled: the pool
    -- (Async/TaskQueue.Multithreaded) or the executor the frame drives
    -- (Async/TaskQueue.SingleThreaded). Which one is a build decision, so the header stays free of
    -- thread primitives and no caller sees a difference.
    if ya_has_multithreading() then
        remove_files("Async/TaskQueue.SingleThreaded.cpp")
    else
        remove_files("Async/TaskQueue.Multithreaded.cpp")
    end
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
        -- Tests assert only what the compiled model promises; naming it here keeps them off a
        -- runtime branch while still telling a Noop build that it has no frames to show.
        add_defines("YA_STACKTRACE_MODEL_" .. stacktrace:upper(), { public = true })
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
