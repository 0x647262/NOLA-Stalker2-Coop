#pragma once
#include "s2m_wsplice.h"

#include <cstddef>
#include <string>

namespace s2m_oodle
{
inline constexpr size_t kMaxDecompressBlockBytes = 4u * 1024u * 1024u;
auto ready(std::string &err) -> bool;
auto codec() -> s2m_wsplice::Codec;
bool decompress_block(const void *src, size_t srcLen, void *dst, size_t rawLen, std::string *err = nullptr);
} // namespace s2m_oodle
