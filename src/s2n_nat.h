#pragma once
#include <cstdint>

namespace s2n_nat
{
// Read-only, order-independent 64-bit digests of the NPC uid sets. The host hashes every uid it has
// selected; the client hashes every uid it holds a copy for. Both sides only agree when the host's
// selection has been applied, so the digest is diagnostic, not authoritative.
uint64_t host_digest_uids();
uint64_t client_digest_uids();
} // namespace s2n_nat
