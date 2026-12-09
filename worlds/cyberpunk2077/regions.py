"""
Cyberpunk 2077 Region Definitions
"""

from typing import TYPE_CHECKING

from BaseClasses import Entrance, Region

from .locations import (
    JACKSON_PLAINS_GUNSMITH_STALL_2_KEYS,
    JACKSON_PLAINS_RIPPERDOC_STALL_2_KEYS,
    Cyberpunk2077Location,
    LocationCategory,
    location_table,
)
from .options import (
    has_effective_phantom_liberty_dlc,
    is_goal_all_side_quests,
    is_goal_phantom_liberty_only,
)

# TYPE_CHECKING is used for type hints without circular imports
# This allows us to reference Cyberpunk2077World for type hints without actually importing it
if TYPE_CHECKING:
    from . import Cyberpunk2077World


MAJOR_DISTRICT_TOKEN_REQUIREMENTS = (
    ("Westbrook", "Westbrook Access Token"),
    ("City Center", "City Center Access Token"),
    ("Heywood", "Heywood Access Token"),
    ("Santo Domingo", "Santo Domingo Access Token"),
    ("Pacifica", "Pacifica Access Token"),
    ("Badlands", "Badlands Access Token"),
    ("Dogtown", "Dogtown Access Token"),
)

SUBDISTRICT_TOKEN_REQUIREMENTS = (
    ("Westbrook - Japantown", "Westbrook", "Westbrook Access Token", "Westbrook Japantown Access Token"),
    ("Westbrook - Charter Hill", "Westbrook", "Westbrook Access Token", "Westbrook Charter Hill Access Token"),
    ("Westbrook - North Oak", "Westbrook", "Westbrook Access Token", "Westbrook North Oak Access Token"),
    ("City Center - Corpo Plaza", "City Center", "City Center Access Token", "City Center Corpo Plaza Access Token"),
    ("City Center - Downtown", "City Center", "City Center Access Token", "City Center Downtown Access Token"),
    ("Heywood - Wellsprings", "Heywood", "Heywood Access Token", "Heywood Wellsprings Access Token"),
    ("Heywood - The Glen", "Heywood", "Heywood Access Token", "Heywood The Glen Access Token"),
    ("Heywood - Vista del Rey", "Heywood", "Heywood Access Token", "Heywood Vista Del Rey Access Token"),
    ("Santo Domingo - Arroyo", "Santo Domingo", "Santo Domingo Access Token", "Santo Domingo Arroyo Access Token"),
    (
        "Santo Domingo - Rancho Coronado",
        "Santo Domingo",
        "Santo Domingo Access Token",
        "Santo Domingo Rancho Coronado Access Token",
    ),
    ("Pacifica - Coastview", "Pacifica", "Pacifica Access Token", "Pacifica Coastview Access Token"),
    ("Pacifica - West Wind Estate", "Pacifica", "Pacifica Access Token", "Pacifica West Wind Estate Access Token"),
    ("Badlands - Biotechnica Flats", "Badlands", "Badlands Access Token", "Badlands Biotechnica Flats Access Token"),
    ("Badlands - Jackson Plains", "Badlands", "Badlands Access Token", "Badlands Jackson Plains Access Token"),
    ("Badlands - Laguna Bend", "Badlands", "Badlands Access Token", "Badlands Laguna Bend Access Token"),
    ("Badlands - Red Peaks", "Badlands", "Badlands Access Token", "Badlands Red Peaks Access Token"),
    ("Badlands - Rocky Ridge", "Badlands", "Badlands Access Token", "Badlands Rocky Ridge Access Token"),
    ("Badlands - Sierra Sonora", "Badlands", "Badlands Access Token", "Badlands Sierra Sonora Access Token"),
    ("Badlands - SoCal Badlands", "Badlands", "Badlands Access Token", "Badlands SoCal Badlands Access Token"),
    ("Badlands - Yucca", "Badlands", "Badlands Access Token", "Badlands Yucca Access Token"),
    ("Badlands - Morro Rock", "Badlands", "Badlands Access Token", "Badlands Morro Rock Access Token"),
)


def _create_empty_region(world: "Cyberpunk2077World", region_name: str) -> Region:
    region = Region(region_name, world.player, world.multiworld)
    world.multiworld.regions.append(region)
    return region


def create_regions(world: "Cyberpunk2077World") -> None:
    """
    Create all regions for this world, populate their locations, and connect them.
    Access rules are applied separately during set_rules().
    """
    pl_only_goal = is_goal_phantom_liberty_only(world.options)
    effective_dlc_enabled = has_effective_phantom_liberty_dlc(world.options)
    side_quests_enabled = is_goal_all_side_quests(world.options)
    vendor_sanity_enabled = bool(world.options.vendor_sanity.value)
    subtype_option_map = {
        "ripperdoc": bool(world.options.vendor_ripperdocs.value),
        "gunsmith": bool(world.options.vendor_gunsmiths.value),
        "clothing": bool(world.options.vendor_clothing.value),
        "melee": bool(world.options.vendor_melee.value),
        "netrunner": bool(world.options.vendor_netrunners.value),
    }
    include_gigs = bool(world.options.include_gigs.value)
    include_tarot = bool(world.options.include_tarot.value)
    include_cyber_psycho = bool(world.options.include_cyber_psycho_sighting.value)
    include_ncpd_hustles = bool(world.options.include_ncpd_hustles.value)
    include_minor_quests = bool(world.options.include_minor_quests.value)

    # ===== CREATE MENU REGION =====
    # The Menu region is required by Archipelago.
    # Victory is created manually so its address stays None and filters properly.
    menu_region = _create_empty_region(world, "Menu")
    victory_location = Cyberpunk2077Location(
        world.player,
        "Victory",
        None,
        menu_region,
    )
    victory_location.place_locked_item(world.create_event("Victory"))
    menu_region.locations.append(victory_location)

    regions: dict[str, Region] = {"Menu": menu_region}

    # ===== CREATE MAIN DISTRICT REGIONS =====
    for district_name in (
        "Watson",
        "Westbrook",
        "City Center",
        "Heywood",
        "Santo Domingo",
        "Pacifica",
        "Badlands",
    ):
        regions[district_name] = _create_empty_region(world, district_name)

    # ===== CREATE SUBDISTRICT REGIONS (if restriction enabled) =====
    if world.options.restrict_by_sub_district:
        # Watson Subdistricts
        for subdistrict in ["Arasaka Waterfront", "Northside", "Little China", "Kabuki"]:
            regions[f"Watson - {subdistrict}"] = _create_empty_region(world, f"Watson - {subdistrict}")

        # Westbrook Subdistricts
        for subdistrict in ["Japantown", "North Oak", "Charter Hill"]:
            regions[f"Westbrook - {subdistrict}"] = _create_empty_region(world, f"Westbrook - {subdistrict}")

        # City Center Subdistricts
        for subdistrict in ["Downtown", "Corpo Plaza"]:
            regions[f"City Center - {subdistrict}"] = _create_empty_region(world, f"City Center - {subdistrict}")

        # Heywood Subdistricts
        for subdistrict in ["Wellsprings", "The Glen", "Vista del Rey"]:
            regions[f"Heywood - {subdistrict}"] = _create_empty_region(world, f"Heywood - {subdistrict}")

        # Santo Domingo Subdistricts
        for subdistrict in ["Arroyo", "Rancho Coronado"]:
            regions[f"Santo Domingo - {subdistrict}"] = _create_empty_region(world, f"Santo Domingo - {subdistrict}")

        # Pacifica Subdistricts
        for subdistrict in ["Coastview", "West Wind Estate"]:
            regions[f"Pacifica - {subdistrict}"] = _create_empty_region(world, f"Pacifica - {subdistrict}")

        # Badlands Subdistricts (9 total)
        badlands_subs = [
            "Biotechnica Flats",
            "Jackson Plains",
            "Laguna Bend",
            "Red Peaks",
            "Rocky Ridge",
            "Sierra Sonora",
            "SoCal Badlands",
            "Yucca",
            "Morro Rock",
        ]
        for subdistrict in badlands_subs:
            regions[f"Badlands - {subdistrict}"] = _create_empty_region(world, f"Badlands - {subdistrict}")

    # ===== CREATE DLC REGIONS (if DLC enabled) =====
    if effective_dlc_enabled:
        regions["Dogtown"] = _create_empty_region(world, "Dogtown")

    # ===== POPULATE LOCATIONS (single O(L) pass) =====
    pl_only_fixed_checks = {"Lifepath Chosen", "Ending Reached"}
    camp_move_stall_2_keys = frozenset(JACKSON_PLAINS_RIPPERDOC_STALL_2_KEYS) | frozenset(
        JACKSON_PLAINS_GUNSMITH_STALL_2_KEYS
    )

    for location_name, location_data in location_table.items():
        # Retired rows keep an insertion-order code slot but are not checks.
        if location_data.retired:
            continue
        if pl_only_goal:
            if (
                location_name not in pl_only_fixed_checks
                and not (location_data.dlc_only and location_data.category == LocationCategory.DLC_MAIN)
            ):
                continue
        if location_data.category == LocationCategory.VENDOR:
            if not vendor_sanity_enabled:
                continue
            subtype = location_data.vendor_subtype
            if subtype and not subtype_option_map.get(subtype):
                continue
            # Jackson Plains Stall 2 vendors only exist after Panam's side-quest chain
            # moves the Aldecaldos camp, so omit them when side quests are disabled.
            if location_name in camp_move_stall_2_keys and not side_quests_enabled:
                continue

        # Skip DLC locations if the player didn't enable them.
        if ("Dogtown" in location_data.regions or location_data.dlc_only) and not effective_dlc_enabled:
            continue
        # Skip location if the category is not enabled in the options.
        if (
            location_data.category
            in (LocationCategory.SIDE_QUEST, LocationCategory.DLC_SIDE, LocationCategory.ENDING_SIDE_QUEST)
            and not side_quests_enabled
        ):
            continue
        if location_data.category == LocationCategory.GIG and not include_gigs:
            continue
        if location_data.category == LocationCategory.TAROT and not include_tarot:
            continue
        if location_data.category == LocationCategory.CYBERPSYCHO and not include_cyber_psycho:
            continue
        if location_data.category == LocationCategory.NCPD_HUSTLE and not include_ncpd_hustles:
            continue
        if location_data.category == LocationCategory.MINOR_QUEST and not include_minor_quests:
            continue

        target_region = regions.get(location_data.parent_region)
        if target_region is None:
            raise ValueError(
                f"Location {location_name!r} ({location_data.display_name!r}) references unknown parent region "
                f"{location_data.parent_region!r}"
            )

        if location_data.code is None:
            event_location = Cyberpunk2077Location(
                world.player,
                location_name,
                None,
                target_region,
            )
            event_location.place_locked_item(world.create_event(location_name))
            target_region.locations.append(event_location)
            continue

        location = Cyberpunk2077Location(
            world.player,
            location_data.display_name,
            world.base_id + location_data.code,
            target_region,
        )
        location.progress_type = location_data.progress_type
        target_region.locations.append(location)

    # ===== CONNECT REGIONS =====
    connect_regions(menu_region, regions["Watson"], "New Game")

    # Watson connections
    connect_regions(regions["Watson"], regions["Westbrook"], "Watson to Westbrook")
    connect_regions(regions["Watson"], regions["City Center"], "Watson to City Center")

    # Watson Sub-Districts
    if world.options.restrict_by_sub_district:
        watson_subs = ["Watson - Arasaka Waterfront", "Watson - Northside", "Watson - Little China", "Watson - Kabuki"]
        for start in watson_subs:
            for end in watson_subs:
                if start != end:
                    connect_regions(regions[start], regions[end], f"{start} to {end}")

        # Bridge connections from Watson to other districts
        connect_regions(
            regions["Watson - Little China"],
            regions["City Center - Downtown"],
            "Little China to Downtown",
        )
        connect_regions(regions["Watson - Kabuki"], regions["Westbrook - Japantown"], "Kabuki to Japantown")

    # Westbrook connections
    connect_regions(regions["Westbrook"], regions["Watson"], "Westbrook to Watson")
    connect_regions(regions["Westbrook"], regions["City Center"], "Westbrook to City Center")
    connect_regions(regions["Westbrook"], regions["Heywood"], "Westbrook to Heywood")
    connect_regions(regions["Westbrook"], regions["Santo Domingo"], "Westbrook to Santo Domingo")
    connect_regions(regions["Westbrook"], regions["Badlands"], "Westbrook to Badlands")

    # City Center connections
    connect_regions(regions["City Center"], regions["Watson"], "City Center to Watson")
    connect_regions(regions["City Center"], regions["Westbrook"], "City Center to Westbrook")
    connect_regions(regions["City Center"], regions["Heywood"], "City Center to Heywood")

    # Heywood connections
    connect_regions(regions["Heywood"], regions["City Center"], "Heywood to City Center")
    connect_regions(regions["Heywood"], regions["Pacifica"], "Heywood to Pacifica")
    connect_regions(regions["Heywood"], regions["Santo Domingo"], "Heywood to Santo Domingo")

    # Santo Domingo connections
    connect_regions(regions["City Center"], regions["Santo Domingo"], "City Center to Santo Domingo")
    connect_regions(regions["Santo Domingo"], regions["City Center"], "Santo Domingo to City Center")
    connect_regions(regions["Santo Domingo"], regions["Heywood"], "Santo Domingo to Heywood")
    connect_regions(regions["Santo Domingo"], regions["Pacifica"], "Santo Domingo to Pacifica")
    connect_regions(regions["Santo Domingo"], regions["Badlands"], "Santo Domingo to Badlands")

    # Pacifica connections
    connect_regions(regions["Pacifica"], regions["City Center"], "Pacifica to City Center")
    connect_regions(regions["Pacifica"], regions["Heywood"], "Pacifica to Heywood")
    connect_regions(regions["Pacifica"], regions["Santo Domingo"], "Pacifica to Santo Domingo")

    # Badlands connections
    connect_regions(regions["Badlands"], regions["Westbrook"], "Badlands to Westbrook")
    connect_regions(regions["Badlands"], regions["Santo Domingo"], "Badlands to Santo Domingo")
    connect_regions(regions["Badlands"], regions["Pacifica"], "Badlands to Pacifica")

    # DLC Only Connections
    if effective_dlc_enabled:
        connect_regions(regions["Santo Domingo"], regions["Dogtown"], "Santo Domingo to Dogtown")
        connect_regions(regions["Dogtown"], regions["Santo Domingo"], "Dogtown to Santo Domingo")
        connect_regions(regions["Dogtown"], regions["Pacifica"], "Dogtown to Pacifica")
        connect_regions(regions["Pacifica"], regions["Dogtown"], "Pacifica to Dogtown")


def connect_regions(
    source: Region,
    target: Region,
    entrance_name: str,
) -> Entrance:
    """Create a one-way connection (entrance) from source to target."""
    entrance = Entrance(source.player, entrance_name, source)
    source.exits.append(entrance)
    entrance.connect(target)
    return entrance
