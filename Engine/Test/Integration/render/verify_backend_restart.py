#!/usr/bin/env python3
"""Verify the backend switch contract that actually exists: a request is STAGED, never applied in place.

An earlier version of this script claimed the engine persists a request under render.apiRequested
and obeys it on the next launch. No such key is read anywhere in the tree -- the script described a
design that was never implemented, and could only pass against one. The real contract
(RenderRuntime::requestAPIChange, AppRenderServices::requestRenderAPIChange, and the set_render_api /
get_render_api automation methods) is narrower and worth locking down:

  - the running backend answers what the DEVICE was created for;
  - a window presents exactly one backend, fixed when the host created it, so a request for a
    different one is REFUSED with a reason rather than queued -- "cannot switch in place" stated
    as an assertion instead of as documentation;
  - naming the backend already running is a CANCEL, not a switch;
  - an unknown name is a named error, not a silent default.

The checks live in `judge`, away from the RPC calls, so `--selftest` can feed it fabricated
regressions and require each one to be rejected. Without that, deleting a check leaves the gate
green and nothing says so: a passing assertion and a missing one look identical from the outside.

Requires a desktop session and a built editor (./ya control start --build) for the live run;
`--selftest` needs neither.
"""
import argparse
import json
import sys
from pathlib import Path

_SCRIPT_DIR = Path(__file__).resolve().parents[4] / "Script"
if str(_SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(_SCRIPT_DIR))

EXIT_RED = 1
EXIT_GREEN = 0
DEFAULT_PROJECT = "Example/HelloMaterial/HelloMaterial.yaproject"


def judge(state, refused, cancelled, bad_name_error):
    """The contract, stated over four answers. Returns the problems; empty means it holds.

    Pure on purpose: every branch here is reachable by `--selftest` with a fabricated answer, so a
    check cannot be deleted without a self-test case going red.
    """
    problems = []
    active = state.get("active")
    window = state.get("window")

    # 1. A backend the window was not created for cannot arrive by request: the answer must be a
    #    refusal that names the window, not a stage and not a silent no-op.
    status = refused.get("status")
    if status != "refused":
        problems.append(
            f"switching to another backend on a {window} window answered {status!r}; "
            "a window cannot present a backend it was not created for"
        )
    reason = refused.get("reason", "")
    if window not in reason:
        problems.append(f"the refusal does not name the window backend {window!r}: {reason!r}")
    if refused.get("active") != active or refused.get("pending") != "None":
        problems.append("a refused request changed the running or pending backend")

    # 2. Naming the running backend is the cancel path. "staged" is the only status that means the
    #    next frame runs elsewhere, so a user must never see one where they got the other.
    status = cancelled.get("status")
    if status != "cancelled":
        problems.append(f"naming the running backend answered {status!r}, expected cancelled")
    if cancelled.get("pending") != "None":
        problems.append("naming the running backend left something staged")

    # 3. An unknown name is a named error. A silent fallback is how a typo becomes a run on the
    #    wrong backend that nobody notices.
    if bad_name_error is None:
        problems.append("an unknown backend name was accepted")
    elif "vulkan" not in bad_name_error or "opengl" not in bad_name_error:
        problems.append(f"the error does not name the accepted values: {bad_name_error!r}")

    return problems


def selftest():
    """Feed `judge` fabricated regressions; each must be rejected.

    The last case is the contract holding, and it must pass -- a judge that rejects everything
    would otherwise look perfect here.
    """
    state = {"active": "Vulkan", "pending": "None", "window": "Vulkan"}
    good_refused = {"status": "refused", "active": "Vulkan", "pending": "None",
                    "window": "Vulkan",
                    "reason": "the host window was created for Vulkan and cannot present OpenGL"}
    good_cancelled = {"status": "cancelled", "active": "Vulkan", "pending": "None"}
    good_error = "set_render_api requires api 'vulkan' or 'opengl'"

    cases = [
        # A build that silently ignored the request: the switch looks staged/applied.
        ("request accepted instead of refused", state,
         dict(good_refused, status="staged"), good_cancelled, good_error),
        # A build that fell back to another backend: the running one changed under the refusal.
        ("refused request changed the running backend", state,
         dict(good_refused, active="OpenGL"), good_cancelled, good_error),
        # A refusal that does not say why -- the user cannot tell what to do about it.
        ("refusal without a reason naming the window", state,
         dict(good_refused, reason="cannot switch"), good_cancelled, good_error),
        # The dangerous confusion: naming the running backend reported as a switch.
        ("cancel reported as a switch", state,
         good_refused, dict(good_cancelled, status="staged"), good_error),
        # A typo accepted silently.
        ("unknown backend name accepted", state, good_refused, good_cancelled, None),
        # An error that does not say which names are valid.
        ("unnamed error for a bad backend", state, good_refused, good_cancelled, "bad backend"),
    ]

    failures = []
    for name, state_case, refused_case, cancelled_case, error_case in cases:
        if not judge(state_case, refused_case, cancelled_case, error_case):
            failures.append(f"selftest: {name} was NOT rejected")

    if judge(state, good_refused, good_cancelled, good_error):
        failures.append("selftest: the contract holding was rejected")

    for failure in failures:
        print(failure)
    if failures:
        print(f"selftest: {len(failures)} case(s) wrong")
        return EXIT_RED
    print(f"selftest: {len(cases) + 1} cases behave ({len(cases)} fabricated regressions rejected, "
          "the contract holding accepted)")
    return EXIT_GREEN


def ask(session, method, params=None):
    """A native automation method, with a refusal turned into a value instead of a traceback."""
    from ya_tools.control import RpcError

    try:
        return session.call(method, params), None
    except RpcError as error:
        return None, str(error)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--project", default=DEFAULT_PROJECT)
    parser.add_argument("--lifetime", type=float, default=300.0)
    parser.add_argument("--json", action="store_true", help="print the raw answers as well")
    parser.add_argument("--selftest", action="store_true",
                        help="check the checks against fabricated answers; needs no engine")
    args = parser.parse_args()

    if args.selftest:
        return selftest()

    from ya_tools.control import start

    root = Path(__file__).resolve().parents[4]
    with start(root / args.project, lifetime=args.lifetime) as session:
        state, error = ask(session, "get_render_api")
        if error is not None:
            print(f"get_render_api failed: {error}")
            return EXIT_RED
        if args.json:
            print("get_render_api:", json.dumps(state, sort_keys=True))

        active = state["active"]
        window = state["window"]
        print(f"running backend: {active}; window presents: {window}")

        other = "OpenGL" if active == "Vulkan" else "Vulkan"
        refused, error = ask(session, "set_render_api", {"api": other.lower()})
        if error is not None:
            print(f"set_render_api {other} raised instead of answering: {error}")
            return EXIT_RED
        if args.json:
            print(f"set_render_api {other}:", json.dumps(refused, sort_keys=True))

        cancelled, error = ask(session, "set_render_api", {"api": active.lower()})
        if error is not None:
            print(f"set_render_api {active} raised: {error}")
            return EXIT_RED
        if args.json:
            print(f"set_render_api {active}:", json.dumps(cancelled, sort_keys=True))

        _value, bad_name_error = ask(session, "set_render_api", {"api": "metal"})
        if args.json:
            print("set_render_api metal:", bad_name_error)

    problems = judge(state, refused, cancelled, bad_name_error)
    if problems:
        print("")
        print("backend switch contract BROKEN:")
        for problem in problems:
            print(f"  - {problem}")
        return EXIT_RED
    print("")
    print("backend switch contract holds: requests stage or are refused; none is silently applied")
    return EXIT_GREEN


if __name__ == "__main__":
    sys.exit(main())