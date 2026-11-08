cmake_minimum_required(VERSION 3.20)
project(ffgl_plugins LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT so the plugin does not depend on a specific VC redist being present.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(SDK        ${CMAKE_CURRENT_SOURCE_DIR}/external/ffgl)
set(GLEW_INC   ${SDK}/deps/glew-2.1.0/include)
set(GLEW_LIB   ${SDK}/deps/glew-2.1.0/lib/Release/x64/glew32s.lib)

file(GLOB_RECURSE SDK_SOURCES
    ${SDK}/lib/ffgl/*.cpp
    ${SDK}/lib/ffglex/*.cpp
    ${SDK}/lib/ffglquickstart/*.cpp
)

add_library(ffgl_sdk STATIC ${SDK_SOURCES})
target_include_directories(ffgl_sdk PUBLIC ${SDK}/lib ${GLEW_INC})
target_compile_definitions(ffgl_sdk PUBLIC GLEW_STATIC NOMINMAX)
target_link_libraries(ffgl_sdk PUBLIC ${GLEW_LIB} opengl32)

function(add_ffgl_plugin target)
    add_library(${target} SHARED ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/ffgl.def)
    target_link_libraries(${target} PRIVATE ffgl_sdk)
    set_target_properties(${target} PROPERTIES
        PREFIX ""
        OUTPUT_NAME ${target}
    )
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_SOURCE_DIR}/bin
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:${target}> ${CMAKE_CURRENT_SOURCE_DIR}/bin/$<TARGET_FILE_NAME:${target}>
        COMMENT "Copying ${target}.dll to bin/"
    )
endfunction()

# ---------------------------------------------------------------------------
# glTF Loader (header-only third party: glm + tinygltf)
# ---------------------------------------------------------------------------
set(THIRD_PARTY ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# Shared 3D core: parsing + GPU renderer, used by all glTF plugins.
add_library(ffgl_common STATIC
    libs/ffgl-common/GltfModel.cpp
    libs/ffgl-common/GltfRenderer.cpp
    libs/ffgl-common/GltfEffectBase.cpp
    libs/ffgl-common/tinygltf_impl.cpp
)
target_include_directories(ffgl_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/ffgl-common
    ${THIRD_PARTY}/glm
    ${THIRD_PARTY}/tinygltf
)
target_link_libraries(ffgl_common PUBLIC ffgl_sdk)
target_compile_definitions(ffgl_common PUBLIC
    TINYGLTF_NO_STB_IMAGE_WRITE
    GLM_FORCE_CTOR_INIT
    GLM_ENABLE_EXPERIMENTAL
)
target_compile_options(ffgl_common PRIVATE /bigobj)

add_ffgl_plugin(GltfLoader plugins/GltfLoader/GltfLoader.cpp)
target_link_libraries(GltfLoader PRIVATE ffgl_common)

add_ffgl_plugin(GltfPointCloud plugins/GltfPointCloud/PointCloud.cpp)
target_link_libraries(GltfPointCloud PRIVATE ffgl_common)

# ---------------------------------------------------------------------------
# Console tool: parse a glTF/GLB and print scene statistics (no OpenGL).
#   cmake --build build --config Release --target gltf_probe
#   build\Release\gltf_probe.exe assets\Box.glb
# ---------------------------------------------------------------------------
add_executable(gltf_probe tests/gltf_probe.cpp)
target_include_directories(gltf_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gltf_probe PRIVATE ffgl_common)
target_compile_options(gltf_probe PRIVATE /bigobj)
