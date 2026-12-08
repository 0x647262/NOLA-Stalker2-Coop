#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    bool s2n_save_api_info(std::string* dir, std::string* stamp, std::string* plat, std::string* newest);
    bool s2n_save_api_list(std::string* out);
    void s2n_save_api_set_folder(const std::wstring* f);
    bool s2n_save_api_folder(std::wstring* out);
}
