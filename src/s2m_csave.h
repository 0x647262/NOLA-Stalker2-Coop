#pragma once
#include <string>

#include "s2m_csave_logic.h"

namespace s2m_csave
{
csx::Store active_store();
bool reread_active();
bool active_store_dir(std::wstring &out);
} // namespace s2m_csave
