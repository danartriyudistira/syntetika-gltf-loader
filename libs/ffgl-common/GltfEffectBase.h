// GltfEffectBase.h - shared FFGL Effect base for glTF render-mode plugins.
//
// Handles: model path + alpha map, transform, camera, animation, texture
// quality, async loading, streamed GPU upload, and host input compositing.
// Derived plugins add technique parameters and configure GltfRenderParams.
#pragma once

#include <FFGLSDK.h>

#include "GltfModel.h"
#include "GltfRenderer.h"

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class GltfEffectBase : public ffglqs::Effect
{
public:
	GltfEffectBase();
	~GltfEffectBase() override;

	FFResult InitGL( const FFGLViewportStruct* vp ) override;
	FFResult ProcessOpenGL( ProcessOpenGLStruct* pGL ) override;
	void Update() override;
	void Clean() override;

	FFResult SetTextParameter( unsigned int index, const char* value ) override;
	char* GetTextParameter( unsigned int index ) override;
	char* GetParameterDisplay( unsigned int index ) override;
	FFResult SetFloatParameter( unsigned int index, float value ) override;
	float GetFloatParameter( unsigned int index ) override;

protected:
	// Technique hook: fill mode/technique-specific render params.
	virtual void ConfigureRender( GltfRenderParams& params ) {}
	virtual int RenderMode() const { return 0; }

	// Helpers for derived plugins to add their own parameters.
	std::shared_ptr< ffglqs::ParamRange > AddRangeParam( const std::string& name, const char* displayName, float value, float lo, float hi );
	std::shared_ptr< ffglqs::ParamOption > AddOptionParam( const std::string& name, const char* displayName,
	                                                       std::vector< ffglqs::ParamOption::Option > options, int defaultOption );

	unsigned int pathIndex{ 0 };
	unsigned int alphaMapIndex{ 1 };

private:
	void ComputeModelMatrix();
	void SyncPath();
	void PollAsyncResults();
	void StartWorker();
	void StopWorker();
	void WorkerLoop( void* );
	void RequestModel( const std::string& path, int textureQuality );
	void RequestAlphaMap( const std::string& path );
	std::string ResolvePath( const std::string& raw ) const;
	bool InspectFile( const std::string& path, std::string& status ) const;

	unsigned int nextParamIndex{ 2 };

	std::string modelPath;
	bool pathDirty{ true };
	bool pathValid{ false };
	std::string statusText;

	std::string alphaMapPath;
	bool alphaMapDirty{ true };
	bool alphaMapValid{ false };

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
	std::shared_ptr< ffglqs::ParamRange > animationParam;
	std::shared_ptr< ffglqs::ParamRange > animationSpeedParam;
	std::shared_ptr< ffglqs::ParamRange > renderScaleParam;
	std::shared_ptr< ffglqs::ParamOption > textureQualityParam;
	std::shared_ptr< ffglqs::ParamBool > showInputParam;
	std::shared_ptr< ffglqs::ParamRange > inputOpacityParam;

	GltfRenderer renderer;
	GltfScene activeScene;	GltfScene incomingScene;
	uint64_t loadGeneration{ 0 };
	bool uploadingScene{ false };
	std::string incomingSummary;
	int lastTextureQuality{ 0 };
	float animationTime{ 0.0f };
	int currentAnimation{ 0 };
	double lastFrameTime{ 0.0 };
	std::string currentResolvedPath;
	glm::mat4 modelMatrix{ 1.0f };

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

	bool alphaRequestPending{ false };
	std::string alphaRequestPath;
	uint64_t alphaRequestGeneration{ 0 };

	bool alphaResultReady{ false };
	std::vector< unsigned char > alphaPixels;
	int alphaWidth{ 0 };
	int alphaHeight{ 0 };
	std::string alphaResultError;
	uint64_t alphaResultGeneration{ 0 };
	uint64_t alphaGeneration{ 0 };
};
