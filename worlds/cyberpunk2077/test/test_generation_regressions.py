"""Comprehensive regression and optimization tests for Cyberpunk 2077 generation."""

from __future__ import annotations

import random
import unittest
from argparse import Namespace
from collections import deque
from collections.abc import Callable, Sequence
from typing import Any
from unittest.mock import patch

from BaseClasses import CollectionState, ItemClassification, Location, LocationProgressType, MultiWorld
from Fill import balance_multiworld_progression, distribute_items_restrictive
from Options import StartInventoryPool
from test.general import setup_multiworld
from worlds.adventure import AdventureWorld
from worlds.alttp import ALTTPWorld
from worlds.AutoWorld import World, call_all
from worlds.checksfinder import ChecksFinderWorld
from worlds.generic.Rules import exclusion_rules, locality_rules

from .. import Cyberpunk2077World
from ..items import BASE_ID as ITEM_BASE_ID
from ..items import FILLER_ITEM_NAMES, TRAP_ITEM_NAMES, ItemCategory, item_table
from ..locations import (
    BASE_ID as LOCATION_BASE_ID,
)
from ..locations import (
    LocationCategory,
    LocationData,
    _is_published_location,
    location_id_to_display_name,
    location_id_to_name,
    location_name_groups,
    location_name_to_id,
    location_table,
)
from ..options import DistrictRestrictionType, get_gated_major_districts
from ..rules import (
    _EMPTY_DNF,
    BASE_TAROT_DISTRICT_COUNTS,
    PrereqAny,
    Prerequisite,
    _build_region_requirement_compiler,
    _get_required_side_quest_locations,
    _set_victory_rule,
    get_active_location_prerequisites,
)

ALL_OPTIONAL_CHECKS_OFF: dict[str, Any] = {
    "include_gigs": 0,
    "include_tarot": 0,
    "include_cyber_psycho_sighting": 0,
    "include_ncpd_hustles": 0,
    "include_minor_quests": 0,
    "vendor_sanity": 0,
    "include_phantom_liberty_dlc": 0,
}

ALL_VENDOR_SUBTYPES_ON: dict[str, Any] = {
    "vendor_sanity": 1,
    "vendor_ripperdocs": 1,
    "vendor_gunsmiths": 1,
    "vendor_clothing": 1,
    "vendor_melee": 1,
    "vendor_netrunners": 1,
}

BASE_DISTRICTS: tuple[str, ...] = (
    "Westbrook",
    "City Center",
    "Heywood",
    "Santo Domingo",
    "Pacifica",
    "Badlands",
)


def _generate_multiworld(
    world_types: Sequence[type[World]],
    options_per_player: Sequence[dict[str, Any]],
    seed: int = 1,
) -> MultiWorld:
    """Run full Main.py-equivalent generation through post-fill and finalization."""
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
        world_excluded: set[str] = set()
        for location_name in world.options.priority_locations.value:
            try:
                location = multiworld.get_location(location_name, player)
            except KeyError:
                continue
            if location.progress_type != LocationProgressType.EXCLUDED:
                location.progress_type = LocationProgressType.PRIORITY
            else:
                world_excluded.add(location_name)
        world.options.priority_locations.value -= world_excluded

    if multiworld.players > 1:
        locality_rules(multiworld)

    call_all(multiworld, "connect_entrances")
    call_all(multiworld, "generate_basic")
    call_all(multiworld, "pre_fill")
    distribute_items_restrictive(multiworld, "swap")
    call_all(multiworld, "post_fill")
    if multiworld.players > 1:
        balance_multiworld_progression(multiworld)
    if hasattr(World, "finalize_multiworld"):
        call_all(multiworld, "finalize_multiworld")
    return multiworld


def _reachable_spheres(test: unittest.TestCase, multiworld: MultiWorld) -> list[set[Location]]:
    spheres = list(multiworld.get_spheres())
    test.assertTrue(spheres)
    test.assertTrue(all(spheres), f"Unexpected unreachable locations in spheres: {spheres}")
    return spheres


def _assert_fulfills_accessibility(test: unittest.TestCase, multiworld: MultiWorld) -> None:
    locations = set(multiworld.get_locations())
    state = CollectionState(multiworld)
    while locations:
        sphere = {loc for loc in locations if loc.can_reach(state)}
        test.assertTrue(sphere, f"Unreachable locations remain: {locations}")
        for location in sphere:
            if location.item is not None:
                state.collect(location.item, True, location)
        locations -= sphere
    test.assertTrue(multiworld.has_beaten_game(state))

    unplaced = [item for item in multiworld.itempool if item.location is None]
    test.assertEqual(unplaced, [], f"Unplaced items remained after fill: {unplaced}")
    for player in multiworld.player_ids:
        if multiworld.game[player] == Cyberpunk2077World.game:
            real_locs = [loc for loc in multiworld.get_locations(player) if loc.address is not None]
            test.assertTrue(all(loc.item is not None for loc in real_locs))


def _collect_items_into_state(world: Cyberpunk2077World, state: CollectionState, item_names: Sequence[str]) -> None:
    for item_name in item_names:
        state.collect(world.create_item(item_name), prevent_sweep=True)


class TestSphere1DefaultRegression(unittest.TestCase):
    def test_default_district_restriction_is_enabled(self) -> None:
        self.assertEqual(DistrictRestrictionType.default, 1)
        multiworld = setup_multiworld([Cyberpunk2077World], seed=1)
        self.assertEqual(multiworld.worlds[1].options.district_restriction_type.value, 1)

    def test_default_options_produce_multi_sphere_progression(self) -> None:
        for players in (1, 2):
            with self.subTest(players=players):
                multiworld = _generate_multiworld(
                    [Cyberpunk2077World for _ in range(players)],
                    [{} for _ in range(players)],
                    seed=1,
                )
                _assert_fulfills_accessibility(self, multiworld)
                spheres = _reachable_spheres(self, multiworld)
                self.assertGreaterEqual(len(spheres), 3)
                sphere1_names = {loc.name for loc in spheres[0]}
                self.assertNotIn("Victory", sphere1_names)

                token_spheres = [
                    sphere_idx
                    for sphere_idx, sphere in enumerate(spheres, 1)
                    for loc in sphere
                    if loc.item is not None and loc.item.name.endswith(" Access Token")
                ]
                self.assertTrue(token_spheres)
                self.assertFalse(all(sphere_idx == 1 for sphere_idx in token_spheres))

                multiworld.spoiler.create_playthrough(create_paths=False)
                playthrough_text = str(multiworld.spoiler.playthrough)
                self.assertIn(" Access Token", playthrough_text)
                self.assertIn("Victory", playthrough_text)


class TestItemPoolParityAndOverflow(unittest.TestCase):
    def test_presets_have_exact_parity_and_zero_overflow(self) -> None:
        presets: tuple[tuple[str, dict[str, Any], int], ...] = (
            ("main_only", {**ALL_OPTIONAL_CHECKS_OFF}, 26),
            ("main_cyberpsychos", {**ALL_OPTIONAL_CHECKS_OFF, "include_cyber_psycho_sighting": 1}, 43),
            ("main_tarot", {**ALL_OPTIONAL_CHECKS_OFF, "include_tarot": 1}, 48),
            ("main_minor", {**ALL_OPTIONAL_CHECKS_OFF, "include_minor_quests": 1}, 74),
            ("main_gigs", {**ALL_OPTIONAL_CHECKS_OFF, "include_gigs": 1}, 98),
            ("all_side_quests_opt_off", {**ALL_OPTIONAL_CHECKS_OFF, "completion_goal": 1}, 71),
            ("pl_only", {"completion_goal": 2}, 17),
            ("pl_only_trap5", {"completion_goal": 2, "enable_traps": 1, "trap_amount": 5}, 17),
            (
                "pl_only_weapon_passes",
                {
                    "completion_goal": 2,
                    "weapon_restriction_type": 2,
                    "weapon_restrict_pistol": 1,
                    "weapon_restrict_rifle": 1,
                    "weapon_restrict_melee": 1,
                },
                17,
            ),
        )

        for label, options, expected_locs in presets:
            with self.subTest(preset=label):
                multiworld = setup_multiworld(
                    [Cyberpunk2077World],
                    steps=("generate_early", "create_regions", "create_items", "set_rules"),
                    options=[options],
                    seed=1,
                )
                total_locations = sum(
                    1 for loc in multiworld.get_locations(1) if loc.address is not None
                )
                self.assertEqual(total_locations, expected_locs)
                self.assertEqual(len(multiworld.itempool), total_locations)
                pool_names = [item.name for item in multiworld.itempool]

                if label == "pl_only_trap5":
                    trap_count = sum(1 for name in pool_names if item_table[name].category == ItemCategory.TRAP)
                    self.assertEqual(trap_count, 15)
                elif label == "pl_only_weapon_passes":
                    self.assertIn("Pistol Weapon Pass", pool_names)
                    self.assertIn("Rifle Weapon Pass", pool_names)
                    self.assertIn("Melee Weapon Pass", pool_names)

                full_multiworld = _generate_multiworld([Cyberpunk2077World], [options], seed=1)
                _assert_fulfills_accessibility(self, full_multiworld)


class TestQuickhacksIsolation(unittest.TestCase):
    def test_quick_hacks_disabled_produces_zero_quickhacks(self) -> None:
        options = {
            "completion_goal": 1,
            "include_phantom_liberty_dlc": 1,
            "include_gigs": 1,
            "include_tarot": 1,
            "include_cyber_psycho_sighting": 1,
            "include_minor_quests": 1,
            **ALL_VENDOR_SUBTYPES_ON,
            "quick_hacks_as_items": 0,
        }
        multiworld = setup_multiworld([Cyberpunk2077World], options=[options], seed=1)
        world = multiworld.worlds[1]
        quickhacks_in_pool = [
            item for item in multiworld.itempool if item_table[item.name].category == ItemCategory.QUICKHACK
        ]
        self.assertEqual(quickhacks_in_pool, [])

        for _ in range(200):
            filler_name = world.get_filler_item_name()
            self.assertNotEqual(item_table[filler_name].category, ItemCategory.QUICKHACK)

    def test_quick_hacks_enabled_never_exceeds_76_via_filler_leak(self) -> None:
        options = {
            "completion_goal": 1,
            "include_phantom_liberty_dlc": 1,
            "include_gigs": 1,
            "include_tarot": 1,
            "include_cyber_psycho_sighting": 1,
            "include_minor_quests": 1,
            **ALL_VENDOR_SUBTYPES_ON,
            "quick_hacks_as_items": 1,
        }
        multiworld = setup_multiworld([Cyberpunk2077World], options=[options], seed=1)
        world = multiworld.worlds[1]
        quickhack_count = sum(
            1 for item in multiworld.itempool if item_table[item.name].category == ItemCategory.QUICKHACK
        )
        self.assertEqual(quickhack_count, 76)
        self.assertLessEqual(quickhack_count, 76)

        for _ in range(200):
            filler_name = world.get_filler_item_name()
            self.assertIn(filler_name, FILLER_ITEM_NAMES)
            self.assertNotEqual(item_table[filler_name].category, ItemCategory.QUICKHACK)


class TestOopsAllTraps(unittest.TestCase):
    def test_oops_all_traps_with_heavy_excluded_checks(self) -> None:
        options = {
            "completion_goal": 1,
            "include_phantom_liberty_dlc": 1,
            "include_gigs": 1,
            "include_tarot": 1,
            "include_cyber_psycho_sighting": 1,
            "include_minor_quests": 1,
            **ALL_VENDOR_SUBTYPES_ON,
            "weapon_restriction_type": 2,
            "weapon_restrict_pistol": 1,
            "weapon_restrict_melee": 1,
            "oops_all_traps": 1,
        }
        multiworld = _generate_multiworld([Cyberpunk2077World], [options], seed=1)
        world = multiworld.worlds[1]
        _assert_fulfills_accessibility(self, multiworld)

        pool_names = [item.name for item in multiworld.itempool]
        tokens = [name for name in pool_names if item_table[name].category == ItemCategory.DISTRICT_TOKEN]
        passes = [name for name in pool_names if item_table[name].category == ItemCategory.WEAPON_PASS]
        self.assertEqual(len(tokens), 7)
        self.assertEqual(sorted(passes), ["Melee Weapon Pass", "Pistol Weapon Pass"])

        for name in pool_names:
            data = item_table[name]
            if data.category in (ItemCategory.DISTRICT_TOKEN, ItemCategory.WEAPON_PASS):
                continue
            self.assertEqual(data.category, ItemCategory.TRAP, f"Unexpected non-trap item {name}")
            self.assertNotEqual(data.category, ItemCategory.QUICKHACK)
            self.assertFalse(data.classification & ItemClassification.useful)
            self.assertNotIn(name, FILLER_ITEM_NAMES)

        for _ in range(50):
            self.assertIn(world.get_filler_item_name(), TRAP_ITEM_NAMES)


class TestQuartzBanditAndLocationGroups(unittest.TestCase):
    def test_archer_bandit_exists_and_is_multi_region(self) -> None:
        bandit_data = location_table["archer_bandit"]
        self.assertEqual(bandit_data.display_name, "Quartz 'Bandit'")
        self.assertEqual(bandit_data.regions, ("Santo Domingo", "Westbrook"))
        self.assertEqual(bandit_data.parent_region, "Santo Domingo")

        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[{"district_restriction_type": 1}],
            seed=1,
        )
        world = multiworld.worlds[1]
        bandit_loc = multiworld.get_location("Quartz 'Bandit'", 1)
        self.assertEqual(bandit_loc.parent_region.name, "Santo Domingo")

        # City Center + Santo Domingo opens Santo Domingo region, but Quartz 'Bandit'
        # also requires Westbrook.
        state = CollectionState(multiworld)
        _collect_items_into_state(world, state, ("City Center Access Token", "Santo Domingo Access Token"))
        self.assertTrue(multiworld.get_region("Santo Domingo", 1).can_reach(state))
        self.assertFalse(bandit_loc.can_reach(state))

        _collect_items_into_state(world, state, ("Westbrook Access Token",))
        self.assertTrue(bandit_loc.can_reach(state))

    def test_rancho_coronado_not_in_location_name_groups(self) -> None:
        self.assertNotIn("Rancho Coronado", location_name_groups)
        self.assertIn("Quartz 'Bandit'", location_name_groups["Santo Domingo"])
        self.assertIn("Quartz 'Bandit'", location_name_groups["Westbrook"])


class TestTarotKeysAndCapacityRules(unittest.TestCase):
    def test_dlc_tarot_keys_23_through_26_and_ids(self) -> None:
        for idx, count in enumerate(range(23, 27), start=219):
            key = f"ap_tarot_{count}"
            display_name = f"Collected {count} Tarot"
            self.assertEqual(location_table[key].display_name, display_name)
            self.assertEqual(location_table[key].code, idx)
            self.assertEqual(location_name_to_id[display_name], LOCATION_BASE_ID + idx)

    def test_tarot_capacity_watson_only_vs_all_state_non_dlc(self) -> None:
        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[{"district_restriction_type": 1, "include_tarot": 1, "include_phantom_liberty_dlc": 0}],
            seed=1,
        )
        world = multiworld.worlds[1]

        empty_state = CollectionState(multiworld)
        for count in range(1, 6):
            self.assertTrue(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(empty_state))
        for count in range(6, 23):
            self.assertFalse(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(empty_state))

        westbrook_state = CollectionState(multiworld)
        _collect_items_into_state(world, westbrook_state, ("Westbrook Access Token",))
        for count in range(1, 10):
            self.assertTrue(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(westbrook_state))
        self.assertFalse(multiworld.get_location("Collected 10 Tarot", 1).can_reach(westbrook_state))

        all_state = multiworld.get_all_state()
        for count in range(1, 23):
            self.assertTrue(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(all_state))

    def test_tarot_capacity_all_state_with_dlc(self) -> None:
        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[{"district_restriction_type": 1, "include_tarot": 1, "include_phantom_liberty_dlc": 1}],
            seed=1,
        )
        world = multiworld.worlds[1]

        empty_state = CollectionState(multiworld)
        for count in range(6, 27):
            self.assertFalse(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(empty_state))

        base_only_state = CollectionState(multiworld)
        _collect_items_into_state(world, base_only_state, tuple(f"{d} Access Token" for d in BASE_DISTRICTS))
        for count in range(1, 23):
            self.assertTrue(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(base_only_state))
        for count in range(23, 27):
            self.assertFalse(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(base_only_state))

        all_state = multiworld.get_all_state()
        for count in range(1, 27):
            self.assertTrue(multiworld.get_location(f"Collected {count} Tarot", 1).can_reach(all_state))

    def test_tarot_6_through_22_kept_out_of_sphere_1(self) -> None:
        multiworld = _generate_multiworld([Cyberpunk2077World], [{"include_tarot": 1}], seed=1)
        spheres = _reachable_spheres(self, multiworld)
        sphere1_names = {loc.name for loc in spheres[0]}
        for count in range(6, 23):
            self.assertNotIn(f"Collected {count} Tarot", sphere1_names)


class TestZenMasterAndNewPrerequisites(unittest.TestCase):
    def test_zen_master_softlock_prevention_and_chain(self) -> None:
        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[{"district_restriction_type": 1, "include_minor_quests": 1}],
            seed=1,
        )
        world = multiworld.worlds[1]
        edges = get_active_location_prerequisites(world)
        self.assertEqual(edges["Stairway To Heaven"], "Imagine")
        self.assertEqual(edges["Poem Of The Atoms"], "Stairway To Heaven")
        self.assertEqual(edges["Meetings Along The Edge"], "Poem Of The Atoms")

        # City Center alone opens Imagine, NOT Meetings Along The Edge.
        city_center_only = CollectionState(multiworld)
        _collect_items_into_state(world, city_center_only, ("City Center Access Token",))
        self.assertTrue(multiworld.get_location("Imagine", 1).can_reach(city_center_only))
        self.assertFalse(multiworld.get_location("Meetings Along The Edge", 1).can_reach(city_center_only))

        # City Center + Heywood unlocks Stairway To Heaven, still not Meetings Along The Edge.
        city_and_heywood = CollectionState(multiworld)
        _collect_items_into_state(world, city_and_heywood, ("City Center Access Token", "Heywood Access Token"))
        self.assertTrue(multiworld.get_location("Stairway To Heaven", 1).can_reach(city_and_heywood))
        self.assertFalse(multiworld.get_location("Meetings Along The Edge", 1).can_reach(city_and_heywood))

        # Adding Westbrook unlocks Poem Of The Atoms -> Meetings Along The Edge.
        all_zen = CollectionState(multiworld)
        _collect_items_into_state(
            world,
            all_zen,
            ("City Center Access Token", "Heywood Access Token", "Westbrook Access Token"),
        )
        self.assertTrue(multiworld.get_location("Meetings Along The Edge", 1).can_reach(all_zen))

    def test_beat_on_the_brat_and_big_race_and_main_and_prologue_prerequisites(self) -> None:
        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[{"completion_goal": 1, "district_restriction_type": 1, "include_minor_quests": 1}],
            seed=1,
        )
        world = multiworld.worlds[1]
        edges = get_active_location_prerequisites(world)

        self.assertEqual(
            edges["Beat on the Brat"],
            (
                "Beat on the Brat: Kabuki",
                "Beat on the Brat: Arroyo",
                "Beat on the Brat: The Glen",
                "Beat on the Brat: Rancho Coronado",
            ),
        )
        self.assertEqual(
            edges["The Beast in Me: The Big Race"],
            (
                "The Beast in Me: Badlands",
                "The Beast in Me: City Center",
                "The Beast in Me: Santo Domingo",
            ),
        )
        self.assertEqual(edges["Main - Never Fade Away"], "Main - I Walk the Line")
        self.assertEqual(edges["Heroes"], "Main - Playing for Time")
        self.assertEqual(edges["Prologue - The Rescue"], "Lifepath Chosen")
        self.assertEqual(edges["Prologue - The Ripperdoc"], "Prologue - The Rescue")
        self.assertEqual(edges["Prologue - The Ride"], "Prologue - The Ripperdoc")
        self.assertEqual(edges["Prologue - The Pickup"], "Prologue - The Ride")
        self.assertEqual(edges["Prologue - The Information"], "Prologue - The Ride")
        self.assertEqual(edges["Prologue - The Heist"], ("Prologue - The Pickup", "Prologue - The Information"))
        self.assertEqual(edges["Prologue - Love Like Fire"], "Prologue - The Heist")

        # Main - Never Fade Away cannot be reached via Pacifica alone without Judy/Voodoo chain districts.
        pacifica_only_path = CollectionState(multiworld)
        _collect_items_into_state(
            world,
            pacifica_only_path,
            ("City Center Access Token", "Heywood Access Token", "Pacifica Access Token"),
        )
        self.assertTrue(multiworld.get_region("Pacifica", 1).can_reach(pacifica_only_path))
        self.assertFalse(multiworld.get_location("Main - Never Fade Away", 1).can_reach(pacifica_only_path))

        # Beat on the Brat cannot be reached without Santo Domingo (Arroyo & Rancho Coronado).
        no_santo = CollectionState(multiworld)
        _collect_items_into_state(
            world,
            no_santo,
            ("City Center Access Token", "Heywood Access Token", "Pacifica Access Token"),
        )
        self.assertFalse(multiworld.get_location("Beat on the Brat", 1).can_reach(no_santo))
        _collect_items_into_state(world, no_santo, ("Santo Domingo Access Token",))
        self.assertTrue(multiworld.get_location("Beat on the Brat", 1).can_reach(no_santo))

        # The Beast in Me: The Big Race needs Badlands, City Center, Santo Domingo, and Westbrook.
        missing_badlands = CollectionState(multiworld)
        _collect_items_into_state(
            world,
            missing_badlands,
            ("Westbrook Access Token", "City Center Access Token", "Santo Domingo Access Token"),
        )
        self.assertFalse(multiworld.get_location("The Beast in Me: The Big Race", 1).can_reach(missing_badlands))
        _collect_items_into_state(world, missing_badlands, ("Badlands Access Token",))
        self.assertTrue(multiworld.get_location("The Beast in Me: The Big Race", 1).can_reach(missing_badlands))


class TestAllSideQuestsEndingSideQuestsAndGroups(unittest.TestCase):
    def test_location_name_groups_include_tarot_and_ending_side_quests(self) -> None:
        self.assertIn("Tarot", location_name_groups)
        self.assertEqual(len(location_name_groups["Tarot"]), 26)
        for count in range(1, 27):
            self.assertIn(f"Collected {count} Tarot", location_name_groups["Tarot"])

        ending_side_quests = [
            data.display_name
            for data in location_table.values()
            if data.category == LocationCategory.ENDING_SIDE_QUEST and not data.retired
        ]
        self.assertEqual(
            set(ending_side_quests),
            {
                "Riders on the Storm",
                "With a Little Help from My Friends",
                "Queen of the Highway",
                "Chippin' In",
                "Blistering Love",
            },
        )
        for name in ending_side_quests:
            self.assertIn(name, location_name_groups["Side Quests"])

    def test_all_side_quests_goal_requires_panam_and_rogue_arcs_in_victory(self) -> None:
        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[{"completion_goal": 1, "district_restriction_type": 1}],
            seed=1,
        )
        world = multiworld.worlds[1]
        required_side = set(_get_required_side_quest_locations(world, 1))
        for arc_check in (
            "Riders on the Storm",
            "With a Little Help from My Friends",
            "Queen of the Highway",
            "Chippin' In",
            "Blistering Love",
        ):
            self.assertIn(arc_check, required_side)

        # Isolate ENDING_SIDE_QUEST contributions inside _set_victory_rule to verify
        # Panam's arc (Badlands) and Rogue's arc (Westbrook/City Center/Heywood/Santo Domingo)
        # directly gate Victory even if Ending Reached were unrestricted.
        location_cache = multiworld.regions.location_cache[1]
        compile_dnf = _build_region_requirement_compiler(
            location_cache=location_cache,
            active_edges=get_active_location_prerequisites(world),
            gated_major_districts=set(get_gated_major_districts(world.options)),
        )
        panam_and_rogue = {
            "Riders on the Storm",
            "With a Little Help from My Friends",
            "Queen of the Highway",
            "Chippin' In",
            "Blistering Love",
        }
        _set_victory_rule(
            world,
            1,
            lambda name: compile_dnf(name) if name in panam_and_rogue else _EMPTY_DNF,
        )
        victory = multiworld.get_location("Victory", 1)

        # Without Badlands (Panam's arc), Victory is unreachable.
        missing_badlands = CollectionState(multiworld)
        _collect_items_into_state(
            world,
            missing_badlands,
            tuple(f"{d} Access Token" for d in BASE_DISTRICTS if d != "Badlands"),
        )
        self.assertFalse(victory.can_reach(missing_badlands))

        # Without City Center (needed for Rogue's arc via Search and Destroy), Victory is unreachable.
        missing_city_center = CollectionState(multiworld)
        _collect_items_into_state(
            world,
            missing_city_center,
            tuple(f"{d} Access Token" for d in BASE_DISTRICTS if d != "City Center"),
        )
        self.assertFalse(victory.can_reach(missing_city_center))

        all_base = CollectionState(multiworld)
        _collect_items_into_state(world, all_base, tuple(f"{d} Access Token" for d in BASE_DISTRICTS))
        self.assertTrue(victory.can_reach(all_base))


class TestMetadataAndRegions(unittest.TestCase):
    def test_item_metadata_and_id_mappings(self) -> None:
        district_tokens = [
            (name, data) for name, data in item_table.items() if data.category == ItemCategory.DISTRICT_TOKEN
        ]
        self.assertEqual(len(district_tokens), 7)
        for name, data in district_tokens:
            self.assertTrue(data.classification & ItemClassification.progression, name)
            self.assertFalse(data.classification & ItemClassification.skip_balancing, name)

        self.assertTrue(item_table["Dogtown Access Token"].dlc_only)
        self.assertEqual(item_table["Tier 5 Quickhack Component"].classification, ItemClassification.useful)
        self.assertEqual(ITEM_BASE_ID, 2077000)

        non_dlc = setup_multiworld([Cyberpunk2077World], options=[{"include_phantom_liberty_dlc": 0}], seed=1)
        self.assertNotIn("Dogtown Access Token", {item.name for item in non_dlc.itempool})

        for dlc_flag in (0, 1):
            mw = setup_multiworld([Cyberpunk2077World], options=[{"include_phantom_liberty_dlc": dlc_flag}], seed=1)
            region_names = {region.name for region in mw.get_regions(1)}
            for empty_region in ("Afterlife", "Orbital Station", "Morro Rock"):
                self.assertNotIn(empty_region, region_names)

        self.assertEqual(
            location_table["VendorCheck_BlsInaSe5Melee_2"].progress_type,
            LocationProgressType.EXCLUDED,
        )

        published = [data for data in location_table.values() if _is_published_location(data)]
        self.assertEqual(len(location_id_to_display_name), len(published))
        self.assertEqual(location_id_to_display_name, location_id_to_name)
        for data in published:
            assert data.code is not None
            full_id = LOCATION_BASE_ID + data.code
            self.assertEqual(location_id_to_display_name[full_id], data.display_name)
            self.assertEqual(location_name_to_id[data.display_name], full_id)


def _build_reference_oracle(
    *,
    location_cache: dict[str, Location],
    loc_data_by_display: dict[str, LocationData],
    reachable_regions: set[str],
    active_edges: dict[str, Prerequisite],
    required_side: list[str],
    dlc_enabled: bool,
) -> Callable[[str], bool]:
    memo: dict[str, bool] = {}

    def ref_can_reach(name: str) -> bool:
        cached = memo.get(name)
        if cached is not None:
            return cached
        if name == "Victory":
            res = ref_can_reach("Ending Reached") and all(ref_can_reach(sq) for sq in required_side)
            memo[name] = res
            return res

        loc_obj = location_cache[name]
        if loc_obj.parent_region is None or loc_obj.parent_region.name not in reachable_regions:
            memo[name] = False
            return False
        loc_data = loc_data_by_display.get(name)
        if loc_data is not None and any(r not in reachable_regions for r in loc_data.regions):
            memo[name] = False
            return False

        if name.startswith("Collected ") and name.endswith(" Tarot"):
            req_count = int(name.split()[1])
            capacity = sum(cnt for district, cnt in BASE_TAROT_DISTRICT_COUNTS if district in reachable_regions)
            if ref_can_reach("Point of No Return - Nocturne Op55N1"):
                capacity += 2
            if dlc_enabled and "Dogtown" in reachable_regions:
                capacity += 4
            if capacity < req_count:
                memo[name] = False
                return False

        prereq = active_edges.get(name)
        if prereq is None:
            res = True
        elif isinstance(prereq, str):
            res = ref_can_reach(prereq)
        elif isinstance(prereq, tuple):
            res = all(ref_can_reach(dep) for dep in prereq)
        elif isinstance(prereq, PrereqAny):
            res = any(ref_can_reach(dep) for dep in prereq.names)
        else:
            raise TypeError(prereq)
        memo[name] = res
        return res

    return ref_can_reach


class TestCompiledRulePerformanceAndEquivalence(unittest.TestCase):
    def test_victory_can_reach_call_count_budget(self) -> None:
        multiworld = setup_multiworld(
            [Cyberpunk2077World],
            options=[
                {
                    "completion_goal": 1,
                    "include_phantom_liberty_dlc": 1,
                    "district_restriction_type": 1,
                }
            ],
            seed=1,
        )
        all_state = multiworld.get_all_state()
        all_state.stale[1] = True
        victory = multiworld.get_location("Victory", 1)
        with patch.object(Location, "can_reach", autospec=True, side_effect=Location.can_reach) as spy:
            self.assertTrue(victory.can_reach(all_state))
        self.assertLessEqual(spy.call_count, 10)

    def test_compiled_rules_match_recursive_prerequisites_across_all_64_token_subsets(self) -> None:
        configs = (
            {"completion_goal": 1, "include_phantom_liberty_dlc": 0, "district_restriction_type": 1},
            {
                "completion_goal": 1,
                "include_phantom_liberty_dlc": 1,
                "district_restriction_type": 1,
                **ALL_VENDOR_SUBTYPES_ON,
            },
        )
        loc_data_by_display = {data.display_name: data for data in location_table.values() if not data.retired}

        for config in configs:
            dlc_enabled = bool(config["include_phantom_liberty_dlc"])
            multiworld = setup_multiworld([Cyberpunk2077World], options=[config], seed=1)
            world = multiworld.worlds[1]
            region_cache = multiworld.regions.region_cache[1]
            location_cache = multiworld.regions.location_cache[1]
            active_edges = get_active_location_prerequisites(world)
            required_side = _get_required_side_quest_locations(world, 1)
            dogtown_states = (False, True) if dlc_enabled else (False,)

            for dogtown_unlocked in dogtown_states:
                for mask in range(64):
                    owned = {district for idx, district in enumerate(BASE_DISTRICTS) if mask & (1 << idx)}
                    if dogtown_unlocked:
                        owned.add("Dogtown")

                    state = CollectionState(multiworld)
                    _collect_items_into_state(world, state, tuple(f"{d} Access Token" for d in sorted(owned)))

                    # Independent BFS over region graph using only token ownership.
                    reachable_regions = {"Menu", "Watson"}
                    queue = deque([region_cache["Watson"]])
                    while queue:
                        current = queue.popleft()
                        for exit_edge in current.exits:
                            target = exit_edge.connected_region
                            if target is None or target.name in reachable_regions:
                                continue
                            if target.name != "Watson" and target.name not in owned:
                                continue
                            reachable_regions.add(target.name)
                            queue.append(target)

                    ref_can_reach = _build_reference_oracle(
                        location_cache=location_cache,
                        loc_data_by_display=loc_data_by_display,
                        reachable_regions=reachable_regions,
                        active_edges=active_edges,
                        required_side=required_side,
                        dlc_enabled=dlc_enabled,
                    )
                    for loc in multiworld.get_locations(1):
                        actual = loc.can_reach(state)
                        expected = ref_can_reach(loc.name)
                        self.assertEqual(
                            actual,
                            expected,
                            f"Rule mismatch dlc={dlc_enabled} dogtown={dogtown_unlocked} mask={mask:#x} loc={loc.name}",
                        )


class TestMultiSizeMultiworldMatrix(unittest.TestCase):
    def test_multi_size_mixed_multiworlds(self) -> None:
        cp_profiles: list[dict[str, Any]] = [
            {},
            {"completion_goal": 1},
            {"include_phantom_liberty_dlc": 1, "vendor_sanity": 1, "vendor_ripperdocs": 1},
            {
                "weapon_restriction_type": 2,
                "weapon_restrict_pistol": 1,
                "weapon_restrict_melee": 1,
                "quick_hacks_as_items": 0,
            },
            {"oops_all_traps": 1, "include_gigs": 0},
            {"completion_goal": 2},
        ]

        matrix: tuple[tuple[str, list[type[World]], list[dict[str, Any]]], ...] = (
            ("1P", [Cyberpunk2077World], [cp_profiles[0]]),
            ("2P_CP_CP", [Cyberpunk2077World, Cyberpunk2077World], [cp_profiles[0], cp_profiles[1]]),
            ("2P_CP_ALTTP", [Cyberpunk2077World, ALTTPWorld], [cp_profiles[0], {}]),
            (
                "4P",
                [Cyberpunk2077World, Cyberpunk2077World, ALTTPWorld, ChecksFinderWorld],
                [cp_profiles[0], cp_profiles[1], {}, {}],
            ),
            (
                "8P",
                [Cyberpunk2077World] * 4 + [ALTTPWorld] * 2 + [ChecksFinderWorld] * 2,
                cp_profiles[:4] + [{}] * 4,
            ),
            (
                "16P",
                [Cyberpunk2077World] * 6 + [ALTTPWorld] * 4 + [ChecksFinderWorld] * 4 + [AdventureWorld] * 2,
                cp_profiles + [{}] * 10,
            ),
        )

        for label, world_types, options_per_player in matrix:
            with self.subTest(config=label):
                multiworld = _generate_multiworld(world_types, options_per_player, seed=1)
                _assert_fulfills_accessibility(self, multiworld)
                spheres = _reachable_spheres(self, multiworld)
                self.assertGreaterEqual(len(spheres), 3)

                sphere1_names_by_player = {
                    player: {loc.name for loc in spheres[0] if loc.player == player}
                    for player in multiworld.player_ids
                }
                for player in multiworld.player_ids:
                    if multiworld.game[player] != Cyberpunk2077World.game:
                        continue
                    world = multiworld.worlds[player]
                    if not get_gated_major_districts(world.options):
                        continue
                    self.assertNotIn("Victory", sphere1_names_by_player[player])
                    token_spheres = [
                        sphere_idx
                        for sphere_idx, sphere in enumerate(spheres, 1)
                        for loc in sphere
                        if (
                            loc.item is not None
                            and loc.item.player == player
                            and loc.item.name.endswith(" Access Token")
                        )
                    ]
                    self.assertTrue(token_spheres)
                    self.assertFalse(all(sphere_idx == 1 for sphere_idx in token_spheres))
