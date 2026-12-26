# mod-twow-autobalance for TortoiseWoW / Turtle WoW

![mod-twow-autobalance](mod-twow-autobalance.jpg)

Vanilla 1.12.1 port of **mod-autobalance** for **TortoiseWoW** and **Turtle WoW** (client 1.18.1.7272), extended with live **Difficulty Presets**, live `-3..+3` level shift & dynamic floor/ceiling overrides, and the companion **`Turtle_AutoBalance`** 1.12.1 addon.

---

## 1. Overview

`mod-twow-autobalance` dynamically adjusts dungeon and raid encounters for solo players, small parties, and raids (with or without `TortoiseBots` PlayerBots). It scales creature levels, health, mana, armor, damage, crowd-control duration, attack speed, visual scale, respawn timing, and rewards while keeping `tortoise-wow` and `TortoiseBots` completely untouched.

### Key Highlights
- **Non-Intrusive & Zero-SQL**: Uses native `UnitScript`, `PlayerScript`, `AllMapScript`, `WorldScript`, `LootScript`, and `AllCommandScript` hooks with zero core patches and no SQL migrations.
- **Six built-in difficulty presets**: Traveler, Adventurer (the default), Veteran, Heroic, Mythic and Mythic+. The addon uses the server preset catalog, including optional custom slots `4..9`.
- **Direct Vanilla-Aligned Rewards**: Presets apply their XP, Gold, Reputation, and fractional Extra Drop Chance multipliers directly without extra checkbox toggles (`Adventurer` = `1.00x` Normal Vanilla).
- **Live `-3` to `+3` Level Shift & Dynamic Floor/Ceiling**: Real-time creature level shift slider (`-3..+3`) and `Floor` (`0..5`) / `Ceiling` (`0..3`) overrides compatible with `mod-twow-item-level-scaling` (`ItemScaling.Dynamic.Floor.*` / `Ceiling.*` and `-3..+3` variance).
- **Dynamic Zero-Relog Switching**: Change presets, rates, or level controls mid-run without restarting the server or relogging; in-combat creatures defer stat mutations cleanly until combat exits.
- **Companion `Turtle_AutoBalance` 1.12.1 Addon**: Strict Lua 5.0 UI (`.ab` requests with `TW_AB` replies, compatible with protocol v2 and v3) opened via `/abui`, `/autobalance`, `/ab`, or the minimap button, with hover tooltips across every option and Live Tuning control.
- **PlayerBots (`TortoiseBots`) Compatible**: Headless bot weighting (`AutoBalance.CountBots`, `AutoBalance.BotWeight`) and automatic chat/packet suppression for bots.

---

## 2. Difficulty Presets & Level Controls

### Built-in presets

| ID | Preset | Mob health / damage | Boss health / damage | Mob / boss level offset |
|---|---|---|---|---|
| 0 | Traveler | 0.70? / 0.70? | 0.75? / 0.75? | ?2 / ?1 |
| 1 | Adventurer | 1.00? / 1.00? | 1.00? / 1.00? | Inherit |
| 2 | Veteran | 1.35? / 1.20? | 1.50? / 1.30? | +1 / +2 |
| 3 | Heroic | 1.85? / 1.45? | 2.15? / 1.65? | +2 / +3 |
| 10 | Mythic | 2.50? / 1.75? | 3.00? / 2.00? | +3 / +4 |
| 11 | Mythic+ | 3.50? / 2.45? | 4.20? / 2.80? | +4 / +5 |

These are preset multipliers. Instance population, configured stat modifiers, creature level and live overrides all contribute to the final stats. Custom slots retain IDs `4..9`. Mythic+ is a fixed AutoBalance preset with roughly five steps of 7% health and damage growth over Mythic. The tier order follows Blizzard's Dragonflight Season 4 progression, and the 7% step comes from The War Within Season 2. The multipliers are tuned for this module's Vanilla encounters. [Blizzard's dungeon progression](https://worldofwarcraft.blizzard.com/en-us/news/24072151/dragonflight-season-4-dungeon-changes-ahead) ? [Blizzard's Mythic+ scaling notes](https://worldofwarcraft.blizzard.com/en-us/news/24179386)

### Comparing presets and selecting a Mythic+ rank

The comparison panel shows the active and selected preset multipliers for normal mobs and bosses. Live overrides take precedence over the displayed preset values for their fields. Creature levels, instance population, and server stat modifiers also contribute to the final encounter stats.

Mythic+ rank 1 uses the Mythic+ values in the table. Ranks 2 through 10 add 7% to preset health and damage per step, compounded. Rank 10 uses about 1.84 times rank 1 health and damage. Rank selection is scoped to the current instance and follows the existing difficulty-change permissions and combat rules.

### Extra drop chance and guaranteed rolls

Fractional drop rates add a chance for one additional item. Extra boss rolls are a separate preset setting. Both can be configured per preset or adjusted in Live Tuning.

### Live `-3` to `+3` Level Shift & Dynamic Floor / Ceiling
- **Level Shift (`-3..+3`)** keeps the configured windows at `0`. Each positive or negative step translates both the skip window and the scaling window by one level. Creatures in a dungeon whose average native level remains in the skip window keep their original levels.
- **Hybrid scaling** uses the rounded mean level of eligible humans. Set `AutoBalance.LevelScaling.Hybrid.IncludeBots = 1` to include headless bots according to `CountBots` and `BotWeight`. The setting defaults to `0` and affects only Hybrid's level reference. Hybrid preserves native levels inside the skip window and creature level offsets outside it. Automatic targets cap at 60, or 63 for creatures natively above 60. Presets and live tuning can explicitly adjust levels.
- **Dynamic Floor (`0..5`) & Ceiling (`0..3`)** control how far below or above the group's level reference creatures may scale when the level window applies.
- **Level Mode Priority Order**: Explicit mob/boss override (`inherit`, `offset`, `fixed`, `player`) > live `-3..+3` `levelShift` > active preset's default level rule.
- **Level 63+ Extrapolation**: Targets above Vanilla level `63` (up to `AutoBalance.Presets.MaxCreatureLevel`) extrapolate smoothly from canonical class progression tables.

---

## 3. Chat Commands (`.ab` / `.autobalance`)

All commands work via `.ab` or `.autobalance`:

- `.ab preset <id|name>` — Switch active difficulty preset (for example, `heroic`, `mythic`, or `mythicplus`).
- `.ab pref ...` — View or update personal preferred preset (`Applied on fresh entry` or with Auto-apply preferred).
- `.ab levelshift <-3..+3> [floor] [ceiling]` — Set live `-3..+3` creature level shift and optional dynamic `Floor` (`0..5`) / `Ceiling` (`0..3`) overrides.
- `.ab level <inherit|offset|fixed|player> [value]` — Set explicit mob/boss level mode override.
- `.ab rates ...` — Inspect or set explicit XP, gold, loot, or reputation multiplier overrides.
- `.ab tune ...` — Apply combined level/rate tuning overrides.
- `.ab stats [show | reset | <mob|boss> <hp|dmg|mana|armor|cc|atk|scale> <val|-1> | respawn <val|-1>]` — Inspect, set, or reset live Mob/Boss stat multipliers and shared respawn delay (`-1` inherits the active preset; dynamic XP/gold rewards remain independent).
- `.ab sync` — Request immediate `TW_AB` v3 state synchronization with the companion addon.
- `.ab reset` — Reset active preset, level shift, and tuning overrides back to server defaults.
- `.ab mapstat` / `.ab map` — Show instance scaling diagnostics, active preset, player count, combat lock, and creature count.
- `.ab creaturestat` / `.ab creature` — Show detailed multipliers and base/scaled stats for the selected creature.
- `.ab getoffset` / `.ab setoffset <-N .. +N>` — Read or adjust the global player-count difficulty offset (`SEC_DEVELOPER` or console).
- `.ab reload` — Reload `mod-twow-autobalance.conf` live without restarting (`SEC_ADMINISTRATOR` or console).
- `.ab info` / `.ab status` — Display module status and active feature toggles.

---

## 4. `mod-twow-autobalance.conf` Overview

Copy `conf/mod-twow-autobalance.conf.dist` to `modules/mod-twow-autobalance.conf` beside `mangosd.conf` (UTF-8 without BOM). Key configuration sections:

- **General & Instance Limits**: `AutoBalance.Enable.Global`, `AutoBalance.Enable.5M..60M`, `AutoBalance.Disable.PerInstance`, `AutoBalance.PlayerLimit.Dungeons.*`, `AutoBalance.PlayerLimit.Raids.*`, `AutoBalance.RaidScalingInDungeons`.
- **PlayerBots (`TortoiseBots`)**: `AutoBalance.CountBots`, `AutoBalance.BotWeight`.
- **Curve & Stat Modifiers**: `AutoBalance.InflectionPoint*`, `AutoBalance.StatModifier*`, clamp limits (`MinHPModifier`, `MinManaModifier`, `MinDamageModifier`, `MinCCDurationModifier`, `MaxCCDurationModifier`), `playerCountDifficultyOffset`, `ForcedID*`, `DisabledID`.
- **Level & Reward Scaling**: `AutoBalance.LevelScaling*`, `AutoBalance.RewardScaling.*` (XP, Money, Loot, Reputation), and boss token rewards (`AutoBalance.reward.*`).
- **Presets & Custom Slots (`AutoBalance.Preset.<0..9>.*`)**:
  - `AutoBalance.Presets.Enable`, `AutoBalance.Presets.Default` (`1` = Adventurer), `AutoBalance.Presets.AllowChangeInside`, `AllowInCombat`, `LockAfterBossKill`, `LeaderOnlyInGroup`, `AllowCustomOverrides`, `CustomOverridesGMOnly`, `MaxCreatureLevel`.
  - `AutoBalance.Preset.<4..9>.*` for optional custom presets (`Name`, `Key`, `Color`, `Mob.*`, `Boss.*`, `XP`, `Gold`, `Rep`, `DropRate`, `ExtraBossRolls`, `MinBonusQuality`, `BonusTokenId`, `BonusTokenCount`, `Respawn`).

---

## 5. `Turtle_AutoBalance` Addon (Client 1.12.1 / 1.18.1)

The companion addon is included under [`addon/Turtle_AutoBalance`](addon/Turtle_AutoBalance) and targets Turtle WoW clients using interface version 11200.

### Addon Installation
1. Copy the companion `Turtle_AutoBalance` folder into your WoW client's `Interface/AddOns/` directory so the path is:
   `<WoW Client>/Interface/AddOns/Turtle_AutoBalance/Turtle_AutoBalance.toc`
2. Enable **Turtle_AutoBalance** on the character select **AddOns** screen.

### Addon Usage

The addon sends requests through the server's `.ab` commands. For regular players, the realm must have `PlayerCommands = 1`. The UI receives replies on `TW_AB` without requiring a party or guild.
- Open the panel via `/abui`, `/autobalance`, `/ab`, or the **Turtle_AutoBalance** minimap button.
- Use the stepped **Preset Slider**, `<` / `>` buttons, or clickable tier labels (the six built-in tiers plus any configured custom slots) to switch difficulty without relogging (mouse wheel is intentionally unbound from preset switching).
- Hover any tier label, status card, toggle (`Auto-open on entry`, `Auto-apply preferred`, `Show compact HUD`), button, or **Live Tuning** input box to see a full tooltip explanation.
- Adjust the **`-3` to `+3` Creature Level Shift** slider and optional **Dynamic Floor / Ceiling** overrides, or click **Reset to Preset** to restore server defaults.

---

## 6. Server Installation & CMake Build Steps

From the `tortoise-wow` source root, place this module in `modules/mod-twow-autobalance/`:

```bash
git clone https://github.com/Ildourol/mod-twow-autobalance.git modules/mod-twow-autobalance
```

**Linux**

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMODULE_MOD_TWOW_AUTOBALANCE=static
cmake --build build --parallel
```

**Windows** (PowerShell, Visual Studio 2022 with C++ tools)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DMODULE_MOD_TWOW_AUTOBALANCE=static
cmake --build build --config Release --parallel
```

Optional CMake flags:
- `-DMOD_TWOW_AUTOBALANCE_BUILD_TESTS=OFF` — Standalone unit tests (always `OFF` by default).

Deploy the rebuilt `mangosd` (`mangosd.exe` on Windows), copy `conf/mod-twow-autobalance.conf.dist` to `modules/mod-twow-autobalance.conf` next to `mangosd.conf`, and restart the server. **No SQL migrations are required.**

---

## 7. Mathematical Methodology

Let $N_{\text{max}}$ be the instance capacity, $P_{\text{eff}}$ the effective player count, $I = N_{\text{max}} \times I_f$ the inflection point, $F$ the curve floor, and $C$ the curve ceiling:

$$\text{diff} = \frac{N_{\text{max}}}{5.0} \times 1.5$$

$$\text{denom} = \left( \frac{\tanh\left(\frac{N_{\text{max}} - I}{\text{diff}}\right) + 1}{2} \right) \times (C - F) + F$$

$$\text{ceilingAdjustment} = \frac{C}{\text{denom}}$$

$$\text{multiplier} = \left( \frac{\tanh\left(\frac{P_{\text{eff}} - I}{\text{diff}}\right) + 1}{2} \right) \times (C \times \text{ceilingAdjustment} - F) + F$$

Preset and player-tuning multipliers compose multiplicatively on top of the baseline sigmoid multiplier and level class-stat ratios, subject to configured minimum/maximum clamp guards.

---

## 8. Credits

- Based on the original AzerothCore `mod-autobalance` module by **VAS**, **CVMagic**, and the **AzerothCore Community**.
- Adapted and extended for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272).

---

## 9. License

This module is licensed under the **GNU General Public License v2 or later (`GPL-2.0-or-later`)**, matching `Ildourol/core`. See [LICENSE](LICENSE) for the full text.
