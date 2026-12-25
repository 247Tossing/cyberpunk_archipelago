"""
Cyberpunk 2077 Archipelago World Implementation

This file defines the main World class for Cyberpunk 2077, which manages the
randomization logic for this game in the Archipelago multiworld system.

The World class handles:
- Generating regions (game areas) and locations (item checks)
- Creating the item pool that gets distributed across all players
- Setting access rules that determine item/location requirements
- Providing player-specific configuration options
"""

from typing import Any, ClassVar

from BaseClasses import (
    Item,
    ItemClassification,
    MultiWorld,
    Tutorial,
)
from worlds.AutoWorld import WebWorld, World

from .items import (
    FILLER_ITEM_NAMES,
    TRAP_ITEM_NAMES,
    Cyberpunk2077Item,
    ItemCategory,
    item_name_groups,
    item_name_to_id,
    item_table,
)
from .locations import location_name_groups, location_name_to_id, location_table
from .options import (
    Cyberpunk2077Options,
    DistrictRestrictionType,
    WeaponRestrictionType,
    apply_token_locality_options,
    cyberpunk_option_groups,
    district_restriction_active,
    get_gated_major_district_mask,
    has_effective_phantom_liberty_dlc,
    is_goal_phantom_liberty_only,
    is_major_district_token_gated,
)
from .regions import create_regions
from .rules import VENDOR_CHECK_INTERNAL_KEYS, set_rules


def _vendor_stock_parts_from_check_name(location_name: str) -> tuple[str, int] | None:
    """Parse `VendorCheck_<vendor>_<slot>` into (`vendor`, `slot`)."""
    prefix = "VendorCheck_"
    if not location_name.startswith(prefix):
        return None

    tail = location_name[len(prefix):]
    vendor_key, separator, slot_text = tail.rpartition("_")
    if separator != "_" or not vendor_key or not slot_text.isdigit():
        return None

    return vendor_key, int(slot_text)


class Cyberpunk2077Web(WebWorld):
    """
    Web interface configuration for Cyberpunk 2077.

    Defines the visual theme and documentation links shown on the
    Archipelago web interface for this game.
    """
    theme = "stone"  # Visual theme for the web interface (options: dirt, grass, ice, jungle, ocean, partyTime, stone)

    # Option groups organize player-facing options on the WebHost
    option_groups = cyberpunk_option_groups

    tutorials: ClassVar[list[Tutorial]] = [Tutorial(
        "Multiworld Setup Guide",
        "A guide to setting up the Archipelago Cyberpunk 2077 client on your computer.",
        "English",
        "setup_en.md",
        "setup/en",
        ["247Tossing"],
    )]


class Cyberpunk2077World(World):
    """
    Main World class for Cyberpunk 2077.

    This class defines how the game integrates with Archipelago's randomization system.
    It handles world generation, item creation, and access logic for a single player slot.

    Each player in a multiworld gets their own instance of this class, which manages
    their specific randomization settings and generated world state.
    """

    # ===== REQUIRED CLASS ATTRIBUTES =====
    # These class-level attributes define core properties of this world

    game: str = "Cyberpunk 2077"  # Game name - must match across all files
    web = Cyberpunk2077Web()  # Web interface configuration

    # Player options - configured via YAML file
    options_dataclass = Cyberpunk2077Options
    options: Cyberpunk2077Options  # Populated with player's chosen settings during generation

    # Base ID for items/locations
    # Archipelago assigns each game a unique ID range in separate item and location ID namespaces.
    # Both items and locations start at 2077000 (full ID = base_id + code).
    base_id = 2077000

    # Minimum client version required to play this world
    # Format: (major, minor, patch) tuple
    # The client checks this during connection to ensure compatibility
    required_client_version = (0, 1, 0)

    # ===== ITEM AND LOCATION MAPPINGS =====
    # These dictionaries map human-readable names to numeric IDs for network communication

    # Maps item names to their unique IDs
    item_name_to_id = item_name_to_id

    # Maps location names to their unique IDs
    location_name_to_id = location_name_to_id

    # Optional: Group items/locations by category for easier YAML configuration
    item_name_groups = item_name_groups
    location_name_groups = location_name_groups

    # ===== INSTANCE ATTRIBUTES =====
    # Mapping from weapon pass item name to the corresponding player option attribute
    WEAPON_PASS_OPTION_MAP: ClassVar[dict[str, str]] = {
        "Pistol Weapon Pass": "weapon_restrict_pistol",
        "Shotgun Weapon Pass": "weapon_restrict_shotgun",
        "Sniper Weapon Pass": "weapon_restrict_sniper",
        "LMG Weapon Pass": "weapon_restrict_lmg",
        "Rifle Weapon Pass": "weapon_restrict_rifle",
        "Melee Weapon Pass": "weapon_restrict_melee",
        "SMG Weapon Pass": "weapon_restrict_smg",
    }

    # Mapping from district token item name to the corresponding player option attribute
    DISTRICT_TOKEN_OPTION_MAP: ClassVar[dict[str, str]] = {
        "Westbrook Access Token": "district_restrict_westbrook",
        "City Center Access Token": "district_restrict_city_center",
        "Heywood Access Token": "district_restrict_heywood",
        "Santo Domingo Access Token": "district_restrict_santo_domingo",
        "Pacifica Access Token": "district_restrict_pacifica",
        "Badlands Access Token": "district_restrict_badlands",
        "Dogtown Access Token": "district_restrict_dogtown",
    }

    DISTRICT_TOKEN_REGION_MAP: ClassVar[dict[str, str]] = {
        "Westbrook Access Token": "Westbrook",
        "City Center Access Token": "City Center",
        "Heywood Access Token": "Heywood",
        "Santo Domingo Access Token": "Santo Domingo",
        "Pacifica Access Token": "Pacifica",
        "Badlands Access Token": "Badlands",
        "Dogtown Access Token": "Dogtown",
    }

    SUBDISTRICT_TOKEN_PARENT_MAP: ClassVar[dict[str, str]] = {
        "Westbrook Japantown Access Token": "Westbrook",
        "Westbrook Charter Hill Access Token": "Westbrook",
        "Westbrook North Oak Access Token": "Westbrook",
        "City Center Corpo Plaza Access Token": "City Center",
        "City Center Downtown Access Token": "City Center",
        "Heywood Wellsprings Access Token": "Heywood",
        "Heywood The Glen Access Token": "Heywood",
        "Heywood Vista Del Rey Access Token": "Heywood",
        "Santo Domingo Arroyo Access Token": "Santo Domingo",
        "Santo Domingo Rancho Coronado Access Token": "Santo Domingo",
        "Pacifica Coastview Access Token": "Pacifica",
        "Pacifica West Wind Estate Access Token": "Pacifica",
        "Badlands Biotechnica Flats Access Token": "Badlands",
        "Badlands Jackson Plains Access Token": "Badlands",
        "Badlands Laguna Bend Access Token": "Badlands",
        "Badlands Red Peaks Access Token": "Badlands",
        "Badlands Rocky Ridge Access Token": "Badlands",
        "Badlands Sierra Sonora Access Token": "Badlands",
        "Badlands SoCal Badlands Access Token": "Badlands",
        "Badlands Yucca Access Token": "Badlands",
        "Badlands Morro Rock Access Token": "Badlands",
    }

    def __init__(self, multiworld: MultiWorld, player: int):
        """
        Initialize a new Cyberpunk 2077 world for a player.

        Called once per player when setting up a multiworld game.
        Use this to initialize any custom state needed for generation.

        Args:
            multiworld: The MultiWorld instance managing all players
            player: This player's slot number (1-indexed)
        """
        super().__init__(multiworld, player)

    def generate_early(self) -> None:
        """
        Early generation phase - runs before region/item creation.

        Normalizes PL-only options and applies token/pass locality options
        before start inventory and region creation consume them.
        """
        # PL-only goal intentionally strips district token gameplay.
        # Keep the option values in sync before regions/items/rules consume them.
        if is_goal_phantom_liberty_only(self.options):
            self.options.district_restriction_type.value = DistrictRestrictionType.option_none
            self.options.restrict_by_sub_district.value = 0

        apply_token_locality_options(self)

    def create_regions(self) -> None:
        """
        Create all regions (game areas) and locations (item checks).

        The actual implementation is in regions.py for better organization.
        """
        create_regions(self)

    def create_items(self) -> None:
        """
        Create all items that will be placed in the multiworld.

        Populates the item pool using priority tiers so mandatory progression,
        explicit unlocks, traps, useful upgrades, progressive quickhacks, and
        filler always match the exact location count for every option preset.
        """
        total_locations = sum(
            1 for loc in self.multiworld.get_locations(self.player) if loc.address is not None
        )
        item_pool: list[Item] = []

        pl_only_goal = is_goal_phantom_liberty_only(self.options)
        effective_dlc_enabled = has_effective_phantom_liberty_dlc(self.options)
        oops_all_traps = bool(self.options.oops_all_traps.value)

        # Tier 1: Mandatory progression (active district and subdistrict tokens).
        for item_name, item_data in item_table.items():
            if item_data.code is None:
                continue
            if item_data.dlc_only and not effective_dlc_enabled:
                continue
            if item_data.category == ItemCategory.DISTRICT_TOKEN:
                region_name = self.DISTRICT_TOKEN_REGION_MAP.get(item_name)
                if not region_name or not is_major_district_token_gated(self.options, region_name):
                    continue
            elif item_data.category == ItemCategory.SUBDISTRICT_TOKEN:
                parent_region = self.SUBDISTRICT_TOKEN_PARENT_MAP.get(item_name)
                if (
                    not self.options.restrict_by_sub_district
                    or not parent_region
                    or not is_major_district_token_gated(self.options, parent_region)
                ):
                    continue
            else:
                continue

            item_pool.extend(self.create_item(item_name) for _ in range(item_data.quantity))

        if len(item_pool) > total_locations:
            item_pool = item_pool[:total_locations]

        # Tier 2: Explicit unlock items (weapon passes, included even in PL-only mode).
        if (
            int(self.options.weapon_restriction_type.value)
            == WeaponRestrictionType.option_requireMultiworldItem
            and len(item_pool) < total_locations
        ):
            for item_name, item_data in item_table.items():
                if len(item_pool) >= total_locations:
                    break
                if item_data.code is None or item_data.category != ItemCategory.WEAPON_PASS:
                    continue
                if item_data.dlc_only and not effective_dlc_enabled:
                    continue
                option_attr = self.WEAPON_PASS_OPTION_MAP.get(item_name)
                if not option_attr or not getattr(self.options, option_attr).value:
                    continue
                for _ in range(item_data.quantity):
                    if len(item_pool) >= total_locations:
                        break
                    item_pool.append(self.create_item(item_name))

        # Tier 3: Oops! All Traps! replaces all remaining slots with traps.
        if oops_all_traps:
            remaining = total_locations - len(item_pool)
            if remaining > 0:
                trap_names = [
                    name for name in TRAP_ITEM_NAMES
                    if not (item_table[name].dlc_only and not effective_dlc_enabled)
                ]
                full_rounds, remainder = divmod(remaining, len(trap_names))
                for _ in range(full_rounds):
                    for trap_name in trap_names:
                        item_pool.append(self.create_item(trap_name))
                for trap_name in self.random.sample(trap_names, remainder):
                    item_pool.append(self.create_item(trap_name))

            assert len(item_pool) == total_locations, (
                f"Expected {total_locations} items in pool, got {len(item_pool)}"
            )
            self.multiworld.itempool += item_pool
            return

        # Tier 4: Normal mode.
        # Traps: interleaved round-robin across trap types so small pools stay balanced.
        if self.options.enable_traps and len(item_pool) < total_locations:
            trap_names = [
                name for name in TRAP_ITEM_NAMES
                if not (item_table[name].dlc_only and not effective_dlc_enabled)
            ]
            trap_amount = int(self.options.trap_amount.value)
            for _ in range(trap_amount):
                for trap_name in trap_names:
                    if len(item_pool) >= total_locations:
                        break
                    item_pool.append(self.create_item(trap_name))
                if len(item_pool) >= total_locations:
                    break

        # Useful non-weapon-pass items (skip in PL-only mode).
        if not pl_only_goal and len(item_pool) < total_locations:
            for item_name, item_data in item_table.items():
                if len(item_pool) >= total_locations:
                    break
                if item_data.code is None:
                    continue
                if item_data.dlc_only and not effective_dlc_enabled:
                    continue
                if item_data.category == ItemCategory.WEAPON_PASS:
                    continue
                if item_data.classification & ItemClassification.progression:
                    continue
                if item_data.classification & ItemClassification.useful:
                    for _ in range(item_data.quantity):
                        if len(item_pool) >= total_locations:
                            break
                        item_pool.append(self.create_item(item_name))

        # Progressive Quickhacks: round-robin by tier (skip in PL-only mode).
        if self.options.quick_hacks_as_items and not pl_only_goal and len(item_pool) < total_locations:
            quickhack_entries = [
                (item_name, item_data.quantity)
                for item_name, item_data in item_table.items()
                if (
                    item_data.code is not None
                    and item_data.category == ItemCategory.QUICKHACK
                    and not (item_data.dlc_only and not effective_dlc_enabled)
                )
            ]
            max_tiers = max((qty for _, qty in quickhack_entries), default=0)
            for tier in range(max_tiers):
                remaining = total_locations - len(item_pool)
                if remaining <= 0:
                    break
                round_items = [name for name, qty in quickhack_entries if qty > tier]
                if len(round_items) > remaining:
                    self.random.shuffle(round_items)
                    round_items = round_items[:remaining]
                for item_name in round_items:
                    item_pool.append(self.create_item(item_name))

        # Base filler variety (1 of each non-quickhack filler) + random filler.
        remaining = total_locations - len(item_pool)
        if remaining > 0:
            filler_variety = [
                name for name in FILLER_ITEM_NAMES
                if not (item_table[name].dlc_only and not effective_dlc_enabled)
            ]
            if remaining < len(filler_variety):
                self.random.shuffle(filler_variety)
                filler_variety = filler_variety[:remaining]
            for item_name in filler_variety:
                item_pool.append(self.create_item(item_name))

            remaining = total_locations - len(item_pool)
            for _ in range(remaining):
                item_pool.append(self.create_item(self.get_filler_item_name()))

        assert len(item_pool) == total_locations, (
            f"Expected {total_locations} items in pool, got {len(item_pool)}"
        )
        self.multiworld.itempool += item_pool

    def get_filler_item_name(self) -> str:
        """
        Get a repeatable filler item name (or trap name under Oops! All Traps!).

        Returns a pure non-quickhack filler item in normal mode so Progressive
        Quickhacks never leak into filler replacements.
        """
        if self.options.oops_all_traps:
            return self.random.choice(TRAP_ITEM_NAMES)
        return self.random.choice(FILLER_ITEM_NAMES)

    def create_item(self, name: str) -> Item:
        """
        Factory method to create an item instance.

        Takes an item name and returns a configured Item object ready
        to be added to the item pool.

        Args:
            name: The item name (must exist in item_table)

        Returns:
            A new Cyberpunk2077Item instance with the correct properties
        """
        item_data = item_table[name]
        # Add base_id to item code to get the full Archipelago item ID
        # Event items (code=None) don't need base_id added
        item_code = self.base_id + item_data.code if item_data.code is not None else None
        return Cyberpunk2077Item(
            name,
            item_data.classification,
            item_code,
            self.player,
        )

    def create_event(self, name: str) -> Item:
        """
        Factory method to create an event item.

        Event items are used for internal logic during generation and never
        appear in the actual game. They represent in-game actions like completing
        quests or defeating bosses, and are used to create logical dependencies.

        Args:
            name: The event item name (must exist in item_table with code=None)

        Returns:
            A new Cyberpunk2077Item instance for the event (with code=None)
        """
        item_data = item_table[name]
        return Cyberpunk2077Item(
            name,
            item_data.classification,
            None,  # Events always have code=None
            self.player,
        )

    def set_rules(self) -> None:
        """
        Define access rules for regions and locations.

        The actual implementation is in rules.py for better organization.
        """
        set_rules(self)

    def fill_slot_data(self) -> dict[str, Any]:
        """
        Create data to send to the client when connecting.

        This data is sent to the client when a player connects to the multiworld.
        Use it to communicate world-specific settings, seed information, or
        custom configuration that the client needs to know.

        Returns:
            Dictionary of data to send to the client
        """
        # Return any data the client needs to know about this player's world
        # This data is accessible to the game bridge via self.slot_data
        slot_data: dict[str, Any] = {
            "world_version": 2,  # Version of your world implementation
            # Configuration options sent to RedScript client via slot_data
            "death_link": bool(self.options.death_link.value),
            "death_link_amnesty": int(self.options.death_link_amnesty.value),
            "breath_link": bool(self.options.breath_link.value),
            "completion_goal": int(self.options.completion_goal.value),
            "include_phantom_liberty_dlc": bool(has_effective_phantom_liberty_dlc(self.options)),
            # Weapon restriction settings
            # 0 = none (no restriction), 1 = cannotEquip (hard ban), 2 = requireMultiworldItem (pass-gated)
            "weapon_restriction_type": int(self.options.weapon_restriction_type.value),
            "weapon_restrict_pistol": bool(self.options.weapon_restrict_pistol.value),
            "weapon_restrict_melee": bool(self.options.weapon_restrict_melee.value),
            "weapon_restrict_rifle": bool(self.options.weapon_restrict_rifle.value),
            "weapon_restrict_sniper": bool(self.options.weapon_restrict_sniper.value),
            "weapon_restrict_lmg": bool(self.options.weapon_restrict_lmg.value),
            "weapon_restrict_shotgun": bool(self.options.weapon_restrict_shotgun.value),
            "weapon_restrict_smg": bool(self.options.weapon_restrict_smg.value),
            # District restriction settings
            "restrict_by_major_district": district_restriction_active(self.options),
            "restrict_by_sub_district": bool(self.options.restrict_by_sub_district.value),
            "district_token_gated_major_mask": get_gated_major_district_mask(self.options),
            # Vendor sanity settings
            "vendor_sanity": int(bool(self.options.vendor_sanity.value)),
            "vendor_sanity_stock": "",
            # TODO: Add skill_points_as_items option when implemented
            # "skill_points_as_items": bool(self.options.skill_points_as_items.value),
        }
        if bool(self.options.vendor_sanity.value):
            stock_records: list[str] = []
            for internal_key in VENDOR_CHECK_INTERNAL_KEYS:
                parsed = _vendor_stock_parts_from_check_name(internal_key)
                if parsed is None:
                    continue
                vendor_key, stock_index = parsed

                stock_item_name = "Unknown Item"
                stock_recipient_name = "Unknown Player"
                display_name = location_table[internal_key].display_name
                try:
                    location = self.multiworld.get_location(display_name, self.player)
                except KeyError:
                    # Location was not created for this seed (e.g. dlc_only vendors when PL is off).
                    continue
                if location.item is not None:
                    stock_item_name = location.item.name
                    stock_recipient_name = self.multiworld.get_player_name(location.item.player)

                safe_item_name = self._sanitize_vendor_stock_token(stock_item_name)
                safe_recipient_name = self._sanitize_vendor_stock_token(stock_recipient_name)
                stock_records.append(f"{vendor_key}:{stock_index}:{safe_item_name}:{safe_recipient_name}")

            slot_data["vendor_sanity_stock"] = ",".join(stock_records)

        return slot_data

    @staticmethod
    def _sanitize_vendor_stock_token(value: str) -> str:
        return value.replace(":", " ").replace(",", " ").strip()
