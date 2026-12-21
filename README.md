# Nax-AutoLoot

`Nax-AutoLoot` is a native Windows x64 ASI plugin for Crimson Desert that automatically loots dead bodies, animal carcasses, ground items, gatherable world resources, live insects/butterflies, and live fish within a configurable range without forcing pickup animations or patching executable game code.

## Features

- **In-game settings menu (`Insert`, English, German & Community Translations):** Press `Insert` while playing to open a four-tab Dark-Mode overlay panel (`Loot`, `Sell`, `Gifts`, and `Hotkeys`) with a language selector in the header (`Language=en`, `de`, or any external `NaxAutoLoot_lang\<code>.ini` pack in `NaxAutoLoot.ini`), live inventory slot status, a loot range slider and presets, loot type toggles, minimum loot rarity pills, per-type auto-sell rarity overrides, a live nearby love-interest gift guide, click-to-rebind hotkeys (supporting keyboard keys and Mouse 3/4/5), and quick actions. Changes are saved atomically to `NaxAutoLoot.ini` using readable key names (`Insert`, `F8`, `G`, `Mouse4`, `None`) and take effect immediately without hooking DX12 or DLSS Frame Generation.
- **Integrated Love-Interest Gift Protection and Live Gift Guide:** Dynamically reads Crimson Desert's marriageable NPC gift tables (`CharacterInfo` and `ItemGroupInfo`) and localization tables (`LocalizationManager`) at runtime with zero hardcoded item lists. `ProtectRomanceGiftItems=1` (enabled by default in `[AutoSell]`) protects direct signature love-interest romance gifts (`reward_affinity > 0` direct items and single-item groups) from both Auto-Sell and Camp Auto-Donate without locking broad multi-item categories like furniture or flowerpots, enforced on both the client and the lock-free server-shard bitset (fail-closed if the cache has not been built). Open the `Gifts` tab in the `Insert` overlay while standing near a marriageable NPC (such as any of the four Witches) to see her localized display name, distance, preferred gifts ranked by affinity and friendly reward (with localized item names and collapsed `Any <Group> (N)` category rows), and live `HAVE xN` badges showing how many copies are currently in your bag.
- **Anywhere Auto-Sell with authentic merchant reputation pricing:** Automatically sells matching items from your main inventory anywhere to save bag space without cheating, paying the exact same Silver as selling to a merchant in your current region (including enhancement level, durability, socketed jewels, and territory/region reputation sell-rate modifiers). Configure a default sell threshold (for example, `< Legendary`) plus per-category overrides (`Equipment`, `Edibles`, `Materials & Critters`, `Sockets & Jewels` which defaults to `Keep All`, and `Junk & Valuables`). Equipped gear, locked items, unsellables, quest items, keys, money, unread/unlinked papers, permits, and trade goods are always protected. Three safety guardrails are enabled by default in the `Sell` tab and `NaxAutoLoot.ini`: keeping one copy of each reusable field tool while protecting all Ammo/Bombs/Lures (`ProtectToolsAndUtility=1`), crafting materials and items required by your currently active quests (`ProtectActiveQuestItems=1`, reading live active quest chains from `ClientQuestManager` and `MissionStaticInfo`), and keeping at least one highest-quality item of each weapon and equipment type across equipped gear and inventory (`KeepBestEquipmentPerType=1`). An opt-in `SellLearnedPapers` toggle (`0` by default) also lets Auto-Sell liquidate sellable non-quest `Paper`, `Book`, and `Recipe` items whose linked Knowledge entry is confirmed learned in `CommonKnowledgeActorComponent` on both client and server, while keeping unread items, unlinked lore notes, unsellable papers, and `QuestPaper`/`QuestBook`/`QuestScroll`/`Permit`/`TreasureMap` items protected. Any extra item IDs can also be excluded via `SellExcludeItemKeys`.
- **Configurable range looting:** Automatically collects lootable targets within `RangeMeters` (default `25.0` meters, configurable from `1.0` to `200.0` meters).
- **All major loot sources (with separate Fish toggle):** Handles defeated enemy corpses and animal carcasses (`ServerLootDropActorComponent::lootDrop`), ground drops and loose gear (`ServerGimmickActorComponent::pickUpItem`), gatherable world resources (plants, herbs, crops, mushrooms, ore, stone, and wood), live insects, butterflies, and land critters (`LootCritters`), and live swimming fish (`LootFish`, split into its own checkbox and INI option so players can leave fish in the water for their fishing rod while keeping insect catching enabled).
- **Inventory full protection:** Reads the main inventory slot usage live (`StopWhenInventoryFull=1` by default), clamps each tick's dispatch cap to remaining free slots, and pauses auto-looting cleanly once the bag reaches its slot limit so items are never over-looted.
- **Minimum loot rarity filter:** Filters ground items, catchable insects/critters, and live fish by `ItemStaticInfo` grade (`MinRarity`: `0=All`, `1=Uncommon+`, `2=Rare+`, `3=Epic+`, `4=Legendary+`, `5=Mythic`), while dead bodies and gatherables follow their category toggles.
- **Fail-closed crime and theft protection:** Skips items owned by NPCs or shops (`eOwnershipState` not `Wild` or `Discard`), items exposing a `StealItem` interaction, and gimmicks whose interaction metadata cannot be verified by default (`AllowStealing=0`) so walking through towns does not trigger accidental crimes.
- **Zero code patching:** Resolves every engine symbol dynamically at runtime through read-only AOB signature scans and runs directly on the BlackSpace simulation thread via a heap vtable hook without modifying `.srdata`, `.sdata`, or the import table.
- **Hot-reloading configuration:** Edits to `NaxAutoLoot.ini` take effect automatically while playing without overwriting or truncating locked files.
- **Included `winmm.dll` ASI loader:** Ships a clean System32 `winmm.dll` lazy-init jump-table proxy loader for vanilla installations, while remaining fully compatible with Ultimate ASI Loader or mod managers if you already use one.

## Installation

1. Copy `NaxAutoLoot.asi` (and optionally the default `NaxAutoLoot.ini`, which is also auto-generated on first launch if absent) into your game's `bin64` folder next to `CrimsonDesert.exe`.
2. If you do not already have an ASI loader installed in `bin64`, also copy `winmm.dll` into `bin64`. If you already use Ultimate ASI Loader or a mod manager that provides `winmm.dll`, keep your existing `winmm.dll`.
3. Launch Crimson Desert through Steam as usual. Diagnostic output is written to `bin64\NaxAutoLoot.log`.

## Community Translations

`Nax-AutoLoot` supports standalone UTF-8 translation files without modifying `NaxAutoLoot.asi`:

1. Create a `NaxAutoLoot_lang` folder next to `NaxAutoLoot.asi` in your game's `bin64` directory.
2. Copy `NaxAutoLoot_lang\en.ini.template` to `NaxAutoLoot_lang\<code>.ini` (for example `NaxAutoLoot_lang\pt-BR.ini`) and save it as UTF-8.
3. Translate the text on the right side of `=` while keeping `{placeholders}` (such as `{key}`, `{used}`, `{max}`, `{range}`, `{rule}`, `{sold}`, `{silver}`, `{rate}`) intact. Any missing or blank key automatically falls back to English, so older translation files continue working across mod updates.
4. Open or reopen the in-game `Insert` menu and click the header language pill to cycle through `EN`, `DE`, and any installed language packs (or set `Language=pt-br` in `NaxAutoLoot.ini`). Changes to `.ini` files in `NaxAutoLoot_lang\` reload automatically the next time you open the menu.

## Default Hotkeys

| Key | Action |
| :--- | :--- |
| `Insert` | Open or close the in-game settings menu overlay |
| `F7` | Toggle continuous Auto-Loot on or off |
| `F8` | Trigger an immediate loot sweep in range |
| `F9` | Cycle range presets (`10m`, `20m`, `35m`, `50m`, `100m`) |
| `F10` | Dump nearby actors, inventory slots, and rarity metadata to `NaxAutoLoot.log` |
| `F11` | Trigger an immediate one-shot Auto-Sell pass using your configured type and rarity rules |

## Building From Source

Run `.\build.ps1` in PowerShell with Visual Studio Build Tools (MSVC x64 + CMake) installed. Pass `-GameBin64 "<path-to-bin64>"` to copy the compiled binaries (`NaxAutoLoot.asi` and `winmm.dll`) into your game directory after a passing build and test run.

## License

Licensed under the Nax Source-Available License 1.1. See [LICENSE](./LICENSE) and [THIRD-PARTY-NOTICES.txt](./THIRD-PARTY-NOTICES.txt).
