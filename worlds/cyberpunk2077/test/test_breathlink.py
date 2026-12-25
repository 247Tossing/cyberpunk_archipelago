from .bases import Cyberpunk2077TestBase


class TestBreathLinkEnabled(Cyberpunk2077TestBase):
    options = {"breath_link": 1}

    def test_slot_data_enables_only_breath_link(self) -> None:
        slot_data = self.world.fill_slot_data()
        self.assertIs(slot_data["breath_link"], True)
        self.assertIs(slot_data["death_link"], False)


class TestBreathLinkDefault(Cyberpunk2077TestBase):
    def test_slot_data_disabled_by_default(self) -> None:
        self.assertIs(self.world.fill_slot_data()["breath_link"], False)
