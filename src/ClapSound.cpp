#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <windows.h>

#include <mmsystem.h>

#include "ClapSound.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
	std::vector<std::vector<char>> g_claps;  // whole wav files, must outlive playback

	// Scales 16-bit samples in place. Returns false if this isn't a plain 16-bit wav.
	bool Scale(std::vector<char>& wav, float volume)
	{
		if (wav.size() < 44 || std::memcmp(wav.data(), "RIFF", 4) != 0 || std::memcmp(wav.data() + 8, "WAVE", 4) != 0)
			return false;
		bool plain = false;
		for (std::size_t at = 12; at + 8 <= wav.size();) {
			std::uint32_t size = 0;
			std::memcpy(&size, wav.data() + at + 4, 4);
			const std::size_t body = at + 8;
			if (size > wav.size() - body)
				return false;
			if (std::memcmp(wav.data() + at, "fmt ", 4) == 0 && size >= 16) {
				std::uint16_t format = 0, bits = 0;
				std::memcpy(&format, wav.data() + body, 2);
				std::memcpy(&bits, wav.data() + body + 14, 2);
				plain = format == 1 && bits == 16;
			} else if (std::memcmp(wav.data() + at, "data", 4) == 0) {
				if (!plain)
					return false;
				for (std::size_t i = body; i + 2 <= body + size; i += 2) {
					std::int16_t s = 0;
					std::memcpy(&s, wav.data() + i, 2);
					s = static_cast<std::int16_t>(static_cast<float>(s) * volume);
					std::memcpy(wav.data() + i, &s, 2);
				}
				return true;
			}
			at = body + size + (size & 1);
		}
		return false;
	}
}

int clap::Load(const std::filesystem::path& folder, float volume)
{
	::PlaySoundA(nullptr, nullptr, 0);  // stop anything still using the old buffers
	g_claps.clear();
	for (int i = 1; i <= 9; ++i) {
		std::ifstream file(folder / ("clap" + std::to_string(i) + ".wav"), std::ios::binary);
		if (!file)
			break;
		std::vector<char> wav{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
		if (Scale(wav, std::clamp(volume, 0.0f, 1.0f)))
			g_claps.push_back(std::move(wav));
	}
	return static_cast<int>(g_claps.size());
}

void clap::Play(unsigned variation)
{
	if (!g_claps.empty())
		::PlaySoundA(g_claps[variation % g_claps.size()].data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
