# Breath Link fork: versions

This fork adds Breath Link to [247Tossing/cyberpunk_archipelago](https://github.com/247Tossing/cyberpunk_archipelago).

Releases are named `<upstream version>-breathlink.<n>`:

- `<upstream version>` is the upstream release the fork is based on. It matches `world_version` in `worlds/cyberpunk2077/archipelago.json`, which must stay three integers.
- `<n>` goes up by one for each fork release, and restarts at 1 when the fork moves to a new upstream version.

Tags have no `v` prefix on purpose: `v*` tags trigger the upstream release workflow, which rejects a tag that differs from `world_version`.

`main` mirrors upstream. The fork's changes are on `feature/breath-link`.

## 0.7.7-breathlink.1

Based on upstream v0.7.7, for game version 2.50.

- New YAML option `breath_link` (off by default).
- Running out of stamina sends a Breath Link; receiving one empties V's stamina.
- At most one Breath Link is sent every 3 seconds, and a received one is never sent back.
- A Breath Link received while the game is paused applies when it resumes.
