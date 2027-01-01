#pragma once
// The settings file as it is first written. New settings go here, and existing files pick them up by themselves.

namespace hf
{
	inline constexpr const char* kDefaultIni = R"ini(; Follower High Five. The mod writes this file itself and keeps your values when it is updated.
; Delete it to go back to the defaults.

[General]
bEnabled = 1
bMessages = 1            ; on-screen text for each step, handy while testing

[Key]                    ; easiest to change in SKSE Menu Framework. Numbers are DirectInput scan codes, 0 = off
iFollowerKey = 38        ; L. Your follower holds out a hand, no fight needed

[When]
fMinFightSeconds = 8     ; shorter fights don't earn one
fChance = 0.75           ; 0 to 1
fCooldownSeconds = 120
fOfferSeconds = 15       ; how long the hand stays up
fOfferRange = 1000       ; game units, about 70 units per metre

[GuidedWalk]
bTakeover = 1            ; walk you past the follower automatically. 0 = you stay in control
fLeadFeet = 5            ; takes over this many feet before the hands meet. Starts sooner if you are running
fExitFeet = 3            ; gives control back this many feet past the follower
fWalkInput = 0.5         ; walking pace, 0.2 to 1. Lower it if you still run
fLaneOffset = 58         ; sideways gap when passing. Raise it if you bump into them

[Feel]
fBodyMotion = 1          ; how much the upper body joins in. 0 = arm only, 2 = exaggerated
bOpenHand = 1            ; flat palm instead of relaxed fingers
fClapVolume = 0.8        ; 0 to 1
fSwingSeconds = 0.42     ; pull back plus smack. Lower = snappier
fHoldSeconds = 0.07      ; how long the palms stay together
fFollowSeconds = 0.8     ; sweep across the body, pause, relax
fPalmHeight = -2         ; contact height above the shoulders
fCameraShake = 0.15      ; 0 = off
bTurnFollower = 1        ; follower turns to face you while waiting
sSound =                 ; editor ID of a game sound to use instead of the built-in clap

[Advanced]
iApplyStage = 2          ; when arms are posed: 0 = with the animation, 1 = after it, 2 = both
)ini";
}
