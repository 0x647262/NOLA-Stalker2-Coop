cmake_minimum_required(VERSION 3.18)

set(TARGET NolaNative)
project(${TARGET})

option(NOLA_LTO "enable /GL whole-program optimization on shipping builds (skipped under compiler launchers)" ON)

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
    set(NOLA_MODS_STAMP_FILE "${NOLA_DATA_DIR}/.mods_stamp")
    file(GLOB_RECURSE NOLA_MOD_PAKS CONFIGURE_DEPENDS "${NOLA_MODS_DIR}/*.pak")
    list(SORT NOLA_MOD_PAKS)
    set(NOLA_MODS_SIG "${NOLA_MODS_DIR}\n")
    foreach(mp ${NOLA_MOD_PAKS})
        get_filename_component(mp_name "${mp}" NAME)
        string(TOLOWER "${mp_name}" mp_low)
        if(NOT mp_low MATCHES "^zzzzzz+_nola")
            file(SIZE "${mp}" mp_sz)
            file(TIMESTAMP "${mp}" mp_ts UTC)
            string(APPEND NOLA_MODS_SIG "${mp}|${mp_sz}|${mp_ts}\n")
        endif()
    endforeach()
    # Also stamp repo data/ tables so changes to flags.tsv, nola_runtime.tsv, or vanilla tables invalidate mod_data/.
    file(GLOB NOLA_REPO_DATA CONFIGURE_DEPENDS "${NOLA_REPO_ROOT}/data/*.tsv" "${NOLA_REPO_ROOT}/data/*.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NOLA_REPO_DATA})
    list(SORT NOLA_REPO_DATA)
    foreach(df ${NOLA_REPO_DATA})
        file(SHA256 "${df}" df_sha)
        string(APPEND NOLA_MODS_SIG "data:${df}|${df_sha}\n")
    endforeach()
    string(SHA256 NOLA_MODS_STAMP "${NOLA_MODS_SIG}")
    set(NOLA_OLD_STAMP "")
    if(EXISTS "${NOLA_MODS_STAMP_FILE}")
        file(READ "${NOLA_MODS_STAMP_FILE}" NOLA_OLD_STAMP)
        string(STRIP "${NOLA_OLD_STAMP}" NOLA_OLD_STAMP)
    endif()
    if(NOT EXISTS "${S2X_DATA_RC}" OR NOT NOLA_MODS_STAMP STREQUAL NOLA_OLD_STAMP)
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
        file(WRITE "${NOLA_MODS_STAMP_FILE}" "${NOLA_MODS_STAMP}\n")
    endif()
endif()

set(S2N_SOURCES "dllmain.cpp" "s2n_ai.cpp" "s2n_nat.cpp" "s2n_ag.cpp" "s2n_save.cpp" "s2n_join.cpp")
set(S2X_SOURCES "s2x_flags.cpp" "s2x_io.cpp" "s2x_bridge.cpp" "s2x_sched.cpp" "s2x_ref.cpp" "s2x_lua.cpp" "s2x_ue.cpp" "s2x_nat.cpp" "s2x_istate.cpp" "s2x_istate_nat.cpp" "s2x_ui.cpp" "s2x_tut.cpp" "s2x_uiq.cpp" "s2x_buildchk.cpp" "s2x_fr.cpp" "s2x_hot.cpp" "s2x_modsub.cpp" "${S2X_DATA_RC}")
set(S2M_SOURCES "s2m_bodies.cpp" "s2m_audio.cpp" "s2m_damage.cpp" "s2m_life_x0.cpp" "s2m_items.cpp" "s2m_items_x0.cpp" "s2m_world.cpp" "s2m_world_x0.cpp" "s2m_pop.cpp" "s2m_pop_x0.cpp"
    "s2m_quest.cpp" "s2m_quest_x0.cpp" "s2m_lock.cpp" "s2m_save.cpp" "s2m_save_x0.cpp" "s2m_vault.cpp" "s2m_travel.cpp" "s2m_travel_x0.cpp" "s2m_session.cpp" "s2m_session_x0.cpp"
    "s2m_wshot.cpp" "s2m_throw.cpp" "s2m_aiwatch.cpp" "s2m_console.cpp" "s2m_loadscreen.cpp" "s2m_solo.cpp" "s2m_menu.cpp" "s2m_csave.cpp" "s2m_pid.cpp" "s2m_savefile.cpp" "s2m_wpkg.cpp" "s2m_wsplice.cpp" "s2m_strip.cpp" "s2m_oodle.cpp" "s2m_lshold.cpp" "s2m_ldmgr.cpp" "s2m_alifenull.cpp" "s2m_cgc_x0.cpp" "s2m_cgcmc_x0.cpp" "s2m_ixtap_x0.cpp" "s2m_qbranch.cpp" "s2m_text.cpp" "s2m_census.cpp" "s2m_pcompass.cpp" "s2m_qobj.cpp" "s2m_lockbehind.cpp")
set(S2R_SOURCES "s2r_bin.cpp" "s2r_net.cpp" "s2r_x0.cpp" "s2r_steam.cpp" "s2r_steam_x0.cpp")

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
target_compile_definitions(${TARGET} PRIVATE NOMINMAX S2X_DEVCMD S2X_FR)
target_include_directories(${TARGET} PRIVATE .)
target_link_libraries(${TARGET} PUBLIC UE4SS ws2_32 user32)
target_link_options(${TARGET} PRIVATE "/PDBALTPATH:$<TARGET_PDB_FILE_NAME:${TARGET}>")
if(MSVC)
    target_compile_options(${TARGET} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/Zc:__cplusplus;/w14477>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Game__Shipping__Win64>,$<CONFIG:Release>>>:/arch:AVX2;/Ob3;/Gw>
    )
    if(NOLA_LTO AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
        target_compile_options(${TARGET} PRIVATE
            $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Game__Shipping__Win64>,$<CONFIG:Release>>>:/GL>
        )
        target_link_options(${TARGET} PRIVATE
            $<$<OR:$<CONFIG:Game__Shipping__Win64>,$<CONFIG:Release>>:/LTCG>
        )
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
