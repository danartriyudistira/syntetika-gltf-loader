// GltfModel.h - CPU-side glTF scene representation.
//
// Milestone 2: tinygltf parses the file into these structures. Nothing here
// touches OpenGL; Milestone 3 uploads the primitives to VAO/VBO/EBO.
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <string>
#include <vector>

struct GltfVertex
{
	glm::vec3 position{ 0.0f };
	glm::vec3 normal{ 0.0f };
	glm::vec2 uv{ 0.0f };
	glm::vec3 color{ 1.0f };
	glm::vec4 tangent{ 0.0f, 0.0f, 0.0f, 1.0f }; // xyz tangent, w handedness
	glm::uvec4 joints{ 0u, 0u, 0u, 0u };
	glm::vec4 weights{ 0.0f, 0.0f, 0.0f, 0.0f };
};

struct GltfMaterial
{
	std::string name;
	glm::vec4 baseColor{ 1.0f };
	glm::vec3 emissive{ 0.0f };
	float metallic{ 1.0f };
	float roughness{ 1.0f };
	float alphaCutoff{ 0.5f };
	bool doubleSided{ false };
	bool hasBaseColorTexture{ false };
	int32_t baseColorImage{ -1 }; // index into GltfScene::images
	int32_t wrapS{ 0 };           // 0 repeat, 1 clamp, 2 mirror
	int32_t wrapT{ 0 };
	int32_t normalImage{ -1 };    // tangent-space normal map image
	float normalScale{ 1.0f };
	int32_t metallicRoughnessImage{ -1 }; // G = roughness, B = metallic
	int32_t occlusionImage{ -1 };
	float occlusionStrength{ 1.0f };
	int32_t emissiveImage{ -1 };
};

struct GltfImage
{
	int width{ 0 };
	int height{ 0 };
	std::vector< uint8_t > rgba; // always 4 channels, 8 bit
	bool valid{ false };
};

struct GltfPrimitive
{
	std::vector< GltfVertex > vertices;
	std::vector< uint32_t > indices;
	int32_t material{ -1 };
};

struct GltfMesh
{
	std::string name;
	std::vector< GltfPrimitive > primitives;
};

// One drawable: a mesh primitive instanced by a node, with its world matrix.
struct GltfDrawItem
{
	uint32_t mesh{ 0 };
	uint32_t primitive{ 0 };
	int32_t node{ -1 };
	int32_t skin{ -1 };
	glm::mat4 transform{ 1.0f };
};

struct GltfNode
{
	std::string name;
	int32_t parent{ -1 };
	glm::vec3 translation{ 0.0f };
	glm::quat rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
	glm::vec3 scale{ 1.0f };
	bool hasMatrix{ false };
	glm::mat4 matrix{ 1.0f };
};

struct GltfSkin
{
	std::string name;
	std::vector< int32_t > joints;
	std::vector< glm::mat4 > inverseBind;
};

enum class GltfAnimationPath
{
	Translation,
	Rotation,
	Scale
};

struct GltfAnimationChannel
{
	int32_t node{ -1 };
	GltfAnimationPath path{ GltfAnimationPath::Translation };
	std::vector< float > times;
	std::vector< glm::vec4 > values;
	int32_t interpolation{ 0 }; // 0 linear, 1 step, 2 cubic (approximated as linear)
};

struct GltfAnimation
{
	std::string name;
	float duration{ 0.0f };
	std::vector< GltfAnimationChannel > channels;
};

struct GltfScene
{
	std::vector< GltfMesh > meshes;
	std::vector< GltfMaterial > materials;
	std::vector< GltfImage > images;
	std::vector< GltfDrawItem > drawItems;
	std::vector< GltfNode > nodes;
	std::vector< int32_t > nodeOrder; // parents before children
	std::vector< GltfSkin > skins;
	std::vector< GltfAnimation > animations;

	glm::vec3 boundsMin{ 0.0f };
	glm::vec3 boundsMax{ 0.0f };
	bool hasBounds{ false };

	size_t totalVertices{ 0 };
	size_t totalIndices{ 0 };
	size_t totalTriangles{ 0 };
	size_t nodeCount{ 0 };
	size_t textureCount{ 0 };
	size_t animationCount{ 0 };
	bool valid{ false };

	void Reset()
	{
		meshes.clear();
		materials.clear();
		images.clear();
		drawItems.clear();
		nodes.clear();
		nodeOrder.clear();
		skins.clear();
		animations.clear();
		boundsMin        = glm::vec3( 0.0f );
		boundsMax        = glm::vec3( 0.0f );
		hasBounds        = false;
		totalVertices    = 0;
		totalIndices     = 0;
		totalTriangles   = 0;
		nodeCount        = 0;
		textureCount     = 0;
		animationCount   = 0;
		valid            = false;
	}
};

struct GltfLoadResult
{
	bool ok{ false };
	std::string error;
	std::string summary;
};

class GltfModelLoader
{
public:
	// Parses a .gltf or .glb file into scene. Call from the GL thread (or any
	// thread) - it only touches CPU memory. `downsample` 0/1/2 halves or
	// quarters image dimensions while loading (texture quality).
	static GltfLoadResult Load( const std::string& path, GltfScene& scene, int downsample = 0 );
};
