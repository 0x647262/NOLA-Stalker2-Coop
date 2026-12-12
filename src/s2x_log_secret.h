#pragma once
#include <string_view>

namespace x0
{
// Log redaction registrations beyond the generic x0::log_add_secret (OS account, Steam/EOS personas).

// A configured or chosen peer address: `name`, `name:port` or `[name]:port`. Registers the bare host name in the
// reserved tier; IP literals and loopback are ignored (the scrubber masks those itself). Call it before the first log
// line that prints the address.
void log_add_peer_secret(std::string_view addr);

// A machine name learned from the LAN (discovery replies). Kept in a small bounded tier so a hostile network cannot
// crowd out the reserved names; generic words such as "host" are ignored.
void log_add_lan_secret(std::string_view name);
} // namespace x0
