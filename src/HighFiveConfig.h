#pragma once
// Reads FollowerHighFive.ini. Unknown keys are ignored and bad values keep the default.
#include "HighFive.h"

#include <cstdint>
#include <cstdlib>
#include <istream>
#include <string>

namespace hf
{
	struct Config
	{
		Settings      play;
		std::uint32_t testKey{ 35 };  // DirectInput scan code, 35 = H, 0 = off
		int           applyStage{ 2 };
		bool          turnFollower{ true };
		bool          messages{ true };
		float         cameraShake{ 0.15f };
		float         walkInput{ 0.5f };  // how far the stand-in stick is pushed
		bool          stickAsGamepad{ false };
		float         clapVolume{ 0.8f };
		bool          openHand{ true };
		std::string   sound;
	};

	inline void ReadConfig(std::istream& in, Config& c)
	{
		auto trim = [](std::string s) {
			const auto a = s.find_first_not_of(" \t\r\n");
			return a == std::string::npos ? std::string{} : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
		};
		std::string line;
		while (std::getline(in, line)) {
			line = trim(line.substr(0, line.find(';')));
			const auto eq = line.find('=');
			if (eq == std::string::npos)
				continue;
			const std::string key = trim(line.substr(0, eq));
			const std::string val = trim(line.substr(eq + 1));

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
			number("fSwingSeconds", c.play.swingSeconds, 0.1f, 1);
			number("fHoldSeconds", c.play.holdSeconds, 0, 0.5f);
			number("fFollowSeconds", c.play.followSeconds, 0.1f, 2);
			number("fPalmHeight", c.play.palmHeight, -10, 30);
			flag("bTakeover", c.play.takeover);
			number("fLeadFeet", c.play.leadFeet, 0.5f, 10);
			number("fExitFeet", c.play.exitFeet, 0, 10);
			number("fLaneOffset", c.play.laneOffset, 35, 80);
			number("fWalkInput", c.walkInput, 0.2f, 1);
			flag("bStickAsGamepad", c.stickAsGamepad);
			number("fClapVolume", c.clapVolume, 0, 1);
			flag("bOpenHand", c.openHand);
			number("fCameraShake", c.cameraShake, 0, 2);
			float key_ = static_cast<float>(c.testKey), stage = static_cast<float>(c.applyStage);
			number("iTestKey", key_, 0, 255);
			number("iApplyStage", stage, 0, 2);
			c.testKey = static_cast<std::uint32_t>(key_);
			c.applyStage = static_cast<int>(stage);
			flag("bTurnFollower", c.turnFollower);
			flag("bMessages", c.messages);
			if (key == "sSound")
				c.sound = val;
		}
	}
}
