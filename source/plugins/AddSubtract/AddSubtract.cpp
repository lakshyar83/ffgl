// Beat Punch: zoom, flash and RGB split locked to Resolume's BPM and/or audio
#include "AddSubtract.h"
#include <algorithm>
#include <cmath>
using namespace ffglex;

enum ParamType : FFUInt32
{
	PT_FFT, PT_SYNC, PT_BAND, PT_DIVISION, PT_PATTERN, PT_SENS,
	PT_ATTACK, PT_DECAY, PT_OFFSET, PT_ZOOM, PT_FLASH, PT_SPLIT, PT_COUNT
};
static const unsigned int FFT_SIZE = 2048;

static CFFGLPluginInfo PluginInfo(
	PluginFactory< AddSubtract >,
	"BP01", "Beat Punch",
	2, 1, 1, 0,
	FF_EFFECT,
	"Beat-synced zoom, flash and RGB split",
	"Custom FFGL plugin" );

static const char vertexCode[] = R"(#version 410 core
layout( location = 0 ) in vec4 vPosition;
layout( location = 1 ) in vec2 vUV;
out vec2 uv;
void main() { gl_Position = vPosition; uv = vUV; }
)";

static const char fragmentCode[] = R"(#version 410 core
uniform sampler2D InputTexture;
uniform vec2 MaxUV;
uniform float Zoom, Flash, Split;
in vec2 uv;
out vec4 fragColor;
vec4 grab( vec2 p ) { return texture( InputTexture, clamp( p, 0.0, 1.0 ) * MaxUV ); }
void main()
{
	vec2 p = ( uv - 0.5 ) / ( 1.0 + Zoom ) + 0.5;
	vec4 r = grab( p + vec2( Split, 0.0 ) );
	vec4 g = grab( p );
	vec4 b = grab( p - vec2( Split, 0.0 ) );
	float a = max( g.a, max( r.a, b.a ) );
	vec3 color = vec3( r.r, g.g, b.b );
	fragColor = vec4( mix( color, vec3( a ), Flash ), a );
}
)";

AddSubtract::AddSubtract()
{
	SetMinInputs( 1 );
	SetMaxInputs( 1 );
	SetBufferParamInfo( PT_FFT, "FFT", FFT_SIZE, FF_USAGE_FFT );

	auto option = [ this ]( unsigned int id, const char* name, std::initializer_list< const char* > items, int def ) {
		values[ id ] = (float)def;
		SetOptionParamInfo( id, name, (unsigned int)items.size(), (float)def );
		int i = 0;
		for( const char* item : items )
		{
			SetParamElementInfo( id, i, item, (float)i );
			++i;
		}
	};
	option( PT_SYNC, "Sync", { "BPM", "Audio", "Both" }, 0 );
	option( PT_BAND, "Band", { "Low", "Mid", "High", "Full" }, 0 );
	option( PT_DIVISION, "Division", { "4 Bars", "2 Bars", "1 Bar", "1/2", "1/4", "1/8", "1/16", "1/8 Triplet" }, 4 );
	option( PT_PATTERN, "Pattern", { "Every", "Off-beat", "Kick 1+3", "Snare 2+4", "Build-up", "Random" }, 0 );

	auto slider = [ this ]( unsigned int id, const char* name, float def ) {
		values[ id ] = def;
		SetParamInfo( id, name, FF_TYPE_STANDARD, def );
	};
	slider( PT_SENS, "Sensitivity", 0.5f );
	slider( PT_ATTACK, "Attack", 0.0f );
	slider( PT_DECAY, "Decay", 0.3f );
	slider( PT_OFFSET, "Offset", 0.5f );
	slider( PT_ZOOM, "Zoom", 0.5f );
	slider( PT_FLASH, "Flash", 0.2f );
	slider( PT_SPLIT, "RGB Split", 0.4f );
}

// Loudness of the chosen band, 0..1, scaled against its recent peak.
// Bin ranges are approximate.
float AddSubtract::ReadBand( float dt )
{
	static const int ranges[ 4 ][ 2 ] = { { 2, 20 }, { 20, 370 }, { 370, 1400 }, { 2, 1400 } };
	int band = (int)values[ PT_BAND ];
	ParamInfo* info = FindParamInfo( PT_FFT );
	float sum = 0.0f;
	for( int i = ranges[ band ][ 0 ]; i < ranges[ band ][ 1 ]; ++i )
		sum += info->elements[ i ].value;
	float level = sum / ( ranges[ band ][ 1 ] - ranges[ band ][ 0 ] );

	peak = ( std::max )( level, peak * std::exp( -dt / 4.0f ) );
	if( level < 0.0005f )
		return 0.0f;
	float threshold = 0.9f - 0.8f * values[ PT_SENS ];
	return ( std::max )( 0.0f, ( level / peak - threshold ) / ( 1.0f - threshold ) );
}

void AddSubtract::UpdateEnvelopes( float& env, float& flash )
{
	auto now = std::chrono::steady_clock::now();
	float dt = std::chrono::duration< float >( now - last ).count();
	last = now;
	sinceFlash += dt;

	if( barPhase < lastBarPhase - 0.5f )
		++bars;
	lastBarPhase = barPhase;

	float tempo = bpm > 1.0f ? bpm : 120.0f;
	double offsetBeats = ( values[ PT_OFFSET ] - 0.5f ) * 0.2 * tempo / 60.0; // +/- 100 ms
	double beats = ( bars + (double)barPhase ) * 4.0 + offsetBeats + 64.0;

	static const double lengths[] = { 16, 8, 4, 2, 1, 0.5, 0.25, 1.0 / 3.0 };
	double length = lengths[ (int)values[ PT_DIVISION ] ];
	int pattern = (int)values[ PT_PATTERN ];
	double position = beats;

	if( pattern == 1 ) { position += length * 0.5; }
	if( pattern == 2 ) { length = 2.0; }
	if( pattern == 3 ) { length = 2.0; position += 1.0; }
	if( pattern == 4 )
	{
		static const double build[] = { 1.0, 0.5, 0.5, 0.25 };
		length = build[ (int)( beats / 4.0 ) % 4 ];
	}

	float sinceHit = (float)( std::fmod( position, length ) * 60.0 / tempo );
	if( pattern == 5 )
	{
		unsigned int step = (unsigned int)( position / length );
		if( ( ( step * 2654435761u ) >> 16 ) & 1 )
			sinceHit = 1e9f;
	}

	float attack = values[ PT_ATTACK ] * 0.1f;
	float decay = 0.05f + values[ PT_DECAY ] * 0.6f;
	float beatEnv = sinceHit < attack ? sinceHit / attack : std::exp( -3.0f * ( sinceHit - attack ) / decay );

	float target = ReadBand( dt );
	float time = target > audioEnv ? attack : decay / 3.0f;
	audioEnv += ( target - audioEnv ) * ( time > 0.0f ? 1.0f - std::exp( -dt / time ) : 1.0f );

	int sync = (int)values[ PT_SYNC ];
	env = sync == 0 ? beatEnv : sync == 1 ? audioEnv : beatEnv * audioEnv;

	// Safety: never start more than 3 flashes per second
	bool hit = sync == 1 ? ( target > 0.5f && lastTarget <= 0.5f ) : sinceHit < lastSinceHit;
	lastSinceHit = sinceHit;
	lastTarget = target;
	if( hit )
	{
		flashAllowed = sinceFlash >= 0.34f;
		if( flashAllowed )
			sinceFlash = 0.0f;
	}
	flash = flashAllowed ? env : 0.0f;
}

FFResult AddSubtract::InitGL( const FFGLViewportStruct* vp )
{
	if( !shader.Compile( vertexCode, fragmentCode ) || !quad.Initialise() )
	{
		DeInitGL();
		return FF_FAIL;
	}
	return CFFGLPlugin::InitGL( vp );
}

FFResult AddSubtract::ProcessOpenGL( ProcessOpenGLStruct* pGL )
{
	if( pGL->numInputTextures < 1 || pGL->inputTextures[ 0 ] == NULL )
		return FF_FAIL;

	float env = 0.0f, flash = 0.0f;
	UpdateEnvelopes( env, flash );

	ScopedShaderBinding shaderBinding( shader.GetGLID() );
	ScopedSamplerActivation sampler( 0 );
	Scoped2DTextureBinding texture( pGL->inputTextures[ 0 ]->Handle );
	shader.Set( "InputTexture", 0 );
	FFGLTexCoords maxCoords = GetMaxGLTexCoords( *pGL->inputTextures[ 0 ] );
	shader.Set( "MaxUV", maxCoords.s, maxCoords.t );
	shader.Set( "Zoom", env * values[ PT_ZOOM ] * 0.25f );
	shader.Set( "Flash", flash * values[ PT_FLASH ] );
	shader.Set( "Split", env * values[ PT_SPLIT ] * 0.03f );
	quad.Draw();
	return FF_SUCCESS;
}

FFResult AddSubtract::DeInitGL()
{
	shader.FreeGLResources();
	quad.Release();
	return FF_SUCCESS;
}

FFResult AddSubtract::SetFloatParameter( unsigned int index, float value )
{
	if( index >= PT_COUNT )
		return FF_FAIL;
	values[ index ] = value;
	return FF_SUCCESS;
}

float AddSubtract::GetFloatParameter( unsigned int index )
{
	return index < PT_COUNT ? values[ index ] : 0.0f;
}
