#pragma once
// Decides what happens to each of the player's input events around the guided walk.
//
// The walk is driven by a stand-in gamepad stick, because movement mods only accept a stick push from a
// gamepad. Mods such as Auto Input Switch then treat the whole game as being on a gamepad, and mouse movement
// read that way snaps the camera to the sky or the ground. So the two must never meet: mouse movement is held
// from the first frame of the walk until the game is safely back on keyboard and mouse.

namespace hf
{
	enum class Stage
	{
		kOff,
		kStart,   // first frame of the walk
		kWalk,
		kEnd,     // stick is centred and the game is switched back to keyboard
		kSettle,  // a couple of quiet frames afterwards
	};

	class WalkStages
	{
	public:
		Stage Next(bool steering)
		{
			if (steering)
				stage = (stage == Stage::kStart || stage == Stage::kWalk) ? Stage::kWalk : Stage::kStart;
			else if (stage == Stage::kStart || stage == Stage::kWalk) {
				stage = Stage::kEnd;
				quiet = 2;
			} else if ((stage == Stage::kEnd || stage == Stage::kSettle) && quiet > 0) {
				stage = Stage::kSettle;
				--quiet;
			} else
				stage = Stage::kOff;
			return stage;
		}

	private:
		Stage stage{ Stage::kOff };
		int   quiet{ 0 };
	};

	struct EventKind
	{
		bool mouseMove{ false };
		bool moveStick{ false };     // the player's own left stick
		bool movementKey{ false };   // direction keys plus sprint, jump, sneak...
		bool directionKey{ false };
		bool pressed{ false };
	};

	enum class Route
	{
		kKeep,
		kDrop,
		kAsReleased,  // report a held key as let go, for mods that remember keys
		kAsPressed,   // report a held key as freshly pressed, so walking on works without pressing it again
	};

	constexpr Route RouteEvent(const EventKind& e, Stage stage, bool onGamepad)
	{
		if (stage == Stage::kOff)
			return Route::kKeep;
		if (e.mouseMove)
			return onGamepad ? Route::kKeep : Route::kDrop;
		const bool walking = stage == Stage::kStart || stage == Stage::kWalk;
		if (e.moveStick)
			return walking ? Route::kDrop : Route::kKeep;
		// Releases always go through, so nothing is left thinking a key is still down.
		if (!e.movementKey || !e.pressed)
			return Route::kKeep;
		if (stage == Stage::kStart)
			return Route::kAsReleased;
		if (stage == Stage::kWalk)
			return Route::kDrop;
		return stage == Stage::kEnd && e.directionKey ? Route::kAsPressed : Route::kKeep;
	}
}
