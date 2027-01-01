#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <windows.h>

#include "Menu.h"

#include <cstdint>

// The functions used here are exported by SKSE Menu Framework, which passes Dear ImGui through under cimgui's names.
namespace
{
	struct Vec2
	{
		float x, y;
	};

	void (*g_addSectionItem)(const char*, menu::Render) = nullptr;
	std::int64_t (*g_registerInput)(menu::Input) = nullptr;
	bool (*g_isOpen)() = nullptr;
	void (*g_separatorText)(const char*) = nullptr;
	void (*g_text)(const char*, const char*) = nullptr;
	void (*g_pushWrap)(float) = nullptr;
	void (*g_popWrap)() = nullptr;
	void (*g_sameLine)(float, float) = nullptr;
	bool (*g_button)(const char*, Vec2) = nullptr;
	bool (*g_checkbox)(const char*, bool*) = nullptr;
	bool (*g_slider)(const char*, float*, float, float, const char*, int) = nullptr;
	bool (*g_edited)() = nullptr;

	template <class T>
	bool Find(HMODULE module, const char* name, T& function)
	{
		function = reinterpret_cast<T>(reinterpret_cast<void*>(::GetProcAddress(module, name)));
		return function != nullptr;
	}
}

bool menu::AddPage(const char* path, Render render, Input input)
{
	const auto module = ::GetModuleHandleW(L"SKSEMenuFramework");
	if (!module)
		return false;
	// The framework really does spell it "Inpout".
	const bool found = Find(module, "AddSectionItem", g_addSectionItem) && Find(module, "RegisterInpoutEvent", g_registerInput) &&
	                   Find(module, "IsAnyBlockingWindowOpened", g_isOpen) && Find(module, "igSeparatorText", g_separatorText) &&
	                   Find(module, "igTextUnformatted", g_text) && Find(module, "igPushTextWrapPos", g_pushWrap) &&
	                   Find(module, "igPopTextWrapPos", g_popWrap) && Find(module, "igSameLine", g_sameLine) &&
	                   Find(module, "igButton", g_button) && Find(module, "igCheckbox", g_checkbox) &&
	                   Find(module, "igSliderFloat", g_slider) && Find(module, "igIsItemDeactivatedAfterEdit", g_edited);
	if (!found) {
		g_isOpen = nullptr;
		return false;
	}
	g_registerInput(input);
	g_addSectionItem(path, render);
	return true;
}

bool menu::IsOpen() { return g_isOpen && g_isOpen(); }

void menu::Heading(const char* text) { g_separatorText(text); }

void menu::Text(const char* text)
{
	g_pushWrap(0.0f);
	g_text(text, nullptr);
	g_popWrap();
}

void menu::SameLine() { g_sameLine(0.0f, -1.0f); }

bool menu::Button(const char* label) { return g_button(label, { 0.0f, 0.0f }); }

bool menu::Checkbox(const char* label, bool& value) { return g_checkbox(label, &value); }

bool menu::Slider(const char* label, float& value, float low, float high, const char* format)
{
	g_slider(label, &value, low, high, format, 0);
	return g_edited();
}
