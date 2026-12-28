// Item catalogue loader for the Items tab (see items.h). Parsed once on a worker thread; compiled
// with /EHsc so a broken items.json can never take the game down.

#include "items.h"

#include "log.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <cctype>
#include <fstream>
#include <thread>

namespace items {
namespace {

std::atomic<int> g_state{0}; // 0 idle, 1 loading, 2 ready, 3 failed
std::vector<Item> g_items;
std::wstring g_iconDir;
std::string g_error;

std::wstring localAppData()
{
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    return n ? std::wstring(buf) : std::wstring();
}

std::wstring trim(std::wstring s)
{
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ' || s.back() == L'\\' || s.back() == L'/'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == L' ')
        ++i;
    return s.substr(i);
}

// Catalogue root: items-path.txt (UTF-8, first line) or %LOCALAPPDATA%\EnshroudedMenu\items.
std::wstring catalogueRoot()
{
    std::wstring base = localAppData() + L"\\EnshroudedMenu";
    std::ifstream f(base + L"\\items-path.txt", std::ios::binary);
    std::string line;
    if (f && std::getline(f, line) && !line.empty()) {
        int n = MultiByteToWideChar(CP_UTF8, 0, line.data(), int(line.size()), nullptr, 0);
        std::wstring w(size_t(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, line.data(), int(line.size()), w.data(), n);
        w = trim(w);
        if (!w.empty())
            return w;
    }
    return base + L"\\items";
}

Group groupOf(const std::string& c)
{
    if (c == "Materials")
        return Group::Materials;
    if (c == "Consumables" || c == "AnimalFood")
        return Group::Food;
    if (c == "Ammunition")
        return Group::Ammo;
    if (c == "BuildTools")
        return Group::Building;
    if (c == "Weapons" || c == "WeaponGem")
        return Group::Weapons;
    if (c == "Equipment")
        return Group::Armor;
    if (c == "Tools" || c == "FishingRod" || c == "Instrument")
        return Group::Tools;
    return Group::Other;
}

std::string lower(std::string s)
{
    for (char& ch : s)
        ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

void worker()
{
    try {
        std::wstring root = catalogueRoot();
        std::ifstream f(root + L"\\data\\items.json", std::ios::binary);
        if (!f) {
            g_error = "Item catalogue not found. Put the path of an Enschrouded-Items folder in "
                      "%LOCALAPPDATA%\\EnshroudedMenu\\items-path.txt";
            g_state = 3;
            LOG("items: no data\\items.json under the catalogue folder");
            return;
        }
        nlohmann::json j = nlohmann::json::parse(f);
        std::vector<Item> out;
        out.reserve(j.size());
        for (const auto& e : j) {
            Item it;
            std::string id = e.value("id", std::string());
            it.id = uint32_t(std::strtoul(id.c_str(), nullptr, 10));
            it.name = e.value("name", std::string());
            if (!it.id || it.name.empty())
                continue;
            it.category = e.value("category", std::string());
            it.rarity = e.value("rarity", std::string());
            it.maxStack = e.value("maxStack", 1u);
            it.hasIcon = e.contains("icon") && e["icon"].is_string();
            it.group = groupOf(it.category);
            it.search = lower(it.name + " " + e.value("debugName", std::string()));
            out.push_back(std::move(it));
        }
        g_items = std::move(out);
        g_iconDir = root + L"\\images\\icons\\";
        g_state = 2;
        LOG("items: %zu items loaded", g_items.size());
    } catch (const std::exception& ex) {
        g_error = std::string("Item catalogue could not be read: ") + ex.what();
        g_state = 3;
        LOG("items: %s", g_error.c_str());
    }
}

} // namespace

void load()
{
    int expected = 0;
    if (g_state.compare_exchange_strong(expected, 1))
        std::thread(worker).detach();
}

bool ready()
{
    return g_state.load() == 2;
}

const char* error()
{
    return g_state.load() == 3 ? g_error.c_str() : nullptr;
}

const std::vector<Item>& all()
{
    static const std::vector<Item> empty;
    return ready() ? g_items : empty;
}

const std::wstring& iconDir()
{
    static const std::wstring empty;
    return ready() ? g_iconDir : empty;
}

const char* groupName(Group g)
{
    static const char* const names[] = {"All", "Materials", "Food", "Ammo", "Building", "Weapons", "Armor", "Tools", "Other"};
    int i = int(g);
    return i >= 0 && i < int(Group::Count) ? names[i] : "";
}

} // namespace items
