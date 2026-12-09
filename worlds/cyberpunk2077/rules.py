"""
Cyberpunk 2077 Access Rules
"""

from collections import deque
from collections.abc import Callable, Iterable
from dataclasses import dataclass
from typing import TYPE_CHECKING, TypeAlias

from BaseClasses import CollectionState, Location
from worlds.generic.Rules import add_rule, set_rule

from .locations import (
    JACKSON_PLAINS_GUNSMITH_STALL_2_KEYS,
    JACKSON_PLAINS_RIPPERDOC_STALL_2_KEYS,
    LocationCategory,
    LocationData,
    location_table,
)
from .options import (
    CompletionGoal,
    get_gated_major_districts,
    has_effective_phantom_liberty_dlc,
    is_goal_phantom_liberty_only,
    is_major_district_token_gated,
)
from .regions import MAJOR_DISTRICT_TOKEN_REQUIREMENTS, SUBDISTRICT_TOKEN_REQUIREMENTS

if TYPE_CHECKING:
    from . import Cyberpunk2077World


@dataclass(frozen=True)
class PrereqAny:
    """Represents an OR dependency over location names."""

    names: tuple[str, ...]


Prerequisite: TypeAlias = str | tuple[str, ...] | PrereqAny
DNF: TypeAlias = frozenset[frozenset[str]]
_EMPTY_CLAUSE: frozenset[str] = frozenset()
_EMPTY_DNF: DNF = frozenset({_EMPTY_CLAUSE})


def any_of(*names: str) -> PrereqAny:
    return PrereqAny(tuple(names))


# Firestarter splits the PL finale into Reed vs Songbird paths; only one branch is
# playable per run, so "Who Wants to Live Forever" needs any one of the three splits.
# Shared between the base (mixed DLC) and PL-only goal graphs.
WHO_WANTS_TO_LIVE_FOREVER_PREREQUISITE: Prerequisite = any_of(
    "PL - Split Quest 1",
    "PL - Split Quest 2",
    "PL - Split Quest 3",
)

# Overlay prerequisites used in normal (non-PL-only) goals.
BASE_LOCATION_PREREQUISITES: dict[str, Prerequisite] = {
    "Point of No Return - Nocturne Op55N1": (
        "Main - Transmission",
        "Main - Life During Wartime",
        "Main - Search and Destroy",
    ),
    "Ending Reached": "Point of No Return - Nocturne Op55N1",
    "Phantom Liberty - Who Wants to Live Forever": WHO_WANTS_TO_LIVE_FOREVER_PREREQUISITE,
}

# Side chains now live on LocationData.prerequisite and apply in all goals.
SIDE_QUEST_GOAL_PREREQUISITES: dict[str, Prerequisite] = {}

# Phantom Liberty-only questline requirements. This overlays (rather than replaces)
# the LocationData-derived chain: the PL-only pool has no base-game checks, so
# "Phantom Liberty - Phantom Liberty" is re-gated on Lifepath Chosen instead of the
# full wiki AND-list used in the base goal (see LocationData.prerequisite in
# locations.py for the in-game requirements of q300).
PHANTOM_LIBERTY_ONLY_PREREQUISITES: dict[str, Prerequisite] = {
    "Phantom Liberty - Phantom Liberty": "Lifepath Chosen",
    "Phantom Liberty - Who Wants to Live Forever": WHO_WANTS_TO_LIVE_FOREVER_PREREQUISITE,
    "Ending Reached": "Phantom Liberty - Who Wants to Live Forever",
}


def _collect_location_prerequisites() -> dict[str, Prerequisite]:
    """Collect per-location prerequisite edges from LocationData rows."""
    edges: dict[str, Prerequisite] = {}
    for data in location_table.values():
        if data.retired or data.code is None or data.prerequisite is None:
            continue
        edges[data.display_name] = data.prerequisite
    return edges


# Stable exported prerequisite catalog for tests and debugging.
LOCATION_PREREQUISITES: dict[str, dict[str, Prerequisite]] = {
    "base": {**_collect_location_prerequisites(), **BASE_LOCATION_PREREQUISITES},
    "all_side_quests": SIDE_QUEST_GOAL_PREREQUISITES,
    "phantom_liberty_only": {**_collect_location_prerequisites(), **PHANTOM_LIBERTY_ONLY_PREREQUISITES},
}

_LOCATION_DATA_BY_DISPLAY_NAME: dict[str, LocationData] = {
    data.display_name: data
    for data in location_table.values()
    if not data.retired
}

# Internal ``location_table`` keys ``VendorCheck_*`` (sorted for stable slot_data order).
# Archipelago Location.name is each row's ``display_name``; rules and slot_data resolve that from here.
VENDOR_CHECK_INTERNAL_KEYS = tuple(
    sorted(
        (
            name
            for name, data in location_table.items()
            if data.category == LocationCategory.VENDOR and data.code is not None and not data.retired
        ),
        key=lambda name: (location_table[name].display_name, name),
    )
)

BASE_TAROT_DISTRICT_COUNTS: tuple[tuple[str, int], ...] = (
    ("Watson", 5),
    ("Westbrook", 4),
    ("City Center", 2),
    ("Heywood", 3),
    ("Santo Domingo", 2),
    ("Pacifica", 1),
    ("Badlands", 3),
)
_BASE_TAROT_DISTRICT_COUNT_MAP: dict[str, int] = dict(BASE_TAROT_DISTRICT_COUNTS)


def set_rules(world: "Cyberpunk2077World") -> None:
    """Set region entrance, location, Tarot capacity, and victory rules."""
    player = world.player

    _apply_region_entrance_rules(world, player)

    location_cache = world.multiworld.regions.location_cache[player]
    gated_major_districts = set(get_gated_major_districts(world.options))
    active_edges = get_active_location_prerequisites(world)

    compile_dnf = _build_region_requirement_compiler(
        location_cache=location_cache,
        active_edges=active_edges,
        gated_major_districts=gated_major_districts,
    )

    for loc_name, loc_obj in location_cache.items():
        if loc_name == "Victory":
            continue
        compiled = compile_dnf(loc_name)
        parent_name = loc_obj.parent_region.name if loc_obj.parent_region is not None else ""
        if parent_name in gated_major_districts:
            stripped = _minimize_dnf(clause - {parent_name} for clause in compiled)
        else:
            stripped = compiled
        if _EMPTY_CLAUSE in stripped:
            continue
        _apply_dnf_rule(loc_obj, stripped, player)

    if (
        bool(world.options.include_tarot.value)
        and gated_major_districts
        and not is_goal_phantom_liberty_only(world.options)
    ):
        _apply_tarot_rules(world, player, gated_major_districts, compile_dnf)

    _set_victory_rule(world, player, compile_dnf)

    world.multiworld.completion_condition[player] = lambda state: state.has("Victory", player)


def _apply_region_entrance_rules(world: "Cyberpunk2077World", player: int) -> None:
    region_cache = world.multiworld.regions.region_cache[player]

    for region_name, token_name in MAJOR_DISTRICT_TOKEN_REQUIREMENTS:
        region = region_cache.get(region_name)
        if region is None or not is_major_district_token_gated(world.options, region_name):
            continue
        for entrance in region.entrances:
            set_rule(entrance, lambda state, token=token_name, p=player: state.has(token, p))

    # Subdistrict tokens are only meaningful when their parent major district is also token-gated.
    if world.options.restrict_by_sub_district:
        for region_name, parent_region, parent_token, subdistrict_token in SUBDISTRICT_TOKEN_REQUIREMENTS:
            region = region_cache.get(region_name)
            if region is None or not is_major_district_token_gated(world.options, parent_region):
                continue
            for entrance in region.entrances:
                set_rule(
                    entrance,
                    lambda state, major=parent_token, sub=subdistrict_token, p=player: (
                        state.has(major, p) and state.has(sub, p)
                    ),
                )


def _completion_goal(world: "Cyberpunk2077World") -> int:
    return int(world.options.completion_goal.value)


def _get_goal_location_prerequisites(world: "Cyberpunk2077World") -> dict[str, Prerequisite]:
    goal = _completion_goal(world)
    if goal == CompletionGoal.option_complete_only_phantom_liberty_questline:
        return dict(LOCATION_PREREQUISITES["phantom_liberty_only"])

    return dict(LOCATION_PREREQUISITES["base"])


def get_active_location_prerequisites(world: "Cyberpunk2077World") -> dict[str, Prerequisite]:
    """
    Return active location prerequisite edges for the configured world/options.

    This mirrors the rule application behavior and filters out prerequisite rules
    for locations not present in the generated location set.
    """
    player = world.player
    edges = _get_goal_location_prerequisites(world)
    edges.update(_get_vendor_location_prerequisites(world))
    return {
        location_name: required
        for location_name, required in edges.items()
        if _location_exists(world, player, location_name)
    }


def _minimize_dnf(clauses: Iterable[frozenset[str]]) -> DNF:
    ordered = sorted(set(clauses), key=lambda clause: (len(clause), sorted(clause)))
    minimal: list[frozenset[str]] = []
    for clause in ordered:
        if any(existing <= clause for existing in minimal):
            continue
        minimal.append(clause)
    return frozenset(minimal)


def _dnf_and(left: DNF, right: DNF) -> DNF:
    if not left or not right:
        return frozenset()
    if left == _EMPTY_DNF:
        return right
    if right == _EMPTY_DNF:
        return left
    return _minimize_dnf(c1 | c2 for c1 in left for c2 in right)


def _dnf_or(branches: Iterable[DNF]) -> DNF:
    return _minimize_dnf(clause for branch in branches for clause in branch)


def _sort_dnf_clauses(dnf: DNF) -> tuple[tuple[str, ...], ...]:
    return tuple(sorted((tuple(sorted(clause)) for clause in dnf), key=lambda clause: (len(clause), clause)))


def _build_region_requirement_compiler(
    *,
    location_cache: dict[str, Location],
    active_edges: dict[str, Prerequisite],
    gated_major_districts: set[str],
) -> Callable[[str], DNF]:
    memo: dict[str, DNF] = {}
    visiting: set[str] = set()

    def compile_dnf(loc_name: str) -> DNF:
        cached = memo.get(loc_name)
        if cached is not None:
            return cached
        if loc_name in visiting:
            return frozenset()

        visiting.add(loc_name)

        direct_set: set[str] = set()
        loc_data = _LOCATION_DATA_BY_DISPLAY_NAME.get(loc_name)
        if loc_data is not None:
            for region_name in loc_data.regions:
                if region_name in gated_major_districts:
                    direct_set.add(region_name)

        loc_obj = location_cache.get(loc_name)
        if loc_obj is not None and loc_obj.parent_region is not None:
            parent_name = loc_obj.parent_region.name
            if parent_name in gated_major_districts:
                direct_set.add(parent_name)

        direct = frozenset(direct_set)
        required = active_edges.get(loc_name)

        if required is None:
            result = frozenset({direct})
        elif isinstance(required, str):
            parent_dnf = compile_dnf(required)
            result = _minimize_dnf(clause | direct for clause in parent_dnf) if direct else parent_dnf
        elif isinstance(required, tuple):
            acc: DNF = frozenset({direct})
            for dep in required:
                acc = _dnf_and(acc, compile_dnf(dep))
            result = acc
        else:
            combined = _dnf_or(compile_dnf(dep) for dep in required.names)
            result = _minimize_dnf(clause | direct for clause in combined) if direct else combined

        visiting.remove(loc_name)
        memo[loc_name] = result
        return result

    return compile_dnf


def _apply_dnf_rule(spot: Location, dnf: DNF, player: int) -> None:
    if not dnf:
        set_rule(spot, lambda _state: False)
        return

    sorted_clauses = _sort_dnf_clauses(dnf)
    if len(sorted_clauses) == 1:
        clause = sorted_clauses[0]
        if len(clause) == 1:
            req_region = clause[0]
            set_rule(spot, lambda state, r=req_region, p=player: state.can_reach_region(r, p))
        else:
            set_rule(
                spot,
                lambda state, regions=clause, p=player: all(
                    state.can_reach_region(r, p) for r in regions
                ),
            )
        return

    set_rule(
        spot,
        lambda state, clauses=sorted_clauses, p=player: any(
            all(state.can_reach_region(r, p) for r in clause) for clause in clauses
        ),
    )


def _make_tarot_capacity_rule(
    *,
    required: int,
    player: int,
    fixed_cap: int,
    dynamic_districts: tuple[tuple[str, int], ...],
    nocturne_clauses: tuple[tuple[str, ...], ...],
    nocturne_bonus: int,
    include_dogtown: bool,
) -> Callable[[CollectionState], bool]:
    def _tarot_rule(state: CollectionState) -> bool:
        total = fixed_cap
        for district, count in dynamic_districts:
            if state.can_reach_region(district, player):
                total += count
                if total >= required:
                    return True
        if nocturne_bonus and any(
            all(state.can_reach_region(r, player) for r in clause) for clause in nocturne_clauses
        ):
            total += nocturne_bonus
            if total >= required:
                return True
        if include_dogtown and state.can_reach_region("Dogtown", player):
            total += 4
        return total >= required

    return _tarot_rule


def _apply_tarot_rules(
    world: "Cyberpunk2077World",
    player: int,
    gated_major_districts: set[str],
    compile_dnf: Callable[[str], DNF],
) -> None:
    region_cache = world.multiworld.regions.region_cache[player]
    location_cache = world.multiworld.regions.location_cache[player]

    # Determine which base open-world districts are reachable from Watson without
    # crossing any gated district (e.g. Badlands is non-gated yet unreachable at
    # start if both Westbrook and City Center are gated).
    sphere1_base_districts: set[str] = {"Watson"}
    watson_region = region_cache.get("Watson")
    if watson_region is not None:
        queue = deque([watson_region])
        while queue:
            current = queue.popleft()
            for exit_edge in current.exits:
                target = exit_edge.connected_region
                if (
                    target is not None
                    and target.name in _BASE_TAROT_DISTRICT_COUNT_MAP
                    and target.name not in gated_major_districts
                    and target.name not in sphere1_base_districts
                ):
                    sphere1_base_districts.add(target.name)
                    queue.append(target)

    fixed_cap = sum(
        count for district, count in BASE_TAROT_DISTRICT_COUNTS if district in sphere1_base_districts
    )
    dynamic_districts = tuple(
        (district, count) for district, count in BASE_TAROT_DISTRICT_COUNTS if district not in sphere1_base_districts
    )

    nocturne_name = "Point of No Return - Nocturne Op55N1"
    nocturne_clauses: tuple[tuple[str, ...], ...] = ()
    nocturne_bonus = 0
    if nocturne_name in location_cache:
        nocturne_dnf = compile_dnf(nocturne_name)
        if _EMPTY_CLAUSE in nocturne_dnf:
            fixed_cap += 2
        else:
            nocturne_clauses = _sort_dnf_clauses(nocturne_dnf)
            nocturne_bonus = 2

    include_dogtown = has_effective_phantom_liberty_dlc(world.options) and "Dogtown" in region_cache

    for count in range(1, 27):
        if count <= fixed_cap:
            continue
        loc = location_cache.get(f"Collected {count} Tarot")
        if loc is None:
            continue
        rule = _make_tarot_capacity_rule(
            required=count,
            player=player,
            fixed_cap=fixed_cap,
            dynamic_districts=dynamic_districts,
            nocturne_clauses=nocturne_clauses,
            nocturne_bonus=nocturne_bonus,
            include_dogtown=include_dogtown,
        )
        if count >= 23:
            add_rule(loc, rule)
        else:
            set_rule(loc, rule)


def _set_victory_rule(
    world: "Cyberpunk2077World",
    player: int,
    compile_dnf: Callable[[str], DNF],
) -> None:
    victory_location = world.multiworld.regions.location_cache[player]["Victory"]
    victory_dnf = compile_dnf("Ending Reached")

    if _completion_goal(world) == CompletionGoal.option_complete_any_ending_w_all_side_quests:
        for loc_name in _get_required_side_quest_locations(world, player):
            victory_dnf = _dnf_and(victory_dnf, compile_dnf(loc_name))

    if _EMPTY_CLAUSE in victory_dnf:
        return
    _apply_dnf_rule(victory_location, victory_dnf, player)


def _get_vendor_location_prerequisites(world: "Cyberpunk2077World") -> dict[str, Prerequisite]:
    if not bool(world.options.vendor_sanity.value):
        return {}

    subtype_option_map = {
        "ripperdoc": world.options.vendor_ripperdocs,
        "gunsmith": world.options.vendor_gunsmiths,
        "clothing": world.options.vendor_clothing,
        "melee": world.options.vendor_melee,
        "netrunner": world.options.vendor_netrunners,
    }
    camp_move_stall_2_keys = frozenset(JACKSON_PLAINS_RIPPERDOC_STALL_2_KEYS) | frozenset(
        JACKSON_PLAINS_GUNSMITH_STALL_2_KEYS
    )
    edges: dict[str, Prerequisite] = {}
    for internal_key in VENDOR_CHECK_INTERNAL_KEYS:
        loc_data = location_table[internal_key]
        subtype = loc_data.vendor_subtype
        if subtype and not subtype_option_map.get(subtype):
            continue
        # Jackson Plains Stall 2 vendors only exist post-camp-move, which requires
        # completing Panam's side-quest chain (capstone "Queen of the Highway").
        if internal_key in camp_move_stall_2_keys:
            edges[loc_data.display_name] = ("Prologue - The Ripperdoc", "Queen of the Highway")
            continue
        edges[loc_data.display_name] = "Prologue - The Ripperdoc"
    return edges


def _get_required_side_quest_locations(world: "Cyberpunk2077World", player: int) -> list[str]:
    """Collect included SIDE_QUEST / ENDING_SIDE_QUEST / DLC_SIDE checks for all-side-quests goal."""
    location_cache = world.multiworld.regions.location_cache[player]
    dlc_enabled = has_effective_phantom_liberty_dlc(world.options)
    required: list[str] = []

    for data in location_table.values():
        if data.retired or data.display_name not in location_cache:
            continue
        if data.category in (LocationCategory.SIDE_QUEST, LocationCategory.ENDING_SIDE_QUEST):
            required.append(data.display_name)
        elif data.category == LocationCategory.DLC_SIDE and dlc_enabled:
            required.append(data.display_name)

    return required


def _location_exists(world: "Cyberpunk2077World", player: int, location_name: str) -> bool:
    return location_name in world.multiworld.regions.location_cache[player]


# ===== HELPER FUNCTIONS =====
# These are utility functions to make rule creation easier

def has_item(state: CollectionState, item_name: str, player: int) -> bool:
    """
    Check if the player has collected a specific item.

    Args:
        state: The collection state to check
        item_name: Name of the item to check for
        player: Player ID

    Returns:
        True if the player has the item, False otherwise
    """
    return state.has(item_name, player)


def has_all_items(state: CollectionState, item_names: list[str], player: int) -> bool:
    """
    Check if the player has ALL of the specified items.

    Args:
        state: The collection state to check
        item_names: List of item names to check for
        player: Player ID

    Returns:
        True if the player has all items, False otherwise
    """
    return state.has_all(item_names, player)


def has_any_items(state: CollectionState, item_names: list[str], player: int) -> bool:
    """
    Check if the player has ANY of the specified items.

    Args:
        state: The collection state to check
        item_names: List of item names to check for
        player: Player ID

    Returns:
        True if the player has any of the items, False otherwise
    """
    return state.has_any(item_names, player)


def has_item_count(state: CollectionState, item_name: str, count: int, player: int) -> bool:
    """
    Check if the player has a specific number of an item.

    Useful for items that can be collected multiple times.

    Args:
        state: The collection state to check
        item_name: Name of the item to check for
        count: Required number of that item
        player: Player ID

    Returns:
        True if the player has at least 'count' of the item, False otherwise
    """
    return state.count(item_name, player) >= count
