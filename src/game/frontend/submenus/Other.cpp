#include "Other.hpp"
#include "game/frontend/items/Items.hpp"

namespace YimMenu::Submenus
{
	Other::Other() :
		#define ICON_FA_GLOBE "\xef\x82\xac"
	    Submenu::Submenu("Other", ICON_FA_GLOBE)
	{
		auto main = std::make_shared<Category>("Main");
		auto otherOpts = std::make_shared<Group>("Other", -1);

		otherOpts->AddItem(std::make_shared<BoolCommandItem>("enablecreatordevmode"_J));
		otherOpts->AddItem(std::make_shared<BoolCommandItem>("nocalls"_J));
		otherOpts->AddItem(std::make_shared<BoolCommandItem>("extendedcamera"_J, "Camera Distance Multiplier", "RShift"));
		otherOpts->AddItem(std::make_shared<ConditionalItem>("extendedcamera"_J,
		    std::make_shared<FloatCommandItem>("cameradistancemultiplier"_J, "Multiplier", true, std::vector<std::string>{"<-", "->"})));
		otherOpts->AddItem(std::make_shared<ConditionalItem>("extendedcamera"_J,
		    std::make_shared<FloatCommandItem>("cameraheightmultiplier"_J, "Height Multiplier", true, std::vector<std::string>{"\xE2\x86\x91", "\xE2\x86\x93"})));

		main->AddItem(std::move(otherOpts));
		AddCategory(std::move(main));
	}
}
