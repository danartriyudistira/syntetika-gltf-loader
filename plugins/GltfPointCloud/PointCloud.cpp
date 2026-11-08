// glTF Point Cloud - FFGL Effect.
//
// Turns the incoming video (for example the output of the glTF Loader source)
// into a grid of dots. It is a pure 2D image effect: no model loading here.
#include <FFGLSDK.h>

class PointCloud : public ffglqs::Effect
{
public:
	PointCloud()
	{
		SetFragmentShader( R"(
			// Parameter uniforms are generated automatically by ffglqs
			// (Density, DotSize, Feather, Threshold, Jitter, Twinkle, Shape,
			//  ColorMode, Background, DotColor).

			float Hash( vec2 p )
			{
				return fract( sin( dot( p, vec2( 127.1, 311.7 ) ) ) * 43758.5453123 );
			}

			void main()
			{
				vec2 uv = i_uv;
				float aspect = resolution.x / max( resolution.y, 1.0 );

				float cells = mix( 16.0, 220.0, clamp( Density, 0.0, 1.0 ) );
				vec2 grid = vec2( cells, max( 1.0, cells / max( aspect, 0.001 ) ) );

				vec2 cell  = floor( uv * grid );
				vec2 local = fract( uv * grid );

				float h = Hash( cell );
				vec2 jitter = ( vec2( Hash( cell + 13.7 ), Hash( cell + 71.3 ) ) - 0.5 ) * Jitter * 0.7;
				vec2 p = local - 0.5 - jitter;

				float d;
				if( Shape > 1.5 )
					d = abs( p.x ) + abs( p.y );
				else if( Shape > 0.5 )
					d = max( abs( p.x ), abs( p.y ) );
				else
					d = length( p );

				float pulse = 0.5 + 0.5 * sin( phase * 6.2831853 + h * 6.2831853 );
				float radius = 0.5 * clamp( DotSize, 0.0, 1.0 ) * mix( 1.0, 0.55 + 0.45 * pulse, Twinkle );

				float mask = 1.0 - smoothstep( radius, radius + max( Feather, 0.001 ) * 0.5, d );
				if( Twinkle > 0.001 )
					mask *= mix( 1.0, 0.35 + 0.65 * pulse, Twinkle );

				vec2 sampleUv = ( cell + 0.5 ) / grid;
				vec4 src = texture( inputTexture, sampleUv );
				float luma = dot( src.rgb, vec3( 0.299, 0.587, 0.114 ) );

				float visible = step( Threshold, luma );
				float alpha   = mask * visible;

				vec3 dotCol = src.rgb;
				if( ColorMode > 1.5 )
					dotCol = DotColor;
				else if( ColorMode > 0.5 )
					dotCol = vec3( luma );

				vec4 bg = vec4( 0.0 );
				if( Background > 2.5 )
					bg = texture( inputTexture, uv );
				else if( Background > 1.5 )
					bg = vec4( 1.0 );
				else if( Background > 0.5 )
					bg = vec4( 0.0, 0.0, 0.0, 1.0 );

				vec3 rgb;
				float outA;
				if( Background > 2.5 )
				{
					rgb  = mix( bg.rgb, dotCol, alpha );
					outA = max( bg.a, alpha );
				}
				else if( Background > 0.5 )
				{
					rgb  = mix( bg.rgb, dotCol, alpha );
					outA = 1.0;
				}
				else
				{
					rgb  = dotCol;
					outA = alpha;
				}

				fragColor = vec4( rgb, outA );
			}
		)" );

		AddParam( ffglqs::ParamRange::Create( "Density", 0.45f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "DotSize", 0.60f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Feather", 0.25f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Threshold", 0.03f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Jitter", 0.15f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Twinkle", 0.0f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );

		AddParam( ffglqs::ParamOption::Create( "Shape", {
			{ "Circle", 0.0f },
			{ "Square", 1.0f },
			{ "Diamond", 2.0f },
		} ) );

		AddParam( ffglqs::ParamOption::Create( "ColorMode", {
			{ "Source", 0.0f },
			{ "Luma", 1.0f },
			{ "Mono", 2.0f },
		} ) );

		AddParam( ffglqs::ParamOption::Create( "Background", {
			{ "Transparent", 0.0f },
			{ "Black", 1.0f },
			{ "White", 2.0f },
			{ "Input", 3.0f },
		} ) );

		AddRGBColorParam( "DotColor" );
	}
};

static CFFGLPluginInfo PluginInfo =
	PointCloud::CreatePlugin< PointCloud >(
		ffglqs::PluginInfo( "YNPC", "glTF Point Cloud" ) );
