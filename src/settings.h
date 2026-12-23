#pragma once
#include <string>
#include <vector>
namespace arm32{
void settings_load();
std::string setting(const char* key);
bool setting_on(const char* key,bool fallback);
const std::string& app_package();
std::vector<std::string> app_data_folders();
}
