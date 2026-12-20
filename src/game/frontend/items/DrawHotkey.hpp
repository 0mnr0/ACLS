#pragma once
#include "core/commands/HotkeySystem.hpp"

namespace YimMenu
{
	void DrawHotkey(CommandLink* link, std::string_view label);
	void DrawHotkeyBadge(std::string_view text, float spacing = 8.0f);
}