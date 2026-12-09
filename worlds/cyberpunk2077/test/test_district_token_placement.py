"""District-token placement after the sphere-1 early-fill regression.

The deterministic seeds here are the same ones used to compare releases 0.7.2,
0.7.3, and 0.7.4. A broader 400-seed stress run is documented in the pull
request; it is intentionally not part of the unit suite.
"""

from __future__ import annotations

import random
import unittest
from argparse import Namespace
from collections.abc import Sequence
from typing import Any

from BaseClasses import CollectionState, Location, LocationProgressType, MultiWorld
from Fill import FillError, balance_multiworld_progression, distribute_items_restrictive
from Options import StartInventoryPool
from worlds.alttp import ALTTPWorld
from worlds.AutoWorld import World, call_all
from worlds.generic.Rules import exclusion_rules, locality_rules

from .. import Cyberpunk2077World
from ..locations import location_table


def _generate_multiworld(
    world_types: Sequence[type[World]],
    options_per_player: Sequence[dict[str, Any]],
    seed: int,
) -> tuple[MultiWorld, dict[int, dict[str, int]], dict[int, dict[str, int]]]:
    """Run the same stages as Main.py through progression balancing."""
    players = len(world_types)
    multiworld = MultiWorld(players)
    multiworld.game = {player: world_type.game for player, world_type in enumerate(world_types, 1)}
    multiworld.player_name = {player: f"P{player}" for player in multiworld.player_ids}
    multiworld.set_seed(seed)
    random.seed(multiworld.seed)

    args = Namespace()
    for player, (world_type, player_options) in enumerate(zip(world_types, options_per_player, strict=True), 1):
        for key, option in world_type.options_dataclass.type_hints.items():
            updated = getattr(args, key, {})
            updated[player] = option.from_any(player_options.get(key, option.default))
            setattr(args, key, updated)
    multiworld.set_options(args)
    multiworld.state = CollectionState(multiworld)

    call_all(multiworld, "generate_early")
    for player in multiworld.player_ids:
        world = multiworld.worlds[player]
        for item_name, count in world.options.start_inventory.value.items():
            for _ in range(count):
                multiworld.push_precollected(multiworld.create_item(item_name, player))
        from_pool = getattr(world.options, "start_inventory_from_pool", StartInventoryPool({})).value
        for item_name, count in from_pool.items():
            for _ in range(count):
                multiworld.push_precollected(multiworld.create_item(item_name, player))
            early = multiworld.early_items[player].get(item_name, 0)
            if early:
                multiworld.early_items[player][item_name] = max(0, early - count)
        world.options.non_local_items.value -= world.options.local_items.value
        world.options.non_local_items.value -= set(multiworld.local_early_items[player])
    if multiworld.players == 1:
        multiworld.worlds[1].options.non_local_items.value = set()
        multiworld.worlds[1].options.local_items.value = set()

    call_all(multiworld, "create_regions")
    call_all(multiworld, "create_items")
    call_all(multiworld, "set_rules")
    for player in multiworld.player_ids:
        world = multiworld.worlds[player]
        exclusion_rules(multiworld, player, world.options.exclude_locations.value)
        world.options.priority_locations.value -= world.options.exclude_locations.value
        world_excluded_locations: set[str] = set()
        for location_name in world.options.priority_locations.value:
            try:
                location = multiworld.get_location(location_name, player)
            except KeyError:
                continue
            if location.progress_type != LocationProgressType.EXCLUDED:
                location.progress_type = LocationProgressType.PRIORITY
            else:
                world_excluded_locations.add(location_name)
        world.options.priority_locations.value -= world_excluded_locations
    if multiworld.players > 1:
        locality_rules(multiworld)
    call_all(multiworld, "connect_entrances")
    call_all(multiworld, "generate_basic")
    _remove_start_inventory_from_pool(multiworld)

    pre_fill_prog_before = {player: dict(multiworld.state.prog_items[player]) for player in multiworld.player_ids}
    call_all(multiworld, "pre_fill")
    pre_fill_prog_after = {player: dict(multiworld.state.prog_items[player]) for player in multiworld.player_ids}

    distribute_items_restrictive(multiworld, "swap")
    if multiworld.players > 1:
        balance_multiworld_progression(multiworld)
    return multiworld, pre_fill_prog_before, pre_fill_prog_after


def _generate(players: int, options: dict[str, Any], seed: int) -> MultiWorld:
    """Generate a Cyberpunk-only multiworld with uniform options."""
    multiworld, _, _ = _generate_multiworld(
        [Cyberpunk2077World for _ in range(players)],
        [options for _ in range(players)],
        seed,
    )
    return multiworld


def _remove_start_inventory_from_pool(multiworld: MultiWorld) -> None:
    fallback = StartInventoryPool({})
    depletion = {
        player: dict(getattr(multiworld.worlds[player].options, "start_inventory_from_pool", fallback).value)
        for player in multiworld.player_ids
    }
    if not any(depletion.values()):
        return
    kept = []
    for item in multiworld.itempool:
        if depletion[item.player].get(item.name, 0):
            depletion[item.player][item.name] -= 1
        else:
            kept.append(item)
    for player, counts in depletion.items():
        removed = sum(
            getattr(multiworld.worlds[player].options, "start_inventory_from_pool", fallback).value.values()
        ) - sum(counts.values())
        kept.extend(multiworld.worlds[player].create_filler() for _ in range(removed))
    assert len(kept) == len(multiworld.itempool)
    multiworld.itempool[:] = kept


def _reachable_spheres(test: unittest.TestCase, multiworld: MultiWorld) -> list[set[Location]]:
    spheres = list(multiworld.get_spheres())
    test.assertTrue(spheres)
    test.assertTrue(all(spheres), f"Unexpected unreachable locations in spheres: {spheres}")
    return spheres


def _token_spheres(multiworld: MultiWorld) -> list[tuple[int, str, int, int]]:
    rows: list[tuple[int, str, int, int]] = []
    sphere_index = 0
    unreachable = False
    for sphere in multiworld.get_spheres():
        if not sphere:
            unreachable = True
            continue
        if not unreachable:
            sphere_index += 1
        for location in sphere:
            item = location.item
            if item is None or not item.advancement or not item.name.endswith(" Access Token"):
                continue
            rows.append((sphere_index, item.name, item.player, location.player))
    return rows


def _assert_not_blanket_sphere1(test: unittest.TestCase, rows: list[tuple[int, str, int, int]]) -> None:
    test.assertTrue(rows)
    test.assertFalse(all(sphere == 1 for sphere, *_ in rows))


def _assert_no_early_requests(test: unittest.TestCase, multiworld: MultiWorld) -> None:
    for player in multiworld.player_ids:
        for name in multiworld.early_items[player]:
            test.assertFalse(name.endswith(" Access Token"), name)


class TestBuiltinPriorityAndEarlyFill(unittest.TestCase):
    def test_no_builtin_priority_locations_exist(self) -> None:
        for key, data in location_table.items():
            self.assertNotEqual(
                data.progress_type,
                LocationProgressType.PRIORITY,
                f"{key} unexpectedly defines built-in PRIORITY",
            )

        multiworld, before, after = _generate_multiworld(
            [Cyberpunk2077World, Cyberpunk2077World],
            [{"district_restriction_type": 1}, {"district_restriction_type": 1}],
            seed=1,
        )
        self.assertEqual(before, {1: {}, 2: {}})
        self.assertEqual(after, {1: {}, 2: {}})
        _assert_no_early_requests(self, multiworld)
        for player in (1, 2):
            for location in multiworld.get_locations(player):
                self.assertIn(
                    location.progress_type,
                    (LocationProgressType.DEFAULT, LocationProgressType.EXCLUDED),
                    f"{location.name} should not default to PRIORITY",
                )
            for default_check in (
                "Prologue - Love Like Fire",
                "Main - Transmission",
                "Point of No Return - Nocturne Op55N1",
            ):
                self.assertEqual(
                    multiworld.get_location(default_check, player).progress_type,
                    LocationProgressType.DEFAULT,
                )

    def test_explicit_reachable_priority_receives_progression(self) -> None:
        multiworld = _generate(
            2,
            {
                "district_restriction_type": 1,
                "priority_locations": ["Prologue - Love Like Fire"],
            },
            seed=1,
        )
        for player in (1, 2):
            location = multiworld.get_location("Prologue - Love Like Fire", player)
            self.assertEqual(location.progress_type, LocationProgressType.PRIORITY)
            self.assertIsNotNone(location.item)
            self.assertTrue(location.item.advancement)
        _assert_no_early_requests(self, multiworld)
        _assert_not_blanket_sphere1(self, _token_spheres(multiworld))

    def test_explicit_satisfiable_gated_priority_is_kept(self) -> None:
        multiworld = _generate(
            2,
            {
                "district_restriction_type": 1,
                "priority_locations": ["Main - Search and Destroy"],
            },
            seed=1,
        )
        for player in (1, 2):
            location = multiworld.get_location("Main - Search and Destroy", player)
            self.assertEqual(location.progress_type, LocationProgressType.PRIORITY)
            self.assertIsNotNone(location.item)
            self.assertTrue(location.item.advancement)
            self.assertNotEqual(location.item.player, location.player)
        _assert_no_early_requests(self, multiworld)
        _assert_not_blanket_sphere1(self, _token_spheres(multiworld))

    def test_mixed_multiworld_nocturne_priority_with_alttp_succeeds(self) -> None:
        multiworld, before, after = _generate_multiworld(
            [Cyberpunk2077World, ALTTPWorld],
            [
                {
                    "district_restriction_type": 1,
                    "priority_locations": ["Point of No Return - Nocturne Op55N1"],
                },
                {},
            ],
            seed=1,
        )
        self.assertEqual(before, {1: {}, 2: {}})
        self.assertEqual(after, {1: {}, 2: {}})
        _assert_no_early_requests(self, multiworld)

        nocturne = multiworld.get_location("Point of No Return - Nocturne Op55N1", 1)
        self.assertEqual(nocturne.progress_type, LocationProgressType.PRIORITY)
        self.assertIsNotNone(nocturne.item)
        self.assertTrue(nocturne.item.advancement)
        self.assertEqual(nocturne.item.player, 2)

        _assert_not_blanket_sphere1(self, _token_spheres(multiworld))
        spheres = _reachable_spheres(self, multiworld)
        self.assertGreaterEqual(len(spheres), 3)
        multiworld.spoiler.create_playthrough(create_paths=False)
        self.assertIn("Victory", str(multiworld.spoiler.playthrough))

    def test_unsatisfiable_nocturne_priority_raises_fill_error(self) -> None:
        for players in (1, 2):
            with self.subTest(players=players):
                with self.assertRaises(FillError) as caught:
                    _generate(
                        players,
                        {
                            "district_restriction_type": 1,
                            "priority_locations": ["Point of No Return - Nocturne Op55N1"],
                        },
                        seed=1,
                    )
                self.assertIn("Point of No Return - Nocturne Op55N1", str(caught.exception))


class TestDistrictTokenDistribution(unittest.TestCase):
    def test_two_player_other_worlds_on_seeds_1_through_5(self) -> None:
        for seed in range(1, 6):
            with self.subTest(seed=seed):
                multiworld = _generate(2, {"district_restriction_type": 1}, seed=seed)
                rows = _token_spheres(multiworld)
                self.assertEqual(len(rows), 12)
                _assert_not_blanket_sphere1(self, rows)
                _assert_no_early_requests(self, multiworld)
                for sphere, _name, item_player, location_player in rows:
                    self.assertNotEqual(item_player, location_player)
                    self.assertGreaterEqual(sphere, 1)
                multiworld.spoiler.create_playthrough(create_paths=False)
                self.assertIn("Victory", str(multiworld.spoiler.playthrough))

    def test_locality_off_seeds_1_through_3(self) -> None:
        options = {"district_restriction_type": 1, "district_tokens_from_other_worlds": 0}
        for seed in range(1, 4):
            with self.subTest(seed=seed):
                multiworld = _generate(2, options, seed=seed)
                rows = _token_spheres(multiworld)
                self.assertEqual(len(rows), 12)
                _assert_not_blanket_sphere1(self, rows)

    def test_solo_seeds_1_through_3_are_local(self) -> None:
        for seed in range(1, 4):
            with self.subTest(seed=seed):
                multiworld = _generate(1, {"district_restriction_type": 1}, seed=seed)
                rows = _token_spheres(multiworld)
                self.assertEqual(len(rows), 6)
                _assert_not_blanket_sphere1(self, rows)
                for _sphere, _name, item_player, location_player in rows:
                    self.assertEqual(item_player, location_player)

    def test_phantom_liberty_adds_dogtown_without_sphere1_collapse(self) -> None:
        options = {"district_restriction_type": 1, "include_phantom_liberty_dlc": 1}
        for seed in (1, 2):
            with self.subTest(seed=seed):
                multiworld = _generate(2, options, seed=seed)
                rows = _token_spheres(multiworld)
                self.assertEqual(len(rows), 14)
                self.assertTrue(any(name.startswith("Dogtown ") for _s, name, _i, _l in rows))
                _assert_not_blanket_sphere1(self, rows)
                for _s, _n, item_player, location_player in rows:
                    self.assertNotEqual(item_player, location_player)

    def test_weapon_passes_do_not_reintroduce_early_token_requests(self) -> None:
        options = {
            "district_restriction_type": 1,
            "weapon_restriction_type": 2,
            "weapon_restrict_pistol": 1,
            "weapon_restrict_rifle": 1,
        }
        for seed in (1, 2):
            with self.subTest(seed=seed):
                multiworld = _generate(2, options, seed=seed)
                rows = _token_spheres(multiworld)
                _assert_not_blanket_sphere1(self, rows)
                _assert_no_early_requests(self, multiworld)
                passes = [
                    location.item
                    for location in multiworld.get_filled_locations()
                    if location.item and location.item.name.endswith(" Weapon Pass")
                ]
                self.assertEqual(len(passes), 4)
                for item in passes:
                    self.assertNotEqual(item.player, item.location.player)

    def test_subdistrict_tokens_generate_and_are_not_all_sphere1(self) -> None:
        multiworld = _generate(
            2,
            {"district_restriction_type": 1, "restrict_by_sub_district": 1},
            seed=1,
        )
        rows = _token_spheres(multiworld)
        self.assertGreater(len(rows), 12)
        _assert_not_blanket_sphere1(self, rows)
        self.assertTrue(any("Japantown" in name for _s, name, _i, _l in rows))

    def test_start_inventory_token_opens_its_district(self) -> None:
        # Archipelago 0.6.8's common options expose start_inventory, which adds
        # a precollected copy and still leaves the rolled copy in the pool.
        multiworld = _generate(
            1,
            {
                "district_restriction_type": 1,
                "start_inventory": {"Westbrook Access Token": 1},
            },
            seed=1,
        )
        precollected = [item.name for item in multiworld.precollected_items[1]]
        self.assertIn("Westbrook Access Token", precollected)
        state = CollectionState(multiworld)
        self.assertTrue(multiworld.get_region("Westbrook", 1).can_reach(state))
        _assert_no_early_requests(self, multiworld)
        rows = _token_spheres(multiworld)
        self.assertGreaterEqual(len(rows), 6)
        _assert_not_blanket_sphere1(self, rows)


class TestSphereSpreadShape(unittest.TestCase):
    def test_two_player_healthy_multi_sphere_spread_seeds_1_through_10(self) -> None:
        for seed in range(1, 11):
            with self.subTest(seed=seed):
                multiworld = _generate(2, {"district_restriction_type": 1}, seed=seed)
                spheres = _reachable_spheres(self, multiworld)
                self.assertGreaterEqual(len(spheres), 3)
                sphere1_names = {loc.name for loc in spheres[0]}
                self.assertNotIn("Victory", sphere1_names)
                _assert_not_blanket_sphere1(self, _token_spheres(multiworld))
                multiworld.spoiler.create_playthrough(create_paths=False)
                self.assertIn("Victory", str(multiworld.spoiler.playthrough))
