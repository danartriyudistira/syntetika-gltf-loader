// tinygltf_impl.cpp - single translation unit that compiles tinygltf + stb_image.
//
// Keep this the only .cpp with these defines.
// TINYGLTF_NO_STB_IMAGE_WRITE comes from CMake (no stb_image_write shipped).
#define STB_IMAGE_IMPLEMENTATION
#define TINYGLTF_IMPLEMENTATION
#include <tiny_gltf.h>
