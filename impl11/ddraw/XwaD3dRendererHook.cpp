/*
 * List of known issues:
 * - The Map was semi-fixed apparently as a side-effect of fixing the artifacts in the CMD.
 *   Turns out the map lines were being captured in the Dynamic Cockpit FG buffer, probably
 *   because we didn't detect the miniature being rendered when in map mode.
 * - The Map sometimes does not render the wireframe model.
 *
 * New ideas that might be possible now:
 *
 * - Control the position of ships hypering in or out. Make them *snap* into place
 * - Aiming Reticle with lead
 * - Global shadow mapping?
 * - Parallax mapping: we have the OPT -> Viewspace transform matrix now!
 *
 * - Universal head tracking through the tranformWorldView matrix. DONE -- thanks m0rgg.
 * - Ray-tracing? Do we have all the unculled, unclipped 3D data now?
 *		Use Intel Embree to build the BVH, one ray per pixel to compute global shadows
 *		outside the cockpit. DONE.
 * - Animate the 3D cockpit. Moving joysticks, targetting computer, etc. DONE.
 * - Per-craft damage textures. DONE.

 The opt filename is stored in char* s_XwaIOFileName = (char*)0x0080DA60;

JeremyaFr:
@blue_max Hello, Here is some infos about the backdrops.
To preview backdrops for a given mission, you can take a look to the source code
of XwaMission3DViewer: https://github.com/JeremyAnsel/XwaMission3DViewer
To see how starfield backdrops are added to skirmish mission, you can take a look to the
source code of the backdrops hook: https://github.com/JeremyAnsel/xwa_hooks/tree/master/xwa_hook_backdrops
When the game creates the backdrops, it can write debug messages. You can see them with
the deusdbg command line by enabling the Backdrops messages: https://www.xwaupgrade.com/phpBB3008/viewtopic.php?f=10&t=10516
Do you want to know how the game generate these messages?

Backdrops messages look like:
- "Created backdrop %d : %d, side %d, from world %d, %d, %d to world %d, %d, %d.\n"
- "Set backdrop scale %f, intensity %f, R%f, G%f, B%f, flags %d, imgnum %d.\n"

 */
#include "common.h"
#include <vector>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <tuple>
#include <filesystem>

#include "hookexe.h"
#include "XwaD3dRendererHook.h"
#include "EffectsRenderer.h"
#include "SteamVRRenderer.h"
#include "DirectSBSRenderer.h"
#include "XwaTextureData.h"
#include "Clouds.h"
#include "HDRCubeMap.h"

#include <DDSTextureLoader.h>
#include <WICTextureLoader.h>

namespace fs = std::filesystem;

#ifdef _DEBUG
#include "../Debug/XwaD3dVertexShader.h"
#include "../Debug/XwaD3dPixelShader.h"
#include "../Debug/XwaD3dShadowVertexShader.h"
#include "../Debug/XwaD3dShadowPixelShader.h"
#include "../Debug/XwaD3DTechRoomPixelShader.h"
#include "../Debug/CubeMapPrefilterCS.h"
#else
#include "../Release/XwaD3dVertexShader.h"
#include "../Release/XwaD3dPixelShader.h"
#include "../Release/XwaD3dShadowVertexShader.h"
#include "../Release/XwaD3dShadowPixelShader.h"
#include "../Release/XwaD3DTechRoomPixelShader.h"
#include "../Release/CubeMapPrefilterCS.h"
#endif

#undef LOGGER_DUMP
#define LOGGER_DUMP 0

#if LOGGER_DUMP

static int s_currentFrameIndex;
static std::string g_currentTextureName;

std::ofstream& get_d3d_file()
{
	static std::ofstream g_d3d_file;
	static bool initialized = false;

	if (!initialized)
	{
		initialized = true;
		g_d3d_file.open("ddraw_d3d.txt");
	}

	return g_d3d_file;
}

void DumpConstants(D3dConstants& constants)
{
	std::ostringstream str;
	str << std::setprecision(30);

	str << "\tConstants" << std::endl;
	str << "\t" << constants.viewportScale[0] << "; " << constants.viewportScale[1] << "; " << constants.viewportScale[2] << "; " << constants.viewportScale[3] << std::endl;
	str << "\t" << constants.projectionValue1 << std::endl;
	str << "\t" << constants.projectionValue2 << std::endl;
	str << "\t" << constants.projectionDeltaX << std::endl;
	str << "\t" << constants.projectionDeltaY << std::endl;

	str << "\t" << constants.transformWorldView[0] << "; " << constants.transformWorldView[1] << "; " << constants.transformWorldView[2] << "; " << constants.transformWorldView[3] << std::endl;
	str << "\t" << constants.transformWorldView[4] << "; " << constants.transformWorldView[5] << "; " << constants.transformWorldView[6] << "; " << constants.transformWorldView[7] << std::endl;
	str << "\t" << constants.transformWorldView[8] << "; " << constants.transformWorldView[9] << "; " << constants.transformWorldView[10] << "; " << constants.transformWorldView[11] << std::endl;
	str << "\t" << constants.transformWorldView[12] << "; " << constants.transformWorldView[13] << "; " << constants.transformWorldView[14] << "; " << constants.transformWorldView[15] << std::endl;

	get_d3d_file() << str.str() << std::endl;
}

void DumpFrame()
{
	std::ostringstream str;

	str << "\tFRAME " << s_currentFrameIndex;
	str << std::endl;

	get_d3d_file() << str.str() << std::endl;

	s_currentFrameIndex++;
}

void DumpSurface()
{
	std::ostringstream str;

	str << "\tSURFACE " << g_currentTextureName;
	str << std::endl;

	get_d3d_file() << str.str() << std::endl;
}

void DumpVector3(XwaVector3* vertices, int count)
{
	std::ostringstream str;
	str << std::setprecision(30);

	for (int index = 0; index < count; index++)
	{
		XwaVector3 v = vertices[index];

		str << "\tVERT" << index << ":";
		str << "\t( " << v.x << "\t; " << v.y << "\t; " << v.z << " )";
		str << std::endl;
	}

	get_d3d_file() << str.str() << std::endl;
}

void DumpTextureVertices(XwaTextureVertex* vertices, int count)
{
	std::ostringstream str;
	str << std::setprecision(30);

	for (int index = 0; index < count; index++)
	{
		XwaTextureVertex v = vertices[index];

		str << "\tTEX" << index << ":";
		str << "\t( " << v.u << "\t; " << v.v << " )";
		str << std::endl;
	}

	get_d3d_file() << str.str() << std::endl;
}

void DumpD3dVertices(D3dVertex* vertices, int count)
{
	std::ostringstream str;

	for (int index = 0; index < count; index++)
	{
		D3dVertex v = vertices[index];

		str << "\tTRI" << index << ":";
		str << "\t( " << v.iV << "\t; " << v.iT << " )";
		str << std::endl;
	}

	get_d3d_file() << str.str() << std::endl;
}

#endif

#define VERBOSE_OPT_OUTPUT 0

D3dRendererType g_D3dRendererType;

bool g_isInRenderLasers = false;
bool g_isInRenderMiniature = false;
bool g_isInRenderHyperspaceLines = false;

RendererType g_rendererType = RendererType_Unknown;

bool g_bDumpOptNodes = false;
char g_curOPTLoaded[MAX_OPT_NAME];
// Used to tag which meshes have been parsed by the Opt Parser.
// This map is used just to avoid parsing the same mesh more than once.
// Parsing is needed for BVH construction and Tangent maps
std::map<int, int> g_MeshTagMap;
// Maps Face Groups to LOD.
std::map<int, int> g_FGToLODMap;

// Maps meshes to its list of Face Groups (including all LODs).
// This map is used to compute the tangents for normal mapping.
std::map<int, std::vector<FGData>> g_meshToFGMap;

// Backdrops
bool g_bBackdropsReset = true;
int g_iBackdropsToTag = -1, g_iBackdropsTagged = 0;
std::map<int, int> g_BackdropIdToGroupId;
std::map<int, bool> g_StarfieldGroupIdImageIdMap;
std::map<int, bool> g_DisabledGroupIdImageIdMap;
std::map<int, bool> g_EnabledOvrGroupIdImageIdMap;
std::map<int, void*> g_GroupIdImageIdToTextureMap;
Direct3DTexture* g_StarfieldSRVs[STARFIELD_TYPE::MAX] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };

CubeMapData g_CubeMaps;

int DumpTriangle(const std::string& name, FILE* file, int OBJindex, const XwaVector3& v0, const XwaVector3& v1, const XwaVector3& v2);
int32_t MakeMeshKey(const SceneCompData* scene);
void RTResetBlasIDs();
void ComputeTreeStats(IGenericTreeNode* root);

std::vector<std::string> GetFileLines(const std::string& path, const std::string& section = std::string());
std::string GetFileKeyValue(const std::vector<std::string>& lines, const std::string& key, const std::string& defaultValue = "");
int GetFileKeyValueInt(const std::vector<std::string>& lines, const std::string& key, int defaultValue = 0);
float GetFileKeyValueFloat(const std::vector<std::string>& lines, const std::string& key, float defaultValue = 0.0f);

void PopulateBackdropsMap(std::string& list, std::map<int, bool>& map);

XwaVector3 cross(const XwaVector3 &v0, const XwaVector3 &v1)
{
	float x = v0.y * v1.z - v0.z * v1.y;
	float y = v0.z * v1.x - v0.x * v1.z;
	float z = v0.x * v1.y - v0.y * v1.x;

	return XwaVector3(x, y, z);
}

static XwaVector3 orthogonalize(XwaVector3 N, XwaVector3 T)
{
	// Another way to orthogonalize T would be:
	// T = normalize(T - N * dot(N, T));
	XwaVector3 B = cross(T, N);
	return cross(N, B);
}

bool LoadTangentMap(uint32_t ID, uint32_t &NumTangents, XwaVector3 **Tangents) {
	// This mesh may have a tangent map. Let's try and load it here.
	char sTanFile[256];
	sprintf_s(sTanFile, 256, "Effects\\TangentMaps\\%x.tan", ID);
	
	NumTangents = 0;
	*Tangents = nullptr;

	FILE *file = nullptr;
	fopen_s(&file, sTanFile, "rb");
	if (file == nullptr)
		return false;
	
	fread_s(&NumTangents, sizeof(uint32_t), sizeof(uint32_t), 1, file);
	//log_debug("[DBG] Tangent Id: %x, NumTangents: %u", ID, NumTangents);
	
	float *buffer = new float[NumTangents * 3];
	fread_s(buffer, NumTangents * sizeof(float) * 3, sizeof(float), NumTangents * 3, file);

	*Tangents = (XwaVector3 *)buffer;
	//delete[] buffer;

	fclose(file);

	return true;
}

D3dRenderer::D3dRenderer()
{
	_isInitialized = false;
	_isRTInitialized = false;
	//_meshBufferInitialCount = 65536; // Not actually used anywhere at all
	_lastMeshVertices = nullptr;
	_lastMeshVerticesView = nullptr;
	_lastMeshVertexNormals = nullptr;
	_lastMeshVertexNormalsView = nullptr;
	_lastMeshVertexTangentsView = nullptr;
	_lastMeshTextureVertices = nullptr;
	_lastMeshTextureVerticesView = nullptr;
	_constants = {};
	_viewport = {};
	_currentOptMeshIndex = -1;
}

static void ReloadHDRCubeMapsIfRequested();
void DisplayTimedMessage(uint32_t seconds, int row, const char* msg); // PrimarySurface.cpp

void D3dRenderer::SceneBegin(DeviceResources* deviceResources)
{
	_deviceResources = deviceResources;
	// Ctrl+Alt+L: the HDR cubemaps whose settings changed
	ReloadHDRCubeMapsIfRequested();

	_deviceResources->BeginAnnotatedEvent(L"D3dRendererScene");

	if (!_isInitialized)
	{
		Initialize();
		_isInitialized = true;
	}

	_totalVerticesCount = 0;
	_totalTrianglesCount = 0;

	_lastMeshVertices = nullptr;
	_lastMeshVerticesView = nullptr;
	_lastMeshVertexNormals = nullptr;
	_lastMeshVertexNormalsView = nullptr;
	_lastMeshVertexTangentsView = nullptr;
	_lastMeshTextureVertices = nullptr;
	_lastMeshTextureVerticesView = nullptr;

	GetViewport(&_viewport);
	GetViewportScale(_constants.viewportScale);
	// Update g_bInTechGlobe
	InTechGlobe();
	InBriefingRoom();
	InSkirmishShipScreen();

#if LOGGER_DUMP
	DumpFrame();
#endif
}

void D3dRenderer::SceneEnd()
{
	_deviceResources->EndAnnotatedEvent();
}

void D3dRenderer::FlightStart()
{
	_lastMeshVertices = nullptr;
	_lastMeshVertexNormals = nullptr;
	_lastMeshTextureVertices = nullptr;

	_meshVerticesViews.clear();
	_meshNormalsViews.clear();
	_meshTangentsViews.clear();
	_meshTextureCoordsViews.clear();
	_vertexBuffers.clear();
	_triangleBuffers.clear();
	_vertexCounters.clear();
	_AABBs.clear();
	_centers.clear();
	_LBVHs.clear();
	// g_meshToFGMap is cleared in DeviceResources::OnSizeChanged().
	// The reason for that is that pressing H to restart a mission will cause this class to
	// be re-created; but the D3dRendererOptNodeHook() will not get called again and that's
	// where g_meshToFGMap is populated. Hence, if we clear g_meshToFGMap here, it won't be
	// repopulated when the mission restarts this way.

#if LOGGER_DUMP
	s_currentFrameIndex = 0;
#endif
}

void D3dRenderer::MainSceneHook(const SceneCompData* scene)
{
	ID3D11DeviceContext* context = _deviceResources->_d3dDeviceContext;

	ComPtr<ID3D11Buffer> oldVSConstantBuffer;
	ComPtr<ID3D11Buffer> oldPSConstantBuffer;
	ComPtr<ID3D11ShaderResourceView> oldVSSRV[3];
	context->VSGetConstantBuffers(0, 1, oldVSConstantBuffer.GetAddressOf());
	context->PSGetConstantBuffers(0, 1, oldPSConstantBuffer.GetAddressOf());
	context->VSGetShaderResources(0, 3, oldVSSRV[0].GetAddressOf());

	context->VSSetConstantBuffers(0, 1, _constantBuffer.GetAddressOf());
	context->PSSetConstantBuffers(0, 1, _constantBuffer.GetAddressOf());
	_deviceResources->InitRasterizerState(g_isInRenderLasers ? _rasterizerState : _rasterizerStateCull);
	_deviceResources->InitSamplerState(_samplerState.GetAddressOf(), nullptr);

	if (scene->TextureAlphaMask == 0)
	{
		_deviceResources->InitBlendState(_solidBlendState, nullptr);
		_deviceResources->InitDepthStencilState(_solidDepthState, nullptr);
	}
	else
	{
		_deviceResources->InitBlendState(_transparentBlendState, nullptr);
		_deviceResources->InitDepthStencilState(_transparentDepthState, nullptr);
	}

	_deviceResources->InitViewport(&_viewport);
	_deviceResources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	_deviceResources->InitInputLayout(_inputLayout);
	_deviceResources->InitVertexShader(_vertexShader);
	_deviceResources->InitPixelShader(_pixelShader);

	UpdateTextures(scene);
	UpdateMeshBuffers(scene);
	UpdateVertexAndIndexBuffers(scene);
	UpdateConstantBuffer(scene);
	RenderScene();

	context->VSSetConstantBuffers(0, 1, oldVSConstantBuffer.GetAddressOf());
	context->PSSetConstantBuffers(0, 1, oldPSConstantBuffer.GetAddressOf());
	context->VSSetShaderResources(0, 3, oldVSSRV[0].GetAddressOf());

#if LOGGER_DUMP
	DumpConstants(_constants);
	DumpSurface();
	DumpVector3(scene->MeshVertices, *(int*)((int)scene->MeshVertices - 8));
	DumpTextureVertices(scene->MeshTextureVertices, *(int*)((int)scene->MeshTextureVertices - 8));
	DumpD3dVertices(_vertices.data(), _verticesCount);
#endif
}

void D3dRenderer::HangarShadowSceneHook(const SceneCompData* scene)
{
	ID3D11DeviceContext* context = _deviceResources->_d3dDeviceContext;

	ComPtr<ID3D11Buffer> oldVSConstantBuffer;
	ComPtr<ID3D11Buffer> oldPSConstantBuffer;
	ComPtr<ID3D11ShaderResourceView> oldVSSRV[3];
	context->VSGetConstantBuffers(0, 1, oldVSConstantBuffer.GetAddressOf());
	context->PSGetConstantBuffers(0, 1, oldPSConstantBuffer.GetAddressOf());
	context->VSGetShaderResources(0, 3, oldVSSRV[0].GetAddressOf());

	context->VSSetConstantBuffers(0, 1, _constantBuffer.GetAddressOf());
	context->PSSetConstantBuffers(0, 1, _constantBuffer.GetAddressOf());
	_deviceResources->InitRasterizerState(_rasterizerState);
	_deviceResources->InitSamplerState(_samplerState.GetAddressOf(), nullptr);

	_deviceResources->InitBlendState(_solidBlendState, nullptr);
	_deviceResources->InitDepthStencilState(_solidDepthState, nullptr, 0U);

	_deviceResources->InitViewport(&_viewport);
	_deviceResources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	_deviceResources->InitInputLayout(_inputLayout);
	_deviceResources->InitVertexShader(_shadowVertexShader);
	_deviceResources->InitPixelShader(_shadowPixelShader);

	UpdateTextures(scene);
	UpdateMeshBuffers(scene);
	UpdateVertexAndIndexBuffers(scene);
	UpdateConstantBuffer(scene);
	RenderScene();

	context->VSSetConstantBuffers(0, 1, oldVSConstantBuffer.GetAddressOf());
	context->PSSetConstantBuffers(0, 1, oldPSConstantBuffer.GetAddressOf());
	context->VSSetShaderResources(0, 3, oldVSSRV[0].GetAddressOf());
}

void D3dRenderer::UpdateTextures(const SceneCompData* scene)
{
	const unsigned char ShipCategory_PlayerProjectile = 6;
	const unsigned char ShipCategory_OtherProjectile = 7;
	unsigned char category = scene->pObject->ShipCategory;
	bool isProjectile = category == ShipCategory_PlayerProjectile || category == ShipCategory_OtherProjectile;

	const auto XwaD3dTextureCacheUpdateOrAdd = (void(*)(XwaTextureSurface*))0x00597784;
	const auto L00432750 = (short(*)(unsigned short, short, short))0x00432750;
	const ExeEnableEntry* s_ExeEnableTable = (ExeEnableEntry*)0x005FB240;

	XwaTextureSurface* surface = nullptr;
	XwaTextureSurface* surface2 = nullptr;

	_constants.renderType = 0;
	_constants.renderTypeIllum = 0;

	if (g_isInRenderLasers)
	{
		_constants.renderType = 2;
	}

	if (isProjectile)
	{
		_constants.renderType = 2;
	}

	if (scene->D3DInfo != nullptr)
	{
		surface = scene->D3DInfo->ColorMap[0];

		if (scene->D3DInfo->LightMap[0] != nullptr)
		{
			surface2 = scene->D3DInfo->LightMap[0];
			_constants.renderTypeIllum = 1;
		}
	}
	else
	{
		const unsigned short ModelIndex_237_1000_0_ResData_LightingEffects = 237;
		L00432750(ModelIndex_237_1000_0_ResData_LightingEffects, 0x02, 0x100);
		XwaSpeciesTMInfo* esi = (XwaSpeciesTMInfo*)s_ExeEnableTable[ModelIndex_237_1000_0_ResData_LightingEffects].pData1;
		surface = (XwaTextureSurface*)esi->pData;
	}

	if (scene->D3DInfo != nullptr && scene->D3DInfo->MipMapsCount < 0)
	{
		XwaTextureData* colorMap = (XwaTextureData*)scene->D3DInfo->ColorMap[0];
		XwaTextureData* lightMap = (XwaTextureData*)scene->D3DInfo->LightMap[0];

		_deviceResources->InitPSShaderResourceView(
			colorMap ? colorMap->_textureView.Get() : nullptr,
			lightMap ? lightMap->_textureView.Get() : nullptr);
	}
	else
	{
		XwaD3dTextureCacheUpdateOrAdd(surface);

		if (surface2 != nullptr)
		{
			XwaD3dTextureCacheUpdateOrAdd(surface2);
		}

		Direct3DTexture* texture = (Direct3DTexture*)surface->D3dTexture.D3DTextureHandle;
		Direct3DTexture* texture2 = surface2 == nullptr ? nullptr : (Direct3DTexture*)surface2->D3dTexture.D3DTextureHandle;
		_deviceResources->InitPSShaderResourceView(texture->_textureData._textureView.Get(), texture2 == nullptr ? nullptr : texture2->_textureData._textureView.Get());

#if LOGGER_DUMP
		g_currentTextureName = texture->_name;
#endif
	}
}

// Returns true if all the tangents for the current mesh have been computed.
#ifdef DISABLED
bool D3dRenderer::ComputeTangents(const SceneCompData* scene, XwaVector3 *tangents)
{
	// Fetch all the FGs for this mesh -- including all LODs.
	const int meshKey = MakeMeshKey(scene);
	const auto& it = g_meshToFGMap.find(meshKey);
	if (it == g_meshToFGMap.end())
		return false;

	XwaVector3* vertices = scene->MeshVertices;
	XwaVector3* normals = scene->MeshVertexNormals;
	XwaTextureVertex* textureCoords = scene->MeshTextureVertices;
	XwaVector3 v0, v1, v2;
	XwaTextureVertex uv0, uv1, uv2;

	int normalsCount = *(int*)((int)normals - 8);

	// Compute a tangent for each face in each face group in each LOD
	for (const FGData fgData : it->second)
	{
		OptFaceDataNode_01_Data_Indices* faceIndices = (OptFaceDataNode_01_Data_Indices *)std::get<0>(fgData);
		const int numFaces = std::get<1>(fgData);
		//for (int faceIndex = 0; faceIndex < scene->FacesCount; faceIndex++)
		for (int faceIndex = 0; faceIndex < numFaces; faceIndex++)
		{
			//OptFaceDataNode_01_Data_Indices& faceData = scene->FaceIndices[faceIndex];
			OptFaceDataNode_01_Data_Indices& faceData = faceIndices[faceIndex];
			const int edgesCount = faceData.Edge[3] == -1 ? 3 : 4;
			XwaVector3 T;

			{
				uv0 = textureCoords[faceData.TextureVertex[0]];
				uv1 = textureCoords[faceData.TextureVertex[1]];
				uv2 = textureCoords[faceData.TextureVertex[2]];
				v0 = vertices[faceData.Vertex[0]];
				v1 = vertices[faceData.Vertex[1]];
				v2 = vertices[faceData.Vertex[2]];

				XwaVector3 deltaPos1 = v1 - v0;
				XwaVector3 deltaPos2 = v2 - v0;
				XwaVector3 deltaUV1(uv1.u - uv0.u, uv1.v - uv0.v, 0);
				XwaVector3 deltaUV2(uv2.u - uv0.u, uv2.v - uv0.v, 0);

				// We're not going to worry about a division by zero here. If that happens, we have either
				// a collapsed triangle or a triangle with collapsed UVs. If it's a collapsed triangle, we
				// won't see it as it will render as a line. If it's collapsed UVs, then the modeller must
				// fix the UVs anyway.
				float denom = (deltaUV1.x * deltaUV2.y - deltaUV1.y * deltaUV2.x);
				float r = 1.0f / denom;
				T = (deltaPos1 * deltaUV2.y - deltaPos2 * deltaUV1.y) * r;
				T.normalize();
				//////////////////////////////////////////////////
			}

			// T has the "flat" tangent for the current face, we can now write it to the
			// tangent list.
			for (int i = 0; i < edgesCount; i++) {
				int idx = faceData.VertexNormal[i];
				// Let's assume that this mesh already has smoothed normals. In that case,
				// we can "transfer" the smooth groups to the tangent map by re-orthogonalizing
				// T with N (doing the cross product with N twice).
				if (idx < normalsCount)
				{
					tangents[idx] = orthogonalize(normals[idx], T);
				}
			}
		}
	}

	// Return true if all tangents have been tagged
	// All normals should have a tangent if we iterate over all the FGs in all LODs
	return true;
}
#endif

void D3dRenderer::UpdateMeshBuffers(const SceneCompData* scene)
{
	ID3D11Device* device = _deviceResources->_d3dDevice;
	ID3D11DeviceContext* context = _deviceResources->_d3dDeviceContext;
	auto& resources = _deviceResources;

	XwaVector3* vertices = scene->MeshVertices;
	XwaVector3* normals = scene->MeshVertexNormals;
	XwaTextureVertex* textureCoords = scene->MeshTextureVertices;

	if (vertices != _lastMeshVertices)
	{
		_lastMeshVertices = vertices;
		_currentFaceIndex = 0;

		auto it = _meshVerticesViews.find((int)vertices);

		if (it != _meshVerticesViews.end())
		{
			_lastMeshVerticesView = it->second;
		}
		else
		{
			int verticesCount = *(int*)((int)vertices - 8);

			D3D11_SUBRESOURCE_DATA initialData;
			initialData.pSysMem = vertices;
			initialData.SysMemPitch = 0;
			initialData.SysMemSlicePitch = 0;

			ComPtr<ID3D11Buffer> meshVerticesBuffer;
			device->CreateBuffer(&CD3D11_BUFFER_DESC(verticesCount * sizeof(XwaVector3), D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE), &initialData, &meshVerticesBuffer);

			ID3D11ShaderResourceView* meshVerticesView;
			device->CreateShaderResourceView(meshVerticesBuffer, &CD3D11_SHADER_RESOURCE_VIEW_DESC(meshVerticesBuffer, DXGI_FORMAT_R32G32B32_FLOAT, 0, verticesCount), &meshVerticesView);

			AABB aabb;
			aabb.SetInfinity();
			XwaVector3 center(0, 0, 0);
			for (int i = 0; i < verticesCount; i++)
			{
				aabb.Expand(vertices[i]);
				center = center + vertices[i];
			}
			center = center * (1.0f / (float)verticesCount);

			_meshVerticesViews.insert(std::make_pair((int)vertices, meshVerticesView));
			_AABBs.insert(std::make_pair((int)vertices, aabb));
			_centers.insert(std::make_pair((int)vertices, center));
			_lastMeshVerticesView = meshVerticesView;

			// Compute the RTScale for this OPT
			// According to Jeremy, only the Tech Room and the Briefings change the scale.
			/*
			if (g_bRTEnabled && _lbvh != nullptr && !_lbvh->scaleComputed) {
				double s_XwaOptScale = *(double*)0x007825F0;
				_lbvh->scale = (float )(1.0 / s_XwaOptScale);
				_lbvh->scaleComputed = true;
			}
			*/

			// Compute RTScale for this OPT
#ifdef DISABLED
			if (g_bRTEnabled && lbvh != nullptr && !lbvh->scaleComputed && _currentOptMeshIndex < lbvh->numVertexCounts) {
				if (lbvh->vertexCounts[_currentOptMeshIndex] == verticesCount) {
					log_debug("[DBG] [BVH] _currentOptMeshIndex: %d, verticesCount: %d matches lbvh->vertexCounts. Computing scale",
						_currentOptMeshIndex, verticesCount, lbvh->vertexCounts[_currentOptMeshIndex]);
					Vector3 bvhMeshMax = lbvh->meshMinMaxs[_currentOptMeshIndex].max;
					Vector3 bvhMeshMin = lbvh->meshMinMaxs[_currentOptMeshIndex].min;
					Vector3 bvhMeshRange = bvhMeshMax - bvhMeshMin;
					Vector3 aabbRange = aabb.GetRange();
					double s_XwaOptScale = *(double*)0x007825F0;

					/*
					log_debug("[DBG] bvhMesh AABB: (%0.4f, %0.4f, %0.4f)-(%0.4f, %0.4f, %0.4f)",
						bvhMeshMin.x, bvhMeshMin.y, bvhMeshMin.z,
						bvhMeshMax.x, bvhMeshMax.y, bvhMeshMax.z	);
					log_debug("[DBG] AABB: (%0.4f, %0.4f, %0.4f)-(%0.4f, %0.4f, %0.4f)",
						aabb.min.x, aabb.min.y, aabb.min.z,
						aabb.max.x, aabb.max.y, aabb.max.z);
					*/

					/*
					log_debug("[DBG] [BVH] bvhRange: %0.4f, %0.4f, %0.4f",
						bvhMeshRange.x, bvhMeshRange.y, bvhMeshRange.z);
					log_debug("[DBG] [BVH] aabbRange: %0.4f, %0.4f, %0.4f",
						aabbRange.x, aabbRange.y, aabbRange.z);
					*/

					// Use the side with the maximum length to compute the scale
					int axis = -1;
					float bvhMax = -FLT_MAX, aabbMax = -FLT_MAX;
					for (int i = 0; i < 3; i++) {
						if (bvhMeshRange[i] > bvhMax) {
							bvhMax = bvhMeshRange[i];
							aabbMax = aabbRange[i];
						}
					}
					lbvh->scale = bvhMax / aabbMax;
					lbvh->scaleComputed = true;
					log_debug("[DBG] [BVH] RTScale: %0.6f", lbvh->scale);
					log_debug("[DBG] [BVH] s_XwaOptScale: %0.6f", 1.0f / s_XwaOptScale);
				}
			}
#endif

		}
	}

	if (normals != _lastMeshVertexNormals)
	{
		_lastMeshVertexNormals = normals;

		auto it = _meshNormalsViews.find((int)normals);

		if (it != _meshNormalsViews.end())
		{
			_lastMeshVertexNormalsView = it->second;
		}
		else
		{
			int normalsCount = *(int*)((int)normals - 8);

			D3D11_SUBRESOURCE_DATA initialData;
			initialData.pSysMem = normals;
			initialData.SysMemPitch = 0;
			initialData.SysMemSlicePitch = 0;

			ComPtr<ID3D11Buffer> meshNormalsBuffer;
			device->CreateBuffer(&CD3D11_BUFFER_DESC(normalsCount * sizeof(XwaVector3), D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE), &initialData, &meshNormalsBuffer);

			ID3D11ShaderResourceView* meshNormalsView;
			device->CreateShaderResourceView(meshNormalsBuffer, &CD3D11_SHADER_RESOURCE_VIEW_DESC(meshNormalsBuffer, DXGI_FORMAT_R32G32B32_FLOAT, 0, normalsCount), &meshNormalsView);

			_meshNormalsViews.insert(std::make_pair((int)normals, meshNormalsView));
			_lastMeshVertexNormalsView = meshNormalsView;
		}
	}

	// Tangent maps are optional, so in this case, we default to nullptr
	_lastMeshVertexTangentsView = nullptr;
	// Tangent maps are no longer computed by the CPU. They are computed as needed in the GPU,
	// in the forward rendering pass (see XwaD3dPixelShader.hlsl). The main reason for this is
	// that OPT profiles apparently mess up the Mesh -> Tangent Buffer mapping, so it's no longer
	// possible to tell what was the original mesh that was associated with a texture. This sometimes
	// causes crashes, so it's better not to do this.
	// Plus, the hangar reloads the meshes every time a view changes, causing memory leaks as the tangent
	// maps were also recomputed.
#ifdef DISABLED
	// Tangent maps
	if (!(*g_playerInHangar))
	{
		// The key for the tangent map is going to be the same key we use for the normals.
		// We do this because the scene object does not have a tangent map.
		auto it_tan = _meshTangentsViews.find((int)normals);
		if (it_tan != _meshTangentsViews.end())
		{
			// The tangents SRV is ready: fetch it
			_lastMeshVertexTangentsView = it_tan->second;
		}
		else
		{
			// The tangents SRV isn't ready yet. Try computing it
			int normalsCount = *(int*)((int)normals - 8);
			XwaVector3 *tangents = tangents = new XwaVector3[normalsCount];
			if (tangents != nullptr)
			{
				// If the entry in g_meshToFGMap for this mesh hasn't been populated yet (meaning
				// that we don't know all the FGs in all the LODs for the current mesh yet), then
				// we won't be able to compute the tangents. Otherwise, the tangents will be populated
				// and we can create the SRV
				if (ComputeTangents(scene, tangents))
				{
					D3D11_SUBRESOURCE_DATA initialData;
					initialData.pSysMem = tangents;
					initialData.SysMemPitch = 0;
					initialData.SysMemSlicePitch = 0;

					ComPtr<ID3D11Buffer> meshTangentsBuffer;
					device->CreateBuffer(&CD3D11_BUFFER_DESC(normalsCount * sizeof(XwaVector3),
						D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE),
						&initialData, &meshTangentsBuffer);

					ID3D11ShaderResourceView* meshTangentsView;
					device->CreateShaderResourceView(meshTangentsBuffer,
						&CD3D11_SHADER_RESOURCE_VIEW_DESC(meshTangentsBuffer, DXGI_FORMAT_R32G32B32_FLOAT, 0, normalsCount),
						&meshTangentsView);
					_meshTangentsViews.insert(std::make_pair((int)normals, meshTangentsView));
					_lastMeshVertexTangentsView = meshTangentsView;

					delete[] tangents;
					tangents = nullptr;
				}
			}
		}
	}
#endif

	if (textureCoords != _lastMeshTextureVertices)
	{
		_lastMeshTextureVertices = textureCoords;

		auto it = _meshTextureCoordsViews.find((int)textureCoords);

		if (it != _meshTextureCoordsViews.end())
		{
			_lastMeshTextureVerticesView = it->second;
		}
		else
		{
			int textureCoordsCount = *(int*)((int)textureCoords - 8);

			D3D11_SUBRESOURCE_DATA initialData;
			initialData.pSysMem = textureCoords;
			initialData.SysMemPitch = 0;
			initialData.SysMemSlicePitch = 0;

			ComPtr<ID3D11Buffer> meshTextureCoordsBuffer;
			device->CreateBuffer(&CD3D11_BUFFER_DESC(textureCoordsCount * sizeof(XwaTextureVertex), D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE), &initialData, &meshTextureCoordsBuffer);

			ID3D11ShaderResourceView* meshTextureCoordsView;
			device->CreateShaderResourceView(meshTextureCoordsBuffer, &CD3D11_SHADER_RESOURCE_VIEW_DESC(meshTextureCoordsBuffer, DXGI_FORMAT_R32G32_FLOAT, 0, textureCoordsCount), &meshTextureCoordsView);

			_meshTextureCoordsViews.insert(std::make_pair((int)textureCoords, meshTextureCoordsView));
			_lastMeshTextureVerticesView = meshTextureCoordsView;
		}
	}

	ID3D11ShaderResourceView* vsSSRV[4] = { _lastMeshVerticesView, _lastMeshVertexNormalsView, _lastMeshTextureVerticesView, _lastMeshVertexTangentsView };
	context->VSSetShaderResources(0, 4, vsSSRV);

	// Create the buffers for the BVH -- this code path only applies when the
	// Tech Room is active.
	if (g_bInTechRoom && _lbvh != nullptr && !_isRTInitialized) {
		HRESULT hr;

		// TODO: This path needs to be unified with EffectsRenderer::ReAllocateBvhBuffers() at
		//       some point, to avoid code duplicity.
		// Create the BVH buffers
		{
			const int numNodes = _lbvh->numNodes;

			if (resources->_RTBvh != nullptr)
			{
				resources->_RTBvh.Release();
				resources->_RTBvh = nullptr;
			}

			if (resources->_RTBvhSRV != nullptr)
			{
				resources->_RTBvhSRV.Release();
				resources->_RTBvhSRV = nullptr;
			}

			D3D11_BUFFER_DESC desc;
			ZeroMemory(&desc, sizeof(desc));
			desc.ByteWidth = sizeof(BVHNode) * numNodes;
			desc.Usage = D3D11_USAGE_DYNAMIC; // CPU: Write, GPU: Read
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			desc.StructureByteStride = sizeof(BVHNode);

			//hr = device->CreateBuffer(&desc, &initialData, &_RTBvhNodes);
			hr = device->CreateBuffer(&desc, nullptr, &(resources->_RTBvh));
			if (FAILED(hr)) {
				log_debug("[DBG] [BVH] Failed when creating BVH buffer: 0x%x", hr);
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
			ZeroMemory(&srvDesc, sizeof(srvDesc));
			srvDesc.Format = DXGI_FORMAT_UNKNOWN;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			srvDesc.Buffer.FirstElement = 0;
			srvDesc.Buffer.NumElements = numNodes;

			hr = device->CreateShaderResourceView(resources->_RTBvh, &srvDesc, &(resources->_RTBvhSRV));
			if (FAILED(hr)) {
				log_debug("[DBG] [BVH] Failed when creating BVH SRV: 0x%x", hr);
			}
			else {
				log_debug("[DBG] [BVH] BVH buffers created");
			}

			// Initialize the BVH
			D3D11_MAPPED_SUBRESOURCE map;
			ZeroMemory(&map, sizeof(D3D11_MAPPED_SUBRESOURCE));
			hr = context->Map(resources->_RTBvh.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
			if (SUCCEEDED(hr)) {
				memcpy(map.pData, _lbvh->nodes, sizeof(BVHNode) * _lbvh->numNodes);
				context->Unmap(resources->_RTBvh.Get(), 0);
			}
			else
				log_debug("[DBG] [BVH] Failed when mapping BVH nodes: 0x%x", hr);
		}
		
		// Create the matrices buffer
		{
			if (resources->_RTMatrices != nullptr)
			{
				resources->_RTMatrices.Release();
				resources->_RTMatrices = nullptr;
			}

			if (resources->_RTMatricesSRV != nullptr)
			{
				resources->_RTMatricesSRV.Release();
				resources->_RTMatricesSRV = nullptr;
			}

			D3D11_BUFFER_DESC desc;
			ZeroMemory(&desc, sizeof(desc));
			const int numMatrices = 1;
			desc.ByteWidth = sizeof(Matrix4) * numMatrices;
			desc.Usage = D3D11_USAGE_DYNAMIC; // CPU: Write, GPU: Read
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			desc.StructureByteStride = sizeof(Matrix4);

			hr = device->CreateBuffer(&desc, nullptr, &(resources->_RTMatrices));
			if (FAILED(hr)) {
				log_debug("[DBG] [BVH] Failed when creating _RTMatrices: 0x%x", hr);
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
			ZeroMemory(&srvDesc, sizeof(srvDesc));
			srvDesc.Format = DXGI_FORMAT_UNKNOWN;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			srvDesc.Buffer.FirstElement = 0;
			srvDesc.Buffer.NumElements = numMatrices;

			hr = device->CreateShaderResourceView(resources->_RTMatrices, &srvDesc, &(resources->_RTMatricesSRV));
			if (FAILED(hr)) {
				log_debug("[DBG] [BVH] Failed when creating _RTMatricesSRV: 0x%x", hr);
			}
			else {
				log_debug("[DBG] [BVH] _RTMatricesSRV created");
			}
		}

		_isRTInitialized = true;
	}
}

void D3dRenderer::ResizeDataVector(const SceneCompData* scene)
{
	size_t verticesRequiredSize = scene->FacesCount * 4;
	size_t trianglesRequiredSize = scene->FacesCount * 2;

	if (_vertices.capacity() < verticesRequiredSize)
	{
		_vertices.reserve(verticesRequiredSize * 2);
	}

	if (_triangles.capacity() < trianglesRequiredSize)
	{
		_triangles.reserve(trianglesRequiredSize * 2);
	}
}

void D3dRenderer::CreateDataScene(const SceneCompData* scene)
{
	const unsigned char ShipCategory_PlayerProjectile = 6;
	const unsigned char ShipCategory_OtherProjectile = 7;
	unsigned char category = scene->pObject->ShipCategory;
	int isProjectile = (category == ShipCategory_PlayerProjectile || category == ShipCategory_OtherProjectile) ? 1 : 0;

	D3dVertex* v = _vertices.data();
	D3dTriangle* t = _triangles.data();
	int verticesIndex = 0;
	_verticesCount = 0;
	_trianglesCount = 0;

	for (int faceIndex = 0; faceIndex < scene->FacesCount; faceIndex++)
	{
		OptFaceDataNode_01_Data_Indices& faceData = scene->FaceIndices[faceIndex];
		int edgesCount = faceData.Edge[3] == -1 ? 3 : 4;

		for (int vertexIndex = 0; vertexIndex < edgesCount; vertexIndex++)
		{
			v->iV = faceData.Vertex[vertexIndex];
			v->iN = faceData.VertexNormal[vertexIndex];
			v->iT = faceData.TextureVertex[vertexIndex];
			//v->c = isProjectile;
			v->c = 0;
			v++;
		}

		_verticesCount += edgesCount;

		// This converts quads into 2 tris if necessary
		for (int edge = 2; edge < edgesCount; edge++)
		{
			t->v1 = verticesIndex;
			t->v2 = verticesIndex + edge - 1;
			t->v3 = verticesIndex + edge;
			t++;
		}

		verticesIndex += edgesCount;
		_trianglesCount += edgesCount - 2;
	}

	_totalVerticesCount += _verticesCount;
	_totalTrianglesCount += _trianglesCount;
}

void D3dRenderer::UpdateVertexAndIndexBuffers(const SceneCompData* scene)
{
	ID3D11Device* device = _deviceResources->_d3dDevice;
	OptFaceDataNode_01_Data_Indices* faceData = scene->FaceIndices;

	ID3D11Buffer* vertexBuffer;
	ID3D11Buffer* indexBuffer;
	int verticesCount;
	int trianglesCount;

	auto itVertex = _vertexBuffers.find((int)faceData);
	auto itTriangle = _triangleBuffers.find((int)faceData);
	auto itCounters = _vertexCounters.find((int)faceData);

	if (itVertex != _vertexBuffers.end())
	{
		vertexBuffer = itVertex->second;
		indexBuffer = itTriangle->second;
		verticesCount = itCounters->second.first;
		trianglesCount = itCounters->second.second;
	}
	else
	{
		ResizeDataVector(scene);
		CreateDataScene(scene);

		D3D11_SUBRESOURCE_DATA initialData;
		initialData.SysMemPitch = 0;
		initialData.SysMemSlicePitch = 0;

		initialData.pSysMem = _vertices.data();
		device->CreateBuffer(&CD3D11_BUFFER_DESC(_verticesCount * sizeof(D3dVertex), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE), &initialData, &vertexBuffer);

		initialData.pSysMem = _triangles.data();
		device->CreateBuffer(&CD3D11_BUFFER_DESC(_trianglesCount * sizeof(D3dTriangle), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE), &initialData, &indexBuffer);

		verticesCount = _verticesCount;
		trianglesCount = _trianglesCount;

		_vertexBuffers.insert(std::make_pair((int)faceData, vertexBuffer));
		_triangleBuffers.insert(std::make_pair((int)faceData, indexBuffer));
		_vertexCounters.insert(std::make_pair((int)faceData, std::make_pair(_verticesCount, _trianglesCount)));
	}

	UINT vertexBufferStride = sizeof(D3dVertex);
	UINT vertexBufferOffset = 0;
	_deviceResources->InitVertexBuffer(nullptr, nullptr, nullptr);
	_deviceResources->InitVertexBuffer(&vertexBuffer, &vertexBufferStride, &vertexBufferOffset);
	_deviceResources->InitIndexBuffer(nullptr, true);
	_deviceResources->InitIndexBuffer(indexBuffer, true);

	_lastVertexBuffer = vertexBuffer;
	_lastIndexBuffer = indexBuffer;
	_verticesCount = verticesCount;
	_trianglesCount = trianglesCount;

	unsigned int& s_SceneNumVerts = *(unsigned int*)0x009EAA00;
	unsigned int& s_SceneNumTris = *(unsigned int*)0x009EA96C;
	unsigned int& s_SceneNumTexChanges = *(unsigned int*)0x009EA984;
	unsigned int& s_SceneNumStateChanges = *(unsigned int*)0x009EA980;

	s_SceneNumVerts += verticesCount;
	s_SceneNumTris += trianglesCount;
	s_SceneNumStateChanges += 1;
}

void D3dRenderer::UpdateConstantBuffer(const SceneCompData* scene)
{
	ID3D11DeviceContext* context = _deviceResources->_d3dDeviceContext;

	_constants.projectionParameterA = g_config.ProjectionParameterA;
	_constants.projectionParameterB = g_config.ProjectionParameterB;
	_constants.projectionParameterC = g_config.ProjectionParameterC;
	_constants.projectionParameterD = 0;

	switch (g_rendererType)
	{
	case RendererType_Main:
	default:
		_constants.projectionValue1 = *(float*)0x08B94CC; // Znear
		_constants.projectionValue2 = *(float*)0x05B46B4; // Zfar
		_constants.projectionDeltaX = *(float*)0x08C1600 + *(float*)0x0686ACC;
		_constants.projectionDeltaY = *(float*)0x080ACF8 + *(float*)0x07B33C0 + *(float*)0x064D1AC;
		_constants.floorLevel = 0.0f;
		_constants.cameraPositionX = (float)(*(int*)(0x08B94E0 + *(int*)0x08C1CC8 * 0xBCF + 0xB48 + 0x00));
		_constants.cameraPositionY = (float)(*(int*)(0x08B94E0 + *(int*)0x08C1CC8 * 0xBCF + 0xB48 + 0x04));
		_constants.hangarShadowAccStartEnd = 0.0f;
		break;

	case RendererType_Shadow:
		_constants.projectionValue1 = *(float*)0x08B94CC;
		_constants.projectionValue2 = *(float*)0x05B46B4;
		_constants.projectionDeltaX = (float)(*(short*)0x08052B8 / 2) + *(float*)0x0686ACC;
		_constants.projectionDeltaY = (float)(*(short*)0x07B33BC / 2 + *(int*)0x080811C) + *(float*)0x064D1AC;
		_constants.floorLevel = *(float*)0x0686B34 - -1.5f - (float)(*(int*)(0x08B94E0 + *(int*)0x08C1CC8 * 0xBCF + 0xB48 + 0x08));
		_constants.cameraPositionX = (float)(*(int*)(0x08B94E0 + *(int*)0x08C1CC8 * 0xBCF + 0xB48 + 0x00));
		_constants.cameraPositionY = (float)(*(int*)(0x08B94E0 + *(int*)0x08C1CC8 * 0xBCF + 0xB48 + 0x04));
		_constants.hangarShadowAccStartEnd = *(short*)0x0686B38 != 0 ? 1.0f : 0.0f;
		_constants.sx1 = *(float*)0x0662814;
		_constants.sx2 = *(float*)0x064D1A4;
		_constants.sy1 = *(float*)0x06626F4;
		_constants.sy2 = *(float*)0x063D194;
		break;
	}

	// This matrix is probably used to transform the objects in the hangar so that
	// they lie "top-down". Shadows seem to be produced by flattening the objects
	// and then projecting them to the camera plane
	_constants.hangarShadowView[0] = *(float*)0x007B4BEC;
	_constants.hangarShadowView[1] = *(float*)0x007B6FF8;
	_constants.hangarShadowView[2] = *(float*)0x007B33DC;
	_constants.hangarShadowView[3] = 0.0f;
	_constants.hangarShadowView[4] = *(float*)0x007B4BE8;
	_constants.hangarShadowView[5] = *(float*)0x007B6FF0;
	_constants.hangarShadowView[6] = *(float*)0x007B33D8;
	_constants.hangarShadowView[7] = 0.0f;
	_constants.hangarShadowView[8] = *(float*)0x007B4BF4;
	_constants.hangarShadowView[9] = *(float*)0x007B33D4;
	_constants.hangarShadowView[10] = *(float*)0x007B4BE4;
	_constants.hangarShadowView[11] = 0.0f;
	_constants.hangarShadowView[12] = 0.0f;
	_constants.hangarShadowView[13] = 0.0f;
	_constants.hangarShadowView[14] = 0.0f;
	_constants.hangarShadowView[15] = 1.0f;

	_constants.transformWorldView[0] = scene->WorldViewTransform.Rotation._11;
	_constants.transformWorldView[1] = scene->WorldViewTransform.Rotation._21;
	_constants.transformWorldView[2] = scene->WorldViewTransform.Rotation._31;
	_constants.transformWorldView[3] = scene->WorldViewTransform.Position.x;
	_constants.transformWorldView[4] = scene->WorldViewTransform.Rotation._12;
	_constants.transformWorldView[5] = scene->WorldViewTransform.Rotation._22;
	_constants.transformWorldView[6] = scene->WorldViewTransform.Rotation._32;
	_constants.transformWorldView[7] = scene->WorldViewTransform.Position.y;
	_constants.transformWorldView[8] = scene->WorldViewTransform.Rotation._13;
	_constants.transformWorldView[9] = scene->WorldViewTransform.Rotation._23;
	_constants.transformWorldView[10] = scene->WorldViewTransform.Rotation._33;
	_constants.transformWorldView[11] = scene->WorldViewTransform.Position.z;
	_constants.transformWorldView[12] = 0.0f;
	_constants.transformWorldView[13] = 0.0f;
	_constants.transformWorldView[14] = 0.0f;
	_constants.transformWorldView[15] = 1.0f;

	int s_XwaGlobalLightsCount = *(int*)0x00782848;
	XwaGlobalLight* s_XwaGlobalLights = (XwaGlobalLight*)0x007D4FA0;
	int s_XwaLocalLightsCount = *(int*)0x00782844;
	XwaLocalLight* s_XwaLocalLights = (XwaLocalLight*)0x008D42C0;

	_constants.globalLightsCount = s_XwaGlobalLightsCount;

	for (int i = 0; i < 8; i++)
	{
		if (!g_bInTechRoom) {
			_constants.globalLights[i].direction[0] = s_XwaGlobalLights[i].DirectionX;
			_constants.globalLights[i].direction[1] = s_XwaGlobalLights[i].DirectionY;
			_constants.globalLights[i].direction[2] = s_XwaGlobalLights[i].DirectionZ;
			_constants.globalLights[i].direction[3] = 1.0f;
		}
		else {
			// In the Tech Room, global lights are "attached" to the ship, so that they rotate
			// along with it. I don't think that's terribly useful, so I'm inverting the
			// World transform to fix the lights instead.
			Vector4 L = Vector4(s_XwaGlobalLights[i].DirectionX, s_XwaGlobalLights[i].DirectionY, s_XwaGlobalLights[i].DirectionZ, 0.0f);
			Matrix4 W = Matrix4(_constants.transformWorldView);
			W = W.transpose(); // This is effectively an inverse of W
			L = W * L;
			// The coordinate system in the XwaD3DTechRoomPixelShader has YZ inverted, let's do it here as well:
			_constants.globalLights[i].direction[0] =  L.x;
			_constants.globalLights[i].direction[1] = -L.y;
			_constants.globalLights[i].direction[2] = -L.z;
			_constants.globalLights[i].direction[3] =  0.0f;
		}

		_constants.globalLights[i].color[0] = s_XwaGlobalLights[i].ColorR;
		_constants.globalLights[i].color[1] = s_XwaGlobalLights[i].ColorG;
		_constants.globalLights[i].color[2] = s_XwaGlobalLights[i].ColorB;
		_constants.globalLights[i].color[3] = s_XwaGlobalLights[i].Intensity;
	}

	_constants.localLightsCount = s_XwaLocalLightsCount;

	for (int i = 0; i < 8; i++)
	{
		_constants.localLights[i].position[0] = s_XwaLocalLights[i].fPositionX;
		_constants.localLights[i].position[1] = s_XwaLocalLights[i].fPositionY;
		_constants.localLights[i].position[2] = s_XwaLocalLights[i].fPositionZ;
		_constants.localLights[i].position[3] = 1.0f;

		_constants.localLights[i].color[0] = s_XwaLocalLights[i].ColorR;
		_constants.localLights[i].color[1] = s_XwaLocalLights[i].ColorG;
		_constants.localLights[i].color[2] = s_XwaLocalLights[i].ColorB;
		_constants.localLights[i].color[3] = s_XwaLocalLights[i].m18;
	}

	context->UpdateSubresource(_constantBuffer, 0, nullptr, &_constants, 0, 0);
}

void D3dRenderer::RenderScene()
{
	if (_deviceResources->_displayWidth == 0 || _deviceResources->_displayHeight == 0)
	{
		return;
	}

	ID3D11DeviceContext* context = _deviceResources->_d3dDeviceContext;
	unsigned short scissorLeft = *(unsigned short*)0x07D5244;
	unsigned short scissorTop = *(unsigned short*)0x07CA354;
	unsigned short scissorWidth = *(unsigned short*)0x08052B8;
	unsigned short scissorHeight = *(unsigned short*)0x07B33BC;
	float scaleX = _viewport.Width / _deviceResources->_displayWidth;
	float scaleY = _viewport.Height / _deviceResources->_displayHeight;

	const int s_XwaIsInConcourse = *(int*)0x005FFD9C;
	if (s_XwaIsInConcourse)
	{
		scissorLeft = 0;
		scissorTop = 0;
		scissorWidth = 640;
		scissorHeight = 480;
	}

	D3D11_RECT scissor{};
	scissor.left = (LONG)(_viewport.TopLeftX + scissorLeft * scaleX + 0.5f);
	scissor.top = (LONG)(_viewport.TopLeftY + scissorTop * scaleY + 0.5f);
	scissor.right = scissor.left + (LONG)(scissorWidth * scaleX + 0.5f);
	scissor.bottom = scissor.top + (LONG)(scissorHeight * scaleY + 0.5f);
	_deviceResources->InitScissorRect(&scissor);

	context->DrawIndexed(_trianglesCount * 3, 0, 0);
}

void D3dRenderer::RenderDeferredDrawCalls()
{

}

void D3dRenderer::BuildGlowMarks(SceneCompData* scene)
{
	_glowMarksVertices.clear();
	_glowMarksTriangles.clear();

	const auto XwaD3dTextureCacheUpdateOrAdd = (void(*)(XwaTextureSurface*))0x00597784;
	const auto XwaVector3Transform = (void(*)(XwaVector3*, const XwaMatrix3x3*))0x00439B30;
	const auto L004E8110 = (void(*)(SceneCompData*, XwaKnockoutData*))0x004E8110;

	const XwaObject* s_XwaObjects = *(XwaObject**)0x007B33C4;
	const XwaObject3D* s_XwaObjects3D = *(XwaObject3D**)0x00782854;
	const int s_XwaIsInConcourse = *(int*)0x005FFD9C;

	scene->GlowMarksCount = 0;

	if (s_XwaIsInConcourse == 0)
	{
		int objectIndex = scene->pObject - s_XwaObjects;
		XwaKnockoutData* knockout = s_XwaObjects3D[objectIndex].pKnockoutData;

		if (knockout != nullptr)
		{
			L004E8110(scene, knockout);
		}
	}

	for (int glowMarkIndex = 0; glowMarkIndex < scene->GlowMarksCount; glowMarkIndex++)
	{
		XwaGlowMark* glowMark = scene->GlowMarks[glowMarkIndex];

		for (int glowMarkItemIndex = 0; glowMarkItemIndex < glowMark->Count; glowMarkItemIndex++)
		{
			XwaGlowMarkItem* glowMarkItem = &glowMark->Items[glowMarkItemIndex];

			if (glowMarkItem->pTextureSurface == nullptr)
			{
				continue;
			}

			XwaD3dTextureCacheUpdateOrAdd(glowMarkItem->pTextureSurface);

			int baseFaceIndex = _currentFaceIndex;

			for (int faceIndex = 0; faceIndex < scene->FacesCount; faceIndex++)
			{
				unsigned short faceOn = glowMark->FaceOn[baseFaceIndex + faceIndex];

				if (faceOn == 0)
				{
					continue;
				}

				OptFaceDataNode_01_Data_Indices& faceData = scene->FaceIndices[faceIndex];
				int edgesCount = faceData.Edge[3] == -1 ? 3 : 4;
				int verticesIndex = _glowMarksVertices.size();

				for (int vertexIndex = 0; vertexIndex < edgesCount; vertexIndex++)
				{
					int iV = faceData.Vertex[vertexIndex];
					int iN = faceData.VertexNormal[vertexIndex];
					int iT = faceData.TextureVertex[vertexIndex];

					XwaD3dVertex v;
					v.x = scene->MeshVertices[iV].x;
					v.y = scene->MeshVertices[iV].y;
					v.z = scene->MeshVertices[iV].z;
					v.rhw = 0;
					v.color = glowMarkItem->Color;
					v.specular = 0;
					v.tu = glowMark->UVArray[iV].u * glowMarkItem->Size + 0.5f;
					v.tv = glowMark->UVArray[iV].v * glowMarkItem->Size + 0.5f;

					XwaVector3Transform((XwaVector3*)&v.x, &scene->WorldViewTransform.Rotation);
					v.x += scene->WorldViewTransform.Position.x;
					v.y += scene->WorldViewTransform.Position.y;
					v.z += scene->WorldViewTransform.Position.z;
					v.z += g_fGlowMarkZOfs;

					float st0 = _constants.projectionValue1 / v.z;
					v.x = v.x * st0 + _constants.projectionDeltaX;
					v.y = v.y * st0 + _constants.projectionDeltaY;
					v.z = (st0 * _constants.projectionValue2) / (abs(st0) * _constants.projectionValue2 + _constants.projectionValue1);
					v.rhw = st0;

					_glowMarksVertices.push_back(v);
				}

				for (int edge = 2; edge < edgesCount; edge++)
				{
					XwaD3dTriangle t;

					t.v1 = verticesIndex;
					t.v2 = verticesIndex + edge - 1;
					t.v3 = verticesIndex + edge;
					t.RenderStatesFlags = *(unsigned int*)0x06626F0;
					t.pTexture = &glowMarkItem->pTextureSurface->D3dTexture;

					_glowMarksTriangles.push_back(t);
				}
			}
		}
	}

	_currentFaceIndex += scene->FacesCount;
}

void D3dRenderer::RenderGlowMarks()
{
	if (_glowMarksTriangles.size() == 0)
	{
		return;
	}

	if (!g_bDisplayGlowMarks)
		return;

	const auto XwaD3dExecuteBufferLock = (char(*)())0x00595006;
	const auto XwaD3dExecuteBufferAddVertices = (char(*)(void*, int))0x00595095;
	const auto XwaD3dExecuteBufferProcessVertices = (char(*)())0x00595106;
	const auto XwaD3dExecuteBufferAddTriangles = (char(*)(void*, int))0x00595191;
	const auto XwaD3dExecuteBufferUnlockAndExecute = (char(*)())0x005954D6;

	XwaD3dExecuteBufferLock();
	XwaD3dExecuteBufferAddVertices(_glowMarksVertices.data(), _glowMarksVertices.size());
	XwaD3dExecuteBufferProcessVertices();
	XwaD3dExecuteBufferAddTriangles(_glowMarksTriangles.data(), _glowMarksTriangles.size());
	XwaD3dExecuteBufferUnlockAndExecute();

	_glowMarksVertices.clear();
	_glowMarksTriangles.clear();
}

// Clears g_LBVHMap and g_BLASMap
void ClearGlobalLBVHMap()
{
	// The following code is for the Tech Room/Cockpit/Coalesced BVHs:
	// Release any BLASes that may be stored in the BVH map
	for (auto& it : g_LBVHMap)
	{
		MeshData& meshData = it.second;
		LBVH* bvh = (LBVH*)GetLBVH(meshData);
		if (bvh != nullptr) {
			delete bvh;
		}
		GetLBVH(meshData) = nullptr;
	}
	g_LBVHMap.clear();

	// The following code is for regular flight:
	// Release any BLASes that may be stored in the BLAS map
	for (auto& it : g_BLASMap)
	{
		BLASData& blasData = it.second;
		LBVH* bvh = (LBVH*)BLASGetBVH(blasData);
		if (bvh != nullptr) {
			delete bvh;
		}
		BLASGetBVH(blasData) = nullptr;
	}
	g_BLASMap.clear();

	RTResetBlasIDs();
	g_BLASIdMap.clear();
	g_FGToLODMap.clear();
	g_MeshTagMap.clear();
	g_RTExcludeMeshes.clear();

#undef DEBUG_RT
#ifdef DEBUG_RT
	g_DebugMeshToNameMap.clear();
#endif
}

void D3dRenderer::Initialize()
{
	// This method is called whenever 3D is first displayed. It can either be the Tech Room
	// or regular flight. Either way, it's only called once

	if (_deviceResources->_d3dFeatureLevel < D3D_FEATURE_LEVEL_10_0)
	{
		MessageBox(nullptr, "The D3d renderer hook requires a graphic card that supports D3D_FEATURE_LEVEL_10_0.", "X-Wing Alliance DDraw", MB_ICONWARNING);
		return;
	}

	CreateConstantBuffer();
	CreateStates();
	CreateShaders();

	if (g_bRTEnabledInTechRoom || g_bRTEnabled || g_bActiveCockpitEnabled) {
		ClearGlobalLBVHMap();
		_lbvh = nullptr;
		// Reserve some space for the matrices we'll use to build the TLAS
		g_TLASMatrices.reserve(1024);

		/*
		_RTBvh = nullptr;
		_RTBvhSRV = nullptr;
		_RTMatrices = nullptr;
		_RTMatricesSRV = nullptr;
		g_TLASTree = nullptr;
		*/
	}
}

void D3dRenderer::CreateConstantBuffer()
{
	ID3D11Device* device = _deviceResources->_d3dDevice;

	// constant buffer
	device->CreateBuffer(&CD3D11_BUFFER_DESC(sizeof(D3dConstants), D3D11_BIND_CONSTANT_BUFFER), nullptr, &_constantBuffer);
}

void D3dRenderer::CreateStates()
{
	ID3D11Device* device = _deviceResources->_d3dDevice;

	D3D11_RASTERIZER_DESC rsDesc{};
	rsDesc.FillMode = g_config.WireframeFillMode ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
	
	// Original settings by Jeremy: no culling.
	// Turns out that some people have reported gaps in the cockpits when culling is on. So, for now
	// I'm re-enabling no culling as the default setting. This can now be toggled in DDraw.cfg.
	if (!g_config.CullBackFaces) {
		rsDesc.CullMode = D3D11_CULL_NONE;
		rsDesc.FrontCounterClockwise = FALSE;
	}
	else {
		// New settings: let's cull back faces!
		rsDesc.CullMode = D3D11_CULL_BACK;
		rsDesc.FrontCounterClockwise = TRUE;
	}

	rsDesc.DepthBias = 0;
	rsDesc.DepthBiasClamp = 0.0f;
	rsDesc.SlopeScaledDepthBias = 0.0f;
	rsDesc.DepthClipEnable = TRUE;
	// Disable the scissor rect in VR mode. More work is needed for a proper fix
	rsDesc.ScissorEnable = g_bEnableVR ? FALSE : TRUE;
	rsDesc.MultisampleEnable = FALSE;
	rsDesc.AntialiasedLineEnable = FALSE;
	device->CreateRasterizerState(&rsDesc, &_rasterizerState);

	rsDesc.CullMode = D3D11_CULL_FRONT;
	device->CreateRasterizerState(&rsDesc, &_rasterizerStateCull);

	rsDesc.FillMode = D3D11_FILL_WIREFRAME;
	rsDesc.CullMode = D3D11_CULL_NONE;
	device->CreateRasterizerState(&rsDesc, &_rasterizerStateWireframe);

	D3D11_SAMPLER_DESC samplerDesc;
	samplerDesc.Filter = _deviceResources->_useAnisotropy ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.MaxAnisotropy = _deviceResources->_useAnisotropy ? _deviceResources->GetMaxAnisotropy() : 1;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.MipLODBias = 0.0f;
	samplerDesc.MinLOD = 0;
	samplerDesc.MaxLOD = FLT_MAX;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	samplerDesc.BorderColor[0] = 0.0f;
	samplerDesc.BorderColor[1] = 0.0f;
	samplerDesc.BorderColor[2] = 0.0f;
	samplerDesc.BorderColor[3] = 0.0f;
	device->CreateSamplerState(&samplerDesc, &_samplerState);

	D3D11_BLEND_DESC solidBlendDesc{};
	solidBlendDesc.AlphaToCoverageEnable = FALSE;
	solidBlendDesc.IndependentBlendEnable = FALSE;
	solidBlendDesc.RenderTarget[0].BlendEnable = FALSE;
	solidBlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	solidBlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
	solidBlendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	solidBlendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	solidBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	solidBlendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	solidBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	device->CreateBlendState(&solidBlendDesc, &_solidBlendState);

	D3D11_DEPTH_STENCIL_DESC solidDepthDesc{};
	solidDepthDesc.DepthEnable = TRUE;
	solidDepthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	solidDepthDesc.DepthFunc = D3D11_COMPARISON_GREATER;
	solidDepthDesc.StencilEnable = FALSE;
	device->CreateDepthStencilState(&solidDepthDesc, &_solidDepthState);

	D3D11_BLEND_DESC transparentBlendDesc{};
	transparentBlendDesc.AlphaToCoverageEnable = FALSE;
	transparentBlendDesc.IndependentBlendEnable = FALSE;
	transparentBlendDesc.RenderTarget[0].BlendEnable = TRUE;
	transparentBlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	transparentBlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	transparentBlendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	transparentBlendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;

	// Old version: this causes some artifacts between holograms/transparent surfaces and the hyperspace effect:
	//transparentBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	//transparentBlendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	// These settings work better for blending transparent surfaces
	transparentBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_DEST_ALPHA;
	transparentBlendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;

	transparentBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	device->CreateBlendState(&transparentBlendDesc, &_transparentBlendState);

	D3D11_DEPTH_STENCIL_DESC transparentDepthDesc{};
	transparentDepthDesc.DepthEnable = TRUE;
	transparentDepthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	transparentDepthDesc.DepthFunc = D3D11_COMPARISON_GREATER;
	transparentDepthDesc.StencilEnable = FALSE;
	device->CreateDepthStencilState(&transparentDepthDesc, &_transparentDepthState);
}

void D3dRenderer::CreateShaders()
{
	ID3D11Device* device = _deviceResources->_d3dDevice;

	device->CreateVertexShader(g_XwaD3dVertexShader, sizeof(g_XwaD3dVertexShader), nullptr, &_vertexShader);

	const D3D11_INPUT_ELEMENT_DESC vertexLayoutDesc[] =
	{
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};

	device->CreateInputLayout(vertexLayoutDesc, ARRAYSIZE(vertexLayoutDesc), g_XwaD3dVertexShader, sizeof(g_XwaD3dVertexShader), &_inputLayout);

	device->CreatePixelShader(g_XwaD3dPixelShader, sizeof(g_XwaD3dPixelShader), nullptr, &_pixelShader);
	device->CreatePixelShader(g_XwaD3DTechRoomPixelShader, sizeof(g_XwaD3DTechRoomPixelShader), nullptr, &_techRoomPixelShader);

	device->CreateVertexShader(g_XwaD3dShadowVertexShader, sizeof(g_XwaD3dShadowVertexShader), nullptr, &_shadowVertexShader);
	device->CreatePixelShader(g_XwaD3dShadowPixelShader, sizeof(g_XwaD3dShadowPixelShader), nullptr, &_shadowPixelShader);
}

void D3dRenderer::GetViewport(D3D11_VIEWPORT* viewport)
{
	UINT w;
	UINT h;

	if (g_config.AspectRatioPreserved)
	{
		if (_deviceResources->_backbufferHeight * _deviceResources->_displayWidth <= _deviceResources->_backbufferWidth * _deviceResources->_displayHeight)
		{
			w = _deviceResources->_backbufferHeight * _deviceResources->_displayWidth / _deviceResources->_displayHeight;
			h = _deviceResources->_backbufferHeight;
		}
		else
		{
			w = _deviceResources->_backbufferWidth;
			h = _deviceResources->_backbufferWidth * _deviceResources->_displayHeight / _deviceResources->_displayWidth;
		}
	}
	else
	{
		w = _deviceResources->_backbufferWidth;
		h = _deviceResources->_backbufferHeight;
	}

	UINT left = (_deviceResources->_backbufferWidth - w) / 2;
	UINT top = (_deviceResources->_backbufferHeight - h) / 2;

	viewport->TopLeftX = (float)left;
	viewport->TopLeftY = (float)top;
	viewport->Width = (float)w;
	viewport->Height = (float)h;
	viewport->MinDepth = D3D11_MIN_DEPTH;
	viewport->MaxDepth = D3D11_MAX_DEPTH;
}

void D3dRenderer::GetViewportScale(float* viewportScale)
{
	float scale;

	if (_deviceResources->_frontbufferSurface == nullptr)
	{
		scale = 1.0f;
	}
	else
	{
		if (_deviceResources->_backbufferHeight * _deviceResources->_displayWidth <= _deviceResources->_backbufferWidth * _deviceResources->_displayHeight)
		{
			scale = (float)_deviceResources->_backbufferHeight / (float)_deviceResources->_displayHeight;
		}
		else
		{
			scale = (float)_deviceResources->_backbufferWidth / (float)_deviceResources->_displayWidth;
		}

		scale *= g_config.Concourse3DScale;
	}

	viewportScale[0] = 2.0f / (float)_deviceResources->_displayWidth;
	viewportScale[1] = -2.0f / (float)_deviceResources->_displayHeight;
	viewportScale[2] = scale;
	viewportScale[3] = 0.0f;
}

void D3dRenderer::SetRenderTypeIllum(int type)
{
	auto &context = _deviceResources->_d3dDeviceContext;
	_constants.renderTypeIllum = type;
	context->UpdateSubresource(_constantBuffer, 0, nullptr, &_constants, 0, 0);
}

// TODO: Select the appropriate renderer depending on the current config
//#define ORIGINAL_D3D_RENDERER_SHADERS
#ifdef ORIGINAL_D3D_RENDERER_SHADERS
D3dRenderer* g_current_renderer = g_xwa_d3d_renderer;
#endif
D3dRenderer* g_current_renderer = nullptr;

void RenderDeferredDrawCalls() {
	g_current_renderer->RenderDeferredDrawCalls();
}

//************************************************************************
// Hooks
//************************************************************************

void D3dRendererInitialize()
{
	if (!g_config.D3dRendererHookEnabled)
	{
		return;
	}

	if (!g_current_renderer)
	{
		switch (g_D3dRendererType)
		{
		case D3dRendererType::EFFECTS:
			g_current_renderer = new EffectsRenderer();
			break;
		case D3dRendererType::STEAMVR:
			g_current_renderer = new SteamVRRenderer();
			break;
		case D3dRendererType::DIRECTSBS:
			g_current_renderer = new DirectSBSRenderer();
			break;
		default:
			g_current_renderer = new D3dRenderer();
			break;
		}
	}
}

void D3dRendererUninitialize()
{
	if (!g_config.D3dRendererHookEnabled)
	{
		return;
	}

	if (g_current_renderer != nullptr)
	{
		delete g_current_renderer;
		g_current_renderer = nullptr;
	}
}

void D3dRendererSceneBegin(DeviceResources* deviceResources)
{
	if (!g_config.D3dRendererHookEnabled)
	{
		return;
	}

	g_current_renderer->SceneBegin(deviceResources);
}

void D3dRendererSceneEnd()
{
	if (!g_config.D3dRendererHookEnabled)
	{
		return;
	}

	g_current_renderer->SceneEnd();
}

void D3dRendererFlightStart()
{
	if (!g_config.D3dRendererHookEnabled)
	{
		return;
	}

	g_current_renderer->FlightStart();
}

void D3dRenderLasersHook(int A4)
{
	const auto L0042BBA0 = (void(*)(int))0x0042BBA0;

	g_isInRenderLasers = true;
	L0042BBA0(A4);
	g_isInRenderLasers = false;
}

void D3dRenderMiniatureHook(int A4, int A8, int AC, int A10, int A14)
{
	const auto L00478490 = (void(*)(int, int, int, int, int))0x00478490;

	g_isInRenderMiniature = true;
	L00478490(A4, A8, AC, A10, A14);
	g_isInRenderMiniature = false;
}

void D3dRenderHyperspaceLinesHook(int A4)
{
	const auto L00480A80 = (void(*)(int))0x00480A80;

	g_isInRenderHyperspaceLines = true;
	L00480A80(A4);
	g_isInRenderHyperspaceLines = false;
}


// This is hooking 2 calls to the function that processes OptNodes with NodeType==FaceData
void D3dRendererMainHook(SceneCompData* scene)
{
	if (*(int*)0x06628E0 != 0)
	{
		const auto XwaD3dExecuteBufferLock = (char(*)())0x00595006;
		const auto XwaD3dExecuteBufferAddVertices = (char(*)(void*, int))0x00595095;
		const auto XwaD3dExecuteBufferProcessVertices = (char(*)())0x00595106;
		const auto XwaD3dExecuteBufferAddTriangles = (char(*)(void*, int))0x00595191;
		const auto XwaD3dExecuteBufferUnlockAndExecute = (char(*)())0x005954D6;

		XwaD3dExecuteBufferLock();
		XwaD3dExecuteBufferAddVertices(*(void**)0x064D1A8, *(int*)0x06628E0);
		XwaD3dExecuteBufferProcessVertices();
		XwaD3dExecuteBufferAddTriangles(*(void**)0x066283C, *(int*)0x0686ABC);
		XwaD3dExecuteBufferUnlockAndExecute();

		*(int*)0x0686ABC = 0;
		*(int*)0x06628E0 = 0;
	}

	const auto L00480370 = (void(*)(const SceneCompData* scene))0x00480370;

	if (g_isInRenderHyperspaceLines)
	{
		// The hyperspace effect is super slow for some reason. Let's disable it if we're rendering the new
		// version
		if (!g_bReshadeEnabled)
			L00480370(scene);
		return;
	}

	g_rendererType = RendererType_Main;
	g_current_renderer->MainSceneHook(scene);
	g_current_renderer->BuildGlowMarks(scene);
	g_current_renderer->RenderGlowMarks();
}

void D3dRendererShadowHook(SceneCompData* scene)
{
	g_rendererType = RendererType_Shadow;
	g_current_renderer->HangarShadowSceneHook(scene);
}

LBVH *LoadLBVH(char *s_XwaIOFileName) {
	char sBVHFileName[MAX_OPT_NAME];
	// s_XwaIOFileName includes the relative path, like "FlightModels\AWingExterior.opt"
	int len = strlen(s_XwaIOFileName);
	sprintf_s(sBVHFileName, "%s", s_XwaIOFileName);

	int i = len - 1;
	while (i > 0 && sBVHFileName[i] != '.') i--;
	i++;
	sBVHFileName[i++] = 'b';
	sBVHFileName[i++] = 'v';
	sBVHFileName[i++] = 'h';
	sBVHFileName[i++] = 0;
	//log_debug("[DBG] [BVH] Loading BVH: [%s]", sBVHFileName);
	return LBVH::LoadLBVH(sBVHFileName, true, false);
}

// This path is hit both in the Tech Room and during regular flight
void D3dRendererOptLoadHook(int handle)
{
	const auto GetSizeFromHandle = (int(*)(int))0x0050E3B0;

	// XwaIOFileName contains the filename of the loaded OPT
	// const char* XwaIOFileName = (const char*)0x0080DA60;
	char* s_XwaIOFileName = (char*)0x0080DA60;
	GetSizeFromHandle(handle);
	sprintf_s(g_curOPTLoaded, MAX_OPT_NAME, s_XwaIOFileName);
	//log_debug("[DBG] Loading [%s]", s_XwaIOFileName);
	// s_XwaIOFileName includes the relative path, like "FlightModels\AWingExterior.opt"
	// Here we can side-load additional data for this OPT, like tangent maps (?) or
	// pre-computed BVH data.
	if (g_bRTEnabledInTechRoom && InTechGlobe()) {
		if (g_current_renderer->_lbvh != nullptr)
		{
			// Re-create the LBVH
			delete g_current_renderer->_lbvh;
			g_current_renderer->_lbvh = nullptr;
		}
		// Re-create the BVH buffers:
		g_current_renderer->_isRTInitialized = false;
		ClearGlobalLBVHMap();
		g_meshToFGMap.clear(); // Called only in the Tech Room to properly compute the tangent map each time an OPT is loaded
	}

	// This hook is called every time an OPT is loaded. This can happen in the
	// Tech Room and during regular flight. Either way, the cached meshes are
	// cleared. This prevents artifacts in the Tech Room (and possibly during
	// regular flight as well).
	D3dRendererFlightStart();
}

char* OptNodeTypeToStr(int type)
{
	switch (type) {
	case OptNode_NodeGroup:
		return "NodeGroup";
	case OptNode_FaceData:
		return "FaceData";
	case OptNode_TransformPositionRotation:
		return "TransformPositionRotation";
	case OptNode_MeshVertices:
		return "MeshVertices";
	case OptNode_TransformPosition:
		return "TransformPosition";
	case OptNode_TransformRotation:
		return "TransformRotation";
	case OptNode_TransformScale:
		return "TransformScale";
	case OptNode_NodeReference:
		return "NodeReference";
	case OptNode_Unknown9:
		return "Unknown9";
	case OptNode_Unknown10:
		return "Unknown10";
	case OptNode_VertexNormals:
		return "VertexNormals";
	case OptNode_Unknown12:
		return "Unknown12";
	case OptNode_TextureVertices:
		return "TextureVertices";
	case OptNode_Unknown14:
		return "Unknown14";
	case OptNode_FaceData_0F:
		return "FaceData_0F";
	case OptNode_FaceData_10:
		return "FaceData_10";
	case OptNode_FaceData_11:
		return "FaceData_11";
	case OptNode_Unknown19:
		return "Unknown19";
	case OptNode_Texture:
		return "Texture";
	case OptNode_FaceGrouping:
		return "FaceGrouping";
	case OptNode_Hardpoint:
		return "Hardpoint";
	case OptNode_RotationScale:
		return "RotationScale";
	case OptNode_NodeSwitch:
		return "NodeSwitch";
	case OptNode_MeshDescriptor:
		return "MeshDescriptor";
	case OptNode_TextureAlpha:
		return "TextureAlpha";
	case OptNode_D3DTexture:
		return "D3DTexture";
	case OptNode_EngineGlow:
		return "EngineGlow";
	};
	return "Invalid";
}

void ParseOptNode(OptNode* node, std::string prefix)
{
	if (node == nullptr)
		return;

	log_debug("[DBG] [OPT] %sname: %s, "
		"type: %d:%s, "
		"p1: %d, p2: %d, "
		"numNodes: %d",
		prefix.c_str(),
		node->Name, node->NodeType, OptNodeTypeToStr(node->NodeType),
		node->Parameter1, node->Parameter2,
		node->NumOfNodes);

	if (node->NodeType == OptNode_MeshDescriptor)
	{
		char** s_stringsComponentName = (char** )0x0091B160;
		int componentIndex = *(char*)node->Parameter2;
		log_debug("[DBG] [OPT] %scompIndex:%d = %s",
			(prefix + "      ").c_str(),
			componentIndex, s_stringsComponentName[componentIndex]);
	}

	if (node->NumOfNodes > 0)
	{
		if (node->NodeType == OptNode_FaceGrouping)
		{
			int LODs = node->NumOfNodes;
			if (LODs > 1)
				log_debug("[DBG] [OPT] %sLODs: %d", prefix.c_str(), LODs);
		}

		for (int i = 0; i < node->NumOfNodes; i++)
			ParseOptNode(node->Nodes[i], prefix + "   ");
	}
}

void ParseOptFaceGrouping(int meshKey, OptNode* outerNode)
{
	if (outerNode->NodeType != OptNode_FaceGrouping) {
		log_debug("[DBG] [OPT] ERROR: Tried to parse wrong type");
		return;
	}

	// The number of nodes here tells us the number of LODs
	int numLODs = outerNode->NumOfNodes;
#if VERBOSE_OPT_OUTPUT
	if (g_bDumpOptNodes) log_debug("[DBG] [OPT]        numLODs: %d", numLODs);
#endif

	for (int lodID = 0; lodID < numLODs; lodID++)
	{
		OptNode* node = outerNode->Nodes[lodID];
		if (node == nullptr) continue;

#if VERBOSE_OPT_OUTPUT
		if (g_bDumpOptNodes) log_debug("[DBG] [OPT]        Parsing LOD: %d", lodID);
#endif
		if (node->NodeType == OptNode_NodeGroup)
		{
			for (int j = 0; j < node->NumOfNodes; j++)
			{
				OptNode* subnode = node->Nodes[j];
				if (subnode == nullptr) continue;

				if (subnode->NodeType == OptNode_FaceData)
				{
					// This is not an error, the actual pointer to the scene->FaceIndices starts
					// 4 bytes after Parameter2.
					// scene->FaceIndices is the key used in g_FGToLODMap, see MakeFaceGroupKey().
					int faceGroupID = subnode->Parameter2 + 4;
					int numFaces = subnode->Parameter1;
					// g_FGToLODMap is used to coalesce vertices that belong on the same LOD when building the BVH (RT)
					g_FGToLODMap[faceGroupID] = lodID;

					auto it = g_meshToFGMap.find(meshKey);
					if (it == g_meshToFGMap.end())
					{
						// Initialize this entry
						g_meshToFGMap[meshKey] = std::vector<FGData>({ FGData(faceGroupID, numFaces) });
					}
					else
					{
						// Add this FG to the existing entry
						it->second.push_back(FGData(faceGroupID, numFaces));
					}

#if VERBOSE_OPT_OUTPUT
					if (g_bDumpOptNodes)
					{
						log_debug("[DBG] [OPT]            Adding FaceGroup: 0x%x, LOD: %d",
							faceGroupID, lodID);
					}
#endif
				}
			}
		}
	}
}

void ParseOptNodeGroup(int meshKey, OptNode* outerNode)
{
	for (int i = 0; i < outerNode->NumOfNodes; i++) {
		OptNode* node = outerNode->Nodes[i];
		if (node == nullptr) continue;
		if (node->NodeType == OptNode_FaceGrouping)
		{
#if VERBOSE_OPT_OUTPUT
			if (g_bDumpOptNodes) log_debug("[DBG] [OPT]    FaceGrouping, numNodes: %d", node->NumOfNodes);
#endif
			ParseOptFaceGrouping(meshKey, node);
		}
	}
}

// Finds and parses the NodeGroup entry in a mesh node.
// outerNode should correspond to a mesh entry and it should be a
// direct child of the OptHeader.
void ParseOptMeshEntry(int meshKey, OptNode *outerNode)
{
	for (int i = 0; i < outerNode->NumOfNodes; i++)
	{
		OptNode* node = outerNode->Nodes[i];
		if (node == nullptr) continue;

		if (node->NodeType == OptNode_NodeGroup)
		{
			ParseOptNodeGroup(meshKey, node);
		}
	}
}

void D3dRendererOptNodeHook(OptHeader* optHeader, int nodeIndex, SceneCompData* scene)
{
	const auto L00482000 = (void(*)(OptHeader*, OptNode*, SceneCompData*))0x00482000;

	OptNode* node = optHeader->Nodes[nodeIndex];
	g_current_renderer->_currentOptMeshIndex =
		(node->NodeType == OptNode_Texture || node->NodeType == OptNode_D3DTexture) ?
		(nodeIndex - 1) : nodeIndex;

	{
		// scene->MeshVertices is always 0 at this point, so it can't be used as a key.
		// Instead, we need to find the actual MeshVertices by looking at the data in
		// this node:
		if (node->NodeType == OptNode_NodeGroup)
		{
			for (int j = 0; j < node->NumOfNodes; j++)
			{
				OptNode* subnode = node->Nodes[j];
				if (subnode == nullptr) continue;

				/*
				if (subnode->NodeType == OptNode_VertexNormals)
				{
					int numNormals = subnode->Parameter1;
				}

				if (subnode->NodeType == OptNode_TextureVertices)
				{
					int numUVCoords = subnode->Parameter1;
				}
				*/

				if (subnode->NodeType == OptNode_MeshVertices)
				{
					//int numVertices = subnode->Parameter1;
					int meshKey = subnode->Parameter2;
					auto it = g_MeshTagMap.find(meshKey);
					if (it == g_MeshTagMap.end())
					{
						// DEBUG: Dump the node hierarchy when a hotkey is pressed
#define DEBUG_OPT_NODES 0
#if DEBUG_OPT_NODES == 1
						if (g_bDumpOptNodes && nodeIndex == 0)
						{
							log_debug("[DBG] [OPT] --------------------------------------------------------\n");
							log_debug("[DBG] [OPT] objectSpecies: %d, numNodes: %d",
								scene->pObject->ObjectSpecies, optHeader->NumOfNodes);
							for (int i = 0; i < optHeader->NumOfNodes; i++)
							{
								log_debug("[DBG] [OPT] nodeIndex: %d", i);
								ParseOptNode(optHeader->Nodes[i], "");
							}
						}
#endif

#if VERBOSE_OPT_OUTPUT
						if (g_bDumpOptNodes)
						{
							log_debug("[DBG] [OPT] Adding MeshVertices: 0x%x",
								(int)(subnode->Parameter2));
						}
#endif
						g_MeshTagMap[meshKey] = 1;
						ParseOptMeshEntry(meshKey, node);

						// DEBUG: Display the g_meshToFGMap to confirm it was built properly
#ifdef DISABLED
						if (g_bDumpOptNodes)
						{
							std::string msg = "";
							for (const FGData fgData : g_meshToFGMap[meshKey])
								msg += std::to_string(std::get<1>(fgData)) + ", ";

							log_debug("[DBG] mesh: 0x%x has %d FGs. numFaces: %s",
								meshKey, g_meshToFGMap[meshKey].size(), msg.c_str());
						}
#endif
					}
				}
			}
		}

	}

	L00482000(optHeader, node, scene);
}

std::vector<XwaD3DInfo>& GetD3dInfosArray()
{
	static bool _initialized = false;
	static std::vector<XwaD3DInfo> d3dInfos;

	if (!_initialized)
	{
		d3dInfos.reserve(1000000);
		memset(d3dInfos.data(), 0, d3dInfos.capacity() * sizeof(XwaD3DInfo));
		_initialized = true;
	}

	return d3dInfos;
}

bool D3dInfosArrayContains(XwaD3DInfo* d3dInfo)
{
	auto& d3dInfosArray = GetD3dInfosArray();

	bool contains = (d3dInfo >= d3dInfosArray.data()) && (d3dInfo < d3dInfosArray.data() + d3dInfosArray.capacity());
	return contains;
}

XwaD3DInfo* GetD3dInfosArrayFirstEmpty()
{
	auto& d3dInfosArray = GetD3dInfosArray();

	for (size_t i = 0; i < d3dInfosArray.capacity(); i++)
	{
		if (d3dInfosArray.data()[i].MipMapsCount == 0)
		{
			return d3dInfosArray.data() + i;
		}
	}

	return nullptr;
}

void D3dInfosArrayRelease(XwaD3DInfo* d3dInfo)
{
	if (d3dInfo->TextureDescription.Palettes)
	{
		delete[] d3dInfo->TextureDescription.Palettes;
		d3dInfo->TextureDescription.Palettes = nullptr;
	}

	XwaTextureData* colorMap = (XwaTextureData*)d3dInfo->ColorMap[0];

	if (colorMap)
	{
		colorMap->_textureView.Release();
		delete d3dInfo->ColorMap[0];
		d3dInfo->ColorMap[0] = nullptr;
	}

	XwaTextureData* lightMap = (XwaTextureData*)d3dInfo->LightMap[0];

	if (lightMap)
	{
		lightMap->_textureView.Release();
		delete d3dInfo->LightMap[0];
		d3dInfo->LightMap[0] = nullptr;
	}

	memset(d3dInfo, 0, sizeof(XwaD3DInfo));
}

void D3dReleaseD3DINFO(XwaD3DInfo* d3dInfo)
{
	const auto XwaRleaseD3DINFO = (void(*)(XwaD3DInfo*))0x004417B0;

	if (D3dInfosArrayContains(d3dInfo))
	{
		D3dInfosArrayRelease(d3dInfo);
	}
	else
	{
		XwaRleaseD3DINFO(d3dInfo);
	}
}

void D3dOptSetSceneTextureTag(XwaD3DInfo* d3dInfo, OptNode* textureNode)
{
	const char* XwaIOFileName = (const char*)0x0080DA60;
	std::string textureTag = std::string("opt,") + XwaIOFileName + "," + textureNode->Name;
	d3dInfo->TextureDescription.Palettes = (unsigned short*)new char[textureTag.size() + 1];
	strcpy_s((char*)d3dInfo->TextureDescription.Palettes, textureTag.size() + 1, textureTag.c_str());
}

class ColorConvert
{
public:
	ColorConvert()
	{
		for (unsigned int color = 0; color < 0x10000; color++)
		{
			unsigned int r = (color >> 11) & 0x1f;
			unsigned int g = (color >> 5) & 0x3f;
			unsigned int b = color & 0x1f;

			r = (r * 539086 + 32768) >> 16;
			g = (g * 265264 + 32768) >> 16;
			b = (b * 539086 + 32768) >> 16;

			this->color16to32[color] = (r << 16) | (g << 8) | b;
		}
	}

	unsigned int color16to32[0x10000];
};

ColorConvert g_colorConvert;

std::vector<unsigned char>* g_colorMapBuffer = nullptr;
std::vector<unsigned char>* g_illumMapBuffer = nullptr;
void ReleaseLargeTextureBuffer(std::vector<unsigned char>*& buffer);

float FindMipLevel(float texResolution, const float mipResolution)
{
	float mipLevel = 0;
	if (texResolution <= 0) return 0;

	// Find the mip level that makes this texture small enough for
	// diffuse illumination
	while (texResolution > mipResolution)
	{
		texResolution /= 2.0f;
		mipLevel += 1.0f;
	}

	return mipLevel;
}

std::vector<std::wstring> ListFiles(std::string path)
{
	std::vector<std::wstring> result;
	std::vector<std::wstring> temp;
	std::vector<int> keys;

	log_debug("[DBG] [CUBE] Listing files under [%s]", path.c_str());
	if (!fs::exists(path) || !fs::is_directory(path)) {
		log_debug("[DBG] [CUBE] ERROR: Directory %s does not exist", path.c_str());
		return result;
	}

	for (const auto& entry : fs::directory_iterator(path)) {
		// Check if the entry is a regular file
		if (fs::is_regular_file(entry.status())) {
			std::string fullName = path + "\\" + entry.path().filename().string();
			uint32_t idx = fullName.find_last_of('.');
			int key = atoi(fullName.substr(idx - 1, 1).c_str());
			log_debug("[DBG] [CUBE]   File: [%s]-[%d]", fullName.c_str(), key);
			keys.push_back(key);

			wchar_t wTexName[MAX_TEXTURE_NAME];
			size_t len = 0;
			mbstowcs_s(&len, wTexName, MAX_TEXTURE_NAME, fullName.c_str(), MAX_TEXTURE_NAME);
			std::wstring wstr(wTexName);
			temp.push_back(wstr);
		}
	}

	// Sort the entries by their last digit before the extension:
	for (uint32_t i = 0; i < temp.size(); i++) {
		for (uint32_t j = 0; j < keys.size(); j++) {
			if (keys[j] == i) {
				result.push_back(temp[j]);
				break;
			}
		}
	}

	return result;
}

/// <summary>
/// Projects a cubemap's light onto 9 spherical-harmonic coefficients (RGB, linear), for the
/// ambient light of the new PBR shading. The coefficients are already convolved with the
/// cosine lobe and divided by PI (Ramamoorthi & Hanrahan, "An Efficient Representation for
/// Irradiance Environment Maps", 2001), so evaluating them with a normal gives the average
/// light that a surface facing that way receives from the whole sky: the same units as
/// the sky's colors. It reads back a small mip (128x128 per face at most); the files are in
/// sRGB, so the texels are converted to linear. boost multiplies the brightest texels, like
/// CubeMapPrefilterCS.hlsl does (1 is off). sh[0][3] is set to 1 when it succeeds.
/// </summary>
static bool ComputeCubeMapSH(ID3D11Device* device, ID3D11DeviceContext* context,
	ID3D11Texture2D* cube, float sh[9][4], float boost)
{
	memset(sh, 0, sizeof(float) * 9 * 4);
	D3D11_TEXTURE2D_DESC desc;
	cube->GetDesc(&desc);
	if (desc.ArraySize != 6)
		return false;

	bool bgr;
	switch (desc.Format)
	{
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		bgr = false;
		break;
	case DXGI_FORMAT_B8G8R8A8_UNORM:
	case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
	case DXGI_FORMAT_B8G8R8X8_UNORM:
	case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
		bgr = true;
		break;
	default:
		log_debug("[DBG] [CUBE] SH: unsupported cubemap format %d, the ambient uses the cubemap's mips", desc.Format);
		return false;
	}

	// The largest mip that's 128x128 or smaller
	UINT mip = 0, size = desc.Width;
	while (size > 128 && mip + 1 < desc.MipLevels)
	{
		size = max(1u, size / 2);
		mip++;
	}

	D3D11_TEXTURE2D_DESC stagingDesc = {};
	stagingDesc.Width = size;
	stagingDesc.Height = size;
	stagingDesc.MipLevels = 1;
	stagingDesc.ArraySize = 6;
	stagingDesc.Format = desc.Format;
	stagingDesc.SampleDesc.Count = 1;
	stagingDesc.Usage = D3D11_USAGE_STAGING;
	stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> staging;
	if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, &staging)))
		return false;
	for (UINT face = 0; face < 6; face++)
		context->CopySubresourceRegion(staging.Get(), D3D11CalcSubresource(0, face, 1), 0, 0, 0,
			cube, D3D11CalcSubresource(mip, face, desc.MipLevels), nullptr);

	float toLinear[256];
	for (int i = 0; i < 256; i++)
	{
		const float c = i / 255.0f;
		toLinear[i] = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
	}

	// Band factors of the cosine lobe, divided by PI: PI, 2PI/3, PI/4
	const float band[9] = { 1.0f, 2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f };
	double acc[9][3] = {};
	double weightSum = 0;
	for (UINT face = 0; face < 6; face++)
	{
		D3D11_MAPPED_SUBRESOURCE map;
		if (FAILED(context->Map(staging.Get(), D3D11CalcSubresource(0, face, 1), D3D11_MAP_READ, 0, &map)))
			return false;
		for (UINT j = 0; j < size; j++)
		{
			const uint8_t* row = (const uint8_t*)map.pData + j * map.RowPitch;
			const float v = 2.0f * (j + 0.5f) / size - 1.0f;
			for (UINT i = 0; i < size; i++)
			{
				const float u = 2.0f * (i + 0.5f) / size - 1.0f;
				// The direction of this texel, in the D3D cubemap convention (the faces are
				// +X, -X, +Y, -Y, +Z, -Z; see the order of the files in LoadCubeMap)
				float x, y, z;
				switch (face)
				{
				case 0:  x =  1; y = -v; z = -u; break;
				case 1:  x = -1; y = -v; z =  u; break;
				case 2:  x =  u; y =  1; z =  v; break;
				case 3:  x =  u; y = -1; z = -v; break;
				case 4:  x =  u; y = -v; z =  1; break;
				default: x = -u; y = -v; z = -1; break;
				}
				const float len2 = x * x + y * y + z * z;
				const float invLen = 1.0f / sqrtf(len2);
				x *= invLen; y *= invLen; z *= invLen;
				// The texel's solid angle, up to a constant
				const float weight = 1.0f / (len2 * sqrtf(len2));

				const uint8_t* texel = row + i * 4;
				float r = toLinear[texel[bgr ? 2 : 0]];
				float g = toLinear[texel[1]];
				float b = toLinear[texel[bgr ? 0 : 2]];
				if (boost != 1.0f)
				{
					// Only the bright texels: nothing below 60% of full brightness, the full
					// boost at 100%
					const float value = max(texel[0], max(texel[1], texel[2])) / 255.0f;
					float t = min(max((value - 0.6f) / 0.4f, 0.0f), 1.0f);
					t = t * t * (3.0f - 2.0f * t);
					const float factor = 1.0f + (boost - 1.0f) * t * t;
					r *= factor; g *= factor; b *= factor;
				}

				const float Y[9] = {
					0.282095f,
					0.488603f * y, 0.488603f * z, 0.488603f * x,
					1.092548f * x * y, 1.092548f * y * z, 0.315392f * (3.0f * z * z - 1.0f),
					1.092548f * x * z, 0.546274f * (x * x - y * y),
				};
				for (int k = 0; k < 9; k++)
				{
					acc[k][0] += r * Y[k] * weight;
					acc[k][1] += g * Y[k] * weight;
					acc[k][2] += b * Y[k] * weight;
				}
				weightSum += weight;
			}
		}
		context->Unmap(staging.Get(), D3D11CalcSubresource(0, face, 1));
	}

	// The weights add up to the whole sphere, 4 PI
	const double norm = 4.0 * 3.14159265358979 / weightSum;
	for (int k = 0; k < 9; k++)
		for (int c = 0; c < 3; c++)
			sh[k][c] = (float)(acc[k][c] * norm * band[k]);
	sh[0][3] = 1.0f;
	log_debug("[DBG] [CUBE] SH from mip %d (%dx%d): average light %0.3f, %0.3f, %0.3f",
		mip, size, size, sh[0][0] * 0.282095f, sh[0][1] * 0.282095f, sh[0][2] * 0.282095f);
	return true;
}

/// <summary>
/// Makes the GGX-prefiltered version of a cubemap, for the reflections of the new PBR
/// shading (pbr_cubemap_prefilter): a 16-bit float, linear cubemap of up to 256x256 per face
/// and 6 mips, from roughness 0 (mip 0, the sky itself) to roughness 1 (the last mip). It's
/// computed on the GPU by CubeMapPrefilterCS.hlsl, once, when the cubemap is loaded. boost:
/// see AllRegionsIllumBoost (1 is off). Needs feature level 11 (compute shaders); without it, the
/// reflections use the cubemap's own mips.
/// </summary>
static bool PrefilterCubeMap(ID3D11Device* device, ID3D11DeviceContext* context,
	ID3D11Texture2D* src, ID3D11ShaderResourceView* srcSRV, float boost,
	ID3D11Texture2D** dstTex, ID3D11ShaderResourceView** dstSRV)
{
	if (device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
	{
		log_debug("[DBG] [CUBE] Prefilter: needs feature level 11, the reflections use the cubemap's mips");
		return false;
	}

	// The shader and its resources, made once per device
	static ID3D11Device* s_device = nullptr;
	static ComPtr<ID3D11ComputeShader> s_shader;
	static ComPtr<ID3D11Buffer> s_constants;
	static ComPtr<ID3D11SamplerState> s_sampler;
	if (s_device != device)
	{
		s_shader.Release(); s_constants.Release(); s_sampler.Release();
		if (FAILED(device->CreateComputeShader(g_CubeMapPrefilterCS, sizeof(g_CubeMapPrefilterCS), nullptr, &s_shader)))
			return false;
		D3D11_BUFFER_DESC cbDesc = {};
		cbDesc.ByteWidth = 32;
		cbDesc.Usage = D3D11_USAGE_DEFAULT;
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		if (FAILED(device->CreateBuffer(&cbDesc, nullptr, &s_constants)))
			return false;
		D3D11_SAMPLER_DESC samplerDesc = {};
		samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		samplerDesc.MaxLOD = FLT_MAX;
		if (FAILED(device->CreateSamplerState(&samplerDesc, &s_sampler)))
			return false;
		s_device = device;
	}

	D3D11_TEXTURE2D_DESC srcDesc;
	src->GetDesc(&srcDesc);
	const bool srcIsSRGB =
		srcDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
		srcDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
		srcDesc.Format == DXGI_FORMAT_B8G8R8X8_UNORM;

	// 256x256 per face at most, and mips down to 8x8 (6 of them at 256)
	const UINT size = min(256u, (UINT)srcDesc.Width);
	UINT levels = 1;
	for (UINT s = size; levels < 6 && s > 8; s /= 2)
		levels++;

	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width = size;
	desc.Height = size;
	desc.MipLevels = levels;
	desc.ArraySize = 6;
	desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
	if (FAILED(device->CreateTexture2D(&desc, nullptr, dstTex)))
		return false;
	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = desc.Format;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
	srvDesc.TextureCube.MipLevels = levels;
	if (FAILED(device->CreateShaderResourceView(*dstTex, &srvDesc, dstSRV)))
	{
		(*dstTex)->Release();
		*dstTex = nullptr;
		return false;
	}

	// The game doesn't use compute shaders, but their state is restored anyway
	ComPtr<ID3D11ComputeShader> oldShader;
	ComPtr<ID3D11ShaderResourceView> oldSRV;
	ComPtr<ID3D11UnorderedAccessView> oldUAV;
	ComPtr<ID3D11Buffer> oldConstants;
	ComPtr<ID3D11SamplerState> oldSampler;
	context->CSGetShader(&oldShader, nullptr, nullptr);
	context->CSGetShaderResources(0, 1, &oldSRV);
	context->CSGetUnorderedAccessViews(0, 1, &oldUAV);
	context->CSGetConstantBuffers(0, 1, &oldConstants);
	context->CSGetSamplers(0, 1, &oldSampler);

	context->CSSetShader(s_shader.Get(), nullptr, 0);
	context->CSSetShaderResources(0, 1, &srcSRV);
	context->CSSetSamplers(0, 1, s_sampler.GetAddressOf());
	context->CSSetConstantBuffers(0, 1, s_constants.GetAddressOf());
	bool ok = true;
	for (UINT mip = 0; mip < levels; mip++)
	{
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = desc.Format;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
		uavDesc.Texture2DArray.MipSlice = mip;
		uavDesc.Texture2DArray.FirstArraySlice = 0;
		uavDesc.Texture2DArray.ArraySize = 6;
		ComPtr<ID3D11UnorderedAccessView> uav;
		if (FAILED(device->CreateUnorderedAccessView(*dstTex, &uavDesc, &uav)))
		{
			ok = false;
			break;
		}
		const UINT mipSize = max(1u, size >> mip);
		const float constants[8] = {
			levels > 1 ? (float)mip / (float)(levels - 1) : 0.0f, // roughness
			(float)srcDesc.Width,
			(float)mipSize,
			(float)(srcDesc.MipLevels - 1),
			max(0.0f, boost),
			srcIsSRGB ? 1.0f : 0.0f,
			128.0f, // GGX samples per pixel
			0.0f,
		};
		context->UpdateSubresource(s_constants.Get(), 0, nullptr, constants, 0, 0);
		context->CSSetUnorderedAccessViews(0, 1, uav.GetAddressOf(), nullptr);
		context->Dispatch((mipSize + 7) / 8, (mipSize + 7) / 8, 6);
	}

	ID3D11UnorderedAccessView* nullUAV = nullptr;
	context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
	context->CSSetShader(oldShader.Get(), nullptr, 0);
	context->CSSetShaderResources(0, 1, oldSRV.GetAddressOf());
	context->CSSetUnorderedAccessViews(0, 1, oldUAV.GetAddressOf(), nullptr);
	context->CSSetConstantBuffers(0, 1, oldConstants.GetAddressOf());
	context->CSSetSamplers(0, 1, oldSampler.GetAddressOf());

	if (!ok)
	{
		(*dstSRV)->Release(); *dstSRV = nullptr;
		(*dstTex)->Release(); *dstTex = nullptr;
		return false;
	}
	log_debug("[DBG] [CUBE] Prefiltered cubemap: %dx%d, %d mips, boost %0.2f", size, size, levels, boost);
	return true;
}

/// <summary>
/// Loads the 6 faces of a cubemap from path. When sh_out isn't null, it also gets the
/// cubemap's spherical-harmonic irradiance (see ComputeCubeMapSH()), and when prefTex and
/// prefSRV aren't null, its GGX-prefiltered version (see PrefilterCubeMap()). illumBoost
/// applies to both.
/// When path is an HDR cubemap (six .hdr faces in its hdr subfolder), the faces are the JPGs that
/// are made in path from the .hdr files with hdrSettings (see HDRCubeMap.h); then *bHDR_out is
/// true and *hdrInfo_out has the sun and the sky's light. The SH and the prefiltered cubemap then
/// come from hdr\light.txt and hdr\light.dds: the sky without its sun, which lights the ships as
/// XWA's sun instead.
/// </summary>
bool LoadCubeMap(const std::string path,
	const float mipResolution, float* texResolution,
	ID3D11Texture2D** cubeTexture,
	ID3D11ShaderResourceView** cubeTextureSRV,
	float *diffuseMipLevel_out,
	float (*sh_out)[4] = nullptr,
	float illumBoost = 1.0f,
	ID3D11Texture2D** prefTex = nullptr,
	ID3D11ShaderResourceView** prefSRV = nullptr,
	const HDRCacheSettings& hdrSettings = HDRCacheSettings(),
	bool* bHDR_out = nullptr,
	HDRCubeMapInfo* hdrInfo_out = nullptr)
{
	if (sh_out != nullptr)
		sh_out[0][3] = 0.0f;
	if (bHDR_out != nullptr)
		*bHDR_out = false;
	// The previous prefiltered cubemap is released first, so a failure doesn't leave it in use
	if (prefSRV != nullptr && *prefSRV != nullptr) { (*prefSRV)->Release(); *prefSRV = nullptr; }
	if (prefTex != nullptr && *prefTex != nullptr) { (*prefTex)->Release(); *prefTex = nullptr; }

	HRESULT res = S_OK;
	auto& resources = g_deviceResources;
	auto& device    = g_deviceResources->_d3dDevice;
	auto& context   = g_deviceResources->_d3dDeviceContext;
	ID3D11Texture2D* cubeFace = nullptr;

	if (path.size() == 0)
		return false;

	// An HDR cubemap: what's displayed comes from its cache of JPGs
	std::string facesPath = path;
	std::string hdrLightDDSPath;
	HDRCubeMapInfo hdrInfo;
	const bool bHDR = IsHDRCubeMapFolder(path);
	if (bHDR)
	{
		if (!PrepareHDRCubeMap(path, hdrSettings, facesPath, hdrLightDDSPath, hdrInfo))
			return false;
		if (bHDR_out != nullptr)
			*bHDR_out = true;
		if (hdrInfo_out != nullptr)
			*hdrInfo_out = hdrInfo;
	}

	std::vector<std::wstring> fileNames = ListFiles(facesPath.c_str());
	const bool cubeMapComplete = (fileNames.size() == 6);
	if (!cubeMapComplete)
		return false;
	log_debug("[DBG] [CUBE] Loading files under [%s]", path.c_str());

	D3D11_BOX box;
	box.left   = 0;
	box.top    = 0;
	box.front  = 0;
	box.right  = 1; // Will be defined later
	box.bottom = 1; // Will be defined later
	box.back   = 1;

	// 0: Right
	// 1: Left
	// 2: Top
	// 3: Down
	// 4: Fwd
	// 5: Back
	int totalMipLevels = 0;
	UINT size = 0;
	*diffuseMipLevel_out = 0;
	for (uint32_t cubeFaceIdx = 0; cubeFaceIdx < fileNames.size(); cubeFaceIdx++)
	{
		if (!g_config.EnableSideProcess || !g_bXwaDDrawPlayerPresent)
		{
			ID3D11ShaderResourceView* cubeFaceSRV = nullptr;

			// Using the "context" here and the SRV, causes mip-maps to be auto-generated by WIC.
			// Apparently, we need to do this in order for CopySubResourceRegion to work below.
			HRESULT res = DirectX::CreateWICTextureFromFile(device, context,
				fileNames[cubeFaceIdx].c_str(), (ID3D11Resource**)&cubeFace, &cubeFaceSRV);
		}
		else
		{
			HANDLE handle;
			HRESULT res = ExeLoadTexture(fileNames[cubeFaceIdx], &handle);

			if (SUCCEEDED(res))
			{
				res = device->OpenSharedResource(handle, IID_PPV_ARGS(&cubeFace));
				ExeLoadTextureRelease();
			}
		}

		if (SUCCEEDED(res))
		{
			// When the first face of the cube is loaded, we get the size of the texture
			// and we use that to re-create the cubeTexture and cubeTextureSRV:
			if (cubeFaceIdx == 0)
			{
				D3D11_TEXTURE2D_DESC desc;
				cubeFace->GetDesc(&desc);
				size = desc.Width;
				*texResolution = (float)size;
				box.right = box.bottom = size;
				totalMipLevels = desc.MipLevels;

				*diffuseMipLevel_out = FindMipLevel(*texResolution, mipResolution);

				D3D11_TEXTURE2D_DESC cubeDesc = {};
				D3D11_SHADER_RESOURCE_VIEW_DESC cubeSRVDesc = {};
				cubeDesc.Width     = size;
				cubeDesc.Height    = size;
				// Use totalMipLevels here if you want to copy each level manually. See the loop below...
				cubeDesc.MipLevels = 0;
				cubeDesc.ArraySize = 6;
				cubeDesc.Format    = desc.Format; // Use the texture's format
				cubeDesc.Usage     = D3D11_USAGE_DEFAULT;
				cubeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
				cubeDesc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
				cubeDesc.CPUAccessFlags     = 0;
				cubeDesc.SampleDesc.Count   = 1;
				cubeDesc.SampleDesc.Quality = 0;

				cubeSRVDesc.Format        = cubeDesc.Format;
				cubeSRVDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
				// Use totalMipLevels here if you want to copy each level manually. See the loop below...
				cubeSRVDesc.TextureCube.MipLevels       = -1;
				cubeSRVDesc.TextureCube.MostDetailedMip = 0;

				if (*cubeTexture != nullptr) (*cubeTexture)->Release();
				if (*cubeTextureSRV != nullptr) (*cubeTextureSRV)->Release();

				res = device->CreateTexture2D(&cubeDesc, nullptr, cubeTexture);
				if (FAILED(res))
				{
					log_debug("[DBG] [CUBE] FAILED when creating cubeTexture: 0x%x", res);
					return false;
				}

				res = device->CreateShaderResourceView(*cubeTexture, &cubeSRVDesc, cubeTextureSRV);
				if (FAILED(res))
				{
					log_debug("[DBG] [CUBE] FAILED to create cubeTextureSRV: 0x%x", res);
					return false;
				}
			}

			// The destination subresource is an array, so we need to use cubeFaceIdx...
			UINT dstSubResourceIdx = D3D11CalcSubresource(0, cubeFaceIdx, totalMipLevels);
			// ... but the source is not an array, so the array index is always 0:
			UINT srcSubResourceIdx = D3D11CalcSubresource(0, 0, totalMipLevels);
			context->CopySubresourceRegion(*cubeTexture, dstSubResourceIdx, 0, 0, 0,
				cubeFace, srcSubResourceIdx, nullptr);

			/*
			// This code works, but I think it's more work copying all the mip levels than
			// having the GPU generate the mips on the final cubemap.
			for (int mipLevel = 0; mipLevel < totalMipLevels; mipLevel++)
			{
				// The destination subresource is an array, so we need to use cubeFaceIdx...
				UINT dstSubResourceIdx = D3D11CalcSubresource(mipLevel, cubeFaceIdx, totalMipLevels);
				// ... but the source is not an array, so the array index is always 0:
				UINT srcSubResourceIdx = D3D11CalcSubresource(mipLevel, 0, totalMipLevels);
				context->CopySubresourceRegion(*cubeTexture, dstSubResourceIdx, 0, 0, 0,
					cubeFace, srcSubResourceIdx, nullptr);
			}
			*/
		}
		else
		{
			log_debug("[DBG] [CUBE] COULD NOT LOAD CUBEFACE [%d]. Error: 0x%x", cubeFaceIdx, res);
			return false;
		}
	}

	context->GenerateMips(*cubeTextureSRV);
	//DirectX::SaveDDSTextureToFile(context, *cubeTexture, L"C:\\Temp\\_cubeTexture.dds");
	if (bHDR)
	{
		// The light of an HDR cubemap: its sky without the sun, from the cache. The SH was
		// computed from it, and light.dds is the prefilter's source. IllumBoost doesn't apply:
		// nothing is clipped.
		if (sh_out != nullptr)
		{
			for (int b = 0; b < 9; b++)
			{
				for (int c = 0; c < 3; c++)
					sh_out[b][c] = hdrInfo.skySH[b][c];
				sh_out[b][3] = 0.0f;
			}
			sh_out[0][3] = 1.0f;
		}
		if (prefTex != nullptr && prefSRV != nullptr)
		{
			wchar_t wPath[MAX_PATH];
			size_t len = 0;
			mbstowcs_s(&len, wPath, MAX_PATH, hdrLightDDSPath.c_str(), _TRUNCATE);
			ComPtr<ID3D11Resource> lightRes;
			ComPtr<ID3D11ShaderResourceView> lightSRV;
			ComPtr<ID3D11Texture2D> lightTex;
			HRESULT hr = DirectX::CreateDDSTextureFromFile(device, wPath, &lightRes, &lightSRV);
			if (SUCCEEDED(hr))
				hr = lightRes.As(&lightTex);
			if (SUCCEEDED(hr))
				PrefilterCubeMap(device, context, lightTex.Get(), lightSRV.Get(), 1.0f, prefTex, prefSRV);
			else
				log_debug("[DBG] [CUBE] ERROR: can't load %s: 0x%x, the reflections use the cubemap's mips",
					hdrLightDDSPath.c_str(), hr);
		}
		log_debug("[DBG] [CUBE] The light comes from the cache: SH %s, prefiltered %s",
			sh_out != nullptr ? "yes" : "no", (prefSRV != nullptr && *prefSRV != nullptr) ? "yes" : "no");
		return true;
	}
	if (sh_out != nullptr)
		ComputeCubeMapSH(device, context, *cubeTexture, sh_out, illumBoost);
	if (prefTex != nullptr && prefSRV != nullptr)
		PrefilterCubeMap(device, context, *cubeTexture, *cubeTextureSRV, illumBoost, prefTex, prefSRV);
	return true;
}

static int prevMissionIndex = -1;

/// <summary>
/// Sets prevMissionIndex = -1. This causes the .ini file for the current mission
/// to be reloaded -- and its cubemaps too.
/// </summary>
void ResetMissionCubeMaps()
{
	prevMissionIndex = -1;
	// Reset the mission-specific list of starfield backdrops. This should
	// get populated when the mission .ini file is loaded.
	g_DisabledGroupIdImageIdMap.clear();
	g_EnabledOvrGroupIdImageIdMap.clear();
	CubeMapEditResetAngles();
	CubeMapEditResetRUF();
}

void ParseCubeMapMissionIni(const std::vector<std::string>& lines)
{
	g_DisabledGroupIdImageIdMap.clear();
	g_EnabledOvrGroupIdImageIdMap.clear();

	std::string DisabledBackdropList = GetFileKeyValue(lines, "DisabledBackdrops");
	PopulateBackdropsMap(DisabledBackdropList, g_DisabledGroupIdImageIdMap);

	std::string EnabledBackdropList = GetFileKeyValue(lines, "EnabledBackdrops");
	PopulateBackdropsMap(EnabledBackdropList, g_EnabledOvrGroupIdImageIdMap);


	g_CubeMaps.allRegionsSpecular   = GetFileKeyValueFloat(lines, "AllRegionsSpecular",   0.55f);
	g_CubeMaps.allRegionsAmbientInt = GetFileKeyValueFloat(lines, "AllRegionsAmbientInt", 0.50f);
	g_CubeMaps.allRegionsAmbientMin = GetFileKeyValueFloat(lines, "AllRegionsAmbientMin", 0.01f);
	g_CubeMaps.allRegionsAngX = GetFileKeyValueFloat(lines, "AllRegionsRotationX", 0.0f);
	g_CubeMaps.allRegionsAngY = GetFileKeyValueFloat(lines, "AllRegionsRotationY", 0.0f);
	g_CubeMaps.allRegionsAngZ = GetFileKeyValueFloat(lines, "AllRegionsRotationZ", 0.0f);
	EulerAnglesToRUF(g_CubeMaps.allRegionsAngX, g_CubeMaps.allRegionsAngY, g_CubeMaps.allRegionsAngZ,
		g_CubeMaps.editAllRegionsR, g_CubeMaps.editAllRegionsU, g_CubeMaps.editAllRegionsF);

	g_CubeMaps.allRegionsOvrAngX = GetFileKeyValueFloat(lines, "AllRegionsOverlayRotationX", g_CubeMaps.allRegionsAngX);
	g_CubeMaps.allRegionsOvrAngY = GetFileKeyValueFloat(lines, "AllRegionsOverlayRotationY", g_CubeMaps.allRegionsAngY);
	g_CubeMaps.allRegionsOvrAngZ = GetFileKeyValueFloat(lines, "AllRegionsOverlayRotationZ", g_CubeMaps.allRegionsAngZ);
	EulerAnglesToRUF(g_CubeMaps.allRegionsOvrAngX, g_CubeMaps.allRegionsOvrAngY, g_CubeMaps.allRegionsOvrAngZ,
		g_CubeMaps.editAllRegionsOvrR, g_CubeMaps.editAllRegionsOvrU, g_CubeMaps.editAllRegionsOvrF);

	// Multiplies the brightest parts of the sky for the lighting of the new PBR shading (1: off)
	g_CubeMaps.allRegionsIllumBoost = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsIllumBoost", 1.0f));
	// HDR cubemaps: the exposure of the sky that's displayed
	g_CubeMaps.allRegionsHDRExposure = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsHDRExposure", 1.0f));
	// HDR cubemaps: the share of the sky's light that makes its brightest spot a sun
	g_CubeMaps.allRegionsHDRSunThreshold = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsHDRSunThreshold", 0.05f));
	// HDR cubemaps: the strength of their light (the sun, the ambient and the reflections)
	g_CubeMaps.allRegionsHDRIntensity = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsHDRIntensity", 1.0f));
	// The sun flare, where the cubemap is drawn
	g_CubeMaps.allRegionsEnableFlare = GetFileKeyValueInt(lines, "AllRegionsEnableFlare", 1) != 0;
	g_CubeMaps.allRegionsFlareSize = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsFlareSize", 1.0f));
	// HDR cubemaps: their sun replaces XWA's
	g_CubeMaps.allRegionsHDRSunEnabled = GetFileKeyValueInt(lines, "AllRegionsHDRSunEnabled", 1) != 0;
	// HDR cubemaps: the strength and the saturation of the sky's light (not the sun's)
	g_CubeMaps.allRegionsHDRAmbientIntensity = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsHDRAmbientIntensity", 1.0f));
	g_CubeMaps.allRegionsHDRAmbientSaturation = max(0.0f, GetFileKeyValueFloat(lines, "AllRegionsHDRAmbientSaturation", 1.0f));

	g_CubeMaps.allRegionsMipRes = GetFileKeyValueFloat(lines, "AllRegionsReflectionRes", 8.0f);
	g_CubeMaps.allRegionsDiffuseMipLevel = FindMipLevel(g_CubeMaps.allRegionsTexRes, g_CubeMaps.allRegionsMipRes);

	g_CubeMaps.hangarAngX = GetFileKeyValueFloat(lines, "HangarRotationX", g_CubeMaps.bUseNewOrientation ? 0.0f : -90.0f);
	g_CubeMaps.hangarAngY = GetFileKeyValueFloat(lines, "HangarRotationY", 0.0f);
	g_CubeMaps.hangarAngZ = GetFileKeyValueFloat(lines, "HangarRotationZ", 0.0f);

	g_CubeMaps.hangarOvrAngX = GetFileKeyValueFloat(lines, "HangarOverlayRotationX", g_CubeMaps.bUseNewOrientation ? 0.0f : -90.0f);
	g_CubeMaps.hangarOvrAngY = GetFileKeyValueFloat(lines, "HangarOverlayRotationY", 0.0f);
	g_CubeMaps.hangarOvrAngZ = GetFileKeyValueFloat(lines, "HangarOverlayRotationZ", 0.0f);

	char* regionSpecNames[MAX_MISSION_REGIONS]       = { "Region0Specular",   "Region1Specular",   "Region2Specular",   "Region3Specular" };
	char* regionAmbientIntNames[MAX_MISSION_REGIONS] = { "Region0AmbientInt", "Region1AmbientInt", "Region2AmbientInt", "Region3AmbientInt" };
	char* regionAmbientMinNames[MAX_MISSION_REGIONS] = { "Region0AmbientMin", "Region1AmbientMin", "Region2AmbientMin", "Region3AmbientMin" };

	char* regionAngX[MAX_MISSION_REGIONS] = { "Region0RotationX", "Region1RotationX", "Region2RotationX", "Region3RotationX" };
	char* regionAngY[MAX_MISSION_REGIONS] = { "Region0RotationY", "Region1RotationY", "Region2RotationY", "Region3RotationY" };
	char* regionAngZ[MAX_MISSION_REGIONS] = { "Region0RotationZ", "Region1RotationZ", "Region2RotationZ", "Region3RotationZ" };

	char* regionOvrAngX[MAX_MISSION_REGIONS] = {
		"Region0OverlayRotationX", "Region1OverlayRotationX", "Region2OverlayRotationX", "Region3OverlayRotationX" };
	char* regionOvrAngY[MAX_MISSION_REGIONS] = {
		"Region0OverlayRotationY", "Region1OverlayRotationY", "Region2OverlayRotationY", "Region3OverlayRotationY" };
	char* regionOvrAngZ[MAX_MISSION_REGIONS] = {
		"Region0OverlayRotationZ", "Region1OverlayRotationZ", "Region2OverlayRotationZ", "Region3OverlayRotationZ" };
	char* regionMipRes[MAX_MISSION_REGIONS] = { "Region0ReflectionRes", "Region1ReflectionRes", "Region2ReflectionRes", "Region3ReflectionRes" };
	char* regionIllumBoost[MAX_MISSION_REGIONS] = { "Region0IllumBoost", "Region1IllumBoost", "Region2IllumBoost", "Region3IllumBoost" };
	char* regionHDRExposure[MAX_MISSION_REGIONS] = { "Region0HDRExposure", "Region1HDRExposure", "Region2HDRExposure", "Region3HDRExposure" };
	char* regionHDRSunThreshold[MAX_MISSION_REGIONS] = {
		"Region0HDRSunThreshold", "Region1HDRSunThreshold", "Region2HDRSunThreshold", "Region3HDRSunThreshold" };
	char* regionHDRIntensity[MAX_MISSION_REGIONS] = { "Region0HDRIntensity", "Region1HDRIntensity", "Region2HDRIntensity", "Region3HDRIntensity" };
	char* regionEnableFlare[MAX_MISSION_REGIONS] = { "Region0EnableFlare", "Region1EnableFlare", "Region2EnableFlare", "Region3EnableFlare" };
	char* regionFlareSize[MAX_MISSION_REGIONS] = { "Region0FlareSize", "Region1FlareSize", "Region2FlareSize", "Region3FlareSize" };
	char* regionHDRSunEnabled[MAX_MISSION_REGIONS] = { "Region0HDRSunEnabled", "Region1HDRSunEnabled", "Region2HDRSunEnabled", "Region3HDRSunEnabled" };
	char* regionHDRAmbientIntensity[MAX_MISSION_REGIONS] = {
		"Region0HDRAmbientIntensity", "Region1HDRAmbientIntensity", "Region2HDRAmbientIntensity", "Region3HDRAmbientIntensity" };
	char* regionHDRAmbientSaturation[MAX_MISSION_REGIONS] = {
		"Region0HDRAmbientSaturation", "Region1HDRAmbientSaturation", "Region2HDRAmbientSaturation", "Region3HDRAmbientSaturation" };
	for (int i = 0; i < MAX_MISSION_REGIONS; i++)
	{
		g_CubeMaps.regionSpecular[i]   = GetFileKeyValueFloat(lines, regionSpecNames[i], 0.70f);
		g_CubeMaps.regionAmbientInt[i] = GetFileKeyValueFloat(lines, regionAmbientIntNames[i], 0.15f);
		g_CubeMaps.regionAmbientMin[i] = GetFileKeyValueFloat(lines, regionAmbientMinNames[i], 0.01f);

		g_CubeMaps.regionAngX[i] = GetFileKeyValueFloat(lines, regionAngX[i], 0.0f);
		g_CubeMaps.regionAngY[i] = GetFileKeyValueFloat(lines, regionAngY[i], 0.0f);
		g_CubeMaps.regionAngZ[i] = GetFileKeyValueFloat(lines, regionAngZ[i], 0.0f);
		EulerAnglesToRUF(g_CubeMaps.regionAngX[i], g_CubeMaps.regionAngY[i], g_CubeMaps.regionAngZ[i],
			g_CubeMaps.editRegionR[i], g_CubeMaps.editRegionU[i], g_CubeMaps.editRegionF[i]);

		g_CubeMaps.regionOvrAngX[i] = GetFileKeyValueFloat(lines, regionOvrAngX[i], g_CubeMaps.regionAngX[i]);
		g_CubeMaps.regionOvrAngY[i] = GetFileKeyValueFloat(lines, regionOvrAngY[i], g_CubeMaps.regionAngY[i]);
		g_CubeMaps.regionOvrAngZ[i] = GetFileKeyValueFloat(lines, regionOvrAngZ[i], g_CubeMaps.regionAngZ[i]);
		EulerAnglesToRUF(g_CubeMaps.regionOvrAngX[i], g_CubeMaps.regionOvrAngY[i], g_CubeMaps.regionOvrAngZ[i],
			g_CubeMaps.editRegionOvrR[i], g_CubeMaps.editRegionOvrU[i], g_CubeMaps.editRegionOvrF[i]);

		g_CubeMaps.regionMipRes[i] = GetFileKeyValueFloat(lines, regionMipRes[i], 16.0f);
		// Defaults to the boost of all the regions
		g_CubeMaps.regionIllumBoost[i] = max(0.0f, GetFileKeyValueFloat(lines, regionIllumBoost[i], g_CubeMaps.allRegionsIllumBoost));
		g_CubeMaps.regionHDRExposure[i] = max(0.0f, GetFileKeyValueFloat(lines, regionHDRExposure[i], g_CubeMaps.allRegionsHDRExposure));
		g_CubeMaps.regionHDRSunThreshold[i] = max(0.0f, GetFileKeyValueFloat(lines, regionHDRSunThreshold[i], g_CubeMaps.allRegionsHDRSunThreshold));
		g_CubeMaps.regionHDRIntensity[i] = max(0.0f, GetFileKeyValueFloat(lines, regionHDRIntensity[i], g_CubeMaps.allRegionsHDRIntensity));
		g_CubeMaps.regionEnableFlare[i] = GetFileKeyValueInt(lines, regionEnableFlare[i], g_CubeMaps.allRegionsEnableFlare ? 1 : 0) != 0;
		g_CubeMaps.regionFlareSize[i] = max(0.0f, GetFileKeyValueFloat(lines, regionFlareSize[i], g_CubeMaps.allRegionsFlareSize));
		g_CubeMaps.regionHDRSunEnabled[i] = GetFileKeyValueInt(lines, regionHDRSunEnabled[i], g_CubeMaps.allRegionsHDRSunEnabled ? 1 : 0) != 0;
		g_CubeMaps.regionHDRAmbientIntensity[i] = max(0.0f, GetFileKeyValueFloat(lines, regionHDRAmbientIntensity[i], g_CubeMaps.allRegionsHDRAmbientIntensity));
		g_CubeMaps.regionHDRAmbientSaturation[i] = max(0.0f, GetFileKeyValueFloat(lines, regionHDRAmbientSaturation[i], g_CubeMaps.allRegionsHDRAmbientSaturation));
		g_CubeMaps.regionDiffuseMipLevel[i] = FindMipLevel(g_CubeMaps.regionTexRes[i], g_CubeMaps.regionMipRes[i]);
	}
}

// The mission's cubemaps (LoadMissionCubeMaps())
static ID3D11Texture2D* s_cubeTextures[MAX_MISSION_REGIONS] = { nullptr, nullptr, nullptr, nullptr };
static ID3D11Texture2D* s_cubeTexturesIllum[MAX_MISSION_REGIONS] = { nullptr, nullptr, nullptr, nullptr };
static ID3D11Texture2D* s_cubeTexturesOvr[MAX_MISSION_REGIONS] = { nullptr, nullptr, nullptr, nullptr };
static ID3D11Texture2D* s_allRegionsCubeTexture = nullptr;
static ID3D11Texture2D* s_allRegionsIllumCubeTexture = nullptr;
static ID3D11Texture2D* s_allRegionsOvrCubeTexture = nullptr;
// Their folders (AllRegions, Region<N>), for ReloadHDRCubeMapsIfRequested()
static std::string s_allRegionsPath, s_regionPath[MAX_MISSION_REGIONS];
// Ctrl+Alt+L asked for the HDR cubemaps to be checked (ReloadCubeMapData())
static bool s_bHDRReloadRequested = false;

/// <summary>
/// After Ctrl+Alt+L (ReloadCubeMapData()): the HDR cubemaps whose cache doesn't match their
/// HDRExposure, HDRSunThreshold, hdr\sun_location.txt or .hdr files anymore are rebuilt and
/// loaded again. It runs at the start of a scene (D3dRenderer::SceneBegin()), on the render
/// thread: LoadCubeMap() leaves the pipeline as it was (the SH is read on the CPU, the prefilter
/// restores its compute state).
/// </summary>
static void ReloadHDRCubeMapsIfRequested()
{
	if (!s_bHDRReloadRequested)
		return;
	s_bHDRReloadRequested = false;
	if (!g_config.EnableCubeMaps)
		return;

	int reloaded = 0;
	if (g_CubeMaps.allRegionsHDR && s_allRegionsPath.size() > 0)
	{
		const HDRCacheSettings settings{ g_CubeMaps.allRegionsHDRExposure, g_CubeMaps.allRegionsHDRSunThreshold };
		if (HDRCacheNeedsRebuild(s_allRegionsPath, settings))
		{
			log_debug("[DBG] [CUBE] Reloading the HDR cubemap %s", s_allRegionsPath.c_str());
			g_CubeMaps.bRenderAllRegions = LoadCubeMap(s_allRegionsPath,
				g_CubeMaps.allRegionsMipRes, &g_CubeMaps.allRegionsTexRes,
				&s_allRegionsCubeTexture, &g_CubeMaps.allRegionsSRV, &g_CubeMaps.allRegionsDiffuseMipLevel,
				g_CubeMaps.allRegionsSH, g_CubeMaps.allRegionsIllumBoost,
				&g_CubeMaps.allRegionsPrefTex, &g_CubeMaps.allRegionsPrefSRV,
				settings, &g_CubeMaps.allRegionsHDR, &g_CubeMaps.allRegionsHDRInfo);
			reloaded++;
		}
	}
	for (int i = 0; i < MAX_MISSION_REGIONS; i++)
	{
		if (!g_CubeMaps.regionHDR[i] || s_regionPath[i].size() == 0)
			continue;
		const HDRCacheSettings settings{ g_CubeMaps.regionHDRExposure[i], g_CubeMaps.regionHDRSunThreshold[i] };
		if (!HDRCacheNeedsRebuild(s_regionPath[i], settings))
			continue;
		log_debug("[DBG] [CUBE] Reloading the HDR cubemap %s (region %d)", s_regionPath[i].c_str(), i);
		g_CubeMaps.bRenderInThisRegion[i] = LoadCubeMap(s_regionPath[i],
			g_CubeMaps.regionMipRes[i], &(g_CubeMaps.regionTexRes[i]),
			&s_cubeTextures[i], &g_CubeMaps.regionSRV[i], &g_CubeMaps.regionDiffuseMipLevel[i],
			g_CubeMaps.regionSH[i], g_CubeMaps.regionIllumBoost[i],
			&g_CubeMaps.regionPrefTex[i], &g_CubeMaps.regionPrefSRV[i],
			settings, &g_CubeMaps.regionHDR[i], &g_CubeMaps.regionHDRInfo[i]);
		reloaded++;
	}
	if (reloaded > 0)
		DisplayTimedMessage(3, 0, reloaded == 1 ? "HDR cubemap rebuilt" : "HDR cubemaps rebuilt");
}

void ReloadCubeMapData()
{
	std::string mission = xwaMissionFileName;
	const int dot = mission.find_last_of('.');
	mission = mission.substr(0, dot) + ".ini";
	log_debug("[DBG] [CUBE] Reloading ini: %s", mission.c_str());

	auto lines = GetFileLines(mission, "SkyBoxes");
	if (lines.size() <= 0)
	{
		log_debug("[DBG] [CUBE] No [SkyBoxes] tag, aborting.");
		return;
	}

	ParseCubeMapMissionIni(lines);
	// HDRExposure, HDRSunThreshold, sun_location.txt and the .hdr files: at the next scene
	s_bHDRReloadRequested = true;
}

/// <summary>
/// Check if the current mission has changed, and if so, load new cube maps and set
/// global flags (g_bRenderCubeMapInThisRegion) and SRVs (g_cubeTextureSRV).
/// This is currently called from D3dOptCreateTextureColorLight() while a mission
/// is being loaded.
/// </summary>
void LoadMissionCubeMaps()
{
	HRESULT res = S_OK;
	auto& resources = g_deviceResources;
	auto& device    = g_deviceResources->_d3dDevice;
	auto& context   = g_deviceResources->_d3dDeviceContext;

	if (g_config.EnableCubeMaps &&
		*missionIndexLoaded != prevMissionIndex && xwaMissionFileName != nullptr)
	{
		// Disable all cubemaps as soon as a new mission is loaded.
		// We'll re-enable them if we find the relevant settings in the .ini file.
		g_CubeMaps.bRenderAllRegions = false;
		g_CubeMaps.allRegionsHDR = false;
		for (int i = 0; i < MAX_MISSION_REGIONS; i++)
		{
			g_CubeMaps.bRenderInThisRegion[i]      = false;
			g_CubeMaps.bRenderIllumInThisRegion[i] = false;
			g_CubeMaps.bRenderOvrInThisRegion[i]   = false;
			g_CubeMaps.regionHDR[i]                = false;
		}

		std::string mission = xwaMissionFileName;
		const int dot = mission.find_last_of('.');
		mission = mission.substr(0, dot) + ".ini";
		log_debug("[DBG] [CUBE] Loading ini: %s", mission.c_str());

		auto lines = GetFileLines(mission, "SkyBoxes");
		if (lines.size() <= 0)
		{
			log_debug("[DBG] [CUBE] --- g_bRenderCubeMapInThisRegion = false (1)");
			goto out;
		}

		const std::string illumStr = "_illum";
		const std::string ovrStr   = "_overlay";

		g_CubeMaps.renderMode = g_CubeMaps.defaultRenderMode;
		std::string renderMode = GetFileKeyValue(lines, "RenderMode", "Effects");
		if (_stricmp(renderMode.c_str(), "golden") == 0)
		{
			g_CubeMaps.renderMode = CubeMapRenderMode::GOLDEN;
			log_debug("[DBG] [CUBE] Render mode for this mission set to GOLDEN");
		}

		std::string allRegionsPath = GetFileKeyValue(lines, "AllRegions");
		std::string allRegionsIllumPath = GetFileKeyValue(lines, "AllRegionsIllum",
			allRegionsPath.size() > 0 ? allRegionsPath + illumStr : "");
		std::string allRegionsOvrPath = GetFileKeyValue(lines, "AllRegionsOverlay",
			allRegionsPath.size() > 0 ? allRegionsPath + ovrStr : "");
		std::string regionPath[4];
		std::string regionIllumPath[4];
		std::string regionOvrPath[4];
		regionPath[0] = GetFileKeyValue(lines, "Region0");
		regionPath[1] = GetFileKeyValue(lines, "Region1");
		regionPath[2] = GetFileKeyValue(lines, "Region2");
		regionPath[3] = GetFileKeyValue(lines, "Region3");
		regionIllumPath[0] = GetFileKeyValue(lines, "Region0Illum",
			regionPath[0].size() > 0 ? regionPath[0] + illumStr : "");
		regionIllumPath[1] = GetFileKeyValue(lines, "Region1Illum",
			regionPath[1].size() > 0 ? regionPath[1] + illumStr : "");
		regionIllumPath[2] = GetFileKeyValue(lines, "Region2Illum",
			regionPath[2].size() > 0 ? regionPath[2] + illumStr : "");
		regionIllumPath[3] = GetFileKeyValue(lines, "Region3Illum",
			regionPath[3].size() > 0 ? regionPath[3] + illumStr : "");

		regionOvrPath[0] = GetFileKeyValue(lines, "Region0Overlay",
			regionPath[0].size() > 0 ? regionPath[0] + ovrStr : "");
		regionOvrPath[1] = GetFileKeyValue(lines, "Region1Overlay",
			regionPath[1].size() > 0 ? regionPath[1] + ovrStr : "");
		regionOvrPath[2] = GetFileKeyValue(lines, "Region2Overlay",
			regionPath[2].size() > 0 ? regionPath[2] + ovrStr : "");
		regionOvrPath[3] = GetFileKeyValue(lines, "Region3Overlay",
			regionPath[3].size() > 0 ? regionPath[3] + ovrStr : "");

		ParseCubeMapMissionIni(lines);
		s_allRegionsPath = allRegionsPath;
		for (int i = 0; i < MAX_MISSION_REGIONS; i++)
			s_regionPath[i] = regionPath[i];

		if (allRegionsPath.size() > 0)
			g_CubeMaps.bRenderAllRegions = LoadCubeMap(allRegionsPath,
				g_CubeMaps.allRegionsMipRes, &g_CubeMaps.allRegionsTexRes,
				&s_allRegionsCubeTexture, &g_CubeMaps.allRegionsSRV, &g_CubeMaps.allRegionsDiffuseMipLevel,
				g_CubeMaps.allRegionsSH, g_CubeMaps.allRegionsIllumBoost,
				&g_CubeMaps.allRegionsPrefTex, &g_CubeMaps.allRegionsPrefSRV,
				HDRCacheSettings{ g_CubeMaps.allRegionsHDRExposure, g_CubeMaps.allRegionsHDRSunThreshold },
				&g_CubeMaps.allRegionsHDR, &g_CubeMaps.allRegionsHDRInfo);

		if (allRegionsIllumPath.size() > 0)
			g_CubeMaps.bAllRegionsIllum = LoadCubeMap(allRegionsIllumPath,
				g_CubeMaps.allRegionsIllumMipRes, &g_CubeMaps.allRegionsIllumTexRes,
				&s_allRegionsIllumCubeTexture, &g_CubeMaps.allRegionsIllumSRV, &g_CubeMaps.allRegionsIllumDiffuseMipLevel,
				g_CubeMaps.allRegionsIllumSH, g_CubeMaps.allRegionsIllumBoost);

		float dummy1, dummy2;
		if (allRegionsOvrPath.size() > 0)
			g_CubeMaps.bAllRegionsOvr = LoadCubeMap(allRegionsOvrPath, 1024, &dummy1,
				&s_allRegionsOvrCubeTexture, &g_CubeMaps.allRegionsOvrSRV, &dummy2);

		for (int i = 0; i < MAX_MISSION_REGIONS; i++)
		{
			if (regionPath[i].size() > 0)
				g_CubeMaps.bRenderInThisRegion[i] = LoadCubeMap(regionPath[i],
					g_CubeMaps.regionMipRes[i], &(g_CubeMaps.regionTexRes[i]),
					&s_cubeTextures[i], &g_CubeMaps.regionSRV[i], &g_CubeMaps.regionDiffuseMipLevel[i],
					g_CubeMaps.regionSH[i], g_CubeMaps.regionIllumBoost[i],
					&g_CubeMaps.regionPrefTex[i], &g_CubeMaps.regionPrefSRV[i],
					HDRCacheSettings{ g_CubeMaps.regionHDRExposure[i], g_CubeMaps.regionHDRSunThreshold[i] },
					&g_CubeMaps.regionHDR[i], &g_CubeMaps.regionHDRInfo[i]);

			if (regionIllumPath[i].size() > 0)
				g_CubeMaps.bRenderIllumInThisRegion[i] = LoadCubeMap(regionIllumPath[i],
					g_CubeMaps.regionIllumMipRes[i], &(g_CubeMaps.regionIllumTexRes[i]),
					&s_cubeTexturesIllum[i], &g_CubeMaps.regionIllumSRV[i], &g_CubeMaps.regionIllumDiffuseMipLevel[i],
					g_CubeMaps.regionIllumSH[i], g_CubeMaps.regionIllumBoost[i]);

			if (regionIllumPath[i].size() > 0)
				g_CubeMaps.bRenderOvrInThisRegion[i] = LoadCubeMap(regionOvrPath[i], 1024, &dummy1,
					&s_cubeTexturesOvr[i], &g_CubeMaps.regionOvrSRV[i], &dummy2);
		}
	}
out:
	prevMissionIndex = *missionIndexLoaded;
}

HRESULT D3dOptCreateTextureColorLight(XwaD3DInfo* d3dInfo, OptNode* textureNode, int textureId, XwaTextureDescription* textureDescription, unsigned char* optTextureData, unsigned char* optTextureAlphaData, unsigned short* optPalette8, unsigned short* optPalette0)
{
	// code from the 32bpp hook
	const int XwaFlightBrightness = *(int*)0x006002C8;
	int brightnessLevel = (XwaFlightBrightness - 0x100) / 0x40;
	// The option can't change in flight: it's kept here, for the PBR exposure (GetPBRExposure()).
	// The slider goes from 0x100 (level 0) to 0x2C0 (level 7) in steps of 0x40.
	g_iXWABrightnessLevel = max(0, min(7, brightnessLevel));
	// XWA's brightness option darkens the textures (or, at its top levels, blends the 8-bit ones
	// towards white). The new PBR shading has its own exposure, so with
	// pbr_apply_xwa_brightness = 0 the textures keep their own colors: level 4 uses palette 8
	// (the 8-bit textures' colors) and level 8 leaves the 32-bit ones as they are.
	// The Tech Room keeps XWA's brightness: it has its own shading (XwaD3DTechRoomPixelShader,
	// TechRoomAmbient), made for the textures it gives, and pbr_exposure doesn't reach it.
	const bool bXWABrightness = g_bPBRApplyXWABrightness || !(g_SSAO_Type == SSO_PBR && g_bPBRShadingV2) ||
		InTechGlobe();
	const int paletteLevel = bXWABrightness ? brightnessLevel : 4;
	if (!bXWABrightness)
		brightnessLevel = 8;

	// We can piggy-back on this hook to load the cubemaps while the mission is loading.
	// This isn't a very elegant solution, but it should get the job done
	LoadMissionCubeMaps();
	// The same for the clouds: their settings, and their noise if the mission has clouds
	PrepareCloudsForMission();

	if (g_colorMapBuffer == nullptr)
		g_colorMapBuffer = new std::vector<unsigned char>();

	if (g_illumMapBuffer == nullptr)
		g_illumMapBuffer = new std::vector<unsigned char>();

	// The textures are created before this function returns, so free the buffers then if
	// they're big
	struct ReleaseLargeBuffersOnExit
	{
		~ReleaseLargeBuffersOnExit()
		{
			ReleaseLargeTextureBuffer(g_colorMapBuffer);
			ReleaseLargeTextureBuffer(g_illumMapBuffer);
		}
	} releaseLargeBuffersOnExit;

	int size = textureDescription->Width * textureDescription->Height;

	int bytesSize;

	if (size == textureDescription->TextureSize)
	{
		bytesSize = textureDescription->DataSize;
	}
	else
	{
		bytesSize = size;
	}

	int bpp = 0;

	if (bytesSize >= size && bytesSize < size * 2)
	{
		bpp = 8;
	}
	else if (bytesSize >= size * 4 && bytesSize < size * 8)
	{
		bpp = 32;
	}

	bool optHasAlpha = false;
	bool optHasIllum = false;

	if (bpp == 8)
	{
		if ((int)g_colorMapBuffer->capacity() < size * 8)
		{
			g_colorMapBuffer->reserve(size * 8);
		}

		if ((int)g_illumMapBuffer->capacity() < size * 8)
		{
			g_illumMapBuffer->reserve(size * 2);
		}

		bool hasAlpha = optTextureAlphaData != 0;
		bool hasIllum = false;

		unsigned char* illumBuffer = g_illumMapBuffer->data();
		unsigned char* colorBuffer = g_colorMapBuffer->data();

		for (int i = 0; i < bytesSize; i++)
		{
			int colorIndex = *(unsigned char*)(optTextureData + i);
			unsigned short color = optPalette0[4 * 256 + colorIndex];
			unsigned short color8 = optPalette0[8 * 256 + colorIndex];

			unsigned char r = (unsigned char)((color & 0xF800U) >> 11);
			unsigned char g = (unsigned char)((color & 0x7E0U) >> 5);
			unsigned char b = (unsigned char)(color & 0x1FU);

			if (r <= 8 && g <= 16 && b <= 8)
			{
				illumBuffer[i] = 0;
			}
			//else if (hasAlpha && *(unsigned char*)(optTextureAlphaData + i) != 255)
			//{
			//	illumBuffer[i] = 0;
			//}
			else if (color == color8)
			{
				hasIllum = true;
				illumBuffer[i] = 0x7f;
				//illumBuffer[i] = 0x3f;
			}
			else
			{
				illumBuffer[i] = 0;
			}
		}

		for (int i = 0; i < bytesSize; i++)
		{
			int paletteIndex = 4 + paletteLevel;

			int colorIndex = *(unsigned char*)(optTextureData + i);
			//unsigned short color = optPalette8[colorIndex];
			unsigned short color = optPalette0[256 * paletteIndex + colorIndex];
			unsigned char illum = illumBuffer[i];

			//unsigned int a = (optTextureAlphaData == 0 || illum != 0) ? (unsigned char)255 : *(unsigned char*)(optTextureAlphaData + i);
			unsigned int a = optTextureAlphaData == 0 ? (unsigned char)255 : *(unsigned char*)(optTextureAlphaData + i);
			unsigned int color32 = g_colorConvert.color16to32[color];

			*(unsigned int*)(colorBuffer + i * 4) = (a << 24) | color32;
		}

		optHasAlpha = hasAlpha;
		optHasIllum = hasIllum;
	}
	else if (bpp == 32)
	{
		if ((int)g_colorMapBuffer->capacity() < size * 8)
		{
			g_colorMapBuffer->reserve(size * 8);
		}

		if ((int)g_illumMapBuffer->capacity() < size * 2)
		{
			g_illumMapBuffer->reserve(size * 2);
		}

		unsigned char* illumBuffer = g_illumMapBuffer->data();
		unsigned char* colorBuffer = g_colorMapBuffer->data();

		bool hasAlpha = ((char*)textureDescription->Palettes)[2] != 0;
		bool hasIllum = ((char*)textureDescription->Palettes)[4] != 0;

		if (!hasIllum)
		{
			optTextureAlphaData = 0;
		}

		bytesSize /= 4;

		for (int i = 0; i < bytesSize; i++)
		{
			unsigned char illum = optTextureAlphaData == 0 ? (unsigned char)0 : *(unsigned char*)(optTextureAlphaData + i);

			//illum = min(illum, 0x3f);

			//if (*(unsigned char*)(optTextureData + i * 4 + 3) != 255)
			//{
			//	illum = 0;
			//}

			illumBuffer[i] = illum;

			unsigned int b = *(unsigned char*)(optTextureData + i * 4 + 0);
			unsigned int g = *(unsigned char*)(optTextureData + i * 4 + 1);
			unsigned int r = *(unsigned char*)(optTextureData + i * 4 + 2);
			//unsigned int a = illum != 0 ? (unsigned char)255 : *(unsigned char*)(optTextureData + i * 4 + 3);
			unsigned int a = *(unsigned char*)(optTextureData + i * 4 + 3);

			if (illum == 0)
			{
				b = (b * 128 * brightnessLevel / 8 + b * 128) / 256;
				g = (g * 128 * brightnessLevel / 8 + g * 128) / 256;
				r = (r * 128 * brightnessLevel / 8 + r * 128) / 256;
			}

			*(unsigned char*)(colorBuffer + i * 4 + 0) = b;
			*(unsigned char*)(colorBuffer + i * 4 + 1) = g;
			*(unsigned char*)(colorBuffer + i * 4 + 2) = r;
			*(unsigned char*)(colorBuffer + i * 4 + 3) = a;
		}

		optHasAlpha = hasAlpha;
		optHasIllum = hasIllum;
	}
	else
	{
		return E_FAIL;
	}

	HRESULT hr = S_OK;

	D3D11_TEXTURE2D_DESC textureDesc{};
	textureDesc.Width = textureDescription->Width;
	textureDesc.Height = textureDescription->Height;
	textureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	textureDesc.Usage = D3D11_USAGE_IMMUTABLE;
	textureDesc.CPUAccessFlags = 0;
	textureDesc.MiscFlags = 0;
	textureDesc.MipLevels = 1;
	textureDesc.ArraySize = 1;
	textureDesc.SampleDesc.Count = 1;
	textureDesc.SampleDesc.Quality = 0;
	textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	D3D11_SUBRESOURCE_DATA textureData{};
	textureData.pSysMem = g_colorMapBuffer->data();
	textureData.SysMemPitch = textureDesc.Width * 4;
	textureData.SysMemSlicePitch = 0;

	D3D11_SHADER_RESOURCE_VIEW_DESC textureViewDesc{};
	textureViewDesc.Format = textureDesc.Format;
	textureViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	textureViewDesc.Texture2D.MipLevels = textureDesc.MipLevels;
	textureViewDesc.Texture2D.MostDetailedMip = 0;

	ComPtr<ID3D11Texture2D> texture;

	const char* XwaIOFileName = (const char*)0x0080DA60;

	{
		XwaTextureData* xwaTextureData = new XwaTextureData();

		xwaTextureData->_name = std::string("opt,") + XwaIOFileName + "," + textureNode->Name + ",color";

		if (optHasAlpha)
		{
			xwaTextureData->_name += "-transparent";
		}

		xwaTextureData->_name += ",0";

		xwaTextureData->_width = textureDescription->Width;
		xwaTextureData->_height = textureDescription->Height;
		xwaTextureData->_deviceResources = g_deviceResources;

		if (SUCCEEDED(hr))
		{
			hr = g_deviceResources->_d3dDevice->CreateTexture2D(&textureDesc, &textureData, &texture);
		}

		if (SUCCEEDED(hr))
		{
			hr = g_deviceResources->_d3dDevice->CreateShaderResourceView(texture, &textureViewDesc, &xwaTextureData->_textureView);
		}

		if (SUCCEEDED(hr))
		{
			d3dInfo->ColorMap[0] = (XwaTextureSurface*)xwaTextureData;
		}

		if (FAILED(hr))
		{
			xwaTextureData->_textureView.Release();
			delete xwaTextureData;
		}

		if (SUCCEEDED(hr))
		{
			xwaTextureData->TagTexture();
		}
	}

	if (optHasIllum)
	{
		unsigned char* illumBuffer = g_illumMapBuffer->data();
		unsigned char* colorBuffer = g_colorMapBuffer->data();

		for (int i = 0; i < bytesSize; i++)
		{
			unsigned char illum = illumBuffer[i];

			*(unsigned char*)(colorBuffer + i * 4 + 3) = illum;
		}

		XwaTextureData* xwaTextureData = new XwaTextureData();

		xwaTextureData->_name = std::string("opt,") + XwaIOFileName + "," + textureNode->Name + ",light";
		xwaTextureData->_name += ",0";

		xwaTextureData->_width = textureDescription->Width;
		xwaTextureData->_height = textureDescription->Height;
		xwaTextureData->_deviceResources = g_deviceResources;

		if (SUCCEEDED(hr))
		{
			hr = g_deviceResources->_d3dDevice->CreateTexture2D(&textureDesc, &textureData, &texture);
		}

		if (SUCCEEDED(hr))
		{
			hr = g_deviceResources->_d3dDevice->CreateShaderResourceView(texture, &textureViewDesc, &xwaTextureData->_textureView);
		}

		if (SUCCEEDED(hr))
		{
			d3dInfo->LightMap[0] = (XwaTextureSurface*)xwaTextureData;
		}

		if (FAILED(hr))
		{
			xwaTextureData->_textureView.Release();
			delete xwaTextureData;
		}

		if (SUCCEEDED(hr))
		{
			xwaTextureData->TagTexture();
		}
	}

	d3dInfo->AlphaMask = optHasAlpha;

	return hr;
}

XwaD3DInfo* D3dOptCreateTexture(OptNode* textureNode, int textureId, XwaTextureDescription* textureDescription, unsigned char* optTextureData, unsigned char* optTextureAlphaData, unsigned short* optPalette8, unsigned short* optPalette0)
{
	XwaD3DInfo* d3dInfo = GetD3dInfosArrayFirstEmpty();

	if (d3dInfo == nullptr)
	{
		return nullptr;
	}

	d3dInfo->MipMapsCount = -1;

	HRESULT hr;

	memcpy(&d3dInfo->TextureDescription, textureDescription, sizeof(XwaTextureDescription));
	D3dOptSetSceneTextureTag(d3dInfo, textureNode);

	hr = D3dOptCreateTextureColorLight(d3dInfo, textureNode, textureId, textureDescription, optTextureData, optTextureAlphaData, optPalette8, optPalette0);

	return d3dInfo;
}

XwaD3DInfo* D3dOptCreateD3DfromTexture(OptNode* textureNode, int A8, XwaTextureDescription* AC, unsigned char* A10, unsigned char* A14, unsigned short* A18, unsigned short* A1C)
{
	const auto XwaCreateD3DfromTexture = (XwaD3DInfo * (*)(const char*, int, XwaTextureDescription*, unsigned char*, unsigned char*, unsigned short*, unsigned short*))0x004418A0;

	XwaD3DInfo* d3dInfo;

	d3dInfo = D3dOptCreateTexture(textureNode, A8, AC, A10, A14, A18, A1C);
	//d3dInfo = XwaCreateD3DfromTexture(textureNode->Name, A8, AC, A10, A14, A18, A1C);

	return d3dInfo;
}

HGLOBAL WINAPI DatGlobalAllocHook(UINT uFlags, SIZE_T dwBytes)
{
	HGLOBAL ptr = GlobalAlloc(uFlags, dwBytes);
	return ptr;
}

HGLOBAL WINAPI DatGlobalReAllocHook(HGLOBAL hMem, SIZE_T dwBytes, UINT uFlags)
{
	//return GlobalReAlloc(hMem, dwBytes, uFlags);
	return hMem;
}

#ifdef DISABLED
//***************************************************************
// VertexMap implementation
//***************************************************************
VertexMap::~VertexMap()
{
	_map.clear();
}

// Returns false if Vertex isn't in the map. Otherwise returns
// true and Normal is also populated
bool VertexMap::find(const Vertex3 &Vertex, Vertex3 &Normal)
{
	Vertex3 V = Vertex;
	_adjustPrecision(V);
	std::string hash = hash_value(V);
	auto it = _map.find(hash);
	if (it == _map.end())
		return false;
	Normal = _map[hash];
	return true;
}

void VertexMap::_adjustPrecision(Vertex3 &Vertex)
{
	constexpr float precision = 1000.0f;
	float X = Vertex.x * precision;
	float Y = Vertex.y * precision;
	float Z = Vertex.z * precision;
	X = (float)floor(X);
	Y = (float)floor(Y);
	Z = (float)floor(Z);
	Vertex.x = X / precision;
	Vertex.y = Y / precision;
	Vertex.z = Z / precision;
}

void VertexMap::insert(const Vertex3 &Vertex, const Vertex3 &Normal)
{
	Vertex3 V, temp;
	V = Vertex;
	_adjustPrecision(V);
	if (find(V, temp))
		return;

	_map[hash_value(V)] = Normal;
}

void VertexMap::insert_or_add(const Vertex3 &Vertex, const Vertex3 &Normal)
{
	bool alreadyInMap;
	insert_or_add(Vertex, Normal, alreadyInMap);
}

void VertexMap::insert_or_add(const Vertex3 &Vertex, const Vertex3 &Normal, bool &alreadyInMap)
{
	Vertex3 V, temp;
	V = Vertex;
	_adjustPrecision(V);
	if (find(V, temp)) {
		temp.x += Normal.x;
		temp.y += Normal.y;
		temp.z += Normal.z;
		_map[hash_value(V)] = temp;
		alreadyInMap = true;
		return;
	}

	_map[hash_value(V)] = Normal;
	alreadyInMap = false;
}

void VertexMap::set(const Vertex3 &Vertex, const Vertex3 &Normal)
{
	Vertex3 V, temp;
	V = Vertex;
	_adjustPrecision(V);
	_map[hash_value(V)] = Normal;
}
#endif
