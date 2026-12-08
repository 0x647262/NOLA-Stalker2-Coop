#pragma once
#include <string>

namespace s2m_vault
{
    void host_on_load(const std::string& hguid);
    void host_on_save(const std::string& hguid);
    void client_on_host_save_loaded(const std::string& hguid, int hs, int kh);
    void client_push_now(const std::string& why);
    bool client_upload_busy();
    bool client_restore_pending();
}
