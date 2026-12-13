cmake_minimum_required(VERSION 3.18)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

set(TARGET NolaNative)
project(${TARGET})

option(NOLA_LTO "enable /GL + /LTCG whole-program optimization (enable for release/dist builds)" OFF)
option(NOLA_PCH "enable precompiled header for NolaNative" ON)
option(NOLA_WERROR "treat compiler warnings as errors on NolaNative (MSVC /WX)" ON)
option(NOLA_PDB "emit NolaNative.pdb beside the DLL for offline symbolization (never shipped in NOLA.zip)" ON)
option(NOLA_ANALYZE "enable opt-in MSVC /analyze static analysis on NolaNative (isolated build dir; PREfast warnings stay non-fatal)" OFF)

get_filename_component(NOLA_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(NOLA_GAME_DIR "C:/Program Files (x86)/Steam/steamapps/common/S.T.A.L.K.E.R. 2 Heart of Chornobyl" CACHE PATH "S.T.A.L.K.E.R. 2 install root")
set(NOLA_MODS_DIR "" CACHE PATH "Optional third-party ~mods folder to overlay into build-local TSVs and zzzzzz_Nola_P.pak (leaves repo data/ untouched)")
set(NOLA_MOD_QUESTS "off" CACHE STRING "Optional comma-separated allowlist of brand-new modded QuestSIDs to mirror ('off' by default)")
set(NOLA_DIST_DIR "${CMAKE_BINARY_DIR}/dist/NOLA" CACHE PATH "Drop-in Stalker2/ staging directory")
set(NOLA_DIST_ZIP "${CMAKE_BINARY_DIR}/dist/NOLA.zip" CACHE FILEPATH "Drop-in Stalker2/ release zip")
set(NOLA_PAK_OUT "${CMAKE_BINARY_DIR}/dist/zzzzzz_Nola_P.pak" CACHE FILEPATH "Generated NOLA pak output")
find_program(NOLA_UV uv)
if(NOLA_UV)
    set(NOLA_PY "${NOLA_UV}" run --no-project python -I)
else()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    set(NOLA_PY "${Python3_EXECUTABLE}" -I)
endif()

set(NOLA_DATA_DIR "${NOLA_REPO_ROOT}/data")
set(S2X_DATA_RC "${CMAKE_CURRENT_SOURCE_DIR}/s2x_data.rc")
if(NOLA_MODS_DIR)
    set(NOLA_DATA_DIR "${CMAKE_BINARY_DIR}/mod_data")
    set(S2X_DATA_RC "${NOLA_DATA_DIR}/s2x_data.rc")
    set(NOLA_PAKS_STAMP_FILE "${NOLA_DATA_DIR}/.paks_stamp")
    set(NOLA_DATA_STAMP_FILE "${NOLA_DATA_DIR}/.data_stamp")

    file(GLOB_RECURSE NOLA_MOD_PAKS CONFIGURE_DEPENDS "${NOLA_MODS_DIR}/*.pak")
    list(SORT NOLA_MOD_PAKS)
    set(NOLA_PAKS_SIG "${NOLA_MODS_DIR}\nNOLA_MOD_QUESTS=${NOLA_MOD_QUESTS}\n")
    foreach(mp ${NOLA_MOD_PAKS})
        get_filename_component(mp_name "${mp}" NAME)
        string(TOLOWER "${mp_name}" mp_low)
        if(NOT mp_low MATCHES "^zzzzzz+_nola")
            file(SIZE "${mp}" mp_sz)
            file(TIMESTAMP "${mp}" mp_ts UTC)
            string(APPEND NOLA_PAKS_SIG "${mp}|${mp_sz}|${mp_ts}\n")
        endif()
    endforeach()
    # s2u_artspawn.tsv is append-only and feeds the generated overlay, so a seed change must re-run the generators.
    set(_nola_as "${NOLA_REPO_ROOT}/data/s2u_artspawn.tsv")
    if(EXISTS "${_nola_as}")
        file(SHA256 "${_nola_as}" _nola_as_sha)
        string(APPEND NOLA_PAKS_SIG "artspawn_seed:${_nola_as_sha}\n")
    endif()
    string(SHA256 NOLA_PAKS_STAMP "${NOLA_PAKS_SIG}")

    # Hash other repo data/ tables separately so edits to flags.tsv/nola_runtime.tsv don't re-run mod_overlay + .cfg generators.
    file(GLOB NOLA_REPO_DATA CONFIGURE_DEPENDS "${NOLA_REPO_ROOT}/data/*.tsv" "${NOLA_REPO_ROOT}/data/*.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NOLA_REPO_DATA})
    list(SORT NOLA_REPO_DATA)
    set(NOLA_DATA_SIG "")
    foreach(df ${NOLA_REPO_DATA})
        get_filename_component(df_name "${df}" NAME)
        file(SHA256 "${df}" df_sha)
        string(APPEND NOLA_DATA_SIG "data:${df}|${df_sha}\n")
    endforeach()
    string(SHA256 NOLA_DATA_STAMP "${NOLA_DATA_SIG}")

    set(NOLA_OLD_PAKS_STAMP "")
    if(EXISTS "${NOLA_PAKS_STAMP_FILE}")
        file(READ "${NOLA_PAKS_STAMP_FILE}" NOLA_OLD_PAKS_STAMP)
        string(STRIP "${NOLA_OLD_PAKS_STAMP}" NOLA_OLD_PAKS_STAMP)
    endif()
    set(NOLA_OLD_DATA_STAMP "")
    if(EXISTS "${NOLA_DATA_STAMP_FILE}")
        file(READ "${NOLA_DATA_STAMP_FILE}" NOLA_OLD_DATA_STAMP)
        string(STRIP "${NOLA_OLD_DATA_STAMP}" NOLA_OLD_DATA_STAMP)
    endif()

    if(NOT EXISTS "${S2X_DATA_RC}" OR NOT NOLA_PAKS_STAMP STREQUAL NOLA_OLD_PAKS_STAMP)
        if(NOT NOLA_PY)
            message(FATAL_ERROR "NOLA_MODS_DIR requires uv or Python3 to generate ${S2X_DATA_RC}")
        endif()
        message(STATUS "NOLA: generating modded tables from ${NOLA_MODS_DIR} into ${NOLA_DATA_DIR}")
        execute_process(
            COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/refresh_gamedata.py"
                --reuse-work
                --game-dir "${NOLA_GAME_DIR}"
                --mods-dir "${NOLA_MODS_DIR}"
                --out-data "${NOLA_DATA_DIR}"
                --rc-out "${S2X_DATA_RC}"
            WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
            RESULT_VARIABLE NOLA_MOD_RC
        )
        if(NOT NOLA_MOD_RC EQUAL 0)
            message(FATAL_ERROR "NOLA: refresh_gamedata.py failed (${NOLA_MOD_RC}) for NOLA_MODS_DIR=${NOLA_MODS_DIR}")
        endif()
        file(WRITE "${NOLA_PAKS_STAMP_FILE}" "${NOLA_PAKS_STAMP}\n")
        file(WRITE "${NOLA_DATA_STAMP_FILE}" "${NOLA_DATA_STAMP}\n")
    elseif(NOT NOLA_DATA_STAMP STREQUAL NOLA_OLD_DATA_STAMP)
        if(NOT NOLA_PY)
            message(FATAL_ERROR "NOLA_MODS_DIR requires uv or Python3 to update ${S2X_DATA_RC}")
        endif()
        message(STATUS "NOLA: syncing non-generated repo tables into ${NOLA_DATA_DIR}")
        set(NOLA_CFG_GENERATED_TABLES
            loot_sids.tsv s2u_drop.tsv s2u_detector.tsv s2u_equip.tsv pup_armor_gen.tsv
            weapons_main.tsv diff_weapon_mult_main.tsv s2u_wshot.tsv
            revive_items.tsv revive_heal.tsv s2u_cont.tsv
            s2u_vendor.tsv s2u_trade.tsv s2u_cine.tsv
            s2u_triggers.tsv s2u_lockbehind.tsv
            s2u_qitems.tsv s2u_questitems.txt s2u_qevent.tsv s2u_qbranch.tsv s2u_qbranch_cov.tsv
            s2u_qcatch.tsv s2u_qobj.tsv s2u_qspeaker.tsv qmute_client.txt s2u_b164.tsv s2u_lootsp.tsv s2u_qpick.tsv
            s2u_artspawn.tsv s2u_anomaly.tsv s2u_destruct.tsv nat_classes.tsv nat_abilities.tsv
        )
        foreach(df ${NOLA_REPO_DATA})
            get_filename_component(df_name "${df}" NAME)
            list(FIND NOLA_CFG_GENERATED_TABLES "${df_name}" _nola_gen_idx)
            if(_nola_gen_idx EQUAL -1)
                configure_file("${df}" "${NOLA_DATA_DIR}/${df_name}" COPYONLY)
            endif()
        endforeach()
        execute_process(
            COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/gen_x0_data.py"
                --data-dir "${NOLA_DATA_DIR}"
                --rc-out "${S2X_DATA_RC}"
            WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
            RESULT_VARIABLE NOLA_RC_GEN_RC
        )
        if(NOT NOLA_RC_GEN_RC EQUAL 0)
            message(FATAL_ERROR "NOLA: gen_x0_data.py failed (${NOLA_RC_GEN_RC}) for ${NOLA_DATA_DIR}")
        endif()
        file(WRITE "${NOLA_DATA_STAMP_FILE}" "${NOLA_DATA_STAMP}\n")
    endif()
endif()

set(S2N_SOURCES "dllmain.cpp" "s2n_ai.cpp" "s2n_nat_hooks.cpp" "s2n_nat_look.cpp" "s2n_nat_host.cpp" "s2n_nat_client.cpp" "s2n_wpn.cpp" "s2n_b164.cpp" "s2n_ag.cpp" "s2n_save.cpp" "s2n_join.cpp")
set(S2X_SOURCES "s2x_flags.cpp" "s2x_io.cpp" "s2x_bridge.cpp" "s2x_sched.cpp" "s2x_ref.cpp" "s2x_lua.cpp" "s2x_ue.cpp" "s2x_nat.cpp" "s2x_istate.cpp" "s2x_istate_nat.cpp" "s2x_ui.cpp" "s2x_tut.cpp" "s2x_uiq.cpp" "s2x_buildchk.cpp" "s2x_fr.cpp" "s2x_hot.cpp" "s2x_modsub.cpp" "s2x_modbus.cpp" "${S2X_DATA_RC}")
set(S2M_SOURCES "s2m_bodies_pup.cpp" "s2m_bodies_anim.cpp" "s2m_bodies_tgt.cpp" "s2m_audio.cpp" "s2m_damage.cpp" "s2m_life_x0.cpp" "s2m_items_inv.cpp" "s2m_items_art.cpp" "s2m_items_loot.cpp" "s2m_items_drop.cpp" "s2m_items_qg.cpp" "s2m_items_x0.cpp" "s2m_world.cpp" "s2m_world_x0.cpp" "s2m_pop.cpp" "s2m_pop_x0.cpp"
    "s2m_quest_host.cpp" "s2m_quest_client.cpp" "s2m_quest_x0.cpp" "s2m_lock.cpp" "s2m_save.cpp" "s2m_save_x0.cpp" "s2m_vault.cpp" "s2m_travel.cpp" "s2m_travel_x0.cpp" "s2m_session.cpp" "s2m_session_x0.cpp"
    "s2m_wshot.cpp" "s2m_throw.cpp" "s2m_aiwatch.cpp" "s2m_console.cpp" "s2m_loadscreen.cpp" "s2m_solo.cpp" "s2m_menu.cpp" "s2m_csave.cpp" "s2m_pid.cpp" "s2m_savefile.cpp" "s2m_wpkg.cpp" "s2m_wsplice.cpp" "s2m_strip.cpp" "s2m_oodle.cpp" "s2m_lshold.cpp" "s2m_ldmgr.cpp" "s2m_alifenull.cpp" "s2m_fwar.cpp" "s2m_cgc_x0.cpp" "s2m_cgcmc_x0.cpp" "s2m_ixtap_x0.cpp" "s2m_qbranch.cpp" "s2m_text.cpp" "s2m_census.cpp" "s2m_pcompass.cpp" "s2m_qobj.cpp" "s2m_gather.cpp" "s2m_lockbehind.cpp")
set(S2R_SOURCES "s2r_bin.cpp" "s2r_net_relay.cpp" "s2r_net_hub.cpp" "s2r_net_bridge.cpp" "s2r_x0.cpp" "s2r_steam.cpp" "s2r_steam_x0.cpp" "s2r_eos.cpp" "s2r_eos_x0.cpp")

get_filename_component(S2X_DATA_RC_DIR "${S2X_DATA_RC}" DIRECTORY)
file(STRINGS "${S2X_DATA_RC}" S2X_DATA_LINES REGEX "RCDATA")
set(S2X_DATA_FILES "")
foreach(line ${S2X_DATA_LINES})
    if(line MATCHES "\"([^\"]+)\"")
        string(REPLACE "\\\\" "/" rel "${CMAKE_MATCH_1}")
        get_filename_component(abs "${rel}" ABSOLUTE BASE_DIR "${S2X_DATA_RC_DIR}")
        list(APPEND S2X_DATA_FILES "${abs}")
    endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${S2X_DATA_RC}")
set_source_files_properties("${S2X_DATA_RC}" PROPERTIES OBJECT_DEPENDS "${S2X_DATA_FILES}")

add_library(${TARGET} SHARED ${S2N_SOURCES} ${S2X_SOURCES} ${S2M_SOURCES} ${S2R_SOURCES})
target_compile_features(${TARGET} PRIVATE cxx_std_23)
target_compile_definitions(${TARGET} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN NOLA_TEXT_EXTERN S2X_DEVCMD S2X_FR)
if(NOLA_PCH AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    target_precompile_headers(${TARGET} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/nola_pch.h>")
endif()
target_include_directories(${TARGET} PRIVATE . "${NOLA_REPO_ROOT}/include")
target_link_libraries(${TARGET} PUBLIC UE4SS ws2_32 user32 bcrypt)
target_link_options(${TARGET} PRIVATE "/PDBALTPATH:$<TARGET_PDB_FILE_NAME:${TARGET}>")
if(MSVC)
    target_compile_options(${TARGET} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/Zc:__cplusplus;/W4;/w14477;/external:anglebrackets;/external:W0>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Game__Shipping__Win64>,$<CONFIG:Release>>>:/arch:AVX2;/Ob3;/Gw>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<BOOL:${NOLA_WERROR}>>:/WX>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<BOOL:${NOLA_ANALYZE}>>:/analyze;/analyze:WX-;/analyze:external->
    )
    set(_nola_lld FALSE)
    if(CMAKE_LINKER)
        get_filename_component(_nola_lnk_name "${CMAKE_LINKER}" NAME_WE)
        string(TOLOWER "${_nola_lnk_name}" _nola_lnk_low)
        if(_nola_lnk_low MATCHES "lld-link")
            set(_nola_lld TRUE)
        endif()
    endif()
    set(_nola_cfg_list DEBUG RELEASE RELWITHDEBINFO MINSIZEREL GAME__SHIPPING__WIN64 GAME__DEV__WIN64)
    if(CMAKE_BUILD_TYPE)
        string(TOUPPER "${CMAKE_BUILD_TYPE}" _nola_bt_up)
        list(APPEND _nola_cfg_list "${_nola_bt_up}")
    endif()
    foreach(_nola_ct ${CMAKE_CONFIGURATION_TYPES})
        string(TOUPPER "${_nola_ct}" _nola_ct_up)
        list(APPEND _nola_cfg_list "${_nola_ct_up}")
    endforeach()
    list(REMOVE_DUPLICATES _nola_cfg_list)

    set(_nola_cxx_vars CMAKE_CXX_FLAGS)
    set(_nola_lnk_vars CMAKE_SHARED_LINKER_FLAGS)
    foreach(_nola_cfg IN LISTS _nola_cfg_list)
        list(APPEND _nola_cxx_vars "CMAKE_CXX_FLAGS_${_nola_cfg}")
        list(APPEND _nola_lnk_vars "CMAKE_SHARED_LINKER_FLAGS_${_nola_cfg}")
    endforeach()
    # A config-level /W3 precedes this target's /W4 and draws D9025; the target owns the warning level.
    foreach(_nola_var IN LISTS _nola_cxx_vars)
        if(DEFINED ${_nola_var})
            string(REGEX REPLACE "(^|[ \t])/W3([ \t]|$)" "\\1" _nola_v "${${_nola_var}}")
            string(REGEX REPLACE "(^|[ \t])/W3([ \t]|$)" "\\1" _nola_v "${_nola_v}")
            string(STRIP "${_nola_v}" _nola_v)
            set(${_nola_var} "${_nola_v}")
        endif()
    endforeach()
    # CMake's Release and Shipping configs carry /Ob2 ahead of this target's /Ob3; strip it so /Ob3 is the only /Ob.
    foreach(_nola_var IN ITEMS CMAKE_CXX_FLAGS_RELEASE CMAKE_CXX_FLAGS_GAME__SHIPPING__WIN64)
        if(DEFINED ${_nola_var})
            string(REGEX REPLACE "(^|[ \t])/Ob2([ \t]|$)" "\\1" _nola_v "${${_nola_var}}")
            string(STRIP "${_nola_v}" _nola_v)
            set(${_nola_var} "${_nola_v}")
        endif()
    endforeach()
    # UE4SS's propagated /W3 and /Ob2 are applied after this target's /W4 and /Ob3, and the last explicit
    # /Ob wins (MSVC D9025 for /W3), so they are removed from its interface options. Applies with or without LTO.
    if(TARGET UE4SS)
        get_target_property(_nola_ue4ss_wopts UE4SS INTERFACE_COMPILE_OPTIONS)
        if(_nola_ue4ss_wopts)
            set(_nola_wopts ";${_nola_ue4ss_wopts};")
            foreach(_nola_tok IN ITEMS /W3 /Ob2)
                string(REPLACE ";${_nola_tok};" ";" _nola_wopts "${_nola_wopts}")
                string(REPLACE ":${_nola_tok};" ":" _nola_wopts "${_nola_wopts}")
                string(REPLACE ";${_nola_tok}>" ">" _nola_wopts "${_nola_wopts}")
                string(REPLACE ":${_nola_tok}>" ":>" _nola_wopts "${_nola_wopts}")
            endforeach()
            string(REGEX REPLACE "^;|;$" "" _nola_wopts "${_nola_wopts}")
            set_property(TARGET UE4SS PROPERTY INTERFACE_COMPILE_OPTIONS "${_nola_wopts}")
        endif()
    endif()
    # RE-UE4SS and its dependency closure are third-party: mark their include directories SYSTEM so
    # MSVC treats them as external (/external:I) and the /external:W0 above silences their headers.
    if(TARGET UE4SS)
        set(_nola_ext_todo UE4SS)
        set(_nola_ext_seen)
        while(_nola_ext_todo)
            list(POP_FRONT _nola_ext_todo _nola_ext_t)
            get_target_property(_nola_ext_al ${_nola_ext_t} ALIASED_TARGET)
            if(_nola_ext_al)
                set(_nola_ext_t ${_nola_ext_al})
            endif()
            if(_nola_ext_t IN_LIST _nola_ext_seen)
                continue()
            endif()
            list(APPEND _nola_ext_seen ${_nola_ext_t})
            get_target_property(_nola_ext_inc ${_nola_ext_t} INTERFACE_INCLUDE_DIRECTORIES)
            if(_nola_ext_inc)
                set_property(TARGET ${_nola_ext_t} APPEND PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_nola_ext_inc}")
            endif()
            foreach(_nola_ext_prop IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
                get_target_property(_nola_ext_deps ${_nola_ext_t} ${_nola_ext_prop})
                foreach(_nola_ext_d IN LISTS _nola_ext_deps)
                    if(TARGET ${_nola_ext_d})
                        list(APPEND _nola_ext_todo ${_nola_ext_d})
                    endif()
                endforeach()
            endforeach()
        endwhile()
    endif()
    if(NOLA_LTO AND _nola_lld)
        message(STATUS "NOLA: disabling /GL + /LTCG because CMAKE_LINKER is lld-link")
    endif()
    if(NOLA_LTO AND NOT CMAKE_CXX_COMPILER_LAUNCHER AND NOT _nola_lld)
        target_compile_options(${TARGET} PRIVATE
            $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Game__Shipping__Win64>,$<CONFIG:Release>>>:/GL>
        )
        target_link_options(${TARGET} PRIVATE
            $<$<OR:$<CONFIG:Game__Shipping__Win64>,$<CONFIG:Release>>:/LTCG;/CGTHREADS:8>
        )
        if(NOLA_PDB)
            # /Zi keeps the PDB tied to this DLL's RSDS GUID; codegen is unchanged. /DEBUG turns off REF/ICF unless restored.
            set_property(TARGET ${TARGET} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT ProgramDatabase)
            target_link_options(${TARGET} PRIVATE "/DEBUG:FULL;/OPT:REF;/OPT:ICF")
        endif()
    else()
        set_property(TARGET ${TARGET} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT Embedded)
        if(TARGET UE4SS)
            get_target_property(_nola_ue4ss_copts UE4SS INTERFACE_COMPILE_OPTIONS)
            if(_nola_ue4ss_copts)
                set(_nola_copts ";${_nola_ue4ss_copts};")
                string(REPLACE ";/Zi;" ";" _nola_copts "${_nola_copts}")
                string(REPLACE ";/Zi;" ";" _nola_copts "${_nola_copts}")
                string(REGEX REPLACE ":/Zi>" ":>" _nola_copts "${_nola_copts}")
                string(REGEX REPLACE "^;|;$" "" _nola_copts "${_nola_copts}")
                set_property(TARGET UE4SS PROPERTY INTERFACE_COMPILE_OPTIONS "${_nola_copts}")
            endif()
            get_target_property(_nola_ue4ss_lopts UE4SS INTERFACE_LINK_OPTIONS)
            if(_nola_ue4ss_lopts)
                set(_nola_lopts ";${_nola_ue4ss_lopts};")
                string(REGEX REPLACE ";/LTCG(:[A-Za-z0-9_]+)?;" ";" _nola_lopts "${_nola_lopts}")
                string(REGEX REPLACE ";/LTCG(:[A-Za-z0-9_]+)?;" ";" _nola_lopts "${_nola_lopts}")
                string(REGEX REPLACE ":/LTCG(:[A-Za-z0-9_]+)?>" ":>" _nola_lopts "${_nola_lopts}")
                string(REGEX REPLACE "^;|;$" "" _nola_lopts "${_nola_lopts}")
                set_property(TARGET UE4SS PROPERTY INTERFACE_LINK_OPTIONS "${_nola_lopts}")
            endif()
        endif()
        foreach(_nola_var IN LISTS _nola_cxx_vars)
            if(DEFINED ${_nola_var})
                string(REGEX REPLACE "(^|[ \t])/Zi([ \t]|$)" "\\1" _nola_v "${${_nola_var}}")
                string(REGEX REPLACE "(^|[ \t])/Zi([ \t]|$)" "\\1" _nola_v "${_nola_v}")
                string(REGEX REPLACE "(^|[ \t])/GL([ \t]|$)" "\\1" _nola_v "${_nola_v}")
                string(REGEX REPLACE "(^|[ \t])/GL([ \t]|$)" "\\1" _nola_v "${_nola_v}")
                string(STRIP "${_nola_v}" _nola_v)
                set(${_nola_var} "${_nola_v}")
            endif()
        endforeach()
        foreach(_nola_var IN LISTS _nola_lnk_vars)
            if(DEFINED ${_nola_var})
                string(REGEX REPLACE "(^|[ \t])/LTCG(:[A-Za-z0-9_]+)?([ \t]|$)" "\\1" _nola_v "${${_nola_var}}")
                string(REGEX REPLACE "(^|[ \t])/LTCG(:[A-Za-z0-9_]+)?([ \t]|$)" "\\1" _nola_v "${_nola_v}")
                string(STRIP "${_nola_v}" _nola_v)
                set(${_nola_var} "${_nola_v}")
            endif()
        endforeach()
        target_link_options(${TARGET} PRIVATE "/OPT:NOREF;/OPT:NOICF")
        if(NOLA_PDB)
            target_link_options(${TARGET} PRIVATE "/DEBUG:FULL")
        endif()
    endif()
endif()

# Automation targets for game-patch refresh, EXE signature verification, pak build, and drop-in dist zip
if(NOLA_PY)
    set(NOLA_MOD_ARGS "")
    set(NOLA_PAK_MOD_ARGS "")
    if(NOLA_MODS_DIR)
        set(NOLA_MOD_ARGS --mods-dir "${NOLA_MODS_DIR}" --out-data "${NOLA_DATA_DIR}" --rc-out "${S2X_DATA_RC}")
        set(NOLA_PAK_MOD_ARGS --mods-dir "${NOLA_MODS_DIR}" --mod-quests "${NOLA_MOD_QUESTS}" --data "${NOLA_DATA_DIR}")
    endif()
    add_custom_target(nola_check_exe
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/check_exe_sigs.py" --game-dir "${NOLA_GAME_DIR}"
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Checking UE4SS Stalker2 AOB signatures against Stalker2-Win64-Shipping.exe"
    )
    add_custom_target(nola_refresh_data
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/refresh_gamedata.py" --game-dir "${NOLA_GAME_DIR}" ${NOLA_MOD_ARGS}
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Unpacking Stalker 2 configs (repak + bin2cfg + optional mod overlay) and refreshing NOLA tables"
    )
    add_custom_target(nola_pak
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/gen_pak.py" --game-dir "${NOLA_GAME_DIR}" --out "${NOLA_PAK_OUT}" ${NOLA_PAK_MOD_ARGS}
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Generating zzzzzz_Nola_P.pak from GameData configs and paksrc/static"
    )
    add_custom_target(nola_dist
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/stage_dist.py"
            --dll "$<TARGET_FILE:${TARGET}>"
            --data "${NOLA_DATA_DIR}"
            --out "${NOLA_DIST_DIR}"
            --zip "${NOLA_DIST_ZIP}"
            --game-dir "${NOLA_GAME_DIR}"
        DEPENDS ${TARGET}
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Staging drop-in Stalker2/ distribution folder and NOLA.zip"
    )
endif()
