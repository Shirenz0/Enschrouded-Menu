#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Item catalogue for the Items tab: data/items.json and images/icons/<id>.png of an
// Enschrouded-Items checkout. The folder comes from %LOCALAPPDATA%\EnshroudedMenu\items-path.txt
// (first line), else %LOCALAPPDATA%\EnshroudedMenu\items. Nothing of the game ships with E-Menu.
namespace items {

enum class Group { All, Materials, Food, Ammo, Building, Weapons, Armor, Tools, Other, Count };

struct Item {
    uint32_t id = 0;
    std::string name;     // display name
    std::string search;   // lower-case name + debug name, for filtering
    std::string category; // catalogue category
    std::string rarity;
    Group group = Group::Other;
    uint32_t maxStack = 1;
    bool hasIcon = false;
};

// Starts loading in the background (once). Safe to call every frame.
void load();
bool ready();
// Error text when loading failed (no catalogue folder etc.), else nullptr.
const char* error();
const std::vector<Item>& all();
const char* groupName(Group g);
// Folder that holds images/icons (with trailing backslash), empty until ready.
const std::wstring& iconDir();

// Stackable items (materials, food, ammo, blocks) can be given now; gear comes later.
inline bool giveable(const Item& it)
{
    return it.maxStack > 1;
}

} // namespace items
