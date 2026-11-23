cmake_minimum_required(VERSION 3.24)

project(ecs_graphics VERSION 0.1.0 LANGUAGES C CXX)

find_package(Threads REQUIRED)

if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Minimum policy version for third-party dependencies" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ECS_GRAPHICS_BUILD_TESTS "Build ecs-graphics unit tests" ON)

include(cmake/Dependencies.cmake)

add_subdirectory(renderer)

add_subdirectory(src)

add_subdirectory(tools)

if(ECS_GRAPHICS_BUILD_TESTS)
    enable_testing()
    if(NOT TARGET doctest::doctest)
        message(FATAL_ERROR "ecs_graphics: tests require doctest; configure with HBG_BUILD_TESTS=ON or disable ECS_GRAPHICS_BUILD_TESTS")
    endif()
    add_subdirectory(tests)
endif()

