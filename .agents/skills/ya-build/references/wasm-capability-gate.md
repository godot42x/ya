# Wasm capability gate

A translation unit that compiles for wasm today and stops compiling tomorrow is the defect shape this
gate exists for. It is measured, not asserted: the number is in the repository, and nothing moves it
quietly.

## What it measures

`Engine/Test/Integration/wasm/compile_probe.py --gate` compiles the wasm closure of seven CPU modules with
em++ and compares the result with a checked-in baseline. The unit is the **target**:

- membership and flags come from the same `compile_commands.json` entry. xmake writes one command per
  target, the `-o build/.objs/<target>/...` path names it, and a unity target lists its sources inside
  the generated unity file. A module's code is therefore measured with the flags of the target that
  builds it — not with one sample target's flags borrowed for the whole directory.
- a TU that no swept target owns is not counted at all, neither as a pass nor as a known failure. That
  is what makes the capability modules below possible: they have their own include roots and their own
  capability predicates, so compiling them with the runtime's flags measures the probe, not the
  platform (that mistake reported `Resource/Import/**` and `Resource/Ktx/**` as wasm regressions).

Removed before em++ runs:

| removed | why |
| --- | --- |
| `-I` roots matching `vulkan`, `spirv-cross`, `asio`, `glad`, `ktx`, `/Backend/Vulkan/`, `/Backend/OpenGL/` | host toolchain or host-only capability: the Vulkan SDK, VMA and vulkan-headers; the SPIR-V translator; asio's socket layer; desktop GL; libktx; the two host backends |
| `-DHAVE_VULKAN_BACKEND`, `-DHAVE_OPENGL_BACKEND` | verdicts about the platform, not feature requests |

Held out as targets (`HELD_OUT_TARGETS`, recorded in the baseline so the list is reviewed with it):

| target | why a wasm build does not compile it |
| --- | --- |
| `ya-rhi-vulkan` | host Vulkan backend: no Vulkan SDK and no GPU backend in a wasm build |
| `ya-rhi-gl` | host desktop-GL backend (glad); a web build gets a GLES3 tier instead |
| `ya-resource-import` | authoring importers (assimp/tinygltf); a shipped product ships baked assets |
| `ya-resource-ktx` | load-time KTX2/Basis transcoder (libktx); the offline asset path replaces it |

`--list-targets` prints the plan (swept rows with TU counts, then what is held out); `--include-held-out`
measures a capability target under its own flags as a separate row. Gate mode has no row for it, because
the baseline is the wasm closure.

Backend-common targets stay in: `ya-rhi-backend-common` (`Texture.cpp`, `STB.cpp`,
`FrameBufferCompat.cpp`, `TextureLibrary.cpp`) and `ya-rhi-backends` (the FrameBuffer/Swapchain/Render
dispatchers, guarded by `HAVE_*_BACKEND`) are what a wasm build compiles. `Texture.cpp` pulled
`<vulkan/vulkan.h>` for a `uint64_t` alias; that is exactly the shape this gate watches.

## The database must also be current

A database is a snapshot of one *configure*, and a configure can move after the snapshot. When
`xmake.lua` starts emitting a define that consumers need, a database generated before it makes every
consumer fail to compile, and the gate reports that as N broken translation units: a false claim about
the code, in the exact shape of the defect the gate exists to catch. It happened: `bb44eaa48` added the
`ya_multithreading` option and `YA_ENABLE_MULTITHREADING`, and the gate went from green to
`ya-rhi: 16 -> 15`, `ya-ecs-systems: 8 -> 7`, `ya-resource-runtime: 14 -> 9` until the database was
regenerated.

So a stale database is refused, not measured, and the refusal names the define and the one command that
fixes it:

    wasm gate RED: refusing to measure a stale compile database
      compile_commands.json is stale (missing -DYA_ENABLE_MULTITHREADING from ya_multithreading); run:
      xmake project -k compile_commands

Two checks decide "stale", because they catch different failures:

| check | what it catches |
| --- | --- |
| `REQUIRED_DEFINES` missing from every command | the database predates an option that adds a define the code needs (the case above) |
| the database is older than any build input | any configure decision that moved after the snapshot, including ones with no canary |

The second check used to look at the root driver scripts only (`xmake.lua`, `xmake/**.lua`). A module's
own `Engine/Source/Framework/Core/xmake.lua` decides that target's sources and was invisible to it, so a
database generated before a `add_files` edit still looked current and the sweep measured the target as it
used to be — the gate lying in the other direction. The inputs are now every build script (root drivers,
per-module `xmake.lua`, `*.xmake.lua`) plus the configure record `.xmake/<plat>/<arch>/xmake.conf` (a
`xmake f -m debug` changes every command without touching a script). The walk prunes the asset submodules
and costs 29 ms for 76 files.

`--refresh` regenerates the database only when that decision says stale, and then measures it;
`./ya ci --group gates` passes it, because a one-command fix should not need a human to read a refusal.
On an unchanged tree the cell therefore runs no xmake at all; it pays the configure exactly when a build
input moved, which is the only case where measuring the old database would be a lie. When it does refresh,
it prints the input that moved and the time xmake took, so a slow landing has a number instead of a hang.
Without `--refresh` the refusal is exit code 2 and nothing downstream runs.

What the mtime rule cannot see: a database produced from a *different tree* whose build scripts carry
older timestamps (a branch switch that only rewrites sources). It answers "did a build input move after
the database", not "does this database describe this checkout". A landing that switches branches runs
`./ya cfg`, which regenerates it.

The baseline records which configure it belongs to: `config.defines` holds the canary values
(`YA_ENABLE_MULTITHREADING: ["1"]` today). A run whose canaries differ is refused as "baseline was
recorded under a different configure" instead of compared -- single-threaded and multi-threaded builds
compile different translation units, so the recorded counts describe only one of them. Every define
would be too broad a fingerprint: each module mirrors its own `YA_*_API` macro into its targets, so
adding a target would read as a configure change.

## The database must be a host build

A compile database records one configure, and the gate now refuses to measure the wrong one. The database
says which configure it is in three places the probe reads: xmake's object path
`.objs/<target>/<plat>/<arch>/<mode>/`, clang's `-target` triple, and the compiler name (`em++`/`emcc`).
If any of them says wasm, or the platforms are not a known host set, `--gate` and `--update-baseline`
stop before sweeping:

    wasm gate RED: refusing to measure this database
      the compile database is not from a host configure: compile_commands.json
        configure: wasm/wasm32/release
        a wasm configure legitimately omits host-only targets -- RHI/Shader/* (the SPIR-V front
        end) is not compiled there -- so measuring it would report that absence as "the measured
        set shrank", and --update-baseline would write wasm numbers into the baseline every host
        run is compared against.
        regenerate the host database, then re-run:
          xmake f -c -p macosx -a arm64 -y && xmake project -k compile_commands    (or ./ya cfg)
        the baseline is not touched by this run; never run --update-baseline against this database.

Why this is a guard and not a nicety: a worktree left on the wasm configure -- which every wasm
checkpoint does by construction -- used to produce exactly the red that the *old* footer invited people
to clear with `--update-baseline`. That update would have written wasm numbers into the file every later
host run is compared against, and the gate would then quietly approve real regressions. The failure had
no honest remedy in that direction; refusing the database is the only correct answer.

The configure is also printed on every run -- `database macosx/arm64/release` in the summary, and a
`# database ...` header in `--list-targets` -- so a green run still says which configure it measured.

To see the check yourself without leaving a worktree on the wasm configure (needs a machine where the
wasm configure resolves its packages):

```bash
xmake f -p wasm -a wasm32 -y && xmake project -k compile_commands
cp compile_commands.json /tmp/wasm-db.json                 # a wasm-shaped database, saved aside
xmake f -c -p macosx -a arm64 -y && xmake project -k compile_commands   # back to host
uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --gate --database /tmp/wasm-db.json
# -> wasm gate RED: refusing to measure this database   (configure: wasm/wasm32/release)
```

The reproduction used in the commit did the same thing from the host database itself (rewrite
`.objs/.../macosx/arm64/` to `wasm/wasm32/`, the `-target` triple to `wasm32-unknown-emscripten`, the
compiler to `em++`, drop the two `RHI/Shader/` entries), which is what a wasm configure produces for this
sweep; `--database` is what makes that testable without reconfiguring the worktree.

## Numbers (baseline 2026-10-27, emscripten 6.0.13)

| module | TUs | compile | targets |
| --- | --- | --- | --- |
| Core | 58 | 58 | ya-foundation-core |
| RHI | 26 | 25 | ya-rhi, ya-rhi-backend-common, ya-rhi-backends |
| ECS | 14 | 14 | ya-ecs-core, ya-ecs-systems, ya-component-linkage |
| Resource | 21 | 21 | ya-resource-core, ya-resource-runtime, ya-resource-loader |
| Scene | 19 | 19 | ya-scene-* (six targets) |
| Hierarchy | 1 | 1 | ya-hierarchy |
| App | 11 | 11 | ya-app-kernel, ya-app-control, ya-module-manager |
| **total** | **150** | **149** | 20 targets |

The one recorded failure is a capability this line already splits, so it sits in the baseline with its
error text and a new failure anywhere else stays distinguishable: `RHI/Shader/ShaderReflection.cpp`
(spirv-cross, host shader reflection). The others left the closure as the line did its work —
`AssetTextureHelpers.cpp` when the ktx split moved libktx behind runtime 的接口层, and
`RHI/Shader.cpp` when the manifest precompile driver moved out of the RHI into the shader tooling, so
that TU is back in the wasm closure without the host SPIR-V front end. Each departure is a baseline row
moving (12/12 with a known failure -> 13/13 with none, 15 with two -> 16 with one), which is what the
diff of the landing shows.

## Where it runs and what it costs

`./ya ci --group gates` runs it (`CI_CELLS["gates"]` in `Script/ya_cli/commands.py`), so a landing
pays it without deciding to.

Run it by hand with the repository python (`uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --gate`):
`em++` is itself a python program, and under Xcode's 3.9 it dies with a traceback. The probe reports that
as "cannot determine the toolchain version" and refuses to certify, rather than comparing counts against a
toolchain name it could not read.

| | time |
| --- | --- |
| warm, unchanged tree | **3.9 s** wall (the compile sweep is 0.1 s of it and comes from cache; the rest is the thread audit, which has no cache of its own — that is task-12, not the database) |
| one Engine `.cpp` touched | **7.1 s** (that TU recompiles; the database is not refreshed) |
| one build script touched (the database is regenerated) | **7.8 s** total: the staleness decision, 3.1 s of `xmake project -k compile_commands`, then the gate |
| the staleness decision itself | 76 build inputs, **29 ms** |
| cold cache, 150 TUs, `--jobs 8` | 90 s |
| a define every TU carries, e.g. the threading switch's `YA_ENABLE_MULTITHREADING` | all TUs recompile (271 s under load): flags are the cache key, so a global define change is a full rebuild by design |
| `./ya ci --group gates` end to end | the gate plus the other gates, ~10 s when the database is current |

The warm/edit/build-script numbers were taken at load 3-6 on a 10-core machine shared with other lanes,
with the load printed before and after (a run at load 6 measured 3.2 / 5.5 / 8.3 s, so the shape holds and
the constant is the audit, not the database). The point they make is the shape: an
unchanged tree does no xmake work, an Engine edit recompiles one TU, and only a build-script edit pays
the configure.

The cache is `build/wasm_probe/cache.json` — per checkout, never committed. Its key is
`(surface, emscripten, target, TU, that target's flags)`, so a new target adds rows instead of
invalidating the tree, and a target whose flags really moved (a package leaving its link line) recompiles
only its own TUs. A passing TU records the dependency list em++ wrote with `-MMD`; only files this
checkout owns are kept, because packages and the emscripten sysroot are pinned by the `-I` path and the
toolchain version already in the key (glm alone pulls several hundred headers per TU). A failing TU
writes no dependency file, so it is pinned to a stamp over the engine's sources and headers and is
retried on any source edit. Every entry also names its own TU and is rejected if it does not: the
depfile writes that path relative to the compile's working directory, so it is normalized before the
engine-local filter — dropping it once made the gate report green on a TU that had just been edited.

## The baseline is a deliberate number

`Engine/Test/Integration/wasm/wasm_baseline.json` carries the date, the emscripten version, the exact
command, the held-out target list, and one row per target with `module`, `translation_units`,
`compiles` and every known failure with its first error. The gate never writes it.

- **Red** when a TU that compiled stops compiling — the message names the target, the module, the
  previous and new count, and the first failing TU with its error — when a target's TU set shrinks,
  when a target appears or disappears, when the held-out set changes, or when the toolchain/surface
  under the baseline changed. Exit code 1.
- **Green** when the numbers hold. An improvement stays green and prints `stale baseline` with the
  regeneration command, so adding a passing TU never blocks a landing; the recorded number still has to
  be refreshed for the file to be worth reading.

To move the number on purpose:

```bash
uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --all-cpu --update-baseline
```

Commit that diff with the change that moved it. Read it as a claim: a new row means a new target joined
the wasm closure, a changed `module`/TU count means sources moved between targets, and a new
`known_failures` entry means someone decided that failure is expected.

## What it cannot see

The flags come from the **host** configure, so the gate measures the source tree against a declared
wasm surface; it does not measure the build graph. Reverting the platform half in `RHI/xmake.lua`
(`has_config("ya_vulkan") and ya_has_vulkan_sdk()` back to `has_config("ya_vulkan")`) leaves this
gate **green** — verified on a scratch commit. The option is still true on the host, so the host flags
do not move, and the wrong verdict only exists at a wasm configure. That half is still
`xmake f -p wasm -a wasm32 -y` plus a build, recorded in
`.agents/plan/opengl-backend/wasm-environment.md`.

What it does catch is the source half of the same class: a host header or a host type reached a TU the
wasm closure compiles. Put the Vulkan include, the glad include, an asio include or a header included
for one typedef back into a swept TU and the gate names the target, the file and the missing header.

## What it cannot catch about itself

A gate is its own only observer, so a bug in its bookkeeping — the cache key, the dependency filter, the
sweep's membership — is reported as **green**, and nothing in the output separates that from "nothing
changed". This is not hypothetical: the first version of the dependency filter kept only files inside the
checkout, and the depfile writes the TU itself as a path relative to the compile's working directory, so
the TU was dropped and the gate printed `wasm gate OK` for a Texture.cpp that had been edited one second
earlier; the verdict came from the cache with the authority of a fresh measurement.

What follows for anyone touching this script: a demonstrated red is not only evidence that detection
works, it is the **positive control for the invalidation path** — and it has to be re-demonstrated on the
code being committed, not remembered from the last time. The three-check drill after any change to the
cache, the filter or the sweep is (a) edit a swept TU and confirm the gate goes red with that TU and its
error, (b) run the same thing with `--no-cache` and confirm the verdict does not change, (c) revert the
edit and confirm green. `--no-cache` bypasses the cache layer entirely, which is why it can always
adjudicate a "that should have been red" disagreement.

## Requirements and failure modes

- emsdk at `EMSDK` or `../emsdk`. `em++` is a python program, so the probe sets `EMSDK_PYTHON` to the
  interpreter running it; Xcode's python3 is 3.9 and emcc refuses to start on it.
- `compile_commands.json` must exist and must match the tree: run `./ya cfg` after a build-file change.
  A missing file fails the gate with that command, and a missing emsdk fails it too — a skipped gate is
  not a gate.
- `SURFACE` is part of the cache key: bump it when the removed roots or defines change, so verdicts
  recorded under the old surface cannot answer for the new one.
- A target only appears in the sweep when its module's `xmake.lua` declares it (`declared_targets`), so
  a target defined outside the module directory is invisible rather than mis-measured.
