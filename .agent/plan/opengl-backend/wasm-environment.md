# Building the engine for wasm: the environment recipe

Written 2026-10-24 while running GL-09 spike 1. Everything here was executed on this machine; the
numbers are the ones that came back.

## Toolchain

```bash
uv python install 3.12                                  # emsdk refuses python < 3.10 (system python3 is 3.9.6)
EMSDK_PYTHON=$(uv python find 3.12) ./emsdk install latest
EMSDK_PYTHON=$(uv python find 3.12) ./emsdk activate latest
source ${workspace_root}/../emsdk/emsdk_env.sh           # darwin/arm64; per shell: puts emcc/em++/emar on PATH
```

XMake needs no new machinery for this: `xmake f -p wasm -a wasm32` selects the built-in `emcc`
toolchain, which finds the compiler on PATH (`find_emcc`) and the SDK through `EMSDK` (`find_emsdk`).

## Packages: what a wasm build cannot resolve

| package | why | what the build does |
| --- | --- | --- |
| `vulkansdk` / `vulkan-memory-allocator` | no wasm package, no Vulkan backend | gated behind `ya_has_vulkan_sdk()` |
| `slang` | no wasm build | gated behind `ya_has_slang()`; shaders ship precompiled |
| `asio` | host networking | gated; the platform adapter replaces it |
| `glad` | desktop GL loader | gated; Emscripten declares GLES itself |
| `ktx` | the KTX2 transcoder does not fit a 4 MB mini-game main package | gated; textures are transcoded offline |

## The one package that still needs the network

`libsdl3` depends unconditionally on `egl-headers` and `opengl-headers` in the xrepo definition
(`add_deps`), even though its own `on_install` only uses them when the platform is *not* wasm. Both are
header-only, and `opengl-headers` is a git source, so the first wasm configure clones OpenGL-Registry
(~30 MB) once.

**We let it.** Installed packages live in `~/.xmake/packages/<platform>/<hash>/`, keyed by platform, and
never enter a shipped artifact -- the product is whatever we bundle. A one-time clone is cheaper than
carrying a fork of a package definition in the repository, which drifts from upstream silently: a version
bump fails loudly, but upstream fixes would be lost without anyone noticing.

If the link is unusable, the escape hatches are per-invocation, not in the build files: pre-seed
`--pkg_searchdirs` with the archives from `~/.xmake/cache/packages`, or clone the header package once by
hand. A package's own `add_deps` cannot be gated from our xmake.lua -- only its `add_requires` can -- which
is why a local override was tried and then dropped as the wrong trade.

## Verifying without the package manager

`Script/automation/wasm/compile_probe.py` compiles individual translation units with em++ using the flags
from the host `compile_commands.json`. It answers "does this code compile for wasm" independently of
whether every package has a wasm build, and it is what produced the 128/133 result.

## add_requires vs add_packages: only the first one installs

Measured on xmake 3.0.8 with four throwaway projects, because the distinction decides where a platform
gate has to go:

| project | declaration | result |
| --- | --- | --- |
| A | `add_requires("zlib")` only, no target links it | **resolved and installed at configure**: `checking for xmake-repo::zlib ... zlib` |
| B | `add_packages("zlib")` only, no `add_requires` | nothing happens; build succeeds |
| C | neither | nothing happens (control) |
| D | `add_packages("lz4")`, package not installed and never declared | build succeeds, `lz4` **not** installed -- the name is silently ignored |
| E | `add_requires` gated away by `if false then`, `add_packages` kept | build succeeds, silently ignored |

So `add_requires` is the declaration that costs work: it resolves and installs for the **whole project at
configure time**, whether or not a target links it. `add_packages` is only the link/usage declaration, and
an unresolved name there is ignored rather than reported.

The error we hit earlier -- `error: The packages(vulkansdk) not found, please run xmake repo -u first!` --
is the third case: the require *is* declared, the platform cannot satisfy it, and a target then asks for
it. Gating only `add_packages` would therefore have changed nothing.

Consequence for the gates in this port: every package that must not enter a wasm build has to be gated at
its `add_requires`. The `add_packages` gates alongside them are documentation, not the mechanism.

The same rule explains the `libsdl3` blocker: its `add_deps("cmake", "egl-headers", "opengl-headers")`
is a **package-level** dependency, resolved when the package is installed, so the platform check inside its
`on_install` never gets the chance to skip them.
