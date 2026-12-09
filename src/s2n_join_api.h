#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    bool s2n_join_api_host(const std::wstring *br, int kh, double nowS, std::string *out);
    bool s2n_join_api_get(const std::wstring *br, std::string *state, std::string *id, double *money,
                          std::string *items, std::string *qs, std::string *hand, std::string *w);
    bool s2n_join_api_mark(const std::wstring *br, const std::string *id, const std::string *st);
    bool s2n_join_api_want(const std::wstring *br, const std::string *id);
    bool s2n_join_api_in(const std::wstring *br, const std::string *id, std::string *state, std::string *detail);
    bool s2n_join_api_install(const std::wstring *br, const std::string *id, std::string *guid, int *kh,
                              std::string *cid, std::string *err);
    bool s2n_join_api_undo(const std::wstring *br, const std::string *guid);
    bool s2n_join_api_wpfreeze_guid(const std::wstring *br, int hs, int kh, const std::string *wantGuid,
                                    std::string *guid, std::string *err);
    bool s2n_join_api_wpfreeze(const std::wstring *br, int hs, int kh, std::string *guid, std::string *err);
    bool s2n_join_api_wpfreeze_start(const std::wstring *br, int hs, int kh, const std::string *wantGuid, uint64_t *seq,
                                     std::string *guid, std::string *err);
    bool s2n_join_api_wpfreeze_poll(uint64_t seq, bool *done, bool *ok, std::string *guid, std::string *err);
    void s2n_join_shutdown();
    bool s2n_join_api_wptake(const std::wstring *br, const std::string *id, int *kh, int *hs, std::string *cid,
                             long long *size, std::string *err);
    bool s2n_join_api_wplast(const std::wstring *br, std::string *file, std::string *cid, int *kh, int *hs);
    void s2n_join_api_wsp_pos(int has, float x, float y, float z);
    bool s2n_join_api_wspstart(const std::wstring *br, const std::string *dir, const std::string *guid,
                               const std::string *file, bool own, bool strip, std::string *err);
    bool s2n_join_api_wsppoll(std::string *state, std::string *detail);
    void s2n_join_api_wspcancel();
    bool s2n_join_api_snap(const std::wstring *br, uint64_t addr, const std::string *sids, const std::string *wc,
                           std::string *id, int *n, double *money, std::string *hand, bool *reused, std::string *err);
    bool s2n_join_api_snapworn(const std::wstring *br, std::string *out);
    bool s2n_join_api_worn(uint64_t pawn, std::string *out);
    bool s2n_join_api_worn_extra(uint64_t pawn, std::string *out);
    bool s2n_join_api_unequip(uint64_t pawn, int slot, std::string *err);
    bool s2n_join_api_equip_uid(uint64_t pawn, uint32_t uid, int slot, std::string *err);
    bool s2n_join_api_equip(uint64_t pawn, const std::string *sid, int slot, std::string *err);
    bool s2n_hand_sid(char *out, int cap);
    void s2n_join_api_test_dir(const std::wstring *d);
    void s2n_join_api_test_boot(long long ms);
}
