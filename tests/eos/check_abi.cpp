#include "s2r_eos_abi.h"
#include <cstdio>

#ifdef NOLA_EOS_SDK_DIR
#include <eos_sdk.h>
#include <eos_connect.h>
#include <eos_lobby.h>
#include <eos_p2p.h>

static_assert(sizeof(s2r::eos::abi::EOS_InitializeOptions) == sizeof(::EOS_InitializeOptions));
static_assert(sizeof(s2r::eos::abi::EOS_P2P_SocketId) == sizeof(::EOS_P2P_SocketId));
static_assert(sizeof(s2r::eos::abi::EOS_P2P_SendPacketOptions) == sizeof(::EOS_P2P_SendPacketOptions));
static_assert(sizeof(s2r::eos::abi::EOS_P2P_ReceivePacketOptions) == sizeof(::EOS_P2P_ReceivePacketOptions));
static_assert(static_cast<int>(s2r::eos::abi::EOS_EResult::EOS_DuplicateNotAllowed) ==
              static_cast<int>(::EOS_EResult::EOS_DuplicateNotAllowed));
static_assert(static_cast<int>(s2r::eos::abi::EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN) ==
              static_cast<int>(::EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN));
#endif

int main()
{
    using namespace s2r::eos::abi;
    static_assert(sizeof(EOS_Bool) == 4);
    static_assert(sizeof(EOS_InitializeOptions) == 72);
    static_assert(offsetof(EOS_Platform_Options, Flags) == 0x58);
    static_assert(sizeof(EOS_P2P_SocketId) == 40);
    static_assert(sizeof(EOS_P2P_SendPacketOptions) == 64);
    static_assert(sizeof(EOS_P2P_ReceivePacketOptions) == 32);
    std::puts("EOS ABI CHECK OK");
    return 0;
}
