// GltfLoader.h - FFGL glTF Loader (Milestone 1)
//
// Resolume FFGL SOURCE plugin skeleton.
// Milestone 1 scope:
//   - plugin boilerplate that builds and loads in Resolume
//   - FF_TYPE_FILE parameter for .gltf / .glb paths
//   - path normalization, validation and status reporting
//   - standby preview so the plugin is visibly alive before the renderer exists
//
// Milestone 2 will replace the validation step with tinygltf parsing and
// Milestone 3/4 with GPU upload + rendering.
#pragma once

#include <FFGLSDK.h>

#include "GltfModel.h"
#include "GltfRenderer.h"

#include <glm/glm.hpp>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class GltfLoader : public ffglqs::Source
{
public:
	GltfLoader();
	~GltfLoader() override;

	// CFFGLPlugin
	FFResult InitGL( const FFGLViewportStruct* vp ) override;
	FFResult ProcessOpenGL( ProcessOpenGLStruct* pGL ) override;
	void Update() override;
	void Clean() override;

	// File parameter plumbing (FF_TYPE_FILE is not covered by ffglqs::ParamText)
	FFResult SetTextParameter( unsigned int index, const char* value ) override;
	char* GetTextParameter( unsigned int index ) override;
	char* GetParameterDisplay( unsigned int index ) override;
	FFResult SetFloatParameter( unsigned int index, float value ) override;
	float GetFloatParameter( unsigned int index ) override;

private:
	// Called from ProcessOpenGL, where a GL context exists.
	void SyncPath();

	// Absolute path resolved from whatever the host gave us.
	std::string ResolvePath( const std::string& raw ) const;

	// Cheap structural check that does not need tinygltf yet.
	bool InspectFile( const std::string& path, std::string& status ) const;

	void UpdateStatusUniforms();
	void UpdateModelMatrix();
	void ComputeModelMatrix();

	unsigned int pathIndex{ 0 };
	std::string modelPath;
	bool pathDirty{ true };
	bool pathValid{ false };
	bool pathChecked{ false };
	std::string statusText;

	// Object transform (applied to the model / preview cube).
	std::shared_ptr< ffglqs::ParamBool > previewParam;
	std::shared_ptr< ffglqs::ParamRange > positionX;
	std::shared_ptr< ffglqs::ParamRange > positionY;
	std::shared_ptr< ffglqs::ParamRange > positionZ;
	std::shared_ptr< ffglqs::ParamRange > rotationX;
	std::shared_ptr< ffglqs::ParamRange > rotationY;
	std::shared_ptr< ffglqs::ParamRange > rotationZ;
	std::shared_ptr< ffglqs::ParamRange > scaleParam;
	std::shared_ptr< ffglqs::ParamRange > spinParam;
	std::shared_ptr< ffglqs::ParamRange > cameraYaw;
	std::shared_ptr< ffglqs::ParamRange > cameraPitch;
	std::shared_ptr< ffglqs::ParamRange > cameraDistance;
	std::shared_ptr< ffglqs::ParamRange > exposureParam;
	std::shared_ptr< ffglqs::ParamRange > normalStrengthParam;
	std::shared_ptr< ffglqs::ParamRange > animationParam;
	std::shared_ptr< ffglqs::ParamRange > animationSpeedParam;
	std::shared_ptr< ffglqs::ParamRange > iblIntensityParam;
	std::shared_ptr< ffglqs::ParamRange > environmentRotationParam;
	std::shared_ptr< ffglqs::ParamOption > environmentModeParam;
	std::shared_ptr< ffglqs::ParamOption > renderModeParam;
	std::shared_ptr< ffglqs::ParamRange > pointSizeParam;
	std::shared_ptr< ffglqs::ParamOption > pointColorModeParam;
	std::shared_ptr< ffglqs::ParamRange > pointSoftnessParam;
	std::shared_ptr< ffglqs::ParamRange > pointDepthRangeParam;
	std::shared_ptr< ffglqs::ParamBool > tintSourceParam;
	std::vector< unsigned int > pointParamIndices;
	int lastRenderMode{ 0 };
	std::shared_ptr< ffglqs::ParamBool > showEnvironmentParam;	std::shared_ptr< ffglqs::ParamOption > textureQualityParam;
	std::shared_ptr< ffglqs::ParamRange > renderScaleParam;
	std::shared_ptr< ffglqs::ParamRange > roughnessScaleParam;
	std::shared_ptr< ffglqs::ParamRange > metallicScaleParam;
	std::shared_ptr< ffglqs::ParamRange > opacityParam;
	std::shared_ptr< ffglqs::ParamRange > emissionBoostParam;
	std::shared_ptr< ffglqs::ParamRange > alphaCutoffParam;
	std::shared_ptr< ffglqs::ParamOption > alphaModeParam;
	int lastTextureQuality{ 0 };
	std::string currentResolvedPath;

	unsigned int hdriIndex{ 1 };
	std::string hdriPath;
	bool hdriDirty{ true };
	bool hdriValid{ false };

	unsigned int alphaMapIndex{ 2 };
	std::string alphaMapPath;
	bool alphaMapDirty{ true };
	bool alphaMapValid{ false };

	float animationTime{ 0.0f };
	int currentAnimation{ 0 };
	double lastFrameTime{ 0.0 };

	glm::mat4 modelMatrix{ 1.0f };
	glm::mat4 invModelMatrix{ 1.0f };

	// GPU resources + 3D pass (Milestone 3/4).
	GltfRenderer renderer;

	// ---- async loading -------------------------------------------------
	std::thread workerThread;
	std::mutex workerMutex;
	std::condition_variable workerCondition;
	bool workerStop{ false };

	bool modelRequestPending{ false };
	std::string modelRequestPath;
	int modelRequestQuality{ 0 };
	uint64_t modelRequestGeneration{ 0 };

	bool modelResultReady{ false };
	GltfScene modelResultScene;
	std::string modelResultError;
	std::string modelResultSummary;
	uint64_t modelResultGeneration{ 0 };

	bool environmentRequestPending{ false };
	std::string environmentRequestPath;
	uint64_t environmentRequestGeneration{ 0 };

	bool environmentResultReady{ false };
	std::vector< float > environmentPixels;
	int environmentWidth{ 0 };
	int environmentHeight{ 0 };
	std::string environmentResultError;
	uint64_t environmentResultGeneration{ 0 };

	bool alphaRequestPending{ false };
	std::string alphaRequestPath;
	uint64_t alphaRequestGeneration{ 0 };

	bool alphaResultReady{ false };
	std::vector< unsigned char > alphaPixels;
	int alphaWidth{ 0 };
	int alphaHeight{ 0 };
	std::string alphaResultError;
	uint64_t alphaResultGeneration{ 0 };
	uint64_t alphaMapGeneration{ 0 };

	GltfScene activeScene;
	GltfScene incomingScene;
	uint64_t loadGeneration{ 0 };
	uint64_t environmentGeneration{ 0 };
	bool uploadingScene{ false };
	std::string incomingSummary;

	void StartWorker();
	void StopWorker();
	void WorkerLoop();
	void RequestModel( const std::string& path, int textureQuality );
	void RequestEnvironment( const std::string& path );
	void RequestAlphaMap( const std::string& path );
	void PollAsyncResults();
};
