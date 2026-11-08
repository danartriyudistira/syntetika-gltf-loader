// GltfModel.cpp - tinygltf -> CPU scene structures (Milestone 2).
//
// Everything here is CPU only. Parsing happens once per path change, never in
// the render loop. Milestone 3 consumes GltfScene and uploads the primitives.
#include "GltfModel.h"

#include <tiny_gltf.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cstring>
#include <sstream>

namespace
{
constexpr int kMaxNodeDepth = 256;

int MapWrapMode( int wrap )
{
	switch( wrap )
	{
	case 33071: // GL_CLAMP_TO_EDGE
		return 1;
	case 33648: // GL_MIRRORED_REPEAT
		return 2;
	default:
		return 0; // GL_REPEAT
	}
}

GltfImage ConvertImage( const tinygltf::Image& image, int downsample )
{
	GltfImage out;

	if( image.width <= 0 || image.height <= 0 || image.image.empty() )
		return out;

	const size_t pixelCount = static_cast< size_t >( image.width ) * static_cast< size_t >( image.height );
	const int components    = image.component;
	if( components < 1 || components > 4 )
		return out;

	out.width  = image.width;
	out.height = image.height;
	out.rgba.resize( pixelCount * 4 );

	const unsigned char* source = image.image.data();
	for( size_t i = 0; i < pixelCount; ++i )
	{
		unsigned char r = 255;
		unsigned char g = 255;
		unsigned char b = 255;
		unsigned char a = 255;

		switch( components )
		{
		case 1:
			r = g = b = source[ i ];
			break;
		case 2:
			r = g = b = source[ i * 2 + 0 ];
			a         = source[ i * 2 + 1 ];
			break;
		case 3:
			r = source[ i * 3 + 0 ];
			g = source[ i * 3 + 1 ];
			b = source[ i * 3 + 2 ];
			break;
		case 4:
		default:
			r = source[ i * 4 + 0 ];
			g = source[ i * 4 + 1 ];
			b = source[ i * 4 + 2 ];
			a = source[ i * 4 + 3 ];
			break;
		}

		out.rgba[ i * 4 + 0 ] = r;
		out.rgba[ i * 4 + 1 ] = g;
		out.rgba[ i * 4 + 2 ] = b;
		out.rgba[ i * 4 + 3 ] = a;
	}

	out.valid = true;

	if( downsample > 0 )
	{
		const int factor = 1 << downsample;
		if( factor > 1 && out.width > factor && out.height > factor )
		{
			GltfImage scaled;
			scaled.width  = out.width / factor;
			scaled.height = out.height / factor;
			scaled.rgba.resize( static_cast< size_t >( scaled.width ) * static_cast< size_t >( scaled.height ) * 4 );

			for( int y = 0; y < scaled.height; ++y )
			{
				for( int x = 0; x < scaled.width; ++x )
				{
					unsigned int sum[ 4 ] = { 0u, 0u, 0u, 0u };
					for( int sy = 0; sy < factor; ++sy )
					{
						const size_t sourceRow = static_cast< size_t >( y * factor + sy ) * static_cast< size_t >( out.width );
						for( int sx = 0; sx < factor; ++sx )
						{
							const size_t index = ( sourceRow + static_cast< size_t >( x * factor + sx ) ) * 4;
							sum[ 0 ] += out.rgba[ index + 0 ];
							sum[ 1 ] += out.rgba[ index + 1 ];
							sum[ 2 ] += out.rgba[ index + 2 ];
							sum[ 3 ] += out.rgba[ index + 3 ];
						}
					}

					const unsigned int samples      = static_cast< unsigned int >( factor * factor );
					const size_t destination        = ( static_cast< size_t >( y ) * static_cast< size_t >( scaled.width ) + static_cast< size_t >( x ) ) * 4;
					scaled.rgba[ destination + 0 ]  = static_cast< uint8_t >( sum[ 0 ] / samples );
					scaled.rgba[ destination + 1 ]  = static_cast< uint8_t >( sum[ 1 ] / samples );
					scaled.rgba[ destination + 2 ]  = static_cast< uint8_t >( sum[ 2 ] / samples );
					scaled.rgba[ destination + 3 ]  = static_cast< uint8_t >( sum[ 3 ] / samples );
				}
			}

			scaled.valid = true;
			return scaled;
		}
	}

	return out;
}

size_t ComponentByteSize( int componentType )
{
	switch( componentType )
	{
	case TINYGLTF_COMPONENT_TYPE_BYTE:
	case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
		return 1;
	case TINYGLTF_COMPONENT_TYPE_SHORT:
	case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
		return 2;
	case TINYGLTF_COMPONENT_TYPE_INT:
	case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
	case TINYGLTF_COMPONENT_TYPE_FLOAT:
		return 4;
	case TINYGLTF_COMPONENT_TYPE_DOUBLE:
		return 8;
	default:
		return 0;
	}
}

int TypeComponentCount( int type )
{
	switch( type )
	{
	case TINYGLTF_TYPE_SCALAR:
		return 1;
	case TINYGLTF_TYPE_VEC2:
		return 2;
	case TINYGLTF_TYPE_VEC3:
		return 3;
	case TINYGLTF_TYPE_VEC4:
	case TINYGLTF_TYPE_MAT2:
		return 4;
	case TINYGLTF_TYPE_MAT3:
		return 9;
	case TINYGLTF_TYPE_MAT4:
		return 16;
	default:
		return 0;
	}
}

struct AccessorView
{
	const unsigned char* data{ nullptr };
	size_t stride{ 0 };
	size_t count{ 0 };
	int componentType{ 0 };
	int components{ 0 };
	bool normalized{ false };
};

bool MakeAccessorView( const tinygltf::Model& model, int accessorIndex, AccessorView& view, std::string& error )
{
	if( accessorIndex < 0 || accessorIndex >= static_cast< int >( model.accessors.size() ) )
	{
		error = "invalid accessor index";
		return false;
	}

	const tinygltf::Accessor& accessor = model.accessors[ accessorIndex ];

	if( accessor.bufferView < 0 || accessor.bufferView >= static_cast< int >( model.bufferViews.size() ) )
	{
		error = "accessor without buffer view";
		return false;
	}

	const tinygltf::BufferView& bufferView = model.bufferViews[ accessor.bufferView ];
	if( bufferView.buffer < 0 || bufferView.buffer >= static_cast< int >( model.buffers.size() ) )
	{
		error = "buffer view without buffer";
		return false;
	}

	const tinygltf::Buffer& buffer = model.buffers[ bufferView.buffer ];

	const size_t componentSize = ComponentByteSize( accessor.componentType );
	const int components        = TypeComponentCount( accessor.type );
	if( componentSize == 0 || components == 0 || accessor.count == 0 )
	{
		error = "unsupported accessor layout";
		return false;
	}

	const int stride = accessor.ByteStride( bufferView );
	if( stride <= 0 )
	{
		error = "invalid buffer stride";
		return false;
	}

	const size_t offset = bufferView.byteOffset + accessor.byteOffset;
	const size_t span   = ( accessor.count - 1 ) * static_cast< size_t >( stride ) + componentSize * static_cast< size_t >( components );
	if( offset + span > buffer.data.size() )
	{
		error = "accessor reads outside buffer";
		return false;
	}

	view.data          = buffer.data.data() + offset;
	view.stride        = static_cast< size_t >( stride );
	view.count         = accessor.count;
	view.componentType = accessor.componentType;
	view.components    = components;
	view.normalized    = accessor.normalized;

	return true;
}

float ReadComponent( const unsigned char* pointer, int componentType, bool normalized )
{
	switch( componentType )
	{
	case TINYGLTF_COMPONENT_TYPE_BYTE:
	{
		int8_t v;
		std::memcpy( &v, pointer, sizeof( v ) );
		const float f = static_cast< float >( v );
		return normalized ? std::max( f / 127.0f, -1.0f ) : f;
	}
	case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
	{
		uint8_t v;
		std::memcpy( &v, pointer, sizeof( v ) );
		return normalized ? static_cast< float >( v ) / 255.0f : static_cast< float >( v );
	}
	case TINYGLTF_COMPONENT_TYPE_SHORT:
	{
		int16_t v;
		std::memcpy( &v, pointer, sizeof( v ) );
		const float f = static_cast< float >( v );
		return normalized ? std::max( f / 32767.0f, -1.0f ) : f;
	}
	case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
	{
		uint16_t v;
		std::memcpy( &v, pointer, sizeof( v ) );
		return normalized ? static_cast< float >( v ) / 65535.0f : static_cast< float >( v );
	}
	case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
	{
		uint32_t v;
		std::memcpy( &v, pointer, sizeof( v ) );
		return static_cast< float >( v );
	}
	case TINYGLTF_COMPONENT_TYPE_FLOAT:
	default:
	{
		float v = 0.0f;
		std::memcpy( &v, pointer, sizeof( v ) );
		return v;
	}
	}
}

bool ReadFloatAccessor( const tinygltf::Model& model, int accessorIndex, std::vector< float >& out, std::string& error )
{
	AccessorView view;
	if( !MakeAccessorView( model, accessorIndex, view, error ) )
		return false;

	out.resize( view.count * static_cast< size_t >( view.components ) );

	const size_t componentSize = ComponentByteSize( view.componentType );
	for( size_t i = 0; i < view.count; ++i )
	{
		const unsigned char* element = view.data + i * view.stride;
		for( int c = 0; c < view.components; ++c )
		{
			out[ i * static_cast< size_t >( view.components ) + static_cast< size_t >( c ) ] =
				ReadComponent( element + static_cast< size_t >( c ) * componentSize, view.componentType, view.normalized );
		}
	}

	return true;
}

bool ReadIndexAccessor( const tinygltf::Model& model, int accessorIndex, std::vector< uint32_t >& out, std::string& error )
{
	AccessorView view;
	if( !MakeAccessorView( model, accessorIndex, view, error ) )
		return false;

	if( view.components != 1 )
	{
		error = "index accessor is not scalar";
		return false;
	}

	out.resize( view.count );
	const size_t componentSize = ComponentByteSize( view.componentType );
	for( size_t i = 0; i < view.count; ++i )
	{
		const unsigned char* element = view.data + i * view.stride;
		float value                  = 0.0f;

		switch( view.componentType )
		{
		case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
		{
			uint8_t v;
			std::memcpy( &v, element, sizeof( v ) );
			value = static_cast< float >( v );
			break;
		}
		case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
		{
			uint16_t v;
			std::memcpy( &v, element, sizeof( v ) );
			value = static_cast< float >( v );
			break;
		}
		case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
		default:
		{
			uint32_t v;
			std::memcpy( &v, element, sizeof( v ) );
			value = static_cast< float >( v );
			break;
		}
		}

		out[ i ] = static_cast< uint32_t >( value + 0.5f );
	}

	return true;
}

// Converts TRIANGLE_STRIP / TRIANGLE_FAN into a plain triangle list.
std::vector< uint32_t > ToTriangleList( int mode, const std::vector< uint32_t >& input )
{
	std::vector< uint32_t > out;

	if( mode == TINYGLTF_MODE_TRIANGLES )
	{
		out = input;
		return out;
	}

	if( mode == TINYGLTF_MODE_TRIANGLE_STRIP )
	{
		for( size_t i = 0; i + 2 < input.size(); ++i )
		{
			if( i % 2 == 0 )
			{
				out.push_back( input[ i ] );
				out.push_back( input[ i + 1 ] );
				out.push_back( input[ i + 2 ] );
			}
			else
			{
				out.push_back( input[ i + 1 ] );
				out.push_back( input[ i ] );
				out.push_back( input[ i + 2 ] );
			}
		}
		return out;
	}

	if( mode == TINYGLTF_MODE_TRIANGLE_FAN )
	{
		for( size_t i = 1; i + 1 < input.size(); ++i )
		{
			out.push_back( input[ 0 ] );
			out.push_back( input[ i ] );
			out.push_back( input[ i + 1 ] );
		}
		return out;
	}

	return out;
}

void ComputeVertexNormals( GltfPrimitive& primitive )
{
	for( GltfVertex& vertex : primitive.vertices )
		vertex.normal = glm::vec3( 0.0f );

	for( size_t i = 0; i + 2 < primitive.indices.size(); i += 3 )
	{
		const uint32_t ia = primitive.indices[ i + 0 ];
		const uint32_t ib = primitive.indices[ i + 1 ];
		const uint32_t ic = primitive.indices[ i + 2 ];

		const glm::vec3 a = primitive.vertices[ ia ].position;
		const glm::vec3 b = primitive.vertices[ ib ].position;
		const glm::vec3 c = primitive.vertices[ ic ].position;

		const glm::vec3 faceNormal = glm::cross( b - a, c - a );
		if( glm::dot( faceNormal, faceNormal ) <= 0.0f )
			continue;

		primitive.vertices[ ia ].normal += faceNormal;
		primitive.vertices[ ib ].normal += faceNormal;
		primitive.vertices[ ic ].normal += faceNormal;
	}

	for( GltfVertex& vertex : primitive.vertices )
	{
		const float length = glm::length( vertex.normal );
		vertex.normal     = length > 0.0f ? vertex.normal / length : glm::vec3( 0.0f, 0.0f, 1.0f );
	}
}

void ComputeTangents( GltfPrimitive& primitive )
{
	const size_t count = primitive.vertices.size();
	if( count == 0 )
		return;

	std::vector< glm::vec3 > tangentSum( count, glm::vec3( 0.0f ) );
	std::vector< glm::vec3 > bitangentSum( count, glm::vec3( 0.0f ) );

	for( size_t i = 0; i + 2 < primitive.indices.size(); i += 3 )
	{
		const uint32_t ia = primitive.indices[ i + 0 ];
		const uint32_t ib = primitive.indices[ i + 1 ];
		const uint32_t ic = primitive.indices[ i + 2 ];

		const GltfVertex& a = primitive.vertices[ ia ];
		const GltfVertex& b = primitive.vertices[ ib ];
		const GltfVertex& c = primitive.vertices[ ic ];

		const glm::vec3 edge1 = b.position - a.position;
		const glm::vec3 edge2 = c.position - a.position;
		const glm::vec2 d1    = b.uv - a.uv;
		const glm::vec2 d2    = c.uv - a.uv;

		const float determinant = d1.x * d2.y - d2.x * d1.y;
		if( std::fabs( determinant ) < 1e-8f )
			continue;

		const float r = 1.0f / determinant;

		const glm::vec3 tangent   = ( edge1 * d2.y - edge2 * d1.y ) * r;
		const glm::vec3 bitangent = ( edge2 * d1.x - edge1 * d2.x ) * r;

		tangentSum[ ia ] += tangent;
		tangentSum[ ib ] += tangent;
		tangentSum[ ic ] += tangent;

		bitangentSum[ ia ] += bitangent;
		bitangentSum[ ib ] += bitangent;
		bitangentSum[ ic ] += bitangent;
	}

	for( size_t i = 0; i < count; ++i )
	{
		glm::vec3 normal = primitive.vertices[ i ].normal;
		normal           = glm::dot( normal, normal ) > 0.0f ? glm::normalize( normal ) : glm::vec3( 0.0f, 0.0f, 1.0f );

		glm::vec3 tangent = tangentSum[ i ];
		if( glm::dot( tangent, tangent ) > 1e-10f )
		{
			tangent -= normal * glm::dot( normal, tangent );
		}

		if( glm::dot( tangent, tangent ) > 1e-10f )
		{
			tangent = glm::normalize( tangent );
			const float handedness = glm::dot( glm::cross( normal, tangent ), bitangentSum[ i ] ) < 0.0f ? -1.0f : 1.0f;
			primitive.vertices[ i ].tangent = glm::vec4( tangent, handedness );
		}
		else
		{
			// Degenerate UVs: build any orthonormal frame around the normal.
			const glm::vec3 up = std::fabs( normal.y ) < 0.99f ? glm::vec3( 0.0f, 1.0f, 0.0f ) : glm::vec3( 1.0f, 0.0f, 0.0f );
			primitive.vertices[ i ].tangent = glm::vec4( glm::normalize( glm::cross( up, normal ) ), 1.0f );
		}
	}
}

bool HasUsableTangents( const GltfPrimitive& primitive )
{
	for( const GltfVertex& vertex : primitive.vertices )
		if( glm::dot( glm::vec3( vertex.tangent ), glm::vec3( vertex.tangent ) ) <= 1e-10f )
			return false;
	return !primitive.vertices.empty();
}

GltfNode MakeNode( const tinygltf::Node& node )
{
	GltfNode out;
	out.name = node.name;

	if( node.matrix.size() == 16 )
	{
		out.hasMatrix = true;
		for( int column = 0; column < 4; ++column )
			for( int row = 0; row < 4; ++row )
				out.matrix[ column ][ row ] = static_cast< float >( node.matrix[ static_cast< size_t >( column * 4 + row ) ] );
	}

	out.translation = glm::vec3(
		static_cast< float >( node.translation.size() > 0 ? node.translation[ 0 ] : 0.0 ),
		static_cast< float >( node.translation.size() > 1 ? node.translation[ 1 ] : 0.0 ),
		static_cast< float >( node.translation.size() > 2 ? node.translation[ 2 ] : 0.0 ) );

	out.rotation = glm::quat(
		static_cast< float >( node.rotation.size() > 3 ? node.rotation[ 3 ] : 1.0 ),
		static_cast< float >( node.rotation.size() > 0 ? node.rotation[ 0 ] : 0.0 ),
		static_cast< float >( node.rotation.size() > 1 ? node.rotation[ 1 ] : 0.0 ),
		static_cast< float >( node.rotation.size() > 2 ? node.rotation[ 2 ] : 0.0 ) );

	out.scale = glm::vec3(
		static_cast< float >( node.scale.size() > 0 ? node.scale[ 0 ] : 1.0 ),
		static_cast< float >( node.scale.size() > 1 ? node.scale[ 1 ] : 1.0 ),
		static_cast< float >( node.scale.size() > 2 ? node.scale[ 2 ] : 1.0 ) );

	return out;
}

glm::mat4 NodeLocalMatrix( const tinygltf::Node& node )
{
	if( node.matrix.size() == 16 )
	{
		glm::mat4 matrix( 1.0f );
		for( int column = 0; column < 4; ++column )
			for( int row = 0; row < 4; ++row )
				matrix[ column ][ row ] = static_cast< float >( node.matrix[ static_cast< size_t >( column * 4 + row ) ] );
		return matrix;
	}

	const glm::vec3 translation( static_cast< float >( node.translation.size() > 0 ? node.translation[ 0 ] : 0.0 ),
	                             static_cast< float >( node.translation.size() > 1 ? node.translation[ 1 ] : 0.0 ),
	                             static_cast< float >( node.translation.size() > 2 ? node.translation[ 2 ] : 0.0 ) );

	const glm::quat rotation(
		static_cast< float >( node.rotation.size() > 3 ? node.rotation[ 3 ] : 1.0 ),
		static_cast< float >( node.rotation.size() > 0 ? node.rotation[ 0 ] : 0.0 ),
		static_cast< float >( node.rotation.size() > 1 ? node.rotation[ 1 ] : 0.0 ),
		static_cast< float >( node.rotation.size() > 2 ? node.rotation[ 2 ] : 0.0 ) );

	const glm::vec3 scale( static_cast< float >( node.scale.size() > 0 ? node.scale[ 0 ] : 1.0 ),
	                       static_cast< float >( node.scale.size() > 1 ? node.scale[ 1 ] : 1.0 ),
	                       static_cast< float >( node.scale.size() > 2 ? node.scale[ 2 ] : 1.0 ) );

	return glm::translate( glm::mat4( 1.0f ), translation ) * glm::mat4_cast( rotation ) * glm::scale( glm::mat4( 1.0f ), scale );
}

void ExtendBounds( GltfScene& scene, const glm::vec3& point )
{
	if( !scene.hasBounds )
	{
		scene.boundsMin = point;
		scene.boundsMax = point;
		scene.hasBounds = true;
		return;
	}

	scene.boundsMin = glm::min( scene.boundsMin, point );
	scene.boundsMax = glm::max( scene.boundsMax, point );
}

void TraverseNode( const tinygltf::Model& model, int nodeIndex, const glm::mat4& parentTransform, GltfScene& scene, int depth )
{
	if( depth > kMaxNodeDepth || nodeIndex < 0 || nodeIndex >= static_cast< int >( model.nodes.size() ) )
		return;

	const tinygltf::Node& node = model.nodes[ nodeIndex ];
	const glm::mat4 world      = parentTransform * NodeLocalMatrix( node );

	if( node.mesh >= 0 && node.mesh < static_cast< int >( model.meshes.size() ) )
	{
		const GltfMesh& mesh = scene.meshes[ static_cast< size_t >( node.mesh ) ];
		for( uint32_t primitiveIndex = 0; primitiveIndex < mesh.primitives.size(); ++primitiveIndex )
		{
			GltfDrawItem item;
			item.mesh      = static_cast< uint32_t >( node.mesh );
			item.primitive = primitiveIndex;
			item.node      = nodeIndex;
			item.skin      = ( node.skin >= 0 && node.skin < static_cast< int >( model.skins.size() ) ) ? node.skin : -1;
			item.transform = world;
			scene.drawItems.push_back( item );

			for( const GltfVertex& vertex : mesh.primitives[ primitiveIndex ].vertices )
				ExtendBounds( scene, glm::vec3( world * glm::vec4( vertex.position, 1.0f ) ) );
		}
	}

	for( int child : node.children )
		TraverseNode( model, child, world, scene, depth + 1 );
}

bool BuildMesh( const tinygltf::Model& model, const tinygltf::Mesh& mesh, GltfMesh& outMesh, std::string& error )
{
	outMesh.name = mesh.name;

	for( const tinygltf::Primitive& primitive : mesh.primitives )
	{
		const int mode = primitive.mode < 0 ? TINYGLTF_MODE_TRIANGLES : primitive.mode;
		if( mode != TINYGLTF_MODE_TRIANGLES && mode != TINYGLTF_MODE_TRIANGLE_STRIP && mode != TINYGLTF_MODE_TRIANGLE_FAN )
			continue;

		const auto positionIt = primitive.attributes.find( "POSITION" );
		if( positionIt == primitive.attributes.end() )
			continue;

		std::vector< float > positions;
		if( !ReadFloatAccessor( model, positionIt->second, positions, error ) || positions.size() < 3 )
			continue;

		GltfPrimitive outPrimitive;
		outPrimitive.material = ( primitive.material >= 0 && primitive.material < static_cast< int >( model.materials.size() ) ) ? primitive.material : -1;

		const size_t vertexCount = positions.size() / 3;
		outPrimitive.vertices.resize( vertexCount );
		for( size_t i = 0; i < vertexCount; ++i )
			outPrimitive.vertices[ i ].position = glm::vec3( positions[ i * 3 + 0 ], positions[ i * 3 + 1 ], positions[ i * 3 + 2 ] );

		const auto normalIt = primitive.attributes.find( "NORMAL" );
		if( normalIt != primitive.attributes.end() )
		{
			std::vector< float > normals;
			if( ReadFloatAccessor( model, normalIt->second, normals, error ) && normals.size() >= vertexCount * 3 )
			{
				for( size_t i = 0; i < vertexCount; ++i )
					outPrimitive.vertices[ i ].normal = glm::vec3( normals[ i * 3 + 0 ], normals[ i * 3 + 1 ], normals[ i * 3 + 2 ] );
			}
		}

		const auto uvIt = primitive.attributes.find( "TEXCOORD_0" );
		if( uvIt != primitive.attributes.end() )
		{
			std::vector< float > uvs;
			if( ReadFloatAccessor( model, uvIt->second, uvs, error ) && uvs.size() >= vertexCount * 2 )
			{
				for( size_t i = 0; i < vertexCount; ++i )
					outPrimitive.vertices[ i ].uv = glm::vec2( uvs[ i * 2 + 0 ], uvs[ i * 2 + 1 ] );
			}
		}

		const auto tangentIt = primitive.attributes.find( "TANGENT" );
		if( tangentIt != primitive.attributes.end() )
		{
			const tinygltf::Accessor& tangentAccessor = model.accessors[ static_cast< size_t >( tangentIt->second ) ];
			const int tangentComponents                 = TypeComponentCount( tangentAccessor.type );
			if( tangentComponents >= 3 )
			{
				std::vector< float > tangents;
				if( ReadFloatAccessor( model, tangentIt->second, tangents, error )
				    && tangents.size() >= vertexCount * static_cast< size_t >( tangentComponents ) )
				{
					for( size_t i = 0; i < vertexCount; ++i )
					{
						const size_t base = i * static_cast< size_t >( tangentComponents );
						const float w     = tangentComponents >= 4 ? tangents[ base + 3 ] : 1.0f;
						outPrimitive.vertices[ i ].tangent = glm::vec4( tangents[ base + 0 ], tangents[ base + 1 ], tangents[ base + 2 ], w );
					}
				}
			}
		}

		const auto colorIt = primitive.attributes.find( "COLOR_0" );
		if( colorIt != primitive.attributes.end() )
		{
			const tinygltf::Accessor& colorAccessor = model.accessors[ static_cast< size_t >( colorIt->second ) ];
			const int colorComponents                = TypeComponentCount( colorAccessor.type );
			if( colorComponents == 3 || colorComponents == 4 )
			{
				std::vector< float > colors;
				if( ReadFloatAccessor( model, colorIt->second, colors, error ) && colors.size() >= vertexCount * static_cast< size_t >( colorComponents ) )
				{
					for( size_t i = 0; i < vertexCount; ++i )
					{
						const size_t base = i * static_cast< size_t >( colorComponents );
						outPrimitive.vertices[ i ].color = glm::vec3( colors[ base + 0 ], colors[ base + 1 ], colors[ base + 2 ] );
					}
				}
			}
		}

		const auto jointsIt  = primitive.attributes.find( "JOINTS_0" );
		const auto weightsIt = primitive.attributes.find( "WEIGHTS_0" );
		if( jointsIt != primitive.attributes.end() && weightsIt != primitive.attributes.end() )
		{
			std::vector< float > weights;
			if( ReadFloatAccessor( model, weightsIt->second, weights, error ) && weights.size() >= vertexCount * 4 )
			{
				const tinygltf::Accessor& jointsAccessor = model.accessors[ static_cast< size_t >( jointsIt->second ) ];
				if( TypeComponentCount( jointsAccessor.type ) == 4 )
				{
					AccessorView jointView;
					if( MakeAccessorView( model, jointsIt->second, jointView, error ) )
					{
						const size_t jointSize = ComponentByteSize( jointView.componentType );
						for( size_t i = 0; i < vertexCount; ++i )
						{
							const unsigned char* element = jointView.data + i * jointView.stride;
							glm::uvec4 joints( 0u );

							for( int c = 0; c < 4; ++c )
							{
								const unsigned char* p = element + static_cast< size_t >( c ) * jointSize;
								if( jointView.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE )
									joints[ c ] = *p;
								else if( jointView.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT )
								{
									uint16_t v;
									std::memcpy( &v, p, sizeof( v ) );
									joints[ c ] = v;
								}
								else
								{
									uint32_t v;
									std::memcpy( &v, p, sizeof( v ) );
									joints[ c ] = v;
								}
							}

							glm::vec4 w( weights[ i * 4 + 0 ], weights[ i * 4 + 1 ], weights[ i * 4 + 2 ], weights[ i * 4 + 3 ] );
							const float sum = w.x + w.y + w.z + w.w;
							if( sum > 1e-6f )
								w /= sum;

							outPrimitive.vertices[ i ].joints  = joints;
							outPrimitive.vertices[ i ].weights = w;
						}
					}
				}
			}
		}

		std::vector< uint32_t > indices;
		if( primitive.indices >= 0 )
		{
			if( !ReadIndexAccessor( model, primitive.indices, indices, error ) )
				continue;
		}
		else
		{
			indices.resize( vertexCount );
			for( size_t i = 0; i < vertexCount; ++i )
				indices[ i ] = static_cast< uint32_t >( i );
		}

		std::vector< uint32_t > triangles = ToTriangleList( mode, indices );
		indices.clear();
		indices.reserve( triangles.size() );

		// Drop triangles that reference out of range vertices.
		for( size_t i = 0; i + 2 < triangles.size(); i += 3 )
		{
			const uint32_t a = triangles[ i + 0 ];
			const uint32_t b = triangles[ i + 1 ];
			const uint32_t c = triangles[ i + 2 ];
			if( a >= vertexCount || b >= vertexCount || c >= vertexCount )
				continue;
			indices.push_back( a );
			indices.push_back( b );
			indices.push_back( c );
		}

		if( indices.empty() )
			continue;

		outPrimitive.indices = std::move( indices );

		bool needsNormals = ( normalIt == primitive.attributes.end() );
		if( !needsNormals )
		{
			needsNormals = true;
			for( const GltfVertex& vertex : outPrimitive.vertices )
			{
				if( glm::dot( vertex.normal, vertex.normal ) > 0.0f )
				{
					needsNormals = false;
					break;
				}
			}
		}

		if( needsNormals )
			ComputeVertexNormals( outPrimitive );

		bool needsTangents = false;
		if( outPrimitive.material >= 0 && outPrimitive.material < static_cast< int >( model.materials.size() ) )
			needsTangents = model.materials[ static_cast< size_t >( outPrimitive.material ) ].normalTexture.index >= 0;

		if( needsTangents && !HasUsableTangents( outPrimitive ) )
			ComputeTangents( outPrimitive );

		outMesh.primitives.push_back( std::move( outPrimitive ) );
	}

	return !outMesh.primitives.empty();
}
}// namespace

GltfLoadResult GltfModelLoader::Load( const std::string& path, GltfScene& scene, int downsample )
{
	GltfLoadResult result;
	scene.Reset();

	tinygltf::TinyGLTF loader;
	tinygltf::Model model;
	std::string error;
	std::string warning;

	const bool isBinary = path.size() >= 4 && ( path.rfind( ".glb" ) == path.size() - 4 || path.rfind( ".GLB" ) == path.size() - 4 );
	const bool loaded   = isBinary
	                      ? loader.LoadBinaryFromFile( &model, &error, &warning, path )
	                      : loader.LoadASCIIFromFile( &model, &error, &warning, path );

	if( !loaded )
	{
		result.error = error.empty() ? "failed to parse glTF file" : error;
		return result;
	}

	// Images: tinygltf decodes embedded or external textures with stb_image.
	scene.images.reserve( model.images.size() );
	for( const tinygltf::Image& image : model.images )
		scene.images.push_back( ConvertImage( image, downsample ) );

	// Materials.
	scene.materials.reserve( model.materials.size() );
	for( const tinygltf::Material& material : model.materials )
	{
		GltfMaterial out;
		out.name = material.name;

		const tinygltf::PbrMetallicRoughness& pbr = material.pbrMetallicRoughness;

		if( pbr.baseColorFactor.size() == 4 )
			out.baseColor = glm::vec4( static_cast< float >( pbr.baseColorFactor[ 0 ] ), static_cast< float >( pbr.baseColorFactor[ 1 ] ),
			                           static_cast< float >( pbr.baseColorFactor[ 2 ] ), static_cast< float >( pbr.baseColorFactor[ 3 ] ) );

		if( material.emissiveFactor.size() == 3 )
			out.emissive = glm::vec3( static_cast< float >( material.emissiveFactor[ 0 ] ), static_cast< float >( material.emissiveFactor[ 1 ] ),
			                          static_cast< float >( material.emissiveFactor[ 2 ] ) );

		out.metallic             = static_cast< float >( pbr.metallicFactor );
		out.roughness            = static_cast< float >( pbr.roughnessFactor );
		out.alphaCutoff          = static_cast< float >( material.alphaCutoff );
		out.doubleSided          = material.doubleSided;
		out.hasBaseColorTexture  = pbr.baseColorTexture.index >= 0;

		if( pbr.baseColorTexture.index >= 0 && pbr.baseColorTexture.index < static_cast< int >( model.textures.size() ) )
		{
			const tinygltf::Texture& texture = model.textures[ static_cast< size_t >( pbr.baseColorTexture.index ) ];

			if( texture.source >= 0 && texture.source < static_cast< int >( model.images.size() ) )
				out.baseColorImage = texture.source;

			if( texture.sampler >= 0 && texture.sampler < static_cast< int >( model.samplers.size() ) )
			{
				const tinygltf::Sampler& sampler = model.samplers[ static_cast< size_t >( texture.sampler ) ];
				out.wrapS                        = MapWrapMode( sampler.wrapS );
				out.wrapT                        = MapWrapMode( sampler.wrapT );
			}
		}

		if( material.normalTexture.index >= 0 && material.normalTexture.index < static_cast< int >( model.textures.size() ) )
		{
			const tinygltf::Texture& texture = model.textures[ static_cast< size_t >( material.normalTexture.index ) ];
			if( texture.source >= 0 && texture.source < static_cast< int >( model.images.size() ) )
				out.normalImage = texture.source;
			out.normalScale = static_cast< float >( material.normalTexture.scale );
		}

		if( pbr.metallicRoughnessTexture.index >= 0 && pbr.metallicRoughnessTexture.index < static_cast< int >( model.textures.size() ) )
		{
			const tinygltf::Texture& texture = model.textures[ static_cast< size_t >( pbr.metallicRoughnessTexture.index ) ];
			if( texture.source >= 0 && texture.source < static_cast< int >( model.images.size() ) )
				out.metallicRoughnessImage = texture.source;
		}

		if( material.occlusionTexture.index >= 0 && material.occlusionTexture.index < static_cast< int >( model.textures.size() ) )
		{
			const tinygltf::Texture& texture = model.textures[ static_cast< size_t >( material.occlusionTexture.index ) ];
			if( texture.source >= 0 && texture.source < static_cast< int >( model.images.size() ) )
				out.occlusionImage = texture.source;
			out.occlusionStrength = static_cast< float >( material.occlusionTexture.strength );
		}

		if( material.emissiveTexture.index >= 0 && material.emissiveTexture.index < static_cast< int >( model.textures.size() ) )
		{
			const tinygltf::Texture& texture = model.textures[ static_cast< size_t >( material.emissiveTexture.index ) ];
			if( texture.source >= 0 && texture.source < static_cast< int >( model.images.size() ) )
				out.emissiveImage = texture.source;
		}

		scene.materials.push_back( std::move( out ) );
	}

	// Meshes / primitives.
	scene.meshes.reserve( model.meshes.size() );
	std::string meshError;
	for( const tinygltf::Mesh& mesh : model.meshes )
	{
		GltfMesh outMesh;
		if( BuildMesh( model, mesh, outMesh, meshError ) )
			scene.meshes.push_back( std::move( outMesh ) );
	}

	// Node hierarchy (default TRS + parents + parents-before-children order).
	scene.nodes.resize( model.nodes.size() );
	std::vector< int32_t > parents( model.nodes.size(), -1 );
	for( size_t i = 0; i < model.nodes.size(); ++i )
	{
		scene.nodes[ i ] = MakeNode( model.nodes[ i ] );
		for( int child : model.nodes[ i ].children )
			if( child >= 0 && child < static_cast< int >( parents.size() ) )
				parents[ static_cast< size_t >( child ) ] = static_cast< int32_t >( i );
	}
	for( size_t i = 0; i < parents.size(); ++i )
		scene.nodes[ i ].parent = parents[ i ];

	scene.nodeOrder.clear();
	{
		std::vector< bool > visited( model.nodes.size(), false );
		std::vector< int > stack;
		for( int i = 0; i < static_cast< int >( model.nodes.size() ); ++i )
			if( parents[ static_cast< size_t >( i ) ] < 0 )
				stack.push_back( i );

		while( !stack.empty() )
		{
			const int index = stack.back();
			stack.pop_back();
			if( index < 0 || index >= static_cast< int >( visited.size() ) || visited[ static_cast< size_t >( index ) ] )
				continue;

			visited[ static_cast< size_t >( index ) ] = true;
			scene.nodeOrder.push_back( index );
			for( int child : model.nodes[ static_cast< size_t >( index ) ].children )
				stack.push_back( child );
		}
	}

	// Skins (joint list + inverse bind matrices).
	scene.skins.resize( model.skins.size() );
	for( size_t i = 0; i < model.skins.size(); ++i )
	{
		const tinygltf::Skin& skin = model.skins[ i ];
		GltfSkin& out               = scene.skins[ i ];
		out.name                    = skin.name;
		out.joints                  = skin.joints;
		out.inverseBind.assign( skin.joints.size(), glm::mat4( 1.0f ) );

		if( skin.inverseBindMatrices >= 0 )
		{
			std::vector< float > matrices;
			std::string skinError;
			if( ReadFloatAccessor( model, skin.inverseBindMatrices, matrices, skinError )
			    && matrices.size() >= skin.joints.size() * 16 )
			{
				for( size_t joint = 0; joint < skin.joints.size(); ++joint )
				{
					const size_t base = joint * 16;
					for( int c = 0; c < 16; ++c )
						out.inverseBind[ joint ][ static_cast< size_t >( c / 4 ) ][ static_cast< size_t >( c % 4 ) ] = matrices[ base + static_cast< size_t >( c ) ];
				}
			}
		}
	}

	// Animations (samplers decoded to times + values).
	scene.animations.reserve( model.animations.size() );
	for( const tinygltf::Animation& animation : model.animations )
	{
		GltfAnimation out;
		out.name = animation.name;

		for( const tinygltf::AnimationChannel& channel : animation.channels )
		{
			if( channel.target_node < 0 || channel.sampler < 0
			    || channel.sampler >= static_cast< int >( animation.samplers.size() ) )
				continue;

			GltfAnimationChannel decoded;
			decoded.node = channel.target_node;

			if( channel.target_path == "translation" )
				decoded.path = GltfAnimationPath::Translation;
			else if( channel.target_path == "rotation" )
				decoded.path = GltfAnimationPath::Rotation;
			else if( channel.target_path == "scale" )
				decoded.path = GltfAnimationPath::Scale;
			else
				continue;

			const tinygltf::AnimationSampler& sampler = animation.samplers[ static_cast< size_t >( channel.sampler ) ];

			std::vector< float > times;
			std::string animError;
			if( !ReadFloatAccessor( model, sampler.input, times, animError ) || times.size() < 2 )
				continue;

			std::vector< float > raw;
			if( !ReadFloatAccessor( model, sampler.output, raw, animError ) || raw.empty() )
				continue;

			const int components = TypeComponentCount( model.accessors[ static_cast< size_t >( sampler.output ) ].type );
			if( components < 3 )
				continue;

			const bool cubic = sampler.interpolation == "CUBICSPLINE";
			decoded.interpolation = cubic ? 0 : ( sampler.interpolation == "STEP" ? 1 : 0 );

			decoded.times = times;
			decoded.values.assign( times.size(), glm::vec4( 0.0f ) );

			for( size_t key = 0; key < times.size(); ++key )
			{
				size_t base = cubic ? key * 3 + 1 : key;
				base *= static_cast< size_t >( components );
				if( base + static_cast< size_t >( components ) > raw.size() )
					break;

				glm::vec4 value( 0.0f );
				value.x = raw[ base + 0 ];
				if( components > 1 )
					value.y = raw[ base + 1 ];
				if( components > 2 )
					value.z = raw[ base + 2 ];
				if( components > 3 )
					value.w = raw[ base + 3 ];

				decoded.values[ key ] = value;
			}

			if( decoded.values.size() != decoded.times.size() )
				continue;

			out.duration = std::max( out.duration, decoded.times.back() );
			out.channels.push_back( std::move( decoded ) );
		}

		if( !out.channels.empty() && out.duration > 0.0f )
			scene.animations.push_back( std::move( out ) );
	}

	// Nodes -> draw items with world transforms.
	scene.nodeCount       = model.nodes.size();
	scene.textureCount    = model.textures.size();
	scene.animationCount  = model.animations.size();

	const int sceneIndex = ( model.defaultScene >= 0 && model.defaultScene < static_cast< int >( model.scenes.size() ) )
	                       ? model.defaultScene
	                       : ( model.scenes.empty() ? -1 : 0 );

	if( sceneIndex >= 0 )
	{
		for( int node : model.scenes[ static_cast< size_t >( sceneIndex ) ].nodes )
			TraverseNode( model, node, glm::mat4( 1.0f ), scene, 0 );
	}
	else
	{
		// No scene graph: treat nodes that are nobody's child as roots.
		std::vector< bool > isChild( model.nodes.size(), false );
		for( const tinygltf::Node& node : model.nodes )
			for( int child : node.children )
				if( child >= 0 && child < static_cast< int >( isChild.size() ) )
					isChild[ static_cast< size_t >( child ) ] = true;

		for( int index = 0; index < static_cast< int >( model.nodes.size() ); ++index )
			if( !isChild[ static_cast< size_t >( index ) ] )
				TraverseNode( model, index, glm::mat4( 1.0f ), scene, 0 );
	}

	if( scene.drawItems.empty() )
	{
		result.error = meshError.empty() ? "no renderable triangle primitives found" : meshError;
		return result;
	}

	for( const GltfMesh& mesh : scene.meshes )
	{
		for( const GltfPrimitive& primitive : mesh.primitives )
		{
			scene.totalVertices += primitive.vertices.size();
			scene.totalIndices += primitive.indices.size();
			scene.totalTriangles += primitive.indices.size() / 3;
		}
	}

	scene.valid = true;

	std::ostringstream summary;
	summary << "meshes " << scene.meshes.size() << ", primitives " << scene.drawItems.size() << ", verts " << scene.totalVertices
	        << ", tris " << scene.totalTriangles << ", materials " << scene.materials.size() << ", nodes " << scene.nodeCount;
	if( scene.textureCount > 0 )
	{
		size_t loadedImages = 0;
		for( const GltfImage& image : scene.images )
			if( image.valid )
				++loadedImages;
		summary << ", textures " << scene.textureCount << " (" << loadedImages << " images loaded)";
	}
	if( scene.animationCount > 0 )
		summary << ", animations " << scene.animationCount;

	result.ok      = true;
	result.summary = summary.str();
	if( !warning.empty() )
		result.summary += " | warning: " + warning.substr( 0, 160 );

	return result;
}
