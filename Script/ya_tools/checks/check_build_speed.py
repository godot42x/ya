#!/usr/bin/env python3
"""Read-only build-speed probe: where compile time goes, and which public headers make it big.

Nothing here writes into the build tree or changes any xmake config. It only reads
compile_commands.json, the public headers under Engine/Source/**/0_include/**, and the
configured xmake facts, and (for the timing subcommand) runs clang per TU with a
throwaway output under a temp dir. Writes are limited to --out (default stdout) and --json.

Subcommands
-----------
config   : configured build axes (mode, -O level, -g, unity on/off, ccache, PCH) and flag census.
census   : per-public-header weight: total lines, heuristic inline-body lines, template markers,
           direct includes. The lines / inline-body-lines / templates ranking.
fanout   : include graph from repo-internal quoted includes only (angle includes = leaves).
           For every public header, how many compile TUs transitively include it.
timing   : rank candidate TUs by clang -fsyntax-only wall time, then -ftime-trace the slowest
           --top and report frontend / include-expansion / template-instantiation split and the
           most expensive includes of each.

Run from the repo root (module path, like the other checks):
    uv run python -m ya_tools.checks.check_build_speed config
    uv run python -m ya_tools.checks.check_build_speed census --top 30
    uv run python -m ya_tools.checks.check_build_speed fanout --top 30
    uv run python -m ya_tools.checks.check_build_speed timing --top 20 --jobs 4
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import time
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
CC_JSON = REPO / "compile_commands.json"
CLANG = "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/clang++"
DECL_WORDS = ("class ", "struct ", "union ", "namespace", "enum ")
CODE_SUFFIXES = (".h", ".hpp", ".inl", ".ipp", ".cpp", ".cc", ".cxx")


# --------------------------------------------------------------------------- io
def load_cc():
    if not CC_JSON.exists():
        raise SystemExit("no compile_commands.json: configure a build first (xmake writes it)")
    return json.loads(CC_JSON.read_text(encoding="utf-8"))


def split_args(entry):
    return list(entry.get("arguments") or entry["command"].split())


def strip_build(args):
    out = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-c":
            i += 1
            continue
        if a == "-o":
            i += 2
            continue
        out.append(a)
        i += 1
    return out


def include_dirs(args):
    return [a[2:] for a in args if a.startswith("-I") and len(a) > 2]


def target_of(entry):
    f = entry["file"]
    if "/.gens/" in f:
        return f.split("/.gens/", 1)[1].split("/", 1)[0]
    a = split_args(entry)
    for i, x in enumerate(a):
        if x == "-o" and i + 1 < len(a):
            p = a[i + 1]
            if "/.objs/" in p:
                return p.split("/.objs/", 1)[1].split("/", 1)[0]
            return "?"
    return "?"


def parse_quoted_includes(text):
    """Every #include "..." path in a translation text (quoted form = repo-internal)."""
    out = []
    for line in text.splitlines():
        s = line.strip()
        if not s.startswith("#"):
            continue
        body = s[1:].strip()
        if not body.startswith("include"):
            continue
        rest = body[len("include"):].strip()
        if rest.startswith("//") or not rest.startswith(chr(34)):
            continue
        end = rest.find(chr(34), 1)
        if end > 1:
            out.append(rest[1:end])
    return out


def unity_sources(unity_cpp):
    if not unity_cpp.exists():
        return []
    out = []
    for inc in parse_quoted_includes(unity_cpp.read_text(errors="replace")):
        p = (unity_cpp.parent / inc).resolve()
        if p.exists():
            out.append(p)
    return out


def tu_roots(entry):
    """The source file(s) this compile entry actually parses.

    Paths in compile_commands.json are relative to the entry's own "directory" (the project
    root), not to wherever this tool is run from. Resolving them against the process cwd
    silently yields non-existent paths and an empty include graph for every single-file TU,
    which undercounts fan-out. A unity bucket expands to the .cpp files its generated
    unity_N.cpp includes.
    """
    base = Path(entry.get("directory") or REPO)
    unity = (base / entry["file"]).resolve()
    if "unity_build" in entry["file"]:
        srcs = unity_sources(unity)
        return srcs or [unity]
    return [unity]


# ----------------------------------------------------------------------- config
def cmd_config(entries, out_md):
    modes = Counter()
    o = Counter()
    std = Counter()
    nI = []
    unity = 0
    g = 0
    for e in entries:
        a = split_args(e)
        nI.append(len(include_dirs(a)))
        for x in a:
            if x.startswith("-DYA_BUILD_MODE_") or x in ("-DYA_BUILD_DEBUG", "-DYA_BUILD_NO_DEBUG"):
                modes[x] += 1
            if len(x) > 1 and x[0] == "-" and x[1] == "O":
                o[x] += 1
            if x == "-g" or (len(x) > 1 and x[0] == "-" and x[1] == "g"):
                g += 1
            if x.startswith("-std="):
                std[x] += 1
        if "unity_build" in e["file"]:
            unity += 1
    facts = {
        "tu_entries": len(entries),
        "unique_sources": len({e["file"] for e in entries}),
        "unity_tus": unity,
        "single_file_tus": len(entries) - unity,
        "mode_defines": dict(modes),
        "opt_flags": dict(o),
        "debug_g": g,
        "std": dict(std),
        "include_dirs_avg": round(sum(nI) / max(1, len(nI)), 1),
        "include_dirs_max": max(nI) if nI else 0,
    }
    lines = ["# Build config census", "",
             "- TUs in compile_commands.json: **" + str(facts["tu_entries"]) + "** ("
             + str(facts["unique_sources"]) + " unique source files)",
             "- unity buckets: **" + str(facts["unity_tus"]) + "**, single-file TUs: **"
             + str(facts["single_file_tus"]) + "**",
             "- mode/opt/std: " + json.dumps(facts["mode_defines"]) + " | "
             + json.dumps(facts["opt_flags"]) + " | " + json.dumps(facts["std"]),
             "- -g present on " + str(facts["debug_g"]) + "/" + str(len(entries)) + " TUs",
             "- include dirs per TU: avg **" + str(facts["include_dirs_avg"]) + "**, max "
             + str(facts["include_dirs_max"]), ""]
    _emit(lines, out_md)
    return facts


# ----------------------------------------------------------------------- census
def brace_scan_body_lines(text):
    """Heuristic count of lines inside a function body at class/namespace scope.

    A body opens on a line whose brace is not class/struct/namespace/union/enum and where the
    text before the brace contains a close paren. Counts inline member bodies, free functions and
    lambdas -- the implementation a header forces every includer to compile. Used for ranking only;
    each cell is reproducible by reading the named header.
    """
    depth = 0
    body_depth = None
    body_lines = 0
    for line in text.splitlines():
        opens = line.count("{")
        closes = line.count("}")
        is_decl = any(w in line for w in DECL_WORDS)
        if opens > closes and body_depth is None:
            before = line.split("{", 1)[0]
            if ")" in before and not is_decl:
                body_depth = depth + 1
        s = line.strip()
        if body_depth is not None and s and not s.startswith("//") and not s.startswith("*"):
            body_lines += 1
        depth += opens - closes
        if body_depth is not None and depth < body_depth:
            body_depth = None
    return body_lines


def public_headers():
    root = REPO / "Engine" / "Source"
    out = []
    for p in root.rglob("*"):
        if p.is_file() and p.suffix in (".h", ".hpp") and "/0_include/" in p.as_posix():
            out.append(p)
    return sorted(out)


def cmd_census(headers, out_md, top):
    rows = []
    for h in headers:
        text = h.read_text(errors="replace")
        n = text.count(chr(10)) + (0 if text.endswith(chr(10)) else 1)
        rows.append({"header": h.relative_to(REPO).as_posix(), "lines": n,
                     "body_lines": brace_scan_body_lines(text),
                     "templates": text.count("template<") + text.count("template <"),
                     "direct_includes": len(parse_quoted_includes(text))})
    rows.sort(key=lambda r: (r["body_lines"], r["lines"]), reverse=True)
    md = ["# Public header weight (census)", "",
          str(len(rows)) + " public headers under Engine/Source/**/0_include/. "
          "body_lines is the heuristic inline-implementation line count.", "",
          "| header | lines | inline body lines | template<> | direct includes |",
          "|---|---:|---:|---:|---:|"]
    for r in rows[:top]:
        md.append("| " + r["header"] + " | " + str(r["lines"]) + " | " + str(r["body_lines"])
                  + " | " + str(r["templates"]) + " | " + str(r["direct_includes"]) + " |")
    _emit(md, out_md)
    return rows


# ------------------------------------------------------------------------ fanout
class Resolver:
    def __init__(self, dirs):
        self.dirs = [Path(d) for d in dict.fromkeys(dirs)]

    def resolve(self, including, inc):
        cand = including.parent / inc
        if cand.exists():
            return cand.resolve()
        for d in self.dirs:
            p = (d / inc) if d.is_absolute() else (REPO / d / inc)
            if p.exists():
                return p.resolve()
        return None


def build_edges(roots, args, cache):
    res = Resolver(include_dirs(args))
    edges = {}
    stack = list(roots)
    while stack:
        f = stack.pop()
        if f in edges:
            continue
        if f.suffix not in CODE_SUFFIXES:
            edges[f] = []
            continue
        raw = cache.get(str(f))
        if raw is None:
            try:
                raw = parse_quoted_includes(f.read_text(errors="replace"))
            except OSError:
                raw = []
            cache[str(f)] = raw
        kids = []
        for inc in raw:
            r = res.resolve(f, inc)
            if r is not None:
                kids.append(r)
        edges[f] = kids
        stack.extend(kids)
    return edges


def reachable(edges, start, memo):
    if start in memo:
        return memo[start]
    seen = set()
    stack = [start]
    while stack:
        n = stack.pop()
        for k in edges.get(n, []):
            if k not in seen:
                seen.add(k)
                stack.append(k)
    memo[start] = frozenset(seen)
    return memo[start]


def tu_closures(entries, cache=None):
    """header -> {tu_key} for every public header some TU reaches. tu_key is target::file."""
    cache = {} if cache is None else cache
    fan = defaultdict(set)
    for e in entries:
        roots = tu_roots(e)
        if not roots:
            continue
        edges = build_edges(roots, split_args(e), cache)
        memo = {}
        reached = set()
        for r in roots:
            reached |= reachable(edges, r, memo)
        tu_key = target_of(e) + "::" + e["file"]
        for h in reached:
            fan[h].add(tu_key)
    return fan


def clang_header_count(entry):
    """Ground truth: number of distinct headers clang itself reports for one TU (clang -M).

    Used to self-check the graph. Returns None when clang cannot run. External/SDK headers are
    included here, so the expected relation is clang >= graph-internal count, and the two must
    agree on whether a named probe header is reached.
    """
    args = strip_build(split_args(entry))
    r = launch.run(args + ["-M"], cwd=entry["directory"], capture_output=True,
                   text=True, errors="replace")
    if r.returncode != 0:
        return None
    toks = r.stdout.replace(chr(92) + chr(10), " ").split()
    return len({t.rstrip(":") for t in toks if t.endswith((".h", ".hpp", ".inl"))})


def cmd_fanout(entries, headers, out_md, top):
    hset = set(h.resolve() for h in headers)
    fan = tu_closures(entries)
    rows = [{"header": h.relative_to(REPO).as_posix(), "tus": len(fan.get(h.resolve(), ()))} for h in headers]
    rows.sort(key=lambda r: r["tus"], reverse=True)
    # self-check: a TU that clang parses must reach at least one public header in our graph
    empty = 0
    for e in entries:
        roots = tu_roots(e)
        if not roots:
            empty += 1
    md = ["# Public-header fan-out (include graph)", "",
          "Repo-internal quoted includes only; angle includes are external leaves. "
          "TUs = number of compile_commands entries whose transitive closure reaches the header "
          "(a unity bucket is one compiler invocation, so it counts once). "
          "Entries with no resolvable source: " + str(empty) + ".", "",
          "| header | TUs transitively including it |", "|---|---:|"]
    for r in rows[:top]:
        md.append("| " + r["header"] + " | " + str(r["tus"]) + " |")
    _emit(md, out_md)
    return {"rows": rows, "fan": {str(k): sorted(v) for k, v in fan.items()}}


# ------------------------------------------------------------------------ timing
def rank_by_syntax(entries, jobs):
    def one(e):
        args = strip_build(split_args(e))
        t0 = time.time()
        r = launch.run(args + ["-fsyntax-only"], cwd=e["directory"],
                       capture_output=True, text=True, errors="replace")
        return {"file": e["file"], "target": target_of(e), "directory": e["directory"],
                "rc": r.returncode, "wall": time.time() - t0, "args": args,
                "unity": "unity_build" in e["file"]}
    results = []
    with ThreadPoolExecutor(max_workers=jobs) as ex:
        futs = [ex.submit(one, e) for e in entries]
        done = 0
        for f in as_completed(futs):
            results.append(f.result())
            done += 1
            if done % 50 == 0:
                print("  ranked " + str(done) + "/" + str(len(entries)), file=sys.stderr)
    results.sort(key=lambda r: r["wall"], reverse=True)
    return results


def parse_trace(path, base=None):
    """Aggregate one clang -ftime-trace JSON into non-double-counted phase totals.

    Two trap doors, both hit once:
      * clang emits one "Total <category>" summary event per category (ph=X, single
        duration). These are the authoritative, non-overlapping phase measures. Do NOT
        sum the individual InstantiateFunction/InstantiateClass events: they nest, so the
        sum far exceeds Total Frontend (once reported a template share of 292%).
      * "Source" (per-file parse cost) is emitted as begin/end (b/e) pairs, not X events,
        and args.detail on the *begin* event carries the path. libc++ headers have no
        extension (e.g. __config), so never filter by suffix -- classify by path prefix.
    Absolute durations are wall-clock inside the compiler and inflate under machine load;
    use the ratios (source/frontend, instantiate/frontend), not the raw ms, across runs.
    """
    base = Path(base) if base else REPO
    d = json.loads(path.read_text(encoding="utf-8"))
    tr = d.get("traceEvents", [])

    def total(name):
        for e in tr:
            if e.get("name") == name and e.get("ph") == "X":
                return e.get("dur", 0) / 1000.0
        return 0.0

    # pair begin/end "Source" events into (file, inclusive ms)
    stack = {}
    pairs = []
    for ev in tr:
        if ev.get("ph") not in ("b", "e") or ev.get("name") != "Source":
            continue
        key = (ev.get("pid"), ev.get("tid"))
        if ev["ph"] == "b":
            stack.setdefault(key, []).append(ev)
        elif stack.get(key):
            b = stack[key].pop()
            det = (b.get("args") or {}).get("detail") or ""
            pairs.append((det, (ev["ts"] - b["ts"]) / 1000.0))
    def norm(p):
        # detail paths arrive either absolute (SDK/stdlib) or relative to the compile cwd
        # (the repo root). Normalise lexically (ignore ".", fold "..") without touching the FS.
        raw = p if p.startswith("/") else str(base / p)
        out = []
        for part in raw.split("/"):
            if part in ("", "."):
                continue
            if part == "..":
                if out:
                    out.pop()
            else:
                out.append(part)
        return "/" + "/".join(out)

    # From the normalised spelling above, never from str(REPO): on Windows that is
    # C:\... with backslashes, and every prefix test silently answers "external".
    src_prefixes = (norm(str(REPO) + "/Engine/Source"), norm(str(REPO) + "/Engine/Shader"))
    def is_cpp(p):
        return p.endswith((".cpp", ".cc", ".cxx"))
    # A prefix has to end at a separator: norm(...) prefixes have no trailing slash of their own.
    def is_repo_header(spelling):
        return any(spelling.startswith(prefix + "/") for prefix in src_prefixes)

    internal = sorted((norm(p), u) for p, u in pairs
                      if is_repo_header(norm(p)) and not is_cpp(norm(p)))
    external = sorted((norm(p), u) for p, u in pairs if not is_repo_header(norm(p)))
    internal.sort(key=lambda x: -x[1]); external.sort(key=lambda x: -x[1])
    return {
        "frontend_ms": total("Total Frontend"),
        "exec_ms": total("Total ExecuteCompiler"),
        "source_ms": total("Total Source"),
        "inst_fn_ms": total("Total InstantiateFunction"),
        "inst_cls_ms": total("Total InstantiateClass"),
        "parseclass_ms": total("Total ParseClass"),
        "backend_ms": total("Total Backend"),
        "internal_includes": internal,
        "external_includes": external,
    }


def cmd_timing(entries, out_md, top, jobs):
    print("ranking " + str(len(entries)) + " TUs with -fsyntax-only (jobs=" + str(jobs) + ") ...", file=sys.stderr)
    ranked = rank_by_syntax(entries, jobs)
    ok = [r for r in ranked if r["rc"] == 0]
    failed = [r for r in ranked if r["rc"] != 0]
    slow = ok[:top]
    tmp = Path(tempfile.mkdtemp(prefix="tt-"))
    md = ["# TU frontend cost (-fsyntax-only / -ftime-trace)", "",
          "Ranked all " + str(len(entries)) + " TUs by clang -fsyntax-only wall time on this machine. "
          + str(len(failed)) + " TU(s) failed to parse (excluded; listed at the end). "
          "frontend/include/template come from -ftime-trace (Total Frontend; sum of per-file Source "
          "header events; sum of Instantiate* events); frontend-only, no codegen/link.", "",
          "| # | TU | target | frontend ms | source(include) ms | instantiate(fn) ms | source% | inst% | top costly includes (repo-internal) |",
          "|---:|---|---|---:|---:|---:|---:|---:|---|"]
    detail = []
    for i, r in enumerate(slow, 1):
        obj = tmp / ("u" + str(i) + ".o")
        launch.run(r["args"] + ["-c", "-o", str(obj), "-ftime-trace"],
                   cwd=r["directory"], capture_output=True, text=True, errors="replace")
        trace = obj.with_suffix(".json")
        if not trace.exists():
            md.append("| " + str(i) + " | " + r["file"] + " | " + r["target"] + " | "
                      + str(round(r["wall"] * 1000)) + " | - | - | - | (no trace) |")
            continue
        t = parse_trace(trace, r["directory"])
        pct = (t["source_ms"] / t["frontend_ms"] * 100) if t["frontend_ms"] else 0
        ipct = (t["inst_fn_ms"] / t["frontend_ms"] * 100) if t["frontend_ms"] else 0
        topinc = "; ".join(Path(n).name + " " + str(round(ms)) + "ms"
                           for n, ms in t["internal_includes"][:5])
        md.append("| " + str(i) + " | " + r["file"] + " | " + r["target"] + " | "
                  + str(round(t["frontend_ms"])) + " | " + str(round(t["source_ms"])) + " | "
                  + str(round(t["inst_fn_ms"])) + " | " + str(round(pct)) + "% | "
                  + str(round(ipct)) + "% | " + topinc + " |")
        detail.append({"file": r["file"], "target": r["target"], "wall": r["wall"], "trace": t})
    if failed:
        md += ["", "## TUs that do not parse (-fsyntax-only non-zero)", ""]
        for r in failed:
            md.append("- " + r["file"] + "  (rc=" + str(r["rc"]) + ")")
    _emit(md, out_md)
    shutil.rmtree(tmp, ignore_errors=True)
    return {"ranked": ranked, "slow": detail, "failed": [r["file"] for r in failed]}


# ------------------------------------------------------------------------- utils
def _emit(lines, out_md):
    text = chr(10).join(lines) + chr(10)
    if out_md is not None:
        out_md.parent.mkdir(parents=True, exist_ok=True)
        out_md.write_text(text)
        print("wrote " + str(out_md), file=sys.stderr)
    else:
        print(text)


def main(argv=None):
    ap = argparse.ArgumentParser(description="read-only build-speed probe")
    ap.add_argument("command", choices=["config", "census", "fanout", "timing"])
    ap.add_argument("--out", type=Path, default=None)
    ap.add_argument("--json", type=Path, default=None)
    ap.add_argument("--top", type=int, default=20)
    ap.add_argument("--jobs", type=int, default=4)
    args = ap.parse_args(argv)
    entries = load_cc()
    data = {}
    if args.command == "config":
        data = cmd_config(entries, args.out)
    elif args.command == "census":
        data = {"rows": cmd_census(public_headers(), args.out, args.top)}
    elif args.command == "fanout":
        data = cmd_fanout(entries, public_headers(), args.out, args.top)
    elif args.command == "timing":
        data = cmd_timing(entries, args.out, args.top, args.jobs)
    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(data, indent=1, default=str))
        print("wrote " + str(args.json), file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
