# Follower High Five 0.5.0

DD2-style high fives for Skyrim SE/AE (made for 1.6.1170). Third person only.
After a fight a follower holds out a hand. Run past or walk up and your arm swings to meet it.
As you get close the game walks you past them, then hands control back. Sprint in and it turns into a passing slap.
Press **L** to have your follower hold out a hand without a fight.

Settings are in SKSE Menu Framework, under **Follower High Five**, or in `SKSE/Plugins/FollowerHighFive.ini`.
The mod writes that file on the first launch and it isn't part of the download, so updating keeps your settings.
New settings are added to it by themselves. Delete it to go back to the defaults.
With Mod Organizer 2 it appears in Overwrite. Leave it there, or move it to a mod of its own.

**Status: test build.** The high five works in 1.6.1170. New and not yet confirmed in game: the steady follower head, and the ini that builds itself.

## Needed to play
- SKSE64 for 1.6.1170
- Address Library for SKSE Plugins (the "Anniversary Edition" file)

Optional: [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) 3 for the settings page. Without it, edit the ini.

No ESP, Pandora or Open Animation Replacer in this version.

## Build it

**On your PC:** install Git, xmake 3 or newer, and Visual Studio 2022 or newer with the
"Desktop development with C++" workload. Then double-click `setup.bat`.

**On GitHub, with nothing installed:** put this folder in a repository (include the hidden
`.github` folder), open the Actions tab, and download the finished `FollowerHighFive` artifact.

Install the result with your mod manager. The layout is `SKSE/Plugins/FollowerHighFive.dll` and a `FollowerHighFive` folder of clap sounds.

## First test
1. Use third person, sheathe your weapon, and stand near a humanoid follower.
2. Press **L**. The follower should hold out a hand. Walk up, then try again at a sprint.

| What you see | What it means |
|---|---|
| No message | The key never arrived. Check `FollowerHighFive.log` in `Documents/My Games/Skyrim Special Edition/SKSE` |
| "... can't: ..." | It names what is in the way |
| Messages but no arm movement | Another mod is overriding them. Send the log |
| Arm bends oddly | Take a screenshot; the elbow direction or palm maths needs adjusting |
| Palms miss | Note your race, theirs, and whether you use a custom skeleton |

## Files
- `src/HighFiveMath.h`: arm IK
- `src/Motion.h`: the movement itself (poses, timing, upper body)
- `src/HighFive.h`: when to offer, swing and release
- `src/plugin.cpp`: hooks into Skyrim
- `src/InputRoute.h`: how key, mouse and stick input is handled around the guided walk
- `src/ClapSound.cpp`: plays the clap
- `src/DefaultIni.h`: the settings file as first written
- `src/Menu.cpp`: the settings page in SKSE Menu Framework
- `tools/make_clap.py`: generates the clap sounds
- `tests/test.cpp`: runs without the game: `g++ -std=c++20 tests/test.cpp`

CommonLibSSE-NG is GPL-3.0 with exceptions. Read its `EXCEPTIONS.md` before you publish.
