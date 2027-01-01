#pragma once
// Reads, writes and updates FollowerHighFive.ini. Unknown keys are ignored and bad values keep the default.
#include "DefaultIni.h"
#include "HighFive.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <istream>
#include <sstream>
#include <string>

namespace hf
{
	struct Config
	{
		Settings      play;
		// SKSE key codes: 0-255 keyboard, 256 and up mouse, 266 and up gamepad, 0 = off.
		std::uint32_t followerKey{ 38 };  // L: the follower holds out a hand
		int           applyStage{ 2 };
		bool          turnFollower{ true };
		bool          messages{ true };
		float         cameraShake{ 0.15f };
		float         walkInput{ 0.5f };  // how far the stand-in stick is pushed
		float         clapVolume{ 0.8f };
		bool          openHand{ true };
		std::string   sound;
	};

	// Splits "key = value ; note". Returns false for anything else.
	inline bool ParseIniLine(std::string line, std::string& key, std::string& value)
	{
		auto trim = [](const std::string& s) {
			const auto a = s.find_first_not_of(" \t\r\n");
			return a == std::string::npos ? std::string{} : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
		};
		line = line.substr(0, line.find(';'));
		const auto eq = line.find('=');
		if (eq == std::string::npos)
			return false;
		key = trim(line.substr(0, eq));
		value = trim(line.substr(eq + 1));
		return !key.empty();
	}

	inline void ReadConfig(std::istream& in, Config& c)
	{
		std::string line, key, val;
		while (std::getline(in, line)) {
			if (!ParseIniLine(line, key, val))
				continue;

			auto number = [&](const char* name, float& out, float lo, float hi) {
				if (key != name)
					return;
				char*       end = nullptr;
				const float v = std::strtof(val.c_str(), &end);
				if (end != val.c_str() && std::isfinite(v))
					out = std::clamp(v, lo, hi);
			};
			auto flag = [&](const char* name, bool& out) {
				if (key == name && !val.empty())
					out = val != "0" && val != "false";
			};

			flag("bEnabled", c.play.enabled);
			number("fMinFightSeconds", c.play.minFightSeconds, 0, 600);
			number("fChance", c.play.chance, 0, 1);
			number("fCooldownSeconds", c.play.cooldownSeconds, 0, 36000);
			number("fOfferSeconds", c.play.offerSeconds, 1, 120);
			number("fOfferRange", c.play.offerRange, 100, 3000);
			number("fSwingSeconds", c.play.swingSeconds, 0.2f, 1);
			number("fHoldSeconds", c.play.holdSeconds, 0, 0.5f);
			number("fFollowSeconds", c.play.followSeconds, 0.5f, 3);
			number("fPalmHeight", c.play.palmHeight, -20, 30);
			number("fBodyMotion", c.play.bodyMotion, 0, 2);
			flag("bTakeover", c.play.takeover);
			number("fLeadFeet", c.play.leadFeet, 0.5f, 15);
			number("fExitFeet", c.play.exitFeet, 0, 10);
			number("fLaneOffset", c.play.laneOffset, 35, 80);
			number("fWalkInput", c.walkInput, 0.2f, 1);
			number("fClapVolume", c.clapVolume, 0, 1);
			flag("bOpenHand", c.openHand);
			number("fCameraShake", c.cameraShake, 0, 2);
			float offer = static_cast<float>(c.followerKey), stage = static_cast<float>(c.applyStage);
			number("iFollowerKey", offer, 0, 281);
			number("iApplyStage", stage, 0, 2);
			c.followerKey = static_cast<std::uint32_t>(offer);
			c.applyStage = static_cast<int>(stage);
			flag("bTurnFollower", c.turnFollower);
			flag("bMessages", c.messages);
			if (key == "sSound")
				c.sound = val;
		}
	}

	// Changes one value in the text of an ini file and leaves comments and layout alone. Adds it if it is missing.
	inline void SetIniText(std::string& text, const std::string& key, const std::string& value)
	{
		for (std::size_t at = 0; at < text.size();) {
			const std::size_t stop = std::min(text.find('\n', at), text.size());
			const std::size_t eq = text.find('=', at);
			const std::size_t first = text.find_first_not_of(" \t", at);
			if (eq < stop && text.compare(first, key.size(), key) == 0 && text.find_first_not_of(" \t", first + key.size()) == eq) {
				std::size_t end = std::min(text.find(';', eq), stop);
				const bool  comment = end < stop;
				if (!comment && end > eq + 1 && text[end - 1] == '\r')
					--end;
				std::string fresh = " " + value;
				if (comment) {
					// Keep the comments lined up where there is room.
					fresh.resize(std::max(fresh.size() + 1, end - eq - 1), ' ');
				}
				text.replace(eq + 1, end - eq - 1, fresh);
				return;
			}
			at = stop + 1;
		}
		const char* line = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
		if (!text.empty() && text.back() != '\n')
			text += line;
		text += key + " = " + value + line;
	}

	inline void SetIniValue(std::string& text, const std::string& key, float value)
	{
		char number[32];
		std::snprintf(number, sizeof(number), "%.4g", value);
		SetIniText(text, key, number);
	}

	// The current default file with the player's own values in it. An update can add settings and change the notes
	// this way without touching anything the player chose. An empty text gives the plain defaults.
	inline std::string FreshIni(const std::string& theirs)
	{
		std::string fresh, line, key, value;
		for (const char* c = kDefaultIni; *c; ++c) {
			if (*c == '\n' && (fresh.empty() || fresh.back() != '\r'))
				fresh += '\r';
			fresh += *c;
		}
		std::istringstream known(fresh);
		std::string        keys = "\n";
		while (std::getline(known, line))
			if (ParseIniLine(line, key, value))
				keys += key + "\n";
		std::istringstream old(theirs);
		while (std::getline(old, line))
			if (ParseIniLine(line, key, value) && keys.find("\n" + key + "\n") != std::string::npos)
				SetIniText(fresh, key, value);
		return fresh;
	}

	// Everything the in-game menu can change.
	inline void UpdateIni(std::string& text, const Config& c)
	{
		SetIniValue(text, "bEnabled", c.play.enabled);
		SetIniValue(text, "bMessages", c.messages);
		SetIniValue(text, "iFollowerKey", static_cast<float>(c.followerKey));
		SetIniValue(text, "fMinFightSeconds", c.play.minFightSeconds);
		SetIniValue(text, "fChance", c.play.chance);
		SetIniValue(text, "fCooldownSeconds", c.play.cooldownSeconds);
		SetIniValue(text, "bTakeover", c.play.takeover);
		SetIniValue(text, "fBodyMotion", c.play.bodyMotion);
		SetIniValue(text, "fClapVolume", c.clapVolume);
		SetIniValue(text, "fCameraShake", c.cameraShake);
	}
}
