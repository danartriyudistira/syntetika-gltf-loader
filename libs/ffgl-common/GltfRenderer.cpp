// GltfRenderer.cpp - GPU upload and 3D draw pass (Milestones 3 + 4).
#include "GltfRenderer.h"

#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace
{
// Process-wide registry of uploaded scenes. Weak pointers: ownership stays with
// the plugin instances, so the scene is destroyed when the last one lets go.
std::mutex g_sharedSceneMutex;
std::unordered_map< std::string, std::weak_ptr< GltfSharedScene > > g_sharedScenes;
}// namespace

namespace
{
const char* kMeshVertexShader = R"(#version 410 core
layout( location = 0 ) in vec3 aPosition;
layout( location = 1 ) in vec3 aNormal;
layout( location = 2 ) in vec2 aUV;
layout( location = 3 ) in vec3 aColor;
layout( location = 4 ) in vec4 aTangent;
layout( location = 5 ) in uvec4 aJoints;
layout( location = 6 ) in vec4 aWeights;

uniform mat4 uModel;
uniform mat4 uMVP;
uniform mat3 uNormalMatrix;
uniform bool uSkinned;
uniform mat4 uJoints[96];

out vec3 vNormal;
out vec3 vWorld;
out vec2 vUV;
out vec3 vColor;
out vec3 vTangent;
out float vTangentSign;

void main()
{
	vec4 position = vec4( aPosition, 1.0 );
	vec3 normal   = aNormal;
	vec3 tangent  = aTangent.xyz;

	if( uSkinned )
	{
		mat4 skin = aWeights.x * uJoints[ aJoints.x ]
		          + aWeights.y * uJoints[ aJoints.y ]
		          + aWeights.z * uJoints[ aJoints.z ]
		          + aWeights.w * uJoints[ aJoints.w ];

		position = skin * position;
		normal   = mat3( skin ) * normal;
		tangent  = mat3( skin ) * tangent;
	}

	vec4 world = uModel * position;
	vWorld       = world.xyz;
	vNormal      = uNormalMatrix * normal;
	vTangent     = uNormalMatrix * tangent;
	vTangentSign = aTangent.w;
	vUV          = aUV;
	vColor       = aColor;
	gl_Position  = uMVP * position;
}
)";

const char* kMeshFragmentShader = R"(#version 410 core
in vec3 vNormal;
in vec3 vWorld;
in vec2 vUV;
in vec3 vColor;
in vec3 vTangent;
in float vTangentSign;

uniform vec3 uBaseColor;
uniform float uBaseColorAlpha;
uniform vec3 uEmissive;
uniform vec3 uCameraPos;
uniform float uExposure;
uniform float uRoughnessScale;
uniform float uMetallicScale;
uniform float uOpacity;
uniform float uEmissionBoost;
uniform float uAlphaCutoff;
uniform int uAlphaMode; // 0 opaque, 1 alpha test, 2 blend
uniform sampler2D uAlphaMap;
uniform bool uHasAlphaMap;

uniform sampler2D uBaseColorTexture;
uniform bool uHasTexture;

uniform sampler2D uNormalTexture;
uniform bool uHasNormalMap;
uniform float uNormalScale;

uniform sampler2D uMetalRoughTexture;
uniform bool uHasMetalRough;
uniform sampler2D uOcclusionTexture;
uniform bool uHasOcclusion;
uniform float uOcclusionStrength;
uniform sampler2D uEmissiveTexture;
uniform bool uHasEmissiveMap;

uniform float uMetallic;
uniform float uRoughness;

uniform sampler2D uEnvMap;
uniform bool uHasEnv;
uniform float uEnvMaxLod;
uniform float uEnvIntensity;
uniform float uEnvRotation;
uniform bool uUseProcedural;

out vec4 fragColor;

const float PI = 3.14159265359;
const vec3 kKeyDir = vec3( 0.4414, 0.7357, 0.5885 );

vec3 RotateY( vec3 dir, float angle )
{
	float s = sin( angle );
	float c = cos( angle );
	return vec3( c * dir.x - s * dir.z, dir.y, s * dir.x + c * dir.z );
}

vec3 ProceduralSky( vec3 dir, float roughness )
{
	vec3 sky = mix( vec3( 0.02, 0.02, 0.025 ), vec3( 0.16, 0.20, 0.28 ), smoothstep( -0.4, 1.0, dir.y ) );
	sky += vec3( 1.0, 0.95, 0.85 ) * pow( max( dot( dir, kKeyDir ), 0.0 ), 96.0 ) * 4.0 * ( 1.0 - roughness );
	return sky;
}

vec3 EnvSample( vec3 dir, float lod )
{
	// Rotate around Y so the environment can be aimed without moving the model.
	dir = RotateY( dir, uEnvRotation );

	float u = atan( dir.z, dir.x ) * 0.15915494 + 0.5;              // 1 / (2*PI)
	float v = acos( clamp( dir.y, -1.0, 1.0 ) ) * 0.31830989;       // 1 / PI
	return textureLod( uEnvMap, vec2( u, v ), lod ).rgb;
}

vec3 EnvBRDFApprox( vec3 F0, float roughness, float NdotV )
{
	const vec4 c0 = vec4( -1.0, -0.0275, -0.572, 0.022 );
	const vec4 c1 = vec4( 1.0, 0.0425, 1.04, -0.04 );
	vec4 r        = roughness * c0 + c1;
	float a004    = min( r.x * r.x, exp2( -9.28 * NdotV ) ) * r.x + r.y;
	vec2 AB       = vec2( -1.04, 1.04 ) * a004 + r.zw;
	return F0 * AB.x + AB.y;
}

float DistributionGGX( float NdotH, float roughness )
{
	float a  = roughness * roughness;
	float a2 = a * a;
	float d  = NdotH * NdotH * ( a2 - 1.0 ) + 1.0;
	return a2 / max( PI * d * d, 1e-6 );
}

float GeometrySchlickGGX( float NdotX, float roughness )
{
	float r = roughness + 1.0;
	float k = ( r * r ) / 8.0;
	return NdotX / max( NdotX * ( 1.0 - k ) + k, 1e-6 );
}

vec3 FresnelSchlick( float cosTheta, vec3 F0 )
{
	return F0 + ( 1.0 - F0 ) * pow( clamp( 1.0 - cosTheta, 0.0, 1.0 ), 5.0 );
}

vec3 DirectLight( vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 F0, vec3 diffuseColor, float metallic, float roughness )
{
	float NdotL = max( dot( N, L ), 0.0 );
	if( NdotL <= 0.0 )
		return vec3( 0.0 );

	vec3 H = normalize( V + L );
	float NdotV = max( dot( N, V ), 1e-4 );
	float NdotH = max( dot( N, H ), 0.0 );
	float VdotH = max( dot( V, H ), 0.0 );

	float D = DistributionGGX( NdotH, roughness );
	float G = GeometrySchlickGGX( NdotV, roughness ) * GeometrySchlickGGX( NdotL, roughness );
	vec3 F  = FresnelSchlick( VdotH, F0 );

	vec3 specular = ( D * G * F ) / max( 4.0 * NdotV * NdotL, 1e-4 );
	vec3 kd       = ( vec3( 1.0 ) - F ) * ( 1.0 - metallic );

	return ( kd * diffuseColor / PI + specular ) * radiance * NdotL;
}

void main()
{
	vec3 N = normalize( vNormal );
	vec3 V = normalize( uCameraPos - vWorld );

	if( uHasNormalMap )
	{
		vec3 T = vTangent - N * dot( N, vTangent );
		T = dot( T, T ) > 1e-8 ? normalize( T ) : normalize( cross( N, vec3( 0.0, 1.0, 0.0 ) ) );
		vec3 B = cross( N, T ) * vTangentSign;

		vec3 sampled = texture( uNormalTexture, vUV ).xyz * 2.0 - 1.0;
		sampled.xy *= uNormalScale;
		N = normalize( mat3( T, B, N ) * sampled );
	}

	vec4 baseTexel = uHasTexture ? texture( uBaseColorTexture, vUV ) : vec4( 1.0 );
	vec3 albedo    = uBaseColor * vColor;
	if( uHasTexture )
		albedo *= pow( baseTexel.rgb, vec3( 2.2 ) ); // sRGB -> linear

	float alpha = uBaseColorAlpha * baseTexel.a * uOpacity;
	if( uHasAlphaMap )
		alpha *= texture( uAlphaMap, vUV ).r;

	float metallic  = uMetallic;
	float roughness = uRoughness;

	if( uHasMetalRough )
	{
		vec4 mr = texture( uMetalRoughTexture, vUV ); // G = roughness, B = metallic
		roughness *= mr.g;
		metallic  *= mr.b;
	}

	metallic  = clamp( metallic * uMetallicScale, 0.0, 1.0 );
	roughness = clamp( roughness * uRoughnessScale, 0.05, 1.0 );

	float ao = 1.0;
	if( uHasOcclusion )
		ao = mix( 1.0, texture( uOcclusionTexture, vUV ).r, uOcclusionStrength );

	vec3 emissive = uEmissive;
	if( uHasEmissiveMap )
		emissive *= pow( texture( uEmissiveTexture, vUV ).rgb, vec3( 2.2 ) );
	emissive *= uEmissionBoost;

	vec3 F0           = mix( vec3( 0.04 ), albedo, metallic );
	vec3 diffuseColor = albedo * ( 1.0 - metallic );

	const vec3 keyDir  = vec3( 0.4414, 0.7357, 0.5885 );
	const vec3 fillDir = vec3( -0.5477, -0.1494, 0.8166 );
	const vec3 keyCol  = vec3( 1.00, 0.97, 0.92 ) * 3.2;
	const vec3 fillCol = vec3( 0.55, 0.65, 0.90 ) * 1.1;

	vec3 col = DirectLight( N, V, keyDir, keyCol, F0, diffuseColor, metallic, roughness )
	         + DirectLight( N, V, fillDir, fillCol, F0, diffuseColor, metallic, roughness );

	// Environment: HDRI IBL when available, otherwise a cheap procedural sky.
	vec3 R = reflect( -V, N );

	vec3 ambient;
	if( uHasEnv )
	{
		vec3 irradiance = EnvSample( N, max( uEnvMaxLod - 1.0, 0.0 ) );
		vec3 specular   = EnvSample( R, roughness * uEnvMaxLod );
		vec3 Fenv       = EnvBRDFApprox( F0, roughness, max( dot( N, V ), 0.0 ) );
		ambient         = ( diffuseColor * irradiance + specular * Fenv ) * ao * uEnvIntensity;
	}
	else if( uUseProcedural )
	{
		vec3 Nrot = RotateY( N, uEnvRotation );
		vec3 Rrot = RotateY( R, uEnvRotation );

		vec3 env        = ProceduralSky( Rrot, roughness ) * uEnvIntensity;
		vec3 envDiffuse = mix( vec3( 0.04, 0.045, 0.06 ), vec3( 0.22, 0.25, 0.30 ), Nrot.y * 0.5 + 0.5 ) * uEnvIntensity;
		vec3 Fenv       = F0 + ( max( vec3( 1.0 - roughness ), F0 ) - F0 ) * pow( 1.0 - max( dot( N, V ), 0.0 ), 5.0 );
		ambient         = ( diffuseColor * envDiffuse + env * Fenv ) * ao;
	}
	else
	{
		ambient = vec3( 0.0 );
	}

	col += ambient + emissive;

	col *= max( uExposure, 0.0 );
	col = col / ( 1.0 + col );                               // Reinhard tone map
	col = pow( max( col, vec3( 0.0 ) ), vec3( 1.0 / 2.2 ) ); // linear -> display

	if( uAlphaMode == 1 )
	{
		if( alpha < uAlphaCutoff )
			discard;
		// Keep the alpha so the host can composite/fade the whole source.
	}
	else if( uAlphaMode == 0 )
	{
		alpha = 1.0;
	}

	fragColor = vec4( col, clamp( alpha, 0.0, 1.0 ) );
}
)";

const char* kCompositeVertexShader = R"(#version 410 core
layout( location = 0 ) in vec4 vPosition;
layout( location = 1 ) in vec2 vUV;

out vec2 uv;

void main()
{
	gl_Position = vPosition;
	uv = vUV;
}
)";

const char* kCompositeFragmentShader = R"(#version 410 core
in vec2 uv;
uniform sampler2D uTexture;
uniform vec2 uMaxUV;
uniform float uAlpha;
out vec4 fragColor;

void main()
{
	vec4 texel = texture( uTexture, uv * uMaxUV );
	fragColor = vec4( texel.rgb, texel.a * uAlpha );
}
)";

const char* kPointVertexShader = R"(#version 410 core
layout( location = 0 ) in vec3 aPosition;
layout( location = 1 ) in vec3 aNormal;
layout( location = 5 ) in uvec4 aJoints;
layout( location = 6 ) in vec4 aWeights;

uniform mat4 uModel;
uniform mat4 uMVP;
uniform mat3 uNormalMatrix;
uniform mat4 uJoints[96];
uniform bool uSkinned;
uniform float uPointSize;
uniform int uColorMode;
uniform vec3 uCameraPos;
uniform float uDepthScale;
uniform vec4 PointColor;
uniform bool TintSource;

out vec3 vColor;

void main()
{
	vec4 position = vec4( aPosition, 1.0 );
	vec3 normal   = aNormal;

	if( uSkinned )
	{
		mat4 skin = aWeights.x * uJoints[ aJoints.x ]
		          + aWeights.y * uJoints[ aJoints.y ]
		          + aWeights.z * uJoints[ aJoints.z ]
		          + aWeights.w * uJoints[ aJoints.w ];
		position = skin * position;
		normal   = mat3( skin ) * normal;
	}

	vec4 world = uModel * position;
	gl_Position  = uMVP * position;
	gl_PointSize = uPointSize;

	vec3 color;
	if( uColorMode == 3 )
		color = PointColor.rgb;
	else if( uColorMode == 2 )
	{
		float dist = clamp( length( uCameraPos - world.xyz ) * uDepthScale, 0.0, 1.0 );
		color = vec3( 1.0 - dist, 0.35 + 0.65 * ( 1.0 - dist ), dist );
	}
	else if( uColorMode == 1 )
		color = normalize( uNormalMatrix * normal ) * 0.5 + 0.5;
	else
		color = position.xyz * 0.5 + 0.5;

	if( TintSource && uColorMode != 3 )
		color *= PointColor.rgb;

	vColor = color;
}
)";

const char* kPointFragmentShader = R"(#version 410 core
in vec3 vColor;
uniform float uSoftness;
out vec4 fragColor;

void main()
{
	vec2 coord = gl_PointCoord * 2.0 - 1.0;
	float radius = length( coord );
	float edge   = mix( 0.98, 0.2, clamp( uSoftness, 0.0, 1.0 ) );
	float alpha  = 1.0 - smoothstep( edge, 1.0, radius );
	if( alpha <= 0.002 )
		discard;

	fragColor = vec4( vColor, alpha );
}
)";

const char* kBackgroundVertexShader = R"(#version 410 core
layout( location = 0 ) in vec4 vPosition;
layout( location = 1 ) in vec2 vUV;

out vec2 uv;

void main()
{
	gl_Position = vPosition;
	uv = vUV;
}
)";

const char* kBackgroundFragmentShader = R"(#version 410 core
in vec2 uv;

uniform sampler2D uEnvMap;
uniform float uEnvMaxLod;
uniform float uEnvIntensity;
uniform float uEnvRotation;
uniform bool uUseProcedural;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uCamForward;
uniform float uTanHalfFov;
uniform float uAspect;

out vec4 fragColor;

vec3 RotateY( vec3 dir, float angle )
{
	float s = sin( angle );
	float c = cos( angle );
	return vec3( c * dir.x - s * dir.z, dir.y, s * dir.x + c * dir.z );
}

vec3 ProceduralSky( vec3 dir )
{
	vec3 sky = mix( vec3( 0.02, 0.02, 0.025 ), vec3( 0.16, 0.20, 0.28 ), smoothstep( -0.4, 1.0, dir.y ) );
	sky += vec3( 1.0, 0.95, 0.85 ) * pow( max( dot( dir, vec3( 0.4414, 0.7357, 0.5885 ) ), 0.0 ), 96.0 ) * 4.0;
	return sky;
}

vec3 EnvSample( vec3 dir, float lod )
{
	dir = RotateY( dir, uEnvRotation );

	float u = atan( dir.z, dir.x ) * 0.15915494 + 0.5;
	float v = acos( clamp( dir.y, -1.0, 1.0 ) ) * 0.31830989;
	return textureLod( uEnvMap, vec2( u, v ), lod ).rgb;
}

void main()
{
	vec2 ndc = uv * 2.0 - 1.0;
	vec3 dir = normalize( uCamForward + ndc.x * uAspect * uTanHalfFov * uCamRight + ndc.y * uTanHalfFov * uCamUp );

	vec3 col;
	if( uUseProcedural )
		col = ProceduralSky( RotateY( dir, uEnvRotation ) ) * uEnvIntensity;
	else
		col = EnvSample( dir, 0.0 ) * uEnvIntensity;

	col = col / ( 1.0 + col );
	col = pow( max( col, vec3( 0.0 ) ), vec3( 1.0 / 2.2 ) );

	fragColor = vec4( col, 1.0 );
}
)";
}// namespace

void GltfRenderer::BeginUpload( const GltfScene& scene, const std::string& key )
{
	ReleaseBuilding();

	building.active = true;
	building.key    = key;
	building.cached = FindShared( key );

	if( building.cached )
	{
		// Already uploaded by another instance: nothing to stream.
		building.boundsCenter = building.cached->boundsCenter;
		building.boundsRadius = building.cached->boundsRadius;
		return;
	}

	building.boundsCenter = ( scene.boundsMin + scene.boundsMax ) * 0.5f;
	building.boundsRadius = glm::length( scene.boundsMax - scene.boundsMin ) * 0.5f;
	if( building.boundsRadius <= 0.0001f )
		building.boundsRadius = 1.0f;

	building.textures.assign( scene.images.size(), GltfGpuTexture{} );
	building.lookup.assign( scene.meshes.size(), std::vector< int >() );
	building.order.clear();

	for( size_t meshIndex = 0; meshIndex < scene.meshes.size(); ++meshIndex )
	{
		const GltfMesh& mesh = scene.meshes[ meshIndex ];
		building.lookup[ meshIndex ].assign( mesh.primitives.size(), -1 );

		for( size_t primitiveIndex = 0; primitiveIndex < mesh.primitives.size(); ++primitiveIndex )
		{
			if( mesh.primitives[ primitiveIndex ].vertices.empty() || mesh.primitives[ primitiveIndex ].indices.empty() )
				continue;

			building.order.push_back( { static_cast< uint32_t >( meshIndex ), static_cast< uint32_t >( primitiveIndex ) } );
		}
	}

	building.textureCursor   = 0;
	building.primitiveCursor = 0;
}

bool GltfRenderer::StepUpload( const GltfScene& scene, double budgetSeconds )
{
	if( !building.active || building.cached )
		return true;

	const auto start = std::chrono::steady_clock::now();
	auto overBudget = [ & ]()
	{
		const double elapsed = std::chrono::duration< double >( std::chrono::steady_clock::now() - start ).count();
		return elapsed >= budgetSeconds;
	};

	while( !overBudget() )
	{
		if( building.textureCursor < building.textures.size() )
		{
			const size_t imageIndex = building.textureCursor++;
			const GltfImage& image  = scene.images[ imageIndex ];
			if( !image.valid || image.rgba.empty() )
				continue;

			GLuint textureId = 0;
			glGenTextures( 1, &textureId );
			glBindTexture( GL_TEXTURE_2D, textureId );
			glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
			glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, image.width, image.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data() );
			glGenerateMipmap( GL_TEXTURE_2D );
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
			glBindTexture( GL_TEXTURE_2D, 0 );
			glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );

			building.textures[ imageIndex ].id = textureId;
			continue;
		}

		if( building.primitiveCursor < building.order.size() )
		{
			const size_t flatIndex              = building.primitiveCursor++;
			const std::pair< uint32_t, uint32_t > entry = building.order[ flatIndex ];
			const GltfPrimitive& primitive      = scene.meshes[ entry.first ].primitives[ entry.second ];

			GltfGpuPrimitive gpu;
			gpu.indexCount = static_cast< GLsizei >( primitive.indices.size() );
			gpu.vertexCount = static_cast< GLsizei >( primitive.vertices.size() );
			gpu.material   = primitive.material;

			glGenVertexArrays( 1, &gpu.vao );
			glBindVertexArray( gpu.vao );

			glGenBuffers( 1, &gpu.vbo );
			glBindBuffer( GL_ARRAY_BUFFER, gpu.vbo );
			glBufferData( GL_ARRAY_BUFFER,
			              static_cast< GLsizeiptr >( primitive.vertices.size() * sizeof( GltfVertex ) ),
			              primitive.vertices.data(), GL_STATIC_DRAW );

			glGenBuffers( 1, &gpu.ebo );
			glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, gpu.ebo );
			glBufferData( GL_ELEMENT_ARRAY_BUFFER,
			              static_cast< GLsizeiptr >( primitive.indices.size() * sizeof( uint32_t ) ),
			              primitive.indices.data(), GL_STATIC_DRAW );

			const GLsizei stride = static_cast< GLsizei >( sizeof( GltfVertex ) );

			glEnableVertexAttribArray( 0 );
			glVertexAttribPointer( 0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, position ) ) );
			glEnableVertexAttribArray( 1 );
			glVertexAttribPointer( 1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, normal ) ) );
			glEnableVertexAttribArray( 2 );
			glVertexAttribPointer( 2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, uv ) ) );
			glEnableVertexAttribArray( 3 );
			glVertexAttribPointer( 3, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, color ) ) );
			glEnableVertexAttribArray( 4 );
			glVertexAttribPointer( 4, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, tangent ) ) );
			glEnableVertexAttribArray( 5 );
			glVertexAttribIPointer( 5, 4, GL_UNSIGNED_INT, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, joints ) ) );
			glEnableVertexAttribArray( 6 );
			glVertexAttribPointer( 6, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast< const void* >( offsetof( GltfVertex, weights ) ) );

			glBindVertexArray( 0 );

			building.lookup[ entry.first ][ entry.second ] = static_cast< int >( building.primitives.size() );
			building.primitives.push_back( gpu );
			continue;
		}

		return true;
	}

	glBindBuffer( GL_ARRAY_BUFFER, 0 );
	glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
	return false;
}

void GltfRenderer::FinishUpload( GltfScene& scene )
{
	if( !building.active )
		return;

	std::string shaderError;
	if( !EnsureShaders( shaderError ) )
	{
		FFGLLog::LogToHost( ( "glTF Loader: " + shaderError ).c_str() );
		ReleaseBuilding();
		return;
	}

	if( !quadReady )
		quadReady = quad.Initialise();

	ReleaseActive();

	std::shared_ptr< GltfSharedScene > next;

	if( building.cached )
	{
		next = building.cached;
		building = BuildingState{};
	}
	else if( !building.primitives.empty() )
	{
		std::shared_ptr< GltfSharedScene > created(
			new GltfSharedScene(),
			[]( GltfSharedScene* data )
			{
				DestroySharedGpu( data );
				delete data;
			} );

		created->key          = building.key;
		created->primitives   = std::move( building.primitives );
		created->textures     = std::move( building.textures );
		created->lookup       = std::move( building.lookup );
		created->boundsCenter = building.boundsCenter;
		created->boundsRadius = building.boundsRadius;

		building = BuildingState{};

		RegisterShared( created );
		next = created;
	}
	else
	{
		building = BuildingState{};
	}

	if( next && !next->primitives.empty() )
	{
		shared = next;
		UpdatePose( scene, -1, 0.0f );
		poseIsStatic = true;

		// CPU copies are no longer needed once the data lives on the GPU.
		for( GltfImage& image : scene.images )
		{
			std::vector< uint8_t >().swap( image.rgba );
			image.valid = false;
		}
		for( GltfMesh& mesh : scene.meshes )
		{
			for( GltfPrimitive& primitive : mesh.primitives )
			{
				std::vector< GltfVertex >().swap( primitive.vertices );
				std::vector< uint32_t >().swap( primitive.indices );
			}
		}
	}
}

void GltfRenderer::CancelUpload()
{
	ReleaseBuilding();
}

void GltfRenderer::ReleaseBuilding()
{
	for( GltfGpuTexture& texture : building.textures )
		if( texture.id != 0 )
			glDeleteTextures( 1, &texture.id );

	for( GltfGpuPrimitive& primitive : building.primitives )
	{
		if( primitive.ebo != 0 )
			glDeleteBuffers( 1, &primitive.ebo );
		if( primitive.vbo != 0 )
			glDeleteBuffers( 1, &primitive.vbo );
		if( primitive.vao != 0 )
			glDeleteVertexArrays( 1, &primitive.vao );
	}

	building = BuildingState{};
}

void GltfRenderer::ReleaseActive()
{
	// The shared scene is deleted by its owning shared_ptr once the last
	// instance releases it (custom deleter frees the GL objects).
	shared.reset();

	drawWorld.clear();
	paletteFlat.clear();
	paletteOffset.clear();
	paletteCount.clear();

	poseIsStatic = false;
}

void GltfRenderer::ReleaseScene()
{
	ReleaseBuilding();
	ReleaseActive();
}

std::shared_ptr< GltfSharedScene > GltfRenderer::FindShared( const std::string& key )
{
	std::lock_guard< std::mutex > lock( g_sharedSceneMutex );

	auto it = g_sharedScenes.find( key );
	if( it == g_sharedScenes.end() )
		return nullptr;

	std::shared_ptr< GltfSharedScene > sceneData = it->second.lock();
	if( !sceneData )
		g_sharedScenes.erase( it );

	return sceneData;
}

void GltfRenderer::RegisterShared( const std::shared_ptr< GltfSharedScene >& sceneData )
{
	std::lock_guard< std::mutex > lock( g_sharedSceneMutex );
	g_sharedScenes[ sceneData->key ] = sceneData;
}

void GltfRenderer::DestroySharedGpu( GltfSharedScene* sceneData )
{
	if( sceneData == nullptr )
		return;

	for( GltfGpuTexture& texture : sceneData->textures )
		if( texture.id != 0 )
			glDeleteTextures( 1, &texture.id );
	sceneData->textures.clear();

	for( GltfGpuPrimitive& primitive : sceneData->primitives )
	{
		if( primitive.ebo != 0 )
			glDeleteBuffers( 1, &primitive.ebo );
		if( primitive.vbo != 0 )
			glDeleteBuffers( 1, &primitive.vbo );
		if( primitive.vao != 0 )
			glDeleteVertexArrays( 1, &primitive.vao );
	}
	sceneData->primitives.clear();

	if( !sceneData->key.empty() )
	{
		std::lock_guard< std::mutex > lock( g_sharedSceneMutex );
		auto it = g_sharedScenes.find( sceneData->key );
		if( it != g_sharedScenes.end() && it->second.expired() )
			g_sharedScenes.erase( it );
	}
}

void GltfRenderer::Release()
{
	ReleaseScene();

	if( shadersReady )
	{
		meshShader.FreeGLResources();
		compositeShader.FreeGLResources();
		backgroundShader.FreeGLResources();
		pointShader.FreeGLResources();
		shadersReady = false;
	}

	if( quadReady )
	{
		quad.Release();
		quadReady = false;
	}

	framebuffer.Release();
	fboWidth  = 0;
	fboHeight = 0;
}

bool GltfRenderer::UploadEnvironmentPixels( const float* pixels, int width, int height, std::string& error )
{
	if( pixels == nullptr || width <= 0 || height <= 0 )
	{
		error = "invalid HDRI data";
		return false;
	}

	ReleaseEnvironment();

	GLuint textureId = 0;
	glGenTextures( 1, &textureId );
	glBindTexture( GL_TEXTURE_2D, textureId );
	glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	glTexImage2D( GL_TEXTURE_2D, 0, GL_RGB16F, width, height, 0, GL_RGB, GL_FLOAT, pixels );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glGenerateMipmap( GL_TEXTURE_2D );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );

	const int largestSide = width > height ? width : height;
	int mipCount          = 1;
	while( ( 1 << mipCount ) <= largestSide )
		++mipCount;

	environmentMaxLod  = static_cast< float >( mipCount - 1 );
	environmentTexture = textureId;
	environmentReady   = true;
	return true;
}

bool GltfRenderer::LoadEnvironment( const std::string& path, std::string& error )
{
	int width      = 0;
	int height     = 0;
	int components = 0;
	float* pixels  = stbi_loadf( path.c_str(), &width, &height, &components, 3 );
	if( pixels == nullptr )
	{
		const char* reason = stbi_failure_reason();
		error = std::string( "cannot load HDRI: " ) + ( reason != nullptr ? reason : "unknown error" );
		return false;
	}

	const bool ok = UploadEnvironmentPixels( pixels, width, height, error );
	stbi_image_free( pixels );
	return ok;
}

bool GltfRenderer::UploadAlphaMapPixels( const unsigned char* rgba, int width, int height, std::string& error )
{
	if( rgba == nullptr || width <= 0 || height <= 0 )
	{
		error = "invalid alpha map";
		return false;
	}

	ReleaseAlphaMap();

	std::vector< unsigned char > red( static_cast< size_t >( width ) * static_cast< size_t >( height ) );
	for( size_t i = 0; i < red.size(); ++i )
		red[ i ] = rgba[ i * 4 + 0 ];

	GLuint textureId = 0;
	glGenTextures( 1, &textureId );
	glBindTexture( GL_TEXTURE_2D, textureId );
	glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	glTexImage2D( GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, red.data() );
	glGenerateMipmap( GL_TEXTURE_2D );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );

	alphaMapTexture = textureId;
	alphaMapReady   = true;
	return true;
}

void GltfRenderer::ReleaseAlphaMap()
{
	if( alphaMapTexture != 0 )
	{
		glDeleteTextures( 1, &alphaMapTexture );
		alphaMapTexture = 0;
	}
	alphaMapReady = false;
}

void GltfRenderer::ReleaseEnvironment()
{
	if( environmentTexture != 0 )
	{
		glDeleteTextures( 1, &environmentTexture );
		environmentTexture = 0;
	}

	environmentReady   = false;
	environmentMaxLod  = 0.0f;
}

bool GltfRenderer::EnsureShaders( std::string& error )
{
	if( shadersReady )
		return true;

	if( !meshShader.Compile( kMeshVertexShader, kMeshFragmentShader ) )
	{
		error = "mesh shader failed to compile";
		return false;
	}

	if( !compositeShader.Compile( kCompositeVertexShader, kCompositeFragmentShader ) )
	{
		error = "composite shader failed to compile";
		return false;
	}

	if( !backgroundShader.Compile( kBackgroundVertexShader, kBackgroundFragmentShader ) )
	{
		error = "background shader failed to compile";
		return false;
	}

	if( !pointShader.Compile( kPointVertexShader, kPointFragmentShader ) )
	{
		error = "point shader failed to compile";
		return false;
	}

	shadersReady = true;
	return true;
}

bool GltfRenderer::EnsureFramebuffer( GLsizei width, GLsizei height, std::string& error )
{
	if( width <= 0 || height <= 0 )
	{
		error = "invalid viewport size";
		return false;
	}

	if( fboWidth == width && fboHeight == height && framebuffer.GetGLID() != 0 )
		return true;

	framebuffer.Release();
	if( !framebuffer.Initialise( width, height, GL_RGBA8 ) )
	{
		error = "framebuffer initialise failed";
		return false;
	}

	// Upscaling for Render Scale uses linear filtering.
	glBindTexture( GL_TEXTURE_2D, framebuffer.GetTextureInfo().Handle );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glBindTexture( GL_TEXTURE_2D, 0 );

	fboWidth  = width;
	fboHeight = height;
	return true;
}

void GltfRenderer::UpdatePose( const GltfScene& scene, int animationIndex, float time )
{
	const size_t nodeCount = scene.nodes.size();

	if( poseTranslation.size() < nodeCount )
	{
		poseTranslation.resize( nodeCount );
		poseRotation.resize( nodeCount );
		poseScale.resize( nodeCount );
		poseLocal.resize( nodeCount );
		poseWorld.resize( nodeCount );
	}

	for( size_t i = 0; i < nodeCount; ++i )
	{
		poseTranslation[ i ] = scene.nodes[ i ].translation;
		poseRotation[ i ]    = scene.nodes[ i ].rotation;
		poseScale[ i ]       = scene.nodes[ i ].scale;
	}

	if( animationIndex >= 0 && animationIndex < static_cast< int >( scene.animations.size() ) )
	{
		const GltfAnimation& animation = scene.animations[ static_cast< size_t >( animationIndex ) ];
		const float duration           = animation.duration > 0.0f ? animation.duration : 1.0f;
		float localTime                = std::fmod( time, duration );
		if( localTime < 0.0f )
			localTime += duration;

		for( const GltfAnimationChannel& channel : animation.channels )
		{
			if( channel.node < 0 || channel.node >= static_cast< int >( nodeCount ) || channel.times.size() < 2 )
				continue;

			size_t keyA = 0;
			while( keyA + 2 < channel.times.size() && channel.times[ keyA + 1 ] <= localTime )
				++keyA;

			const size_t keyB = std::min( keyA + 1, channel.times.size() - 1 );
			const float span  = channel.times[ keyB ] - channel.times[ keyA ];
			float alpha       = span > 1e-6f ? ( localTime - channel.times[ keyA ] ) / span : 0.0f;
			alpha             = std::clamp( alpha, 0.0f, 1.0f );
			if( channel.interpolation == 1 )
				alpha = 0.0f;

			const glm::vec4 a = channel.values[ keyA ];
			const glm::vec4 b = channel.values[ keyB ];

			switch( channel.path )
			{
			case GltfAnimationPath::Translation:
				poseTranslation[ channel.node ] = glm::mix( glm::vec3( a ), glm::vec3( b ), alpha );
				break;
			case GltfAnimationPath::Scale:
				poseScale[ channel.node ] = glm::mix( glm::vec3( a ), glm::vec3( b ), alpha );
				break;
			case GltfAnimationPath::Rotation:
			{
				const glm::quat qa( a.w, a.x, a.y, a.z );
				const glm::quat qb( b.w, b.x, b.y, b.z );
				poseRotation[ channel.node ] = glm::normalize( glm::slerp( qa, qb, alpha ) );
				break;
			}
			}
		}
	}

	for( size_t i = 0; i < nodeCount; ++i )
	{
		if( scene.nodes[ i ].hasMatrix )
			poseLocal[ i ] = scene.nodes[ i ].matrix;
		else
			poseLocal[ i ] = glm::translate( glm::mat4( 1.0f ), poseTranslation[ i ] ) * glm::mat4_cast( poseRotation[ i ] )
			               * glm::scale( glm::mat4( 1.0f ), poseScale[ i ] );

		poseWorld[ i ] = glm::mat4( 1.0f );
	}

	for( int index : scene.nodeOrder )
	{
		if( index < 0 || index >= static_cast< int >( nodeCount ) )
			continue;
		const int parent = scene.nodes[ static_cast< size_t >( index ) ].parent;
		poseWorld[ static_cast< size_t >( index ) ] = ( parent >= 0 && parent < static_cast< int >( nodeCount ) )
		                                                  ? poseWorld[ static_cast< size_t >( parent ) ] * poseLocal[ static_cast< size_t >( index ) ]
		                                                  : poseLocal[ static_cast< size_t >( index ) ];
	}

	drawWorld.resize( scene.drawItems.size() );
	paletteOffset.resize( scene.drawItems.size() );
	paletteCount.resize( scene.drawItems.size() );

	size_t totalJoints = 0;
	for( size_t i = 0; i < scene.drawItems.size(); ++i )
	{
		const GltfDrawItem& item = scene.drawItems[ i ];
		paletteOffset[ i ]       = static_cast< uint32_t >( totalJoints );

		uint32_t count = 0;
		if( item.skin >= 0 && item.skin < static_cast< int >( scene.skins.size() ) )
			count = static_cast< uint32_t >( scene.skins[ static_cast< size_t >( item.skin ) ].joints.size() );

		paletteCount[ i ] = count;
		totalJoints += count;
	}

	paletteFlat.resize( totalJoints );

	for( size_t i = 0; i < scene.drawItems.size(); ++i )
	{
		const GltfDrawItem& item = scene.drawItems[ i ];
		glm::mat4 nodeWorld      = item.transform;

		if( item.node >= 0 && item.node < static_cast< int >( nodeCount ) )
			nodeWorld = poseWorld[ static_cast< size_t >( item.node ) ];

		drawWorld[ i ] = nodeWorld;

		if( paletteCount[ i ] == 0 )
			continue;

		const GltfSkin& skin         = scene.skins[ static_cast< size_t >( item.skin ) ];
		const glm::mat4 inverseMesh  = glm::inverse( nodeWorld );
		glm::mat4* palette           = paletteFlat.data() + paletteOffset[ i ];

		for( size_t j = 0; j < skin.joints.size(); ++j )
		{
			const int jointNode = skin.joints[ j ];
			const glm::mat4 jointWorld = ( jointNode >= 0 && jointNode < static_cast< int >( nodeCount ) )
			                                 ? poseWorld[ static_cast< size_t >( jointNode ) ]
			                                 : glm::mat4( 1.0f );
			palette[ j ] = inverseMesh * jointWorld * skin.inverseBind[ j ];
		}
	}
}

void GltfRenderer::Render( ProcessOpenGLStruct* pGL, const GltfScene& scene, const FFGLViewportStruct& viewport, const GltfRenderParams& params )
{
	std::string error;
	if( !Ready() || !EnsureShaders( error ) )
		return;

	const std::vector< GltfGpuPrimitive >& primitives        = shared->primitives;
	const std::vector< GltfGpuTexture >& textures            = shared->textures;
	const std::vector< std::vector< int > >& lookup          = shared->lookup;
	const glm::vec3& boundsCenter                            = shared->boundsCenter;
	const float& boundsRadius                                = shared->boundsRadius;

	const bool animationActive = params.animationIndex >= 0 && params.animationIndex < static_cast< int >( scene.animations.size() );
	if( animationActive )
	{
		UpdatePose( scene, params.animationIndex, params.animationTime );
		poseIsStatic = false;
	}
	else if( !poseIsStatic )
	{
		UpdatePose( scene, -1, 0.0f );
		poseIsStatic = true;
	}
	const float scale = params.renderScale < 0.25f ? 0.25f : ( params.renderScale > 1.0f ? 1.0f : params.renderScale );
	const GLsizei width  = static_cast< GLsizei >( ( viewport.width > 0 ? viewport.width : 1 ) * scale );
	const GLsizei height = static_cast< GLsizei >( ( viewport.height > 0 ? viewport.height : 1 ) * scale );
	if( !EnsureFramebuffer( width, height, error ) )
	{
		FFGLLog::LogToHost( ( "glTF Loader: " + error ).c_str() );
		return;
	}

	// --- save host state ---
	GLint previousFramebuffer = 0;
	GLint previousViewport[ 4 ] = { 0, 0, 0, 0 };
	glGetIntegerv( GL_FRAMEBUFFER_BINDING, &previousFramebuffer );
	glGetIntegerv( GL_VIEWPORT, previousViewport );

	const GLboolean depthWasEnabled  = glIsEnabled( GL_DEPTH_TEST );
	const GLboolean cullWasEnabled   = glIsEnabled( GL_CULL_FACE );
	const GLboolean blendWasEnabled  = glIsEnabled( GL_BLEND );
	const GLboolean scissorWasEnabled = glIsEnabled( GL_SCISSOR_TEST );
	GLboolean depthMaskWasEnabled = GL_TRUE;
	glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMaskWasEnabled );

	// --- camera ---
	const float aspect = static_cast< float >( width ) / static_cast< float >( height );
	const float fovY   = glm::radians( 35.0f );

	float distance = boundsRadius / std::sin( fovY * 0.5f );
	if( aspect < 1.0f )
	{
		const float fovX = 2.0f * std::atan( std::tan( fovY * 0.5f ) * aspect );
		distance         = boundsRadius / std::sin( fovX * 0.5f );
	}
	distance *= std::max( 0.2f, params.distanceScale );
	distance = std::max( distance, boundsRadius * 0.25f );

	const float yaw   = glm::radians( params.yawDegrees );
	const float pitch = glm::radians( params.pitchDegrees );
	const glm::vec3 direction( std::cos( pitch ) * std::sin( yaw ), std::sin( pitch ), std::cos( pitch ) * std::cos( yaw ) );
	const glm::vec3 eye = boundsCenter + direction * distance;

	const glm::mat4 view      = glm::lookAt( eye, boundsCenter, glm::vec3( 0.0f, 1.0f, 0.0f ) );
	const glm::mat4 projection = glm::perspective( fovY, aspect, std::max( 0.001f, distance * 0.01f ), distance * 10.0f + boundsRadius * 10.0f );
	const glm::mat4 mvp        = projection * view * params.model;
	const glm::mat3 normalMatrix( glm::transpose( glm::inverse( glm::mat3( params.model ) ) ) );

	const glm::vec3 cameraForward = glm::normalize( boundsCenter - eye );
	const glm::vec3 cameraRight   = glm::normalize( glm::cross( cameraForward, glm::vec3( 0.0f, 1.0f, 0.0f ) ) );
	const glm::vec3 cameraUp      = glm::cross( cameraRight, cameraForward );
	const float tanHalfFov        = std::tan( fovY * 0.5f );

	const bool useFileEnv      = environmentReady && params.environmentMode == 0;
	const bool useProcedural   = !useFileEnv && params.environmentMode != 2;

	// --- render into our FBO ---
	glBindFramebuffer( GL_FRAMEBUFFER, framebuffer.GetGLID() );
	glViewport( 0, 0, width, height );
	glDisable( GL_SCISSOR_TEST );
	glDepthMask( GL_TRUE );
	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClearDepth( 1.0 );
	glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );

	if( params.showEnvironment && ( useFileEnv || useProcedural ) && backgroundShader.GetGLID() != 0 )
	{
		glDisable( GL_DEPTH_TEST );
		glDepthMask( GL_FALSE );
		{
			ffglex::ScopedShaderBinding binding( backgroundShader.GetGLID() );

			backgroundShader.Set( "uEnvMaxLod", environmentMaxLod );
			backgroundShader.Set( "uEnvIntensity", params.iblIntensity );
			backgroundShader.Set( "uEnvRotation", glm::radians( params.environmentRotation ) );
			backgroundShader.Set( "uCamRight", cameraRight.x, cameraRight.y, cameraRight.z );
			backgroundShader.Set( "uCamUp", cameraUp.x, cameraUp.y, cameraUp.z );
			backgroundShader.Set( "uCamForward", cameraForward.x, cameraForward.y, cameraForward.z );
			backgroundShader.Set( "uTanHalfFov", tanHalfFov );
			backgroundShader.Set( "uAspect", aspect );

			const GLint envLocation = backgroundShader.FindUniform( "uEnvMap" );
			if( envLocation >= 0 )
				glUniform1i( envLocation, 6 );

			const GLint proceduralLocation = backgroundShader.FindUniform( "uUseProcedural" );
			if( proceduralLocation >= 0 )
				glUniform1i( proceduralLocation, useProcedural ? 1 : 0 );

			if( useFileEnv )
			{
				glActiveTexture( GL_TEXTURE6 );
				glBindTexture( GL_TEXTURE_2D, environmentTexture );
			}

			quad.Draw();

			if( useFileEnv )
			{
				glBindTexture( GL_TEXTURE_2D, 0 );
				glActiveTexture( GL_TEXTURE0 );
			}
		}
		glDepthMask( GL_TRUE );
		glEnable( GL_DEPTH_TEST );
	}

	glEnable( GL_DEPTH_TEST );
	glDepthFunc( GL_LESS );
	glDisable( GL_BLEND );
	glEnable( GL_CULL_FACE );
	glCullFace( GL_BACK );
	glFrontFace( GL_CCW );

	if( params.renderMode == 1 )
	{
		ffglex::ScopedShaderBinding pointBinding( pointShader.GetGLID() );

		const GLint pointModelLocation = pointShader.FindUniform( "uModel" );
		const GLint pointMvpLocation = pointShader.FindUniform( "uMVP" );
		const GLint pointNormalLocation = pointShader.FindUniform( "uNormalMatrix" );
		const GLint pointSkinnedLocation = pointShader.FindUniform( "uSkinned" );
		const GLint pointJointsLocation = pointShader.FindUniform( "uJoints" );
		const GLint pointSizeLocation = pointShader.FindUniform( "uPointSize" );
		const GLint pointColorModeLocation = pointShader.FindUniform( "uColorMode" );
		const GLint pointCameraLocation = pointShader.FindUniform( "uCameraPos" );
		const GLint pointDepthScaleLocation = pointShader.FindUniform( "uDepthScale" );
		const GLint pointSoftnessLocation = pointShader.FindUniform( "uSoftness" );
		const GLint pointColorLocation = pointShader.FindUniform( "PointColor" );
		const GLint tintSourceLocation = pointShader.FindUniform( "TintSource" );

		if( pointSizeLocation >= 0 )
			glUniform1f( pointSizeLocation, params.pointSize );
		if( pointColorModeLocation >= 0 )
			glUniform1i( pointColorModeLocation, params.pointColorMode );
		if( pointCameraLocation >= 0 )
			glUniform3f( pointCameraLocation, eye.x, eye.y, eye.z );
		if( pointDepthScaleLocation >= 0 )
			glUniform1f( pointDepthScaleLocation, params.pointDepthScale );
		if( pointSoftnessLocation >= 0 )
			glUniform1f( pointSoftnessLocation, params.pointSoftness );
		if( pointColorLocation >= 0 )
			glUniform4f( pointColorLocation, params.pointColor.r, params.pointColor.g, params.pointColor.b, 1.0f );
		if( tintSourceLocation >= 0 )
			glUniform1i( tintSourceLocation, params.tintSource ? 1 : 0 );

		glEnable( GL_PROGRAM_POINT_SIZE );
		glEnable( GL_BLEND );
		glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
		glDepthMask( GL_TRUE );
		glDisable( GL_CULL_FACE );

		for( size_t drawIndex = 0; drawIndex < scene.drawItems.size(); ++drawIndex )
		{
			const GltfDrawItem& item = scene.drawItems[ drawIndex ];
			if( item.mesh >= lookup.size() || item.primitive >= lookup[ item.mesh ].size() )
				continue;

			const int gpuIndex = lookup[ item.mesh ][ item.primitive ];
			if( gpuIndex < 0 )
				continue;

			const GltfGpuPrimitive& gpu = primitives[ static_cast< size_t >( gpuIndex ) ];

			glm::mat4 world = ( drawIndex < drawWorld.size() ? drawWorld[ drawIndex ] : item.transform ) * params.model;
			glm::mat4 itemMvp = projection * view * world;
			glm::mat3 itemNormal( glm::transpose( glm::inverse( glm::mat3( world ) ) ) );

			const uint32_t jointCountForDraw = ( drawIndex < paletteCount.size() ) ? paletteCount[ drawIndex ] : 0;
			const bool skinned = jointCountForDraw > 0;

			if( pointSkinnedLocation >= 0 )
				glUniform1i( pointSkinnedLocation, skinned ? 1 : 0 );

			if( skinned && pointJointsLocation >= 0 )
			{
				const GLsizei jointCount = std::min< GLsizei >( static_cast< GLsizei >( jointCountForDraw ), 96 );
				glUniformMatrix4fv( pointJointsLocation, jointCount, GL_FALSE,
				                    reinterpret_cast< const GLfloat* >( paletteFlat.data() + paletteOffset[ drawIndex ] ) );
			}

			if( pointModelLocation >= 0 )
				glUniformMatrix4fv( pointModelLocation, 1, GL_FALSE, glm::value_ptr( world ) );
			if( pointMvpLocation >= 0 )
				glUniformMatrix4fv( pointMvpLocation, 1, GL_FALSE, glm::value_ptr( itemMvp ) );
			if( pointNormalLocation >= 0 )
				glUniformMatrix3fv( pointNormalLocation, 1, GL_FALSE, glm::value_ptr( itemNormal ) );

			glBindVertexArray( gpu.vao );
			glDrawArrays( GL_POINTS, 0, gpu.vertexCount );
		}

		glBindVertexArray( 0 );
		glDisable( GL_PROGRAM_POINT_SIZE );
		glDisable( GL_BLEND );
	}
	else
	{
		ffglex::ScopedShaderBinding shaderBinding( meshShader.GetGLID() );

		const GLint modelLocation   = meshShader.FindUniform( "uModel" );
		const GLint mvpLocation     = meshShader.FindUniform( "uMVP" );
		const GLint normalLocation  = meshShader.FindUniform( "uNormalMatrix" );
		const GLint colorLocation   = meshShader.FindUniform( "uBaseColor" );
		const GLint emissiveLocation = meshShader.FindUniform( "uEmissive" );
		const GLint cameraLocation  = meshShader.FindUniform( "uCameraPos" );
		const GLint exposureLocation = meshShader.FindUniform( "uExposure" );
		const GLint hasTextureLocation = meshShader.FindUniform( "uHasTexture" );
		const GLint baseTextureLocation = meshShader.FindUniform( "uBaseColorTexture" );
		const GLint hasNormalLocation = meshShader.FindUniform( "uHasNormalMap" );
		const GLint normalScaleLocation = meshShader.FindUniform( "uNormalScale" );
		const GLint normalTextureLocation = meshShader.FindUniform( "uNormalTexture" );
		const GLint hasMetalRoughLocation = meshShader.FindUniform( "uHasMetalRough" );
		const GLint metalRoughTextureLocation = meshShader.FindUniform( "uMetalRoughTexture" );
		const GLint hasOcclusionLocation = meshShader.FindUniform( "uHasOcclusion" );
		const GLint occlusionTextureLocation = meshShader.FindUniform( "uOcclusionTexture" );
		const GLint occlusionStrengthLocation = meshShader.FindUniform( "uOcclusionStrength" );
		const GLint hasEmissiveMapLocation = meshShader.FindUniform( "uHasEmissiveMap" );
		const GLint emissiveTextureLocation = meshShader.FindUniform( "uEmissiveTexture" );
		const GLint metallicLocation = meshShader.FindUniform( "uMetallic" );
		const GLint roughnessLocation = meshShader.FindUniform( "uRoughness" );
		const GLint skinnedLocation = meshShader.FindUniform( "uSkinned" );
		const GLint jointsLocation = meshShader.FindUniform( "uJoints" );
		const GLint baseColorAlphaLocation = meshShader.FindUniform( "uBaseColorAlpha" );
		const GLint roughnessScaleLocation = meshShader.FindUniform( "uRoughnessScale" );
		const GLint metallicScaleLocation = meshShader.FindUniform( "uMetallicScale" );
		const GLint opacityLocation = meshShader.FindUniform( "uOpacity" );
		const GLint emissionBoostLocation = meshShader.FindUniform( "uEmissionBoost" );
		const GLint alphaCutoffLocation = meshShader.FindUniform( "uAlphaCutoff" );
		const GLint alphaModeLocation = meshShader.FindUniform( "uAlphaMode" );
		const GLint alphaMapLocation = meshShader.FindUniform( "uAlphaMap" );
		const GLint hasAlphaMapLocation = meshShader.FindUniform( "uHasAlphaMap" );
		const GLint envMapLocation = meshShader.FindUniform( "uEnvMap" );
		const GLint hasEnvLocation = meshShader.FindUniform( "uHasEnv" );
		const GLint envMaxLodLocation = meshShader.FindUniform( "uEnvMaxLod" );
		const GLint envIntensityLocation = meshShader.FindUniform( "uEnvIntensity" );
		const GLint envRotationLocation = meshShader.FindUniform( "uEnvRotation" );
		const GLint useProceduralLocation = meshShader.FindUniform( "uUseProcedural" );

		if( envMapLocation >= 0 )
			glUniform1i( envMapLocation, 6 );
		if( hasEnvLocation >= 0 )
			glUniform1i( hasEnvLocation, useFileEnv ? 1 : 0 );
		if( useProceduralLocation >= 0 )
			glUniform1i( useProceduralLocation, useProcedural ? 1 : 0 );
		if( envMaxLodLocation >= 0 )
			glUniform1f( envMaxLodLocation, environmentMaxLod );
		if( envIntensityLocation >= 0 )
			glUniform1f( envIntensityLocation, params.iblIntensity );
		if( envRotationLocation >= 0 )
			glUniform1f( envRotationLocation, glm::radians( params.environmentRotation ) );

		if( roughnessScaleLocation >= 0 )
			glUniform1f( roughnessScaleLocation, params.roughnessScale );
		if( metallicScaleLocation >= 0 )
			glUniform1f( metallicScaleLocation, params.metallicScale );
		if( opacityLocation >= 0 )
			glUniform1f( opacityLocation, params.opacity );
		if( emissionBoostLocation >= 0 )
			glUniform1f( emissionBoostLocation, params.emissionBoost );
		if( alphaCutoffLocation >= 0 )
			glUniform1f( alphaCutoffLocation, params.alphaCutoff );
		if( alphaModeLocation >= 0 )
			glUniform1i( alphaModeLocation, params.alphaMode );
		if( alphaMapLocation >= 0 )
			glUniform1i( alphaMapLocation, 7 );
		if( hasAlphaMapLocation >= 0 )
			glUniform1i( hasAlphaMapLocation, alphaMapReady ? 1 : 0 );
		if( baseColorAlphaLocation >= 0 )
			glUniform1f( baseColorAlphaLocation, 1.0f );

		if( alphaMapReady )
		{
			glActiveTexture( GL_TEXTURE7 );
			glBindTexture( GL_TEXTURE_2D, alphaMapTexture );
		}

		const bool blended = params.alphaMode == 2;
		if( blended )
		{
			glEnable( GL_BLEND );
			glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
			// Depth write stays on: with a single closed mesh this avoids seeing
			// through internal surfaces and keeps the fade clean.
			glDepthMask( GL_TRUE );
		}
		else
		{
			glDisable( GL_BLEND );
			glDepthMask( GL_TRUE );
		}

		if( environmentReady )
		{
			glActiveTexture( GL_TEXTURE6 );
			glBindTexture( GL_TEXTURE_2D, environmentTexture );
		}

		if( baseTextureLocation >= 0 )
			glUniform1i( baseTextureLocation, 1 ); // texture unit 1; unit 0 is used by the composite pass
		if( normalTextureLocation >= 0 )
			glUniform1i( normalTextureLocation, 2 ); // texture unit 2: tangent-space normal maps
		if( metalRoughTextureLocation >= 0 )
			glUniform1i( metalRoughTextureLocation, 3 );
		if( occlusionTextureLocation >= 0 )
			glUniform1i( occlusionTextureLocation, 4 );
		if( emissiveTextureLocation >= 0 )
			glUniform1i( emissiveTextureLocation, 5 );

		if( mvpLocation >= 0 )
			glUniformMatrix4fv( mvpLocation, 1, GL_FALSE, glm::value_ptr( mvp ) );
		if( normalLocation >= 0 )
			glUniformMatrix3fv( normalLocation, 1, GL_FALSE, glm::value_ptr( normalMatrix ) );
		if( cameraLocation >= 0 )
			glUniform3f( cameraLocation, eye.x, eye.y, eye.z );
		if( colorLocation >= 0 )
			glUniform3f( colorLocation, 0.8f, 0.8f, 0.85f );
		if( emissiveLocation >= 0 )
			glUniform3f( emissiveLocation, 0.0f, 0.0f, 0.0f );
		if( exposureLocation >= 0 )
			glUniform1f( exposureLocation, params.exposure );

		for( size_t drawIndex = 0; drawIndex < scene.drawItems.size(); ++drawIndex )
		{
			const GltfDrawItem& item = scene.drawItems[ drawIndex ];
			if( item.mesh >= lookup.size() || item.primitive >= lookup[ item.mesh ].size() )
				continue;

			const int gpuIndex = lookup[ item.mesh ][ item.primitive ];
			if( gpuIndex < 0 )
				continue;

			const GltfGpuPrimitive& gpu = primitives[ static_cast< size_t >( gpuIndex ) ];

			glm::mat4 world = ( drawIndex < drawWorld.size() ? drawWorld[ drawIndex ] : item.transform ) * params.model;
			glm::mat4 itemMvp = projection * view * world;
			glm::mat3 itemNormal( glm::transpose( glm::inverse( glm::mat3( world ) ) ) );

			const uint32_t jointCountForDraw = ( drawIndex < paletteCount.size() ) ? paletteCount[ drawIndex ] : 0;
			const bool skinned               = jointCountForDraw > 0;

			if( skinnedLocation >= 0 )
				glUniform1i( skinnedLocation, skinned ? 1 : 0 );

			if( skinned && jointsLocation >= 0 )
			{
				const GLsizei jointCount = std::min< GLsizei >( static_cast< GLsizei >( jointCountForDraw ), 96 );
				glUniformMatrix4fv( jointsLocation, jointCount, GL_FALSE,
				                    reinterpret_cast< const GLfloat* >( paletteFlat.data() + paletteOffset[ drawIndex ] ) );
			}

			if( modelLocation >= 0 )
				glUniformMatrix4fv( modelLocation, 1, GL_FALSE, glm::value_ptr( world ) );
			if( mvpLocation >= 0 )
				glUniformMatrix4fv( mvpLocation, 1, GL_FALSE, glm::value_ptr( itemMvp ) );
			if( normalLocation >= 0 )
				glUniformMatrix3fv( normalLocation, 1, GL_FALSE, glm::value_ptr( itemNormal ) );

			bool doubleSided = false;
			GLuint textureId  = 0;
			GLuint normalTextureId = 0;
			GLuint metalRoughTextureId = 0;
			GLuint occlusionTextureId = 0;
			GLuint emissiveTextureId = 0;
			float normalScale = 1.0f;
			float metallicFactor = 1.0f;
			float roughnessFactor = 1.0f;
			float occlusionStrength = 1.0f;
			glm::vec3 emissiveFactor( 0.0f );
			int wrapS         = 0;
			int wrapT         = 0;

			if( gpu.material >= 0 && gpu.material < static_cast< int32_t >( scene.materials.size() ) )
			{
				const GltfMaterial& material = scene.materials[ static_cast< size_t >( gpu.material ) ];
				if( colorLocation >= 0 )
					glUniform3f( colorLocation, material.baseColor.r, material.baseColor.g, material.baseColor.b );
				if( baseColorAlphaLocation >= 0 )
					glUniform1f( baseColorAlphaLocation, material.baseColor.a );
				if( emissiveLocation >= 0 )
					glUniform3f( emissiveLocation, material.emissive.r, material.emissive.g, material.emissive.b );

				doubleSided = material.doubleSided;

				if( material.baseColorImage >= 0 && material.baseColorImage < static_cast< int32_t >( textures.size() ) )
					textureId = textures[ static_cast< size_t >( material.baseColorImage ) ].id;

				if( material.normalImage >= 0 && material.normalImage < static_cast< int32_t >( textures.size() ) )
					normalTextureId = textures[ static_cast< size_t >( material.normalImage ) ].id;

				if( material.metallicRoughnessImage >= 0 && material.metallicRoughnessImage < static_cast< int32_t >( textures.size() ) )
					metalRoughTextureId = textures[ static_cast< size_t >( material.metallicRoughnessImage ) ].id;

				if( material.occlusionImage >= 0 && material.occlusionImage < static_cast< int32_t >( textures.size() ) )
					occlusionTextureId = textures[ static_cast< size_t >( material.occlusionImage ) ].id;

				if( material.emissiveImage >= 0 && material.emissiveImage < static_cast< int32_t >( textures.size() ) )
					emissiveTextureId = textures[ static_cast< size_t >( material.emissiveImage ) ].id;

				normalScale       = material.normalScale;
				metallicFactor    = material.metallic;
				roughnessFactor   = material.roughness;
				occlusionStrength = material.occlusionStrength;
				emissiveFactor    = material.emissive;

				wrapS = material.wrapS;
				wrapT = material.wrapT;
			}

			if( hasTextureLocation >= 0 )
				glUniform1i( hasTextureLocation, textureId != 0 ? 1 : 0 );
			if( hasNormalLocation >= 0 )
				glUniform1i( hasNormalLocation, normalTextureId != 0 ? 1 : 0 );
			if( hasMetalRoughLocation >= 0 )
				glUniform1i( hasMetalRoughLocation, metalRoughTextureId != 0 ? 1 : 0 );
			if( hasOcclusionLocation >= 0 )
				glUniform1i( hasOcclusionLocation, occlusionTextureId != 0 ? 1 : 0 );
			if( hasEmissiveMapLocation >= 0 )
				glUniform1i( hasEmissiveMapLocation, emissiveTextureId != 0 ? 1 : 0 );

			if( normalScaleLocation >= 0 )
				glUniform1f( normalScaleLocation, normalScale * params.normalStrength );
			if( metallicLocation >= 0 )
				glUniform1f( metallicLocation, metallicFactor );
			if( roughnessLocation >= 0 )
				glUniform1f( roughnessLocation, roughnessFactor );
			if( occlusionStrengthLocation >= 0 )
				glUniform1f( occlusionStrengthLocation, occlusionStrength );
			if( emissiveLocation >= 0 )
				glUniform3f( emissiveLocation, emissiveFactor.r, emissiveFactor.g, emissiveFactor.b );

			if( normalTextureId != 0 )
			{
				glActiveTexture( GL_TEXTURE2 );
				glBindTexture( GL_TEXTURE_2D, normalTextureId );
			}
			if( metalRoughTextureId != 0 )
			{
				glActiveTexture( GL_TEXTURE3 );
				glBindTexture( GL_TEXTURE_2D, metalRoughTextureId );
			}
			if( occlusionTextureId != 0 )
			{
				glActiveTexture( GL_TEXTURE4 );
				glBindTexture( GL_TEXTURE_2D, occlusionTextureId );
			}
			if( emissiveTextureId != 0 )
			{
				glActiveTexture( GL_TEXTURE5 );
				glBindTexture( GL_TEXTURE_2D, emissiveTextureId );
			}

			if( textureId != 0 )
			{
				glActiveTexture( GL_TEXTURE1 );
				glBindTexture( GL_TEXTURE_2D, textureId );

				auto wrapToGL = []( int wrap ) -> GLint
				{
					switch( wrap )
					{
					case 1:
						return GL_CLAMP_TO_EDGE;
					case 2:
						return GL_MIRRORED_REPEAT;
					default:
						return GL_REPEAT;
					}
				};

				glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapToGL( wrapS ) );
				glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapToGL( wrapT ) );
			}

			if( doubleSided )
				glDisable( GL_CULL_FACE );
			else
				glEnable( GL_CULL_FACE );

			glBindVertexArray( gpu.vao );
			glDrawElements( GL_TRIANGLES, gpu.indexCount, GL_UNSIGNED_INT, nullptr );
		}

		glBindVertexArray( 0 );
		glDisable( GL_BLEND );
		glDepthMask( GL_TRUE );
		for( int unit = 7; unit >= 1; --unit )
		{
			glActiveTexture( GL_TEXTURE0 + unit );
			glBindTexture( GL_TEXTURE_2D, 0 );
		}
		glActiveTexture( GL_TEXTURE0 );
	}

	// --- composite to the host framebuffer ---
	glBindFramebuffer( GL_FRAMEBUFFER, pGL != nullptr ? pGL->HostFBO : static_cast< GLuint >( previousFramebuffer ) );
	glViewport( previousViewport[ 0 ], previousViewport[ 1 ], previousViewport[ 2 ], previousViewport[ 3 ] );
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_CULL_FACE );
	glDisable( GL_BLEND );

	{
		ffglex::ScopedShaderBinding shaderBinding( compositeShader.GetGLID() );
		ffglex::ScopedSamplerActivation activateSampler( 0 );

		const GLint textureLocation = compositeShader.FindUniform( "uTexture" );
		const GLint maxUVLocation = compositeShader.FindUniform( "uMaxUV" );
		const GLint alphaLocation = compositeShader.FindUniform( "uAlpha" );

		if( textureLocation >= 0 )
			glUniform1i( textureLocation, 0 );

		// Effect mode: draw the host input first, then composite the model on top.
		if( params.inputTexture != 0 && params.showInput )
		{
			glDisable( GL_BLEND );
			if( maxUVLocation >= 0 )
				glUniform2f( maxUVLocation, params.inputMaxUV.x, params.inputMaxUV.y );
			if( alphaLocation >= 0 )
				glUniform1f( alphaLocation, params.inputOpacity );

			glActiveTexture( GL_TEXTURE0 );
			glBindTexture( GL_TEXTURE_2D, params.inputTexture );
			quad.Draw();
			glBindTexture( GL_TEXTURE_2D, 0 );

			glEnable( GL_BLEND );
			glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );

			if( maxUVLocation >= 0 )
				glUniform2f( maxUVLocation, 1.0f, 1.0f );
			if( alphaLocation >= 0 )
				glUniform1f( alphaLocation, 1.0f );

			glBindTexture( GL_TEXTURE_2D, framebuffer.GetTextureInfo().Handle );
			quad.Draw();
			glBindTexture( GL_TEXTURE_2D, 0 );
			glDisable( GL_BLEND );
		}
		else
		{
			if( maxUVLocation >= 0 )
				glUniform2f( maxUVLocation, 1.0f, 1.0f );
			if( alphaLocation >= 0 )
				glUniform1f( alphaLocation, 1.0f );

			glActiveTexture( GL_TEXTURE0 );
			glBindTexture( GL_TEXTURE_2D, framebuffer.GetTextureInfo().Handle );
			quad.Draw();
			glBindTexture( GL_TEXTURE_2D, 0 );
		}
	}

	// --- restore host state ---
	glBindFramebuffer( GL_FRAMEBUFFER, static_cast< GLuint >( previousFramebuffer ) );
	glViewport( previousViewport[ 0 ], previousViewport[ 1 ], previousViewport[ 2 ], previousViewport[ 3 ] );
	glDepthMask( depthMaskWasEnabled );

	if( depthWasEnabled )
		glEnable( GL_DEPTH_TEST );
	else
		glDisable( GL_DEPTH_TEST );

	if( cullWasEnabled )
		glEnable( GL_CULL_FACE );
	else
		glDisable( GL_CULL_FACE );

	if( blendWasEnabled )
		glEnable( GL_BLEND );
	else
		glDisable( GL_BLEND );

	if( scissorWasEnabled )
		glEnable( GL_SCISSOR_TEST );
	else
		glDisable( GL_SCISSOR_TEST );
}
