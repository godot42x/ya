-- Shader manifest: every shader source belongs to exactly one consumption
-- group. The engine profile generates all groups; the gui profile generates
-- only shader-common (limits/layout shared by every profile) and shader-gui
-- (Sprite2D), so no 3D shader is compiled, generated or packaged for GUI.
--   common    Slang/Common/**                         -> Generated/0_include/Common + Generated/meta/Common
--   gui       Sprite2DScreen/World/Line.slang          -> Generated/0_include + Generated/meta
--   render3d  remaining Slang/**                      -> Generated/0_include + Generated/meta
--
-- Generated/ separates what humans read from what only the generator reads:
--   0_include/, 0_include/Common/   C++ headers (.slang.h, .material.h)
--   meta/, meta/Common/         reflection JSON and the generation record (machine only)
-- Headers keep the flat dot-stem name (DeferredRender.GBufferPass_PBR.slang.h)
-- and are NOT mirrored under the source directory: mirroring would give
-- Common.Limits.slang.h two spellings and break the RHI include isolation.
-- The build passes --meta-dir so nothing machine-readable lands under an
-- include root, and slangc's throwaway .spv goes to a temp dir, never here.
--
-- Slang is the only shader language of the engine: the GLSL/shaderc backend was
-- retired, so there is no second source axis and no glsl_gen_header step.
local SHADER_MANIFEST = {
    common = {
        slang = { "Engine/Shader/Slang/Common/" },
    },
    gui = {
        slang = {
            "Engine/Shader/Slang/Sprite2DScreen.slang",
            "Engine/Shader/Slang/Sprite2DWorld.slang",
            "Engine/Shader/Slang/Sprite2DLine.slang",
        },
    },
    render3d = {
        -- Everything that is not claimed by another group.
        slang = { "Engine/Shader/Slang/" },
    },
}

local SHADER_GROUPS_ORDER = { "common", "gui", "render3d" }

local function _profile_groups(profile)
    if profile == "gui" then
        return { "common", "gui" }
    end
    return SHADER_GROUPS_ORDER
end

local function _collect_group_files(group)
    local slangFiles = {}
    for _, pat in ipairs(SHADER_MANIFEST[group].slang) do
        table.join2(slangFiles, os.files(pat .. "**.slang"))
    end
    table.sort(slangFiles)
    return slangFiles
end

-- render3d is the catch-all group: it claims every file not owned by
-- common/gui.
local function _collect_render3d_files()
    local owned = {}
    for _, group in ipairs({ "common", "gui" }) do
        for _, f in ipairs(_collect_group_files(group)) do
            owned[f] = true
        end
    end
    local slangFiles = {}
    for _, f in ipairs(os.files("Engine/Shader/Slang/**.slang")) do
        if not owned[f] then
            table.insert(slangFiles, f)
        end
    end
    table.sort(slangFiles)
    return slangFiles
end

local function _collect_groups_files(groups)
    local slangFiles = {}
    for _, group in ipairs(groups) do
        local files
        if group == "render3d" then
            files = _collect_render3d_files()
        else
            files = _collect_group_files(group)
        end
        table.join2(slangFiles, files)
    end
    table.sort(slangFiles)
    return slangFiles
end

local function _shader_codegen_inputs(groups)
    local files = {
        "Engine/Shader/slang_gen_header.py",
        "Engine/Shader/shader_config.py",
        -- The indexed-texture profile table: the generated Slang molecules and
        -- the generated C++ table both spell it out, so editing the generator or
        -- its config has to re-run the bake exactly like a shader source edit.
        "Engine/Shader/indexed_texture_gen.py",
        "Engine/Shader/IndexedTextureProfiles.json",
        "pyproject.toml",
        "uv.lock",
    }
    table.join2(files, _collect_groups_files(groups))
    table.sort(files)
    return files
end

local function _make_shader_codegen_runner(run_command, uv)
    if not uv then
        -- xmake 3 has no global raise(); a plain error() is the localized form.
        error("uv not found for shader codegen; install uv and run ./ya setup")
    end
    return function(script, args)
        local uvArgs = {
            "run", "--frozen", "--offline", "--no-python-downloads",
            "--project", ".", "python", script,
        }
        table.join2(uvArgs, args)
        run_command(uv.program, uvArgs)
    end
end

local function _run_shader_codegen(run_script, groups)
    local now    = os.mclock()

    do
        run_script("Engine/Shader/shader_config.py", {
            "--config", "Engine/Config/Engine.jsonc",
            "--slang-output", "Engine/Shader/Slang/Common/Limits.slang",
        })
    end

    -- The indexed-texture profiles: one table that the generated Slang
    -- molecules and the generated C++ table both spell out. It runs in the same
    -- bake as the other generators so a profile edit cannot leave one side
    -- stale; `./ya lint --only indexed-texture-cache` catches a hand edit.
    run_script("Engine/Shader/indexed_texture_gen.py", {})

    for _, group in ipairs(groups) do
        local slangFiles
        if group == "render3d" then
            slangFiles = _collect_render3d_files()
        else
            slangFiles = _collect_group_files(group)
        end

        -- Headers (human-readable) and meta (generator-only JSON/stamps) go to
        -- separate roots. The common group keeps its own sub-root in both so the
        -- RHI target exposes only Generated/0_include/Common, never the whole
        -- Generated tree.
        local slangHeaderOut, slangMetaOut
        if group == "common" then
            slangHeaderOut = "Engine/Shader/Slang/Generated/0_include/Common"
            slangMetaOut   = "Engine/Shader/Slang/Generated/meta/Common"
        else
            slangHeaderOut = "Engine/Shader/Slang/Generated/0_include"
            slangMetaOut   = "Engine/Shader/Slang/Generated/meta"
        end

        if #slangFiles > 0 then
            local args = {
                "--output-dir", slangHeaderOut,
                "--meta-dir", slangMetaOut,
                "--include-dir", "Engine/Shader/Slang",
                "--slang-root", "Engine/Shader/Slang",
                "--record-files", path.join(slangMetaOut, group .. ".files"),
                "--record-outputs", path.join(slangMetaOut, group .. ".outputs"),
            }
            for _, f in ipairs(slangFiles) do
                table.insert(args, f)
            end
            run_script("Engine/Shader/slang_gen_header.py", args)
        end
    end

    local cost = os.mclock() - now
    print("ya-shader cost: ", cost, "ms")
end

rule("ya.shader.codegen")
do
    on_prepare(function(target)
        import("core.project.depend")
        import("lib.detect.find_tool")
        import("utils.progress")

        local uv = find_tool("uv")
        local python = find_tool("python3") or find_tool("python")
        local runScript = _make_shader_codegen_runner(os.vrunv, uv, python)
        local profile = get_config("ya_profile") or "engine"
        local groups  = _profile_groups(profile)

        -- Run on every prepare. The generator skips files whose outputs are
        -- current, so the steady-state cost is one process start; a dependfile
        -- that only lists the sources it saw last time cannot be trusted to
        -- notice a deleted or stale header (it missed exactly that once).
        progress.show(0, "${color.build.object}generating.shader %s", target:name())
        _run_shader_codegen(runScript, groups)
    end)
end

task("ya-shader")
do
    set_menu {
    }

    on_run(function()
        import("lib.detect.find_tool")

        local uv = find_tool("uv")
        local python = find_tool("python3") or find_tool("python")
        local runScript = _make_shader_codegen_runner(os.execv, uv, python)
        local profile = get_config("ya_profile") or "engine"
        _run_shader_codegen(runScript, _profile_groups(profile))
    end)
end
