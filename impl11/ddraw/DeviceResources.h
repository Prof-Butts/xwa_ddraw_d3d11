// Copyright (c) 2014 Jérémy Ansel
// Licensed under the MIT license. See LICENSE.txt
// Extended for VR by Leo Reyes (c) 2019

#pragma once
#include "Matrices.h"
#include "../shaders/material_defs.h"
#include "../shaders/shader_common.h"
#include <vector>
#include "common.h"
#include <dxgi1_5.h> // DXGI_PRESENT_ALLOW_TEARING (AllowTearing)
#include "effects.h"

enum RenderMainColorKeyType
{
	RENDERMAIN_NO_COLORKEY,
	RENDERMAIN_COLORKEY_20,
	RENDERMAIN_COLORKEY_00,
};

enum TransparentLayerSelector
{
	TRANSP_LYR_NONE,
	TRANSP_LYR_1,
	TRANSP_LYR_2,
	BACKGROUND_LYR,
};

class PrimarySurface;
class DepthSurface;
class BackbufferSurface;
class FrontbufferSurface;
class OffscreenSurface;

#define BACKBUFFER_FORMAT DXGI_FORMAT_B8G8R8A8_UNORM
#define DEPTH_BUFFER_FORMAT DXGI_FORMAT_D32_FLOAT
//#define DEPTH_BUFFER_FORMAT DXGI_FORMAT_D24_UNORM_S8_UINT
//#define BLOOM_BUFFER_FORMAT DXGI_FORMAT_B8G8R8A8_UNORM
#define BLOOM_BUFFER_FORMAT DXGI_FORMAT_R16G16B16A16_FLOAT
#define AO_DEPTH_BUFFER_FORMAT DXGI_FORMAT_R16G16B16A16_FLOAT
//#define AO_DEPTH_BUFFER_FORMAT DXGI_FORMAT_R32G32B32A32_FLOAT
//#define AO_MASK_FORMAT DXGI_FORMAT_R8_UINT
#define AO_MASK_FORMAT DXGI_FORMAT_B8G8R8A8_UNORM
#define HDR_FORMAT DXGI_FORMAT_R16G16B16A16_FLOAT
#define RT_SHADOW_FORMAT DXGI_FORMAT_R16G16_FLOAT

constexpr int HD_CONCOURSE_WIDTH  = 2560;
constexpr int HD_CONCOURSE_HEIGHT = 1440;

/*
 * Used to store a list of textures for fast lookup. For instance, all suns must
 * have their associated lights reset after jumping through hyperspace; and all
 * textures with materials can be placed here so that material properties can be
 * re-applied while flying.
 */
/*
typedef struct AuxTextureDataStruct {
	Direct3DTexture *texture;
} AuxTextureData;
*/

// Text Rendering
// Font indices that can be used with the PrimarySurface::AddText() methods (and others) below
#define FONT_MEDIUM_IDX 0
#define FONT_LARGE_IDX 1
#define FONT_SMALL_IDX 2

#define FONT_RED_COLOR 0xFF3333
#define FONT_GREEN_COLOR 0x33FF33
#define FONT_BLUE_COLOR 0x8080FF
#define FONT_WHITE_COLOR 0xFFFFFF
#define FONT_BLACK_COLOR 0x0

// Use this when using a static array for _extraTextures:
//const int MAX_EXTRA_TEXTURES = 40;

class TimedMessage {
public:
	time_t t_exp;
	char msg[128];
	short y;
	short font_size_idx;
	uint32_t color;

	TimedMessage() {
		this->msg[0] = 0;
		this->y = 200;
		this->color = FONT_BLUE_COLOR;
		this->font_size_idx = FONT_LARGE_IDX;
	}

	inline bool IsExpired() {
		return this->msg[0] == 0;
	}

	inline void SetMsg(const char *msg, time_t seconds, short y, short font_size_idx, uint32_t color) {
		strcpy_s(this->msg, 128, msg);
		this->t_exp = time(NULL) + seconds;
		this->y = y;
		this->font_size_idx = font_size_idx;
		this->color = color;
	}

	inline void Tick() {
		time_t t = time(NULL);
		if (t > this->t_exp)
			this->msg[0] = 0;
	}
};
const int MAX_TIMED_MESSAGES = 4;

/*
  Only rows 0..3 are available (MAX_TIMED_MESSAGES). Other rows are ignored.
 */
void DisplayTimedMessage(uint32_t seconds, int row, const char *msg);

class DeviceResources
{
public:
	DeviceResources();

	~DeviceResources();

	HRESULT Initialize();

	HRESULT OnSizeChanged(HWND hWnd, DWORD dwWidth, DWORD dwHeight);

	HRESULT LoadMainResources();

	HRESULT LoadResources();

	void InitInputLayout(ID3D11InputLayout* inputLayout);
	void InitVertexShader(ID3D11VertexShader* vertexShader);
	void InitPixelShader(ID3D11PixelShader* pixelShader);
	ID3D11PixelShader *GetCurrentPixelShader();
	bool UpdateGeomNormalBuffers(bool enabled);
	void ReleaseGeomNormalBuffers();
	void ResolveGeomNormals();
	void InitGeometryShader(ID3D11GeometryShader* geometryShader);
	void InitTopology(D3D_PRIMITIVE_TOPOLOGY topology);
	void InitRasterizerState(ID3D11RasterizerState* state);
	void InitPSShaderResourceView(ID3D11ShaderResourceView* texView, ID3D11ShaderResourceView* texView2 = nullptr);
	HRESULT InitSamplerState(ID3D11SamplerState** sampler, D3D11_SAMPLER_DESC* desc);
	HRESULT InitBlendState(ID3D11BlendState* blend, D3D11_BLEND_DESC* desc);
	HRESULT InitDepthStencilState(ID3D11DepthStencilState* depthState, D3D11_DEPTH_STENCIL_DESC* desc, UINT stencilReference = 0);
	void InitVertexBuffer(ID3D11Buffer** buffer, UINT* stride, UINT* offset);
	void InitIndexBuffer(ID3D11Buffer* buffer, bool isFormat32);
	void InitViewport(D3D11_VIEWPORT* viewport);
	void InitVSConstantBuffer3D(ID3D11Buffer** buffer, const VertexShaderCBuffer* vsCBuffer);
	void InitVSConstantBufferMatrix(ID3D11Buffer** buffer, const VertexShaderMatrixCB* vsCBuffer);
	void InitPSConstantShadingSystem(ID3D11Buffer** buffer, const PSShadingSystemCB* psCBuffer);
	void InitPSConstantBufferGTAO(const GTAOCBuffer* psCBuffer);
	void InitPSConstantBufferGITemporal(const GITemporalCBuffer* psCBuffer);
	void InitPSConstantBufferFogGrid(const FogGridCBuffer* psCBuffer); // TEMPORARY (fog, step 2)
	void InitPSConstantBufferClouds(const CloudsCBuffer* psCBuffer);
	void InitVSConstantBuffer2D(ID3D11Buffer** buffer, const float parallax, const float aspectRatio, const float scale, const float brightness, const float use_3D);
	void InitVSConstantBufferHyperspace(ID3D11Buffer ** buffer, const ShadertoyCBuffer * psConstants);
	void InitVSConstantOPTMeshTransform(ID3D11Buffer ** buffer, const OPTMeshTransformCBuffer *vsConstants);
	void InitPSRTConstantsBuffer(ID3D11Buffer ** buffer, const RTConstantsBuffer *psConstants);
	void InitVRGeometryCBuffer(ID3D11Buffer** buffer, const VRGeometryCBuffer* psConstants);
	void InitPSConstantBuffer2D(ID3D11Buffer** buffer, const float parallax, const float aspectRatio,
		const float scale, const float brightness, float inv_scale, float techRoomRatio = 1.0f);
	void InitPSConstantBufferBarrel(ID3D11Buffer** buffer, const float k1, const float k2, const float k3);
	void InitPSConstantBufferBloom(ID3D11Buffer ** buffer, const BloomPixelShaderCBuffer * psConstants);
	HRESULT CreateBloomLevelBuffers();
	void ReleaseBloomLevelBuffers();
	void InitPSConstantBufferSSAO(ID3D11Buffer ** buffer, const SSAOPixelShaderCBuffer * psConstants);
	void InitPSConstantBuffer3D(ID3D11Buffer** buffer, const PixelShaderCBuffer *psConstants);
	void InitPSConstantBufferDC(ID3D11Buffer** buffer, const DCPixelShaderCBuffer * psConstants);
	void InitPSConstantBufferHyperspace(ID3D11Buffer ** buffer, const ShadertoyCBuffer * psConstants);
	void InitPSConstantBufferLaserPointer(ID3D11Buffer ** buffer, const LaserPointerCBuffer * psConstants);
	// Shadow Mapping CBs
	void InitVSConstantBufferShadowMap(ID3D11Buffer **buffer, const ShadowMapVertexShaderMatrixCB *vsCBuffer);
	void InitPSConstantBufferShadowMap(ID3D11Buffer **buffer, const ShadowMapVertexShaderMatrixCB *psCBuffer);
	// Metric Reconstruction CBs
	void InitVSConstantBufferMetricRec(ID3D11Buffer **buffer, const MetricReconstructionCB *vsCBuffer);
	void InitPSConstantBufferMetricRec(ID3D11Buffer **buffer, const MetricReconstructionCB *psCBuffer);

	void BuildHUDVertexBuffer(float width, float height);
	void BuildHyperspaceVertexBuffer(float width, float height);
	void BuildPostProcVertexBuffer();
	void InitSpeedParticlesVB();
	void BuildSpeedVertexBuffer();
	void CreateShadowVertexIndexBuffers(D3DTLVERTEX *vertices, WORD *indices, UINT numVertices, UINT numIndices);
	//void FillReticleVertexBuffer(float width, float height /*float sz, float rhw*/);
	//void CreateReticleVertexBuffer();
	void CreateRandomVectorTexture();
	void DeleteRandomVectorTexture();
	void CreateGrayNoiseTexture();
	void DeleteGrayNoiseTexture();
	void Create3DVisionSignatureTexture();
	void Delete3DVisionTexture();
	void CreateTgSmushTexture(DWORD width, DWORD height);
	void DeleteTgSmushTexture();
	void ClearDynCockpitVector(dc_element DCElements[], int size);
	void ClearActiveCockpitVector(ac_element ACElements[], int size);

	void ResetDynamicCockpit();

	void ResetActiveCockpit();

	void ResetExtraTextures();
	int PushExtraTexture(ID3D11ShaderResourceView* srv);
	void InitScissorRect(D3D11_RECT* rect);

	HRESULT RenderMain(char* buffer, DWORD width, DWORD height, DWORD bpp, RenderMainColorKeyType useColorKey = RENDERMAIN_COLORKEY_20);

	HRESULT RetrieveBackBuffer(char* buffer, DWORD width, DWORD height, DWORD bpp);
	HRESULT RetrieveTextureBuffer(ID3D11Texture2D* textureBuffer, char* buffer, DWORD width, DWORD height, DWORD bpp);

	UINT GetMaxAnisotropy();

	void CheckMultisamplingSupport();

	bool IsTextureFormatSupported(DXGI_FORMAT format);

	bool BeginAnnotatedEvent(_In_ LPCWSTR Name);
	bool EndAnnotatedEvent();

	bool IsInConcourseHd();

	DWORD _displayWidth;
	DWORD _displayHeight;
	DWORD _displayBpp;
	DWORD _displayTempWidth;
	DWORD _displayTempHeight;
	DWORD _displayTempBpp;

	D3D_DRIVER_TYPE _d3dDriverType;
	D3D_FEATURE_LEVEL _d3dFeatureLevel;
	ComPtr<ID3D11Device> _d3dDevice;
	ComPtr<ID3D11DeviceContext> _d3dDeviceContext;
	ComPtr<ID3DUserDefinedAnnotation> _d3dAnnotation;
	ComPtr<IDXGISwapChain> _swapChain = nullptr;
	// Buffers/Textures
	ComPtr<ID3D11Texture2D> _backBuffer;
	ComPtr<ID3D11Texture2D> _offscreenBuffer;
	ComPtr<ID3D11Texture2D> _offscreenBufferHd; // Used to render the HD Concourse
	ComPtr<ID3D11Texture2D> _offscreenBufferHdBackground;
	ComPtr<ID3D11Texture2D> _offscreenBufferR; // When SteamVR is used, _offscreenBuffer becomes the left eye and this one becomes the right eye
	ComPtr<ID3D11Texture2D> _offscreenBufferAsInput;
	ComPtr<ID3D11Texture2D> _offscreenBufferAsInputR; // When SteamVR is used, this is the right eye as input buffer
	ComPtr<ID3D11Texture2D> _backgroundBuffer;        // MSAA, keeps the stellar background
	ComPtr<ID3D11Texture2D> _backgroundBufferAsInput; // Non-MSAA, associated with an SRV
	ComPtr<ID3D11Texture2D> _backgroundAuxBuffer;     // No MSAA, associated with an SRV
	ComPtr<ID3D11Texture2D> _transpBuffer1;           // MSAA, keeps the first transparency layer
	ComPtr<ID3D11Texture2D> _transpBufferAsInput1;    // Non-MSAA, associated with an SRV
	ComPtr<ID3D11Texture2D> _transpBuffer2;           // MSAA, keeps the second transparency layer
	ComPtr<ID3D11Texture2D> _transpBufferAsInput2;    // Non-MSAA, associated with an SRV
	ComPtr<ID3D11Texture2D> _enhancedHUDBuffer;       // Non-MSAA
	//ComPtr<ID3D11Texture2D> _textureCube;             // Non-MSAA
	ID3D11Texture2D* _textureCube;

	// Dynamic Cockpit
	ComPtr<ID3D11Texture2D> _offscreenBufferDynCockpit;    // Used to render the targeting computer dynamically <-- Need to re-check this claim
	ComPtr<ID3D11Texture2D> _offscreenBufferDynCockpitBG;  // Used to render the targeting computer dynamically <-- Need to re-check this claim
	ComPtr<ID3D11Texture2D> _offscreenAsInputDynCockpit;   // HUD elements buffer
	ComPtr<ID3D11Texture2D> _offscreenAsInputDynCockpitBG; // HUD element backgrounds buffer
	ComPtr<ID3D11Texture2D> _DCTextMSAA;				   // "RTV" to render text
	ComPtr<ID3D11Texture2D> _DCTextAsInput;				   // Resolved from DCTextMSAA for use in shaders
	ComPtr<ID3D11Texture2D> _ReticleBufMSAA;			   // "RTV" to render the HUD in VR mode
	ComPtr<ID3D11Texture2D> _ReticleBufAsInput;			   // Resolved from _ReticleBufMSAA for use in shaders
	// Barrel effect
	ComPtr<ID3D11Texture2D> _offscreenBufferPost;  // This is the output of the barrel effect
	ComPtr<ID3D11Texture2D> _offscreenBufferPostR; // This is the output of the barrel effect for the right image when using SteamVR
	ComPtr<ID3D11Texture2D> _steamVRPresentBuffer; // This is the buffer that will be presented in the monitor mirror window for SteamVR
	ComPtr<ID3D11Texture2D> _steamVROverlayBuffer; // This is the buffer that will be presented as a VR overlay.

	// ShaderToy effects
	ComPtr<ID3D11Texture2D> _shadertoyBufMSAA;
	ComPtr<ID3D11Texture2D> _shadertoyBufMSAA_R;
	ComPtr<ID3D11Texture2D> _shadertoyBuf;      // No MSAA
	ComPtr<ID3D11Texture2D> _shadertoyBufR;     // No MSAA
	ComPtr<ID3D11Texture2D> _shadertoyAuxBuf;   // No MSAA
	// Bloom
	ComPtr<ID3D11Texture2D> _offscreenBufferBloomMask;  // Used to render the bloom mask
	ComPtr<ID3D11Texture2D> _offscreenBufferAsInputBloomMask;  // Used to resolve offscreenBufferBloomMask
	ComPtr<ID3D11Texture2D> _bloomOutput1; // Used as a temporary buffer by SSDO
	// Bloom pyramid. Level i is rendered at 1/2^(i+1) of the screen resolution: _bloomLevel[i] holds
	// the blurred result and _bloomBlurTemp[i] the output of its horizontal blur pass. Their sizes
	// are rounded up, and the texels outside the bloom viewport stay at zero.
	ComPtr<ID3D11Texture2D> _bloomLevel[MAX_BLOOM_LEVELS];
	ComPtr<ID3D11Texture2D> _bloomBlurTemp[MAX_BLOOM_LEVELS];
	UINT _bloomLevelWidth[MAX_BLOOM_LEVELS] = {};
	UINT _bloomLevelHeight[MAX_BLOOM_LEVELS] = {};
	// Ambient Occlusion
	ComPtr<ID3D11Texture2D> _depthBuf;
	ComPtr<ID3D11Texture2D> _depthBufR;
	ComPtr<ID3D11Texture2D> _depthBufAsInput;
	ComPtr<ID3D11Texture2D> _depthBufAsInputR; // Used in SteamVR mode
	//ComPtr<ID3D11Texture2D> _bentBuf;		// No MSAA
	//ComPtr<ID3D11Texture2D> _bentBufR;		// No MSAA
	ComPtr<ID3D11Texture2D> _ssaoBuf;		// No MSAA
	ComPtr<ID3D11Texture2D> _ssaoBufR;		// No MSAA
	ComPtr<ID3D11Texture2D> _gtaoBuf;			// GTAO: bent normal + AO (No MSAA)
	ComPtr<ID3D11Texture2D> _bounceLightBuf;	// Indirect light: the bounce light, at GTAO's resolution (No MSAA)
	ComPtr<ID3D11Texture2D> _giBuf;				// Indirect light: the gathered light, at a quarter of the resolution (No MSAA)
	ComPtr<ID3D11Texture2D> _giDenoisedBuf;		// Indirect light: the gathered light after the denoise filter
	// The emitters' indirect light (pbr_gi_emitters), at half the size of the screen: the
	// emitters' light, the light gathered from it, and the same after its filters
	ComPtr<ID3D11Texture2D> _emittersBuf;
	ComPtr<ID3D11Texture2D> _emitterGIBuf;
	ComPtr<ID3D11Texture2D> _emitterGIDenoisedBuf;
	// The indirect light's temporal filter: its history, ping-pong (GITemporalCommon.h), at half
	// the size: rgb = light (debug colors in step 0), a = the depth it was computed at
	ComPtr<ID3D11Texture2D> _giHistoryBuf[4]; // GI temporal filter: [0..1] the bounce light's ping-pong, [2..3] the emitters'
	// The positions and normals of the indirect light's passes, with mips (GIGeomMipsCommon.h):
	// the GI filters read them, and so does the emitters' gather (pbr_gi_emitter_mips). Half
	// the size, rounded up so every level holds its used part. _giGeomMipsSRV sees all the
	// mips, the others one mip each, to build them.
	static const int GI_GEOM_MIP_LEVELS = 6;
	ComPtr<ID3D11Texture2D> _giGeomMipsBuf;
	ComPtr<ID3D11ShaderResourceView> _giGeomMipsSRV;
	ComPtr<ID3D11ShaderResourceView> _giGeomMipSRVs[GI_GEOM_MIP_LEVELS];
	ComPtr<ID3D11RenderTargetView> _giGeomMipRTVs[GI_GEOM_MIP_LEVELS];
	ComPtr<ID3D11Texture2D> _gtaoBufDenoised;	// GTAO after the denoise pass
	ComPtr<ID3D11Texture2D> _gtaoCoarseBuf;		// Coarse GTAO, quarter resolution, denoised
	// Shading System
	ComPtr<ID3D11Texture2D> _normBufMSAA;
	ComPtr<ID3D11Texture2D> _normBufMSAA_R;
	ComPtr<ID3D11Texture2D> _normBuf;		 // No MSAA so that it can be both bound to RTV and SRV
	ComPtr<ID3D11Texture2D> _normBufR;		 // No MSAA
	// The geometric normals (pbr_geometric_normals, GeomNormal.h): R8G8_UNORM, with _normBuf's
	// layout. UpdateGeomNormalBuffers() creates them only while they're used.
	ComPtr<ID3D11Texture2D> _geomNormBuf;
	ComPtr<ID3D11Texture2D> _geomNormBufMSAA;
	ComPtr<ID3D11RenderTargetView> _geomNormRTV;
	ComPtr<ID3D11ShaderResourceView> _geomNormSRV;
	ComPtr<ID3D11Texture2D> _ssaoMaskMSAA;
	ComPtr<ID3D11Texture2D> _ssaoMaskMSAA_R;
	ComPtr<ID3D11Texture2D> _ssaoMask;		 // No MSAA
	ComPtr<ID3D11Texture2D> _ssaoMaskR;		 // No MSAA
	ComPtr<ID3D11Texture2D> _ssMaskMSAA;	
	ComPtr<ID3D11Texture2D> _ssMaskMSAA_R;
	ComPtr<ID3D11Texture2D> _ssMask;		 // No MSAA
	ComPtr<ID3D11Texture2D> _ssMaskR;		 // No MSAA
	// Shadow Mapping
	ComPtr<ID3D11Texture2D> _shadowMap;
	ComPtr<ID3D11Texture2D> _shadowMapArray;
	ComPtr<ID3D11Texture2D> _shadowMapDebug; // TODO: Disable this before release
	ComPtr<ID3D11Texture2D> _csmMap;		 // Main render texture for CSM.
	ComPtr<ID3D11Texture2D> _csmArray;       // Cascaded Shadow Map array
	// Raytracing
	ComPtr<ID3D11Texture2D> _rtShadowMask;
	// The soft shadows, filtered at the mask's resolution (RTSoftShadowFilterCommon.h), for the
	// new PBR shading
	ComPtr<ID3D11Texture2D> _rtSoftShadowBuf;
	ComPtr<ID3D11RenderTargetView> _rtSoftShadowRTV;
	ComPtr<ID3D11ShaderResourceView> _rtSoftShadowSRV;
	ComPtr<ID3D11Texture2D> _rtShadowMaskR;
	// Generated/Procedural Textures
	ComPtr<ID3D11Texture2D> _grayNoiseTex;
	// 3D Vision
	// double-wide version of _offscreenBufferPost. We use this buffer to resize the _offscreenBuffer
	// to double-wide size while doing the barrel effect
	ComPtr<ID3D11Texture2D> _vision3DPost; 
	// We use this buffer to resolve _vision3DPost into a Non-MSAA buffer:
	ComPtr<ID3D11Texture2D> _vision3DNoMSAA;
	// We use this buffer to add the 3D vision signature
	ComPtr<ID3D11Texture2D> _vision3DStaging;
	// This texture stores the 3D vision signature.
	ComPtr<ID3D11Texture2D> _vision3DSignatureTex;
	// TgSmush
	ComPtr<ID3D11Texture2D> _tgSmushTex;

	// RTVs
	ComPtr<ID3D11RenderTargetView> _renderTargetView;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewHd; // Used to render to offscreenBufferHd
	ComPtr<ID3D11RenderTargetView> _renderTargetViewR; // When SteamVR is used, _renderTargetView is the left eye, and this one is the right eye
	// Dynamic Cockpit
	ComPtr<ID3D11RenderTargetView> _renderTargetViewDynCockpit; // Used to render the HUD to an offscreen buffer
	ComPtr<ID3D11RenderTargetView> _renderTargetViewDynCockpitBG; // Used to render the HUD to an offscreen buffer
	ComPtr<ID3D11RenderTargetView> _renderTargetViewDynCockpitAsInput; // RTV that writes to _offscreenBufferAsInputDynCockpit directly
	ComPtr<ID3D11RenderTargetView> _renderTargetViewDynCockpitAsInputBG; // RTV that writes to _offscreenBufferAsInputDynCockpitBG directly
	ComPtr<ID3D11RenderTargetView> _DCTextRTV;
	ComPtr<ID3D11RenderTargetView> _DCTextAsInputRTV;
	ComPtr<ID3D11RenderTargetView> _ReticleRTV;
	ComPtr<ID3D11RenderTargetView> _transp1RTV;
	ComPtr<ID3D11RenderTargetView> _transp2RTV;
	ComPtr<ID3D11RenderTargetView> _backgroundRTV;
	TransparentLayerSelector       _overrideRTV;
	// Barrel Effect
	ComPtr<ID3D11RenderTargetView> _renderTargetViewPost;  // Used for the barrel effect
	ComPtr<ID3D11RenderTargetView> _renderTargetViewPostR; // Used for the barrel effect (right image) when SteamVR is used.
	ComPtr<ID3D11RenderTargetView> _renderTargetViewSteamVRResize; // Used to resize the image before presenting it in the monitor window.
	ComPtr<ID3D11RenderTargetView> _renderTargetViewSteamVROverlayResize; // Used to resize the image before copying it to the VR overlay to present 2D mode images.

	// ShaderToy
	ComPtr<ID3D11RenderTargetView> _shadertoyRTV;
	ComPtr<ID3D11RenderTargetView> _shadertoyRTV_R;
	// Bloom
	ComPtr<ID3D11RenderTargetView> _renderTargetViewBloomMask  = NULL; // Renders to _offscreenBufferBloomMask
	ComPtr<ID3D11RenderTargetView> _inputBloomMaskRTV = NULL;  // Renders to _offscreenBufferAsInputBloomMask
	ComPtr<ID3D11RenderTargetView> _renderTargetViewBloom1;    // Renders to bloomOutput1
	ComPtr<ID3D11RenderTargetView> _bloomLevelRTV[MAX_BLOOM_LEVELS];
	ComPtr<ID3D11RenderTargetView> _bloomBlurTempRTV[MAX_BLOOM_LEVELS];
	// Ambient Occlusion
	ComPtr<ID3D11RenderTargetView> _renderTargetViewDepthBuf;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewDepthBufR;
	//ComPtr<ID3D11RenderTargetView> _renderTargetViewDepthBuf2;
	//ComPtr<ID3D11RenderTargetView> _renderTargetViewDepthBuf2R;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewBentBuf;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewBentBufR;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewSSAO;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewSSAO_R;
	ComPtr<ID3D11RenderTargetView> _gtaoRTV;
	ComPtr<ID3D11RenderTargetView> _bounceLightRTV;
	ComPtr<ID3D11RenderTargetView> _giRTV;
	ComPtr<ID3D11RenderTargetView> _giDenoisedRTV;
	ComPtr<ID3D11RenderTargetView> _emittersRTV;
	ComPtr<ID3D11RenderTargetView> _emitterGIRTV;
	ComPtr<ID3D11RenderTargetView> _emitterGIDenoisedRTV;
	ComPtr<ID3D11RenderTargetView> _giHistoryRTV[4];
	ComPtr<ID3D11RenderTargetView> _gtaoDenoisedRTV;
	ComPtr<ID3D11RenderTargetView> _gtaoCoarseRTV;
	// Shading System
	ComPtr<ID3D11RenderTargetView> _renderTargetViewNormBuf;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewNormBufR;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewSSAOMask;
	ComPtr<ID3D11RenderTargetView> _renderTargetViewSSMask;
	// Raytracing
	ComPtr<ID3D11RenderTargetView> _rtShadowMaskRTV;
	ComPtr<ID3D11RenderTargetView> _rtShadowMaskRTV_R;
	// 3D vision
	ComPtr<ID3D11RenderTargetView> _RTVvision3DPost; // Used for the "barrel" effect in 3D vision

	// SRVs
	ComPtr<ID3D11ShaderResourceView> _offscreenAsInputShaderResourceView;
	ComPtr<ID3D11ShaderResourceView> _offscreenAsInputShaderResourceViewR; // When SteamVR is enabled, this is the SRV for the right eye
	ComPtr<ID3D11ShaderResourceView> _offscreenBufferHdSRV; // Used to display the HD Concourse
	ComPtr<ID3D11ShaderResourceView> _backgroundBufferSRV;
	ComPtr<ID3D11ShaderResourceView> _backgroundAuxBufferSRV;
	ComPtr<ID3D11ShaderResourceView> _transp1SRV;
	ComPtr<ID3D11ShaderResourceView> _transp2SRV;
	//ComPtr<ID3D11ShaderResourceView> _textureCubeSRV;
	ID3D11ShaderResourceView* _textureCubeSRV = nullptr;
	// Dynamic Cockpit
	ComPtr<ID3D11ShaderResourceView> _offscreenAsInputDynCockpitSRV;    // SRV for HUD elements without background
	ComPtr<ID3D11ShaderResourceView> _offscreenAsInputDynCockpitBG_SRV; // SRV for HUD element backgrounds
	ComPtr<ID3D11ShaderResourceView> _DCTextSRV;						// SRV for the HUD text
	ComPtr<ID3D11ShaderResourceView> _ReticleSRV;						// SRV for the reticle
	ComPtr<ID3D11ShaderResourceView> _enhancedHUDSRV;
	// Shadertoy
	ComPtr<ID3D11ShaderResourceView> _shadertoySRV;
	ComPtr<ID3D11ShaderResourceView> _shadertoySRV_R;
	ComPtr<ID3D11ShaderResourceView> _shadertoyAuxSRV;
	// Bloom
	ComPtr<ID3D11ShaderResourceView> _offscreenAsInputBloomMaskSRV;
	ComPtr<ID3D11ShaderResourceView> _bloomOutput1SRV;     // SRV for bloomOutput1
	ComPtr<ID3D11ShaderResourceView> _bloomLevelSRV[MAX_BLOOM_LEVELS];
	ComPtr<ID3D11ShaderResourceView> _bloomBlurTempSRV[MAX_BLOOM_LEVELS];
	// Ambient Occlusion
	ComPtr<ID3D11ShaderResourceView> _depthBufSRV;    // SRV for depthBufAsInput
	ComPtr<ID3D11ShaderResourceView> _depthBufSRV_R;  // SRV for depthBufAsInputR
	//ComPtr<ID3D11ShaderResourceView> _bentBufSRV;     // SRV for bentBuf
	//ComPtr<ID3D11ShaderResourceView> _bentBufSRV_R;   // SRV for bentBufR
	ComPtr<ID3D11ShaderResourceView> _ssaoBufSRV;     // SRV for ssaoBuf
	ComPtr<ID3D11ShaderResourceView> _gtaoSRV;
	ComPtr<ID3D11ShaderResourceView> _bounceLightSRV;
	ComPtr<ID3D11ShaderResourceView> _giSRV;
	ComPtr<ID3D11ShaderResourceView> _giDenoisedSRV;
	ComPtr<ID3D11ShaderResourceView> _emittersSRV;
	ComPtr<ID3D11ShaderResourceView> _emitterGISRV;
	ComPtr<ID3D11ShaderResourceView> _emitterGIDenoisedSRV;
	ComPtr<ID3D11ShaderResourceView> _giHistorySRV[4];
	ComPtr<ID3D11ShaderResourceView> _gtaoDenoisedSRV;
	ComPtr<ID3D11ShaderResourceView> _gtaoCoarseSRV;
	ComPtr<ID3D11ShaderResourceView> _ssaoBufSRV_R;   // SRV for ssaoBuf
	// Shading System
	ComPtr<ID3D11ShaderResourceView> _normBufSRV;     // SRV for normBuf
	ComPtr<ID3D11ShaderResourceView> _normBufSRV_R;   // SRV for normBufR
	ComPtr<ID3D11ShaderResourceView> _ssaoMaskSRV;    // SRV for ssaoMask
	ComPtr<ID3D11ShaderResourceView> _ssaoMaskSRV_R;  // SRV for ssaoMaskR
	ComPtr<ID3D11ShaderResourceView> _ssMaskSRV;      // SRV for ssMask
	ComPtr<ID3D11ShaderResourceView> _ssMaskSRV_R;    // SRV for ssMaskR
	// Shadow Mapping
	ComPtr<ID3D11ShaderResourceView> _shadowMapArraySRV; // This is an array SRV
	ComPtr<ID3D11ShaderResourceView> _csmArraySRV;       // Cascaded Shadow Map array SRV
	//ComPtr<ID3D11ShaderResourceView> _shadowMapSingleSRV;
	//ComPtr<ID3D11ShaderResourceView> _shadowMapSRV_R;
	// Generated/Procedural Textures SRVs
	ComPtr<ID3D11ShaderResourceView> _grayNoiseSRV; // SRV for _grayNoise
	// 3D Vision
	ComPtr<ID3D11ShaderResourceView> _vision3DSignatureSRV; // SRV for _vision3DSignature
	// Raytracing
	ComPtr<ID3D11ShaderResourceView> _RTBvhSRV;
	ComPtr<ID3D11ShaderResourceView> _RTTLASBvhSRV;
	ComPtr<ID3D11ShaderResourceView> _RTMatricesSRV;
	// Raytracing Shadow Mask
	ComPtr<ID3D11ShaderResourceView> _rtShadowMaskSRV;
	ComPtr<ID3D11ShaderResourceView> _rtShadowMaskSRV_R;

	ComPtr<ID3D11Texture2D> _depthStencilL;
	ComPtr<ID3D11Texture2D> _depthStencilR;
	ComPtr<ID3D11Texture2D> _depthStencilHd = nullptr;
	ComPtr<ID3D11DepthStencilView> _depthStencilViewL;
	ComPtr<ID3D11DepthStencilView> _depthStencilViewR;
	ComPtr<ID3D11DepthStencilView> _depthStencilViewHd = nullptr;
	ComPtr<ID3D11DepthStencilView> _shadowMapDSV;
	ComPtr<ID3D11DepthStencilView> _csmMapDSV;
	//ComPtr<ID3D11DepthStencilView> _shadowMapDSV_R; // Do I really need a shadow map for the right eye? I don't think so...

	ComPtr<ID2D1Factory> _d2d1Factory;
	ComPtr<IDWriteFactory> _dwriteFactory;
	ComPtr<ID2D1RenderTarget> _d2d1RenderTarget;
	ComPtr<ID2D1RenderTarget> _d2d1OffscreenRenderTarget;
	ComPtr<ID2D1RenderTarget> _d2d1EnhancedHUDRenderTarget;
	ComPtr<ID2D1RenderTarget> _d2d1DCRenderTarget;
	ComPtr<ID2D1DrawingStateBlock> _d2d1DrawingStateBlock;

	ComPtr<ID3D11VertexShader> _mainVertexShader;
	ComPtr<ID3D11VertexShader> _mainVertexShaderVR;
	ComPtr<ID3D11InputLayout> _mainInputLayout;
	ComPtr<ID3D11PixelShader> _mainPixelShader;
	ComPtr<ID3D11PixelShader> _mainPixelShaderBpp2ColorKey20;
	ComPtr<ID3D11PixelShader> _mainPixelShaderBpp2ColorKey00;
	ComPtr<ID3D11PixelShader> _mainPixelShaderBpp4ColorKey20;
	ComPtr<ID3D11PixelShader> _steamVRMirrorPixelShader;
	ComPtr<ID3D11PixelShader> _barrelPixelShader;
	ComPtr<ID3D11PixelShader> _simpleResizePS;
	ComPtr<ID3D11PixelShader> _bloomHGaussPS;
	ComPtr<ID3D11PixelShader> _bloomHGaussPS_VR;
	ComPtr<ID3D11PixelShader> _bloomVGaussPS;
	ComPtr<ID3D11PixelShader> _bloomVGaussPS_VR;
	ComPtr<ID3D11PixelShader> _bloomCombinePS;
	ComPtr<ID3D11PixelShader> _bloomCombinePS_VR;
	ComPtr<ID3D11PixelShader> _ssaoPS;
	ComPtr<ID3D11PixelShader> _ssaoPS_VR;
	ComPtr<ID3D11PixelShader> _ssaoBlurPS;
	ComPtr<ID3D11PixelShader> _ssaoBlurPS_VR;
	ComPtr<ID3D11PixelShader> _ssaoAddPS;
	ComPtr<ID3D11PixelShader> _ssdoDirectPS;
	ComPtr<ID3D11PixelShader> _ssdoDirectPS_VR;
	ComPtr<ID3D11PixelShader> _ssdoIndirectPS;
	ComPtr<ID3D11PixelShader> _ssdoAddPS;
	ComPtr<ID3D11PixelShader> _ssdoAddPS_VR;
	ComPtr<ID3D11PixelShader> _pbrAddPS;
	ComPtr<ID3D11PixelShader> _pbrAddPS_VR;
	ComPtr<ID3D11PixelShader> _pbrAddV2PS;    // ssao_type = PBR_GI
	ComPtr<ID3D11PixelShader> _pbrAddV2PS_VR; // ssao_type = PBR_GI
	ComPtr<ID3D11PixelShader> _gtaoPS;              // GTAO, ssao_type = PBR_GI
	ComPtr<ID3D11PixelShader> _gtaoPS_VR;
	ComPtr<ID3D11PixelShader> _gtaoBitmaskPS;       // GTAO with bitmask AO (pbr_gtao_bitmask_ao)
	ComPtr<ID3D11PixelShader> _gtaoBitmaskPS_VR;
	ComPtr<ID3D11PixelShader> _gtaoDenoisePS;
	ComPtr<ID3D11PixelShader> _gtaoDenoisePS_VR;
	ComPtr<ID3D11PixelShader> _giBounceLightPS;     // Indirect light: the bounce light pass
	ComPtr<ID3D11PixelShader> _giBounceLightPS_VR;
	ComPtr<ID3D11PixelShader> _gtaoGIPS;            // GTAO with the indirect light's gather (SM 5.0,
	ComPtr<ID3D11PixelShader> _gtaoGIPS_VR;         // only created with feature level 11)
	ComPtr<ID3D11PixelShader> _giTemporalPS;        // The indirect light's temporal filter (SM 5.0,
	ComPtr<ID3D11PixelShader> _giTemporalPS_VR;     // only created with feature level 11)
	ComPtr<ID3D11PixelShader> _fogGridPS;           // TEMPORARY (fog, step 2): the test grid
	ComPtr<ID3D11PixelShader> _fogGridPS_VR;
	ComPtr<ID3D11PixelShader> _cloudsPS;            // Volumetric clouds (CloudsCommon.h)
	ComPtr<ID3D11PixelShader> _cloudsPS_VR;
	ComPtr<ID3D11PixelShader> _cloudsUpsamplePS;    // The clouds' upscale (CloudsUpsampleCommon.h)
	ComPtr<ID3D11PixelShader> _cloudsUpsamplePS_VR;
	ComPtr<ID3D11PixelShader> _cloudsTemporalPS;    // The clouds' temporal filter (CloudsTemporalCommon.h)
	ComPtr<ID3D11PixelShader> _cloudsTemporalPS_VR;
	// The dynamic lights' clusters (LightClustersDefs.h)
	ComPtr<ID3D11ComputeShader> _lightClustersBuildCS;
	ComPtr<ID3D11ComputeShader> _cloudsFroxelsCS; // The clouds' light volume (CloudsFroxels.hlsl)
	ComPtr<ID3D11ComputeShader> _cloudsFroxelSurfaceCS; // Its farthest surface per cell column
	ComPtr<ID3D11ComputeShader> _cloudsFroxelSurfaceCS_VR;
	// The cloud emitters' hierarchy (CloudsEmitterTreeDefs.h): its base level and the 2x2 sums
	ComPtr<ID3D11ComputeShader> _cloudsEmitterTreeBaseCS;
	ComPtr<ID3D11ComputeShader> _cloudsEmitterTreeBaseCS_VR;
	ComPtr<ID3D11ComputeShader> _cloudsEmitterTreeReduceCS;
	ComPtr<ID3D11PixelShader> _giDenoisePS;         // Indirect light: the denoise filter
	ComPtr<ID3D11PixelShader> _giDenoisePS_VR;
	ComPtr<ID3D11PixelShader> _giBlurPS;            // Indirect light: the wider filter (pbr_gi_blur_radius)
	ComPtr<ID3D11PixelShader> _giBlurPS_VR;
	ComPtr<ID3D11PixelShader> _giEmittersPS;        // Indirect light: the emitters' light (pbr_gi_emitters)
	ComPtr<ID3D11PixelShader> _giEmittersPS_VR;
	ComPtr<ID3D11PixelShader> _giGeomMipsPS;        // Indirect light: the mips of the emitters' gather (pbr_gi_emitter_mips)
	ComPtr<ID3D11PixelShader> _giGeomMipsPS_VR;
	ComPtr<ID3D11PixelShader> _headLightsPS;
	ComPtr<ID3D11PixelShader> _headLightsPS_VR;
	ComPtr<ID3D11PixelShader> _headLightsSSAOPS;
	ComPtr<ID3D11PixelShader> _ssdoBlurPS;
	ComPtr<ID3D11PixelShader> _ssdoBlurPS_VR;
	ComPtr<ID3D11PixelShader> _deathStarPS;
	ComPtr<ID3D11PixelShader> _hyperEntryPS;
	ComPtr<ID3D11PixelShader> _hyperExitPS;
	ComPtr<ID3D11PixelShader> _hyperTunnelPS;
	ComPtr<ID3D11PixelShader> _hyperZoomPS;
	ComPtr<ID3D11PixelShader> _hyperComposePS;
	ComPtr<ID3D11PixelShader> _hyperComposePS_VR;
	ComPtr<ID3D11PixelShader> _laserPointerPS;
	ComPtr<ID3D11PixelShader> _laserPointerPS_VR;
	ComPtr<ID3D11PixelShader> _fxaaPS;
	ComPtr<ID3D11PixelShader> _fxaaPS_VR;
	ComPtr<ID3D11PixelShader> _externalHUDPS;
	ComPtr<ID3D11PixelShader> _externalHUDPS_VR;
	ComPtr<ID3D11PixelShader> _sunShaderPS;
	ComPtr<ID3D11PixelShader> _sunFlareShaderPS;
	ComPtr<ID3D11PixelShader> _sunFlareShaderPS_VR;
	ComPtr<ID3D11PixelShader> _sunFlareComposeShaderPS;
	ComPtr<ID3D11PixelShader> _sunFlareComposeShaderPS_VR;
	ComPtr<ID3D11PixelShader> _edgeDetectorPS;
	ComPtr<ID3D11PixelShader> _starDebugPS;
	ComPtr<ID3D11PixelShader> _lavaPS;
	ComPtr<ID3D11PixelShader> _explosionPS;
	ComPtr<ID3D11PixelShader> _alphaToBloomPS;
	ComPtr<ID3D11PixelShader> _noGlassPS;
	// The following is not a mistake. We need an ID3D11PixelShader *, not a
	// ComPtr<ID3D11PixelShader>. Not entirely sure why, but I believe using
	// the ComPtr inadvertently messes up the refcount and causes a crash when
	// starting the game. Just as quickly as InitPixelShader() is called.
	ID3D11PixelShader *_currentPixelShader;
	ComPtr<ID3D11SamplerState> _repeatSamplerState;
	ComPtr<ID3D11SamplerState> _noInterpolationSamplerState;
	
	ComPtr<ID3D11PixelShader> _speedEffectPS;
	ComPtr<ID3D11PixelShader> _speedEffectPS_VR;
	ComPtr<ID3D11PixelShader> _addGeomPS;
	ComPtr<ID3D11PixelShader> _addGeomComposePS;

	ComPtr<ID3D11PixelShader> _shadowMapPS;
	ComPtr<ID3D11SamplerState> _shadowPCFSamplerState;

	ComPtr<ID3D11PixelShader> _singleBarrelPixelShader;
	ComPtr<ID3D11RasterizerState> _mainRasterizerState;
	ComPtr<ID3D11SamplerState> _mainSamplerState;
	// Linear filtering, returns zero outside the texture. Used by the bloom passes
	ComPtr<ID3D11SamplerState> _bloomSamplerState;
	ComPtr<ID3D11SamplerState> _mirrorSamplerState;
	ComPtr<ID3D11BlendState> _mainBlendState;
	ComPtr<ID3D11DepthStencilState> _mainDepthState;
	ComPtr<ID3D11Buffer> _mainVertexBuffer;
	ComPtr<ID3D11Buffer> _steamVRPresentVertexBuffer; // Used in SteamVR mode to correct the image presented on the monitor
	ComPtr<ID3D11Buffer> _mainIndexBuffer;
	ComPtr<ID3D11Texture2D> _mainDisplayTexture;
	ComPtr<ID3D11ShaderResourceView> _mainDisplayTextureView;
	ComPtr<ID3D11Texture2D> _mainDisplayTextureTemp;
	ComPtr<ID3D11ShaderResourceView> _mainDisplayTextureViewTemp;

	ComPtr<ID3D11VertexShader> _vertexShader;
	ComPtr<ID3D11VertexShader> _sbsVertexShader;
	ComPtr<ID3D11VertexShader> _datVertexShaderVR;
	ComPtr<ID3D11VertexShader> _passthroughVertexShader;
	ComPtr<ID3D11VertexShader> _speedEffectVS;
	ComPtr<ID3D11VertexShader> _speedEffectVS_VR;
	ComPtr<ID3D11VertexShader> _addGeomVS;
	ComPtr<ID3D11VertexShader> _shadowMapVS;
	ComPtr<ID3D11VertexShader> _hangarShadowMapVS;
	ComPtr<ID3D11VertexShader> _csmVS;
	ComPtr<ID3D11InputLayout> _inputLayout;
	ComPtr<ID3D11InputLayout> _shadowMapInputLayout;
	ComPtr<ID3D11PixelShader> _pixelShaderTexture;
	ComPtr<ID3D11PixelShader> _pixelShaderDC;
	ComPtr<ID3D11PixelShader> _pixelShaderDCHolo;
	ComPtr<ID3D11PixelShader> _pixelShaderEmptyDC;
	ComPtr<ID3D11PixelShader> _pixelShaderHUD;
	ComPtr<ID3D11PixelShader> _enhancedHudPS;
	ComPtr<ID3D11PixelShader> _pixelShaderSolid;
	ComPtr<ID3D11PixelShader> _pixelShaderClearBox;
	ComPtr<ID3D11PixelShader> _pixelShaderAnim;
	ComPtr<ID3D11PixelShader> _pixelShaderAnimDAT;
	ComPtr<ID3D11PixelShader> _pixelShaderGreeble;
	ComPtr<ID3D11PixelShader> _pixelShaderVRGeom;
	ComPtr<ID3D11PixelShader> _levelsPS;
	ComPtr<ID3D11PixelShader> _rtShadowMaskPS;
	ComPtr<ID3D11PixelShader> _rtShadowMaskPS_VR;
	// TEMPORARY diagnostics (Ctrl+Alt+T): the mask without the traversal, and the heat map's
	ComPtr<ID3D11PixelShader> _rtShadowMaskDiagNoTracePS;
	ComPtr<ID3D11PixelShader> _rtShadowMaskDiagHeatPS;
	ComPtr<ID3D11PixelShader> _rtSoftShadowFilterPS;
	ComPtr<ID3D11PixelShader> _rtSoftShadowFilterPS_VR;

	ComPtr<ID3D11RasterizerState> _rasterizerState;
	//ComPtr<ID3D11RasterizerState> _sm_rasterizerState; // TODO: Remove this if proven useless
	ComPtr<ID3D11Buffer> _VSConstantBuffer;
	ComPtr<ID3D11Buffer> _VSMatrixBuffer;
	ComPtr<ID3D11Buffer> _shadingSysBuffer;
	ComPtr<ID3D11Buffer> _gtaoConstantBuffer;
	ComPtr<ID3D11Buffer> _giTemporalConstantBuffer;
	ComPtr<ID3D11Buffer> _fogGridConstantBuffer;   // TEMPORARY (fog, step 2)
	ComPtr<ID3D11Buffer> _cloudsConstantBuffer;
	ComPtr<ID3D11Buffer> _lightClustersConstantBuffer;
	ComPtr<ID3D11Buffer> _PSConstantBuffer;
	ComPtr<ID3D11Buffer> _PSConstantBufferDC;
	ComPtr<ID3D11Buffer> _barrelConstantBuffer;
	ComPtr<ID3D11Buffer> _bloomConstantBuffer;
	ComPtr<ID3D11Buffer> _ssaoConstantBuffer;
	ComPtr<ID3D11Buffer> _hyperspaceConstantBuffer;
	ComPtr<ID3D11Buffer> _laserPointerConstantBuffer;
	ComPtr<ID3D11Buffer> _mainShadersConstantBuffer;
	ComPtr<ID3D11Buffer> _shadowMappingVSConstantBuffer;
	ComPtr<ID3D11Buffer> _shadowMappingPSConstantBuffer;
	ComPtr<ID3D11Buffer> _metricRecVSConstantBuffer;
	ComPtr<ID3D11Buffer> _metricRecPSConstantBuffer;

	ComPtr<ID3D11Buffer> _postProcessVertBuffer;
	ComPtr<ID3D11Buffer> _HUDVertexBuffer;
	ComPtr<ID3D11Buffer> _clearHUDVertexBuffer;
	ComPtr<ID3D11Buffer> _hyperspaceVertexBuffer;
	ComPtr<ID3D11Buffer> _speedParticlesVertexBuffer;
	ComPtr<ID3D11Buffer> _shadowVertexBuffer;
	ComPtr<ID3D11Buffer> _shadowIndexBuffer;
	ComPtr<ID3D11Buffer> _OPTMeshTransformCB;

	// Raytracing
	ComPtr<ID3D11Buffer> _RTConstantsBuffer;
	ComPtr<ID3D11Buffer> _RTBvh;
	ComPtr<ID3D11Buffer> _RTTLASBvh;
	ComPtr<ID3D11Buffer> _RTMatrices;

	// VR Geometry
	ComPtr<ID3D11Buffer> _VRGeometryCBuffer;

	//ComPtr<ID3D11Buffer> _reticleVertexBuffer;
	bool _bHUDVerticesReady;

	// Dynamic Cockpit coverTextures:
	// The line below had a hard-coded max of 40. I think it should be
	// MAX_DC_SRC_ELEMENTS instead... but if something explodes in DC, it
	// might be because of this.
	// I think it was just dumb luck that I put the "40" in there and didn't
	// overflow it when I added more slots.
	ComPtr<ID3D11ShaderResourceView> dc_coverTexture[MAX_DC_SRC_ELEMENTS];

	// Extra textures. For now, these textures will be used to do animations.
	// We'll simply put the animation textures here, one after the other, no
	// matter where they come from. The materials should have pointers/indices
	// into this vector and it should be cleared every time a new mission
	// is loaded (or just piggy-back where we clear the material properties)
	//std::vector<ComPtr<ID3D11ShaderResourceView>> _extraTextures;
	std::vector<ID3D11ShaderResourceView *> _extraTextures;

	//ComPtr<ID3D11ShaderResourceView> _extraTextures[MAX_EXTRA_TEXTURES];
	//int _numExtraTextures;

	BOOL _useAnisotropy;
	BOOL _useMultisampling;
	DXGI_SAMPLE_DESC _sampleDesc;
	UINT _backbufferWidth;
	UINT _backbufferHeight;
	DXGI_RATIONAL _refreshRate;
	// True when the swap chain allows tearing (AllowTearing in ddraw.cfg, if the system supports it)
	bool _tearingActive = false;
	// The flags for _swapChain->Present(syncInterval, ...): with tearing, the frames aren't paced by
	// the compositor when VSync is off (syncInterval 0)
	UINT GetPresentFlags(UINT syncInterval) const
	{
		return (_tearingActive && syncInterval == 0) ? DXGI_PRESENT_ALLOW_TEARING : 0;
	}
	bool _are16BppTexturesSupported;
	bool _use16BppMainDisplayTexture;
	DWORD _mainDisplayTextureBpp;

	float clearColor[4];
	float clearColorRGBA[4];
	float clearDepth;
	bool sceneRendered;
	bool sceneRenderedEmpty;
	bool inScene;
	bool inSceneBackbufferLocked;

	int _tgSmushTexWidth;
	int _tgSmushTexHeight;

	PrimarySurface* _primarySurface;
	DepthSurface* _depthSurface;
	BackbufferSurface* _backbufferSurface;
	FrontbufferSurface* _frontbufferSurface;
	OffscreenSurface* _offscreenSurface;

	void (*_surfaceDcCallback)();
};

extern DeviceResources* g_deviceResources;
