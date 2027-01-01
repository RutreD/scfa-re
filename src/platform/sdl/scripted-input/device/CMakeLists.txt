# Only this adapter needs the mouse source layout of the SDL we build.
add_library(scfa_scripted_mouse_source STATIC EXCLUDE_FROM_ALL MouseSource.cpp)
target_include_directories(scfa_scripted_mouse_source SYSTEM PRIVATE "$<TARGET_PROPERTY:SDL3::SDL3-static,INCLUDE_DIRECTORIES>")
target_compile_definitions(scfa_scripted_mouse_source PRIVATE SDL_STATIC_LIB USING_GENERATED_CONFIG_H)
target_link_libraries(scfa_scripted_mouse_source PRIVATE scfa_codegen SDL3::SDL3-static)
scfa_ours(scfa_scripted_mouse_source)
set_target_properties(scfa_scripted_mouse_source PROPERTIES FOLDER "Platform/SDL")
