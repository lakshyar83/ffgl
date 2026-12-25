#pragma once
#include <FFGLSDK.h>
#include <chrono>

// Class keeps the name AddSubtract so the SDK's example project builds it unchanged.
class AddSubtract : public CFFGLPlugin
{
public:
	AddSubtract();

	FFResult InitGL( const FFGLViewportStruct* vp ) override;
	FFResult ProcessOpenGL( ProcessOpenGLStruct* pGL ) override;
	FFResult DeInitGL() override;
	FFResult SetFloatParameter( unsigned int index, float value ) override;
	float GetFloatParameter( unsigned int index ) override;

private:
	void UpdateEnvelopes( float& env, float& flash );
	float ReadBand( float dt );

	ffglex::FFGLShader shader;
	ffglex::FFGLScreenQuad quad;
	float values[ 16 ] = {};

	std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
	float lastBarPhase = 0.0f, peak = 0.001f, audioEnv = 0.0f, lastTarget = 0.0f;
	float lastSinceHit = 1e9f, sinceFlash = 10.0f;
	int bars = 0;
	bool flashAllowed = false;
};
