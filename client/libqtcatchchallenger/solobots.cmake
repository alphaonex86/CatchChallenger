# Bots into the solo game ("/addbots 255"), see SoloBots.hpp. Compiled into the
# client binary and not into catchchallenger_qt_lib: needs the server defines.
if(NOT TARGET catchchallenger_solobots)
    include(${CC_REPO_ROOT}/tools/libbot/botfleet.cmake)
    add_library(catchchallenger_solobots INTERFACE)
    target_sources(catchchallenger_solobots INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/SoloBots.hpp
        ${CMAKE_CURRENT_LIST_DIR}/SoloBots.cpp
        ${CMAKE_CURRENT_LIST_DIR}/SoloBotTransport.cpp
    )
    target_link_libraries(catchchallenger_solobots INTERFACE catchchallenger_botfleet)
endif()
