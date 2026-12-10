#pragma once
// Clean-room C ABI declarations for Epic Online Services SDK 1.17.0-39599718
// (EOSSDK-Win64-Shipping.dll). Zero proprietary Epic headers included.

#include <cstddef>
#include <cstdint>

#pragma pack(push, 8)

namespace s2r::eos::abi
{

#if defined(_WIN32)
#define NOLA_EOS_CALL __stdcall
#else
#define NOLA_EOS_CALL
#endif

using EOS_Bool = int32_t;
constexpr EOS_Bool EOS_TRUE = 1;
constexpr EOS_Bool EOS_FALSE = 0;

using EOS_NotificationId = uint64_t;
constexpr EOS_NotificationId EOS_INVALID_NOTIFICATIONID = 0;

using EOS_LobbyId = const char *;

struct EOS_PlatformHandle;
struct EOS_ConnectHandle;
struct EOS_LobbyHandle;
struct EOS_LobbySearchHandle;
struct EOS_LobbyDetailsHandle;
struct EOS_LobbyModificationHandle;
struct EOS_ProductUserIdDetails;
struct EOS_ContinuanceTokenDetails;
struct EOS_P2PHandle;

using EOS_HPlatform = EOS_PlatformHandle *;
using EOS_HConnect = EOS_ConnectHandle *;
using EOS_HLobby = EOS_LobbyHandle *;
using EOS_HLobbySearch = EOS_LobbySearchHandle *;
using EOS_HLobbyDetails = EOS_LobbyDetailsHandle *;
using EOS_HLobbyModification = EOS_LobbyModificationHandle *;
using EOS_ProductUserId = EOS_ProductUserIdDetails *;
using EOS_ContinuanceToken = EOS_ContinuanceTokenDetails *;
using EOS_HP2P = EOS_P2PHandle *;

constexpr int32_t EOS_PRODUCTUSERID_MAX_LENGTH = 32;

enum class EOS_EResult : int32_t
{
    EOS_Success = 0,
    EOS_NoConnection = 1,
    EOS_InvalidCredentials = 2,
    EOS_InvalidUser = 3,
    EOS_AccessDenied = 5,
    EOS_TooManyRequests = 8,
    EOS_InvalidParameters = 10,
    EOS_IncompatibleVersion = 13,
    EOS_AlreadyConfigured = 15,
    EOS_Canceled = 17,
    EOS_NotFound = 18,
    EOS_LimitExceeded = 22,
    EOS_DuplicateNotAllowed = 24,
    EOS_Lobby_PresenceLobbyExists = 4007,
};

// Platform flags (1.17.0)
constexpr uint64_t EOS_PF_LOADING_IN_EDITOR = 0x00001ULL;
constexpr uint64_t EOS_PF_DISABLE_OVERLAY = 0x00004ULL;
constexpr uint64_t EOS_PF_DISABLE_SOCIAL_OVERLAY = 0x00080ULL;

constexpr int32_t EOS_INITIALIZE_API_LATEST = 4;
struct EOS_InitializeOptions
{
    int32_t ApiVersion;
    void *AllocateMemoryFunction;
    void *ReallocateMemoryFunction;
    void *ReleaseMemoryFunction;
    const char *ProductName;
    const char *ProductVersion;
    void *Reserved;
    void *SystemInitializeOptions;
    void *OverrideThreadAffinity;
};
static_assert(sizeof(EOS_InitializeOptions) == 72);

struct EOS_Platform_ClientCredentials
{
    const char *ClientId;
    const char *ClientSecret;
};
static_assert(sizeof(EOS_Platform_ClientCredentials) == 16);

constexpr int32_t EOS_PLATFORM_OPTIONS_API_12 = 12;
constexpr int32_t EOS_PLATFORM_OPTIONS_API_LATEST = 14;
struct EOS_Platform_Options
{
    int32_t ApiVersion;
    void *Reserved;
    const char *ProductId;
    const char *SandboxId;
    EOS_Platform_ClientCredentials ClientCredentials;
    EOS_Bool bIsServer;
    const char *EncryptionKey;
    const char *OverrideCountryCode;
    const char *OverrideLocaleCode;
    const char *DeploymentId;
    uint64_t Flags;
    const char *CacheDirectory;
    uint32_t TickBudgetInMilliseconds;
    void *RTCOptions;
    void *IntegratedPlatformOptionsContainerHandle;
    void *SystemSpecificOptions;
    const double *TaskNetworkTimeoutSeconds;
};
static_assert(offsetof(EOS_Platform_Options, Flags) == 0x58);

// Connect
enum class EOS_EExternalCredentialType : int32_t
{
    EOS_ECT_EPIC = 0,
    EOS_ECT_DEVICEID_ACCESS_TOKEN = 10,
};

constexpr int32_t EOS_CONNECT_CREATEDEVICEID_API_LATEST = 1;
struct EOS_Connect_CreateDeviceIdOptions
{
    int32_t ApiVersion;
    const char *DeviceModel;
};

struct EOS_Connect_CreateDeviceIdCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
};

constexpr int32_t EOS_CONNECT_CREDENTIALS_API_LATEST = 1;
struct EOS_Connect_Credentials
{
    int32_t ApiVersion;
    const char *Token;
    EOS_EExternalCredentialType Type;
};

constexpr int32_t EOS_CONNECT_USERLOGININFO_API_LATEST = 2;
struct EOS_Connect_UserLoginInfo
{
    int32_t ApiVersion;
    const char *DisplayName;
    const char *NsaIdToken;
};

constexpr int32_t EOS_CONNECT_LOGIN_API_LATEST = 2;
struct EOS_Connect_LoginOptions
{
    int32_t ApiVersion;
    const EOS_Connect_Credentials *Credentials;
    const EOS_Connect_UserLoginInfo *UserLoginInfo;
};

struct EOS_Connect_LoginCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_ProductUserId LocalUserId;
    EOS_ContinuanceToken ContinuanceToken;
};

constexpr int32_t EOS_CONNECT_CREATEUSER_API_LATEST = 1;
struct EOS_Connect_CreateUserOptions
{
    int32_t ApiVersion;
    EOS_ContinuanceToken ContinuanceToken;
};

struct EOS_Connect_CreateUserCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_ProductUserId LocalUserId;
};

constexpr int32_t EOS_CONNECT_ADDNOTIFYAUTHEXPIRATION_API_LATEST = 1;
struct EOS_Connect_AddNotifyAuthExpirationOptions
{
    int32_t ApiVersion;
};

struct EOS_Connect_AuthExpirationCallbackInfo
{
    void *ClientData;
    EOS_ProductUserId LocalUserId;
};

// Lobby
enum class EOS_ELobbyPermissionLevel : int32_t
{
    EOS_LPL_PUBLICADVERTISED = 0,
    EOS_LPL_JOINVIAPRESENCE = 1,
    EOS_LPL_INVITEONLY = 2,
};

enum class EOS_ELobbyAttributeVisibility : int32_t
{
    EOS_LAV_PUBLIC = 0,
    EOS_LAV_PRIVATE = 1,
};

enum class EOS_EAttributeType : int32_t
{
    EOS_AT_BOOLEAN = 0,
    EOS_AT_INT64 = 1,
    EOS_AT_DOUBLE = 2,
    EOS_AT_STRING = 3,
};

enum class EOS_EComparisonOp : int32_t
{
    EOS_CO_EQUAL = 0,
    EOS_CO_NOTEQUAL = 1,
};

enum class EOS_ELobbyMemberStatus : int32_t
{
    EOS_LMS_JOINED = 0,
    EOS_LMS_LEFT = 1,
    EOS_LMS_DISCONNECTED = 2,
    EOS_LMS_KICKED = 3,
    EOS_LMS_PROMOTED = 4,
    EOS_LMS_CLOSED = 5,
};

constexpr int32_t EOS_LOBBY_ATTRIBUTEDATA_API_LATEST = 1;
struct EOS_Lobby_AttributeData
{
    int32_t ApiVersion;
    const char *Key;
    union
    {
        int64_t AsInt64;
        double AsDouble;
        EOS_Bool AsBool;
        const char *AsUtf8;
    } Value;
    EOS_EAttributeType ValueType;
};

constexpr int32_t EOS_LOBBY_ATTRIBUTE_API_LATEST = 1;
struct EOS_Lobby_Attribute
{
    int32_t ApiVersion;
    EOS_Lobby_AttributeData *Data;
    EOS_ELobbyAttributeVisibility Visibility;
};

constexpr int32_t EOS_LOBBY_CREATELOBBY_API_8 = 8;
constexpr int32_t EOS_LOBBY_CREATELOBBY_API_LATEST = 10;
struct EOS_Lobby_CreateLobbyOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    uint32_t MaxLobbyMembers;
    EOS_ELobbyPermissionLevel PermissionLevel;
    EOS_Bool bPresenceEnabled;
    EOS_Bool bAllowInvites;
    const char *BucketId;
    EOS_Bool bDisableHostMigration;
    EOS_Bool bEnableRTCRoom;
    const void *LocalRTCOptions;
    EOS_LobbyId LobbyId;
    EOS_Bool bEnableJoinById;
    EOS_Bool bRejoinAfterKickRequiresInvite;
    const uint32_t *AllowedPlatformIds;
    uint32_t AllowedPlatformIdsCount;
    EOS_Bool bCrossplayOptOut;
};

struct EOS_Lobby_CreateLobbyCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBY_JOINLOBBY_API_3 = 3;
struct EOS_Lobby_JoinLobbyOptions
{
    int32_t ApiVersion;
    EOS_HLobbyDetails LobbyDetailsHandle;
    EOS_ProductUserId LocalUserId;
    EOS_Bool bPresenceEnabled;
    const void *LocalRTCOptions;
};

struct EOS_Lobby_JoinLobbyCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBY_LEAVELOBBY_API_LATEST = 1;
struct EOS_Lobby_LeaveLobbyOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_LobbyId LobbyId;
};

struct EOS_Lobby_LeaveLobbyCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBY_DESTROYLOBBY_API_LATEST = 1;
struct EOS_Lobby_DestroyLobbyOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_LobbyId LobbyId;
};

struct EOS_Lobby_DestroyLobbyCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST = 1;
struct EOS_Lobby_UpdateLobbyModificationOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBY_UPDATELOBBY_API_LATEST = 1;
struct EOS_Lobby_UpdateLobbyOptions
{
    int32_t ApiVersion;
    EOS_HLobbyModification LobbyModificationHandle;
};

struct EOS_Lobby_UpdateLobbyCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST = 2;
struct EOS_LobbyModification_AddAttributeOptions
{
    int32_t ApiVersion;
    const EOS_Lobby_AttributeData *Attribute;
    EOS_ELobbyAttributeVisibility Visibility;
};

constexpr int32_t EOS_LOBBYMODIFICATION_SETMAXMEMBERS_API_LATEST = 1;
struct EOS_LobbyModification_SetMaxMembersOptions
{
    int32_t ApiVersion;
    uint32_t MaxMembers;
};

constexpr int32_t EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST = 1;
struct EOS_Lobby_CreateLobbySearchOptions
{
    int32_t ApiVersion;
    uint32_t MaxResults;
};

constexpr int32_t EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST = 1;
struct EOS_LobbySearch_SetParameterOptions
{
    int32_t ApiVersion;
    const EOS_Lobby_AttributeData *Parameter;
    EOS_EComparisonOp ComparisonOp;
};

constexpr int32_t EOS_LOBBYSEARCH_SETTARGETUSERID_API_LATEST = 1;
struct EOS_LobbySearch_SetTargetUserIdOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId TargetUserId;
};

constexpr int32_t EOS_LOBBYSEARCH_FIND_API_LATEST = 1;
struct EOS_LobbySearch_FindOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
};

struct EOS_LobbySearch_FindCallbackInfo
{
    EOS_EResult ResultCode;
    void *ClientData;
};

constexpr int32_t EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST = 1;
struct EOS_LobbySearch_GetSearchResultCountOptions
{
    int32_t ApiVersion;
};

constexpr int32_t EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST = 1;
struct EOS_LobbySearch_CopySearchResultByIndexOptions
{
    int32_t ApiVersion;
    uint32_t LobbyIndex;
};

constexpr int32_t EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST = 1;
struct EOS_Lobby_CopyLobbyDetailsHandleOptions
{
    int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LocalUserId;
};

constexpr int32_t EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST = 1;
struct EOS_LobbyDetails_GetLobbyOwnerOptions
{
    int32_t ApiVersion;
};

constexpr int32_t EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST = 1;
struct EOS_LobbyDetails_GetMemberCountOptions
{
    int32_t ApiVersion;
};

constexpr int32_t EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST = 1;
struct EOS_LobbyDetails_GetMemberByIndexOptions
{
    int32_t ApiVersion;
    uint32_t MemberIndex;
};

constexpr int32_t EOS_LOBBYDETAILS_COPYINFO_API_LATEST = 1;
struct EOS_LobbyDetails_CopyInfoOptions
{
    int32_t ApiVersion;
};

struct EOS_LobbyDetails_Info
{
    int32_t ApiVersion;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId LobbyOwnerUserId;
    EOS_ELobbyPermissionLevel PermissionLevel;
    uint32_t AvailableSlots;
    uint32_t MaxMembers;
    EOS_Bool bAllowInvites;
    const char *BucketId;
    EOS_Bool bAllowHostMigration;
    EOS_Bool bRTCRoomEnabled;
    EOS_Bool bAllowJoinById;
    EOS_Bool bRejoinAfterKickRequiresInvite;
    EOS_Bool bPresenceEnabled;
    const uint32_t *AllowedPlatformIds;
    uint32_t AllowedPlatformIdsCount;
};

constexpr int32_t EOS_LOBBYDETAILS_COPYATTRIBUTEBYKEY_API_LATEST = 1;
struct EOS_LobbyDetails_CopyAttributeByKeyOptions
{
    int32_t ApiVersion;
    const char *AttrKey;
};

constexpr int32_t EOS_LOBBY_ADDNOTIFYLOBBYUPDATERECEIVED_API_LATEST = 1;
struct EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions
{
    int32_t ApiVersion;
};
struct EOS_Lobby_LobbyUpdateReceivedCallbackInfo
{
    void *ClientData;
    EOS_LobbyId LobbyId;
};

constexpr int32_t EOS_LOBBY_ADDNOTIFYLOBBYMEMBERUPDATERECEIVED_API_LATEST = 1;
struct EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions
{
    int32_t ApiVersion;
};
struct EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo
{
    void *ClientData;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId TargetUserId;
};

constexpr int32_t EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST = 1;
struct EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions
{
    int32_t ApiVersion;
};
struct EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo
{
    void *ClientData;
    EOS_LobbyId LobbyId;
    EOS_ProductUserId TargetUserId;
    EOS_ELobbyMemberStatus CurrentStatus;
};

// P2P
constexpr int32_t EOS_P2P_SOCKETID_API_LATEST = 1;
struct EOS_P2P_SocketId
{
    int32_t ApiVersion;
    char SocketName[33];
};
static_assert(sizeof(EOS_P2P_SocketId) == 40);

enum class EOS_ERelayControl : int32_t
{
    EOS_ERC_NoRelays = 0,
    EOS_ERC_AllowRelays = 1,
    EOS_ERC_ForceRelays = 2,
};

enum class EOS_EPacketReliability : int32_t
{
    EOS_PR_UnreliableUnordered = 0,
    EOS_PR_ReliableUnordered = 1,
    EOS_PR_ReliableOrdered = 2,
};

constexpr int32_t EOS_P2P_SETPACKETQUEUESIZE_API_LATEST = 1;
struct EOS_P2P_SetPacketQueueSizeOptions
{
    int32_t ApiVersion;
    uint64_t IncomingPacketQueueMaxSizeBytes;
    uint64_t OutgoingPacketQueueMaxSizeBytes;
};

constexpr int32_t EOS_P2P_SETRELAYCONTROL_API_LATEST = 1;
struct EOS_P2P_SetRelayControlOptions
{
    int32_t ApiVersion;
    EOS_ERelayControl RelayControl;
};

constexpr int32_t EOS_P2P_SENDPACKET_API_LATEST = 3;
struct EOS_P2P_SendPacketOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
    uint8_t Channel;
    uint32_t DataLengthBytes;
    const void *Data;
    EOS_Bool bAllowDelayedDelivery;
    EOS_EPacketReliability Reliability;
    EOS_Bool bDisableAutoAcceptConnection;
};
static_assert(sizeof(EOS_P2P_SendPacketOptions) == 64);
static_assert(offsetof(EOS_P2P_SendPacketOptions, SocketId) == 0x18);
static_assert(offsetof(EOS_P2P_SendPacketOptions, Channel) == 0x20);
static_assert(offsetof(EOS_P2P_SendPacketOptions, DataLengthBytes) == 0x24);
static_assert(offsetof(EOS_P2P_SendPacketOptions, Data) == 0x28);
static_assert(offsetof(EOS_P2P_SendPacketOptions, bAllowDelayedDelivery) == 0x30);
static_assert(offsetof(EOS_P2P_SendPacketOptions, Reliability) == 0x34);
static_assert(offsetof(EOS_P2P_SendPacketOptions, bDisableAutoAcceptConnection) == 0x38);

constexpr int32_t EOS_P2P_RECEIVEPACKET_API_LATEST = 2;
struct EOS_P2P_ReceivePacketOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    uint32_t MaxDataSizeBytes;
    const uint8_t *RequestedChannel;
};
static_assert(sizeof(EOS_P2P_ReceivePacketOptions) == 32);
static_assert(offsetof(EOS_P2P_ReceivePacketOptions, MaxDataSizeBytes) == 0x10);
static_assert(offsetof(EOS_P2P_ReceivePacketOptions, RequestedChannel) == 0x18);

constexpr int32_t EOS_P2P_ACCEPTCONNECTION_API_LATEST = 1;
struct EOS_P2P_AcceptConnectionOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
};

constexpr int32_t EOS_P2P_CLOSECONNECTION_API_LATEST = 1;
struct EOS_P2P_CloseConnectionOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
};

constexpr int32_t EOS_P2P_CLOSECONNECTIONS_API_LATEST = 1;
struct EOS_P2P_CloseConnectionsOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const EOS_P2P_SocketId *SocketId;
};

constexpr int32_t EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST = 1;
struct EOS_P2P_AddNotifyPeerConnectionRequestOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const EOS_P2P_SocketId *SocketId;
};
struct EOS_P2P_OnIncomingConnectionRequestInfo
{
    void *ClientData;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
};

constexpr int32_t EOS_P2P_ADDNOTIFYPEERCONNECTIONESTABLISHED_API_LATEST = 1;
struct EOS_P2P_AddNotifyPeerConnectionEstablishedOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const EOS_P2P_SocketId *SocketId;
};
struct EOS_P2P_OnPeerConnectionEstablishedInfo
{
    void *ClientData;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
    int32_t ConnectionType;
    int32_t NetworkType;
};

constexpr int32_t EOS_P2P_ADDNOTIFYPEERCONNECTIONINTERRUPTED_API_LATEST = 1;
struct EOS_P2P_AddNotifyPeerConnectionInterruptedOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const EOS_P2P_SocketId *SocketId;
};
struct EOS_P2P_OnPeerConnectionInterruptedInfo
{
    void *ClientData;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
};

constexpr int32_t EOS_P2P_ADDNOTIFYPEERCONNECTIONCLOSED_API_LATEST = 1;
struct EOS_P2P_AddNotifyPeerConnectionClosedOptions
{
    int32_t ApiVersion;
    EOS_ProductUserId LocalUserId;
    const EOS_P2P_SocketId *SocketId;
};
struct EOS_P2P_OnRemoteConnectionClosedInfo
{
    void *ClientData;
    EOS_ProductUserId LocalUserId;
    EOS_ProductUserId RemoteUserId;
    const EOS_P2P_SocketId *SocketId;
    int32_t Reason;
};

constexpr int32_t EOS_P2P_ADDNOTIFYINCOMINGPACKETQUEUEFULL_API_LATEST = 1;
struct EOS_P2P_AddNotifyIncomingPacketQueueFullOptions
{
    int32_t ApiVersion;
};
struct EOS_P2P_OnIncomingPacketQueueFullInfo
{
    void *ClientData;
    uint64_t PacketQueueMaxSizeBytes;
    uint64_t PacketQueueCurrentSizeBytes;
    EOS_ProductUserId OverflowPacketLocalUserId;
    uint8_t OverflowPacketChannel;
    uint32_t OverflowPacketSizeBytes;
};

} // namespace s2r::eos::abi

#pragma pack(pop)
