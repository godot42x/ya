#!/usr/bin/env python3
"""A renderable image has one name and one creation owner in the engine source.

Contract RENDER-AUTH-02:

1. The resource type is ImageResource. The parallel wrapper RenderTexture -- a
   struct that forwarded every getter to the resource it also owned -- is
   deleted. Keeping the name available is how it comes back: the next reader
   looking for "the texture of a render target" finds an old mention, rebuilds
   the wrapper, and every reason the contract gives for the deletion is
   silently undone.
2. Texture is a sampling view, so it must not create storage. Before the
   contract was closed it carried fromMemory/fromData/createCubeMap* factories
   that called the resource factory directly -- a second creation path next to
   createImageResource. Those names are banned so the factories cannot quietly
   come back.
3. Storage creation itself is createImage() inside createImageResource(). Any other call site is either a backend factory that
   implements the RHI interface (allowed, listed) or a path that bypasses the
   single creation owner (red).

The self-test builds a scratch tree and asserts both halves of every rule: a
clean tree stays green, and each forbidden shape is reported. A checker that
cannot go red would happily pass a tree that still carries what it exists to
keep deleted, so the red half is asserted here rather than remembered.

Run from anywhere. Exit code 1 when anything remains.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT
SOURCE_ROOT = Path("Engine/Source")

#: 1. The deleted parallel wrapper type.
WRAPPER_NEEDLE = "RenderTexture"

#: 2. Storage-creating factories on the sampling view. createCubeMap also
#:    matches createCubeMapFromMemory, which is intended: both are gone.
VIEW_CREATION_NEEDLES = (
    "Texture::fromMemory",
    "Texture::fromData",
    "Texture::createCubeMap",
    "Texture::createSolidCubeMap",
)

#: 3. The only call that may allocate image storage.
CREATE_IMAGE_NEEDLE = "createImage("

#: 3a. Where that call is the single creation owner: the RHI interface itself,
#: its implementation of ImageResource, and the two backend factories that
#: implement the interface (including their low-level VkImage helper).
STORAGE_AUTHORITY: tuple[str, ...] = (
    "Framework/RHI/0_include/RHI/Core/RenderResourceFactory.h",
    "Framework/RHI/Core/ImageResource.cpp",
    "Framework/RHI/Backend/Vulkan/VulkanRenderResourceFactory.cpp",
    "Framework/RHI/Backend/Vulkan/0_include/RHI/Backend/Vulkan/VulkanRenderResourceFactory.h",
    "Framework/RHI/Backend/Vulkan/VulkanUtils.cpp",
    "Framework/RHI/Backend/Vulkan/0_include/RHI/Backend/Vulkan/VulkanUtils.h",
    "Framework/RHI/Backend/OpenGL/OpenGLRenderResourceFactory.cpp",
    "Framework/RHI/Backend/OpenGL/OpenGLRenderResourceFactory.h",
)

#: 3b. Known callers that still allocate a raw IImage before ImageResource
#: covered their role (shadow-map cascades own separate per-cascade views).
#: Listed one file at a time so an entry is a visible edit, never a widened
#: glob; making this list shorter is the intended direction.
STORAGE_LEGACY: tuple[str, ...] = (
    "Framework/Render/Render3D/Shadow/Common/ShadowMapResources.cpp",
)


def is_authority(relative: str) -> bool:
    return relative in STORAGE_AUTHORITY or relative in STORAGE_LEGACY


def scan(root: Path) -> tuple[int, list[tuple[Path, int, str, str]]]:
    """Files scanned, and every (file, line number, line, rule) under root."""
    scanned = 0
    findings: list[tuple[Path, int, str, str]] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        scanned += 1
        relative = path.relative_to(root).as_posix()
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if WRAPPER_NEEDLE in line:
                findings.append((path, number, line.strip(), "wrapper"))
                continue
            if any(needle in line for needle in VIEW_CREATION_NEEDLES):
                findings.append((path, number, line.strip(), "view-creates-storage"))
                continue
            if CREATE_IMAGE_NEEDLE in line and not is_authority(relative):
                findings.append((path, number, line.strip(), "storage-without-owner"))
    return scanned, findings


def self_test() -> int:
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch) / SOURCE_ROOT
        (root / "deep").mkdir(parents=True)
        (root / "clean.h").write_text(
            "struct ImageResource;\nstruct ImageResourceCreateInfo;\n"
            "std::shared_ptr<Texture> view = Texture::from(resource);\n"
        )
        (root / "Framework" / "RHI" / "Core").mkdir(parents=True)
        (root / "Framework" / "RHI" / "Core" / "ImageResource.cpp").write_text(
            "auto image = factory.createImage(desc.image);\n"
        )
        if scan(root)[1]:
            print("self-test: a tree that only names ImageResource was reported red")
            return 1

        cases = (
            ("deep/wrapper.cpp", "// RenderTexture was deleted\n", "wrapper"),
            ("deep/view_factory.cpp", "auto t = Texture::fromData(render, 1, 1, px);\n", "view-creates-storage"),
            ("deep/cube.cpp", "auto c = Texture::createCubeMapFromMemory(render, faces);\n", "view-creates-storage"),
            ("deep/storage.cpp", "auto image = factory->createImage(ci);\n", "storage-without-owner"),
        )
        for relative, body, rule in cases:
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(body)
            _, findings = scan(root)
            target.unlink()
            if len(findings) != 1:
                print(f"self-test: {rule!r} expected exactly one finding, got {len(findings)}")
                return 1
            _, number, line, reported = findings[0]
            if number != 1 or reported != rule:
                print(f"self-test: {rule!r} reported {reported!r} on line {number}: {line!r}")
                return 1

    print("self-test: green tree passes; wrapper, view factory and unowned storage each fail")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()

    root = REPO / SOURCE_ROOT
    scanned, findings = scan(root)
    for path, number, line, rule in findings:
        print(f"{path.relative_to(REPO)}:{number}: [{rule}] {line}")
    if findings:
        print(f"\n{len(findings)} line(s) under {root} still violate RENDER-AUTH-02"
              " (single ImageResource creation owner; Texture is a sampling view only)")
        return 1
    print(f"render-resource-vocabulary: ok ({scanned} files under {root} name ImageResource only)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
