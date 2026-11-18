add_library(ecs_core STATIC
    ecs/world.cpp
    ecs/systems/bounds.cpp
    ecs/systems/lod.cpp
    ecs/systems/motion.cpp
    ecs_render/batch_table.cpp
    ecs_render/dirty_tracker.cpp
    ecs_render/extraction.cpp
    ecs_render/gpu_allocator.cpp
    ecs_render/graphics_archetype.cpp
    ecs_render/render_world.cpp
)

target_include_directories(ecs_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_core PUBLIC EnTT::EnTT hbg_core)
target_compile_features(ecs_core PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_core PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_gpu STATIC
    ecs_render/batch_builder.cpp
    ecs_render/instance_batch_allocator.cpp
    ecs_render/instance_store.cpp
    ecs_render/upload.cpp
)

target_include_directories(ecs_gpu PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_gpu PUBLIC ecs_core hbg_gfx)
target_compile_features(ecs_gpu PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_gpu PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_gpu PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_assets STATIC
    ecs_asset/asset_registry.cpp
    ecs_asset/ecs_render_scene.cpp
    ecs_asset/instance_blob.cpp
    ecs_asset/scene_importer.cpp
    ecs_asset/sidecar.cpp
)

target_include_directories(ecs_assets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_assets PUBLIC ecs_core hbg_asset)

if(TARGET hbg_nlohmann_json)
    target_link_libraries(ecs_assets PUBLIC hbg_nlohmann_json)
elseif(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(ecs_assets PUBLIC nlohmann_json::nlohmann_json)
else()
    message(FATAL_ERROR "ecs_graphics: nlohmann/json target not found")
endif()

target_compile_features(ecs_assets PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_assets PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_assets PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_draw STATIC
    ecs_render/ecs_batch_draw_source.cpp
)

target_include_directories(ecs_draw PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_draw PUBLIC ecs_gpu ecs_assets hbg_app)
target_compile_features(ecs_draw PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_draw PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_draw PRIVATE -Wall -Wextra -Wpedantic)
endif()


