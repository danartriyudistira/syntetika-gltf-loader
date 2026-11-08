// MandalaGen - example FFGL source plugin for Resolume.
// Radial kaleidoscope generator, BPM synced through the host phase uniform.
#include <FFGLSDK.h>

class MandalaGen : public ffglqs::Source
{
public:
	MandalaGen()
	{
		SetFragmentShader( R"(
			vec3 hsv2rgb( vec3 c )
			{
				vec4 K = vec4( 1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0 );
				vec3 p = abs( fract( c.xxx + K.xyz ) * 6.0 - K.www );
				return c.z * mix( K.xxx, clamp( p - K.xxx, 0.0, 1.0 ), c.y );
			}

			void main()
			{
				// Square, centered coordinate space so the mandala stays round.
				vec2 uv = i_uv - 0.5;
				uv.x *= resolution.x / resolution.y;
				vec2 p = uv / max( Zoom, 0.05 );

				float r = length( p );
				float a = atan( p.y, p.x );

				// Kaleidoscope wedge.
				float seg = 6.2831853 / max( Segments, 2.0 );
				a = mod( a, seg );
				a = abs( a - seg * 0.5 );

				float spin = phase * 6.2831853 + time * 0.15;
				float rings = sin( r * RingFreq * 6.2831853 + a * Detail - phase * 6.2831853 * 2.0 + spin );

				float band = smoothstep( 0.15, 1.0, abs( rings ) );
				float falloff = 1.0 - smoothstep( 0.15, 1.0, r );
				float mask = clamp( band * falloff, 0.0, 1.0 );

				float hue = fract( Hue + phase * ColorSpeed + r * 0.35 );
				vec3 col = hsv2rgb( vec3( hue, 0.85, 1.0 ) ) * mask;

				fragColor = vec4( col, mask );
			}
		)" );

		AddParam( ffglqs::ParamRange::Create( "Segments", 12.0f, ffglqs::ParamRange::Range( 2.0f, 24.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "RingFreq", 9.0f, ffglqs::ParamRange::Range( 1.0f, 30.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Detail", 2.0f, ffglqs::ParamRange::Range( 0.0f, 8.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Zoom", 1.0f, ffglqs::ParamRange::Range( 0.2f, 3.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Hue", 0.0f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "ColorSpeed", 1.0f, ffglqs::ParamRange::Range( 0.0f, 4.0f ) ) );
	}
};

static CFFGLPluginInfo PluginInfo =
	MandalaGen::CreatePlugin< MandalaGen >(
		ffglqs::PluginInfo( "YNMG", "Mandala Gen" ) );
