cmake_minimum_required(VERSION 3.18)

set(TARGET NolaNative)
project(${TARGET})

option(NOLA_LTO "enable /GL whole-program optimization on shipping builds (skipped under compiler launchers)" ON)

set(S2N_SOURCES "dllmain.cpp" "s2n_ai.cpp" "s2n_nat.cpp" "s2n_save.cpp" "s2n_join.cpp" "s2n_rel.cpp")
set(S2X_SOURCES "s2x_flags.cpp" "s2x_io.cpp" "s2x_bridge.cpp" "s2x_sched.cpp" "s2x_ref.cpp" "s2x_lua.cpp" "s2x_ue.cpp" "s2x_nat.cpp" "s2x_istate.cpp" "s2x_istate_nat.cpp" "s2x_ui.cpp" "s2x_tut.cpp" "s2x_uiq.cpp" "s2x_buildchk.cpp" "s2x_fr.cpp" "s2x_hot.cpp" "s2x_data.rc")
set(S2M_SOURCES "s2m_bodies.cpp" "s2m_damage.cpp" "s2m_life_x0.cpp" "s2m_items.cpp" "s2m_items_x0.cpp" "s2m_world.cpp" "s2m_world_x0.cpp" "s2m_pop.cpp" "s2m_pop_x0.cpp"
    "s2m_quest.cpp" "s2m_lock.cpp" "s2m_save.cpp" "s2m_save_x0.cpp" "s2m_vault.cpp" "s2m_travel.cpp" "s2m_travel_x0.cpp" "s2m_session.cpp" "s2m_session_x0.cpp"
    "s2m_wshot.cpp" "s2m_throw.cpp" "s2m_aiwatch.cpp" "s2m_console.cpp" "s2m_loadscreen.cpp" "s2m_solo.cpp" "s2m_menu.cpp" "s2m_csave.cpp" "s2m_pid.cpp" "s2m_savefile.cpp" "s2m_wpkg.cpp" "s2m_wsplice.cpp" "s2m_strip.cpp" "s2m_oodle.cpp" "s2m_lshold.cpp" "s2m_ldmgr.cpp" "s2m_cgc_x0.cpp" "s2m_cgcmc_x0.cpp" "s2m_ixtap_x0.cpp" "s2m_qbranch.cpp" "s2m_text.cpp" "s2m_census.cpp" "s2m_pcompass.cpp" "s2m_qobj.cpp" "s2m_lockbehind.cpp")
set(S2R_SOURCES "s2r_net.cpp" "s2r_x0.cpp" "s2r_steam.cpp" "s2r_steam_x0.cpp")

set(S2X_DATA_RC "${CMAKE_CURRENT_SOURCE_DIR}/s2x_data.rc")
file(STRINGS "${S2X_DATA_RC}" S2X_DATA_LINES REGEX "RCDATA")
set(S2X_DATA_FILES "")
foreach(line ${S2X_DATA_LINES})
    if(line MATCHES "\"([^\"]+)\"")
        string(REPLACE "\\\\" "/" rel "${CMAKE_MATCH_1}")
        get_filename_component(abs "${rel}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND S2X_DATA_FILES "${abs}")
    endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${S2X_DATA_RC}")
set_source_files_properties("${S2X_DATA_RC}" PROPERTIES OBJECT_DEPENDS "${S2X_DATA_FILES}")

add_library(${TARGET} SHARED ${S2N_SOURCES} ${S2X_SOURCES} ${S2M_SOURCES} ${S2R_SOURCES})
target_compile_definitions(${TARGET} PRIVATE NOMINMAX S2X_DEVCMD S2X_FR)
target_include_directories(${TARGET} PRIVATE .)
target_link_libraries(${TARGET} PUBLIC UE4SS ws2_32 user32)
target_link_options(${TARGET} PRIVATE "/PDBALTPATH:$<TARGET_PDB_FILE_NAME:${TARGET}>")
if(MSVC)
    target_compile_options(${TARGET} PRIVATE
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
get_filename_component(NOLA_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(NOLA_GAME_DIR "C:/Program Files (x86)/Steam/steamapps/common/S.T.A.L.K.E.R. 2 Heart of Chornobyl" CACHE PATH "S.T.A.L.K.E.R. 2 install root")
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

if(NOLA_PY)
    add_custom_target(nola_check_exe
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/check_exe_sigs.py" --game-dir "${NOLA_GAME_DIR}"
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Checking UE4SS Stalker2 AOB signatures against Stalker2-Win64-Shipping.exe"
    )
    add_custom_target(nola_refresh_data
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/refresh_gamedata.py" --game-dir "${NOLA_GAME_DIR}"
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Unpacking Stalker 2 configs (repak + bin2cfg) and refreshing NOLA tables"
    )
    add_custom_target(nola_pak
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/gen_pak.py" --game-dir "${NOLA_GAME_DIR}" --out "${NOLA_PAK_OUT}"
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Generating zzzzzz_Nola_P.pak from GameData configs and paksrc/static"
    )
    add_custom_target(nola_dist
        COMMAND ${NOLA_PY} "${NOLA_REPO_ROOT}/tools/stage_dist.py"
            --dll "$<TARGET_FILE:${TARGET}>"
            --out "${NOLA_DIST_DIR}"
            --zip "${NOLA_DIST_ZIP}"
            --game-dir "${NOLA_GAME_DIR}"
        DEPENDS ${TARGET}
        WORKING_DIRECTORY "${NOLA_REPO_ROOT}"
        COMMENT "Staging drop-in Stalker2/ distribution folder and NOLA.zip"
    )
endif()
