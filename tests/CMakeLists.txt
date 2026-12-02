add_executable(ecs_graphics_tests
    test_main.cpp
    ecs/test_world.cpp
    ecs/test_components.cpp
    ecs/test_editor_actions.cpp
    ecs/test_systems.cpp
    ecs_asset/test_asset_registry.cpp
    ecs_asset/test_instance_blob.cpp
    ecs_asset/test_ecs_render_scene.cpp
    ecs_asset/test_gltf_import.cpp
    ecs_asset/test_material_override.cpp
    ecs_asset/test_priority_task_pool.cpp
    ecs_asset/test_scene_importer.cpp
    ecs_asset/test_scene_streaming.cpp
    ecs_asset/test_sidecar.cpp
    ecs_debug/test_stats.cpp
    ecs_deform/test_buffers.cpp
    ecs_lighting/test_apv.cpp
    ecs_lighting/test_apv_bake.cpp
    ecs_lighting/test_apv_light.cpp
    ecs_lighting/test_lightmap.cpp
    ecs_lighting/test_probes.cpp
    ecs_occlusion/test_hi_z.cpp
    ecs_render/test_batch_builder.cpp
    ecs_render/test_batch_draw_source.cpp
    ecs_render/test_batch_gpu.cpp
    ecs_render/test_batch_table.cpp
    ecs_render/test_stability.cpp
    ecs_render/test_instance_property_layout.cpp
    ecs_render/test_instance_property_texture.cpp
    ecs_render/test_culling.cpp
    ecs_render/test_culling_views.cpp
    ecs_render/test_dirty_tracker.cpp
    ecs_render/test_gpu_allocator.cpp
    ecs_render/test_instance_store.cpp
    ecs_render/test_material_property_registry.cpp
    ecs_render/test_upload.cpp
    ecs_render/test_render_world.cpp
    ecs_render/test_extraction.cpp
    ecs_render/test_sort.cpp
    ecs_render/test_parallel.cpp
)

target_link_libraries(ecs_graphics_tests PRIVATE ecs_draw ecs_debug ecs_deform ecs_gpu ecs_assets ecs_occlusion doctest::doctest)
target_compile_definitions(ecs_graphics_tests PRIVATE ECS_GRAPHICS_PROJECT_ROOT="${CMAKE_SOURCE_DIR}")
target_compile_features(ecs_graphics_tests PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(ecs_graphics_tests PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_graphics_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME ecs_graphics_tests COMMAND ecs_graphics_tests)



