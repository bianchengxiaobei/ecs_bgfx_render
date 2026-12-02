add_library(ecs_core STATIC
    ecs/world.cpp
    ecs/systems/bounds.cpp
    ecs/systems/editor_actions.cpp
    ecs/systems/frozen.cpp
    ecs/systems/lod.cpp
    ecs/systems/motion.cpp
    ecs_render/batch_table.cpp
    ecs_render/culling.cpp
    ecs_render/culling_splits.cpp
    ecs_render/culling_views.cpp
    ecs_render/dirty_tracker.cpp
    ecs_render/draw_command.cpp
    ecs_render/extraction.cpp
    ecs_render/frustum_planes.cpp
    ecs_render/gpu_allocator.cpp
    ecs_render/graphics_archetype.cpp
    ecs_render/instance_property_layout.cpp
    ecs_render/lod.cpp
    ecs_render/material_property_registry.cpp
    ecs_render/parallel_for.cpp
    ecs_render/render_world.cpp
    ecs_render/sort.cpp
    ecs_render/visibility.cpp
)

if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|AMD64|amd64|x86)")
    target_sources(ecs_core PRIVATE ecs_render/frustum_planes_avx2.cpp)
    target_compile_definitions(ecs_core PRIVATE HBG_HAVE_AVX2=1)
    if(MSVC)
        set_source_files_properties(ecs_render/frustum_planes_avx2.cpp
            PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    else()
        set_source_files_properties(ecs_render/frustum_planes_avx2.cpp
            PROPERTIES COMPILE_OPTIONS "-mavx2")
    endif()
endif()

target_include_directories(ecs_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_core PUBLIC EnTT::EnTT hbg_core Threads::Threads)
target_compile_features(ecs_core PUBLIC cxx_std_20)
if(TARGET hbg_idl)
    add_dependencies(ecs_core hbg_idl)
endif()

if(MSVC)
    target_compile_options(ecs_core PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_gpu STATIC
    ecs_render/batch_builder.cpp
    ecs_render/instance_batch_allocator.cpp
    ecs_render/instance_property_texture.cpp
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

add_library(ecs_deform STATIC
    ecs_deform/buffers.cpp
)

target_include_directories(ecs_deform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_deform PUBLIC hbg_asset)
target_compile_features(ecs_deform PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_deform PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_deform PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_debug STATIC
    ecs_debug/stats.cpp
)

target_include_directories(ecs_debug PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_debug PUBLIC ecs_gpu)
target_compile_features(ecs_debug PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_debug PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_debug PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_assets STATIC
    ecs_lighting/apv.cpp
    ecs_lighting/apv_bake.cpp
    ecs_lighting/lightmap.cpp
    ecs_lighting/probes.cpp
    ecs_asset/apv_bake_input.cpp
    ecs_asset/asset_registry.cpp
    ecs_asset/ecs_render_scene.cpp
    ecs_asset/instance_blob.cpp
    ecs_asset/material_override.cpp
    ecs_asset/priority_task_pool.cpp
    ecs_asset/scene_importer.cpp
    ecs_asset/scene_streaming.cpp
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

add_library(ecs_occlusion STATIC
    ecs_occlusion/hi_z.cpp
)

target_include_directories(ecs_occlusion PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_occlusion PUBLIC ecs_core)
target_compile_features(ecs_occlusion PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_occlusion PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_occlusion PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(ecs_draw STATIC
    ecs_render/ecs_batch_draw_source.cpp
)

target_include_directories(ecs_draw PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ecs_draw PUBLIC ecs_gpu ecs_assets ecs_deform ecs_occlusion hbg_app)
target_compile_features(ecs_draw PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(ecs_draw PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_draw PRIVATE -Wall -Wextra -Wpedantic)
endif()
