add_executable(apv_bake apv_bake.cpp)
target_link_libraries(apv_bake PRIVATE ecs_assets)
target_compile_features(apv_bake PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(apv_bake PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(apv_bake PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(ecs_static_bench bench_static_scene.cpp)
target_link_libraries(ecs_static_bench PRIVATE ecs_core ecs_assets)
target_compile_features(ecs_static_bench PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(ecs_static_bench PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_static_bench PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(ecs_render_smoke ecs_render_smoke.cpp)
target_link_libraries(ecs_render_smoke PRIVATE hbg_app ecs_assets ecs_gpu ecs_draw ecs_debug)
target_compile_features(ecs_render_smoke PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(ecs_render_smoke PRIVATE /W4 /permissive- /Zc:preprocessor)
else()
    target_compile_options(ecs_render_smoke PRIVATE -Wall -Wextra -Wpedantic)
endif()
