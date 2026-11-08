// GltfLoader.cpp - FFGL glTF Loader
//
// Milestone 1: plugin boilerplate, FF_TYPE_FILE model path, path validation.
// Milestone 1.5: object transform (position / rotation / scale / BPM spin) with
//                a preview cube so the transform math is visible before the
//                glTF mesh renderer lands in Milestone 4.
#include "GltfLoader.h"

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
#include <memory>
#include <system_error>

namespace
{
const char* kParamModelPath = "ModelPath";

std::string ToLower( std::string value )
{
	std::transform( value.begin(), value.end(), value.begin(), []( unsigned char c ) { return static_cast< char >( std::tolower( c ) ); } );
	return value;
}

bool LoadEnvironmentImage( const std::string& path, std::vector< float >& pixels, int& width, int& height, std::string& error )
{
	const std::string extension = ToLower( std::filesystem::path( path ).extension().string() );

	int sourceWidth  = 0;
	int sourceHeight = 0;
	int components   = 0;

	std::vector< float > source;

	if( extension == ".hdr" )
	{
		float* data = stbi_loadf( path.c_str(), &sourceWidth, &sourceHeight, &components, 3 );
		if( data == nullptr )
		{
			const char* reason = stbi_failure_reason();
			error = std::string( "cannot decode HDRI: " ) + ( reason != nullptr ? reason : "unknown error" );
			return false;
		}
		source.assign( data, data + static_cast< size_t >( sourceWidth ) * static_cast< size_t >( sourceHeight ) * 3u );
		stbi_image_free( data );
	}
	else
	{
		unsigned char* data = stbi_load( path.c_str(), &sourceWidth, &sourceHeight, &components, 3 );
		if( data == nullptr )
		{
			const char* reason = stbi_failure_reason();
			error = std::string( "cannot decode image: " ) + ( reason != nullptr ? reason : "unknown error" );
			return false;
		}

		source.resize( static_cast< size_t >( sourceWidth ) * static_cast< size_t >( sourceHeight ) * 3u );
		for( size_t i = 0; i < source.size(); ++i )
			source[ i ] = std::pow( static_cast< float >( data[ i ] ) / 255.0f, 2.2f ); // sRGB -> linear
		stbi_image_free( data );
	}

	// Clamp large panoramas to keep VRAM sane.
	const int maxSide = 4096;
	int factor        = 1;
	while( ( sourceWidth > sourceHeight ? sourceWidth : sourceHeight ) / factor > maxSide )
		++factor;

	if( factor > 1 )
	{
		width  = sourceWidth / factor;
		height = sourceHeight / factor;
		if( width < 1 )
			width = 1;
		if( height < 1 )
			height = 1;

		pixels.assign( static_cast< size_t >( width ) * static_cast< size_t >( height ) * 3u, 0.0f );

		for( int y = 0; y < height; ++y )
		{
			for( int x = 0; x < width; ++x )
			{
				float sum[ 3 ] = { 0.0f, 0.0f, 0.0f };
				for( int sy = 0; sy < factor; ++sy )
				{
					const size_t row = static_cast< size_t >( y * factor + sy ) * static_cast< size_t >( sourceWidth );
					for( int sx = 0; sx < factor; ++sx )
					{
						const size_t index = ( row + static_cast< size_t >( x * factor + sx ) ) * 3u;
						sum[ 0 ] += source[ index + 0 ];
						sum[ 1 ] += source[ index + 1 ];
						sum[ 2 ] += source[ index + 2 ];
					}
				}
				const float samples = static_cast< float >( factor * factor );
				const size_t target = ( static_cast< size_t >( y ) * static_cast< size_t >( width ) + static_cast< size_t >( x ) ) * 3u;
				pixels[ target + 0 ] = sum[ 0 ] / samples;
				pixels[ target + 1 ] = sum[ 1 ] / samples;
				pixels[ target + 2 ] = sum[ 2 ] / samples;
			}
		}
	}
	else
	{
		width  = sourceWidth;
		height = sourceHeight;
		pixels = std::move( source );
	}

	return true;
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

GltfLoader::GltfLoader()
{
	SetFragmentShader( R"(
		uniform float Status;         // 0 = no path, 0.5 = invalid, 1 = valid
		uniform float HasPath;        // 0 = empty parameter, 1 = path present
		uniform mat4  ModelMatrix;    // object -> world
		uniform mat4  InvModelMatrix; // world -> object (for the preview ray)
		// "Preview" comes from the boolean parameter and is declared automatically.

		float BoxHit( vec3 ro, vec3 rd )
		{
			vec3 safeD = mix( rd, vec3( 1e-4 ), lessThan( abs( rd ), vec3( 1e-4 ) ) );
			vec3 invD  = 1.0 / safeD;

			vec3 t0 = ( vec3( -0.5 ) - ro ) * invD;
			vec3 t1 = ( vec3( 0.5 ) - ro ) * invD;
			vec3 tmin = min( t0, t1 );
			vec3 tmax = max( t0, t1 );

			float tn = max( max( tmin.x, tmin.y ), tmin.z );
			float tf = min( min( tmax.x, tmax.y ), tmax.z );
			return step( tn, tf ) * step( 0.0, tf );
		}

		vec3 BoxNormal( vec3 rd )
		{
			vec3 safeD = mix( rd, vec3( 1e-4 ), lessThan( abs( rd ), vec3( 1e-4 ) ) );
			vec3 invD  = 1.0 / safeD;

			vec3 t0 = ( vec3( -0.5 ) - vec3( 0.0 ) ) * invD;
			vec3 t1 = ( vec3( 0.5 ) - vec3( 0.0 ) ) * invD;
			vec3 tmin = min( t0, t1 );

			vec3 n = -sign( rd ) * step( tmin.yzx, tmin.xyz ) * step( tmin.zxy, tmin.xyz );
			return normalize( n + vec3( 1e-6 ) );
		}

		void main()
		{
			vec2 uv = i_uv;
			vec2 p  = uv - 0.5;
			p.x *= resolution.x / resolution.y;

			float r = length( p );
			vec3 base = mix( vec3( 0.02, 0.03, 0.05 ), vec3( 0.06, 0.09, 0.14 ), clamp( 1.0 - r * 1.2, 0.0, 1.0 ) );

			vec2 grid = abs( fract( uv * vec2( 32.0, 18.0 ) ) - 0.5 );
			base += ( 1.0 - smoothstep( 0.0, 0.03, min( grid.x, grid.y ) ) ) * 0.015;

			// --- preview cube, replaced by the glTF mesh in Milestone 4 ---
			vec2 s = uv - 0.5;
			s.x *= resolution.x / resolution.y;
			vec3 ro = vec3( 0.0, 0.0, 3.0 );
			vec3 rd = normalize( vec3( s, -1.6 ) );

			vec3 o  = ( InvModelMatrix * vec4( ro, 1.0 ) ).xyz;
			vec3 d  = normalize( ( InvModelMatrix * vec4( rd, 0.0 ) ).xyz );

			float hit = BoxHit( o, d );
			vec3 n    = BoxNormal( d );

			float diff = max( dot( n, normalize( vec3( 0.45, 0.75, 0.60 ) ) ), 0.0 );
			float fill = max( dot( n, normalize( vec3( -0.55, -0.15, 0.82 ) ) ), 0.0 );
			float fres = pow( 1.0 - abs( dot( n, -d ) ), 3.0 );
			vec3 cube  = vec3( 0.18, 0.42, 0.85 ) * ( 0.30 + 0.70 * diff + 0.25 * fill )
			           + vec3( 0.35, 0.70, 1.00 ) * fres * 0.8;

			base = mix( base, cube, hit * float( Preview ) );

			// --- bottom status bar: waiting / invalid / valid ---
			float bar = step( 0.90, uv.y ) * step( 0.03, uv.x ) * step( uv.x, 0.97 );

			vec3 waiting = vec3( 0.85, 0.70, 0.25 );
			vec3 invalid = vec3( 0.90, 0.25, 0.20 );
			vec3 valid   = vec3( 0.20, 0.85, 0.45 );

			vec3 col = mix( waiting, invalid, step( 0.25, Status ) );
			col = mix( col, valid, step( 0.75, Status ) );

			base = mix( base, col, bar * ( 0.15 + HasPath * 0.5 ) );

			fragColor = vec4( base, 1.0 );
		}
	)" );

	// FF_TYPE_FILE gives a "Select file" picker in Resolume and is stored with
	// the composition. ffglqs has no wrapper for it, so it is registered on the
	// plugin manager directly and mirrored into the param list to keep indices
	// aligned for shader uniforms.
	pathIndex = 0;
	SetFileParamInfo( pathIndex, kParamModelPath, { "gltf", "glb" }, "" );
	params.push_back( ffglqs::Param::Create( kParamModelPath, FF_TYPE_FILE, 0.0f ) );

	// Environment map (equirectangular .hdr) - second FF_TYPE_FILE parameter.
	hdriIndex = static_cast< unsigned int >( params.size() );
	SetFileParamInfo( hdriIndex, "HdriPath", { "hdr", "jpg", "jpeg", "png", "bmp", "tga" }, "" );
	params.push_back( ffglqs::Param::Create( "HdriPath", FF_TYPE_FILE, 0.0f ) );
	SetParamDisplayName( hdriIndex, "Environment Map", false );

	// External alpha mask - third FF_TYPE_FILE parameter.
	alphaMapIndex = static_cast< unsigned int >( params.size() );
	SetFileParamInfo( alphaMapIndex, "AlphaMapPath", { "png", "jpg", "jpeg", "tga", "bmp" }, "" );
	params.push_back( ffglqs::Param::Create( "AlphaMapPath", FF_TYPE_FILE, 0.0f ) );

	auto addRange = [ this ]( const std::string& name, const char* displayName, float value, float lo, float hi )
	{
		auto param = ffglqs::ParamRange::Create( name, value, ffglqs::ParamRange::Range( lo, hi ) );
		AddParam( param );
		SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), displayName, false );
		return param;
	};

	previewParam = ffglqs::ParamBool::Create( "Preview", true );
	AddParam( previewParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Preview Cube", false );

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
	normalStrengthParam = addRange( "NormalStrength", "Normal Map Strength", 1.0f, 0.0f, 2.0f );

	auto addIntRange = [ this ]( const std::string& name, const char* displayName, int value, int lo, int hi )
	{
		auto param = ffglqs::ParamRange::CreateInteger( name, value, ffglqs::ParamRange::Range( static_cast< float >( lo ), static_cast< float >( hi ) ) );
		AddParam( param );
		SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), displayName, false );
		return param;
	};

	animationParam      = addIntRange( "Animation", "Animation Clip", 0, 0, 16 );
	animationSpeedParam = addRange( "AnimationSpeed", "Animation Speed", 1.0f, 0.0f, 3.0f );

	iblIntensityParam = addRange( "IblIntensity", "IBL Intensity", 1.0f, 0.0f, 3.0f );
	environmentRotationParam = addRange( "EnvRotation", "Environment Rotation", 0.0f, -180.0f, 180.0f );

	std::vector< ffglqs::ParamOption::Option > envModeOptions = {
		{ "Auto", 0.0f },
		{ "Procedural", 1.0f },
		{ "Off", 2.0f },
	};

	environmentModeParam = ffglqs::ParamOption::Create( "EnvMode", envModeOptions, 0 );
	AddParam( environmentModeParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Env Mode", false );

	// ---- Point cloud render mode (appended last to keep param indices stable)
	std::vector< ffglqs::ParamOption::Option > renderModes = {
		{ "Solid", 0.0f },
		{ "Point Cloud", 1.0f },
	};

	renderModeParam = ffglqs::ParamOption::Create( "RenderMode", renderModes, 0 );
	AddParam( renderModeParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Render Mode", false );
	// Render Mode stays visible; only the point settings are toggled with it.

	pointSizeParam = addRange( "PointSize", "Point Size", 3.0f, 0.5f, 24.0f );
	pointParamIndices.push_back( static_cast< unsigned int >( params.size() - 1 ) );

	std::vector< ffglqs::ParamOption::Option > pointColorModes = {
		{ "Position", 0.0f },
		{ "Normal", 1.0f },
		{ "Depth", 2.0f },
		{ "Mono", 3.0f },
	};

	pointColorModeParam = ffglqs::ParamOption::Create( "PointColorMode", pointColorModes, 0 );
	AddParam( pointColorModeParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Point Color", false );
	pointParamIndices.push_back( static_cast< unsigned int >( params.size() - 1 ) );

	pointSoftnessParam = addRange( "PointSoftness", "Point Softness", 0.5f, 0.0f, 1.0f );
	pointParamIndices.push_back( static_cast< unsigned int >( params.size() - 1 ) );

	pointDepthRangeParam = addRange( "PointDepthRange", "Point Depth Range", 4.0f, 0.5f, 20.0f );
	pointParamIndices.push_back( static_cast< unsigned int >( params.size() - 1 ) );

	const unsigned int hueStart = static_cast< unsigned int >( params.size() );
	AddHueColorParam( "PointTint" );
	for( unsigned int i = 0; i < 4; ++i )
		pointParamIndices.push_back( hueStart + i );

	tintSourceParam = ffglqs::ParamBool::Create( "TintSource", false );
	AddParam( tintSourceParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Tint Source Colors", false );
	pointParamIndices.push_back( static_cast< unsigned int >( params.size() - 1 ) );

	// Hidden until Render Mode = Point Cloud.
	for( unsigned int index : pointParamIndices )
		SetParamVisibility( index, false, false );

	showEnvironmentParam = ffglqs::ParamBool::Create( "ShowEnv", false );
	AddParam( showEnvironmentParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Show Environment Background", false );

	std::vector< ffglqs::ParamOption::Option > qualityOptions = {
		{ "Full", 0.0f },
		{ "Half", 1.0f },
		{ "Quarter", 2.0f },
	};

	textureQualityParam = ffglqs::ParamOption::Create( "TexQuality", qualityOptions, 0 );
	AddParam( textureQualityParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Texture Quality", false );

	renderScaleParam = addRange( "RenderScale", "Render Scale", 1.0f, 0.25f, 1.0f );

	roughnessScaleParam = addRange( "RoughnessScale", "Roughness", 1.0f, 0.0f, 2.0f );
	metallicScaleParam  = addRange( "MetallicScale", "Metallic", 1.0f, 0.0f, 2.0f );
	opacityParam        = addRange( "Opacity", "Opacity", 1.0f, 0.0f, 1.0f );
	emissionBoostParam  = addRange( "EmissionBoost", "Emission", 1.0f, 0.0f, 8.0f );
	alphaCutoffParam    = addRange( "AlphaCutoff", "Alpha Cutoff", 0.5f, 0.0f, 1.0f );

	std::vector< ffglqs::ParamOption::Option > alphaModeOptions = {
		{ "Opaque", 0.0f },
		{ "Alpha Test", 1.0f },
		{ "Blend", 2.0f },
	};

	alphaModeParam = ffglqs::ParamOption::Create( "AlphaMode", alphaModeOptions, 1 );
	AddParam( alphaModeParam );
	SetParamDisplayName( static_cast< unsigned int >( params.size() - 1 ), "Alpha Mode", false );

	StartWorker();
}

GltfLoader::~GltfLoader()
{
	StopWorker();
}

FFResult GltfLoader::InitGL( const FFGLViewportStruct* vp )
{
	const FFResult result = ffglqs::Source::InitGL( vp );
	if( result == FF_FAIL )
	{
		FFGLLog::LogToHost( "glTF Loader: InitGL failed (shader compile or GL resource error)" );
		return FF_FAIL;
	}

	// Restart the worker if the host re-initialised us after a DeInitGL.
	if( !workerThread.joinable() )
		StartWorker();

	FFGLLog::LogToHost( "glTF Loader: initialized" );
	return FF_SUCCESS;
}
FFResult GltfLoader::ProcessOpenGL( ProcessOpenGLStruct* pGL )
{
	if( pathDirty )
		SyncPath();

	if( hdriDirty )
	{
		hdriDirty = false;

		if( hdriPath.empty() )
		{
			++environmentGeneration;
			renderer.ReleaseEnvironment();
			hdriValid = false;
		}
		else
		{
			const std::string resolved = ResolvePath( hdriPath );
			++environmentGeneration;
			RequestEnvironment( resolved );
		}
	}

	if( alphaMapDirty )
	{
		alphaMapDirty = false;

		if( alphaMapPath.empty() )
		{
			++alphaMapGeneration;
			renderer.ReleaseAlphaMap();
			alphaMapValid = false;
		}
		else
		{
			const std::string resolved = ResolvePath( alphaMapPath );
			++alphaMapGeneration;
			RequestAlphaMap( resolved );
		}
	}

	PollAsyncResults();

	// Texture quality changes are applied by reloading the model asynchronously.
	const int quality = static_cast< int >( textureQualityParam->GetValue() + 0.5f );
	if( quality != lastTextureQuality )
	{
		lastTextureQuality = quality;
		if( !currentResolvedPath.empty() )
			RequestModel( currentResolvedPath, quality );
	}

	const int renderMode = static_cast< int >( renderModeParam->GetValue() + 0.5f );
	if( renderMode != lastRenderMode )
	{
		lastRenderMode = renderMode;
		const bool showPointParams = renderMode == 1;
		for( unsigned int index : pointParamIndices )
			SetParamVisibility( index, showPointParams, true );
	}

	// Stream the pending scene into VRAM with a per-frame time budget.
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

		GltfRenderParams params;
		params.model           = modelMatrix;
		params.yawDegrees      = cameraYaw->GetValue();
		params.pitchDegrees    = cameraPitch->GetValue();
		params.distanceScale   = cameraDistance->GetValue();
		params.exposure        = exposureParam->GetValue();
		params.normalStrength  = normalStrengthParam->GetValue();
		params.animationIndex  = animationIndex - 1;
		params.animationTime   = animationTime;
		params.iblIntensity    = iblIntensityParam->GetValue();
		params.showEnvironment = showEnvironmentParam->GetValue() > 0.5f;
		params.renderScale     = renderScaleParam->GetValue();
		params.environmentRotation = environmentRotationParam->GetValue();
		params.environmentMode = static_cast< int >( environmentModeParam->GetValue() + 0.5f );
		params.roughnessScale  = roughnessScaleParam->GetValue();
		params.metallicScale   = metallicScaleParam->GetValue();
		params.opacity         = opacityParam->GetValue();
		params.emissionBoost   = emissionBoostParam->GetValue();
		params.alphaCutoff     = alphaCutoffParam->GetValue();
		params.alphaMode       = static_cast< int >( alphaModeParam->GetValue() + 0.5f );

		params.renderMode = renderMode;
		if( renderMode == 1 )
		{
			params.pointSize       = pointSizeParam->GetValue();
			params.pointColorMode  = static_cast< int >( pointColorModeParam->GetValue() + 0.5f );
			params.pointSoftness   = pointSoftnessParam->GetValue();
			params.pointDepthScale = 1.0f / std::max( 0.001f, pointDepthRangeParam->GetValue() );
			params.tintSource      = tintSourceParam->GetValue() > 0.5f;

			const auto hue = GetParam( "PointTint" );
			const auto sat = GetParam( "PointTint_saturation" );
			const auto bri = GetParam( "PointTint_brightness" );
			if( hue && sat && bri )
			{
				float red   = 1.0f;
				float green = 1.0f;
				float blue  = 1.0f;
				ffglex::HSVtoRGB( hue->GetValue(), sat->GetValue(), bri->GetValue(), red, green, blue );
				params.pointColor = glm::vec3( red, green, blue );
			}
		}

		renderer.Render( pGL, activeScene, currentViewport, params );
		return FF_SUCCESS;
	}

	// No usable model: keep the standby view + preview cube from the shader path.
	return ffglqs::Source::ProcessOpenGL( pGL );
}

void GltfLoader::Clean()
{
	StopWorker();

	renderer.CancelUpload();
	renderer.Release();
	renderer.ReleaseEnvironment();
	renderer.ReleaseAlphaMap();

	activeScene.Reset();
	incomingScene.Reset();
	uploadingScene = false;
}

void GltfLoader::Update()
{
	UpdateStatusUniforms();
	UpdateModelMatrix();
}

void GltfLoader::UpdateStatusUniforms()
{
	float status = 0.0f;
	if( pathChecked )
		status = pathValid ? 1.0f : 0.5f;

	shader.Set( "Status", status );
	shader.Set( "HasPath", modelPath.empty() ? 0.0f : 1.0f );
}

void GltfLoader::ComputeModelMatrix()
{
	// BPM-synced spin: barPhase is 0..1 per bar, Spin is turns per bar.
	const float spinDegrees = barPhase * 360.0f * spinParam->GetValue();

	glm::mat4 matrix( 1.0f );
	matrix = glm::translate( matrix, glm::vec3( positionX->GetValue(), positionY->GetValue(), positionZ->GetValue() ) );
	matrix = glm::rotate( matrix, glm::radians( rotationY->GetValue() + spinDegrees ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
	matrix = glm::rotate( matrix, glm::radians( rotationX->GetValue() ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
	matrix = glm::rotate( matrix, glm::radians( rotationZ->GetValue() ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
	matrix = glm::scale( matrix, glm::vec3( scaleParam->GetValue() ) );

	modelMatrix    = matrix;
	invModelMatrix = glm::inverse( matrix );
}

void GltfLoader::UpdateModelMatrix()
{
	ComputeModelMatrix();

	const GLint modelLocation = shader.FindUniform( "ModelMatrix" );
	if( modelLocation >= 0 )
		glUniformMatrix4fv( modelLocation, 1, GL_FALSE, glm::value_ptr( modelMatrix ) );

	const GLint invLocation = shader.FindUniform( "InvModelMatrix" );
	if( invLocation >= 0 )
		glUniformMatrix4fv( invLocation, 1, GL_FALSE, glm::value_ptr( invModelMatrix ) );
}

void GltfLoader::SyncPath()
{
	pathDirty        = false;
	pathChecked      = true;
	pathValid        = false;
	animationTime    = 0.0f;
	currentAnimation = 0;

	// A new request supersedes any in-flight upload, but the currently active
	// model keeps rendering until the replacement is fully on the GPU.
	if( uploadingScene )
	{
		renderer.CancelUpload();
		uploadingScene = false;
	}

	if( modelPath.empty() )
	{
		++loadGeneration; // discard any in-flight result
		renderer.ReleaseScene();
		activeScene.Reset();
		statusText = "No model selected";
		FFGLLog::LogToHost( "glTF Loader: no model path set" );
		return;
	}

	const std::string resolved = ResolvePath( modelPath );
	std::string reason;
	if( !InspectFile( resolved, reason ) )
	{
		++loadGeneration; // discard any in-flight result
		renderer.ReleaseScene();
		activeScene.Reset();
		statusText = resolved + " - " + reason;
		FFGLLog::LogToHost( ( "glTF Loader: " + statusText ).c_str() );
		return;
	}

	statusText = "Loading " + std::filesystem::path( resolved ).filename().string() + "...";
	FFGLLog::LogToHost( ( "glTF Loader: queued " + resolved ).c_str() );
	currentResolvedPath = resolved;
	RequestModel( resolved, static_cast< int >( textureQualityParam->GetValue() + 0.5f ) );
}

std::string GltfLoader::ResolvePath( const std::string& raw ) const
{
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

bool GltfLoader::InspectFile( const std::string& path, std::string& status ) const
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

	// JSON glTF: first non whitespace byte must open an object (skip UTF-8 BOM).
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

FFResult GltfLoader::SetTextParameter( unsigned int index, const char* value )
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

	if( index == hdriIndex )
	{
		std::string next = value != nullptr ? value : "";
		if( next != hdriPath )
		{
			hdriPath  = std::move( next );
			hdriDirty = true;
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

	return ffglqs::Source::SetTextParameter( index, value );
}

char* GltfLoader::GetTextParameter( unsigned int index )
{
	if( index == pathIndex )
		return const_cast< char* >( modelPath.c_str() );

	if( index == hdriIndex )
		return const_cast< char* >( hdriPath.c_str() );

	if( index == alphaMapIndex )
		return const_cast< char* >( alphaMapPath.c_str() );

	return ffglqs::Source::GetTextParameter( index );
}

char* GltfLoader::GetParameterDisplay( unsigned int index )
{
	if( index == pathIndex )
		return const_cast< char* >( statusText.empty() ? "No model selected" : statusText.c_str() );

	if( index == hdriIndex )
		return const_cast< char* >( hdriPath.empty() ? "No HDRI selected" : ( hdriValid ? "HDRI loaded" : "HDRI not loaded" ) );

	if( index == alphaMapIndex )
		return const_cast< char* >( alphaMapPath.empty() ? "No alpha map" : ( alphaMapValid ? "Alpha map loaded" : "Alpha map not loaded" ) );

	return ffglqs::Source::GetParameterDisplay( index );
}

FFResult GltfLoader::SetFloatParameter( unsigned int index, float value )
{
	if( index == pathIndex || index == hdriIndex || index == alphaMapIndex )
		return FF_FAIL;

	return ffglqs::Source::SetFloatParameter( index, value );
}

float GltfLoader::GetFloatParameter( unsigned int index )
{
	if( index == pathIndex || index == hdriIndex || index == alphaMapIndex )
		return 0.0f;

	return ffglqs::Source::GetFloatParameter( index );
}

void GltfLoader::StartWorker()
{
	workerStop = false;
	workerThread = std::thread( &GltfLoader::WorkerLoop, this );
}

void GltfLoader::StopWorker()
{
	{
		std::lock_guard< std::mutex > lock( workerMutex );
		workerStop = true;
	}
	workerCondition.notify_all();

	if( workerThread.joinable() )
		workerThread.join();
}

void GltfLoader::WorkerLoop()
{
	for( ;; )
	{
		std::string modelPath;
		std::string environmentPath;
		std::string alphaPath;
		uint64_t modelGeneration      = 0;
		uint64_t environmentGenerationValue = 0;
		uint64_t alphaGenerationValue = 0;
		int modelQuality = 0;

		{
			std::unique_lock< std::mutex > lock( workerMutex );
			workerCondition.wait( lock, [ this ] { return workerStop || modelRequestPending || environmentRequestPending || alphaRequestPending; } );

			if( workerStop )
				return;

			if( modelRequestPending )
			{
				modelPath             = modelRequestPath;
				modelGeneration       = modelRequestGeneration;
				modelQuality          = modelRequestQuality;
				modelRequestPending   = false;
			}

			if( environmentRequestPending )
			{
				environmentPath             = environmentRequestPath;
				environmentGenerationValue  = environmentRequestGeneration;
				environmentRequestPending   = false;
			}

			if( alphaRequestPending )
			{
				alphaPath                 = alphaRequestPath;
				alphaGenerationValue      = alphaRequestGeneration;
				alphaRequestPending       = false;
			}
		}

		if( !modelPath.empty() )
		{
			// Heavy work: parse glTF + decode all images. No GL calls here.
			GltfScene parsed;
			const GltfLoadResult result = GltfModelLoader::Load( modelPath, parsed, modelQuality );

			std::lock_guard< std::mutex > lock( workerMutex );
			modelResultScene      = std::move( parsed );
			modelResultError      = result.error;
			modelResultSummary    = result.summary;
			modelResultGeneration = modelGeneration;
			modelResultReady      = true;
		}

		if( !environmentPath.empty() )
		{
			std::vector< float > decodedPixels;
			int decodedWidth  = 0;
			int decodedHeight = 0;
			std::string decodeError;
			const bool decoded = LoadEnvironmentImage( environmentPath, decodedPixels, decodedWidth, decodedHeight, decodeError );

			std::lock_guard< std::mutex > lock( workerMutex );

			if( decoded )
			{
				environmentPixels      = std::move( decodedPixels );
				environmentWidth       = decodedWidth;
				environmentHeight      = decodedHeight;
				environmentResultError.clear();
			}
			else
			{
				environmentPixels.clear();
				environmentWidth       = 0;
				environmentHeight      = 0;
				environmentResultError = decodeError;
			}

			environmentResultGeneration = environmentGenerationValue;
			environmentResultReady      = true;
		}

		if( !alphaPath.empty() )
		{
			int width      = 0;
			int height     = 0;
			int components = 0;
			unsigned char* pixels = stbi_load( alphaPath.c_str(), &width, &height, &components, 4 );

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
				alphaWidth  = 0;
				alphaHeight = 0;
				alphaResultError = "cannot decode alpha map";
			}

			alphaResultGeneration = alphaGenerationValue;
			alphaResultReady      = true;
		}
	}
}

void GltfLoader::RequestModel( const std::string& path, int textureQuality )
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

void GltfLoader::RequestEnvironment( const std::string& path )
{
	{
		std::lock_guard< std::mutex > lock( workerMutex );
		environmentRequestPath       = path;
		environmentRequestGeneration = environmentGeneration;
		environmentRequestPending    = true;
	}
	workerCondition.notify_one();
}

void GltfLoader::RequestAlphaMap( const std::string& path )
{
	{
		std::lock_guard< std::mutex > lock( workerMutex );
		alphaRequestPath       = path;
		alphaRequestGeneration = alphaMapGeneration;
		alphaRequestPending    = true;
	}
	workerCondition.notify_one();
}

void GltfLoader::PollAsyncResults()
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
			error            = modelResultError;
			summary          = modelResultSummary;
			generation       = modelResultGeneration;
			haveModelResult  = true;
		}
	}

	if( haveModelResult && generation == loadGeneration )
	{
		if( !error.empty() || !parsedScene.valid )
		{
			pathValid  = false;
			statusText = "Load failed - " + ( error.empty() ? "no renderable primitives" : error );
			FFGLLog::LogToHost( ( "glTF Loader: " + statusText ).c_str() );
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

	bool haveEnvironmentResult = false;
	std::vector< float > environment;
	int environmentW = 0;
	int environmentH = 0;
	std::string environmentError;
	uint64_t environmentGenerationValue = 0;

	{
		std::lock_guard< std::mutex > lock( workerMutex );
		if( environmentResultReady )
		{
			environmentResultReady = false;
			environment            = std::move( environmentPixels );
			environmentPixels.clear();
			environmentW                    = environmentWidth;
			environmentH                    = environmentHeight;
			environmentError                = environmentResultError;
			environmentGenerationValue      = environmentResultGeneration;
			haveEnvironmentResult           = true;
		}
	}

	if( haveEnvironmentResult && environmentGenerationValue == environmentGeneration )
	{
		if( environmentError.empty() && environmentW > 0 && environmentH > 0 )
		{
			std::string uploadError;
			hdriValid = renderer.UploadEnvironmentPixels( environment.data(), environmentW, environmentH, uploadError );
			FFGLLog::LogToHost( ( "glTF Loader HDRI: " + ( hdriValid ? "loaded" : uploadError ) ).c_str() );
		}
		else
		{
			hdriValid = false;
			FFGLLog::LogToHost( ( "glTF Loader HDRI: " + environmentError ).c_str() );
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
			alphaW                  = alphaWidth;
			alphaH                  = alphaHeight;
			alphaError              = alphaResultError;
			alphaGenerationValue    = alphaResultGeneration;
			haveAlphaResult         = true;
		}
	}

	if( haveAlphaResult && alphaGenerationValue == alphaMapGeneration )
	{
		if( alphaError.empty() && alphaW > 0 && alphaH > 0 )
		{
			std::string uploadError;
			alphaMapValid = renderer.UploadAlphaMapPixels( alphaData.data(), alphaW, alphaH, uploadError );
			FFGLLog::LogToHost( ( "glTF Loader alpha map: " + ( alphaMapValid ? std::string( "loaded" ) : uploadError ) ).c_str() );
		}
		else
		{
			alphaMapValid = false;
			FFGLLog::LogToHost( ( "glTF Loader alpha map: " + alphaError ).c_str() );
		}
	}
}

static CFFGLPluginInfo PluginInfo =
	GltfLoader::CreatePlugin< GltfLoader >(
		ffglqs::PluginInfo( "YNGL", "glTF Loader" ) );
