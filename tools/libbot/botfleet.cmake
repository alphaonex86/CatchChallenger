# Qt-free bots playing alone (tools/libbot/cli/BotFleet), driven by tick().
# The host brings the datapack and the transport: tools/bot-bench over TCP,
# the clients in memory for the solo game.
if(NOT TARGET catchchallenger_botfleet)
    add_library(catchchallenger_botfleet INTERFACE)
    target_sources(catchchallenger_botfleet INTERFACE
        ${CC_REPO_ROOT}/tools/libbot/cli/CliApiClient.cpp
        ${CC_REPO_ROOT}/tools/libbot/cli/CliApiClientNotifications.cpp
        ${CC_REPO_ROOT}/tools/libbot/cli/BotChat.cpp
        ${CC_REPO_ROOT}/tools/libbot/cli/BotPlayer.cpp
        ${CC_REPO_ROOT}/tools/libbot/cli/BotFleet.cpp
        # the whole file expands to nothing unless CATCHCHALLENGER_BENCHMARK
        ${CC_REPO_ROOT}/tools/libbot/cli/CliLatency.cpp
    )
endif()
