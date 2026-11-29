"""Does rebuilding a shared dependency force its consumers to relink?

XMake's link job takes only STATIC dependencies as link dependency files
(private.action.build.target:get_linkdepfiles), so a rebuilt dylib can leave every consumer
linked against the previous export table. That is invisible while the change only touches the
dependency's mtime, and becomes a runtime dyld error when the export table actually changed.

This probe makes the behavior measurable against a configured checkout:

  1. build the consumer once, so both artifacts exist;
  2. touch the dependency's artifact and build again -- the consumer's artifact MUST be newer;
  3. build once more with nothing changed -- the consumer's artifact MUST NOT be rewritten.

Step 3 is the control: a "fix" that always relinks passes step 2 but fails the control.

    .venv/bin/python -m ya_tools.build.relink_probe --dep ya-rhi --target ya-game-editor
"""
from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

from . import lease, service, targets


def _artifact(name: str, checkout: Path | None) -> Path:
    try:
        info = targets.query(name, checkout=checkout)
    except targets.TargetQueryError as error:
        raise SystemExit(f"[relink-probe] {error}\n"
                         "[relink-probe] the checkout must be configured and built once (./ya cfg, ./ya b ...)")
    if info.targetfile is None:
        raise SystemExit(f"[relink-probe] target {name!r} has no artifact in this configuration")
    return info.targetfile


def _build(target: str, checkout: Path | None) -> None:
    try:
        code = service.build([target], checkout=checkout)
    except lease.CheckoutOwnerError as error:
        raise SystemExit(str(error))
    if code != 0:
        raise SystemExit(f"[relink-probe] build of {target!r} failed with exit code {code}")


def _is_shared(path: Path) -> bool:
    return path.suffix in (".dylib", ".so") or path.suffix.startswith(".so.")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--dep", default="ya-rhi", help="dependency target (default: ya-rhi)")
    parser.add_argument("--target", default="ya-game-editor", help="consumer target (default: ya-game-editor)")
    parser.add_argument("--checkout", default=None, help="checkout to probe (default: this checkout)")
    args = parser.parse_args(argv)
    checkout = Path(args.checkout).resolve() if args.checkout else None

    dep = _artifact(args.dep, checkout)
    consumer = _artifact(args.target, checkout)
    if not _is_shared(dep):
        raise SystemExit(f"[relink-probe] dependency artifact {dep} is not a shared library")
    print(f"[relink-probe] dependency: {dep}")
    print(f"[relink-probe] consumer:   {consumer}")

    _build(args.target, checkout)
    baseline = consumer.stat().st_mtime_ns

    print(f"[relink-probe] touching the dependency and rebuilding {args.target}")
    os.utime(dep, None)
    _build(args.target, checkout)
    rebuilt = consumer.stat().st_mtime_ns
    if rebuilt == baseline:
        print("[relink-probe] FAIL: the consumer was not relinked after its dependency was rebuilt.")
        print("[relink-probe]       Its link step has no dependency on the shared library, so it")
        print("[relink-probe]       still carries the previous export table (dyld fails at runtime).")
        return 1
    print(f"[relink-probe] relinked: consumer mtime {baseline} -> {rebuilt}")

    print("[relink-probe] control: rebuilding with nothing changed")
    _build(args.target, checkout)
    unchanged = consumer.stat().st_mtime_ns
    if unchanged != rebuilt:
        print("[relink-probe] FAIL: a no-change build rewrote the consumer; this is a full relink,")
        print("[relink-probe]       not a dependency edge.")
        return 1

    print("[relink-probe] PASS: dependency change relinks the consumer; no change links nothing.")
    return 0


if __name__ == "__main__":
    sys.exit(main())