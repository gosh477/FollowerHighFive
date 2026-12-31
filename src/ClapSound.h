#pragma once
#include <filesystem>

// Plays the clap wav files. Kept apart from the game code because it needs windows.h.
namespace clap
{
	// Loads clap1.wav, clap2.wav... and scales them. Returns how many were found.
	int  Load(const std::filesystem::path& folder, float volume);
	void Play(unsigned variation);
}
