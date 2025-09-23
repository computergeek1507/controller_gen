#pragma once

#include <string>

enum class ACTIVESTATE { ACTIVE, INACTIVE, ACTIVEINXLIGHTSONLY };

struct Controller
{
	Controller()
	{}
	Controller(std::string name_,std::string ip_,uint64_t sc, uint64_t chan, ACTIVESTATE state)
		: name(std::move(name_)), ip(std::move(ip_)), start_channel(sc), channels(chan), state(state)
	{}
	std::string name;
	std::string ip;
	uint64_t start_channel{0};
	uint64_t channels{0};
	ACTIVESTATE state{ ACTIVESTATE::ACTIVE };

	static ACTIVESTATE EncodeActiveState(const std::string& state) 
	{
		if (state == "Active" || state == "1") return ACTIVESTATE::ACTIVE;
		if (state == "Inactive" || state == "0") return ACTIVESTATE::INACTIVE;
		if (state == "xLights Only") return ACTIVESTATE::ACTIVEINXLIGHTSONLY;
		return ACTIVESTATE::ACTIVE;
	}

	static std::string DecodeActiveState(ACTIVESTATE state)
	{
		switch (state) {
		case ACTIVESTATE::ACTIVE:
			return "Active";
		case ACTIVESTATE::ACTIVEINXLIGHTSONLY:
			return "xLights Only";
		case ACTIVESTATE::INACTIVE:
			return "Inactive";
		}
		return "Active";
	}
};