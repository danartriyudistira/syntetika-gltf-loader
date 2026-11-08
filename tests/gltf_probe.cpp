// gltf_probe.cpp - console harness for the glTF parser (Milestone 2 testing).
// Not part of the plugin. Build target: gltf_probe
#include "plugins/GltfLoader/GltfModel.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <string>

int main( int argc, char** argv )
{
	if( argc < 2 )
	{
		std::printf( "usage: gltf_probe <file.gltf|file.glb> [more files...]\n" );
		return 1;
	}

	int failures = 0;
	for( int i = 1; i < argc; ++i )
	{
		GltfScene scene;
		const int downsample = std::getenv( "GLTF_DOWNSAMPLE" ) ? std::atoi( std::getenv( "GLTF_DOWNSAMPLE" ) ) : 0;
		const GltfLoadResult result = GltfModelLoader::Load( argv[ i ], scene, downsample );

		std::printf( "\n== %s\n", argv[ i ] );
		if( !result.ok )
		{
			std::printf( "FAILED: %s\n", result.error.c_str() );
			++failures;
			continue;
		}

		std::printf( "OK: %s\n", result.summary.c_str() );
		if( scene.hasBounds )
		{
			std::printf( "bounds min (%.3f, %.3f, %.3f) max (%.3f, %.3f, %.3f)\n",
			             scene.boundsMin.x, scene.boundsMin.y, scene.boundsMin.z,
			             scene.boundsMax.x, scene.boundsMax.y, scene.boundsMax.z );
		}
		for( size_t m = 0; m < scene.meshes.size(); ++m )
		{
			const GltfMesh& mesh = scene.meshes[ m ];
			std::printf( "  mesh[%zu] \"%s\" primitives %zu\n", m, mesh.name.c_str(), mesh.primitives.size() );
			for( size_t p = 0; p < mesh.primitives.size(); ++p )
			{
				const GltfPrimitive& primitive = mesh.primitives[ p ];
				std::printf( "    prim[%zu] verts %zu tris %zu material %d\n",
				             p, primitive.vertices.size(), primitive.indices.size() / 3, primitive.material );
			}
		}

		for( size_t i = 0; i < scene.materials.size(); ++i )
		{
			const GltfMaterial& material = scene.materials[ i ];
			std::printf( "  material[%zu] \"%s\" base=%d normal=%d mr=%d ao=%d emis=%d metallic %.2f rough %.2f\n",
			             i, material.name.c_str(), material.baseColorImage, material.normalImage,
			             material.metallicRoughnessImage, material.occlusionImage, material.emissiveImage,
			             material.metallic, material.roughness );
		}

		std::printf( "  skins %zu animations %zu\n", scene.skins.size(), scene.animations.size() );
		for( size_t i = 0; i < scene.animations.size(); ++i )
		{
			std::printf( "    animation[%zu] \"%s\" channels %zu duration %.2f\n",
			             i, scene.animations[ i ].name.c_str(), scene.animations[ i ].channels.size(), scene.animations[ i ].duration );
		}

		for( size_t i = 0; i < scene.images.size(); ++i )		{
			const GltfImage& image = scene.images[ i ];
			if( !image.valid )
			{
				std::printf( "  image[%zu] invalid\n", i );
				continue;
			}

			double sum[ 3 ] = { 0.0, 0.0, 0.0 };
			double sumSq[ 3 ] = { 0.0, 0.0, 0.0 };
			const size_t pixels = static_cast< size_t >( image.width ) * static_cast< size_t >( image.height );
			for( size_t p = 0; p < pixels; ++p )
			{
				for( int c = 0; c < 3; ++c )
				{
					const double v = image.rgba[ p * 4 + static_cast< size_t >( c ) ] / 255.0;
					sum[ c ] += v;
					sumSq[ c ] += v * v;
				}
			}

			double mean[ 3 ] = {};
			double deviation[ 3 ] = {};
			for( int c = 0; c < 3; ++c )
			{
				mean[ c ] = sum[ c ] / static_cast< double >( pixels );
				deviation[ c ] = std::sqrt( std::max( 0.0, sumSq[ c ] / static_cast< double >( pixels ) - mean[ c ] * mean[ c ] ) );
			}

			std::printf( "  image[%zu] %dx%d mean %.2f %.2f %.2f  spread %.3f %.3f %.3f\n",
			             i, image.width, image.height, mean[ 0 ], mean[ 1 ], mean[ 2 ], deviation[ 0 ], deviation[ 1 ], deviation[ 2 ] );
		}
	}

	return failures == 0 ? 0 : 2;
}
