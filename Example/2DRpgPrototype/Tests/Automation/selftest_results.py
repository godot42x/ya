"""Strict validation of the one-result-per-tag Lua self-test log contract."""

from __future__ import annotations

import re
from collections import Counter
from collections.abc import Iterable


def parse_selftest_results(text: str, suite: str, expected_tags: Iterable[str]) -> dict[str, str]:
    """Return tag statuses only when every expected check ran exactly once and passed.

    Logger prefixes and other suites are ignored. Details are optional, including
    for FAIL; the status is a token, not a space-padded substring.
    """
    expected = frozenset(expected_tags)
    if not expected:
        raise ValueError(f"{suite}: expected tags must not be empty")
    pattern = re.compile(r"(?<![\w])" + re.escape(suite) + r"\s+(\S+)\s+(OK|FAIL)(?=\s|$)")
    counts: Counter[str] = Counter()
    results = {}
    failures = []
    for line in text.splitlines():
        match = pattern.search(line)
        if match is None:
            continue
        tag, status = match.groups()
        counts[tag] += 1
        results[tag] = status
        if status == "FAIL":
            failures.append(line.strip())

    errors = []
    if failures:
        errors.append("failed checks: " + " | ".join(failures))
    missing = expected - results.keys()
    if missing:
        errors.append("missing tags: " + ", ".join(sorted(missing)))
    duplicates = {tag for tag, count in counts.items() if count > 1}
    if duplicates:
        errors.append("duplicate tags: " + ", ".join(sorted(duplicates)))
    unknown = results.keys() - expected
    if unknown:
        errors.append("unknown tags: " + ", ".join(sorted(unknown)))
    if errors:
        raise ValueError(f"{suite}: " + "; ".join(errors))
    return results
