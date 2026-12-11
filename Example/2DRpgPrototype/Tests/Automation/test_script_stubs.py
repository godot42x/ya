"""The Lua API stubs must match the engine's registry, and be complete.

The registry (Core/Scripting) is the single source of truth; `script.apiList`
dumps it and `Script/agent/ya_lua_stubs.py` derives the editor annotations. These
guards fail when a registration is undocumented or the stubs drift, so a typo in
a script can be caught by the editor instead of by a test that happens to run the
line.
"""
from __future__ import annotations

import json
import subprocess
import sys
import unittest
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT
PROJECT = ROOT / "Example/2DRpgPrototype"
DUMP = PROJECT / "Content/LuaStubs/api.json"
STUBS = PROJECT / "Content/LuaStubs/ya_api.lua"
GENERATOR = ROOT / "Script/agent/ya_lua_stubs.py"

PRIMITIVES = {"any", "boolean", "integer", "number", "string"}


class StubTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not DUMP.exists():
            raise unittest.SkipTest(f"{DUMP} is missing; run Example/2DRpgPrototype/Tests/Automation/script_api_dump.py")
        cls.functions = json.loads(DUMP.read_text(encoding="utf-8"))

    def test_stubs_match_the_dump(self):
        result = subprocess.run([sys.executable, str(GENERATOR), "--from-dump", str(DUMP), "--check"],
                                cwd=ROOT, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_every_function_is_documented(self):
        undocumented = [f"{e.get('module')}.{e.get('name')}" for e in self.functions
                        if not str(e.get("summary") or "").strip()]
        self.assertEqual(undocumented, [], "a registration without a summary cannot be documented")

    def test_parameter_names_match_declared_types(self):
        # A param without a name, or a type list longer than the params, means the
        # doc drifted from the lambda's arguments.
        broken = []
        for entry in self.functions:
            params = entry.get("params") or []
            types = entry.get("types") or []
            if len(types) > len(params):
                broken.append(f"{entry.get('module')}.{entry.get('name')}: {len(types)} types > {len(params)} params")
            if any(not str(p).strip() for p in params):
                broken.append(f"{entry.get('module')}.{entry.get('name')}: empty parameter name")
        self.assertEqual(broken, [])

    def test_min_arity_is_within_params(self):
        broken = []
        for entry in self.functions:
            name = f"{entry.get('module')}.{entry.get('name')}"
            params = entry.get("params") or []
            min_arity = entry.get("minArity")
            if not isinstance(min_arity, int):
                broken.append(f"{name}: minArity is missing or not an integer")
            elif not 0 <= min_arity <= len(params):
                broken.append(f"{name}: minArity {min_arity} outside 0..{len(params)}")
        self.assertEqual(broken, [], "minArity counts the required leading parameters")

    def test_optional_params_are_marked_in_the_stub(self):
        text = STUBS.read_text(encoding="utf-8") if STUBS.exists() else ""
        missing = []
        for entry in self.functions:
            params = [str(p) for p in (entry.get("params") or [])]
            min_arity = entry.get("minArity")
            if not isinstance(min_arity, int):
                continue
            for index, param in enumerate(params):
                marker = f"---@param {param}? " if index >= min_arity else f"---@param {param} "
                if marker not in text:
                    missing.append(f"{entry.get('module')}.{entry.get('name')}: {marker.strip()}")
        self.assertEqual(missing, [], "a trailing param past minArity must be annotated optional")

    def test_stub_declares_every_module(self):
        text = STUBS.read_text(encoding="utf-8") if STUBS.exists() else ""
        modules = {str(e.get("module")) for e in self.functions}
        missing = [m for m in sorted(modules) if f"---@class ya.{m}" not in text]
        self.assertEqual(missing, [], "the stub file must declare every module")

    def test_unknown_types_are_declared(self):
        text = STUBS.read_text(encoding="utf-8") if STUBS.exists() else ""
        used = {str(t) for e in self.functions for t in (e.get("types") or [])} - PRIMITIVES
        missing = [t for t in sorted(used) if f"---@class {t}" not in text]
        self.assertEqual(missing, [], "a reflected argument type needs a stub class")


if __name__ == "__main__":
    unittest.main()
