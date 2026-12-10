#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define NOLA_MOD_API_V1_VERSION 1u

    typedef void(__cdecl *NolaModEventFn)(int sender_pid, const char *mod_id, const char *key, const char *payload,
                                          size_t payload_len, void *user);

    typedef struct NolaModApiV1
    {
        uint32_t struct_size;
        uint32_t api_version;
        int(__cdecl *is_coop)(void);
        int(__cdecl *is_host)(void);
        int(__cdecl *my_pid)(void);
        int(__cdecl *emit_event)(const char *mod_id, const char *key, const char *payload, size_t payload_len);
        int(__cdecl *set_player_state)(const char *mod_id, const char *key, const char *val, size_t val_len);
        int(__cdecl *set_world_state)(const char *mod_id, const char *key, const char *val, size_t val_len);
        int(__cdecl *get_player_state)(int pid, const char *mod_id, const char *key, char *out_buf, size_t out_cap,
                                       size_t *out_len);
        int(__cdecl *get_world_state)(const char *mod_id, const char *key, char *out_buf, size_t out_cap,
                                      size_t *out_len);
        uint64_t(__cdecl *subscribe_events)(const char *mod_id_filter, NolaModEventFn fn, void *user);
        void(__cdecl *unsubscribe_events)(uint64_t handle);
    } NolaModApiV1;

    typedef const NolaModApiV1 *(__cdecl *NolaGetModApiV1Fn)(void);

    __declspec(dllexport) const NolaModApiV1 *__cdecl nola_get_mod_api_v1(void);

#ifdef __cplusplus
}
#endif
