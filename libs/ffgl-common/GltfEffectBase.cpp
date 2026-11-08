#include "GltfEffectBase.h"

#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace
{
std::string ToLower( std::string value )
{
	std::transform( value.begin(), value.end(), value.begin(), []( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
	return value;
}

std::string UrlDecode( std::string value )
{
	std::string out;
	out.reserve( value.size() );
	for( size_t i = 0; i < value.size(); ++i )
	{
		if( value[ i ] == '%' && i + 2 < value.size() )
		{
			const auto hex = value.substr( i + 1, 2 );
			char* end = nullptr;
			const long code = std::strtol( hex.c_str(), &end, 16 );
			if( end && *end == '\0' )
			{
				out.push_back( static_cast< char >( code ) );
				i += 2;
				continue;
			}
		}
		out.push_back( value[ i ] );
	}
	return out;
}
}// namespace

GltfEffectBase::GltfEffectBase()
{
	// Fallback shader: pass the host input through untouched.
	SetFragmentShader( R"(
		void main()
		{
			fragColor = texture( inputTexture, i_uv );
		}
	)" );

	pathIndex = static_cast< unsigned int >( params.size() );
	SetFileParamInfo( pathIndex, "ModelPath", { "gltf", "glb" }, "" );
	params.push_back( ffglqs::Param::Create( "ModelPath", FF_TYPE_FILE, 0.0f ) );
	SetParamDisplayName( pathIndex, "Model", false );

	alphaMapIndex = static_cast< unsigned int >( params.size() );
	SetFileParamInfo( alphaMapIndex, "AlphaMapPath", { "png", "jpg", "jpeg", "tga", "bmp" }, "" );
	params.push_back( ffglqs::Param::Create( "AlphaMapPath", FF_TYPE_FILE, 0.0f ) );
	SetParamDisplayName( alphaMapIndex, "Alpha Map", false );

	auto addRange = [ this ]( const std::string& name, const char* displayName, float value, float lo, float hi )
	{
		auto param = ffglqs::ParamRange::Create( name, value, ffglqs::ParamRange::Range( lo, hi ) );
		AddParam( param );
		SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), displayName, false );
		return param;
	};

	auto addIntRange = [ this ]( const std::string& name, const char* displayName, int value, int lo, int hi )
	{
		auto param = ffglqs::ParamRange::CreateInteger( name, value, ffglqs::ParamRange::Range( static_cast< float >( lo ), static_cast< float >( hi ) ) );
		AddParam( param );
		SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), displayName, false );
		return param;
	};

	positionX = addRange( "PositionX", "Position X", 0.0f, -3.0f, 3.0f );
	positionY = addRange( "PositionY", "Position Y", 0.0f, -3.0f, 3.0f );
	positionZ = addRange( "PositionZ", "Position Z", 0.0f, -8.0f, 8.0f );

	rotationX = addRange( "RotationX", "Rotation X", -18.0f, -180.0f, 180.0f );
	rotationY = addRange( "RotationY", "Rotation Y", 28.0f, -180.0f, 180.0f );
	rotationZ = addRange( "RotationZ", "Rotation Z", 0.0f, -180.0f, 180.0f );

	scaleParam = addRange( "Scale", "Scale", 1.0f, 0.05f, 5.0f );
	spinParam  = addRange( "Spin", "Spin (turns/bar)", 0.0f, 0.0f, 4.0f );

	cameraYaw      = addRange( "CameraYaw", "Camera Yaw", 25.0f, -180.0f, 180.0f );
	cameraPitch    = addRange( "CameraPitch", "Camera Pitch", 15.0f, -85.0f, 85.0f );
	cameraDistance = addRange( "CameraDistance", "Camera Distance", 1.0f, 0.3f, 4.0f );
	exposureParam  = addRange( "Exposure", "Exposure", 1.0f, 0.2f, 4.0f );

	animationParam      = addIntRange( "Animation", "Animation Clip", 0, 0, 16 );
	animationSpeedParam = addRange( "AnimationSpeed", "Animation Speed", 1.0f, 0.0f, 3.0f );

	renderScaleParam = addRange( "RenderScale", "Render Scale", 1.0f, 0.25f, 1.0f );

	std::vector< ffglqs::ParamOption::Option > qualityOptions = {
		{ "Full", 0.0f },
		{ "Half", 1.0f },
		{ "Quarter", 2.0f },
	};

	textureQualityParam = ffglqs::ParamOption::Create( "TexQuality", qualityOptions, 0 );
	AddParam( textureQualityParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Texture Quality", false );

	showInputParam = ffglqs::ParamBool::Create( "ShowInput", true );
	AddParam( showInputParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Show Input", false );

	inputOpacityParam = addRange( "InputOpacity", "Input Opacity", 1.0f, 0.0f, 1.0f );

	StartWorker();
}

GltfEffectBase::~GltfEffectBase()
{
	StopWorker();
}

FFResult GltfEffectBase::InitGL( const FFGLViewportStruct* vp )
{
	const FFResult result = ffglqs::Effect::InitGL( vp );
	if( result == FF_FAIL )
		return FF_FAIL;

	if( !workerThread.joinable() )
		StartWorker();

	return FF_SUCCESS;
}

void GltfEffectBase::Clean()
{
	StopWorker();

	renderer.CancelUpload();
	renderer.Release();
	renderer.ReleaseAlphaMap();

	activeScene.Reset();
	incomingScene.Reset();
	uploadingScene = false;
}

FFResult GltfEffectBase::ProcessOpenGL( ProcessOpenGLStruct* pGL )
{
	if( pGL == nullptr )
		return FF_FAIL;

	if( pathDirty )
		SyncPath();

	if( alphaMapDirty )
	{
		alphaMapDirty = false;
		if( alphaMapPath.empty() )
		{
			++alphaGeneration;
			renderer.ReleaseAlphaMap();
			alphaMapValid = false;
		}
		else
		{
			++alphaGeneration;
			RequestAlphaMap( ResolvePath( alphaMapPath ) );
		}
	}

	PollAsyncResults();

	const int quality = static_cast< int >( textureQualityParam->GetValue() + 0.5f );
	if( quality != lastTextureQuality )
	{
		lastTextureQuality = quality;
		if( !currentResolvedPath.empty() )
			RequestModel( currentResolvedPath, quality );
	}

	if( uploadingScene )
	{
		if( renderer.StepUpload( incomingScene, 0.004 ) )
		{
			renderer.FinishUpload( incomingScene );
			activeScene    = std::move( incomingScene );
			uploadingScene = false;
			pathValid      = true;
			statusText     = incomingSummary;
		}
		else
		{
			statusText = "Uploading...";
		}
	}

	if( activeScene.valid && renderer.Ready() )
	{
		ComputeModelMatrix();

		const double nowSeconds = std::chrono::duration< double >( std::chrono::steady_clock::now().time_since_epoch() ).count();
		const float deltaSeconds = lastFrameTime > 0.0 ? static_cast< float >( std::min( 0.1, nowSeconds - lastFrameTime ) ) : 0.0f;
		lastFrameTime            = nowSeconds;

		const int animationIndex = static_cast< int >( animationParam->GetValue() + 0.5f );
		if( animationIndex != currentAnimation )
		{
			currentAnimation = animationIndex;
			animationTime    = 0.0f;
		}

		if( animationIndex > 0 && animationIndex <= static_cast< int >( activeScene.animations.size() ) )
			animationTime += deltaSeconds * animationSpeedParam->GetValue();

		GltfRenderParams renderParams;
		renderParams.model           = modelMatrix;
		renderParams.yawDegrees      = cameraYaw->GetValue();
		renderParams.pitchDegrees    = cameraPitch->GetValue();
		renderParams.distanceScale   = cameraDistance->GetValue();
		renderParams.exposure        = exposureParam->GetValue();
		renderParams.animationIndex  = animationIndex - 1;
		renderParams.animationTime   = animationTime;
		renderParams.renderScale     = renderScaleParam->GetValue();
		renderParams.renderMode      = RenderMode();
		renderParams.showInput       = showInputParam->GetValue() > 0.5f;
		renderParams.inputOpacity    = inputOpacityParam->GetValue();
		renderParams.inputTexture    = 0;

		if( pGL->numInputTextures > 0 && pGL->inputTextures != nullptr && pGL->inputTextures[ 0 ] != nullptr )
		{
			renderParams.inputTexture = pGL->inputTextures[ 0 ]->Handle;
			const FFGLTexCoords maxCoords = GetMaxGLTexCoords( *pGL->inputTextures[ 0 ] );
			renderParams.inputMaxUV       = glm::vec2( maxCoords.s, maxCoords.t );
		}

		ConfigureRender( renderParams );

		renderer.Render( pGL, activeScene, currentViewport, renderParams );
		return FF_SUCCESS;
	}

	return ffglqs::Effect::ProcessOpenGL( pGL );
}

void GltfEffectBase::Update()
{
	// no-op: render parameters are computed in ProcessOpenGL
}

void GltfEffectBase::ComputeModelMatrix()
{
	const float spinDegrees = barPhase * 360.0f * spinParam->GetValue();

	glm::mat4 matrix( 1.0f );
	matrix = glm::translate( matrix, glm::vec3( positionX->GetValue(), positionY->GetValue(), positionZ->GetValue() ) );
	matrix = glm::rotate( matrix, glm::radians( rotationY->GetValue() + spinDegrees ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
	matrix = glm::rotate( matrix, glm::radians( rotationX->GetValue() ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
	matrix = glm::rotate( matrix, glm::radians( rotationZ->GetValue() ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
	matrix = glm::scale( matrix, glm::vec3( scaleParam->GetValue() ) );

	// Store in the base class matrix (used by renderer through params).
	modelMatrix = matrix;
}

void GltfEffectBase::SyncPath()
{
	pathDirty        = false;
	pathValid        = false;
	animationTime    = 0.0f;
	currentAnimation = 0;

	if( uploadingScene )
	{
		renderer.CancelUpload();
		uploadingScene = false;
	}

	if( modelPath.empty() )
	{
		++loadGeneration;
		renderer.ReleaseScene();
		activeScene.Reset();
		statusText = "No model selected";
		return;
	}

	const std::string resolved = ResolvePath( modelPath );
	std::string reason;
	if( !InspectFile( resolved, reason ) )
	{
		++loadGeneration;
		renderer.ReleaseScene();
		activeScene.Reset();
		statusText = resolved + " - " + reason;
		return;
	}

	statusText = "Loading " + std::filesystem::path( resolved ).filename().string() + "...";
	currentResolvedPath = resolved;
	RequestModel( resolved, static_cast< int >( textureQualityParam->GetValue() + 0.5f ) );
}

void GltfEffectBase::PollAsyncResults()
{
	bool haveModelResult = false;
	GltfScene parsedScene;
	std::string error;
	std::string summary;
	uint64_t generation = 0;

	{
		std::lock_guard< std::mutex > lock( workerMutex );
		if( modelResultReady )
		{
			modelResultReady = false;
			parsedScene      = std::move( modelResultScene );
			modelResultScene.Reset();
			error           = modelResultError;
			summary         = modelResultSummary;
			generation      = modelResultGeneration;
			haveModelResult = true;
		}
	}

	if( haveModelResult && generation == loadGeneration )
	{
		if( !error.empty() || !parsedScene.valid )
		{
			pathValid  = false;
			statusText = "Load failed - " + ( error.empty() ? "no renderable primitives" : error );
		}
		else
		{
			if( uploadingScene )
			{
				renderer.CancelUpload();
				uploadingScene = false;
			}

			incomingScene   = std::move( parsedScene );
			incomingSummary = summary;
			renderer.BeginUpload( incomingScene, currentResolvedPath + "#" + std::to_string( lastTextureQuality ) );
			uploadingScene = true;
			statusText     = "Uploading...";
		}
	}

	bool haveAlphaResult = false;
	std::vector< unsigned char > alphaData;
	int alphaW = 0;
	int alphaH = 0;
	std::string alphaError;
	uint64_t alphaGenerationValue = 0;

	{
		std::lock_guard< std::mutex > lock( workerMutex );
		if( alphaResultReady )
		{
			alphaResultReady = false;
			alphaData        = std::move( alphaPixels );
			alphaPixels.clear();
			alphaW               = alphaWidth;
			alphaH               = alphaHeight;
			alphaError           = alphaResultError;
			alphaGenerationValue = alphaResultGeneration;
			haveAlphaResult      = true;
		}
	}

	if( haveAlphaResult && alphaGenerationValue == alphaGeneration )
	{
		if( alphaError.empty() && alphaW > 0 && alphaH > 0 )
		{
			std::string uploadError;
			alphaMapValid = renderer.UploadAlphaMapPixels( alphaData.data(), alphaW, alphaH, uploadError );
		}
		else
		{
			alphaMapValid = false;
		}
	}
}

void GltfEffectBase::StartWorker()
{
	workerStop   = false;
	workerThread = std::thread( &GltfEffectBase::WorkerLoop, this, nullptr );
}

void GltfEffectBase::StopWorker()
{
	{
		std::lock_guard< std::mutex > lock( workerMutex );
		workerStop = true;
	}
	workerCondition.notify_all();

	if( workerThread.joinable() )
		workerThread.join();
}

void GltfEffectBase::WorkerLoop( void* )
{
	for( ;; )
	{
		std::string modelPathRequest;
		std::string alphaPathRequest;
		uint64_t modelGeneration = 0;
		uint64_t alphaGen        = 0;
		int modelQuality         = 0;

		{
			std::unique_lock< std::mutex > lock( workerMutex );
			workerCondition.wait( lock, [ this ] { return workerStop || modelRequestPending || alphaRequestPending; } );

			if( workerStop )
				return;

			if( modelRequestPending )
			{
				modelPathRequest    = modelRequestPath;
				modelGeneration     = modelRequestGeneration;
				modelQuality        = modelRequestQuality;
				modelRequestPending = false;
			}

			if( alphaRequestPending )
			{
				alphaPathRequest    = alphaRequestPath;
				alphaGen            = alphaRequestGeneration;
				alphaRequestPending = false;
			}
		}

		if( !modelPathRequest.empty() )
		{
			GltfScene parsed;
			const GltfLoadResult result = GltfModelLoader::Load( modelPathRequest, parsed, modelQuality );

			std::lock_guard< std::mutex > lock( workerMutex );
			modelResultScene      = std::move( parsed );
			modelResultError      = result.error;
			modelResultSummary    = result.summary;
			modelResultGeneration = modelGeneration;
			modelResultReady      = true;
		}

		if( !alphaPathRequest.empty() )
		{
			int width      = 0;
			int height     = 0;
			int components = 0;
			unsigned char* pixels = stbi_load( alphaPathRequest.c_str(), &width, &height, &components, 4 );

			std::lock_guard< std::mutex > lock( workerMutex );

			if( pixels != nullptr )
			{
				alphaPixels.assign( pixels, pixels + static_cast< size_t >( width ) * static_cast< size_t >( height ) * 4u );
				alphaWidth        = width;
				alphaHeight       = height;
				alphaResultError.clear();
				stbi_image_free( pixels );
			}
			else
			{
				alphaPixels.clear();
				alphaWidth       = 0;
				alphaHeight      = 0;
				alphaResultError = "cannot decode alpha map";
			}

			alphaResultGeneration = alphaGen;
			alphaResultReady      = true;
		}
	}
}

void GltfEffectBase::RequestModel( const std::string& path, int textureQuality )
{
	{
		std::lock_guard< std::mutex > lock( workerMutex );
		modelRequestPath       = path;
		modelRequestQuality    = textureQuality;
		modelRequestGeneration = ++loadGeneration;
		modelRequestPending    = true;
	}
	workerCondition.notify_one();
}

void GltfEffectBase::RequestAlphaMap( const std::string& path )
{
	{
		std::lock_guard< std::mutex > lock( workerMutex );
		alphaRequestPath       = path;
		alphaRequestGeneration = alphaGeneration;
		alphaRequestPending    = true;
	}
	workerCondition.notify_one();
}

std::shared_ptr< ffglqs::ParamRange > GltfEffectBase::AddRangeParam( const std::string& name, const char* displayName, float value, float lo, float hi )
{
	auto param = ffglqs::ParamRange::Create( name, value, ffglqs::ParamRange::Range( lo, hi ) );
	AddParam( param );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), displayName, false );
	return param;
}

std::shared_ptr< ffglqs::ParamOption > GltfEffectBase::AddOptionParam( const std::string& name, const char* displayName,
                                                                      std::vector< ffglqs::ParamOption::Option > options, int defaultOption )
{
	auto param = ffglqs::ParamOption::Create( name, std::move( options ), defaultOption );
	AddParam( param );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), displayName, false );
	return param;
}

std::string GltfEffectBase::ResolvePath( const std::string& raw ) const{
	std::string path = raw;

	if( path.rfind( "file:///", 0 ) == 0 )
		path = path.substr( 8 );
	else if( path.rfind( "file://", 0 ) == 0 )
		path = path.substr( 7 );

	path = UrlDecode( path );

	std::error_code ec;
	std::filesystem::path fsPath( path );
	if( !fsPath.is_absolute() )
	{
		const auto absolute = std::filesystem::absolute( fsPath, ec );
		if( !ec )
			fsPath = absolute;
	}

	return fsPath.lexically_normal().string();
}

bool GltfEffectBase::InspectFile( const std::string& path, std::string& status ) const
{
	std::error_code ec;
	if( !std::filesystem::exists( path, ec ) || ec )
	{
		status = "file not found";
		return false;
	}
	if( !std::filesystem::is_regular_file( path, ec ) || ec )
	{
		status = "not a regular file";
		return false;
	}

	const std::string ext = ToLower( std::filesystem::path( path ).extension().string() );
	if( ext != ".gltf" && ext != ".glb" )
	{
		status = "expected .gltf or .glb";
		return false;
	}

	std::ifstream file( path, std::ios::binary );
	if( !file )
	{
		status = "cannot open file";
		return false;
	}

	char header[ 12 ] = {};
	file.read( header, sizeof( header ) );
	const std::streamsize read = file.gcount();

	if( ext == ".glb" )
	{
		if( read < 4 || header[ 0 ] != 'g' || header[ 1 ] != 'l' || header[ 2 ] != 'T' || header[ 3 ] != 'F' )
		{
			status = "not a valid GLB (missing glTF magic)";
			return false;
		}
		status = "GLB ok";
		return true;
	}

	std::streamsize start = 0;
	if( read >= 3 && static_cast< unsigned char >( header[ 0 ] ) == 0xEF && static_cast< unsigned char >( header[ 1 ] ) == 0xBB
	    && static_cast< unsigned char >( header[ 2 ] ) == 0xBF )
		start = 3;

	for( std::streamsize i = start; i < read; ++i )
	{
		const unsigned char c = static_cast< unsigned char >( header[ i ] );
		if( std::isspace( c ) )
			continue;
		if( c != '{' )
		{
			status = "not a valid glTF (expected JSON)";
			return false;
		}
		status = "glTF ok";
		return true;
	}

	status = "empty glTF file";
	return false;
}

FFResult GltfEffectBase::SetTextParameter( unsigned int index, const char* value )
{
	if( index == pathIndex )
	{
		std::string next = value != nullptr ? value : "";
		if( next != modelPath )
		{
			modelPath = std::move( next );
			pathDirty = true;
		}
		return FF_SUCCESS;
	}

	if( index == alphaMapIndex )
	{
		std::string next = value != nullptr ? value : "";
		if( next != alphaMapPath )
		{
			alphaMapPath  = std::move( next );
			alphaMapDirty = true;
		}
		return FF_SUCCESS;
	}

	return ffglqs::Effect::SetTextParameter( index, value );
}

char* GltfEffectBase::GetTextParameter( unsigned int index )
{
	if( index == pathIndex )
		return const_cast< char* >( modelPath.c_str() );
	if( index == alphaMapIndex )
		return const_cast< char* >( alphaMapPath.c_str() );

	return ffglqs::Effect::GetTextParameter( index );
}

char* GltfEffectBase::GetParameterDisplay( unsigned int index )
{
	if( index == pathIndex )
		return const_cast< char* >( statusText.empty() ? "No model selected" : statusText.c_str() );
	if( index == alphaMapIndex )
		return const_cast< char* >( alphaMapPath.empty() ? "No alpha map" : ( alphaMapValid ? "Alpha map loaded" : "Alpha map not loaded" ) );

	return ffglqs::Effect::GetParameterDisplay( index );
}

FFResult GltfEffectBase::SetFloatParameter( unsigned int index, float value )
{
	if( index == pathIndex || index == alphaMapIndex )
		return FF_FAIL;

	return ffglqs::Effect::SetFloatParameter( index, value );
}

float GltfEffectBase::GetFloatParameter( unsigned int index )
{
	if( index == pathIndex || index == alphaMapIndex )
		return 0.0f;

	return ffglqs::Effect::GetFloatParameter( index );
}
