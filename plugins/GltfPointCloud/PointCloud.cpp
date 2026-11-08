// glTF Point Cloud - FFGL Effect plugin.
// Renders the loaded glTF model as points, composited over the host input.
#include <FFGLSDK.h>

#include "GltfEffectBase.h"

class GltfPointCloud : public GltfEffectBase
{
public:
	GltfPointCloud()
	{
		std::vector< ffglqs::ParamOption::Option > colorModes = {
			{ "Position", 0.0f },
			{ "Normal", 1.0f },
			{ "Depth", 2.0f },
			{ "Mono", 3.0f },
		};

		pointSizeParam  = AddRangeParam( "PointSize", "Point Size", 3.0f, 0.5f, 24.0f );
		colorModeParam  = AddOptionParam( "ColorMode", "Color Mode", colorModes, 0 );
		softnessParam   = AddRangeParam( "Softness", "Softness", 0.5f, 0.0f, 1.0f );
		depthRangeParam = AddRangeParam( "DepthRange", "Depth Range", 4.0f, 0.5f, 20.0f );
	}

	int RenderMode() const override
	{
		return 1;
	}

	void ConfigureRender( GltfRenderParams& params ) override
	{
		params.renderMode      = 1;
		params.pointSize       = pointSizeParam->GetValue();
		params.pointColorMode  = static_cast< int >( colorModeParam->GetValue() + 0.5f );
		params.pointSoftness   = softnessParam->GetValue();
		params.pointDepthScale = 1.0f / std::max( 0.001f, depthRangeParam->GetValue() );
	}

private:
	std::shared_ptr< ffglqs::ParamRange > pointSizeParam;
	std::shared_ptr< ffglqs::ParamOption > colorModeParam;
	std::shared_ptr< ffglqs::ParamRange > softnessParam;
	std::shared_ptr< ffglqs::ParamRange > depthRangeParam;
};

static CFFGLPluginInfo PluginInfo =
	GltfPointCloud::CreatePlugin< GltfPointCloud >(
		ffglqs::PluginInfo( "YNPC", "glTF Point Cloud" ) );
