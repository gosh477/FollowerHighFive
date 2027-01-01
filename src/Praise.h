#pragma once
// Decides whether a line of dialogue sounds right after a high five.
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace hf
{
	inline bool SoundsPleased(std::string_view line)
	{
		// Lower case, punctuation to spaces, padded so whole words can be matched with " word ".
		std::string t = " ";
		for (const char c : line) {
			const auto u = static_cast<unsigned char>(c);
			if (c == '\'')
				continue;
			t += std::isalnum(u) ? static_cast<char>(std::tolower(u)) : ' ';
		}
		t += ' ';
		t.erase(std::unique(t.begin(), t.end(), [](char a, char b) { return a == ' ' && b == ' '; }), t.end());

		constexpr std::string_view good[] = {
			"well done", "good work", "nice work", "fine work", "nicely done", "well fought", "good fight", "well struck",
			"good job", "nice job", "impressive", "excellent", "victory is ours", "good team", "great team", "fine team", "was fun",
			"ha", "haha", "hah", "not bad", "too easy", "that was easy", "proud", "fantastic", "magnificent", "splendid",
			"glad youre", "glad you are", "youre good", "got them", "got him", "we won", "we did it", "nothing to it",
			"like old times", "honor to fight", "fight well", "fought well", "no match for", "never stood a chance", "stood no chance"
		};
		constexpr std::string_view bad[] = {
			"sorry", "cant", "dont", "wont", "not good", "no good", "buy", "sell", "coin", "gold", "septims", "need something", "leave me",
			"goodbye", "farewell", "alduin", "die", "wounded", "hurt", "careful", "thief", "jarl", "mother", "father"
		};
		auto has = [&](std::string_view w) { return t.find(" " + std::string(w) + " ") != std::string::npos; };
		return line.find('?') == std::string_view::npos && std::ranges::any_of(good, has) && std::ranges::none_of(bad, has);
	}
}
