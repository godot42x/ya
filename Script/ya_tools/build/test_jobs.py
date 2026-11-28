"""The job budget's arithmetic, on numbers we can state: RAM, swap and cores injected.

The rule that lived in xmake.lua could not be tested at all, which is how it kept adding two
spill jobs to a machine that was already swapping 8 of its 9 GiB. Every branch below is a case
that machine actually went through, so a future edit that reintroduces the spill has to pass
the numbers first.
"""

from __future__ import annotations

import unittest

from ya_tools.build.jobs import MemoryState, plan


def state(total_gib=16, avail_gib=8, swap_gib=9.0, swap_used_gib=0.0) -> MemoryState:
    gib = 1024
    return MemoryState(total_mb=int(total_gib * gib), avail_mb=int(avail_gib * gib),
                       swap_total_mb=int(swap_gib * gib), swap_used_mb=int(swap_used_gib * gib))


class PlanTest(unittest.TestCase):
    def test_idle_machine_gets_cores(self) -> None:
        # 10 cores, plenty of RAM, swap untouched: the core count is the limit.
        budget = plan(state(avail_gib=12), ncpu=10)
        self.assertEqual(budget.jobs, 10)
        self.assertIn("spill 2", budget.reason)

    def test_spill_never_exceeds_cores(self) -> None:
        # Two spill jobs only fill idle cores; 12 compile jobs on 10 cores is not faster.
        self.assertEqual(plan(state(avail_gib=12), ncpu=10).jobs, 10)

    def test_no_swap_means_no_spill(self) -> None:
        # Swap disabled: nothing may spill, so RAM numbers alone decide (8 GiB / 512 MB = 16,
        # capped by 10 cores and the 3 GiB reserve).
        self.assertEqual(plan(state(avail_gib=8, swap_gib=0), ncpu=10).jobs, 10)
        self.assertGreaterEqual(plan(state(total_gib=16, avail_gib=1, swap_gib=0), ncpu=10).jobs, 1)

    def test_half_used_swap_still_allows_some_spill(self) -> None:
        # 4 of 9 GiB used: still headroom, so the two spill jobs survive.
        budget = plan(state(avail_gib=8, swap_used_gib=4.0), ncpu=10)
        self.assertEqual(budget.jobs, 10)
        self.assertIn("spill 2", budget.reason)

    def test_mostly_used_swap_trims_a_job(self) -> None:
        # 7.5 of 9 GiB (83%): no spill and one job less than the RAM base.
        budget = plan(state(avail_gib=8, swap_used_gib=7.5), ncpu=10)
        self.assertEqual(budget.jobs, 9)
        self.assertIn("spill 0", budget.reason)
        self.assertIn("one job less", budget.reason)

    def test_nearly_full_swap_hard_caps(self) -> None:
        # The machine this was written on: 8 of 9 GiB used, little reclaimable memory.
        budget = plan(state(avail_gib=2, swap_used_gib=8.0), ncpu=10)
        self.assertEqual(budget.jobs, 2)
        self.assertIn("hard cap 2", budget.reason)

    def test_a_busy_machine_is_never_zero(self) -> None:
        budget = plan(state(total_gib=16, avail_gib=0.1, swap_gib=9.0, swap_used_gib=9.0), ncpu=10)
        self.assertEqual(budget.jobs, 1)

    def test_explicit_budget_wins_and_says_so(self) -> None:
        budget = plan(state(avail_gib=12), ncpu=10, explicit="3")
        self.assertEqual(budget.jobs, 3)
        self.assertIn("YA_BUILD_JOBS", budget.reason)

    def test_ceiling_clamps_and_says_so(self) -> None:
        budget = plan(state(avail_gib=12), ncpu=10, max_jobs="4")
        self.assertEqual(budget.jobs, 4)
        self.assertIn("YA_BUILD_MAX_JOBS=4", budget.reason)

    def test_ceiling_does_not_raise_a_low_budget(self) -> None:
        budget = plan(state(avail_gib=2, swap_used_gib=8.0), ncpu=10, max_jobs="8")
        self.assertEqual(budget.jobs, 2)

    def test_reason_names_the_numbers_it_used(self) -> None:
        reason = plan(state(avail_gib=5, swap_used_gib=1.0), ncpu=8).reason
        for token in ("jobs=", "avail", "total", "swap", "spill"):
            self.assertIn(token, reason)


if __name__ == "__main__":
    unittest.main()
