"""The job budget's arithmetic, on numbers we can state: RAM, swap and cores injected.

The rule that lived in xmake.lua could not be tested at all, which is how it kept adding two
spill jobs to a machine that was already swapping 8 of its 9 GiB. Every branch below is a case
that machine actually went through, so a future edit that reintroduces the spill has to pass
the numbers first.
"""

from __future__ import annotations

import unittest

from ya_tools.build.jobs import CpuState, MemoryState, plan


def state(total_gib=16, avail_gib=8, swap_gib=9.0, swap_used_gib=0.0) -> MemoryState:
    gib = 1024
    return MemoryState(total_mb=int(total_gib * gib), avail_mb=int(avail_gib * gib),
                       swap_total_mb=int(swap_gib * gib), swap_used_mb=int(swap_used_gib * gib))


def cpu(cores=10, usage=0.0) -> CpuState:
    return CpuState(physical_cores=cores, logical_cores=cores, usage_fraction=usage)


class PlanTest(unittest.TestCase):
    def test_idle_machine_gets_cores(self) -> None:
        # 10 cores, plenty of RAM, swap untouched: 100% / 20% = 5 compilers, below the 8-core cap.
        budget = plan(state(avail_gib=12), cpu(10))
        self.assertEqual(budget.jobs, 5)
        self.assertIn("spill 2", budget.reason)
        self.assertIn("20%/job", budget.reason)

    def test_spill_never_exceeds_cores(self) -> None:
        # Two spill jobs only fill idle cores; the 20%/job budget stops at 5 first.
        self.assertEqual(plan(state(avail_gib=12), cpu(10)).jobs, 5)

    def test_no_swap_means_no_spill(self) -> None:
        # Swap disabled: nothing may spill, so RAM numbers alone decide (8 GiB / 512 MB = 16,
        # capped by the 20%/job budget (5) and the 3 GiB reserve).
        self.assertEqual(plan(state(avail_gib=8, swap_gib=0), cpu(10)).jobs, 5)
        self.assertGreaterEqual(plan(state(total_gib=16, avail_gib=1, swap_gib=0), cpu(10)).jobs, 1)

    def test_half_used_swap_still_allows_some_spill(self) -> None:
        # 4 of 9 GiB used: still headroom, so the two spill jobs survive.
        budget = plan(state(avail_gib=8, swap_used_gib=4.0), cpu(10))
        self.assertEqual(budget.jobs, 5)
        self.assertIn("spill 2", budget.reason)

    def test_mostly_used_swap_trims_a_job(self) -> None:
        # 7.5 of 9 GiB (83%): no spill and one job less than the RAM base.
        budget = plan(state(avail_gib=8, swap_used_gib=7.5), cpu(10))
        self.assertEqual(budget.jobs, 4)
        self.assertIn("spill 0", budget.reason)
        self.assertIn("one job less", budget.reason)

    def test_nearly_full_swap_hard_caps(self) -> None:
        # The machine this was written on: 8 of 9 GiB used, little reclaimable memory.
        budget = plan(state(avail_gib=2, swap_used_gib=8.0), cpu(10))
        self.assertEqual(budget.jobs, 2)
        self.assertIn("hard cap 2", budget.reason)

    def test_a_busy_machine_is_never_zero(self) -> None:
        budget = plan(state(total_gib=16, avail_gib=0.1, swap_gib=9.0, swap_used_gib=9.0), cpu(10))
        self.assertEqual(budget.jobs, 1)

    def test_explicit_budget_wins_and_says_so(self) -> None:
        budget = plan(state(avail_gib=12), cpu(10), explicit="3")
        self.assertEqual(budget.jobs, 3)
        self.assertIn("YA_BUILD_JOBS", budget.reason)

    def test_ceiling_clamps_and_says_so(self) -> None:
        budget = plan(state(avail_gib=12), cpu(10), max_jobs="4")
        self.assertEqual(budget.jobs, 4)
        self.assertIn("YA_BUILD_MAX_JOBS=4", budget.reason)

    def test_ceiling_does_not_raise_a_low_budget(self) -> None:
        budget = plan(state(avail_gib=2, swap_used_gib=8.0), cpu(10), max_jobs="8")
        self.assertEqual(budget.jobs, 2)

    def test_reason_names_the_numbers_it_used(self) -> None:
        reason = plan(state(avail_gib=5, swap_used_gib=1.0), cpu(8)).reason
        for token in ("jobs=", "physical", "logical", "busy", "20%/job", "core cap", "avail", "total", "swap", "spill"):
            self.assertIn(token, reason)

    def test_this_machine_budget_names_physical_and_logical_cores(self) -> None:
        # 16 physical / 24 logical, 1% busy: 99% / 20% = 4 compilers.
        budget = plan(state(total_gib=32, avail_gib=24),
                      CpuState(physical_cores=16, logical_cores=24, usage_fraction=0.01))
        self.assertEqual(budget.jobs, 4)
        self.assertIn("16 physical/24 logical", budget.reason)

    def test_two_physical_cores_stay_unclaimed(self) -> None:
        # Six idle physical cores would allow five compilers by CPU share, but only four
        # may run: the remaining two are the desktop's floor.
        budget = plan(state(avail_gib=12), cpu(6))
        self.assertEqual(budget.jobs, 4)
        self.assertIn("4 core cap (2 reserved) -> 4 usable", budget.reason)

    def test_current_cpu_usage_is_subtracted(self) -> None:
        # Half the machine is already busy: 50% remaining / 20% = 2 compilers.
        self.assertEqual(plan(state(avail_gib=24), cpu(16, usage=0.5)).jobs, 2)

    def test_twenty_percent_per_compiler_leaves_desktop_room(self) -> None:
        # The user's measurement: 6% busy, 94% / 20% = 4 compilers on a 16-core machine.
        budget = plan(state(avail_gib=24), cpu(16, usage=0.06))
        self.assertEqual(budget.jobs, 4)
        self.assertIn("6% busy", budget.reason)

    def test_tiny_machines_still_get_one_job(self) -> None:
        self.assertEqual(plan(state(avail_gib=4), cpu(1)).jobs, 1)
        self.assertEqual(plan(state(avail_gib=4), cpu(2)).jobs, 1)


if __name__ == "__main__":
    unittest.main()
