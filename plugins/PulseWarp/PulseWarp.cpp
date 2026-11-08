// PulseWarp - example FFGL effect plugin for Resolume (BPM synced radial warp).
// Build: cmake --build build --config Release
#include <FFGLSDK.h>

class PulseWarp : public ffglqs::Effect
{
public:
	PulseWarp()
	{
		SetFragmentShader( R"(
			void main()
			{
				vec2 uv = i_uv;
				vec2 p  = uv - 0.5;
				float r = length( p );

				// phase is the host bar phase (0..1 per bar), so this is BPM synced.
				float wave = sin( r * Frequency * 6.2831853 - phase * 6.2831853 * 2.0 );
				vec2  dir  = r > 0.0001 ? p / r : vec2( 0.0 );

				vec2 uvWarp = uv + dir * wave * Amount * 0.08;

				// Chromatic split along the radial direction.
				float o  = Chroma * 0.012 * ( 0.5 + 0.5 * wave );
				float rr = texture( inputTexture, uvWarp + dir * o ).r;
				float bb = texture( inputTexture, uvWarp - dir * o ).b;
				vec4  src = texture( inputTexture, uvWarp );

				vec3 col = vec3( rr, src.g, bb );
				float ring = smoothstep( 0.72, 1.0, wave ) * Amount;
				col += Tint * ring * 0.4;

				fragColor = vec4( col, src.a );
			}
		)" );

		AddRGBColorParam( "Tint" );
		AddParam( ffglqs::ParamRange::Create( "Amount", 0.35f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Frequency", 6.0f, ffglqs::ParamRange::Range( 1.0f, 20.0f ) ) );
		AddParam( ffglqs::ParamRange::Create( "Chroma", 0.4f, ffglqs::ParamRange::Range( 0.0f, 1.0f ) ) );
	}
};

static CFFGLPluginInfo PluginInfo =
	PulseWarp::CreatePlugin< PulseWarp >(
		ffglqs::PluginInfo( "YNPW", "Pulse Warp" ) );
