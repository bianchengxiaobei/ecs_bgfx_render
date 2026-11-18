include(FetchContent)

set(ECS_GRAPHICS_ENTT_DIR "" CACHE PATH "Path to a local EnTT checkout (3.13.0)")

set(ENTT_BUILD_TESTING OFF CACHE BOOL "Disable EnTT tests" FORCE)
set(ENTT_BUILD_TOOLS OFF CACHE BOOL "Disable EnTT tools" FORCE)
set(ENTT_BUILD_DOCS OFF CACHE BOOL "Disable EnTT docs" FORCE)
set(ENTT_INCLUDE_HEADERS OFF CACHE BOOL "Do not add all EnTT headers to the target" FORCE)

if(ECS_GRAPHICS_ENTT_DIR)
    add_subdirectory(${ECS_GRAPHICS_ENTT_DIR} ${CMAKE_BINARY_DIR}/entt EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(
        entt
        GIT_REPOSITORY https://github.com/skypjack/entt.git
        GIT_TAG v3.13.0
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(entt)
endif()

if(NOT TARGET EnTT::EnTT)
    message(FATAL_ERROR "ecs_graphics: EnTT::EnTT target not found")
endif()
