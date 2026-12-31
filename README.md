# Follower High Five 0.1.0

DD2-style high fives for Skyrim SE/AE (made for 1.6.1170). Third person only.
After a fight a follower raises a hand. Run past or walk up and your arm swings to meet it.
Leg and body animation are left alone, so you keep moving.

**Status: untested in game.** The arm solver and timing pass their tests, and the plugin
type-checks against CommonLibSSE-NG v22.8.0, but this code has never been compiled into
a DLL or run in Skyrim yet. Use a throwaway save.

## Needed to play
- SKSE64 for 1.6.1170
- Address Library for SKSE Plugins (the "Anniversary Edition" file)

No ESP, Pandora or Open Animation Replacer in this version.

## Build it

**On your PC:** install Git, xmake 3 or newer, and Visual Studio 2022 or newer with the
"Desktop development with C++" workload. Then double-click `setup.bat`.

**On GitHub, with nothing installed:** put this folder in a repository (include the hidden
`.github` folder), open the Actions tab, and download the finished `FollowerHighFive` artifact.

Install the result with your mod manager. The layout is `SKSE/Plugins/FollowerHighFive.dll` + `.ini`.

## First test
1. Use third person, sheathe your weapon, and stand near a humanoid follower.
2. Press **H**. The follower should raise a hand.
3. Walk up, then try again at a run.

| What you see | What it means |
|---|---|
| No message | Check `FollowerHighFive.log` in `Documents/My Games/Skyrim Special Edition/SKSE` |
| Messages but no arm movement | Set `iApplyStage = 1` in the ini and restart |
| Arm bends oddly | Take a screenshot; the elbow direction or palm maths needs adjusting |
| Palms miss | Note your race, theirs, and whether you use a custom skeleton |

## Files
- `src/HighFiveMath.h`: arm IK
- `src/HighFive.h`: when to offer, swing and release
- `src/plugin.cpp`: hooks into Skyrim
- `tests/test.cpp`: runs without the game: `g++ -std=c++20 tests/test.cpp`

CommonLibSSE-NG is GPL-3.0 with exceptions. Read its `EXCEPTIONS.md` before you publish.
