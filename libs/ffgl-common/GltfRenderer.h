// GltfRenderer.h - GPU upload + 3D render pass for GltfScene.
//
// Milestone 3/4: primitives are uploaded once into VAO/VBO/EBO, then drawn into
// an offscreen FBO (with depth) and composited to the host framebuffer.
#pragma once

#include <FFGLSDK.h>

#include "GltfModel.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct GltfRenderParams
{
	glm::mat4 model{ 1.0f };
	float yawDegrees{ 25.0f };
	float pitchDegrees{ 15.0f };
	float distanceScale{ 1.0f };
	float exposure{ 1.0f };
	float normalStrength{ 1.0f };
	int animationIndex{ -1 };
	float animationTime{ 0.0f };
	float iblIntensity{ 1.0f };
	bool showEnvironment{ false };
	int environmentMode{ 0 }; // 0 = auto (file if ready), 1 = procedural, 2 = off
	float renderScale{ 1.0f };
	float environmentRotation{ 0.0f }; // degrees around Y
	float roughnessScale{ 1.0f };
	float metallicScale{ 1.0f };
	float opacity{ 1.0f };
	float emissionBoost{ 1.0f };
	float alphaCutoff{ 0.5f };
	int alphaMode{ 1 }; // 0 = opaque, 1 = alpha test, 2 = blend

	// Technique selection (effects)
	int renderMode{ 0 }; // 0 = PBR mesh, 1 = point cloud
	float pointSize{ 3.0f };
	int pointColorMode{ 0 }; // 0 position, 1 normal, 2 depth, 3 mono
	float pointSoftness{ 0.5f };
	float pointDepthScale{ 1.0f };
	glm::vec3 pointColor{ 1.0f, 1.0f, 1.0f };
	bool tintSource{ false };

	// Host input (effects)
	GLuint inputTexture{ 0 };
	glm::vec2 inputMaxUV{ 1.0f, 1.0f };
	bool showInput{ true };
	float inputOpacity{ 1.0f };
};

struct GltfGpuPrimitive
{
	GLuint vao{ 0 };
	GLuint vbo{ 0 };
	GLuint ebo{ 0 };
	GLsizei indexCount{ 0 };
	GLsizei vertexCount{ 0 };
	int32_t material{ -1 };
};

struct GltfGpuTexture
{
	GLuint id{ 0 };
};

// GPU resources for one (path, quality) pair. Shared between plugin instances
// through a process-wide registry; deleted when the last instance releases it.
struct GltfSharedScene
{
	std::string key;
	std::vector< GltfGpuPrimitive > primitives;
	std::vector< GltfGpuTexture > textures;
	std::vector< std::vector< int > > lookup;
	glm::vec3 boundsCenter{ 0.0f };
	float boundsRadius{ 1.0f };
};

class GltfRenderer
{
public:
	// Streaming upload: BeginUpload() reserves the GPU plan, StepUpload() does a
	// bounded amount of work per frame, FinishUpload() swaps it in atomically.
	void BeginUpload( const GltfScene& scene, const std::string& key );
	bool StepUpload( const GltfScene& scene, double budgetSeconds );
	void FinishUpload( GltfScene& scene );
	void CancelUpload();
	bool IsBuilding() const { return building.active; }

	// Requires an active GL context. Frees the previous scene upload automatically.
	// Consumes CPU-side vertex/image data once it is on the GPU.
	void Release();
	void ReleaseScene();
	bool Ready() const { return shared != nullptr && !shared->primitives.empty(); }

	// HDRI environment (equirectangular .hdr). Requires an active GL context.
	bool LoadEnvironment( const std::string& path, std::string& error );
	bool UploadEnvironmentPixels( const float* pixels, int width, int height, std::string& error );
	void ReleaseEnvironment();
	bool EnvironmentReady() const { return environmentReady; }
	float EnvironmentMaxLod() const { return environmentMaxLod; }

	// Optional external alpha mask (grayscale). Requires an active GL context.
	bool UploadAlphaMapPixels( const unsigned char* rgba, int width, int height, std::string& error );
	void ReleaseAlphaMap();
	bool AlphaMapReady() const { return alphaMapReady; }

	void Render( ProcessOpenGLStruct* pGL, const GltfScene& scene, const FFGLViewportStruct& viewport, const GltfRenderParams& params );

private:
	bool EnsureShaders( std::string& error );
	bool EnsureFramebuffer( GLsizei width, GLsizei height, std::string& error );
	void UpdatePose( const GltfScene& scene, int animationIndex, float time );

	// Resources being uploaded; swapped into `shared` when complete.
	struct BuildingState
	{
		bool active{ false };
		std::string key;
		std::shared_ptr< GltfSharedScene > cached; // registry hit, no upload needed
		std::vector< GltfGpuPrimitive > primitives;
		std::vector< GltfGpuTexture > textures;
		std::vector< std::vector< int > > lookup;
		std::vector< std::pair< uint32_t, uint32_t > > order;
		glm::vec3 boundsCenter{ 0.0f };
		float boundsRadius{ 1.0f };
		size_t textureCursor{ 0 };
		size_t primitiveCursor{ 0 };
	};
	BuildingState building;

	std::shared_ptr< GltfSharedScene > shared;

	void ReleaseBuilding();
	void ReleaseActive();

	static std::shared_ptr< GltfSharedScene > FindShared( const std::string& key );
	static void RegisterShared( const std::shared_ptr< GltfSharedScene >& sceneData );
	static void DestroySharedGpu( GltfSharedScene* sceneData );

	// Per-frame pose (animated world matrices + skin palettes per draw item).
	std::vector< glm::mat4 > drawWorld;
	std::vector< glm::mat4 > paletteFlat;
	std::vector< uint32_t > paletteOffset;
	std::vector< uint32_t > paletteCount;
	bool poseIsStatic{ false };

	// Scratch buffers, preallocated to avoid per-frame heap allocations.
	std::vector< glm::vec3 > poseTranslation;
	std::vector< glm::quat > poseRotation;
	std::vector< glm::vec3 > poseScale;
	std::vector< glm::mat4 > poseLocal;
	std::vector< glm::mat4 > poseWorld;

	ffglex::FFGLShader meshShader;
	ffglex::FFGLShader compositeShader;
	ffglex::FFGLShader backgroundShader;
	ffglex::FFGLShader pointShader;
	ffglex::FFGLScreenQuad quad;
	ffglex::FFGLFBO framebuffer;

	GLuint environmentTexture{ 0 };
	float environmentMaxLod{ 0.0f };
	bool environmentReady{ false };

	GLuint alphaMapTexture{ 0 };
	bool alphaMapReady{ false };

	bool shadersReady{ false };
	bool quadReady{ false };

	GLsizei fboWidth{ 0 };
	GLsizei fboHeight{ 0 };
};
