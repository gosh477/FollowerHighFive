#pragma once
// A page in SKSE Menu Framework, if the player has it. Without it everything still works from the ini.
//
// The framework is looked up by name while the game runs, so it can load before or after this plugin.
// Kept apart from the game code because it needs windows.h.
namespace menu
{
	using Render = void(__stdcall*)();
	// Gets every input event, as an RE::InputEvent*. Return true to keep it from everyone else.
	using Input = bool(__stdcall*)(void* event);

	// Returns false if the framework is missing or too old.
	bool AddPage(const char* path, Render render, Input input);
	// True while the framework's own window is up.
	bool IsOpen();

	// Only from inside render.
	void Heading(const char* text);
	void Text(const char* text);
	void SameLine();
	bool Button(const char* label);
	bool Checkbox(const char* label, bool& value);
	// Returns true once the slider is let go at a new value.
	bool Slider(const char* label, float& value, float low, float high, const char* format);
}
