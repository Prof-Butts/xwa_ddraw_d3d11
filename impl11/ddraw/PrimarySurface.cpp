// Copyright (c) 2014 Jérémy Ansel
// Licensed under the MIT license. See LICENSE.txt
// Extended for VR by Leo Reyes (c) 2019
#include "common.h"
#include "FrameProfiler.h"
#include <ScreenGrab.h>
#include <wincodec.h>

#include "hook_config.h"
#include "DeviceResources.h"
#include "PrimarySurface.h"
#include "BackbufferSurface.h"
#include "FrontbufferSurface.h"
#include "FreePIE.h"
#include "Matrices.h"
#include "Direct3DTexture.h"
#include "XwaTextureData.h"
#include "XWAFramework.h"
#include "XwaDrawTextHook.h"
#include "XwaDrawRadarHook.h"
#include "XwaDrawBracketHook.h"
#include "XwaConcourseHook.h"
#include "PrimaryDC.h"
#include "xwa_structures.h"
#include "effects.h"
#include "globals.h"
#include "commonVR.h"
#include "VRConfig.h"
#include "SharedMem.h"
#include "D3dRenderer.h"
#include "EffectsRenderer.h"
#include "LBVH.h"
#include "GPUTimer.h"
#include "GIMotion.h"
#include "Clouds.h"
#include <algorithm>
#include <DirectXPackedVector.h>

extern D3dRenderer* g_current_renderer;
extern LBVH* g_ACTLASTree;

extern float g_f0x08C1600, g_f0x0686ACC;
extern float g_f0x080ACF8, g_f0x07B33C0, g_f0x064D1AC;

// Set to true when rendering the default starfield during Flip()
bool g_bUseExternalCameraState = false;

// Text Rendering
TimedMessage g_TimedMessages[MAX_TIMED_MESSAGES];
float g_screenFontHeights[3];
float g_inGameFontHeights[3];
bool g_bRecomputeFontHeights = true;
// Used for the Enhanced HUD in VR mode to store the scale of the text:
static float s_textScaleX = 1.0f;
static float s_textScaleY = 1.0f;

CraftInstanceHardpoint GetHardpoint(CraftInstance* craftInstance, int index);
void ZToDepthRHW(float Z, float *sz, float *rhw);
void GetCraftViewMatrix(Matrix4 *result);
void GetGunnerTurretViewMatrixSpeedEffect(Matrix4 * result, bool applyHeadingInGunnerTurret=true);
void DisplayBox(char *name, Box box);
Vector3 project(Vector3 pos3D, Matrix4 viewMatrix, Matrix4 projEyeMatrix /*, float *sx, float *sy */);
inline void backProject(float sx, float sy, float rhw, Vector3 *P);
void backProjectMetric(float sx, float sy, float rhw, Vector3 *P);

// These are the actual functions for (back)-projection currently used as of Feb 2024:
float4 TransformProjection(float3 input);
float4 TransformProjectionScreen(float3 input);
float3 InverseTransformProjectionScreen(float4 input);

Vector3 projectMetric(Vector3 pos3D, Matrix4 viewMatrix, Matrix4 projEyeMatrix, bool bForceNonVR);
inline Vector3 projectToInGameCoords(Vector3 pos3D, Matrix4 viewMatrix, Matrix4 projEyeMatrix);
Vector3 projectToInGameOrPostProcCoordsMetric(Vector3 pos3D, Matrix4 viewMatrix, Matrix4 projEyeMatrix, bool bForceNonVR = false);
//void ComputeBaryCoords(const Vector3& v0, const Vector3& v1, const Vector3& v2, const Vector3& P,
//	float& u, float& v);
bool rayTriangleIntersect(
	const Vector3 &orig, const Vector3 &dir,
	const Vector3 &v0, const Vector3 &v1, const Vector3 &v2,
	float &t, Vector3 &P, float &u, float &v, float margin);
float ClosestPointOnTriangle(
	const Vector3& orig, const Vector3& v0, const Vector3& v1, const Vector3& v2,
	Vector3& P, float& u, float& v, float margin);
void ResetXWALightInfo();
void DumpHyperspaceVertexBuffer(float width, float height);
Matrix4 XwaTransformToMatrix4(const XwaTransform& M);
float4 TransformProjection(float3 input);
float4 TransformProjectionScreen(float3 input);
void EmulMouseWithVRControllers();

int MakeKeyFromGroupIdImageId(int groupId, int imageId);

bool GetCurrentTargetStats(int* shields, int* hull, int* system, std::string& cargo, std::string &name);

void ResetObjectIndexMap();

void SetPresentCounter(int val, int bResetReticle) {
	g_iPresentCounter = val;
	if (g_pSharedDataCockpitLook != nullptr && g_SharedMemCockpitLook.IsDataReady() && bResetReticle) {
		g_pSharedDataCockpitLook->bIsReticleSetup = 0;
	}
}

// S0x0000001
// L00439B30
void XwaVector3Transform(XwaVector3* A4, const XwaMatrix3x3* A8)
{
	float A4_00 = A8->_31 * A4->z + A8->_21 * A4->y + A8->_11 * A4->x;
	float A4_04 = A8->_32 * A4->z + A8->_22 * A4->y + A8->_12 * A4->x;
	float A4_08 = A8->_33 * A4->z + A8->_23 * A4->y + A8->_13 * A4->x;

	A4->x = A4_00;
	A4->y = A4_04;
	A4->z = A4_08;
}

/*
void DumpXwaTransform(char *name, XwaTransform *t) {
	log_debug("[DBG] ********************");
	log_debug("[DBG] %s", name);
	log_debug("[DBG] Rotation:");
	log_debug("[DBG] %0.3f, %0.3f, %0.3f", t->Rotation._11, t->Rotation._12, t->Rotation._13);
	log_debug("[DBG] %0.3f, %0.3f, %0.3f", t->Rotation._21, t->Rotation._22, t->Rotation._23);
	log_debug("[DBG] %0.3f, %0.3f, %0.3f", t->Rotation._31, t->Rotation._32, t->Rotation._33);
	log_debug("[DBG] Translation:");
	log_debug("[DBG] %0.3f, %0.3f, %0.3f", t->Position.x, t->Position.y, t->Position.z);
	log_debug("[DBG] ********************");
}
*/

/*
void DumpGlobalLights()
{
	std::ostringstream str;

	int s_XwaCurrentSceneCompData = *(int*)0x009B6D02;
	int s_XwaSceneCompDatasOffset = *(int*)0x009B6CF8;

	XwaTransform* ViewTransform = (XwaTransform*)(s_XwaSceneCompDatasOffset + s_XwaCurrentSceneCompData * 284 + 0x0008);
	XwaTransform* WorldTransform = (XwaTransform*)(s_XwaSceneCompDatasOffset + s_XwaCurrentSceneCompData * 284 + 0x0038);

	//DumpXwaTransform("ViewTransform", ViewTransform);
	//DumpXwaTransform("WorldTransform", WorldTransform);

	for (int i = 0; i < *s_XwaGlobalLightsCount; i++)
	//int i = 0;
	{
		log_debug("[DBG] ***************************");
		//str << std::endl;
		//log_debug("[DBG] light[%d], pos: (%0.3f, %0.3f, %0.3f)",
		//	i, s_XwaGlobalLights[i].PositionX, s_XwaGlobalLights[i].PositionY, s_XwaGlobalLights[i].PositionZ);
		log_debug("[DBG] light[%d], dir: [%0.3f, %0.3f, %0.3f]",
			i, s_XwaGlobalLights[i].DirectionX, s_XwaGlobalLights[i].DirectionY, s_XwaGlobalLights[i].DirectionZ);

		XwaVector3 viewDir = { s_XwaGlobalLights[i].DirectionX, s_XwaGlobalLights[i].DirectionY, s_XwaGlobalLights[i].DirectionZ };
		XwaVector3Transform(&viewDir, &ViewTransform->Rotation);
		log_debug("[DBG] light[%d], viewDir: [%0.3f, %0.3f, %0.3f]", i, viewDir.x,  viewDir.y, viewDir.z);

		XwaVector3 worldDir = { s_XwaGlobalLights[i].DirectionX, s_XwaGlobalLights[i].DirectionY, s_XwaGlobalLights[i].DirectionZ };
		XwaVector3Transform(&worldDir, &WorldTransform->Rotation);
		log_debug("[DBG] light[%d], worldDir: [%0.3f, %0.3f, %0.3f]", i, worldDir.x, worldDir.y, worldDir.z);

		XwaVector3 worlViewDir = { s_XwaGlobalLights[i].DirectionX, s_XwaGlobalLights[i].DirectionY, s_XwaGlobalLights[i].DirectionZ };
		XwaVector3Transform(&worlViewDir, &WorldTransform->Rotation);
		XwaVector3Transform(&worlViewDir, &ViewTransform->Rotation);
		log_debug("[DBG] light[%d], worldViewDir: [%0.3f, %0.3f, %0.3f]", 
			i, worlViewDir.x, worlViewDir.y, worlViewDir.z);
		log_debug("[DBG] ***************************");
	}

	//LogText(str.str());
}
*/

inline float3 lerp(float3 A, float3 B, float s) {
	float3 R;
	R.x = A.x + s * (B.x - A.x);
	R.y = A.y + s * (B.y - A.y);
	R.z = A.z + s * (B.z - A.z);
	return R;
}

inline bool IsOverlapping(
	float xmin1, float ymin1, float xmax1, float ymax1, // First box
	float xmin2, float ymin2, float xmax2, float ymax2) // Second box
{
	return (xmax1 >= xmin2 && xmax2 >= xmin1) &&
	       (ymax1 >= ymin2 && ymax2 >= ymin1);
}

/*
void ShowXWAMatrix(const XwaTransform &m) {
	log_debug("[DBG] -----------------------------");
	log_debug("[DBG] %0.4f, %0.4f, %0.4f, %0.4f", m.Rotation._11, m.Rotation._12, m.Rotation._13, m.Position.x);
	log_debug("[DBG] %0.4f, %0.4f, %0.4f, %0.4f", m.Rotation._21, m.Rotation._22, m.Rotation._23, m.Position.y);
	log_debug("[DBG] %0.4f, %0.4f, %0.4f, %0.4f", m.Rotation._31, m.Rotation._32, m.Rotation._33, m.Position.z);
	log_debug("[DBG] -----------------------------");
}

void ShowXWAVector(char *msg, const XwaVector3 &v) {
	log_debug("[DBG] %s [%0.4f, %0.4f, %0.4f]", msg, v.x, v.y, v.z);
}
*/

/*
void ComputeRotationMatrixFromXWAView(Vector4 *light, int num_lights) {
	Vector4 tmpL[2], T, B, N;
	// Compute the full rotation
	float yaw   = PlayerDataTable[*g_playerIndex].yaw   / 65536.0f * 360.0f;
	float pitch = PlayerDataTable[*g_playerIndex].pitch / 65536.0f * 360.0f;
	float roll  = PlayerDataTable[*g_playerIndex].roll  / 65536.0f * 360.0f;

	// To test how (x,y,z) is aligned with either the Y+ or Z+ axis, just multiply rotMatrixPitch * rotMatrixYaw * (x,y,z)
	Matrix4 rotMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
	rotMatrixFull.identity();
	rotMatrixYaw.identity();   rotMatrixYaw.rotateY(-yaw);
	rotMatrixPitch.identity(); rotMatrixPitch.rotateX(-pitch);
	rotMatrixRoll.identity();  rotMatrixRoll.rotateY(-roll); // Z or Y?

	// rotMatrixYaw aligns the orientation with the y-z plane (x --> 0)
	// rotMatrixPitch * rotMatrixYaw aligns the orientation with y+ (x --> 0 && z --> 0)
	// so the remaining rotation must be around the y axis (?)
	// DEBUG, x = z, y = x, z = y;
	// The yaw is indeed the y-axis rotation, it goes from -180 to 0 to 180.
	// When pitch == 90, the craft is actually seeing the horizon
	// When pitch == 0, the craft is looking towards the sun
	// When entering hyperspace, yaw,pitch,raw = (0,90,0), so that's probably the "home" orientation: level and looking forward
	// New approach: let's build a TBN system here to avoid the gimbal lock problem
	float cosTheta, cosPhi, sinTheta, sinPhi;
	cosTheta = cos(yaw * DEG2RAD), sinTheta = sin(yaw * DEG2RAD);
	cosPhi = cos(pitch * DEG2RAD), sinPhi = sin(pitch * DEG2RAD);
	N.z = cosTheta * sinPhi;
	N.x = sinTheta * sinPhi;
	N.y = cosPhi;
	N.w = 0;

	// This transform chain will always transform (x,y,z) into (0, 1, 0):
	// To make an orthonormal basis, we need x+ and z+
	N = rotMatrixPitch * rotMatrixYaw * N;
	B.x = 0; B.y = 0; B.z = 1; B.w = 0;
	T.x = 1; T.y = 0; T.z = 0; T.w = 0;
	// In this space we now need to rotate B and T around the Y axis by "roll" degrees
	B = rotMatrixRoll * B;
	T = rotMatrixRoll * T;
	// Our new basis is T,B,N; but we need to invert the yaw/pitch rotation we applied
	rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	rotMatrixFull.invert();
	T = rotMatrixFull * T;
	B = rotMatrixFull * B;
	N = rotMatrixFull * N;
	// Our TBN basis is now in absolute coordinates
	rotMatrixFull.identity();
	rotMatrixFull.set(
		T.x, B.x, N.x, 0,
		T.y, B.y, N.y, 0,
		T.z, B.z, N.z, 0,
		0, 0, 0, 1
	);
	// We further rotate the light vectors by 180 degrees so that Y+ points up:
	Matrix4 rot;
	rot.rotateX(180.0f);
	rotMatrixFull = rotMatrixFull * rot;

	for (int i = 0; i < num_lights; i++)
		tmpL[i] = rotMatrixFull * g_LightVector[i];

	// tmpL is now the light's direction in view space. We need to further transform this
	// to compensate for camera rotation

	// TODO: Switch between cockpit and external cameras -- apply the external camera rotation
	float viewYaw, viewPitch;
	if (PlayerDataTable[*g_playerIndex].Camera.ExternalCamera) {
		viewYaw   = PlayerDataTable[*g_playerIndex].Camera.Yaw   / 65536.0f * 360.0f;
		viewPitch = PlayerDataTable[*g_playerIndex].Camera.Pitch / 65536.0f * 360.0f;
	}
	else {
		viewYaw   = PlayerDataTable[*g_playerIndex].cockpitCameraYaw   / 65536.0f * 360.0f;
		viewPitch = PlayerDataTable[*g_playerIndex].cockpitCameraPitch / 65536.0f * 360.0f;
	}
	Matrix4 viewMatrixYaw, viewMatrixPitch, viewMatrixFull;
	viewMatrixYaw.identity();
	viewMatrixPitch.identity();
	viewMatrixYaw.rotateY(g_fViewYawSign   * viewYaw);
	viewMatrixYaw.rotateX(g_fViewPitchSign * viewPitch);
	viewMatrixFull = viewMatrixPitch * viewMatrixYaw;
	for (int i = 0; i < num_lights; i++)
		light[i] = viewMatrixFull * tmpL[i];

	//log_debug("[DBG] [AO] ypr: (%0.3f, %0.3f, %0.3f); sph: [%0.3f, %0.3f, %0.3f], pos: [%0.3f, %0.3f, %0.3f]",
	//	yaw, pitch, roll, x, y, z, tmp.x, tmp.y, tmp.z);
	//log_debug("[DBG] [AO] ypr: (%0.3f, %0.3f, %0.3f); T: [%0.3f, %0.3f, %0.3f], B: [%0.3f, %0.3f, %0.3f], N: [%0.3f, %0.3f, %0.3f]",
	//	yaw, pitch, roll, T.x, T.y, T.z, B.x, B.y, B.z, N.x, N.y, N.z);
	//log_debug("[DBG] [AO] ypr: (%0.3f, %0.3f, %0.3f); light: [%0.3f, %0.3f, %0.3f]",
	//	yaw, pitch, roll, light->x, light->y, light->z);
	//log_debug("[DBG] [AO] ypr: (%0.3f, %0.3f, %0.3f); camYP: (%0.3f, %0.3f), light: [%0.3f, %0.3f, %0.3f]",
	//	yaw, pitch, roll, viewYaw, viewPitch, light->x, light->y, light->z);
	// DEBUG

	//log_debug("[DBG] [AO] ypr: (%0.3f, %0.3f, %0.3f), L: [%0.3f, %0.3f, %0.3f]",
	//	yaw, pitch, roll, light->x, light->y, light->z);

	//log_debug("[DBG] [AO] ypr: (%0.3f, %0.3f, %0.3f); light: [%0.3f, %0.3f, %0.3f]",
	//	yaw, pitch, roll, tmplight.x, tmplight.y, tmplight.z);

	//log_debug("[DBG] [AO] XwaGlobalLightsCount: %d", *XwaGlobalLightsCount);
}
*/

bool RenderCubeMapInThisRegion(int* region_out)
{
	// V0x008C1CD8
	//int s_XwaCurrentRegion;
	/*
	* The max number of regions in a mission is 4. But in the game engine there is
	* an extra region for the hangar. So when creating a mission you can have up to
	* 4 regions. In the game engine there are up to 5 regions. The hangar region is
	* the one after the last mission region. So if there are 4 regions in a mission
	* then the region index of the hangar is 4. If there are 2 regions in a mission
	* then the region index of the hangar is 2.
	*/
	// I'm going to ignore the comment above (by Jeremy) and make the hangar region 0
	// otherwise, accessing the currentRegion field from PlayerDataTable does return
	// the region-after-the-last-region-in-this-mission index, which can be complicated.
	if (g_playerInHangar != nullptr && *g_playerInHangar)
		*region_out = 0;
	else
		*region_out = PlayerDataTable[*g_playerIndex].currentRegion;
	const bool validRegion = (*region_out >= 0 && *region_out < MAX_MISSION_REGIONS);
	return (validRegion && g_CubeMaps.bRenderInThisRegion[*region_out]);
}

/// <summary>
/// Returns 0xFFFF when no cubemaps are enabled in the current region (including AllRegions).
/// Returns -1 if AllRegions has a cubemap enabled
/// Returns 0..MAX_MISSION_REGIONS - 1 if the current region has a cubemap.
/// This is useful to tell when a new cubemap has been activated after jumping between regions
/// or a mission is (re)loaded.
/// </summary>
/// <returns></returns>
int GetCurrentCubeMapRegion()
{
	int region = -1;
	bool regionEnabled = RenderCubeMapInThisRegion(&region);
	return  regionEnabled ? region : -1;
}

bool RenderIllumCubeMapInThisRegion()
{
	int region = 0;
	// V0x008C1CD8
	//int s_XwaCurrentRegion;
	/*
	* The max number of regions in a mission is 4. But in the game engine there is
	* an extra region for the hangar. So when creating a mission you can have up to
	* 4 regions. In the game engine there are up to 5 regions. The hangar region is
	* the one after the last mission region. So if there are 4 regions in a mission
	* then the region index of the hangar is 4. If there are 2 regions in a mission
	* then the region index of the hangar is 2.
	*/
	// I'm going to ignore the comment above (by Jeremy) and make the hangar region 0
	// otherwise, accessing the currentRegion field from PlayerDataTable does return
	// the region-after-the-last-region-in-this-mission index, which can be complicated.
	if (g_playerInHangar != nullptr && *g_playerInHangar)
		region = 0;
	else
		region = PlayerDataTable[*g_playerIndex].currentRegion;
	const bool validRegion = (region >= 0 && region < MAX_MISSION_REGIONS);
	return (validRegion && g_CubeMaps.bRenderIllumInThisRegion[region]);
}

bool RenderOverlayCubeMapInThisRegion()
{
	int region = 0;
	if (g_playerInHangar != nullptr && *g_playerInHangar)
		region = 0;
	else
		region = PlayerDataTable[*g_playerIndex].currentRegion;
	const bool validRegion = (region >= 0 && region < MAX_MISSION_REGIONS);
	return (validRegion && g_CubeMaps.bRenderOvrInThisRegion[region]);
}

void GetFakeYawPitchRollFromKeyboard(float *yaw, float *pitch, float *roll) {
	static float fake_yaw = 0.0f, fake_pitch = 0.0f, fake_roll = 0.0f;
	bool LeftKey = (GetAsyncKeyState(VK_LEFT) & 0x8000) == 0x8000;
	bool RightKey = (GetAsyncKeyState(VK_RIGHT) & 0x8000) == 0x8000;
	bool UpKey = (GetAsyncKeyState(VK_UP) & 0x8000) == 0x8000;
	bool DownKey = (GetAsyncKeyState(VK_DOWN) & 0x8000) == 0x8000;

	if (LeftKey)
		fake_yaw -= 1.0f;
	if (RightKey)
		fake_yaw += 1.0f;

	if (UpKey)
		fake_pitch += 1.0f;
	if (DownKey)
		fake_pitch -= 1.0f;

	*yaw = fake_yaw;
	*pitch = fake_pitch;
	*roll = fake_roll;
}

/*
 * Returns the current yaw, pitch in PlayerDataTable in degrees
 */
void GetFakeYawPitchRollFromMouseLook(float *yaw, float *pitch, float *roll) {
	*yaw   = -(float)PlayerDataTable[*g_playerIndex].MousePositionX / 65536.0f * 360.0f;
	*pitch =  (float)PlayerDataTable[*g_playerIndex].MousePositionY / 65536.0f * 360.0f;
	*roll  =  0.0f;
}

struct MainVertex
{
	float pos[2];
	float tex[2];
	MainVertex() {}
	MainVertex(float x, float y, float tx, float ty) {
		pos[0] = x; pos[1] = y;
		tex[0] = tx; tex[1] = ty;
	}
};

extern XwaBracket g_curTargetBracket;
extern XwaBracket g_curSubcomponentBracket;

inline void ResetGlobalBrackets()
{
	g_curTargetBracket = { 0 };
	g_curSubcomponentBracket = { 0 };
	g_curTargetBracket.positionX = g_curTargetBracket.positionY = -1;
	g_curSubcomponentBracket.positionX = g_curSubcomponentBracket.positionY = -1;
}

/// <summary>
/// Display a number of lines with centered justification.
/// (x0, y0) is the upper-left corner for the text in in-game coords.
/// Set alignment to 1.0f to align left.
/// Set alignment to 0.5f to align center.
/// Set alignment to 0.0f to align right.
/// Returns the smallest box that contains the text in in-game coords.
/// </summary>
Box DisplayCenteredLines(
	int x0, int y0, uint32_t color,
	float alignment,
	int dispX, int dispY,
	int numLines, char** rows, int FontIdx)
{
	Box box = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
	const int ySize = (FontIdx == FONT_LARGE_IDX) ? 20 : 18;
	int widths[5], maxWidth = 0;
	int maxNumLines = min(5, numLines);
	// Compute the max width of all the rows
	for (int i = 0; i < maxNumLines; i++)
	{
		widths[i] = ComputeMsgWidth(rows[i], FontIdx);
		maxWidth = max(widths[i], maxWidth);
	}

	int y = y0 + dispY;
	box.x0 = s_textScaleX * (float)(x0 - (int)(alignment * maxWidth));
	box.x1 = s_textScaleX * (float)(x0 + (int)(alignment * maxWidth));
	box.y0 = s_textScaleY * (float)y;
	box.y1 = s_textScaleY * (float)(y + maxNumLines * ySize);
	for (int i = 0; i < maxNumLines; i++)
	{
		int x = x0 - (int)(alignment * maxWidth);
		x += (maxWidth - widths[i]) / 2;
		x += dispX;
		DisplayText(rows[i], FontIdx, x, y, color);
		y += ySize;
	}

	return box;
}

void PrimarySurface::RenderEnhancedHUDText()
{
	if (g_bMapMode || *g_playerInHangar)
		return;

	auto &resources = this->_deviceResources;
	auto &context = resources->_d3dDeviceContext;
	auto &device = resources->_d3dDevice;
	constexpr int SIZE = 128;
	char rows[3][SIZE];
	char* dRows[3] = { rows[0], rows[1], rows[2] };
	const int fontIdx = g_EnhancedHUDData.fontIdx;
	// In VR, the text displayed must be scaled or letters will encroach on each
	// other for certain resolutions (see RenderText() when _renderTextAbsCoords is
	// set). Accordingly, the scale must also be applied to the display coordinates
	// so that text remains centered:
	const int vrCenterX = (int)((float)(VR_ENHANCED_HUD_BUFFER_SIZE / 2) / s_textScaleX);

	// Render text on the target bracket
	{
		const auto& xwaBracket = g_curTargetBracket;
		// textX and textY are in in-game coordinates (eg. 1920x1080)
		const int centerX = xwaBracket.positionX + xwaBracket.width / 2;
		const int centerY = xwaBracket.positionY + xwaBracket.height / 2;
		// Do not let the text be rendered in a square lower than 50 px:
		constexpr int MIN_SQR_SIZE_PX = 50;
		const int W = max(MIN_SQR_SIZE_PX, xwaBracket.width);
		const int H = max(MIN_SQR_SIZE_PX, xwaBracket.height);
		const int x0 = xwaBracket.width  >= W ? xwaBracket.positionX : centerX - W / 2;
		const int y0 = xwaBracket.height >= H ? xwaBracket.positionY : centerY - H / 2;

		// Do not display anything when the text is outside the screen:
		if (xwaBracket.isCurrentTarget &&
			centerX >= 0 && centerX <= (int)g_fCurInGameWidth &&
			centerY >= 0 && centerY <= (int)g_fCurInGameHeight)
		{
			// Top-center
			int numLines = 0;
			if (g_EnhancedHUDData.sName.size() > 0)
				sprintf_s(rows[numLines++], SIZE, "%s", g_EnhancedHUDData.sName.c_str());
			if (g_EnhancedHUDData.sCargo.size() > 0)
				sprintf_s(rows[numLines++], SIZE, "%s", g_EnhancedHUDData.sCargo.c_str());
			if (g_EnhancedHUDData.tgtDist > -1.0f)
				sprintf_s(rows[numLines++], SIZE, "%0.2f km", g_EnhancedHUDData.tgtDist);
			int yPos = 18 + numLines * 15;
			if (!g_bUseSteamVR)
				g_EnhancedHUDData.bgTextBox = DisplayCenteredLines(centerX, y0, g_EnhancedHUDData.nameColor, 0.5f, 0, -yPos, numLines, dRows, fontIdx);
			else
			{
				g_EnhancedHUDData.bgTextBox = DisplayCenteredLines(vrCenterX, 0, g_EnhancedHUDData.nameColor, 0.5f, 0, 0, numLines, dRows, fontIdx);
				g_EnhancedHUDData.bgTextBoxNumLines = numLines;
			}
			g_EnhancedHUDData.bgTextBoxComputed = true;
		}
	}

	// Render text on the sub-component bracket
	if (g_EnhancedHUDData.sSubCmp.size() > 0)
	{
		const auto& xwaBracket = g_curSubcomponentBracket;
		// textX and textY are in in-game coordinates (eg. 1920x1080)
		const int textX = xwaBracket.positionX + xwaBracket.width / 2;
		const int textY = xwaBracket.positionY + xwaBracket.height / 2;
		constexpr int vrStartY = 60 + 4; // ySize * 3 + small-offset (max num lines for the text, plus largest y-size for a font)

		// Do not display anything when the text is outside the screen:
		if (xwaBracket.subComponentIdx > -1 &&
			textX >= 0 && textX <= (int)g_fCurInGameWidth &&
			textY >= 0 && textY <= (int)g_fCurInGameHeight)
		{
			sprintf_s(rows[0], 128, "%s", g_EnhancedHUDData.sSubCmp.c_str());
			if (!g_bUseSteamVR)
				DisplayCenteredLines(textX, xwaBracket.positionY + xwaBracket.height, g_EnhancedHUDData.subCmpColor,
					0.5f, 0,10, 1, dRows, fontIdx);
			else
			{
				g_EnhancedHUDData.subCmpBox = DisplayCenteredLines(vrCenterX, vrStartY, g_EnhancedHUDData.subCmpColor,
					0.5f, 0,0, 1, dRows, fontIdx);
				g_EnhancedHUDData.subCmpBoxComputed = true;
			}
		}
	}
}

// void capture()
//#ifdef DBR_VR
void PrimarySurface::capture(int time_delay, ComPtr<ID3D11Texture2D> buffer, const wchar_t *filename)
{
	bool bDoCapture = false;
	HRESULT hr = D3D_OK;

	hr = DirectX::SaveWICTextureToFile(this->_deviceResources->_d3dDeviceContext.Get(),
		buffer.Get(), GUID_ContainerFormatJpeg, filename);

	if (SUCCEEDED(hr))
		log_debug("[DBG] CAPTURED (1)!");
	else
		log_debug("[DBG] NOT captured, hr: %d", hr);
}

static bool g_PrimarySurfaceInitialized = false;

PrimarySurface::PrimarySurface(DeviceResources* deviceResources, bool hasBackbufferAttached)
{
	this->_refCount = 1;
	this->_deviceResources = deviceResources;

	this->_hasBackbufferAttached = hasBackbufferAttached;

	if (this->_hasBackbufferAttached)
	{
		*this->_backbufferSurface.GetAddressOf() = new BackbufferSurface(this->_deviceResources);
		this->_deviceResources->_backbufferSurface = this->_backbufferSurface;
	}

	this->_flipFrames = 0;

	g_PrimarySurfaceInitialized = true;
	InitHeadingMatrix();
}

PrimarySurface::~PrimarySurface()
{
	if (this->_hasBackbufferAttached)
	{
		for (ULONG ref = this->_backbufferSurface->AddRef(); ref > 1; ref--)
		{
			this->_backbufferSurface->Release();
		}
	}

	if (this->_deviceResources->_primarySurface == this)
	{
		this->_deviceResources->_primarySurface = nullptr;
	}

	g_PrimarySurfaceInitialized = false;
	this->RenderText();
	this->RenderRadar();
	this->RenderBracket();
	this->RenderSynthDCElems();
	if (g_EnhancedHUDData.Enabled)
	{
		//this->RenderEnhancedHUDText(); // Not necessary, no graphics objects are touched here
		this->RenderEnhancedHUDBars(true);
	}
}

HRESULT PrimarySurface::QueryInterface(
	REFIID riid,
	LPVOID* obp
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tE_NOINTERFACE");
	LogText(str.str());
#endif

	return E_NOINTERFACE;
}

ULONG PrimarySurface::AddRef()
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	this->_refCount++;

#if LOGGER
	str.str("");
	str << "\t" << this->_refCount;
	LogText(str.str());
#endif

	return this->_refCount;
}

ULONG PrimarySurface::Release()
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	this->_refCount--;

#if LOGGER
	str.str("");
	str << "\t" << this->_refCount;
	LogText(str.str());
#endif

	if (this->_refCount == 0)
	{
		delete this;
		return 0;
	}

	return this->_refCount;
}

HRESULT PrimarySurface::AddAttachedSurface(
	LPDIRECTDRAWSURFACE lpDDSAttachedSurface
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::AddOverlayDirtyRect(
	LPRECT lpRect
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::Blt(
	LPRECT lpDestRect,
	LPDIRECTDRAWSURFACE lpDDSrcSurface,
	LPRECT lpSrcRect,
	DWORD dwFlags,
	LPDDBLTFX lpDDBltFx
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	str << tostr_RECT(lpDestRect);

	if (lpDDSrcSurface == this->_deviceResources->_backbufferSurface)
	{
		str << " BackbufferSurface";
	}
	else
	{
		str << " " << lpDDSrcSurface;
	}

	str << tostr_RECT(lpSrcRect);

	if ((dwFlags & DDBLT_COLORFILL) != 0 && lpDDBltFx != nullptr)
	{
		str << " " << (void*)lpDDBltFx->dwFillColor;
	}

	LogText(str.str());
#endif

	if (dwFlags & DDBLT_COLORFILL)
	{
		if (lpDDBltFx == nullptr)
		{
			return DDERR_INVALIDPARAMS;
		}

		return DD_OK;
	}

	if (lpDDSrcSurface != nullptr)
	{
		if (lpDDSrcSurface == this->_deviceResources->_backbufferSurface)
		{
			return this->Flip(NULL, 0);
		}
	}

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::BltBatch(
	LPDDBLTBATCH lpDDBltBatch,
	DWORD dwCount,
	DWORD dwFlags
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::BltFast(
	DWORD dwX,
	DWORD dwY,
	LPDIRECTDRAWSURFACE lpDDSrcSurface,
	LPRECT lpSrcRect,
	DWORD dwTrans
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	str << " " << dwX << " " << dwY;

	if (lpDDSrcSurface == nullptr)
	{
		str << " NULL";
	}
	else if (lpDDSrcSurface == this->_deviceResources->_backbufferSurface)
	{
		str << " BackbufferSurface";
	}
	else
	{
		str << " " << lpDDSrcSurface;
	}

	str << tostr_RECT(lpSrcRect);

	if (dwTrans & DDBLTFAST_SRCCOLORKEY)
	{
		str << " SRCCOLORKEY";
	}

	if (dwTrans & DDBLTFAST_DESTCOLORKEY)
	{
		str << " DESTCOLORKEY";
	}

	if (dwTrans & DDBLTFAST_WAIT)
	{
		str << " WAIT";
	}

	if (dwTrans & DDBLTFAST_DONOTWAIT)
	{
		str << " DONOTWAIT";
	}

	LogText(str.str());
#endif

	if (lpDDSrcSurface != nullptr)
	{
		if (lpDDSrcSurface == this->_deviceResources->_backbufferSurface)
		{
			return this->Flip(this->_deviceResources->_backbufferSurface, 0);
		}
	}

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::DeleteAttachedSurface(
	DWORD dwFlags,
	LPDIRECTDRAWSURFACE lpDDSAttachedSurface
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::EnumAttachedSurfaces(
	LPVOID lpContext,
	LPDDENUMSURFACESCALLBACK lpEnumSurfacesCallback
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::EnumOverlayZOrders(
	DWORD dwFlags,
	LPVOID lpContext,
	LPDDENUMSURFACESCALLBACK lpfnCallback
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

void PrimarySurface::SetScissoRectFullScreen()
{
	auto& context = this->_deviceResources->_d3dDeviceContext;

	D3D11_RECT rect;
	rect.left = 0; rect.top = 0;
	rect.right = (LONG)g_fCurScreenWidth; rect.bottom = (LONG)g_fCurScreenHeight;
	context->RSSetScissorRects(1, &rect);
}

void PrimarySurface::SaveContext()
{
	auto &context = _deviceResources->_d3dDeviceContext;

	_oldVSCBuffer = g_VSCBuffer;
	_oldPSCBuffer = g_PSCBuffer;
	_oldDCPSCBuffer = g_DCPSCBuffer;

	context->VSGetConstantBuffers(0, 1, _oldVSConstantBuffer.GetAddressOf());
	context->PSGetConstantBuffers(0, 1, _oldPSConstantBuffer.GetAddressOf());

	context->VSGetShaderResources(0, 3, _oldVSSRV[0].GetAddressOf());
	context->PSGetShaderResources(0, 13, _oldPSSRV[0].GetAddressOf());

	context->VSGetShader(_oldVertexShader.GetAddressOf(), nullptr, nullptr);
	// TODO: Use GetCurrentPixelShader here instead of PSGetShader and do *not* Release()
	// _oldPixelShader in RestoreContext
	context->PSGetShader(_oldPixelShader.GetAddressOf(), nullptr, nullptr);

	context->PSGetSamplers(0, 2, _oldPSSamplers[0].GetAddressOf());

	context->OMGetRenderTargets(8, _oldRTVs[0].GetAddressOf(), _oldDSV.GetAddressOf());
	context->OMGetDepthStencilState(_oldDepthStencilState.GetAddressOf(), &_oldStencilRef);
	context->OMGetBlendState(_oldBlendState.GetAddressOf(), _oldBlendFactor, &_oldSampleMask);

	context->IAGetInputLayout(_oldInputLayout.GetAddressOf());
	context->IAGetPrimitiveTopology(&_oldTopology);
	context->IAGetVertexBuffers(0, 1, _oldVertexBuffer.GetAddressOf(), &_oldStride, &_oldOffset);
	context->IAGetIndexBuffer(_oldIndexBuffer.GetAddressOf(), &_oldFormat, &_oldIOffset);

	_oldNumViewports = 2;
	context->RSGetViewports(&_oldNumViewports, _oldViewports);
}

void PrimarySurface::RestoreContext()
{
	auto &resources = _deviceResources;
	auto &context = _deviceResources->_d3dDeviceContext;

	// Restore a previously-saved context
	g_VSCBuffer = _oldVSCBuffer;
	g_PSCBuffer = _oldPSCBuffer;
	g_DCPSCBuffer = _oldDCPSCBuffer;
	resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
	resources->InitPSConstantBuffer3D(resources->_PSConstantBuffer.GetAddressOf(), &g_PSCBuffer);
	resources->InitPSConstantBufferDC(resources->_PSConstantBufferDC.GetAddressOf(), &g_DCPSCBuffer);

	// The hyperspace effect needs the current VS constants to work properly
	if (g_HyperspacePhaseFSM == HS_INIT_ST)
		context->VSSetConstantBuffers(0, 1, _oldVSConstantBuffer.GetAddressOf());
	context->PSSetConstantBuffers(0, 1, _oldPSConstantBuffer.GetAddressOf());

	context->VSSetShaderResources(0, 3, _oldVSSRV[0].GetAddressOf());
	context->PSSetShaderResources(0, 13, _oldPSSRV[0].GetAddressOf());

	// It's important to use the Init*Shader methods here, or the shaders won't be
	// applied sometimes.
	resources->InitVertexShader(_oldVertexShader);
	resources->InitPixelShader(_oldPixelShader);

	context->PSSetSamplers(0, 2, _oldPSSamplers[0].GetAddressOf());
	context->OMSetRenderTargets(8, _oldRTVs[0].GetAddressOf(), _oldDSV.Get());
	context->OMSetDepthStencilState(_oldDepthStencilState.Get(), _oldStencilRef);
	context->OMSetBlendState(_oldBlendState.Get(), _oldBlendFactor, _oldSampleMask);

	resources->InitInputLayout(_oldInputLayout);
	resources->InitTopology(_oldTopology);
	context->IASetVertexBuffers(0, 1, _oldVertexBuffer.GetAddressOf(), &_oldStride, &_oldOffset);
	context->IASetIndexBuffer(_oldIndexBuffer.Get(), _oldFormat, _oldIOffset);

	context->RSSetViewports(_oldNumViewports, _oldViewports);

	// Release everything. Previous calls to *Get* increase the refcount
	_oldVSConstantBuffer.Release();
	_oldPSConstantBuffer.Release();

	for (int i = 0; i < 3; i++)
		_oldVSSRV[i].Release();
	for (int i = 0; i < 13; i++)
		_oldPSSRV[i].Release();

	_oldVertexShader.Release();
	_oldPixelShader.Release();

	for (int i = 0; i < 2; i++)
		_oldPSSamplers[i].Release();

	for (int i = 0; i < 8; i++)
		_oldRTVs[i].Release();
	_oldDSV.Release();
	_oldDepthStencilState.Release();
	_oldBlendState.Release();
	_oldInputLayout.Release();
	_oldVertexBuffer.Release();
	_oldIndexBuffer.Release();
}

/*
 * Applies the barrel distortion effect on the 2D window (Concourse, menus, etc).
 */
void PrimarySurface::barrelEffect2D(int iteration) {
	/*
	We need to avoid resolving the offscreen buffer multiple times. It's probably easier to
	skip method this altogether if we already rendered all this in the first iteration.
	*/
	if (iteration > 0)
		return;

	D3D11_VIEWPORT viewport{};
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	// Temporarily disable ZWrite: we won't need it for the barrel effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	// Set the vertex buffer
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// This is probably an opportunity for an optimization: let's use the same topology everywhere?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// At this point, offscreenBuffer contains the image that would be rendered to the screen by
	// copying to the backbuffer. So, resolve the offscreen buffer into offscreenBuffer2 to use it
	// as input, so that we can render the image twice.
	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
		0, BACKBUFFER_FORMAT);

#ifdef DBG_VR
	if (g_bCapture2DOffscreenBuffer) {
		static int frame = 0;
		if (frame == 0) {
			log_debug("[DBG] [Capture] display Width, Height: %d, %d",
				this->_deviceResources->_displayWidth, this->_deviceResources->_displayHeight);
			log_debug("[DBG] [Capture] backBuffer Width, Height: %d, %d",
				this->_deviceResources->_backbufferWidth, this->_deviceResources->_backbufferHeight);
		}
		wchar_t filename[120];
		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf-%d-A.jpg", frame++);
		capture(0, this->_deviceResources->_offscreenBuffer2, filename);
		if (frame >= 40)
			g_bCapture2DOffscreenBuffer = false;
	}
#endif

	// Render the barrel effect
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	if (!g_b3DVisionEnabled) {
		viewport.Width = screen_res_x;
		viewport.Height = screen_res_y;
	}
	else {
		viewport.Width = screen_res_x * 2.0f;
		viewport.Height = screen_res_y + 1;
	}
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;

	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(resources->_mainVertexShaderVR);
	if (!g_b3DVisionEnabled)
		resources->InitPixelShader(resources->_barrelPixelShader);
	else
		resources->InitPixelShader(resources->_simpleResizePS);

	if (!g_b3DVisionEnabled) {
		// Set the lens distortion constants for the barrel shader
		resources->InitPSConstantBufferBarrel(resources->_barrelConstantBuffer.GetAddressOf(), g_fLensK1, g_fLensK2, g_fLensK3);
	} 
	else {
		// When 3D vision is enabled, k1 is the v coordinate where the signature must be added
		float v = 1.0f - 1.0f / viewport.Height;
		resources->InitPSConstantBufferBarrel(resources->_barrelConstantBuffer.GetAddressOf(), v, 0, 0);
	}

	if (!g_b3DVisionEnabled) {
		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		ID3D11RenderTargetView *rtvs[5] = {
			resources->_renderTargetViewPost.Get(),
			NULL, NULL, NULL, NULL,
		};
		context->OMSetRenderTargets(5, rtvs, NULL);
	}
	else {
		context->ClearRenderTargetView(resources->_RTVvision3DPost, bgColor);
		ID3D11RenderTargetView *rtvs[5] = {
			resources->_RTVvision3DPost.Get(),
			NULL, NULL, NULL, NULL,
		};
		context->OMSetRenderTargets(5, rtvs, NULL);
	}
	resources->InitPSShaderResourceView(resources->_offscreenAsInputShaderResourceView);
	if (g_b3DVisionEnabled) {
		context->PSSetShaderResources(1, 1, resources->_vision3DSignatureSRV.GetAddressOf());
		context->PSSetSamplers(1, 1, resources->_noInterpolationSamplerState.GetAddressOf());
		// To properly blend the signature in _vision3DSignature, we need to disable transparency:
		resources->InitBlendState(resources->_mainBlendState, nullptr);
	}

	resources->InitViewport(&viewport);
	context->Draw(6, 0);

	// Restore the original rendertargetview
	context->OMSetRenderTargets(1, this->_deviceResources->_renderTargetView.GetAddressOf(), this->_deviceResources->_depthStencilViewL.Get());
	if (g_b3DVisionEnabled) {
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width = screen_res_x;
		viewport.Height = screen_res_y;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);
		context->PSSetSamplers(1, 1, resources->_mainSamplerState.GetAddressOf());
	}
}

/*
 * Applies the barrel distortion effect on the 3D window.
 * Resolves the offscreenBuffer into offscreenBufferAsInput
 * Renders to offscreenBufferPost
 */
void PrimarySurface::barrelEffect3D() {
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	// Set the vertex buffer
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// Opportunity for optimization? Make all draw calls use the same topology?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);
	
	// Temporarily disable ZWrite: we won't need it for the barrel effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);
	
	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	// Create a new viewport to render the offscreen buffer as a texture
	D3D11_VIEWPORT viewport{};
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	if (!g_b3DVisionEnabled) {
		viewport.Width = screen_res_x;
		viewport.Height = screen_res_y;
	}
	else {
		viewport.Width = screen_res_x * 2.0f;
		viewport.Height = screen_res_y + 1;
	}
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	
	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
		0, BACKBUFFER_FORMAT);

	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(resources->_mainVertexShaderVR);
	if (!g_b3DVisionEnabled)
		resources->InitPixelShader(resources->_barrelPixelShader);
	else
		resources->InitPixelShader(resources->_simpleResizePS);
	
	if (!g_b3DVisionEnabled) {
		// Set the lens distortion constants for the barrel shader
		resources->InitPSConstantBufferBarrel(resources->_barrelConstantBuffer.GetAddressOf(), g_fLensK1, g_fLensK2, g_fLensK3);
	}
	else {
		// When 3D vision is enabled, k1 is the v coordinate where the signature must be added
		float v = 1.0f - 1.0f / viewport.Height;
		resources->InitPSConstantBufferBarrel(resources->_barrelConstantBuffer.GetAddressOf(), v, 0, 0);
	}

	// Clear the render target
	if (!g_b3DVisionEnabled) {
		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		ID3D11RenderTargetView *rtvs[5] = {
			resources->_renderTargetViewPost.Get(),
			NULL, NULL, NULL, NULL,
		};
		context->OMSetRenderTargets(5, rtvs, NULL);
	}
	else {
		context->ClearRenderTargetView(resources->_RTVvision3DPost, bgColor);
		ID3D11RenderTargetView *rtvs[5] = {
			resources->_RTVvision3DPost.Get(),
			NULL, NULL, NULL, NULL,
		};
		context->OMSetRenderTargets(5, rtvs, NULL);
	}
	context->PSSetShaderResources(0, 1, resources->_offscreenAsInputShaderResourceView.GetAddressOf());
	if (g_b3DVisionEnabled) {
		context->PSSetShaderResources(1, 1, resources->_vision3DSignatureSRV.GetAddressOf());
		context->PSSetSamplers(1, 1, resources->_noInterpolationSamplerState.GetAddressOf());
		// To properly blend the signature in _vision3DSignature, we need to disable transparency:
		resources->InitBlendState(resources->_mainBlendState, nullptr);
	}
	resources->InitViewport(&viewport);
	context->IASetInputLayout(resources->_mainInputLayout);
	context->Draw(6, 0);

#ifdef DBG_VR
	if (g_bCapture2DOffscreenBuffer) {
		static int frame = 0;
		wchar_t filename[120];

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf-%d.jpg", frame);
		capture(0, this->_deviceresources->_offscreenBuffer, filename);

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf2-%d.jpg", frame);
		capture(0, this->_deviceResources->_offscreenBuffer2, filename);

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf3-%d.jpg", frame);
		capture(0, this->_deviceResources->_offscreenBuffer3, filename);

		frame++;
		if (frame >= 5)
			g_bCapture2DOffscreenBuffer = false;
	}
#endif

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, this->_deviceResources->_renderTargetView.GetAddressOf(), 
		this->_deviceResources->_depthStencilViewL.Get());
	if (g_b3DVisionEnabled) {
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width = screen_res_x;
		viewport.Height = screen_res_y;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);
		context->PSSetSamplers(1, 1, resources->_mainSamplerState.GetAddressOf());
	}
}

/*
 * Applies the barrel distortion effect on the 3D window for SteamVR (so each image is
 * independent and the singleBarrelPixelShader is used.
 * Input: _offscreenBuffer and _offscreenBufferR
 * Output: _offscreenBufferPost and _offscreenBufferPostR
 */
// TODO: Remove, it is not necessary anymore as barrel distortion is done by SteamVR
void PrimarySurface::barrelEffectSteamVR() {
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	// Set the vertex buffer
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// Opportunity for optimization? Make all draw calls use the same topology?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// Temporarily disable ZWrite: we won't need it for the barrel effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Create a new viewport to render the offscreen buffer as a texture
	D3D11_VIEWPORT viewport{};
	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width = (float)screen_res_x;
	viewport.Height = (float)screen_res_y;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	// Resolve both images
	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
		0, BACKBUFFER_FORMAT);
	context->ResolveSubresource(resources->_offscreenBufferAsInputR, 0, resources->_offscreenBufferR,
		0, BACKBUFFER_FORMAT);

#ifdef DBG_VR
	if (g_bCapture2DOffscreenBuffer) {
		static int frame = 0;
		wchar_t filename[120];

		log_debug("[DBG] Capturing buffers");
		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf-%d.jpg", frame);
		capture(0, this->_deviceresources->_offscreenBuffer, filename);

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBufAsInput-%d.jpg", frame);
		capture(0, this->_deviceResources->_offscreenBufferAsInput, filename);

		frame++;
		if (frame >= 1)
			g_bCapture2DOffscreenBuffer = false;
	}
#endif

	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(resources->_mainVertexShaderVR);
	resources->InitPixelShader(resources->_singleBarrelPixelShader);

	// Set the lens distortion constants for the barrel shader
	resources->InitPSConstantBufferBarrel(resources->_barrelConstantBuffer.GetAddressOf(), g_fLensK1, g_fLensK2, g_fLensK3);

	// Clear the render targets
	context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
	context->ClearRenderTargetView(resources->_renderTargetViewPostR, bgColor);
	context->IASetInputLayout(resources->_mainInputLayout);

	ID3D11RenderTargetView *rtvs[5] = {
		resources->_renderTargetViewPost.Get(),
		NULL, NULL, NULL, NULL,
	};
	context->OMSetRenderTargets(5, rtvs, NULL);
	//context->PSSetShaderResources(0, 1, resources->_offscreenAsInputShaderResourceView.GetAddressOf());
	resources->InitPSShaderResourceView(resources->_offscreenAsInputShaderResourceView);
	context->Draw(6, 0);

	rtvs[0] = resources->_renderTargetViewPostR.Get();
	context->OMSetRenderTargets(5, rtvs, NULL);
	//context->PSSetShaderResources(0, 1, resources->_offscreenAsInputShaderResourceViewR.GetAddressOf());
	resources->InitPSShaderResourceView(resources->_offscreenAsInputShaderResourceViewR);
	context->Draw(6, 0);

#ifdef DBG_VR
	if (g_bCapture2DOffscreenBuffer) {
		static int frame = 0;
		wchar_t filename[120];

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBufR-%d.jpg", frame);
		capture(0, resources->_offscreenBufferR, filename);

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBufAsInputR-%d.jpg", frame);
		capture(0, resources->_offscreenBufferAsInputR, filename);

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBufPostR-%d.jpg", frame);
		capture(0, resources->_offscreenBufferPostR, filename);

		frame++;
		if (frame >= 1)
			g_bCapture2DOffscreenBuffer = false;
	}
#endif

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(),
		resources->_depthStencilViewL.Get());
}

/*
 * When rendering for SteamVR, we may be rendering at a resolution that is different
 * from the current screen resolution, so some stretching will happen in the mirror
 * window. We need to resize the offscreenBuffer before presenting it.
 * Also, in 2D we need to generate a buffer with the proper aspect to copy into the VR overlay
 * Bonus points: Adjust the FOV to the original (~50) to avoid showing the distortion
 * caused by the larger FOV used in most headsets.
 * Input: _offscreenBuffer or _offscreenBufferHd if the HD Concourse is enabled.
 * Output: _steamVRPresentBuffer
 * Output: _steamVROverlayBuffer
 */
void PrimarySurface::resizeForSteamVR(int iteration, bool is_2D) {
	/*
	We need to avoid resolving the offscreen buffer multiple times. It's probably easier to
	skip this method altogether if we already rendered all this in the first iteration.
	*/
	if (iteration > 0)
		return;

	this->_deviceResources->BeginAnnotatedEvent(L"resizeForSteamVR");

	D3D11_VIEWPORT viewport{};
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	float screen_res_x = (float)g_WindowWidth;
	float screen_res_y = (float)g_WindowHeight;
	float bgColor[4]   = { 0.0f, 0.0f, 0.0f, 0.0f };
	// bIsInConcourseHD sometimes is true during regular flight (!) So that may cause some
	// bugs when displaying stuff. On the other hand, I don't want to touch this since it
	// looks like it works (?) anyway...
	const bool bIsInConcourseHD = resources->IsInConcourseHd();
	const bool bInHdTechRoom = bIsInConcourseHD && (g_bInTechRoom || InSkirmishShipScreen());

	// Set the vertex buffer
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_mainVertexBuffer.GetAddressOf(), &stride, &offset);
	resources->InitIndexBuffer(resources->_mainIndexBuffer, false);

	// Set Primitive Topology
	// This is probably an opportunity for an optimization: let's use the same topology everywhere?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// Temporarily disable ZWrite: we won't need it here
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable    = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc      = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable  = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	if (bInHdTechRoom)
	{
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
			0, BACKBUFFER_FORMAT);
		// Probably not necessary since we're using a VR Overlay to display one image:
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
	}
	else
	{
		// At this point, offscreenBuffer/offscreenBufferHd contains the image that would be rendered
		// to the screen by copying to the backbuffer. So, resolve the offscreen buffer into
		// offscreenBufferAsInput to use it as input in the shader
		if (g_bSteamVRMirrorWindowLeftEye)
		{
			// If the HD Concourse is enabled, then offscreenBufferHd is already non-MSAA and SRV-ready
			if (g_bRendering3D || !bIsInConcourseHD)
				context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
					0, BACKBUFFER_FORMAT);
		}
		else
		{
			if (g_bRendering3D || !bIsInConcourseHD)
				context->ResolveSubresource(
					resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
					resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}
	}

#ifdef DBG_VR
	if (g_bCapture2DOffscreenBuffer) {
		static int frame = 0;
		if (frame == 0) {
			log_debug("[DBG] [Capture] display Width, Height: %d, %d",
				this->_deviceResources->_displayWidth, this->_deviceResources->_displayHeight);
			log_debug("[DBG] [Capture] backBuffer Width, Height: %d, %d",
				this->_deviceResources->_backbufferWidth, this->_deviceResources->_backbufferHeight);
			log_debug("[DBG] screen_res_x,y: %0.1f, %0.1f", screen_res_x, screen_res_y);
			log_debug("[DBG] g_steamVRWidth,Height: %d, %d", g_steamVRWidth, g_steamVRHeight);
			log_debug("[DBG] scale, newWidth,Height: %0.3f, (%0.3f, %0.3f)", scale, newWidth, newHeight);
		}
		wchar_t filename[120];
		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf-%d-A.jpg", frame++);
		capture(0, this->_deviceResources->_offscreenBufferAsInput, filename);
		if (frame >= 1)
			g_bCapture2DOffscreenBuffer = false;
	}
#endif

	/*******************************************************************************/
	/************** Resize to _steamVRPresentBuffer for the mirror window **********/
	/*******************************************************************************/

	// The viewport has to be in the range (0,0)-(g_steamVRWidth,g_steamVRHeight) or the image
	// will be cropped. This is because the backbuffer has those same dimensions.
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width    = (float)g_steamVRWidth;
	viewport.Height   = (float)g_steamVRHeight;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	if (!g_bRendering3D && bIsInConcourseHD)
	{
		g_WindowWidth  = HD_CONCOURSE_WIDTH;
		g_WindowHeight = HD_CONCOURSE_HEIGHT;
	}
	float mirrorWindowAspectRatio = (float)g_WindowWidth / (float)g_WindowHeight;
	float steamVR_aspect_ratio = (float)g_steamVRWidth / (float)g_steamVRHeight;
	float window_factor_x = (float)g_steamVRWidth / (float)g_WindowWidth;
	// If the display window has height > width, we can't make the y axis smaller to compensate.
	// Instead, I'm expanding the x-axis to keep the original aspect ratio. That'll cause the image
	// to become bigger too, so we'll shrink the image by adjusting the scale as well:
	float window_factor_y = (float)g_WindowHeight / (float)g_steamVRHeight;
	float scale = 1.0f / window_factor_y;

	float window_scale_x = (float)g_WindowWidth / (float)g_steamVRWidth;
	float window_scale_y = (float)g_WindowHeight / (float)g_steamVRHeight;
	float window_scale = min(window_scale_x, window_scale_y);
	scale *= window_scale;
	
	float aspect_ratio = 1.0f;
	if (g_bRendering3D)
	{
		if (g_fSteamVRMirrorWindowAspectRatio > 0.01f)
			aspect_ratio = g_fSteamVRMirrorWindowAspectRatio;
		else			
			aspect_ratio = 1.0f / steamVR_aspect_ratio * window_factor_x * window_factor_y;
	}
	else
	{
		// The 2D image is rendered stretched over the full backbuffer (steamVR), but the aspect ratio will be modified when the backbuffer
		// gets squeezed into the window (usually 16:9). So effectively the 2D image will have Window aspect ratio.
		// We need to undo it and that's why we add (1/window aspect ratio) below:
		aspect_ratio = (1.0f / mirrorWindowAspectRatio) * (g_fConcourseAspectRatio);
	}

	if (is_2D && !g_config.HDConcourseEnabled)
	{
		aspect_ratio = 1.0f / 1.333f;
		// Compensate for the aspect ratio within the headset.
		g_pVROverlay->SetOverlayTexelAspect(g_VR2Doverlay, aspect_ratio);
	}
	// This fixes the aspect ratio of the hologram when the Tech Room is activated in VR.
	const float techRoomRatio = aspect_ratio / steamVR_aspect_ratio;

	// We have a problem here: the CB for the VS and PS are the same (_mainShadersConstantBuffer), so
	// we have to use the same settings on both.
	resources->InitPSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, aspect_ratio, scale, 1.0f, g_bRendering3D ? g_fSteamVRMirrorWindow3DScale : 1.0f, techRoomRatio);
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, aspect_ratio, scale, 1.0f, 0.0f); // Don't use 3D projection matrices
	resources->InitVertexShader(resources->_mainVertexShaderVR);
	resources->InitPixelShader(resources->_steamVRMirrorPixelShader);

	context->ClearRenderTargetView(resources->_renderTargetViewSteamVRResize, bgColor);
	/*context->OMSetRenderTargets(1, resources->_renderTargetViewSteamVRResize.GetAddressOf(),
		resources->_depthStencilViewL.Get());*/
	context->OMSetRenderTargets(1, resources->_renderTargetViewSteamVRResize.GetAddressOf(),nullptr);
	if (g_bSteamVRMirrorWindowLeftEye)
	{
		if (!g_bRendering3D && bIsInConcourseHD)
			resources->InitPSShaderResourceView(resources->_offscreenBufferHdSRV);
		else
			resources->InitPSShaderResourceView(resources->_offscreenAsInputShaderResourceView);
	}
	else
	{
		if (!g_bRendering3D && bIsInConcourseHD)
			resources->InitPSShaderResourceView(resources->_offscreenBufferHdSRV);
		else
			resources->InitPSShaderResourceView(resources->_offscreenAsInputShaderResourceViewR);
	}
	if (bInHdTechRoom)
		context->PSSetShaderResources(1, 1, resources->_offscreenAsInputShaderResourceView.GetAddressOf());
	context->DrawIndexed(6, 0, 0);

	/*******************************************************************************/
	/********* Resize to _steamVROverlayBuffer for the VR overlay in the HMD *******/
	/*******************************************************************************/
	{
		if (!g_bRendering3D) // Only render for 2D content, no need to waste resources in 3D
		{
			aspect_ratio = g_fConcourseAspectRatio * (1.0f / steamVR_aspect_ratio);
			scale = 1.0f / aspect_ratio;
			resources->InitPSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
				0.0f, aspect_ratio, scale, 1.0f, 1.0f, techRoomRatio);
			resources->InitPixelShader(resources->_steamVRMirrorPixelShader);

			context->ClearRenderTargetView(resources->_renderTargetViewSteamVROverlayResize, bgColor);
			/*context->OMSetRenderTargets(1, resources->_renderTargetViewSteamVROverlayResize.GetAddressOf(),
				resources->_depthStencilViewL.Get());*/
			context->OMSetRenderTargets(1, resources->_renderTargetViewSteamVROverlayResize.GetAddressOf(), nullptr);
			context->DrawIndexed(6, 0, 0);
		}
	}

#ifdef DISABLED
	/*******************************************************************************/
	/********* Resize to _steamVROverlayBuffer for the VR overlay in the HMD *******/
	/*******************************************************************************/
	{
		if (!g_bRendering3D) // Only render for 2D content, no need to waste resources in 3D
		{
			aspect_ratio = g_fConcourseAspectRatio * (1.0f / steamVR_aspect_ratio);
			scale = 1.0f / aspect_ratio;
			resources->InitPSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
				0.0f, aspect_ratio, scale, 1.0f, 1.0f);
			resources->InitPixelShader(resources->_steamVRMirrorPixelShader);

			context->ClearRenderTargetView(resources->_renderTargetViewSteamVROverlayResize, bgColor);
			context->OMSetRenderTargets(1, resources->_renderTargetViewSteamVROverlayResize.GetAddressOf(),	NULL);
			context->DrawIndexed(6, 0, 0);
		}
	}
#endif

#ifdef DBG_VR
	if (g_bCapture2DOffscreenBuffer) {
		static int frame = 0;
		wchar_t filename[120];
		swprintf_s(filename, 120, L"c:\\temp\\offscreenBuf-%d.jpg", frame);
		capture(0, this->_deviceresources->_offscreenBuffer, filename);

		swprintf_s(filename, 120, L"c:\\temp\\offscreenBufAsInput-%d.jpg", frame);
		capture(0, this->_deviceResources->_offscreenBufferAsInput, filename);

		swprintf_s(filename, 120, L"c:\\temp\\steamVRPresentBuf-%d.jpg", frame);
		capture(0, this->_deviceResources->_steamVRPresentBuffer, filename);

		log_debug("[DBG] viewport: (%f,%f)-(%f,%f)", viewport.TopLeftX, viewport.TopLeftY,
			viewport.Width, viewport.Height);

		frame++;
		if (frame >= 0)
			g_bCapture2DOffscreenBuffer = false;
	}
#endif

	// Restore previous rendertarget, etc
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(),
		resources->_depthStencilViewL.Get());

	this->_deviceResources->EndAnnotatedEvent();
}

 /*
  * Applies a single bloom effect pass. Depending on the input:
  * pass = 0: Horizontal blur. Input: the bloom mask on the first level, the previous level
  *           otherwise. Output: _bloomBlurTemp for this level.
  * pass = 1: Vertical blur. Input: _bloomBlurTemp for this level. Output: _bloomLevel for
  *           this level.
  * pass = 5: Final combine between all the bloom levels and the offscreenBuffer.
  *
  * level is 1-based. For pass 0, the input texture must be resolved already to
  * _offscreenBufferAsInputReshadeMask, _offscreenBufferAsInputReshadeMaskR
  */
// Measures the GPU time of the whole bloom effect when bloom_gpu_timer = 1
static GPUTimer g_BloomGPUTimer;

// Sections of the bloom GPU time, see GPUTimer::Mark()
enum BloomTimerSection
{
	BLOOM_TIMER_SETUP,           // Everything before the first blur pass
	BLOOM_TIMER_BLUR,            // Blur passes
	BLOOM_TIMER_COMBINE_RESOLVE, // Resolving the offscreen buffer for the combine pass
	BLOOM_TIMER_COMBINE,         // Combine pass (pass 5)
};

static_assert(MAX_BLOOM_LEVELS == MAX_BLOOM_PASSES, "MAX_BLOOM_LEVELS must match MAX_BLOOM_PASSES");

// Used as uvMax when there's no need to clamp the UVs: the bloom sampler returns zero past the
// right and bottom sides of the bloom level textures.
static const float BLOOM_NO_UV_LIMIT = 1e9f;

void PrimarySurface::BloomBasicPass(int pass, float fZoomFactor, int level) {

	//this->_deviceResources->BeginAnnotatedEvent(L"BloomBasicPass");
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	// Set the vertex buffer... we probably need another vertex buffer here
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// Opportunity for optimization? Make all draw calls use the same topology?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// Temporarily disable ZWrite: we won't need it for this effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Create a new viewport to render the offscreen buffer as a texture
	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;

	D3D11_VIEWPORT viewport{};
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	if (pass < 2) {
		// DeviceResources::CreateBloomLevelBuffers() sizes the level textures from this viewport
		viewport.Width  = screen_res_x / fZoomFactor;
		viewport.Height = screen_res_y / fZoomFactor;
	} else { // The final pass should be performed at full resolution
		viewport.Width  = screen_res_x;
		viewport.Height = screen_res_y;
	}

	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	// Set the constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	context->IASetInputLayout(resources->_mainInputLayout);
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

	// The input texture must be resolved already to
	// _offscreenBufferAsInputReshadeMask, _offscreenBufferAsInputReshadeMaskR
	switch (pass) {
		case 0: // Horizontal Gaussian Blur
			// Input:  _offscreenAsInputBloomMaskSRV on the first level, the previous level otherwise
			// Output: _bloomBlurTemp for this level
			g_BloomGPUTimer.Mark(context, BLOOM_TIMER_BLUR);
			resources->InitPixelShader(g_bUseSteamVR ? resources->_bloomHGaussPS_VR : resources->_bloomHGaussPS);
			if (level == 1)
				context->PSSetShaderResources(0, 1, resources->_offscreenAsInputBloomMaskSRV.GetAddressOf());
			else
				context->PSSetShaderResources(0, 1, resources->_bloomLevelSRV[level - 2].GetAddressOf());
			context->OMSetRenderTargets(1, resources->_bloomBlurTempRTV[level - 1].GetAddressOf(), NULL);
			break;
		case 1: // Vertical Gaussian Blur
			// Input:  _bloomBlurTemp for this level
			// Output: _bloomLevel for this level
			g_BloomGPUTimer.Mark(context, BLOOM_TIMER_BLUR);
			resources->InitPixelShader(g_bUseSteamVR ? resources->_bloomVGaussPS_VR : resources->_bloomVGaussPS);
			context->PSSetShaderResources(0, 1, resources->_bloomBlurTempSRV[level - 1].GetAddressOf());
			context->OMSetRenderTargets(1, resources->_bloomLevelRTV[level - 1].GetAddressOf(), NULL);
			break;
		case 5: // Final pass to combine the bloom levels with the offscreenBuffer
			// Input:  _bloomLevel, _offscreenBufferAsInput
			// Output: _offscreenBuffer
			if (g_bDumpSSAOBuffers)
			{
				for (int i = 0; i < g_BloomConfig.iNumPasses; i++)
				{
					wchar_t filename[80];
					swprintf_s(filename, 80, L"C:\\Temp\\_bloomLevel-%d.dds", i + 1);
					DirectX::SaveDDSTextureToFile(context, resources->_bloomLevel[i], filename);
				}
			}

			resources->InitPixelShader(g_bUseSteamVR ? resources->_bloomCombinePS_VR : resources->_bloomCombinePS);
			g_BloomGPUTimer.Mark(context, BLOOM_TIMER_COMBINE_RESOLVE);
			context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
				0, BACKBUFFER_FORMAT);
			if (g_bUseSteamVR) {
				context->ResolveSubresource(
					resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
					resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			}
			g_BloomGPUTimer.Mark(context, BLOOM_TIMER_COMBINE);
			context->PSSetShaderResources(0, 1, resources->_offscreenAsInputShaderResourceView.GetAddressOf());
			{
				ID3D11ShaderResourceView* levelSRVs[MAX_BLOOM_LEVELS] = {};
				for (int i = 0; i < g_BloomConfig.iNumPasses; i++)
					levelSRVs[i] = resources->_bloomLevelSRV[i];
				context->PSSetShaderResources(1, MAX_BLOOM_LEVELS, levelSRVs);
			}
			context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(), NULL);
			break;
	}
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
	else
		context->Draw(6, 0);

	if (pass == 5) {
		// Unbind the bloom levels: they'll be render targets again on the next frame
		ID3D11ShaderResourceView* nullSRVs[MAX_BLOOM_LEVELS] = {};
		context->PSSetShaderResources(1, MAX_BLOOM_LEVELS, nullSRVs);
	}

	// Restore previous rendertarget, etc
	// TODO: Is this really needed?
	viewport.Width  = screen_res_x;
	viewport.Height = screen_res_y;
	resources->InitViewport(&viewport);
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, this->_deviceResources->_renderTargetView.GetAddressOf(),
		this->_deviceResources->_depthStencilViewL.Get());

	//this->_deviceResources->EndAnnotatedEvent();
}

/*
 * Blurs one level of the bloom pyramid. This function calls BloomBasicPass internally.
 * PyramidLevel is 1-based.
 * Input: Bloom mask (_offscreenBufferAsInputBloomMask) on the first level, the previous
 *        level (_bloomLevel[PyramidLevel - 2]) otherwise.
 * Output: _bloomLevel[PyramidLevel - 1], which is also the input for the next level.
 */
void PrimarySurface::BloomPyramidLevelPass(int PyramidLevel, int AdditionalPasses, float fZoomFactor, bool debug=false) {
	this->_deviceResources->BeginAnnotatedEvent(L"BloomPyramidLevelPass");

	auto &resources = this->_deviceResources;
	const int index = PyramidLevel - 1;
	float fPixelScale = g_fBloomSpread[PyramidLevel];
	float fFirstPassZoomFactor = fZoomFactor / 2.0f;
	const float screenWidth  = (float)resources->_backbufferWidth;
	const float screenHeight = (float)resources->_backbufferHeight;

	// The pixel sizes below are computed for full-screen textures, and then converted to the
	// UVs of the actual textures, which are smaller.
	// The input of the horizontal pass is the bloom mask on the first level, which covers the
	// whole texture. Otherwise it's the previous level, which only covers inWidth x inHeight
	// of its texture.
	float inTexWidth, inTexHeight, inWidth, inHeight;
	if (PyramidLevel == 1) {
		inTexWidth  = inWidth  = screenWidth;
		inTexHeight = inHeight = screenHeight;
	}
	else {
		inTexWidth  = (float)resources->_bloomLevelWidth[index - 1];
		inTexHeight = (float)resources->_bloomLevelHeight[index - 1];
		inWidth  = screenWidth  / fFirstPassZoomFactor;
		inHeight = screenHeight / fFirstPassZoomFactor;
	}
	const float outTexWidth  = (float)resources->_bloomLevelWidth[index];
	const float outTexHeight = (float)resources->_bloomLevelHeight[index];
	const float outWidth  = screenWidth  / fZoomFactor;
	const float outHeight = screenHeight / fZoomFactor;

	this->_deviceResources->BeginAnnotatedEvent(L"HorizontalBloomPass");
	// The step size will be twice as big in the next pass due to the downsample, so we have to
	// compensate with a zoom factor:
	g_BloomPSCBuffer.pixelSizeX			= fPixelScale * g_fCurScreenWidthRcp  / fFirstPassZoomFactor * screenWidth  / inTexWidth;
	g_BloomPSCBuffer.pixelSizeY			= fPixelScale * g_fCurScreenHeightRcp / fFirstPassZoomFactor * screenHeight / inTexHeight;
	g_BloomPSCBuffer.saturationStrength = g_BloomConfig.fSaturationStrength;
	g_BloomPSCBuffer.uvStepSize			= g_BloomConfig.uvStepSize1;
	g_BloomPSCBuffer.uvScaleX			= inWidth  / inTexWidth;
	g_BloomPSCBuffer.uvScaleY			= inHeight / inTexHeight;
	// Clamping to half a texel replicates the edges of the texture. The bloom mask is clamped on
	// all sides. The levels are only clamped on the left and top sides: past the right and bottom
	// sides the bloom sampler returns zero.
	g_BloomPSCBuffer.uvMinX				= 0.5f / inTexWidth;
	g_BloomPSCBuffer.uvMinY				= 0.5f / inTexHeight;
	g_BloomPSCBuffer.uvMaxX				= (PyramidLevel == 1) ? 1.0f - 0.5f / inTexWidth  : BLOOM_NO_UV_LIMIT;
	g_BloomPSCBuffer.uvMaxY				= (PyramidLevel == 1) ? 1.0f - 0.5f / inTexHeight : BLOOM_NO_UV_LIMIT;
	resources->InitPSConstantBufferBloom(resources->_bloomConstantBuffer.GetAddressOf(), &g_BloomPSCBuffer);

	// Horizontal Gaussian Blur. This pass will downsample the image by 2.
	BloomBasicPass(0, fZoomFactor, PyramidLevel);
	this->_deviceResources->EndAnnotatedEvent();

	this->_deviceResources->BeginAnnotatedEvent(L"VerticalBloomPass");
	// Vertical Gaussian Blur: adjust the pixel size since this image was downsampled in the
	// previous pass
	g_BloomPSCBuffer.pixelSizeX		= fPixelScale * g_fCurScreenWidthRcp  / fZoomFactor * screenWidth  / outTexWidth;
	g_BloomPSCBuffer.pixelSizeY		= fPixelScale * g_fCurScreenHeightRcp / fZoomFactor * screenHeight / outTexHeight;
	g_BloomPSCBuffer.uvScaleX		= outWidth  / outTexWidth;
	g_BloomPSCBuffer.uvScaleY		= outHeight / outTexHeight;
	g_BloomPSCBuffer.uvMinX			= 0.5f / outTexWidth;
	g_BloomPSCBuffer.uvMinY			= 0.5f / outTexHeight;
	g_BloomPSCBuffer.uvMaxX			= BLOOM_NO_UV_LIMIT;
	g_BloomPSCBuffer.uvMaxY			= BLOOM_NO_UV_LIMIT;
	resources->InitPSConstantBufferBloom(resources->_bloomConstantBuffer.GetAddressOf(), &g_BloomPSCBuffer);
	BloomBasicPass(1, fZoomFactor, PyramidLevel);
	this->_deviceResources->EndAnnotatedEvent();

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::ClearBox(uvfloat4 box, D3D11_VIEWPORT *viewport, D3DCOLOR clearColor) {
	HRESULT hr;
	auto& resources = _deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	D3D11_BLEND_DESC blendDesc{};
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = FALSE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	hr = resources->InitBlendState(nullptr, &blendDesc);

	// Set the vertex buffer
	// D3DCOLOR seems to be AARRGGBB
	D3DTLVERTEX vertices[6];
	vertices[0].sx = box.x0; vertices[0].sy = box.y0; vertices[0].sz = 0.98f; vertices[0].rhw = 34.0f; vertices[0].color = clearColor;
	vertices[1].sx = box.x1; vertices[1].sy = box.y0; vertices[1].sz = 0.98f; vertices[1].rhw = 34.0f; vertices[1].color = clearColor;
	vertices[2].sx = box.x1; vertices[2].sy = box.y1; vertices[2].sz = 0.98f; vertices[2].rhw = 34.0f; vertices[2].color = clearColor;

	vertices[3].sx = box.x1; vertices[3].sy = box.y1; vertices[3].sz = 0.98f; vertices[3].rhw = 34.0f; vertices[3].color = clearColor;
	vertices[4].sx = box.x0; vertices[4].sy = box.y1; vertices[4].sz = 0.98f; vertices[4].rhw = 34.0f; vertices[4].color = clearColor;
	vertices[5].sx = box.x0; vertices[5].sy = box.y0; vertices[5].sz = 0.98f; vertices[5].rhw = 34.0f; vertices[5].color = clearColor;

	D3D11_MAPPED_SUBRESOURCE map;
	hr = context->Map(resources->_clearHUDVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
	if (SUCCEEDED(hr)) {
		memcpy(map.pData, vertices, sizeof(D3DTLVERTEX) * 6);
		context->Unmap(resources->_clearHUDVertexBuffer, 0);
	}

	D3D11_DEPTH_STENCIL_DESC zDesc;
	// Temporarily disable ZWrite: we won't need it to display the HUD
	ComPtr<ID3D11DepthStencilState> depthState;
	zDesc.DepthEnable = FALSE;
	zDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	zDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	zDesc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &zDesc);

	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitRasterizerState(resources->_rasterizerState);

	// Change the shaders
	resources->InitVertexShader(resources->_passthroughVertexShader);
	resources->InitPixelShader(resources->_pixelShaderClearBox);
	// Change the render target
	// Set three RTVs: Foreground HUD, Background HUD and HUD Text
	ID3D11RenderTargetView *rtvs[3] = {
		resources->_renderTargetViewDynCockpitAsInput.Get(),
		resources->_renderTargetViewDynCockpitAsInputBG.Get(),
		resources->_DCTextAsInputRTV.Get(),
	};
	context->OMSetRenderTargets(3, rtvs, NULL);

	// Set the viewport
	resources->InitViewport(viewport);
	// Set the vertex buffer (map the vertices from the box)
	UINT stride = sizeof(D3DTLVERTEX);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_clearHUDVertexBuffer.GetAddressOf(), &stride, &offset);
	// Draw
	context->Draw(6, 0);
}

int PrimarySurface::ClearHUDRegions() {
	D3D11_VIEWPORT viewport = { 0 };
	int num_regions_erased = 0;
	
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width    = (float )_deviceResources->_backbufferWidth;
	viewport.Height   = (float )_deviceResources->_backbufferHeight;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	viewport.MaxDepth = D3D11_MAX_DEPTH;

	this->_deviceResources->BeginAnnotatedEvent(L"ClearHUDRegions");

	int size = g_iNumDCElements;
	for (int i = 0; i < size; i++) {
		dc_element *dc_elem = &g_DCElements[i];
		if (g_sCurrentCockpit[0] != 0 && !dc_elem->bNameHasBeenTested)
		{
			if (strstr(dc_elem->name, g_sCurrentCockpit) != NULL) {
				dc_elem->bActive = true;
				dc_elem->bNameHasBeenTested = true;
				//log_debug("[DBG] [DC] ACTIVATED: '%s'", dc_elem->name);
			}
		}

		// Only clear HUD regions for active dc_elements
		if (!dc_elem->bActive)
			continue;

		if (dc_elem->num_erase_slots == 0)
			continue;

		for (int j = 0; j < dc_elem->num_erase_slots; j++) {
			int erase_slot = dc_elem->erase_slots[j];
			DCHUDRegion *dcSrcBox = &g_DCHUDRegions.boxes[erase_slot];
			if (dcSrcBox->bLimitsComputed) {
				ClearBox(dcSrcBox->erase_coords, &viewport, 0x0);
				num_regions_erased++;
			}
		}
	}

	this->_deviceResources->EndAnnotatedEvent();
	return num_regions_erased;
}

/*
 * Renders the HUD foreground and background and applies the move_region 
 * commands if DC is enabled.
 * This path is used to display the map in VR mode as a flat screen on the same
 * plane as the HUD. However, populating the VR map is done in other spots
 * (search for [XWA-MAP-RENDER] in this Solution).
 */
void PrimarySurface::DrawHUDVertices() {
	this->_deviceResources->BeginAnnotatedEvent(L"DrawHUDVertices");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	D3D11_VIEWPORT viewport;
	HRESULT hr;

	D3D11_BLEND_DESC blendDesc{};
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = TRUE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	hr = resources->InitBlendState(nullptr, &blendDesc);

	// We don't need to clear the current vertex and pixel constant buffers.
	// Since we've just finished rendering 3D, they should contain values that
	// can be reused. So let's just overwrite the values that we need.
	g_VSCBuffer.aspect_ratio      =  g_fAspectRatio;
	g_VSCBuffer.z_override        = -1.0f;
	g_VSCBuffer.sz_override       = -1.0f;
	g_VSCBuffer.mult_z_override   = -1.0f;
	g_VSCBuffer.apply_uv_comp     =  g_bEnableVR;
	if (g_bEnableVR) {
		g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
		g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
	}
	else {
		g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
		g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
	}
	// Reduce the scale for GUI elements, except for the HUD
	g_VSCBuffer.viewportScale[3]  = g_fGUIElemsScale;
	// bPreventTransform: false
	g_VSCBuffer.bPreventTransform = 0.0f;
	// Enable/Disable the fixed GUI (default: true)
	g_VSCBuffer.bFullTransform	  = g_bFixedGUI ? 1.0f : 0.0f; // g_bFixedGUI is true by default
	
	// Apply view transform to the HUD to fix it in space. It needs the inverse of the fullViewMat that contains the headtracking pose.
	g_VSMatrixCB.fullViewMat.invert();

    // Apply independent 2D HUD displacement if present. This uses g_HUDDisp (OPT coords)
    // and converts it to the HUD composite space. Guard behind a toggle in case of issues.
    extern Vector3 g_HUDDisp; // declared in Effects.h
    extern bool g_bApply2DHudDisp;
    Matrix4 savedFullViewMat; // saved only if we modify it
    bool bHudDispApplied = false;
    if (g_bApply2DHudDisp)
    {
        Matrix4 hudTransform2D;
        // Convert OPT coords to HUD composite space: swap Y/Z and scale down (same heuristic as hologram)
        hudTransform2D.translate(0.1f * g_HUDDisp.x,
                                 0.1f * g_HUDDisp.z,
                                 0.1f * g_HUDDisp.y);
        // Save and apply
        savedFullViewMat = g_VSMatrixCB.fullViewMat;
        g_VSMatrixCB.fullViewMat = g_VSMatrixCB.fullViewMat * hudTransform2D;
        bHudDispApplied = true;
    }

	// Since the HUD is all rendered on a flat surface, we lose the vrparams that make the 3D object
	// and text float
	g_VSCBuffer.z_override     = g_fFloatingGUIDepth;
	g_VSCBuffer.scale_override = g_fGUIElemsScale;

	g_PSCBuffer.brightness       = 1.0f;
	g_PSCBuffer.bUseCoverTexture = 0;

	// Add the move_regions commands.
	int numCoords = 0;
	{
		for (int i = 0; i < g_DCMoveRegions.numCoords; i++) {
			int region_slot = g_DCMoveRegions.region_slot[i];
			// Skip invalid src slots
			if (region_slot < 0)
				continue;
			// Skip regions if their limits haven't been computed
			if (!g_DCHUDRegions.boxes[region_slot].bLimitsComputed) {
				//log_debug("[DBG] [DC] Skipping move_region command for slot %d", region_slot);
				continue;
			}
			// Fetch the source uv coords:
			g_DCPSCBuffer.src[numCoords] = g_DCHUDRegions.boxes[region_slot].erase_coords;
			// Fetch the destination uv coords:
			g_DCPSCBuffer.dst[numCoords] = g_DCMoveRegions.dst[i];
			numCoords++;
		}
	}
	g_PSCBuffer.DynCockpitSlots = numCoords;

	resources->InitPSConstantBuffer3D(resources->_PSConstantBuffer.GetAddressOf(), &g_PSCBuffer);
	resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
	resources->InitPSConstantBufferDC(resources->_PSConstantBufferDC.GetAddressOf(), &g_DCPSCBuffer);

	UINT stride = sizeof(D3DTLVERTEX);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_HUDVertexBuffer.GetAddressOf(), &stride, &offset);
	resources->InitInputLayout(resources->_inputLayout);
	if (g_bEnableVR)
		resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
	else
		// The original code used _vertexShader:
		resources->InitVertexShader(resources->_vertexShader);
	resources->InitPixelShader(resources->_pixelShaderHUD);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitRasterizerState(resources->_rasterizerState);

	// Temporarily disable ZWrite: we won't need it to display the HUD
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Don't clear the render target, the offscreenBuffer already has the 3D render in it
	// Render the left image
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(), NULL);
	// VIEWPORT-LEFT
	if (g_bEnableVR) {
		if (g_bUseSteamVR)
			viewport.Width = (float)resources->_backbufferWidth;
		else
			viewport.Width = (float)resources->_backbufferWidth / 2.0f;
	}
	else // Non-VR path
		viewport.Width = (float)resources->_backbufferWidth;
	viewport.Height = (float)resources->_backbufferHeight;
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	resources->InitViewport(&viewport);
	// Set the left projection matrix
	g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
	g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
	// The viewMatrix is set at the beginning of the frame
	resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

	// When rendering the map in VR mode, we Resolve() the DC buffer right before we render it
	if (g_bUseSteamVR && g_bMapMode)
	{
		// Copy or resolve the result
		if (g_config.MultisamplingAntialiasingEnabled)
		{
			context->ResolveSubresource(resources->_offscreenAsInputDynCockpit,
				0, resources->_offscreenBufferDynCockpit, 0, BACKBUFFER_FORMAT);
			context->ResolveSubresource(resources->_offscreenAsInputDynCockpitBG,
				0, resources->_offscreenBufferDynCockpitBG, 0, BACKBUFFER_FORMAT);
			context->ResolveSubresource(_deviceResources->_DCTextAsInput,
				0, _deviceResources->_DCTextMSAA, 0, BACKBUFFER_FORMAT);
		}
		else
		{
			context->CopySubresourceRegion(resources->_offscreenAsInputDynCockpit, 0, 0, 0, 0, resources->_offscreenBufferDynCockpit, 0, NULL);
			context->CopySubresourceRegion(resources->_offscreenAsInputDynCockpitBG, 0, 0, 0, 0, resources->_offscreenBufferDynCockpitBG, 0, NULL);
			context->CopySubresourceRegion(resources->_DCTextAsInput, 0, 0, 0, 0, resources->_DCTextMSAA, 0, NULL);
		}

		float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		context->ClearRenderTargetView(resources->_renderTargetViewDynCockpit, bgColor);
		context->ClearRenderTargetView(resources->_renderTargetViewDynCockpitBG, bgColor);
		context->ClearRenderTargetView(resources->_DCTextRTV, bgColor);
	}

	// Set the HUD foreground, background and Text textures:
	ID3D11ShaderResourceView *srvs[3] = {
		resources->_offscreenAsInputDynCockpitSRV.Get(),
		resources->_offscreenAsInputDynCockpitBG_SRV.Get(),
		resources->_DCTextSRV.Get()
	};
	context->PSSetShaderResources(0, 3, srvs);
	// Draw the Left Image
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
	else
		context->Draw(6, 0);

	if (g_bUseSteamVR && g_bMapMode && g_bDumpSSAOBuffers)
	{
		DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"C:\\Temp\\_mapVR.dds");
	}

    if (!g_bEnableVR || g_bUseSteamVR) // Shortcut for the SteamVR and non-VR path
    {
        goto out;
    }

	// Render the right image in SBS mode
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(), NULL);

	// VIEWPORT-RIGHT
	viewport.Width = (float)resources->_backbufferWidth / 2.0f;
	viewport.TopLeftX = 0.0f + viewport.Width;
	viewport.Height = (float)resources->_backbufferHeight;
	viewport.TopLeftY = 0.0f;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	resources->InitViewport(&viewport);
	// Set the right projection matrix
	g_VSMatrixCB.projEye[0] = g_FullProjMatrixRight;
	resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);
	// Draw the Right Image
	//if (RenderHUD)
		context->Draw(6, 0);

out:
    // Restore the old view matrix if we applied the HUD displacement earlier so other draws are unaffected
    if (bHudDispApplied)
        g_VSMatrixCB.fullViewMat = savedFullViewMat;
	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::DrawEnhancedHUDVertices() {
	if (g_bMapMode)
		return;

	this->_deviceResources->BeginAnnotatedEvent(L"DrawEnhancedHUDVertices");

	auto& resources = this->_deviceResources;
	auto& device    = resources->_d3dDevice;
	auto& context   = resources->_d3dDeviceContext;
	D3D11_VIEWPORT viewport;
	HRESULT hr;

	D3D11_BLEND_DESC blendDesc{};
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = TRUE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	hr = resources->InitBlendState(nullptr, &blendDesc);

	// We don't need to clear the current vertex and pixel constant buffers.
	// Since we've just finished rendering 3D, they should contain values that
	// can be reused. So let's just overwrite the values that we need.
	g_VSCBuffer.aspect_ratio     =  g_fAspectRatio;
	g_VSCBuffer.z_override       = -1.0f;
	g_VSCBuffer.sz_override      = -1.0f;
	g_VSCBuffer.mult_z_override  = -1.0f;
	g_VSCBuffer.apply_uv_comp    =  0; //g_bEnableVR;
	g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
	g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;

	// Reduce the scale for GUI elements, except for the HUD
	g_VSCBuffer.viewportScale[3]  = g_fGUIElemsScale;
	// bPreventTransform: false
	g_VSCBuffer.bPreventTransform = 0.0f;
	// Enable/Disable the fixed GUI (default: true)
	g_VSCBuffer.bFullTransform	  = g_bFixedGUI ? 1.0f : 0.0f; // g_bFixedGUI is true by default
	// Since the HUD is all rendered on a flat surface, we lose the vrparams that make the 3D object
	// and text float
	g_VSCBuffer.z_override     = g_fFloatingGUIDepth;
	g_VSCBuffer.scale_override = g_fGUIElemsScale;

	g_PSCBuffer.brightness       = 1.0f;
	g_PSCBuffer.bUseCoverTexture = 0;
	g_PSCBuffer.DynCockpitSlots  = 0;
	g_PSCBuffer.special_control.ExclusiveMask =
		g_EnhancedHUDData.applyDepthOcclusion ? SPECIAL_CONTROL_EHUD_APPLY_DEPTH : 0;

	resources->InitPSConstantBuffer3D(resources->_PSConstantBuffer.GetAddressOf(), &g_PSCBuffer);
	resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
	resources->InitPSConstantBufferDC(resources->_PSConstantBufferDC.GetAddressOf(), &g_DCPSCBuffer);

	UINT stride = sizeof(D3DTLVERTEX);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_HUDVertexBuffer.GetAddressOf(), &stride, &offset);
	resources->InitInputLayout(resources->_inputLayout);
	resources->InitVertexShader(resources->_vertexShader);
	resources->InitPixelShader(resources->_enhancedHudPS);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitRasterizerState(resources->_rasterizerState);

	// Temporarily disable ZWrite: we won't need it to display the HUD
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Don't clear the render target, the offscreenBuffer already has the 3D render in it
	// Render the left image
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(), NULL);
	viewport.Width    = (float)resources->_backbufferWidth;
	viewport.Height   = (float)resources->_backbufferHeight;
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	resources->InitViewport(&viewport);
	// Set the left projection matrix
	g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
	g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
	// The viewMatrix is set at the beginning of the frame
	resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

	// Set the HUD foreground, background and Text textures:
	ID3D11ShaderResourceView *srvs[2] = {
		resources->_depthBufSRV.Get(),
		resources->_enhancedHUDSRV.Get()
	};
	context->PSSetShaderResources(0, 2, srvs);
	context->Draw(6, 0);

	this->_deviceResources->EndAnnotatedEvent();
}

/// <summary>
/// Uses mobileObject->transformMatrix to get the player's craft orientation.
/// When invert=false, the matrix returned maps world OPT coords to viewspace OPT coords
/// When invert=true, the matrix returned maps viewspace OPT coords to world OPT coords
/// World OPT coords in this case look like this:
/// X+ --> Right
/// Y+ --> Up
/// Z+ --> Foward <-- OPT coords normally have Z- mapped to forwards. Set scaleFs to -1
/// to invert Fs
/// </summary>
Matrix4 GetPlayerCraftMatrix(Vector4& Rs, Vector4& Us, Vector4& Fs, float scaleFs, bool invert=false, bool debug=false)
{
	ObjectEntry* object = NULL;
	MobileObjectEntry* mobileObject = NULL;
	Matrix4 H;

	// When Alt+U is pressed, the camera switches to CraftIndex below.
	// During regular flight, CraftIndex == *g_playerIndex, so we can just
	// use CraftIndex in both cases and use its corresponding mobileObject entry.
	// In some cases (if Direct3DDevice::Execute() is never called in a frame,
	// this happens when Ctrl+End is used to hide the HUD and there's no backdrops
	// visible), PlayerDataTable may not provide the correct external camera parameters.
	// In that case, s_bUseExternalCameraState should be set so that we can use the captured
	// camera state instead.
	int16_t craftIndex = g_bUseExternalCameraState ?
		g_externalCameraState.craftIndex :
		(g_playerIndex != nullptr ? PlayerDataTable[*g_playerIndex].Camera.CraftIndex : 0);
	// craftIndex can be -1 (65536) in the hangar and probably in other circumstances too:
	if (craftIndex < 0) craftIndex = 0;

	if (GetCraftInstanceSafe(craftIndex, &object, &mobileObject) != NULL)
	{
		Rs.x = mobileObject->transformMatrix.Right_X / 32768.0f;
		Rs.y = mobileObject->transformMatrix.Right_Y / 32768.0f;
		Rs.z = mobileObject->transformMatrix.Right_Z / 32768.0f;

		Us.x = mobileObject->transformMatrix.Up_X / 32768.0f;
		Us.y = mobileObject->transformMatrix.Up_Y / 32768.0f;
		Us.z = mobileObject->transformMatrix.Up_Z / 32768.0f;

		Fs.x = scaleFs * mobileObject->transformMatrix.Front_X / 32768.0f;
		Fs.y = scaleFs * mobileObject->transformMatrix.Front_Y / 32768.0f;
		Fs.z = scaleFs * mobileObject->transformMatrix.Front_Z / 32768.0f;

		if (!invert)
		{
			H = Matrix4(
				Rs.x, Fs.x, Us.x, 0,
				Rs.y, Fs.y, Us.y, 0,
				Rs.z, Fs.z, Us.z, 0,
				0, 0, 0, 1
			);
		}
		else
		{
			H = Matrix4(
				Rs.x, Rs.y, Rs.z, 0,
				Fs.x, Fs.y, Fs.z, 0,
				Us.x, Us.y, Us.z, 0,
				0, 0, 0, 1
			);
		}

		if (debug)
		{
			log_debug("[DBG] RUF: [%0.3f, %0.3f, %0.3f], [%0.3f, %0.3f, %0.3f], [%0.3f, %0.3f, %0.3f]",
				Rs.x, Rs.y, Rs.z,
				Us.x, Us.y, Us.z,
				Fs.x, Fs.y, Fs.z);
		}
	}

	return H;
}

/*
 * Sets the lights in the constant buffer used in the New Shading System.
 */
/*
 * HDR cubemaps (HDRCubeMap.h): the cubemap's sun replaces XWA's sun, its brightest light: its
 * direction (the shading, RT shadows, shadow maps, clouds), its color and its intensity. Its sky
 * (the ambient light and the reflections) gets the same scale, so they keep the HDR's ratio.
 * UpdateHDRSun() picks them at the start of SetLights().
 */
static int g_iHDRSunLightIdx = -1;      // The XWA light that the cubemap's sun replaces (-1: none)
static Vector4 g_HDRSunWorldDir;        // The cubemap's sun, in XWA's world axes
static Vector3 g_HDRSunColor;           // Its color (linear: the irradiance on a surface facing it)
// What the HDR cubemap's light is multiplied by: its sun, its ambient light (instead of AmbientInt)
// and its reflections (instead of Specular). 0: no HDR cubemap.
static float g_fHDRLightScale = 0.0f;
// The HDR cubemap's sun in the view this frame, for its flare: RenderDefaultBackground() sets it
// with the skybox's own matrix, PrepareHDRSunFlare() reads it. The direction is in the space of the
// skybox's rays (metric: X right, Y up, Z forward).
static bool g_bHDRSunInView = false;
static Vector3 g_HDRSunViewDir;
// True when the HDR cubemap's sun replaces XWA's this frame (UpdateHDRSun())
static bool g_bHDRSunReplacesXWASun = false;
// HDRAmbientIntensity and HDRAmbientSaturation this frame (UpdateHDRSun())
static float g_fHDRAmbientIntensity = 1.0f;
static float g_fHDRAmbientSaturation = 1.0f;

// The mission's settings for the HDR cubemap that's drawn now (its region's, or AllRegions')
struct HDRRegionSettings
{
	float angX = 0, angY = 0, angZ = 0;  // Region<N>RotationX/Y/Z
	float intensity = 1.0f;              // HDRIntensity
	bool  sunEnabled = true;             // HDRSunEnabled
	float ambientIntensity = 1.0f;       // HDRAmbientIntensity
	float ambientSaturation = 1.0f;      // HDRAmbientSaturation
};

// The HDR cubemap that's drawn now, and its settings. nullptr if the cubemap isn't an HDR one, or
// no cubemap is drawn (hangar, hyperspace).
static const HDRCubeMapInfo* GetActiveHDRCubeMap(HDRRegionSettings& set)
{
	if (!g_config.EnableCubeMaps || g_HyperspacePhaseFSM != HS_INIT_ST ||
		(g_playerInHangar != nullptr && *g_playerInHangar))
		return nullptr;
	int region = 0;
	if (RenderCubeMapInThisRegion(&region))
	{
		if (!g_CubeMaps.regionHDR[region])
			return nullptr;
		set.angX = g_CubeMaps.regionAngX[region];
		set.angY = g_CubeMaps.regionAngY[region];
		set.angZ = g_CubeMaps.regionAngZ[region];
		set.intensity = g_CubeMaps.regionHDRIntensity[region];
		set.sunEnabled = g_CubeMaps.regionHDRSunEnabled[region];
		set.ambientIntensity = g_CubeMaps.regionHDRAmbientIntensity[region];
		set.ambientSaturation = g_CubeMaps.regionHDRAmbientSaturation[region];
		return &g_CubeMaps.regionHDRInfo[region];
	}
	if (!g_CubeMaps.bRenderAllRegions || !g_CubeMaps.allRegionsHDR)
		return nullptr;
	set.angX = g_CubeMaps.allRegionsAngX;
	set.angY = g_CubeMaps.allRegionsAngY;
	set.angZ = g_CubeMaps.allRegionsAngZ;
	set.intensity = g_CubeMaps.allRegionsHDRIntensity;
	set.sunEnabled = g_CubeMaps.allRegionsHDRSunEnabled;
	set.ambientIntensity = g_CubeMaps.allRegionsHDRAmbientIntensity;
	set.ambientSaturation = g_CubeMaps.allRegionsHDRAmbientSaturation;
	return &g_CubeMaps.allRegionsHDRInfo;
}

// True when the HDR cubemap's sun replaces XWA's: it has one, and HDRSunEnabled. Then XWA's sun
// and its lens flares aren't drawn (Direct3DDevice.cpp), its light becomes the HDR sun
// (UpdateHDRSun()) and the flare goes on the HDR sun (PrepareHDRSunFlare()). Not with the old skybox
// orientation (use_default_skybox_orientation = 1), which maps the cubemap differently.
static bool HDRSunReplacesXWASun(const HDRCubeMapInfo* hdr, bool sunEnabled)
{
	return hdr != nullptr && hdr->bHasSun && sunEnabled && g_CubeMaps.bUseNewOrientation;
}

bool IsHDRSunReplacingXWASun()
{
	HDRRegionSettings set;
	const HDRCubeMapInfo* hdr = GetActiveHDRCubeMap(set);
	return HDRSunReplacesXWASun(hdr, set.sunEnabled);
}

void ProjectSunDirectionVR(const Vector3& dir, Vector2 uvs[2]); // Direct3DDevice.cpp

// AllRegionsEnableFlare / Region<N>EnableFlare: the mission can turn the sun flare off where its
// cubemap is drawn. Elsewhere (no cubemap in this region), the flare is on.
static bool IsSunFlareEnabledByCubeMap()
{
	if (!g_config.EnableCubeMaps)
		return true;
	int region = 0;
	if (RenderCubeMapInThisRegion(&region))
		return g_CubeMaps.regionEnableFlare[region];
	if (g_CubeMaps.bRenderAllRegions)
		return g_CubeMaps.allRegionsEnableFlare;
	return true;
}

// AllRegionsFlareSize / Region<N>FlareSize: the size of the sun flare where the mission's cubemap
// is drawn (1 elsewhere). 0: no flare.
static float GetSunFlareSizeFromCubeMap()
{
	if (!g_config.EnableCubeMaps)
		return 1.0f;
	int region = 0;
	if (RenderCubeMapInThisRegion(&region))
		return g_CubeMaps.regionFlareSize[region];
	if (g_CubeMaps.bRenderAllRegions)
		return g_CubeMaps.allRegionsFlareSize;
	return 1.0f;
}

/*
 * An HDR cubemap's sun gets the sun flare, instead of XWA's sun (which isn't drawn): where the
 * skybox shows it, with its color. Call it before deciding whether to draw the flare.
 */
static void PrepareHDRSunFlare()
{
	if (!g_bHDRSunInView || g_ShadertoyBuffer.SunFlareCount > 0)
		return;
	HDRRegionSettings set;
	const HDRCubeMapInfo* hdr = GetActiveHDRCubeMap(set);
	if (!HDRSunReplacesXWASun(hdr, set.sunEnabled))
		return;

	const Vector3& d = g_HDRSunViewDir;
	if (g_bUseSteamVR)
	{
		extern Vector2 g_SunEyeUVsVR[MAX_SUN_FLARES][2];
		Vector2* uvs = g_SunEyeUVsVR[0];
		ProjectSunDirectionVR(d, uvs);
		bool bVisible = false;
		for (int eye = 0; eye < 2; eye++)
		{
			if (uvs[eye].x < 0.0f || uvs[eye].x > 1.0f || uvs[eye].y < 0.0f || uvs[eye].y > 1.0f)
				uvs[eye] = Vector2(-10000.0f, -10000.0f); // Not in this eye: no flare there
			else
				bVisible = true;
		}
		if (!bVisible)
			return;
	}
	else if (!g_bEnableVR)
	{
		// The inverse of RenderCubeMap() (ExternalHUDShaderCommon.h): its ray is (p.x, -p.y, FOVscale)
		// with p = (2 * fragCoord - iResolution) / min(iResolution) + (0, y_center), and the
		// flare's SunCoords are fragCoord (pixels)
		if (d.z <= 1e-6f)
			return;
		const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
		const float W = g_fCurScreenWidth, H = g_fCurScreenHeight, m = min(W, H);
		const float px = g_fFOVscale * d.x / d.z;
		const float py = -g_fFOVscale * d.y / d.z - (bExternalView ? 0.0f : g_fYCenter);
		const float X = 0.5f * (px * m + W), Y = 0.5f * (py * m + H);
		if (X < 0.0f || X > W || Y < 0.0f || Y > H)
			return;
		g_ShadertoyBuffer.SunCoords[0].x = X;
		g_ShadertoyBuffer.SunCoords[0].y = Y;
		g_ShadertoyBuffer.SunCoords[0].z = 0.0f;
		g_ShadertoyBuffer.VRmode = 0;
	}
	else
		return; // DirectSBS isn't used

	// The flare's color: the sun's, at full brightness (SunFlareShaderCommon.h tints it with it)
	const float* c = hdr->sunColor;
	const float maxC = max(c[0], max(c[1], c[2]));
	if (maxC <= 0.0f)
		return;
	g_SunColors[0] = { c[0] / maxC, c[1] / maxC, c[2] / maxC, 1.0f };
	g_iSunFlareCount = 1;
	g_ShadertoyBuffer.SunFlareCount = 1;
}

// lightsIntensity: what XWA's suns are multiplied by (pbr_lights_intensity)
static bool UseFilmCamera();
static bool GetFilmCamera(float viewToWorld[3][3], int position[3]);

/// <summary>
/// XWA's world -> the lights' view space (X right, Y up, Z towards the camera), from the
/// rotation XWA draws the backdrops with (g_BackdropTransform, read every frame). The skybox is
/// drawn with it too, so the lights and the sky agree. Films don't always update the camera's yaw
/// and pitch (g_CurrentHeadingViewMatrix), and the camera rebuilt from the drawn objects
/// (GetFilmCamera()) doesn't match every film's camera, but XWA's own rotation does.
/// The skybox maps a view ray d to the cubemap with cubeMapRot * postSwap * B * preSwap, and an
/// XWA direction W to it with -cubeMapRot * postSwap (UpdateHDRSun()), so d = -preSwap * B^-1 * W
/// in the skybox's rays (Z forward): the lights' Z points the other way.
/// </summary>
static Matrix4 BackdropLightMatrix()
{
	Matrix4 inv = g_BackdropTransform;
	inv.invert();
	return Matrix4().scale(1, -1, -1) * inv;
}

static void UpdateHDRSun(float lightsIntensity)
{
	g_iHDRSunLightIdx = -1;
	g_fHDRLightScale = 0.0f;
	g_fHDRAmbientIntensity = 1.0f;
	g_fHDRAmbientSaturation = 1.0f;
	HDRRegionSettings set;
	const HDRCubeMapInfo* hdr = GetActiveHDRCubeMap(set);
	g_bHDRSunReplacesXWASun = HDRSunReplacesXWASun(hdr, set.sunEnabled);
	if (hdr == nullptr)
		return;
	const float intensity = set.intensity;
	g_fHDRAmbientIntensity = set.ambientIntensity;
	g_fHDRAmbientSaturation = set.ambientSaturation;

	// The scale: at HDRIntensity = 1, the sun is as bright as XWA's suns (its luminance is
	// pbr_lights_intensity). A light's color is its irradiance / PI (PBRShadingV2.h), and the SH
	// are irradiance / PI too, so the sky's light keeps its ratio to the sun's. Without a sun,
	// the HDR's own values are used.
	const float* c = hdr->sunColor;
	const float sunLum = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
	g_fHDRLightScale = intensity * lightsIntensity * ((hdr->bHasSun && sunLum > 0.0f) ? PI / sunLum : 1.0f);
	static float s_lastScale = -1.0f, s_lastAmbient = -1.0f, s_lastSaturation = -1.0f;
	if (g_fHDRLightScale != s_lastScale || g_fHDRAmbientIntensity != s_lastAmbient ||
		g_fHDRAmbientSaturation != s_lastSaturation)
	{
		s_lastScale = g_fHDRLightScale;
		s_lastAmbient = g_fHDRAmbientIntensity;
		s_lastSaturation = g_fHDRAmbientSaturation;
		const float a = g_fHDRLightScale * g_fHDRAmbientIntensity * 0.282095f;
		log_debug("[DBG] [CUBE] Light scale %0.3f: HDRIntensity %0.3f, lights intensity %0.3f, sun %0.4f; "
			"the sun's light %0.3f, %0.3f, %0.3f, the sky's average %0.4f, %0.4f, %0.4f "
			"(HDRAmbientIntensity %0.3f, HDRAmbientSaturation %0.3f)",
			g_fHDRLightScale, intensity, lightsIntensity, sunLum,
			g_fHDRLightScale * c[0] / PI, g_fHDRLightScale * c[1] / PI, g_fHDRLightScale * c[2] / PI,
			a * hdr->skySH[0][0], a * hdr->skySH[0][1], a * hdr->skySH[0][2],
			g_fHDRAmbientIntensity, g_fHDRAmbientSaturation);
	}

	const int numLights = min(MAX_XWA_LIGHTS, *s_XwaGlobalLightsCount);
	// HDRSunEnabled = 0 keeps XWA's sun
	if (!g_bHDRSunReplacesXWASun || numLights <= 0)
		return;

	// XWA's sun: its brightest light that's tagged as a sun (TagXWALights()). Light-emitting
	// backdrops (planets, nebulae) can be brighter than the sun. Until the lights are tagged,
	// they're all suns; if none is a sun, the brightest light.
	int idx = -1;
	for (int i = 0; i < numLights; i++)
		if (g_XWALightInfo[i].bIsSun && (idx < 0 || s_XwaGlobalLights[i].Intensity > s_XwaGlobalLights[idx].Intensity))
			idx = i;
	if (idx < 0)
	{
		idx = 0;
		for (int i = 1; i < numLights; i++)
			if (s_XwaGlobalLights[i].Intensity > s_XwaGlobalLights[idx].Intensity)
				idx = i;
	}

	// RenderDefaultBackground() maps XWA's world directions into the cubemap with
	// -cubeMapRot * postSwap: the camera's matrices for the lights include a mirror (XWA's axes are
	// left-handed), so the directions come out reversed. This is the inverse. Both are rotations,
	// and postSwap is its own inverse.
	Matrix4 rotInv = Matrix4().rotateZ(set.angZ) * Matrix4().rotateY(set.angY) * Matrix4().rotateX(set.angX);
	rotInv.transpose();
	const Matrix4 postSwap({ -1,0,0,0,  0,0,-1,0,  0,-1,0,0,  0,0,0,1 });
	const Vector4 sunCube(-hdr->sunDir[0], -hdr->sunDir[1], -hdr->sunDir[2], 0.0f);
	g_HDRSunWorldDir = postSwap * (rotInv * sunCube);
	g_HDRSunWorldDir.w = 0.0f;
	g_HDRSunWorldDir.normalize();
	g_HDRSunColor = Vector3(hdr->sunColor[0], hdr->sunColor[1], hdr->sunColor[2]);
	g_iHDRSunLightIdx = idx;
}

/*
 * Debug sun override (override_game_light_pos = 1 in SSAO.cfg).
 * The first time it's needed, this picks the brightest XWA light (the sun) and copies its
 * world-space direction to g_OverrideLightDir, so the hotkeys start from the game's sun.
 */
static void InitOverrideLight()
{
	const int numLights = min(MAX_XWA_LIGHTS, *s_XwaGlobalLightsCount);
	if (!g_bOverrideLightPos || numLights <= 0)
		return;
	// Pick the sun again if the lights changed, for instance after a region change
	if (g_bOverrideLightInitialized && g_iOverrideLightIdx < numLights)
		return;

	int idx = 0;
	for (int i = 1; i < numLights; i++)
		if (s_XwaGlobalLights[i].Intensity > s_XwaGlobalLights[idx].Intensity)
			idx = i;

	g_iOverrideLightIdx = idx;
	g_OverrideLightDir = Vector4(
		s_XwaGlobalLights[idx].PositionX / 32768.0f,
		s_XwaGlobalLights[idx].PositionY / 32768.0f,
		s_XwaGlobalLights[idx].PositionZ / 32768.0f,
		0.0f);
	g_OverrideLightDir.normalize();
	g_bOverrideLightInitialized = true;
	log_debug("[DBG] [Sun] Overriding light %d, direction: %0.3f, %0.3f, %0.3f",
		idx, g_OverrideLightDir.x, g_OverrideLightDir.y, g_OverrideLightDir.z);
}

/*
 * Returns the world-space direction of XWA's global light idx. When the sun override is
 * enabled, the sun uses g_OverrideLightDir instead. Otherwise this is the game's light.
 */
static Vector4 GetXwaLightDir(int idx)
{
	// An HDR cubemap's sun replaces XWA's
	if (idx == g_iHDRSunLightIdx)
		return g_HDRSunWorldDir;

	if (g_bOverrideLightPos && g_bOverrideLightInitialized && idx == g_iOverrideLightIdx)
		return g_OverrideLightDir;

	return Vector4(
		s_XwaGlobalLights[idx].PositionX / 32768.0f,
		s_XwaGlobalLights[idx].PositionY / 32768.0f,
		s_XwaGlobalLights[idx].PositionZ / 32768.0f,
		0.0f);
}

// True when the deferred pass uses the new PBR shading (ssao_type = PBR_GI). It reads the
// pbr_* versions of ambient, hangar_ambient, HDR_lights_intensity and laser_light_intensity.
// The headlights have their own pass, which keeps using the original settings.
static bool IsPBRShadingV2Active()
{
	return g_SSAO_Type == SSO_PBR && g_bPBRShadingV2 && !g_bEnableHeadLights;
}

// Each step of XWA's brightness option above the lowest adds this much exposure, in stops,
// when pbr_apply_xwa_brightness = 0: the top level (7) is 2^1.75 = 3.4 times brighter.
constexpr float XWA_BRIGHTNESS_STOPS_PER_LEVEL = 0.25f;

/// <summary>
/// The new PBR shading's exposure: pbr_exposure, raised by XWA's brightness option when
/// pbr_apply_xwa_brightness = 0 (the textures don't use it then). The lowest level, the one
/// we recommend, leaves pbr_exposure as it is.
/// </summary>
static float GetPBRExposure()
{
	if (g_bPBRApplyXWABrightness)
		return g_fPBRExposure;
	return g_fPBRExposure * exp2f(XWA_BRIGHTNESS_STOPS_PER_LEVEL * (float)g_iXWABrightnessLevel);
}

// The laser/explosion lights in the new PBR shading (ComputeDynamicLights() in
// PBRAddV2Common.h). Their light never reaches exactly 0, so each light gets a range: past
// it, the light it adds is below DYNAMIC_LIGHT_CUTOFF before the tonemapping (invisible:
// ACES maps such small values to black, and on mid-tones it's below 1/255), and the shader
// skips it there. A light whose range is 0 (a laser past 1000 m, where its depth fade is 0)
// is dropped, and lights at about the same place are merged, so fewer lights are evaluated
// per pixel. Keep the attenuation in sync with ComputeDynamicLights().
static const float DYNAMIC_LIGHT_CUTOFF = 1.0f / 1024.0f;

static float HLSLSmoothStep(float edge0, float edge1, float x)
{
	const float t = min(max((x - edge0) / (edge1 - edge0), 0.0f), 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

// The squared range of a light (view space, meters); 0 when it's too faint to see anywhere.
// P.z is the light's depth (positive away from the camera). intensity and exposure are the
// active shading's (pbr_laser_light_intensity and pbr_exposure, or the legacy ones).
static float GetDynamicLightRangeSqr(const VectorColor& light, float intensity, float exposure)
{
	const float maxColor = max(light.col.x, max(light.col.y, light.col.z));
	const float scale = maxColor * intensity * exposure;
	if (scale <= 0.0f)
		return 0.0f;
	if (light.falloff == 0.0f)
	{
		// Lasers: depthAttenuation / (1 + k * d^2), where depthAttenuation fades with the
		// laser's depth (L_FADEOUT_* in PBRAddV2Common.h)
		const float Z = light.P.z;
		const float depthAttenuation = max(0.15f * HLSLSmoothStep(50.0f, 30.0f, Z),
			0.1f * HLSLSmoothStep(1000.0f, 50.0f, Z));
		const float peak = depthAttenuation * scale;
		if (peak <= DYNAMIC_LIGHT_CUTOFF)
			return 0.0f;
		const float k = g_ShadingSys_PSBuffer.sqr_attenuation;
		return k > 0.0f ? (peak / DYNAMIC_LIGHT_CUTOFF - 1.0f) / k : 1e30f;
	}
	// Explosions and other lights: falloff / d^2
	return max(light.falloff, 0.0f) * scale / DYNAMIC_LIGHT_CUTOFF;
}

// Merges light b into light a when they're point lights of the same kind at about the same
// place (within 1% of their depth, at least 0.5 m): one laser bolt can add several lights.
// The merged light is at their brightness-weighted center, with their summed light.
static bool MergeDynamicLights(VectorColor& a, const VectorColor& b)
{
	if (a.angle != 0.0f || b.angle != 0.0f || (a.falloff == 0.0f) != (b.falloff == 0.0f))
		return false;
	const float dx = a.P.x - b.P.x, dy = a.P.y - b.P.y, dz = a.P.z - b.P.z;
	const float maxDist = max(0.5f, 0.01f * min(fabs(a.P.z), fabs(b.P.z)));
	if (dx * dx + dy * dy + dz * dz > maxDist * maxDist)
		return false;
	// Explosions' light is falloff * color: b's color is rescaled to a's falloff
	const float bScale = (a.falloff > 0.0f) ? b.falloff / a.falloff : 1.0f;
	const float wa = max(a.col.x, max(a.col.y, a.col.z)) * (a.falloff > 0.0f ? a.falloff : 1.0f);
	const float wb = max(b.col.x, max(b.col.y, b.col.z)) * (b.falloff > 0.0f ? b.falloff : 1.0f);
	const float w = wa + wb > 0.0f ? wb / (wa + wb) : 0.5f;
	a.P.x += (b.P.x - a.P.x) * w;
	a.P.y += (b.P.y - a.P.y) * w;
	a.P.z += (b.P.z - a.P.z) * w;
	a.col.x += b.col.x * bScale;
	a.col.y += b.col.y * bScale;
	a.col.z += b.col.z * bScale;
	// Their clouds-only strength (light_cloud_strength), weighted by their brightness
	a.cloudStrength += (b.cloudStrength - a.cloudStrength) * w;
	return true;
}

// All the dynamic lights that SetLights() kept this frame, nearest first, for the light clusters
// (BuildLightClusters()). The first MAX_CB_POINT_LIGHTS also go to g_ShadingSys_PSBuffer.
static DynamicLightGPU g_DynamicLights[MAX_DYNAMIC_LIGHTS];
static int g_iNumDynamicLights = 0;
// The nearest MAX_MARCH_CONES cone lights (their indices in g_DynamicLights, extra[1] = 1): with
// the clouds' light volume, the march evaluates them per step and the volume skips them
static uint32_t g_MarchCones[MAX_MARCH_CONES];
static int g_iNumMarchCones = 0;

// The clouds-only strength (light_cloud_strength) of each light in g_ShadingSys_PSBuffer.LightPoint*
// (SetLights() fills it, RenderClouds() reads it)
static float g_fDynamicLightCloudStrength[MAX_CB_POINT_LIGHTS] = {};

// The cockpit's roll inertia for the VR lights (defined with GetCurrentHeadingViewMatrix())
Matrix4 CockpitRollInertiaMatrixLightsVR();

void SetLights(DeviceResources *resources, float fSSDOEnabled) {
	Vector4 light;
	int i;

	const bool bGunnerTurret = PlayerDataTable[*g_playerIndex].gunnerTurretActive;
	// XWA's world coord system *for this case*:
	// X+: Right
	// Y+: Forwards
	// Z+: Up
	Vector4 Rs, Us, Fs;
	Matrix4 Heading;
	Heading = GetPlayerCraftMatrix(Rs, Us, Fs, 1.0f, false, false); // SetLights()
	// I tried reading the 3x3 matrix from CockpitLook before the roll inertia was applied and putting
	// that in SharedMem in order to fix "dancing RT shadows". Didn't work. Still, this code might be
	// useful later.
#ifdef DISABLED
	if (g_bUseSteamVR)
	{
		const float* h = g_pSharedDataCockpitLook->headRotation;
		const float m[16] = {
			-h[0], h[6], -h[3], 0,
			-h[1], h[7], -h[4], 0,
			-h[2], h[8], -h[5], 0,
			0, 0, 0, 1 };
		H.set(m);
		log_debug_vr(0xFFFFFF, "R:[%0.3f, %0.3f, %0.3f]", Rs.x, Rs.y, Rs.z);
		log_debug_vr(0x10FF10, "R:[%0.3f, %0.3f, %0.3f]", -h[0], -h[1], -h[2]);

		log_debug_vr(0xFFFFFF, "F:[%0.3f, %0.3f, %0.3f]", Fs.x, Fs.y, Fs.z);
		log_debug_vr(0x10FF10, "F:[%0.3f, %0.3f, %0.3f]", h[6], h[7], h[8]);

		log_debug_vr(0xFFFFFF, "U:[%0.3f, %0.3f, %0.3f]", Us.x, Us.y, Us.z);
		log_debug_vr(0x10FF10, "U:[%0.3f, %0.3f, %0.3f]", -h[3], -h[4], -h[5]);
	}
#endif

	// Normally, Y- points forwards in OPT coords, but in this case, Y+ points forwards.
	// So, in this case, we only flip the Z coord to convert to SteamVR coords:
	const static Matrix4 swapFlip({ 1,0,0,0,  0,0,-1,0,  0,1,0,0,  0,0,0,1 });
	Matrix4 Vinv = g_VSMatrixCB.fullViewMat;
	Vinv.invert();

	static int prevMissionIndex = -1;
	//const char* xwaMissionFileName = (const char*)0x06002E8;
	//const int missionFileNameIndex = *(int*)0x06002E4;
	if (*missionIndexLoaded != prevMissionIndex)
	{
		log_debug("[DBG] [MSN] Mission index changed. Previous: %d, New: %d",
			prevMissionIndex, *missionIndexLoaded);
		if (*missionIndexLoaded != 0) // Skirmish missions are index 0
		{
			log_debug("[DBG] [MSN] Mission: %s", xwaMissionFileName);
			std::string mission = xwaMissionFileName;
			int dot = mission.find_last_of('.');
			mission = mission.substr(0, dot) + ".ini";
			log_debug("[DBG] [MSN] Loading ini: %s", mission.c_str());
			auto lines = GetFileLines(mission, "Headlights");
			g_bCurrentMissionUsesHeadLights = GetFileKeyValueInt(lines, "Enabled");
			log_debug("[DBG] [MSN] g_bCurrentMissionUsesHeadLights: %d", g_bCurrentMissionUsesHeadLights);
		}
		else
		{
			// Skirmish mission, disable headlights
			g_bCurrentMissionUsesHeadLights = false;
		}
		prevMissionIndex = *missionIndexLoaded;
	}

	const bool bDS2Mission = (missionIndexLoaded != nullptr) && (*missionIndexLoaded == DEATH_STAR_MISSION_INDEX);
	const bool autoTurnOn = g_bCurrentMissionUsesHeadLights ? false : g_bHeadLightsAutoTurnOn;

	g_bEnableHeadLights = (g_bCurrentMissionUsesHeadLights && !*g_playerInHangar);

	if (autoTurnOn) {
		if (*s_XwaGlobalLightsCount == 0) {
			//log_debug("[DBG] AUTO Turning headlights ON");
			g_bEnableHeadLights = true;
		}
		else {
			//log_debug("[DBG] AUTO Turning headlights OFF");
			g_bEnableHeadLights = false;
		}
	}

	// The new PBR shading has its own light and ambient settings
	const bool bPBRShadingV2 = IsPBRShadingV2Active();
	const float lightsMultiplier = bPBRShadingV2 ? g_fPBRLightsIntensity : g_fHDRLightsMultiplier;

	/*
	if (g_bOverrideLightPos) {
		for (int i = 0; i < 2; i++) {
			light[i].x = g_LightVector[i].x;
			light[i].y = g_LightVector[i].y;
			light[i].z = g_LightVector[i].z;
		}
	}
	else
		ComputeRotationMatrixFromXWAView(light, 2);
	*/

	// Use the heading matrix to move the lights
	//Matrix4 H = GetCurrentHeadingViewMatrix();
	// In skirmish mode, the light with the highest intensity seems to be in index 1 and it matches the 
	// position of the Sun/Nebula. However, in regular missions, the main light source seems to come from
	// index 0 and index 1 is a secondary light like a big planet or nebula or similar.
	// We need to find the light with the highest intensity and use that for SSDO
	float maxIntensity = -1.0;
	int maxIdx = -1, maxLights = min(MAX_XWA_LIGHTS, *s_XwaGlobalLightsCount);
	float cur_ambient = g_ShadingSys_PSBuffer.ambient;
	//if (*s_XwaGlobalLightsCount == 0)
	//	log_debug("[DBG] NO GLOBAL LIGHTS!");
	if (g_bDumpSSAOBuffers) {
		if (missionIndexLoaded != nullptr)
			log_debug("[DBG] [INT] Mission: %d", *missionIndexLoaded);
		else
			log_debug("[DBG] NULL mission index");
		log_debug("[DBG] [INT] current region: %d", PlayerDataTable[*g_playerIndex].currentRegion);
		log_debug("[DBG] s_XwaGlobalLightsCount: %d", *s_XwaGlobalLightsCount);
		//DumpGlobalLights();
	}

	if (g_HyperspacePhaseFSM != HS_HYPER_TUNNEL_ST)
	{
		// XWA's suns get pbr_lights_intensity (lightsMultiplier) below, but not in the DS2 mission
		UpdateHDRSun((g_ShadingSys_PSBuffer.HDREnabled && !bDS2Mission) ? lightsMultiplier : 1.0f);
		InitOverrideLight();
		// While a film plays back (flat mode), the lights turn with XWA's own camera rotation:
		// films don't always update the yaw and pitch that g_CurrentHeadingViewMatrix is made from
		const bool bFilmCamera = !g_bUseSteamVR && !bGunnerTurret && UseFilmCamera() &&
			g_bBackdropTransformCaptured;
		const Matrix4 filmLightMatrix = bFilmCamera ? BackdropLightMatrix() : Matrix4();
		for (int i = 0; i < maxLights; i++)
		{
			Vector4 col;
			float intensity, value;

			// World-space direction. This is the game's light unless the sun override is enabled
			Vector4 xwaLight = GetXwaLightDir(i);

			if (g_bUseSteamVR)
			{
				if (!bGunnerTurret)
				{
					// The cockpit's roll inertia, in the craft's frame (+Y forward here)
					light = Vinv * swapFlip * CockpitRollInertiaMatrixLightsVR() * Heading * xwaLight;
					/*Matrix4 T = Vinv * swapFlip * Heading;
					const float *m = T.get();
					log_debug("[DBG] C::A: %0.3f, %0.3f, %0.3f, B: %0.3f, %0.3f, %0.3f, C: %0.3f, %0.3f, %0.3f",
						m[0], m[4], m[8],
						m[1], m[5], m[9],
						m[2], m[6], m[10]);*/
				}
				else
				{
					Heading = GetCurrentHeadingViewMatrix(false);
					Heading = Matrix4().scale(1, 1, -1) * Heading;

					/*const float *m = Heading.get();
					log_debug("[DBG] T::A: %0.3f, %0.3f, %0.3f, B: %0.3f, %0.3f, %0.3f, C: %0.3f, %0.3f, %0.3f",
						m[0], m[4], m[8],
						m[1], m[5], m[9],
						m[2], m[6], m[10]);*/
					light = Heading * xwaLight;
				}
			}
			else
			{
				// Non-VR path:
				if (bFilmCamera)
				{
					light = filmLightMatrix * xwaLight;
				}
				else if (!bGunnerTurret)
				{
					// Once more we invert Z because normal mapping has Z+ pointing to the camera:
					const static Matrix4 zNeg = Matrix4().scale(1, 1, -1);
					light = zNeg * g_CurrentHeadingViewMatrix * xwaLight;

					// If we look at the elements of zNeg * g_CurrentHeadingViewMatrix, we can create
					// a gunner turret matrix below that has the same elements. That should fix the
					// lighting in that situation.
					// And just for the record, from inspecting this matrix the global coord sys looks like this:
					// X- --> Right
					// Y- --> Up
					// Z- --> Forward
					// And the matrix stores the [Forward, Left, Down] vectors.
					/*Matrix4 T = zNeg * g_CurrentHeadingViewMatrix;
					const float *m = T.get();
					log_debug("[DBG] A: %0.3f, %0.3f, %0.3f, B: %0.3f, %0.3f, %0.3f, C: %0.3f, %0.3f, %0.3f",
						m[0], m[4], m[8],
						m[1], m[5], m[9],
						m[2], m[6], m[10]);*/
				}
				else
				{
					const static Matrix4 swap({ 1,0,0,0,  0,0,1,0,  0,1,0,0,  0,0,0,1 });
					Matrix4 ViewMatrix;
					// This section is copied from the RenderDefaultBackground() method:
					Heading = GetPlayerCraftMatrix(Rs, Us, Fs, 1.0f, true, false);
					GetCockpitViewMatrixSpeedEffect(&ViewMatrix, true);
					ViewMatrix = swap * Heading * swap * ViewMatrix;
					// This section swaps and flips the elements to get the same matrix we
					// see in the regular cockpit path.
					ViewMatrix = swap * ViewMatrix;
					ViewMatrix.transpose();
					ViewMatrix = Matrix4().scale(1, 1, -1) * ViewMatrix;
					/*const float *m = ViewMatrix.get();
					log_debug("[DBG] A: %0.3f, %0.3f, %0.3f, B: %0.3f, %0.3f, %0.3f, C: %0.3f, %0.3f, %0.3f",
						m[0], m[4], m[8],
						m[1], m[5], m[9],
						m[2], m[6], m[10]);*/
					light = ViewMatrix * xwaLight;
				}
			}

			// Forward: -Z, Up: +Y, Right: +X
			//log_debug("[DBG] light, I: %0.3f, [%0.3f, %0.3f, %0.3f]",
			//	s_XwaGlobalLights[i].Intensity, light.x, light.y, light.z);
			g_ShadingSys_PSBuffer.LightVector[i].x = light.x;
			g_ShadingSys_PSBuffer.LightVector[i].y = light.y;
			g_ShadingSys_PSBuffer.LightVector[i].z = light.z;
			g_ShadingSys_PSBuffer.LightVector[i].w = 0.0f;

			col.x = s_XwaGlobalLights[i].ColorR;
			col.y = s_XwaGlobalLights[i].ColorG;
			col.z = s_XwaGlobalLights[i].ColorB;
			col.w = 0.0f;

			// Prevent black suns.
			// Some international languages may cause suns to get a black color if the
			// FGs are messed. This code prevents such black suns, but it's currently
			// disabled because the proper fix is to have a *good* xwa.tab. I leave this
			// here just in case we ever need it again.
			// For testing purposes, install German and try the second region of B5M3.
			/*
			if (g_XWALightInfo[i].bIsSun && (col.x + col.y + col.z) < 0.0001f)
			{
				col = Vector4(1, 1, 1, 0);
			}
			*/

			intensity = s_XwaGlobalLights[i].Intensity;
			// Compute the value: use Luma to approximate it
			value = 0.299f * col.x + 0.587f * col.y + 0.114f * col.z;
			// Normalize the colors if the intensity is above 1
			if (intensity > 1.0f)
				intensity = value;
			else if (g_bApplyXWALightsIntensity)
				// Tone down the current color according to its intensity (?)
				col *= intensity;

			// Change the saturation of the lights. The idea here is that we're
			// using a vector gray = vec3(value) and then computing col - gray, and then
			// we interpolate between col and gray depending on the saturation setting
			col.x = value + g_fXWALightsSaturation * (col.x - value);
			col.y = value + g_fXWALightsSaturation * (col.y - value);
			col.z = value + g_fXWALightsSaturation * (col.z - value);

			// We should not fade the lights while we're in the hangar. The lighting doesn't match
			// the suns anyway.
			float Lightness = g_bFadeLights && !*g_playerInHangar ?
				max(g_fMinLightIntensity, 1.0f - g_ShadowMapVSCBuffer.sm_black_levels[i]) : 1.0f;

			g_ShadingSys_PSBuffer.LightColor[i].x = Lightness * g_fXWALightsIntensity * col.x;
			g_ShadingSys_PSBuffer.LightColor[i].y = Lightness * g_fXWALightsIntensity * col.y;
			g_ShadingSys_PSBuffer.LightColor[i].z = Lightness * g_fXWALightsIntensity * col.z;
			g_ShadingSys_PSBuffer.LightColor[i].w = intensity;

			// Light normalization does not look great in the DS2 mission
			if (g_ShadingSys_PSBuffer.HDREnabled && !bDS2Mission) {
				g_ShadingSys_PSBuffer.LightColor[i].x *= lightsMultiplier;
				g_ShadingSys_PSBuffer.LightColor[i].y *= lightsMultiplier;
				g_ShadingSys_PSBuffer.LightColor[i].z *= lightsMultiplier;
			}

			// Normalize low-intensity lights
			// Do not normalize the lights while parked in the hangar (so that we can see red alert lights)
			// Do not normalize lights when jumping into hyperspace
			if (g_bNormalizeLights && g_XWALightInfo[i].bIsSun && !*g_playerInHangar && g_HyperspacePhaseFSM == HS_INIT_ST)
			{
				Vector3 col;
				col.x = g_ShadingSys_PSBuffer.LightColor[i].x;
				col.y = g_ShadingSys_PSBuffer.LightColor[i].y;
				col.z = g_ShadingSys_PSBuffer.LightColor[i].z;

				// Approx luma
				float value = (col.x + col.y + col.z) / 3.0f;
				if (value < 0.9f)
				{
					if (g_bDumpSSAOBuffers)
						log_debug("[DBG] Normalizing light %d, col:[%0.3f, %0.3f, %0.3f]", i, col.x, col.y, col.z);
					if (!bDS2Mission)
						col = 0.9f * lightsMultiplier * col.normalize();
					else
						col = 0.9f * col.normalize();
					if (g_bDumpSSAOBuffers)
						log_debug("[DBG] New color:[%0.3f, %0.3f, %0.3f]", col.x, col.y, col.z);
					g_ShadingSys_PSBuffer.LightColor[i].x = col.x;
					g_ShadingSys_PSBuffer.LightColor[i].y = col.y;
					g_ShadingSys_PSBuffer.LightColor[i].z = col.z;
					g_ShadingSys_PSBuffer.LightColor[i].w = 1.0f;
				}
			}

			// lights_color (pbr_lights_color in the new PBR shading) tints the lights. It's
			// applied after the normalization, so it isn't undone by it.
			const Vector3 &lightsColor = bPBRShadingV2 ? g_PBRLightsColor : g_LightsColor;
			g_ShadingSys_PSBuffer.LightColor[i].x *= lightsColor.x;
			g_ShadingSys_PSBuffer.LightColor[i].y *= lightsColor.y;
			g_ShadingSys_PSBuffer.LightColor[i].z *= lightsColor.z;

			// An HDR cubemap's sun: its own color and intensity, with the scale of its sky (none
			// of the adjustments above: it's already the light the HDR says). It's the main light.
			if (i == g_iHDRSunLightIdx)
			{
				g_ShadingSys_PSBuffer.LightColor[i].x = g_fHDRLightScale * g_HDRSunColor.x / PI;
				g_ShadingSys_PSBuffer.LightColor[i].y = g_fHDRLightScale * g_HDRSunColor.y / PI;
				g_ShadingSys_PSBuffer.LightColor[i].z = g_fHDRLightScale * g_HDRSunColor.z / PI;
				g_ShadingSys_PSBuffer.LightColor[i].w = 1.0f;
				intensity = FLT_MAX;
			}
			// With an HDR cubemap, the light of a backdrop that's hidden (DisabledBackdrops) is
			// turned off too: the HDR's sky has the scene's light. XWA's suns keep their light
			// when they aren't replaced (HDRSunEnabled = 0).
			else if (g_fHDRLightScale > 0.0f && i < MAX_XWA_LIGHTS && g_XWALightInfo[i].backdropKey >= 0 &&
				IsBackdropDisabled(g_XWALightInfo[i].backdropKey) &&
				(g_bHDRSunReplacesXWASun || !g_XWALightInfo[i].bIsSun))
			{
				g_ShadingSys_PSBuffer.LightColor[i].x = 0.0f;
				g_ShadingSys_PSBuffer.LightColor[i].y = 0.0f;
				g_ShadingSys_PSBuffer.LightColor[i].z = 0.0f;
				intensity = 0.0f;
			}

			// Keep track of the light with the highest intensity
			if (intensity > maxIntensity) {
				maxIntensity = intensity;
				maxIdx = i;
			}

			if (g_bDumpSSAOBuffers)
			{
				log_debug("[DBG] light[%d], I: %0.3f: i: %0.3f, V:[%0.3f, %0.3f, %0.3f], XWACOL: (%0.3f, %0.3f, %0.3f), shader col: (%0.3f, %0.3f, %0.3f)",
					i, s_XwaGlobalLights[i].Intensity, intensity,
					g_ShadingSys_PSBuffer.LightVector[i].x, g_ShadingSys_PSBuffer.LightVector[i].y, g_ShadingSys_PSBuffer.LightVector[i].z,
					s_XwaGlobalLights[i].ColorR, s_XwaGlobalLights[i].ColorG, s_XwaGlobalLights[i].ColorB,
					g_ShadingSys_PSBuffer.LightColor[i].x, g_ShadingSys_PSBuffer.LightColor[i].y, g_ShadingSys_PSBuffer.LightColor[i].z
				);
			}
		}

		if (*g_playerInHangar) {
			// I don't remember why we're forcing 2 lights in the hangar, but removing the
			// next line disables hangar shadow mapping, so they are related somehow; see
			// commit 19d7bd03. The point is that forcing 2 lights may cause "leftover"
			// lights from a mission to cast illumination in the hangar if the mission is
			// terminated by pressing H. To avoid this problem, I'm also forcing the color
			// of the second light to 0 to disable it. That seems to "fix" the leftover
			// lighting.
			maxLights = 2;
			g_ShadingSys_PSBuffer.LightColor[1].x = 0;
			g_ShadingSys_PSBuffer.LightColor[1].y = 0;
			g_ShadingSys_PSBuffer.LightColor[1].z = 0;
		}
		g_ShadingSys_PSBuffer.LightCount  = maxLights;
		g_ShadingSys_PSBuffer.MainLight.x = g_ShadingSys_PSBuffer.LightVector[maxIdx].x;
		g_ShadingSys_PSBuffer.MainLight.y = g_ShadingSys_PSBuffer.LightVector[maxIdx].y;
		g_ShadingSys_PSBuffer.MainLight.z = g_ShadingSys_PSBuffer.LightVector[maxIdx].z;
		g_ShadingSys_PSBuffer.MainColor   = g_ShadingSys_PSBuffer.LightColor[maxIdx];

		// If the headlights are on, then replace the main light with the headlight
		if (g_bEnableHeadLights) {
			Vector4 headLightDir(0.0, 0.0, 1.0, 0.0);
			Vector4 headLightPos(g_HeadLightsPosition.x, g_HeadLightsPosition.y, g_HeadLightsPosition.z, 1.0);
			Matrix4 ViewMatrix;
			if (g_bEnableVR) {
				// Apply the headtracking transform to the ViewMatrix
				ViewMatrix = g_VSMatrixCB.fullViewMat;
				ViewMatrix.invert();
				if (PlayerDataTable[*g_playerIndex].gunnerTurretActive) {
					Matrix4 GunnerMatrix;
					Matrix4 S = Matrix4().scale(1, 1, -1);
					GetGunnerTurretViewMatrixSpeedEffect(&GunnerMatrix);
					ViewMatrix = S * ViewMatrix * S * GunnerMatrix;
				}
				else {
					Matrix4 S = Matrix4().scale(1, 1, -1);
					ViewMatrix = S * g_VSMatrixCB.fullViewMat * S;
				}
			}
			else {
				GetCockpitViewMatrixSpeedEffect(&ViewMatrix, true);
			}

			// We're going to need another vector for the headlights direction... let's shift all
			// the light vectors one spot to the right and place the direction on the first slot
			for (int i = 0; i < maxLights; i++)
				if (i + 1 < MAX_XWA_LIGHTS)
				{
					g_ShadingSys_PSBuffer.LightVector[i + 1] = g_ShadingSys_PSBuffer.LightVector[i];
					g_ShadingSys_PSBuffer.LightColor[i + 1] = g_ShadingSys_PSBuffer.LightColor[i];
				}
			maxLights = min(MAX_XWA_LIGHTS, maxLights + 1);
			// Transform the headlights' direction and position:
			headLightDir = ViewMatrix * headLightDir;
			ViewMatrix.transpose();
			headLightPos = ViewMatrix * headLightPos;
			headLightPos.z = -headLightPos.z; // Shaders expect Z to be negative so that Z+ points towards the camera
			//log_debug("[DBG] headLightDir: %0.3f, %0.3f, %0.3f", headLightDir.x, headLightDir.y, headLightDir.z);
			//log_debug("[DBG] headLightPos: %0.3f, %0.3f, %0.3f", headLightPos.x, headLightPos.y, headLightPos.z);
			g_ShadingSys_PSBuffer.LightVector[0].x = headLightDir.x;
			g_ShadingSys_PSBuffer.LightVector[0].y = headLightDir.y;
			g_ShadingSys_PSBuffer.LightVector[0].z = headLightDir.z;

			// DEBUG: Remove all lights!
			//g_ShadingSys_PSBuffer.LightCount = 0;
			// DEBUG
			g_ShadingSys_PSBuffer.ambient = g_fHeadLightsAmbient;
			g_ShadingSys_PSBuffer.MainLight.x = headLightPos.x;
			g_ShadingSys_PSBuffer.MainLight.y = headLightPos.y;
			g_ShadingSys_PSBuffer.MainLight.z = headLightPos.z;

			g_ShadingSys_PSBuffer.MainColor.x = g_HeadLightsColor.x;
			g_ShadingSys_PSBuffer.MainColor.y = g_HeadLightsColor.y;
			g_ShadingSys_PSBuffer.MainColor.z = g_HeadLightsColor.z;
			g_ShadingSys_PSBuffer.MainColor.w = g_fHeadLightsDistance;

			g_ShadingSys_PSBuffer.headlights_angle_cos = g_fHeadLightsAngleCos;
		}
	}
	else 
	{
		// Hyper tunnel lights
		g_ShadingSys_PSBuffer.LightCount = 2;
		for (int i = 0; i < 2; i++) {
			g_ShadingSys_PSBuffer.LightVector[i].x = g_LightVector[i].x;
			g_ShadingSys_PSBuffer.LightVector[i].y = g_LightVector[i].y;
			g_ShadingSys_PSBuffer.LightVector[i].z = g_LightVector[i].z;

			g_ShadingSys_PSBuffer.LightColor[i].x = g_LightColor[i].x;
			g_ShadingSys_PSBuffer.LightColor[i].y = g_LightColor[i].y;
			g_ShadingSys_PSBuffer.LightColor[i].z = g_LightColor[i].z;
		}
		g_ShadingSys_PSBuffer.MainLight.x = g_ShadingSys_PSBuffer.LightVector[0].x;
		g_ShadingSys_PSBuffer.MainLight.y = g_ShadingSys_PSBuffer.LightVector[0].y;
		g_ShadingSys_PSBuffer.MainLight.z = g_ShadingSys_PSBuffer.LightVector[0].z;
		g_ShadingSys_PSBuffer.MainColor   = g_ShadingSys_PSBuffer.LightColor[0];
	}

	if (g_bEnableLaserLights) {
		// DEBUG
		/*
		g_ShadingSys_PSBuffer.num_lasers = 1;
		g_ShadingSys_PSBuffer.LightPoint[0].x =  g_LaserPointDebug.x;
		g_ShadingSys_PSBuffer.LightPoint[0].y =  g_LaserPointDebug.y;
		g_ShadingSys_PSBuffer.LightPoint[0].z = -g_LaserPointDebug.z;

		g_ShadingSys_PSBuffer.LightPointColor[0].x = 1.0f;
		g_ShadingSys_PSBuffer.LightPointColor[0].y = 0.0f;
		g_ShadingSys_PSBuffer.LightPointColor[0].z = 0.0f;
		*/
		// DEBUG

		//g_LaserList.remove_duplicates();
		// The new PBR shading drops the lights too faint to see and merges the ones at about the
		// same place (see GetDynamicLightRangeSqr()), and so do the legacy PBR and Deferred
		// shading with laser_light_range; otherwise they get the list as it is.
		const bool bLightRanges = bPBRShadingV2 || g_bLegacyLaserLightRange;
		const float rangeIntensity = bPBRShadingV2 ? g_fPBRLaserLightIntensity : g_fLaserLightIntensity;
		const float rangeExposure = bPBRShadingV2 ? GetPBRExposure() : g_fExposure;
		static VectorColor lights[MAX_DYNAMIC_LIGHTS];
		static float rangeSqr[MAX_DYNAMIC_LIGHTS];
		int num_lasers = 0;
		for (i = 0; i < g_LaserList._size; i++) {
			const VectorColor& light = g_LaserList._elems[i];
			if (bLightRanges)
			{
				if (GetDynamicLightRangeSqr(light, rangeIntensity, rangeExposure) <= 0.0f)
					continue;
				bool merged = false;
				for (int j = 0; j < num_lasers && !merged; j++)
					merged = MergeDynamicLights(lights[j], light);
				if (merged)
					continue;
			}
			lights[num_lasers++] = light;
		}
		// The ranges, after merging; 0: no limit
		for (i = 0; i < num_lasers; i++)
			rangeSqr[i] = bLightRanges ? GetDynamicLightRangeSqr(lights[i], rangeIntensity, rangeExposure) : 0.0f;
		// All of them, nearest first, for the light clusters (LightClustersDefs.h)
		g_iNumDynamicLights = num_lasers;
		g_iNumMarchCones = 0;
		for (i = 0; i < num_lasers; i++) {
			DynamicLightGPU& d = g_DynamicLights[i];
			d.posFalloff[0] = lights[i].P.x;
			d.posFalloff[1] = lights[i].P.y;
			d.posFalloff[2] = -lights[i].P.z;
			d.posFalloff[3] = lights[i].falloff;
			d.colorRangeSqr[0] = lights[i].col.x;
			d.colorRangeSqr[1] = lights[i].col.y;
			d.colorRangeSqr[2] = lights[i].col.z;
			d.colorRangeSqr[3] = rangeSqr[i];
			d.dirConeCos[0] = lights[i].dir.x;
			d.dirConeCos[1] = lights[i].dir.y;
			d.dirConeCos[2] = lights[i].dir.z;
			d.dirConeCos[3] = lights[i].angle;
			d.extra[0] = lights[i].cloudStrength;
			d.extra[1] = d.extra[2] = d.extra[3] = 0.0f;
			// extra[1] = 1: a cone that the clouds' march evaluates per step (the volume skips it)
			if (lights[i].angle != 0.0f && g_iNumMarchCones < MAX_MARCH_CONES)
			{
				g_MarchCones[g_iNumMarchCones++] = (uint32_t)i;
				d.extra[1] = 1.0f;
			}
		}
		// The shading system's constant buffer: the first (the nearest) MAX_CB_POINT_LIGHTS
		num_lasers = min(num_lasers, MAX_CB_POINT_LIGHTS);
		g_ShadingSys_PSBuffer.num_lasers = num_lasers;
		for (i = 0; i < num_lasers; i++) {
			// Set the lights from the lasers
			g_ShadingSys_PSBuffer.LightPoint[i].x =  lights[i].P.x;
			g_ShadingSys_PSBuffer.LightPoint[i].y =  lights[i].P.y;
			g_ShadingSys_PSBuffer.LightPoint[i].z = -lights[i].P.z;
			g_ShadingSys_PSBuffer.LightPoint[i].w =  lights[i].falloff;

			g_ShadingSys_PSBuffer.LightPointColor[i].x = lights[i].col.x;
			g_ShadingSys_PSBuffer.LightPointColor[i].y = lights[i].col.y;
			g_ShadingSys_PSBuffer.LightPointColor[i].z = lights[i].col.z;
			// The light's squared range (0: no limit). The new PBR, legacy PBR and Deferred shading
			// read it.
			g_ShadingSys_PSBuffer.LightPointColor[i].w = rangeSqr[i];

			g_ShadingSys_PSBuffer.LightPointDirection[i].x = lights[i].dir.x;
			g_ShadingSys_PSBuffer.LightPointDirection[i].y = lights[i].dir.y;
			g_ShadingSys_PSBuffer.LightPointDirection[i].z = lights[i].dir.z;
			g_ShadingSys_PSBuffer.LightPointDirection[i].w = lights[i].angle;

			g_fDynamicLightCloudStrength[i] = lights[i].cloudStrength;
		}
	}
	else
	{
		g_ShadingSys_PSBuffer.num_lasers = 0;
		g_iNumDynamicLights = 0;
		g_iNumMarchCones = 0;
	}
	
	if (g_bDumpSSAOBuffers) 
	{
		log_debug("[DBG] LightCount: %d, maxIdx: %d", g_ShadingSys_PSBuffer.LightCount, maxIdx);
		for (uint32_t i = 0; i < g_ShadingSys_PSBuffer.LightCount; i++) {
			log_debug("[DBG] light[%d], I: %0.3f: V:[%0.3f, %0.3f, %0.3f], col: (%0.3f, %0.3f, %0.3f)",
				i, g_ShadingSys_PSBuffer.LightColor[i].w,
				g_ShadingSys_PSBuffer.LightVector[i].x, g_ShadingSys_PSBuffer.LightVector[i].y, g_ShadingSys_PSBuffer.LightVector[i].z,
				g_ShadingSys_PSBuffer.LightColor[i].x, g_ShadingSys_PSBuffer.LightColor[i].y, g_ShadingSys_PSBuffer.LightColor[i].z
			);
		}
	}

	// TODO:
	if (bPBRShadingV2)
	{
		g_ShadingSys_PSBuffer.ambient = *g_playerInHangar ? g_fPBRHangarAmbient : g_fPBRAmbient;
		g_ShadingSys_PSBuffer.laser_light_intensity = g_fPBRLaserLightIntensity;
	}
	else
	{
		g_ShadingSys_PSBuffer.ambient = *g_playerInHangar ? g_fHangarAmbient : g_fGlobalAmbient;
		g_ShadingSys_PSBuffer.laser_light_intensity = g_fLaserLightIntensity;
	}
	g_ShadingSys_PSBuffer.ssdo_enabled = fSSDOEnabled;
	g_ShadingSys_PSBuffer.sso_disable = g_bEnableSSAOInShader ? 0.0f : 1.0f;
	g_ShadingSys_PSBuffer.HDREnabled = g_bHDREnabled;
	g_ShadingSys_PSBuffer.HDR_white_point = g_fHDRWhitePoint;
	// The Deferred and PBR shading read the same fields, filled with the active mode's settings
	const Vector3 &ambientColor = bPBRShadingV2 ? g_PBRAmbientColor : g_AmbientColor;
	g_ShadingSys_PSBuffer.exposure_mult = bPBRShadingV2 ? GetPBRExposure() : g_fExposure;
	g_ShadingSys_PSBuffer.ambient_tint[0] = ambientColor.x;
	g_ShadingSys_PSBuffer.ambient_tint[1] = ambientColor.y;
	g_ShadingSys_PSBuffer.ambient_tint[2] = ambientColor.z;
	g_ShadingSys_PSBuffer.albedo_floor = bPBRShadingV2 ? g_fPBRMinAlbedo : g_fMinAlbedo;
	// GTAO: DeferredPass() runs GTAOPass() and binds its buffer when this is set
	g_ShadingSys_PSBuffer.gtao_enabled = (g_bAOEnabled && g_bGTAOEnabled && bPBRShadingV2) ? 1.0f : 0.0f;
	g_ShadingSys_PSBuffer.gtao_scale = g_bGTAOHalfRes ? 2.0f : 1.0f;
	g_ShadingSys_PSBuffer.gtao_coarse_enabled = (g_ShadingSys_PSBuffer.gtao_enabled > 0.5f && g_bGTAOCoarse) ? 1.0f : 0.0f;
	g_ShadingSys_PSBuffer.gtao_debug = (float)g_iGTAODebug;
	// The geometric normals (pbr_geometric_normals): the lighting pass binds them to t28 and the RT
	// shadow mask to t2 when this is set. Direct3DDevice::BeginScene() makes the buffer.
	g_ShadingSys_PSBuffer.geom_normals = (bPBRShadingV2 && resources->_geomNormSRV != nullptr) ? 1.0f : 0.0f;
	g_ShadingSys_PSBuffer.geom_normal_terminator = g_fPBRNormalMapTerminator;
	// TEMPORARY (Ctrl+Alt+T): the RT shadow mask's heat map (non-VR only)
	g_ShadingSys_PSBuffer.rt_debug = (g_iRTDiagMode == 2 && !g_bUseSteamVR && g_bRTEnabled) ? 1.0f : 0.0f;
	g_ShadingSys_PSBuffer.gtao_multibounce = g_bGTAOMultiBounce ? g_fGTAOMultiBounce : 0.0f;
	g_ShadingSys_PSBuffer.gtao_light_occlusion = g_fGTAOLightOcclusion;
	g_ShadingSys_PSBuffer.gtao_cone_spec_occlusion = g_bGTAOConeSpecOcclusion ? 1.0f : 0.0f;
	// The indirect light needs GTAO: DeferredPass() runs BounceLightPass() when this is set
	// It also needs the shader model 5.0 shaders (feature level 11): the gather, and the
	// positions and normals with mips. Only the VR or the non-VR shaders are created, so it
	// checks the ones that GTAOPass() will use.
	g_ShadingSys_PSBuffer.gi_enabled = (g_ShadingSys_PSBuffer.gtao_enabled > 0.5f && g_bPBRGIEnabled &&
		(g_bUseSteamVR ? resources->_gtaoGIPS_VR : resources->_gtaoGIPS) != nullptr &&
		(g_bUseSteamVR ? resources->_giGeomMipsPS_VR : resources->_giGeomMipsPS) != nullptr &&
		resources->_giGeomMipsSRV.Get() != nullptr) ? 1.0f : 0.0f;
	g_ShadingSys_PSBuffer.gi_debug = (float)g_iPBRGIDebug;
	g_ShadingSys_PSBuffer.gi_intensity = g_fPBRGIIntensity;
	// Ctrl+Alt+I turns the emitters' light off: no boost (no light in the bounced light's pass
	// either), and no pass of their own
	g_ShadingSys_PSBuffer.gi_emitter_boost = g_bPBRGIEmittersOn ? g_fPBRGIEmitterBoost : 0.0f;
	g_ShadingSys_PSBuffer.gi_lava_intensity = g_fPBRGILavaIntensity;
	g_ShadingSys_PSBuffer.gi_emitters = (g_bPBRGIEmitters && g_bPBRGIEmittersOn) ? 1.0f : 0.0f;
	g_ShadingSys_PSBuffer.gi_albedo = g_fPBRGIAlbedo;
	g_ShadingSys_PSBuffer.gi_metallicity = g_fPBRGIMetallicity;
	g_ShadingSys_PSBuffer.gi_emitter_scale = (float)g_iPBRGIEmitterScale;
	// The cubemap's ambient light and reflections (only the new PBR shading reads them)
	g_ShadingSys_PSBuffer.env_ambient_mult = g_fPBRCubeMapAmbient;
	g_ShadingSys_PSBuffer.env_specular_mult = g_fPBRCubeMapSpecular;
	g_ShadingSys_PSBuffer.env_debug = (float)g_iPBRCubeMapDebug;
	// Color grading (only the PBR shading reads it)
	g_ShadingSys_PSBuffer.grade_contrast = g_fPBRGradeContrast;
	g_ShadingSys_PSBuffer.grade_saturation = g_fPBRGradeSaturation;
	g_ShadingSys_PSBuffer.grade_shadows[0] = g_PBRGradeShadows.x;
	g_ShadingSys_PSBuffer.grade_shadows[1] = g_PBRGradeShadows.y;
	g_ShadingSys_PSBuffer.grade_shadows[2] = g_PBRGradeShadows.z;
	g_ShadingSys_PSBuffer.grade_highlights[0] = g_PBRGradeHighlights.x;
	g_ShadingSys_PSBuffer.grade_highlights[1] = g_PBRGradeHighlights.y;
	g_ShadingSys_PSBuffer.grade_highlights[2] = g_PBRGradeHighlights.z;
	if (g_bEnableHeadLights) g_ShadingSys_PSBuffer.ambient = cur_ambient;
	resources->InitPSConstantShadingSystem(resources->_shadingSysBuffer.GetAddressOf(), &g_ShadingSys_PSBuffer);
}

// Returns the pixel shader that combines the lighting in the SSDO and Deferred passes
static ID3D11PixelShader* GetDeferredShadingPS(DeviceResources* resources)
{
	if (g_SSAO_Type == SSO_PBR)
	{
		if (g_bPBRShadingV2)
			return g_bUseSteamVR ? resources->_pbrAddV2PS_VR : resources->_pbrAddV2PS;
		return g_bUseSteamVR ? resources->_pbrAddPS_VR : resources->_pbrAddPS;
	}
	return g_bUseSteamVR ? resources->_ssdoAddPS_VR : resources->_ssdoAddPS;
}

void PrimarySurface::SSAOPass(float fZoomFactor) {

	this->_deviceResources->BeginAnnotatedEvent(L"SSAOPass");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	
	// Set the vertex buffer... we probably need another vertex buffer here
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// Opportunity for optimization? Make all draw calls use the same topology?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// Temporarily disable ZWrite: we won't need it for this effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Create a new viewport to render the offscreen buffer as a texture
	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	D3D11_VIEWPORT viewport{};
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width = screen_res_x / fZoomFactor;
	viewport.Height = screen_res_y / fZoomFactor;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	// Set the constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

	// Set the SSAO pixel shader constant buffer
	g_SSAO_PSCBuffer.screenSizeX = g_fCurScreenWidth;
	g_SSAO_PSCBuffer.screenSizeY = g_fCurScreenHeight;
	g_SSAO_PSCBuffer.fn_enable   = g_bFNEnable;
	g_SSAO_PSCBuffer.debug		 = g_bShowSSAODebug;
	g_SSAO_PSCBuffer.enable_dist_fade = (float)g_b3DSkydomePresent;
	resources->InitPSConstantBufferSSAO(resources->_ssaoConstantBuffer.GetAddressOf(), &g_SSAO_PSCBuffer);

	// Set the layout
	context->IASetInputLayout(resources->_mainInputLayout);
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

	// Set the lights and set the Shading System Constant Buffer
	g_ShadingSys_PSBuffer.spec_intensity       = g_bGlobalSpecToggle ? g_fSpecIntensity : 0.0f;
	g_ShadingSys_PSBuffer.spec_bloom_intensity = g_bGlobalSpecToggle ? g_fSpecBloomIntensity : 0.0f;
	SetLights(resources, 0.0f);

	// SSAO Computation, Left Image
	// The pos/depth texture must be resolved to _depthAsInput/_depthAsInputR already
	// Input: _depthBuf, _depthBuf2, _normBuf, _offscreenBuf (resolved here)
	// Output _ssaoBuf, _bentBuf
	{
		// Resolve offscreenBuf
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(
				resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		ID3D11ShaderResourceView *srvs_pass1[3] = {
			resources->_depthBufSRV.Get(),
			resources->_normBufSRV.Get(),
			resources->_offscreenAsInputShaderResourceView
		};
		resources->InitPixelShader(g_bUseSteamVR ? resources->_ssaoPS_VR : resources->_ssaoPS);
		if (!g_bBlurSSAO && g_bShowSSAODebug) {
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetView.Get(),
			};
			context->ClearRenderTargetView(resources->_renderTargetView, bgColor);
			context->OMSetRenderTargets(1, rtvs, NULL);
			context->PSSetShaderResources(0, 3, srvs_pass1);
			if (g_bUseSteamVR)
				context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
			else
				context->Draw(6, 0);
			goto out;
		}
		else {
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewSSAO.Get(),
			};
			context->ClearRenderTargetView(resources->_renderTargetViewSSAO, bgColor);
			context->OMSetRenderTargets(1, rtvs, NULL);
			context->PSSetShaderResources(0, 3, srvs_pass1);
			if (g_bUseSteamVR)
				context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
			else
				context->Draw(6, 0);
		}
	}

	// Setup the constant buffers to upscale the buffers
	// The textures are always going to be g_fCurScreenWidth x g_fCurScreenHeight; but the step
	// size will be twice as big in the next pass due to the downsample, so we have to compensate
	// with a zoom factor:
	float fPixelScale = fZoomFactor;
	g_BloomPSCBuffer.pixelSizeX			= fPixelScale * g_fCurScreenWidthRcp;
	g_BloomPSCBuffer.pixelSizeY			= fPixelScale * g_fCurScreenHeightRcp;
	g_BloomPSCBuffer.amplifyFactor		= 1.0f / fZoomFactor;
	g_BloomPSCBuffer.uvStepSize			= 1.0f;
	g_BloomPSCBuffer.depth_weight		= g_SSAO_PSCBuffer.max_dist;
	resources->InitPSConstantBufferBloom(resources->_bloomConstantBuffer.GetAddressOf(), &g_BloomPSCBuffer);

	// SSAO Blur, Left Image
	// input: _bloomOutput1SRV (with a copy of the ssaoBuf), depthBuf, normBuf
	// output: ssaoBuf
	if (g_bBlurSSAO) {
		resources->InitPixelShader(g_bUseSteamVR ? resources->_ssaoBlurPS_VR : resources->_ssaoBlurPS);
		// Copy the SSAO buffer to bloom1(HDR) -- we'll use it as temp buffer
		// to blur the SSAO buffer
		context->CopyResource(resources->_bloomOutput1, resources->_ssaoBuf);
		context->ClearRenderTargetView(resources->_renderTargetViewSSAO.Get(), bgColor);
		ID3D11ShaderResourceView *srvs[3] = {
				resources->_bloomOutput1SRV.Get(),
				resources->_depthBufSRV.Get(),
				resources->_normBufSRV.Get(),
		};
		
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewSSAO.Get(),
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		context->PSSetShaderResources(0, 3, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	// Final combine, Left Image
	{
		// input: offscreenAsInput (resolved here), bloomMask, ssaoBuf
		// output: offscreenBuf
		// Reset the viewport for the final SSAO combine
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width = screen_res_x;
		viewport.Height = screen_res_y;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);

		ID3D11ShaderResourceView *null_srvs4[4] = { NULL, NULL, NULL, NULL };
		context->PSSetShaderResources(0, 4, null_srvs4);
		// ssaoBuf was bound as an RTV, so let's bind the RTV first to unbind ssaoBuf
		// so that it can be used as an SRV
		ID3D11RenderTargetView *rtvs[5] = {
			resources->_renderTargetView.Get(),
			resources->_renderTargetViewBloomMask.Get(),
			NULL, NULL, NULL,
		};
		context->OMSetRenderTargets(5, rtvs, NULL);
		if (!g_bEnableHeadLights)
			resources->InitPixelShader(resources->_ssaoAddPS);
		else
			resources->InitPixelShader(resources->_headLightsSSAOPS);
		// Resolve offscreenBuf
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
			0, BACKBUFFER_FORMAT);
		context->ResolveSubresource(resources->_backgroundBufferAsInput, 0, resources->_backgroundBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR) {
			context->ResolveSubresource(
				resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			context->ResolveSubresource(
				resources->_backgroundBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_backgroundBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}
		else {
			context->ResolveSubresource(resources->_ReticleBufAsInput, 0, resources->_ReticleBufMSAA,
				0, BACKBUFFER_FORMAT);
		}

		// In map mode, the background is empty, so we'll pass offscreenBuffer for the background SRV instead:
		if (g_bMapMode) context->CopyResource(resources->_backgroundBufferAsInput, resources->_offscreenBufferAsInput);

		ID3D11ShaderResourceView *srvs_pass2[8] = {
			resources->_offscreenAsInputShaderResourceView.Get(), // 0: Color buffer
			resources->_ssaoBufSRV.Get(),                         // 1: SSAO component
			resources->_backgroundBufferSRV.Get(),                // 2: Background buffer
			resources->_ssaoMaskSRV.Get(),                        // 3: SSAO Mask

			resources->_depthBufSRV.Get(),                        // 4: Depth buffer
			resources->_normBufSRV.Get(),                         // 5: Normals
			resources->_ssMaskSRV.Get(),                          // 6: Shading System Mask buffer
			g_ShadowMapping.bEnabled ?                            // 7: The shadow map
				resources->_shadowMapArraySRV.Get() : NULL,
		};
		context->PSSetShaderResources(0, 8, srvs_pass2);

		if (g_bRTEnabled)
		{
			ID3D11ShaderResourceView* srvs[] = {
				resources->_RTBvhSRV.Get(),        // 14
				resources->_RTMatricesSRV.Get(),   // 15
				resources->_RTTLASBvhSRV.Get(),    // 16
				resources->_rtShadowMaskSRV.Get(), // 17
			};
			// Slots 14-17 are used for Raytracing buffers (BLASes, Matrices, TLAS, RTShadowMask)
			context->PSSetShaderResources(14, 4, srvs);
		}

		{
			ID3D11ShaderResourceView* srvs[] = {
				resources->_transp1SRV.Get(), // 18
				resources->_transp2SRV.Get(), // 19
				resources->_ReticleSRV.Get(), // 20
			};
			context->PSSetShaderResources(18, 3, srvs);
		}

		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

out:
	// Restore previous rendertarget, etc
	// TODO: Is this really needed?
	viewport.Width = screen_res_x;
	viewport.Height = screen_res_y;
	resources->InitViewport(&viewport);
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, this->_deviceResources->_renderTargetView.GetAddressOf(),
		this->_deviceResources->_depthStencilViewL.Get());

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::SSDOPass(float fZoomFactor, float fZoomFactor2) {

	this->_deviceResources->BeginAnnotatedEvent(L"SSDOPass");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float x0, y0, x1, y1;

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_SSAO_PSCBuffer.x0 = x0;
	g_SSAO_PSCBuffer.y0 = y0;
	g_SSAO_PSCBuffer.x1 = x1;
	g_SSAO_PSCBuffer.y1 = y1;
	g_SSAO_PSCBuffer.enable_dist_fade = (float)g_b3DSkydomePresent;
	g_ShadingSys_PSBuffer.spec_intensity = g_bGlobalSpecToggle ? g_fSpecIntensity : 0.0f;
	g_ShadingSys_PSBuffer.spec_bloom_intensity = g_bGlobalSpecToggle ? g_fSpecBloomIntensity : 0.0f;

	// Set the vertex buffer... we probably need another vertex buffer here
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// Opportunity for optimization? Make all draw calls use the same topology?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// Temporarily disable ZWrite: we won't need it for this effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	/*
	// Set the proper blending state
	D3D11_BLEND_DESC blendDesc{};
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = TRUE;
	//blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	//blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_COLOR;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_DEST_COLOR;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;

	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
	//blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_DEST_ALPHA;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	resources->InitBlendState(nullptr, &blendDesc);
	*/

	// Create a new viewport to render the offscreen buffer as a texture
	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;
	float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	D3D11_VIEWPORT viewport{};
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width    = screen_res_x / fZoomFactor;
	viewport.Height   = screen_res_y / fZoomFactor;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);
	
	// Set the lights and set the Shading System Constant Buffer
	SetLights(resources, 1.0f);

#ifdef DEATH_STAR
	static float iTime = 0.0f;
	g_DeathStarBuffer.iMouse[0] = 0;
	g_DeathStarBuffer.iMouse[1] = 0;
	g_DeathStarBuffer.iTime = iTime;
	g_DeathStarBuffer.iResolution[0] = g_fCurScreenWidth;
	g_DeathStarBuffer.iResolution[1] = g_fCurScreenHeight;
	resources->InitPSConstantBufferDeathStar(resources->_deathStarConstantBuffer.GetAddressOf(), &g_DeathStarBuffer);
	iTime += 0.1f;
#endif

	// Set the Vertex Shader Constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	// Set the SSDO Pixel Shader constant buffer
	g_SSAO_PSCBuffer.screenSizeX   = g_fCurScreenWidth;
	g_SSAO_PSCBuffer.screenSizeY   = g_fCurScreenHeight;
	g_SSAO_PSCBuffer.amplifyFactor = 1.0f / fZoomFactor;
	g_SSAO_PSCBuffer.fn_enable     = g_bFNEnable;
	g_SSAO_PSCBuffer.moire_offset  = g_fMoireOffsetDir;
	//g_SSAO_PSCBuffer.debug		   = g_bShowSSAODebug;
	resources->InitPSConstantBufferSSAO(resources->_ssaoConstantBuffer.GetAddressOf(), &g_SSAO_PSCBuffer);

	// Set the layout
	context->IASetInputLayout(resources->_mainInputLayout);
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);
	
	// SSDO Direct Lighting, Left Image
	// The pos/depth texture must be resolved to _depthAsInput/_depthAsInputR already
	// Input: _randBuf, _depthBuf, _depthBuf2, _normBuf, _offscreenBuf (resolved here)
	// Output _ssaoBuf, _bentBuf
	{
		// Resolve offscreenBuf
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
			0, BACKBUFFER_FORMAT);
		context->ResolveSubresource(resources->_backgroundBufferAsInput, 0, resources->_backgroundBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR) {
			context->ResolveSubresource(
				resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			context->ResolveSubresource(
				resources->_backgroundBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_backgroundBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}
		else {
			context->ResolveSubresource(resources->_ReticleBufAsInput, 0, resources->_ReticleBufMSAA,
				0, BACKBUFFER_FORMAT);
		}

		ID3D11ShaderResourceView *srvs_pass1[5] = {
			resources->_depthBufSRV.Get(),
			resources->_normBufSRV.Get(),
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_ssaoMaskSRV.Get(),
			resources->_offscreenAsInputBloomMaskSRV.Get(),
		};
		//if (g_SSAO_Type == SSO_BENT_NORMALS)
			//resources->InitPixelShader(resources->_ssdoDirectBentNormalsPS);
			//resources->InitPixelShader(resources->_deathStarPS);
		//else
		resources->InitPixelShader(g_bUseSteamVR ? resources->_ssdoDirectPS_VR : resources->_ssdoDirectPS);
		//resources->InitPixelShader(resources->_ssaoPS); // Should be _ssdoDirectPS; but this will also work here

		//context->ClearRenderTargetView(resources->_renderTargetViewEmissionMask.Get(), black);
		if (g_bShowSSAODebug && !g_bBlurSSAO && !g_bEnableIndirectSSDO) {
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetView.Get(),
				//resources->_renderTargetViewBentBuf.Get(),
				//resources->_renderTargetViewEmissionMask.Get(),
			};
			context->ClearRenderTargetView(resources->_renderTargetView, black);
			//context->ClearRenderTargetView(resources->_renderTargetViewBentBuf, black);
			context->OMSetRenderTargets(1, rtvs, NULL);
			context->PSSetShaderResources(0, 5, srvs_pass1);
			if (g_bUseSteamVR)
				context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
			else
				context->Draw(6, 0);
			goto out1;
		}
		else {
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewSSAO.Get(),
				//resources->_renderTargetViewBentBuf.Get(),
				//resources->_renderTargetViewEmissionMask.Get(),
			};
			context->ClearRenderTargetView(resources->_renderTargetViewSSAO, black);
			//context->ClearRenderTargetView(resources->_renderTargetViewBentBuf, black);
			context->OMSetRenderTargets(1, rtvs, NULL);
			context->PSSetShaderResources(0, 5, srvs_pass1);
			if (g_bUseSteamVR)
				context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
			else
				context->Draw(6, 0);
		}
	}
	
	// Setup the constant buffers to upscale the buffers
	// The textures are always going to be g_fCurScreenWidth x g_fCurScreenHeight; but the step
	// size will be twice as big in the next pass due to the downsample, so we have to compensate
	// with a zoom factor:
	float fPixelScale = fZoomFactor;
	g_BloomPSCBuffer.pixelSizeX			= fPixelScale * g_fCurScreenWidthRcp;
	g_BloomPSCBuffer.pixelSizeY			= fPixelScale * g_fCurScreenHeightRcp;
	g_BloomPSCBuffer.amplifyFactor		= 1.0f / fZoomFactor;
	g_BloomPSCBuffer.uvStepSize			= 1.0f;
	g_BloomPSCBuffer.depth_weight		= g_SSAO_PSCBuffer.max_dist;
	// The SSDO component currently encodes the AO component in the Y channel. If
	// the SSDO buffer is displayed directly, it's hard to understand. So, instead, we
	// have to code the following logic:
	// If SSDO Indirect is disabled, then enable debug mode in the blur shader. This mode
	// returns ssao.xxx so that the SSDO direct component can be visualized properly
	// If SSDO Indirect is enabled, then we can't return ssao.xxx, because that'll wipe
	// out the AO component needed for SSDO Indirect. In that case we just pass along the
	// debug flag directly -- but the SSDO Direct buffer will be unreadable
	if (g_bShowSSAODebug) {
		if (!g_bEnableIndirectSSDO)
			g_BloomPSCBuffer.debug = 1;
		else
			g_BloomPSCBuffer.debug = g_SSAO_PSCBuffer.debug;
	}
	else
		g_BloomPSCBuffer.debug = 0;
	resources->InitPSConstantBufferBloom(resources->_bloomConstantBuffer.GetAddressOf(), &g_BloomPSCBuffer);

	// SSDO Direct Blur, Left Image
	// input: bloomOutput1 (with a copy of the ssaoBuf), depthBuf, bentBufR (with a copy of bentBuf), normBuf
	// output: ssaoBuf, bentBuf
	if (g_bBlurSSAO) 
		for (int i = 0; i < g_iSSAOBlurPasses; i++) {
			resources->InitPixelShader(g_bUseSteamVR ? resources->_ssdoBlurPS_VR : resources->_ssdoBlurPS);
			// Copy the SSAO buffer to offscreenBufferAsInput/bloomOutput1(HDR) -- we'll use it as temp buffer
			// to blur the SSAO buffer
			//context->CopyResource(resources->_offscreenBufferAsInput, resources->_ssaoBuf);
			context->CopyResource(resources->_bloomOutput1, resources->_ssaoBuf);
			//context->CopyResource(resources->_offscreenBufferAsInput, resources->_ssEmissionMask);
			// Here I'm reusing bentBufR as a temporary buffer for bentBuf, in the SteamVR path I'll do
			// the opposite. This is just to avoid having to make a temporary buffer to blur the bent normals.
			//context->CopyResource(resources->_bentBufR, resources->_bentBuf);

			//Clear the destination buffers: the blur will re-populate them
			context->ClearRenderTargetView(resources->_renderTargetViewSSAO.Get(), black);
			//context->ClearRenderTargetView(resources->_renderTargetViewBentBuf.Get(), black);
			ID3D11ShaderResourceView *srvs[3] = {
					//resources->_offscreenAsInputShaderResourceView.Get(), // LDR
					resources->_bloomOutput1SRV.Get(), // HDR
					resources->_depthBufSRV.Get(),
					resources->_normBufSRV.Get(),
					//resources->_bentBufSRV_R.Get(),
					//resources->_offscreenAsInputShaderResourceView.Get(), // emission mask
			};
			if (g_bShowSSAODebug && i == g_iSSAOBlurPasses - 1 && !g_bEnableIndirectSSDO && 	g_SSAO_Type != SSO_BENT_NORMALS) {
				context->ClearRenderTargetView(resources->_renderTargetView, black);
				// DirectX doesn't like mixing MSAA and non-MSAA RTVs. _renderTargetView is MSAA; but renderTargetViewBentBuf is not.
				// If both are set and MSAA is active, nothing gets rendered -- even with a NULL depth stencil.
				// The solution here is to avoid setting the renderTargetViewBentBuf if MSAA is active
				// Alternatively, we could change renderTargetViewBentBuf to be MSAA too, just like I did for ssMaskMSAA, etc; but... eh...
				ID3D11RenderTargetView *rtvs[1] = {
					resources->_renderTargetView.Get(), // resources->_renderTargetViewSSAO.Get(),
					//resources->_useMultisampling ? NULL : resources->_renderTargetViewBentBuf.Get(),
					//resources->_useMultisampling ? NULL : resources->_renderTargetViewEmissionMask.Get(),
				};
				context->OMSetRenderTargets(1, rtvs, NULL);
				context->PSSetShaderResources(0, 3, srvs);
				// DEBUG: Enable the following line to display the bent normals (it will also blur the bent normals buffer
				//context->PSSetShaderResources(0, 1, resources->_bentBufSRV.GetAddressOf());
				// DEBUG: Enable the following line to display the normals
				//context->PSSetShaderResources(0, 1, resources->_normBufSRV.GetAddressOf());
				// DEBUG
				if (g_bUseSteamVR)
					context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
				else
					context->Draw(6, 0);
				goto out1;
			}
			else {
				ID3D11RenderTargetView *rtvs[1] = {
					resources->_renderTargetViewSSAO.Get(),
					//resources->_renderTargetViewBentBuf.Get(),
					//resources->_renderTargetViewEmissionMask.Get(),
				};
				context->OMSetRenderTargets(1, rtvs, NULL);
				context->PSSetShaderResources(0, 3, srvs);
				if (g_bUseSteamVR)
					context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
				else
					context->Draw(6, 0);
			}
		}

	// SSDO Indirect Lighting, Left Image

	// Clear the Indirect SSDO buffer -- we have to do this regardless of whether the indirect
	// illumination is computed or not.
	context->ClearRenderTargetView(resources->_renderTargetViewSSAO_R.Get(), black);

	// The pos/depth texture must be resolved to _depthAsInput/_depthAsInputR already
	// Input: _depthBuf, _depthBuf2, _normBuf, offscreenAsInput (with a copy of _ssaoBuf -- not anymore! Should I fix this?)
	// Output _ssaoBufR
	if (g_bEnableIndirectSSDO)
	{
		resources->InitPixelShader(resources->_ssdoIndirectPS);
		// Set the SSDO pixel shader constant buffer
		//g_SSAO_PSCBuffer.screenSizeX = g_fCurScreenWidth  / fZoomFactor; // Not used in the shader
		//g_SSAO_PSCBuffer.screenSizeY = g_fCurScreenHeight / fZoomFactor; // Not used in the shader
		g_SSAO_PSCBuffer.amplifyFactor  = 1.0f / fZoomFactor;
		g_SSAO_PSCBuffer.amplifyFactor2 = 1.0f / fZoomFactor2;
		g_SSAO_PSCBuffer.moire_offset   = g_fMoireOffsetInd;
		g_SSAO_PSCBuffer.fn_enable      = g_bFNEnable;
		resources->InitPSConstantBufferSSAO(resources->_ssaoConstantBuffer.GetAddressOf(), &g_SSAO_PSCBuffer);

		// Copy the SSAO buffer to offscreenBufferAsInput -- this is the accumulated
		// color + SSDO buffer
		// Not anymore! The accumulation of color + SSDO is now done in the Add shader.
		// What happens if I just send the regular color buffer instead?
		//context->CopyResource(resources->_offscreenBufferAsInput/_bloomOutput1, resources->_ssaoBuf);

		// Resolve offscreenBuf, we need the original color buffer and it may have been overwritten
		// in the previous steps
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(
				resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		ID3D11ShaderResourceView *srvs[3] = {
			resources->_depthBufSRV.Get(),  // FG Depth Buffer
			resources->_normBufSRV.Get(),   // Normal Buffer
			resources->_offscreenAsInputShaderResourceView.Get(), // Color Buffer
			//resources->_ssaoBufSRV.Get(),   // Direct SSDO from the previous pass
		};
		
		// DEBUG
		if (g_bShowSSAODebug && !g_bBlurSSAO && g_bEnableIndirectSSDO) {
			context->ClearRenderTargetView(resources->_renderTargetView, black);
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetView.Get(),
			};
			context->OMSetRenderTargets(1, rtvs, NULL);
		}
		// DEBUG
		else {
			// _renderTargetViewSSAO_R is used for the LEFT eye (and viceversa). THIS IS NOT A BUG
			context->ClearRenderTargetView(resources->_renderTargetViewSSAO_R, black);
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewSSAO_R.Get(),
			};
			context->OMSetRenderTargets(1, rtvs, NULL);
		}
		context->PSSetShaderResources(0, 3, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	// Blur the Indirect SSDO buffer
	if (g_bEnableIndirectSSDO && g_bBlurSSAO) {
		resources->InitPixelShader(g_bUseSteamVR ? resources->_ssdoBlurPS_VR : resources->_ssdoBlurPS);
		for (int i = 0; i < g_iSSAOBlurPasses; i++) {
			// Copy the SSDO Indirect Buffer (ssaoBufR) to offscreenBufferAsInput -- we'll use it as temp buffer
			// to blur the SSAO buffer
			context->CopyResource(resources->_bloomOutput1, resources->_ssaoBufR); // _ssaoBufR is 16bit floating point, so we use bloomOutput as temp buffer
			// Here I'm reusing bentBufR as a temporary buffer for bentBuf, in the SteamVR path I'll do
			// the opposite. This is just to avoid having to make a temporary buffer to blur the bent normals.
			//context->CopyResource(resources->_bentBufR, resources->_bentBuf);
			// Clear the destination buffers: the blur will re-populate them
			context->ClearRenderTargetView(resources->_renderTargetViewSSAO_R.Get(), black);
			ID3D11ShaderResourceView *srvs[3] = {
					//resources->_offscreenAsInputShaderResourceView.Get(), // ssaoBufR
					resources->_bloomOutput1SRV.Get(), // ssaoBufR HDR
					resources->_depthBufSRV.Get(),
					resources->_normBufSRV.Get(),
					//resources->_bentBufSRV_R.Get(),
			};
			if (g_bShowSSAODebug && i == g_iSSAOBlurPasses - 1) {
				context->ClearRenderTargetView(resources->_renderTargetView, black);
				//context->OMSetRenderTargets(1, resources->_renderTargetViewSSAO_R.GetAddressOf(), NULL);
				ID3D11RenderTargetView *rtvs[2] = {
					//resources->_renderTargetViewSSAO_R.Get(),
					resources->_renderTargetView.Get(), // resources->_renderTargetViewBentBuf.Get(),
					NULL,
				};
				context->OMSetRenderTargets(2, rtvs, NULL);
				context->PSSetShaderResources(0, 3, srvs);
				// DEBUG: Enable the following line to display the bent normals (it will also blur the bent normals buffer
				//context->PSSetShaderResources(0, 1, resources->_bentBufSRV.GetAddressOf());
				// DEBUG: Enable the following line to display the normals
				//context->PSSetShaderResources(0, 1, resources->_normBufSRV.GetAddressOf());
				if (g_bUseSteamVR)
					context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
				else
					context->Draw(6, 0);
				goto out1;
			}
			else {
				context->ClearRenderTargetView(resources->_renderTargetViewSSAO_R, black);
				ID3D11RenderTargetView *rtvs[2] = {
					resources->_renderTargetViewSSAO_R.Get(),
					NULL,
				};
				context->OMSetRenderTargets(2, rtvs, NULL);
				context->PSSetShaderResources(0, 3, srvs);
				if (g_bUseSteamVR)
					context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
				else
					context->Draw(6, 0);
			}
		}
	}
	
	// Final combine, Left Image
	{
		// DEBUG: REMOVE LATER: WE DON'T NEED TO SET THIS BUFFER ON EVERY FRAME!
		//g_BloomPSCBuffer.debug = g_SSAO_PSCBuffer.debug;
		//resources->InitPSConstantBufferBloom(resources->_bloomConstantBuffer.GetAddressOf(), &g_BloomPSCBuffer);
		// DEBUG

		// input: offscreenAsInput (resolved here), bloomMask (removed?), ssaoBuf
		// output: offscreenBuf, bloomMask?
		//if (g_SSAO_Type == SSO_BENT_NORMALS)
			//resources->InitPixelShader(resources->_hyperspacePS);
#ifndef DEATH_STAR
			//resources->InitPixelShader(resources->_ssdoAddBentNormalsPS);
#else
			resources->InitPixelShader(resources->_deathStarPS);
#endif
		if (!g_bEnableHeadLights)
		{
			resources->InitPixelShader(GetDeferredShadingPS(resources));
		}
		else
		{
			resources->InitPixelShader(g_bUseSteamVR ? resources->_headLightsPS_VR : resources->_headLightsPS);
		}

		// Reset the viewport for the final SSAO combine
		viewport.TopLeftX	= 0.0f;
		viewport.TopLeftY	= 0.0f;
		viewport.Width		= screen_res_x;
		viewport.Height		= screen_res_y;
		viewport.MaxDepth	= D3D11_MAX_DEPTH;
		viewport.MinDepth	= D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);
		// ssaoBuf was bound as an RTV, so let's bind the RTV first to unbind ssaoBuf
		// so that it can be used as an SRV
		ID3D11RenderTargetView *rtvs[2] = {
			resources->_renderTargetView.Get(),			 // MSAA
			resources->_renderTargetViewBloomMask.Get(), // MSAA
			//NULL, //resources->_renderTargetViewBentBuf.Get(), // DEBUG REMOVE THIS LATER! Non-MSAA
			//NULL, NULL,
		};
		context->OMSetRenderTargets(2, rtvs, NULL);
		// Resolve offscreenBuf
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR) {
			context->ResolveSubresource(
				resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			context->ResolveSubresource(
				resources->_backgroundBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_backgroundBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}
		else {
			context->ResolveSubresource(resources->_ReticleBufAsInput, 0, resources->_ReticleBufMSAA,
				0, BACKBUFFER_FORMAT);
		}

		// In map mode, the background is empty, so we'll pass offscreenBuffer for the background SRV instead:
		if (g_bMapMode) context->CopyResource(resources->_backgroundBufferAsInput, resources->_offscreenBufferAsInput);

		ID3D11ShaderResourceView *srvs_pass2[8] = {
			resources->_offscreenAsInputShaderResourceView.Get(),	// 0: Color buffer
			resources->_ssaoBufSRV.Get(),                           // 1: SSDO Direct Component
			//resources->_ssaoBufSRV_R.Get(),                       // SSDO Indirect
			resources->_backgroundBufferSRV.Get(),                  // 2: Background buffer
			resources->_ssaoMaskSRV.Get(),                          // 3: SSAO Mask

			resources->_depthBufSRV.Get(),                          // 4: Depth buffer
			resources->_normBufSRV.Get(),                           // 5: Normals buffer
			resources->_ssMaskSRV.Get(),                            // 6: Shading System Mask buffer
			g_ShadowMapping.bEnabled ?                              // 7: The shadow map
				resources->_shadowMapArraySRV.Get() : NULL,
		};
		context->PSSetShaderResources(0, 8, srvs_pass2);

		{
			ID3D11ShaderResourceView* srvs[] = {
				resources->_transp1SRV.Get(), // 18
				resources->_transp2SRV.Get(), // 19
				resources->_ReticleSRV.Get(), // 20
			};
			context->PSSetShaderResources(18, 3, srvs);
		}

		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	/*******************************************************************************
	 START PROCESS FOR THE RIGHT EYE, STEAMVR MODE
	 *******************************************************************************/
out1:
	// Restore previous rendertarget, etc
	// TODO: Is this really needed?
	viewport.Width  = screen_res_x;
	viewport.Height = screen_res_y;
	resources->InitViewport(&viewport);
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(),
		resources->_depthStencilViewL.Get());

	this->_deviceResources->EndAnnotatedEvent();
}

/* Regular deferred shading with fake HDR, no SSAO */
// Measures the GPU time of the new PBR lighting pass, including its GTAO passes, when
// pbr_gtao_gpu_timer = 1. The tag is 1 with GTAO and 0 without, so toggling GTAO
// (Ctrl+Alt+J) starts a new reporting window instead of mixing both.
static GPUTimer g_GTAOGPUTimer;

// Sections of the PBR lighting GPU time, see GPUTimer::Mark()
enum GTAOTimerSection
{
	GTAO_TIMER_SETUP,    // Everything before the first pass
	GTAO_TIMER_GTAO,     // GTAO pass
	GTAO_TIMER_DENOISE,  // GTAO denoise pass
	GTAO_TIMER_LIGHTING, // The PBR lighting pass, with the resolves of its inputs
	GTAO_TIMER_COARSE,   // Coarse GTAO and its denoise pass
	GTAO_TIMER_BOUNCE,   // The bounce light pass of the indirect light
	GTAO_TIMER_GATHER,   // The gather pass of the indirect light
	GTAO_TIMER_GI_DENOISE, // The denoise filter of the indirect light
};

// The indirect light's buffers (the bounce light and the gathered light) are at 1 / GI_SCALE
// of the resolution. Keep in sync with GI_SCALE in PBRAddV2Common.h.
static const int GI_SCALE = 4;

// Level 0 of the positions and normals with mips (_giGeomMipsBuf, BuildGIGeomMips()) is at
// 1 / GI_GEOM_SCALE of the resolution: half, like GTAO's half-resolution pass. The other
// passes that read it (the indirect light, the coarse AO) are at this resolution or lower.
// Keep in sync with GI_GEOM_SCALE in GIGeomPacking.h.
static const int GI_GEOM_SCALE = 2;

// The level of _giGeomMipsBuf at 1 / scale of the resolution; -1 at full resolution
static int GetGIGeomLevel(int scale)
{
	if (scale < GI_GEOM_SCALE)
		return -1;
	int level = 0;
	while ((GI_GEOM_SCALE << level) < scale)
		level++;
	return level;
}

// True when GTAO (fine and coarse) reads _giGeomMipsBuf (pbr_gtao_mips): it only exists when
// the indirect light is on (BounceLightPass() builds it before GTAOPass())
static bool IsGTAOMipsActive()
{
	return g_bGTAOMips && g_ShadingSys_PSBuffer.gi_enabled > 0.5f;
}

// True when the emitters' gather reads its distant samples from mips (pbr_gi_emitter_mips)
static bool IsGIEmitterMipsActive()
{
	return g_bPBRGIEmitterMips;
}

// True when the new PBR shading uses GTAO this frame. Call it after SetLights(), which
// decides whether the headlights are on.
static bool IsGTAOActive()
{
	return g_bAOEnabled && g_bGTAOEnabled && IsPBRShadingV2Active();
}

// The buffers of one indirect light gather (RenderGTAO()): the light it gathers from
// (sourceSRV, at 1 / sourceScale of the resolution), its output, and the output of its
// filters (denoise, then the wider blur with blurRadius). With presence, the gather skips the
// pixels with no light nearby, using the source's mips (the emitters' light has them). With
// mips, it reads its distant samples' positions and normals from _giGeomMipsSRV (built by
// BuildGIGeomMips()), samples closer than 2^mipOffset half-resolution pixels excepted; with
// lightMips too, their light from the source's mips.
// The indirect light's temporal filter (GITemporalCommon.h, GIMotion.h), between the gather and
// its filters (RenderGTAO()): it blends this frame's gathered light with last frame's result for
// the same surfaces, found with the candidate motions. One for each GI chain, with its own
// history and settings: the bounce light's (pbr_gi_temporal, pbr_gi_temporal_weight) and the
// emitters' (pbr_gi_emitter_temporal, pbr_gi_emitter_temporal_weight).
// It writes this frame's history buffer (ping-pong; rgb = the light, a = 1 + its depth, see
// GITemporalCommon.h) from the positions, last frame's history and this frame's light, and
// returns it: the filters read it instead of the gathered light. pbr_gi_debug = 7 and 8 show
// the bounce light's validation views instead.
enum GITemporalChain
{
	GI_TEMPORAL_NONE = -1,
	GI_TEMPORAL_BOUNCE = 0,   // History buffers 0 and 1 (_giHistoryBuf)
	GI_TEMPORAL_EMITTERS = 1, // History buffers 2 and 3
};
struct GITemporalHistory
{
	int cur = 0;      // The buffer of the pair written this frame
	int frame = -1;   // The frame it was last written (g_iPresentCounter)
};
static GITemporalHistory s_giHistory[2];

// The history buffer that a chain wrote last (this frame's, once its pass ran)
static ID3D11ShaderResourceView* GITemporalLastSRV(DeviceResources* resources, int chain)
{
	return resources->_giHistorySRV[2 * chain + (1 - s_giHistory[chain].cur)].Get();
}

// True when a chain blends with its history (otherwise its pass only runs for the validation
// views, and passes the light through)
static bool GITemporalAccumulates(int chain)
{
	return chain == GI_TEMPORAL_BOUNCE ? g_bPBRGITemporal :
		(chain == GI_TEMPORAL_EMITTERS ? g_bPBRGIEmitterTemporal : false);
}

// projEyeMatrix[eye] * view matrix, as the VR vertex shader applies them (XwaD3dVertexShaderVR)
static void GIProjView(const GIProjection& p, int eye, float out[16])
{
	Matrix4 M = p.projEye[eye] * (p.bFullTransform >= 0.5f ? p.fullViewMat : p.viewMat);
	memcpy(out, M.get(), 16 * sizeof(float));
}

// This frame's candidate motions, built once for both chains. Logged once a second in
// developer mode (enable_developer_mode) while the frame profiler is on (EnableFrameProfiler in
// ddraw.cfg, Ctrl+Alt+Y).
static const GIMotionCandidates& GetGIMotionCandidates()
{
	static GIMotionCandidates s_candidates = {};
	static int s_frame = -1;
	if (s_frame == g_iPresentCounter)
		return s_candidates;
	s_frame = g_iPresentCounter;
	s_candidates = BuildGIMotionCandidates(g_GIMotionCur, g_GIMotionPrev);

	static ULONGLONG s_lastLog = 0;
	const ULONGLONG now = GetTickCount64();
	if (g_bEnableDeveloperMode && g_FrameProfiler.IsEnabled() && now - s_lastLog >= 1000)
	{
		s_lastLog = now;
		const GIMotionCandidates& c = s_candidates;
		/*log_debug("[DBG] [PROF] [GI] Temporal: bounce %s (weight %0.2f), emitters %s (weight %0.2f); attached %s (%s, sphere at %0.2f, %0.2f, %0.2f m, radius %0.2f m); "
			"world %s (%d static objects, %d agree, chosen at %0.0f m)",
			g_bPBRGITemporal ? "on" : "off", g_fPBRGITemporalWeight,
			g_bPBRGIEmitterTemporal ? "on" : "off", g_fPBRGIEmitterTemporalWeight,
			c.attachedValid ? "valid" : "none",
			g_GIMotionCur.attachedIsCockpit ? "cockpit" : "exterior",
			c.sphere[0], c.sphere[1], c.sphere[2], c.sphere[3],
			c.worldValid ? "valid" : "none", c.staticObjects, c.agreeing, c.worldDistance);*/
		for (int i = 0; i < c.numDisagreements; i++)
		{
			const GIMotionCandidates::Disagreement& d = c.disagreements[i];
			log_debug("[DBG] [PROF] [GI] Temporal: static object %d (species %d) at %0.0f m disagrees: rotation diff %0.5f, translation diff %0.3f m",
				d.objectId, d.species, d.distance, d.rotationDiff, d.translationDiff);
		}
	}
	return s_candidates;
}

// chain: GI_TEMPORAL_BOUNCE or GI_TEMPORAL_EMITTERS; scale: its gather's (1 / resolution)
static ID3D11ShaderResourceView* RenderGITemporal(DeviceResources* resources, int chain, int scale,
	ID3D11ShaderResourceView* currentSRV)
{
	auto& context = resources->_d3dDeviceContext;
	GITemporalHistory& history = s_giHistory[chain];
	const int cur = 2 * chain + history.cur, prev = 2 * chain + (1 - history.cur);
	if (resources->_giHistoryRTV[cur] == nullptr || resources->_giHistorySRV[prev] == nullptr ||
		(g_bUseSteamVR ? resources->_giTemporalPS_VR : resources->_giTemporalPS) == nullptr)
		return currentSRV;
	const GIMotionCandidates& c = GetGIMotionCandidates();

	GITemporalCBuffer cb = {};
	for (int r = 0; r < 3; r++)
		for (int k = 0; k < 4; k++)
		{
			cb.attachedRow[r][k] = (float)c.attached.m[r][k];
			cb.worldRow[r][k] = (float)c.world.m[r][k];
		}
	for (int k = 0; k < 4; k++)
		cb.attachedSphere[k] = c.attachedValid ? (float)c.sphere[k] : 0.0f;
	if (!c.attachedValid)
		cb.attachedSphere[3] = -1.0f;
	cb.worldValid = c.worldValid ? 1.0f : 0.0f;
	// The history is only valid if it was written last frame, with both frames' projections
	cb.historyValid = (history.frame == g_iPresentCounter - 1 && g_GIMotionPrev.proj.valid &&
		g_GIMotionPrev.presentCounter == g_GIMotionCur.presentCounter - 1) ? 1.0f : 0.0f;
	cb.giScale = (float)scale;
	// The validation views are the bounce light's (9, the non-finite values, runs it normally)
	cb.debugMode = (chain == GI_TEMPORAL_BOUNCE && (g_iPBRGIDebug == 7 || g_iPBRGIDebug == 8)) ?
		(float)g_iPBRGIDebug : 0.0f;
	cb.fullSize[0] = (float)resources->_backbufferWidth;
	cb.fullSize[1] = (float)resources->_backbufferHeight;
	const int giW = (resources->_backbufferWidth + scale - 1) / scale;
	const int giH = (resources->_backbufferHeight + scale - 1) / scale;
	cb.histSize[0] = (float)giW;
	cb.histSize[1] = (float)giH;
	cb.depthTolerance = 0.03f;
	cb.vrMode = g_bUseSteamVR ? 1.0f : 0.0f;
	cb.temporalWeight = chain == GI_TEMPORAL_BOUNCE ? g_fPBRGITemporalWeight : g_fPBRGIEmitterTemporalWeight;
	cb.accumulate = GITemporalAccumulates(chain) ? 1.0f : 0.0f;
	const GIProjection& pp = g_GIMotionPrev.proj.valid ? g_GIMotionPrev.proj : g_GIMotionCur.proj;
	const GIProjection& pc = g_GIMotionCur.proj;
	cb.prevProj[0] = pp.projectionValue1; cb.prevProj[1] = pp.projectionDeltaX; cb.prevProj[2] = pp.projectionDeltaY;
	cb.curProj[0] = pc.projectionValue1; cb.curProj[1] = pc.projectionDeltaX; cb.curProj[2] = pc.projectionDeltaY;
	for (int k = 0; k < 4; k++)
	{
		cb.prevViewportScale[k] = pp.viewportScale[k];
		cb.curViewportScale[k] = pc.viewportScale[k];
		cb.prevViewport[k] = pp.viewport[k];
		cb.curViewport[k] = pc.viewport[k];
	}
	for (int eye = 0; eye < 2; eye++)
	{
		GIProjView(pp, eye, cb.prevProjView[eye]);
		GIProjView(pc, eye, cb.curProjView[eye]);
	}
	resources->InitPSConstantBufferGITemporal(&cb);

	D3D11_VIEWPORT viewport{};
	viewport.Width    = (float)giW;
	viewport.Height   = (float)giH;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	ID3D11ShaderResourceView* nullSRVs[3] = { NULL, NULL, NULL };
	context->PSSetShaderResources(0, 3, nullSRVs);
	ID3D11RenderTargetView* rtvs[1] = { resources->_giHistoryRTV[cur].Get() };
	context->OMSetRenderTargets(1, rtvs, NULL);
	ID3D11ShaderResourceView* srvs[3] = {
		resources->_depthBufSRV.Get(),         // 0: The positions
		resources->_giHistorySRV[prev].Get(),  // 1: Last frame's history
		currentSRV,                            // 2: This frame's gathered light
	};
	context->PSSetShaderResources(0, 3, srvs);
	resources->InitPixelShader(g_bUseSteamVR ? resources->_giTemporalPS_VR : resources->_giTemporalPS);
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0);
	else
		context->Draw(6, 0);
	context->PSSetShaderResources(0, 3, nullSRVs);
	context->OMSetRenderTargets(0, nullptr, nullptr);

	// The next frame writes the other buffer, and reads this one
	history.frame = g_iPresentCounter;
	history.cur = 1 - history.cur;
	return resources->_giHistorySRV[cur].Get();
}

struct GIGatherTargets
{
	bool presence;
	bool mips;
	bool lightMips;
	float mipOffset;
	ID3D11ShaderResourceView* sourceSRV;
	float sourceScale;
	ID3D11RenderTargetView* rtv;
	ID3D11ShaderResourceView* srv;
	ID3D11RenderTargetView* denoisedRTV;
	ID3D11ShaderResourceView* denoisedSRV;
	int blurRadius;
	int temporal; // The temporal filter between the gather and the filters (RenderGITemporal()): GI_TEMPORAL_*
};

// Renders one GTAO pass and its denoise filter. The GTAO pass writes to _gtaoBuf, and the
// denoise filter reads it and writes to outputRTV. scale is the fraction of the resolution
// (1, 2 or 4): both passes render to the top-left 1 / scale of their buffers. The denoise
// filter's GPU time goes to denoiseSection (-1: the current section). With gi, the GTAO pass
// also gathers the indirect light from gi->sourceSRV (GTAOGI.hlsl) into gi->rtv, and its
// filters (GIDenoise.hlsl, GIBlur.hlsl) write to gi->denoisedRTV. Without an outputRTV,
// there's no denoise filter for the AO (the indirect light's passes don't use their AO).
static void RenderGTAO(DeviceResources* resources, int scale, float radius, float intensity,
	float minRadiusPx, float maxRadiusPx, int slices, int steps, float angleBiasDeg,
	ID3D11RenderTargetView* outputRTV, int denoiseSection, const GIGatherTargets* gi)
{
	auto& context = resources->_d3dDeviceContext;

	D3D11_VIEWPORT viewport{};
	viewport.Width    = (float)((resources->_backbufferWidth + scale - 1) / scale);
	viewport.Height   = (float)((resources->_backbufferHeight + scale - 1) / scale);
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	GTAOCBuffer cb = {};
	cb.buffer_size[0] = (float)resources->_backbufferWidth;
	cb.buffer_size[1] = (float)resources->_backbufferHeight;
	cb.radius         = radius;
	cb.intensity      = intensity;
	cb.min_radius_px  = minRadiusPx;
	cb.max_radius_px  = max(minRadiusPx, maxRadiusPx);
	cb.slices         = slices;
	cb.steps          = steps;
	cb.falloff        = 0.615f; // XeGTAO's default
	cb.denoise_depth  = 0.05f;  // Neighbors within 5% of the depth are blended
	cb.scale          = (float)scale;
	cb.angle_bias     = angleBiasDeg * DEG2RAD;
	cb.height_bias    = g_fGTAOHeightBias;
	cb.gi_thickness   = g_fPBRGIThickness;
	cb.bounce_scale   = gi != nullptr ? gi->sourceScale : (float)GI_SCALE;
	cb.thickness      = g_fGTAOThickness;
	cb.blur_radius    = gi != nullptr ? (float)gi->blurRadius : 0.0f;
	cb.gi_presence    = (gi != nullptr && gi->presence) ? 1.0f : 0.0f;
	// The positions and normals with mips: the indirect light's filters always read them, and
	// so does GTAO's denoise with pbr_gtao_mips. The distant samples read them in the gathers
	// with gi->mips, and in the coarse GTAO with pbr_gtao_mips. Not in the fine GTAO: its
	// radius is small (at most pbr_gtao_max_radius_px), so its samples are close together and
	// already cache-friendly, and choosing the levels cost more than it saved (measured).
	const bool mips  = gi != nullptr ? gi->mips : (IsGTAOMipsActive() && scale >= 4);
	cb.mips           = mips ? 1.0f : 0.0f;
	cb.mip_offset     = gi != nullptr ? gi->mipOffset : g_fGTAOMipOffset;
	cb.light_mips     = (gi != nullptr && gi->lightMips) ? 1.0f : 0.0f;
	// With the temporal filter, the gather's noise pattern changes every frame (a permutation of
	// the 4x4 Bayer values: every 4x4 block still has all 16), so successive frames sample other
	// directions and the history accumulates them
	cb.noise_offset   = (gi != nullptr && gi->temporal != GI_TEMPORAL_NONE && GITemporalAccumulates(gi->temporal)) ?
		(float)((g_iPresentCounter * 7) & 15) : 0.0f;
	cb.geom_level     = (gi != nullptr || IsGTAOMipsActive()) ? (float)GetGIGeomLevel(scale) : -1.0f;
	resources->InitPSConstantBufferGTAO(&cb);

	// GTAO
	{
		// The indirect light's gather (GTAOGI.hlsl) only outputs the indirect light
		ID3D11RenderTargetView* rtvs[1] = { gi != nullptr ? gi->rtv : resources->_gtaoRTV.Get() };
		context->OMSetRenderTargets(1, rtvs, NULL);
		ID3D11ShaderResourceView* srvs[4] = {
			resources->_depthBufSRV.Get(),          // 0: Position buffer
			resources->_normBufSRV.Get(),           // 1: Normals buffer
			gi != nullptr ? gi->sourceSRV : NULL,   // 2: The light to gather (indirect light)
			mips ? resources->_giGeomMipsSRV.Get()  // 3: The positions and normals with mips
				: NULL,
		};
		context->PSSetShaderResources(0, 4, srvs);
		if (gi)
			resources->InitPixelShader(g_bUseSteamVR ? resources->_gtaoGIPS_VR : resources->_gtaoGIPS);
		else if (g_bGTAOBitmaskAO)
			resources->InitPixelShader(g_bUseSteamVR ? resources->_gtaoBitmaskPS_VR : resources->_gtaoBitmaskPS);
		else
			resources->InitPixelShader(g_bUseSteamVR ? resources->_gtaoPS_VR : resources->_gtaoPS);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0);
		else
			context->Draw(6, 0);
	}

	// Denoise
	if (outputRTV != nullptr)
	{
		g_GTAOGPUTimer.Mark(context, denoiseSection);
		ID3D11RenderTargetView* rtvs[1] = { outputRTV };
		context->OMSetRenderTargets(1, rtvs, NULL);
		ID3D11ShaderResourceView* srvs[3] = {
			resources->_gtaoSRV.Get(),     // 0: GTAO buffer
			resources->_depthBufSRV.Get(), // 1: Position buffer
			cb.geom_level >= 0.0f ?        // 2: The positions with mips (pbr_gtao_mips)
				resources->_giGeomMipsSRV.Get() : NULL,
		};
		context->PSSetShaderResources(0, 3, srvs);
		resources->InitPixelShader(g_bUseSteamVR ? resources->_gtaoDenoisePS_VR : resources->_gtaoDenoisePS);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0);
		else
			context->Draw(6, 0);
	}

	// The indirect light's temporal filter: its filters below read the accumulated light
	ID3D11ShaderResourceView* giFilterInput = gi != nullptr ? gi->srv : nullptr;
	if (gi != nullptr && gi->temporal != GI_TEMPORAL_NONE)
	{
		resources->BeginAnnotatedEvent(gi->temporal == GI_TEMPORAL_BOUNCE ? L"GITemporalPass" : L"GIEmitterTemporalPass");
		giFilterInput = RenderGITemporal(resources, gi->temporal, scale, gi->srv);
		resources->EndAnnotatedEvent();
		resources->InitPSConstantBufferGTAO(&cb);
	}

	// The indirect light's denoise filter: the same 4x4 depth-aware average, for colors
	if (gi)
	{
		g_GTAOGPUTimer.Mark(context, GTAO_TIMER_GI_DENOISE);
		ID3D11RenderTargetView* rtvs[1] = { gi->denoisedRTV };
		context->OMSetRenderTargets(1, rtvs, NULL);
		ID3D11ShaderResourceView* srvs[3] = {
			giFilterInput,                   // 0: Indirect light
			resources->_giGeomMipsSRV.Get(), // 1: Positions and normals with mips
			NULL,
		};
		context->PSSetShaderResources(0, 3, srvs);
		resources->InitPixelShader(g_bUseSteamVR ? resources->_giDenoisePS_VR : resources->_giDenoisePS);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0);
		else
			context->Draw(6, 0);

		// The wider filter (GIBlurCommon.h): a separable Gaussian, horizontal into _gtaoBuf
		// (nothing reads it after the GTAO passes), then vertical back into gi->denoisedRTV.
		// Its GPU time is in the same section as the denoise filter.
		if (gi->blurRadius > 0)
		{
			resources->InitPixelShader(g_bUseSteamVR ? resources->_giBlurPS_VR : resources->_giBlurPS);
			// Wide blurs read every other pixel (the step is the length of the direction, see
			// GIBlurCommon.h): the result looks the same, for about half the reads
			const float blurStep = gi->blurRadius > 6 ? 2.0f : 1.0f;
			for (int pass = 0; pass < 2; pass++)
			{
				cb.blur_dir[0] = pass == 0 ? blurStep : 0.0f;
				cb.blur_dir[1] = pass == 0 ? 0.0f : blurStep;
				resources->InitPSConstantBufferGTAO(&cb);
				ID3D11RenderTargetView* blurRTVs[1] = {
					pass == 0 ? resources->_gtaoRTV.Get() : gi->denoisedRTV };
				// Unbind the inputs first, so the previous pass's output can be bound as a target
				ID3D11ShaderResourceView* nullBlurSRVs[3] = { NULL, NULL, NULL };
				context->PSSetShaderResources(0, 3, nullBlurSRVs);
				context->OMSetRenderTargets(1, blurRTVs, NULL);
				ID3D11ShaderResourceView* blurSRVs[3] = {
					pass == 0 ? gi->denoisedSRV : resources->_gtaoSRV.Get(),                  // 0: Indirect light
					resources->_giGeomMipsSRV.Get(),                                           // 1: Positions and normals with mips
					NULL,
				};
				context->PSSetShaderResources(0, 3, blurSRVs);
				if (g_bUseSteamVR)
					context->DrawInstanced(6, 2, 0, 0);
				else
					context->Draw(6, 0);
			}
		}
	}

	ID3D11ShaderResourceView* nullSRVs[4] = { NULL, NULL, NULL, NULL };
	context->PSSetShaderResources(0, 4, nullSRVs);
}

// The positions and normals of the indirect light's passes, with mips (GIGeomMipsCommon.h):
// the GI filters read them at their resolution, and the emitters' gather reads its distant
// samples from them (pbr_gi_emitter_mips). Level 0 is at 1 / scale of the resolution, from
// the full-resolution buffers; each other level is from the one above. The caller sets the
// vertex shader, the vertex buffer and the states, like for the other full-screen passes.
static void BuildGIGeomMips(DeviceResources* resources, int scale)
{
	auto& context = resources->_d3dDeviceContext;
	resources->InitPixelShader(g_bUseSteamVR ? resources->_giGeomMipsPS_VR : resources->_giGeomMipsPS);

	int inputW = resources->_backbufferWidth, inputH = resources->_backbufferHeight;
	int outputW = (inputW + scale - 1) / scale, outputH = (inputH + scale - 1) / scale;
	for (int level = 0; level < DeviceResources::GI_GEOM_MIP_LEVELS; level++)
	{
		GTAOCBuffer cb = {};
		cb.buffer_size[0] = (float)inputW; // The input's size
		cb.buffer_size[1] = (float)inputH;
		cb.scale = level == 0 ? (float)scale : 1.0f; // 1: from the level above, in 2x2 blocks
		resources->InitPSConstantBufferGTAO(&cb);

		D3D11_VIEWPORT viewport{};
		viewport.Width    = (float)outputW;
		viewport.Height   = (float)outputH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);

		// Unbind the level above first: it was the previous level's target
		ID3D11ShaderResourceView* nullSRVs[3] = { NULL, NULL, NULL };
		context->PSSetShaderResources(0, 3, nullSRVs);
		ID3D11RenderTargetView* rtvs[1] = { resources->_giGeomMipRTVs[level].Get() };
		context->OMSetRenderTargets(1, rtvs, NULL);
		ID3D11ShaderResourceView* srvs[3] = {
			resources->_depthBufSRV.Get(),                                          // 0: Position buffer
			resources->_normBufSRV.Get(),                                           // 1: Normals buffer
			level > 0 ? resources->_giGeomMipSRVs[level - 1].Get() : NULL,          // 2: The level above
		};
		context->PSSetShaderResources(0, 3, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0);
		else
			context->Draw(6, 0);

		inputW = outputW;
		inputH = outputH;
		outputW = max(1, (outputW + 1) / 2);
		outputH = max(1, (outputH + 1) / 2);
	}
	context->OMSetRenderTargets(0, nullptr, nullptr);
	ID3D11ShaderResourceView* nullSRVs[3] = { NULL, NULL, NULL };
	context->PSSetShaderResources(0, 3, nullSRVs);
}

/*
 * GTAO: ambient occlusion and bent normals for the new PBR shading (ssao_type = PBR_GI).
 * Two full-screen passes: GTAO (position + normal buffers -> _gtaoBuf) and a 4x4 denoise
 * filter (_gtaoBuf -> _gtaoBufDenoised). DeferredPass() binds _gtaoBufDenoised to t1.
 * With pbr_gtao_coarse = 1, the same two passes run again at quarter resolution with a
 * larger radius (-> _gtaoCoarseBuf, bound to t8). See GTAOCommon.h and
 * GTAODenoiseCommon.h.
 */
/*
 * The bounce light pass of the indirect light (pbr_gi_enabled): the diffuse light that each
 * surface sends back out, at a quarter of the resolution (GI_SCALE), into _bounceLightBuf
 * (bound to t9 for the lighting pass). The gather only reads it at scattered sample points,
 * so it doesn't need more. See the GI_BOUNCE_LIGHT_PASS entry point in PBRAddV2Common.h. It runs
 * before GTAO, which will gather it (step 2 of c:\temp\ssilvb-plan.md). It sets its own
 * render target, viewport, shader and blend state, like GTAOPass().
 */
void PrimarySurface::BounceLightPass()
{
	this->_deviceResources->BeginAnnotatedEvent(L"BounceLightPass");

	auto& resources = this->_deviceResources;
	auto& context = resources->_d3dDeviceContext;

	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// The pass replaces the contents of its buffer, so blending must be off (see GTAOPass())
	ComPtr<ID3D11BlendState> prevBlendState;
	FLOAT prevBlendFactor[4];
	UINT prevSampleMask;
	context->OMGetBlendState(prevBlendState.GetAddressOf(), prevBlendFactor, &prevSampleMask);
	D3D11_BLEND_DESC blendDesc{};
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = FALSE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	resources->InitBlendState(nullptr, &blendDesc);

	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

	// At a quarter of the resolution, like the gather
	const int scale = GI_SCALE;
	D3D11_VIEWPORT viewport{};
	viewport.Width    = (float)((resources->_backbufferWidth + scale - 1) / scale);
	viewport.Height   = (float)((resources->_backbufferHeight + scale - 1) / scale);
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	ID3D11RenderTargetView* rtvs[1] = { resources->_bounceLightRTV.Get() };
	context->OMSetRenderTargets(1, rtvs, NULL);

	// The color buffer. The lighting pass uses this resolve too (it skips its own with the
	// indirect light): nothing renders to the color buffer in between.
	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
		0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

	ID3D11ShaderResourceView* srvs[8] = {
		resources->_offscreenAsInputShaderResourceView.Get(), // 0: Color buffer
		NULL, NULL,
		resources->_ssaoMaskSRV.Get(),                        // 3: SSAO Mask
		resources->_depthBufSRV.Get(),                        // 4: Depth buffer
		resources->_normBufSRV.Get(),                         // 5: Normals buffer
		resources->_ssMaskSRV.Get(),                          // 6: Shading System buffer
		g_ShadowMapping.bEnabled ?                            // 7: The shadow map
			resources->_shadowMapArraySRV.Get() : NULL,
	};
	context->PSSetShaderResources(0, 8, srvs);
	if (g_ShadowMapping.bEnabled)
		context->PSSetSamplers(7, 1, resources->_shadowPCFSamplerState.GetAddressOf());
	if (g_bRTEnabled)
	{
		ID3D11ShaderResourceView* rtSRVs[] = {
			resources->_RTBvhSRV.Get(),        // 14
			resources->_RTMatricesSRV.Get(),   // 15
			resources->_RTTLASBvhSRV.Get(),    // 16
			resources->_rtShadowMaskSRV.Get(), // 17
		};
		context->PSSetShaderResources(14, 4, rtSRVs);
		// The filtered soft shadows (t24), see DeferredPass()
		ID3D11ShaderResourceView* softShadowSRV[1] = {
			g_ShadingSys_PSBuffer.gi_filtered_shadow > 0.5f ? resources->_rtSoftShadowSRV.Get() : NULL };
		context->PSSetShaderResources(24, 1, softShadowSRV);
	}

	resources->InitPixelShader(g_bUseSteamVR ? resources->_giBounceLightPS_VR : resources->_giBounceLightPS);
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0);
	else
		context->Draw(6, 0);

	// The emitters' light (pbr_gi_emitters, GIEmitters.hlsl), at 1 / pbr_gi_emitter_scale of the
	// resolution, into _emittersBuf. It reads the same color and shading-system buffers.
	if (g_ShadingSys_PSBuffer.gi_emitters > 0.5f)
	{
		const int emitterScale = g_iPBRGIEmitterScale;
		viewport.Width  = (float)((resources->_backbufferWidth + emitterScale - 1) / emitterScale);
		viewport.Height = (float)((resources->_backbufferHeight + emitterScale - 1) / emitterScale);
		resources->InitViewport(&viewport);
		ID3D11RenderTargetView* emitterRTVs[1] = { resources->_emittersRTV.Get() };
		// Cleared, so the part outside the viewport (at a quarter of the resolution) doesn't
		// leave old light in the mips
		const float black[4] = { 0, 0, 0, 0 };
		context->ClearRenderTargetView(resources->_emittersRTV, black);
		context->OMSetRenderTargets(1, emitterRTVs, NULL);
		resources->InitPixelShader(g_bUseSteamVR ? resources->_giEmittersPS_VR : resources->_giEmittersPS);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0);
		else
			context->Draw(6, 0);
		// Its mips, for the emitter gather's test (GTAOCommon.h)
		context->OMSetRenderTargets(0, nullptr, nullptr);
		context->GenerateMips(resources->_emittersSRV);
	}

	// The positions and normals with mips, for the GI filters and the emitters' gather
	BuildGIGeomMips(resources, GI_GEOM_SCALE);

	ID3D11ShaderResourceView* nullSRVs[8] = {};
	context->PSSetShaderResources(0, 8, nullSRVs);
	context->OMSetBlendState(prevBlendState.Get(), prevBlendFactor, prevSampleMask);

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::GTAOPass()
{
	this->_deviceResources->BeginAnnotatedEvent(L"GTAOPass");

	auto& resources = this->_deviceResources;
	auto& context = resources->_d3dDeviceContext;

	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// The GTAO passes replace the contents of their buffers, so blending must be off: with
	// the alpha blending that earlier passes leave on, each pass was mixed with the old
	// contents of its buffer. The previous blend state is restored at the end, since the
	// lighting pass relies on it.
	ComPtr<ID3D11BlendState> prevBlendState;
	FLOAT prevBlendFactor[4];
	UINT prevSampleMask;
	context->OMGetBlendState(prevBlendState.GetAddressOf(), prevBlendFactor, &prevSampleMask);
	D3D11_BLEND_DESC blendDesc{};
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = FALSE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	resources->InitBlendState(nullptr, &blendDesc);

	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

	// GTAO, at full or half resolution
	g_GTAOGPUTimer.Mark(context, GTAO_TIMER_GTAO);
	RenderGTAO(resources, g_bGTAOHalfRes ? 2 : 1, g_fGTAORadius, g_fGTAOIntensity,
		g_fGTAOMinRadiusPx, g_fGTAOMaxRadiusPx, g_iGTAOSlices, g_iGTAOSteps, g_fGTAOAngleBias,
		resources->_gtaoDenoisedRTV.Get(), GTAO_TIMER_DENOISE, nullptr);

	// Coarse GTAO, at quarter resolution with a larger radius, for the broad occlusion of
	// large structures. It reuses _gtaoBuf, which the fine pass doesn't need anymore. It has
	// its own slices and steps: with fewer pixels, it can afford more samples per pixel.
	if (g_bGTAOCoarse)
	{
		g_GTAOGPUTimer.Mark(context, GTAO_TIMER_COARSE);
		RenderGTAO(resources, 4, g_fGTAOCoarseRadius, g_fGTAOCoarseIntensity,
			g_fGTAOCoarseMinRadiusPx, g_fGTAOCoarseMaxRadiusPx, g_iGTAOCoarseSlices, g_iGTAOCoarseSteps,
			g_fGTAOCoarseAngleBias, resources->_gtaoCoarseRTV.Get(), -1, nullptr);
	}

	// The indirect light: it gathers the bounce light (BounceLightPass()) into _giBuf, at a
	// quarter of the resolution, with its own radius. Bounced light comes from surfaces much
	// farther away than the AO's occluders: the max radius is a fraction of the screen
	// height, so it covers the same part of the screen at any resolution. Its AO goes to
	// _gtaoBuf, which nothing reads after the passes above.
	if (g_ShadingSys_PSBuffer.gi_enabled > 0.5f)
	{
		g_GTAOGPUTimer.Mark(context, GTAO_TIMER_GATHER);
		const float maxRadiusPx = g_fPBRGIMaxRadius * (float)resources->_backbufferHeight;
		const GIGatherTargets bounce = {
			false, // The bounced light is everywhere
			g_bPBRGIMips, // Its samples reach far: their positions from the mips (pbr_gi_mips)
			false, // Its light has no mips: it's already at a quarter of the resolution
			g_fPBRGIMipOffset,
			resources->_bounceLightSRV.Get(), (float)GI_SCALE,
			resources->_giRTV.Get(), resources->_giSRV.Get(),
			resources->_giDenoisedRTV.Get(), resources->_giDenoisedSRV.Get(),
			g_iPBRGIBlurRadius,
			// The temporal filter (its validation views, pbr_gi_debug 7 and 8, need it too)
			(g_bPBRGITemporal || g_iPBRGIDebug == 7 || g_iPBRGIDebug == 8) ? GI_TEMPORAL_BOUNCE : GI_TEMPORAL_NONE,
		};
		RenderGTAO(resources, GI_SCALE, g_fPBRGIRadius, 1.0f, 16.0f, maxRadiusPx, g_iPBRGISlices, g_iPBRGISteps,
			g_fGTAOAngleBias, nullptr, -1, &bounce);

		// The emitters' indirect light (pbr_gi_emitters): the same, at a higher resolution, from
		// their own light (EmitterLightPass()), with their own radius, samples and filter. Its
		// GPU time goes to the same sections as the bounce light's gather and filters.
		if (g_ShadingSys_PSBuffer.gi_emitters > 0.5f)
		{
			g_GTAOGPUTimer.Mark(context, GTAO_TIMER_GATHER);
			const float emitterMaxRadiusPx = g_fPBRGIEmitterMaxRadius * (float)resources->_backbufferHeight;
			const GIGatherTargets emitters = {
				true, // Emitters cover little of the screen: skip the pixels far from them
				IsGIEmitterMipsActive(),
				true, // Their light has mips (for the test above)
				g_fPBRGIEmitterMipOffset,
				resources->_emittersSRV.Get(), (float)g_iPBRGIEmitterScale,
				resources->_emitterGIRTV.Get(), resources->_emitterGISRV.Get(),
				resources->_emitterGIDenoisedRTV.Get(), resources->_emitterGIDenoisedSRV.Get(),
				g_iPBRGIEmitterBlurRadius,
				g_bPBRGIEmitterTemporal ? GI_TEMPORAL_EMITTERS : GI_TEMPORAL_NONE,
			};
			RenderGTAO(resources, g_iPBRGIEmitterScale, g_fPBRGIEmitterRadius, 1.0f, 8.0f, emitterMaxRadiusPx,
				g_iPBRGIEmitterSlices, g_iPBRGIEmitterSteps, g_fGTAOAngleBias, nullptr, -1, &emitters);
		}
	}

	context->OMSetBlendState(prevBlendState.Get(), prevBlendFactor, prevSampleMask);

	this->_deviceResources->EndAnnotatedEvent();
}

// True when the new PBR shading upsamples the soft shadows filtered at the RT mask's
// resolution (RenderSoftShadowFilter())
static bool IsSoftShadowFilterPassActive(DeviceResources* resources)
{
	return IsPBRShadingV2Active() && g_bRTEnabled && g_bRTEnableSoftShadows &&
		resources->_rtSoftShadowRTV.Get() != nullptr;
}

// The soft-shadow filter of the RT shadow mask at the mask's resolution
// (RTSoftShadowFilterCommon.h), into _rtSoftShadowBuf, which the lighting pass upsamples
// (t24), and the GI bounce light pass reads (DeferredPass() runs it before that pass). It sets its
// own vertex shader, viewport, render target, shader and blend state; the caller sets its own
// again. It uses the RT constants (b10), bound while the scene is rendered (EffectsRenderer).
static void RenderSoftShadowFilter(DeviceResources* resources)
{
	auto& context = resources->_d3dDeviceContext;

	ComPtr<ID3D11BlendState> prevBlendState;
	FLOAT prevBlendFactor[4];
	UINT prevSampleMask;
	context->OMGetBlendState(prevBlendState.GetAddressOf(), prevBlendFactor, &prevSampleMask);
	D3D11_BLEND_DESC blendDesc{};
	blendDesc.RenderTarget[0].BlendEnable = FALSE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	resources->InitBlendState(nullptr, &blendDesc);

	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

	// The mask's size, like RenderRTShadowMask()
	D3D11_VIEWPORT viewport{};
	viewport.Width    = g_fCurScreenWidth  / g_RTConstantsBuffer.RTShadowMaskSizeFactor;
	viewport.Height   = g_fCurScreenHeight / g_RTConstantsBuffer.RTShadowMaskSizeFactor;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	ID3D11RenderTargetView* rtvs[1] = { resources->_rtSoftShadowRTV.Get() };
	context->OMSetRenderTargets(1, rtvs, NULL);
	ID3D11ShaderResourceView* srvs[1] = { resources->_rtShadowMaskSRV.Get() };
	context->PSSetShaderResources(0, 1, srvs);
	resources->InitPixelShader(g_bUseSteamVR ? resources->_rtSoftShadowFilterPS_VR : resources->_rtSoftShadowFilterPS);
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0);
	else
		context->Draw(6, 0);

	ID3D11ShaderResourceView* nullSRVs[1] = { NULL };
	context->PSSetShaderResources(0, 1, nullSRVs);
	context->OMSetRenderTargets(0, nullptr, nullptr);
	context->OMSetBlendState(prevBlendState.Get(), prevBlendFactor, prevSampleMask);
}

static void PrepareClusteredLights(DeviceResources* resources, bool bPBRShadingV2);
static void UnbindClusteredLights(DeviceResources* resources);

void PrimarySurface::DeferredPass()
{
	this->_deviceResources->BeginAnnotatedEvent(L"DeferredLightingPass");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float x0, y0, x1, y1;

	if (g_bDumpSSAOBuffers)
	{
		DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"C:\\Temp\\_offscreenBufferBeforeDeferredPass.dds");
	}

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_SSAO_PSCBuffer.x0 = x0;
	g_SSAO_PSCBuffer.y0 = y0;
	g_SSAO_PSCBuffer.x1 = x1;
	g_SSAO_PSCBuffer.y1 = y1;
	g_SSAO_PSCBuffer.enable_dist_fade = (float)g_b3DSkydomePresent;
	g_ShadingSys_PSBuffer.spec_intensity = g_bGlobalSpecToggle ? g_fSpecIntensity : 0.0f;
	g_ShadingSys_PSBuffer.spec_bloom_intensity = g_bGlobalSpecToggle ? g_fSpecBloomIntensity : 0.0f;

	// Set the vertex buffer... we probably need another vertex buffer here
	UINT stride = sizeof(MainVertex);
	UINT offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);

	// Set Primitive Topology
	// Opportunity for optimization? Make all draw calls use the same topology?
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	// Temporarily disable ZWrite: we won't need it for this effect
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Create a new viewport to render the offscreen buffer as a texture
	float screen_res_x = (float)resources->_backbufferWidth;
	float screen_res_y = (float)resources->_backbufferHeight;
	float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	D3D11_VIEWPORT viewport{};
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width    = screen_res_x;
	viewport.Height   = screen_res_y;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);

	// The soft shadows, filtered at the RT mask's resolution (RenderSoftShadowFilter()). They
	// run before the bounce light pass, which reads them too (t24), and the lighting pass
	// upsamples them. pbr_gi_filtered_shadows = 0 makes the bounce light read the raw mask.
	const bool bSoftShadowPass = IsSoftShadowFilterPassActive(resources);
	g_ShadingSys_PSBuffer.gi_filtered_shadow = (bSoftShadowPass && g_bPBRGIFilteredShadows) ? 1.0f : 0.0f;
	if (bSoftShadowPass)
	{
		resources->BeginAnnotatedEvent(L"RTSoftShadowFilter");
		RenderSoftShadowFilter(resources);
		resources->EndAnnotatedEvent();
	}

	// Set the lights and the Shading System Constant Buffer
	SetLights(_deviceResources, 0.0f);
	// The new PBR shading reads the dynamic lights from the light clusters (pbr_clustered_lights):
	// the bounce light pass and the lighting pass below
	PrepareClusteredLights(resources, IsPBRShadingV2Active());

	// GTAO for the new PBR shading. It sets its own render targets, shaders and constant
	// buffers; everything this pass needs is set again below.
	const bool bGTAO = IsGTAOActive();
	const bool bGPUTimer = g_bGTAOGPUTimer && IsPBRShadingV2Active();
	if (bGPUTimer)
		g_GTAOGPUTimer.Begin(device, context, bGTAO ? 1 : 0);
	// The indirect light: its bounce light pass runs first, GTAO will gather it
	const bool bGI = bGTAO && g_ShadingSys_PSBuffer.gi_enabled > 0.5f;
	if (bGI)
	{
		g_GTAOGPUTimer.Mark(context, GTAO_TIMER_BOUNCE);
		BounceLightPass();
	}
	if (bGTAO)
		GTAOPass();

	int region = 0;
	const bool renderCubeMapInThisRegion      = RenderCubeMapInThisRegion(&region);
	const bool renderIllumCubeMapInThisRegion = RenderIllumCubeMapInThisRegion();
	float cubeMapSpecular   = g_CubeMaps.allRegionsSpecular;
	float cubeMapAmbientMin = g_CubeMaps.allRegionsAmbientMin;
	float cubeMapAmbientInt = g_CubeMaps.allRegionsAmbientInt;
	float cubeMapMipLevel   = g_CubeMaps.allRegionsDiffuseMipLevel;
	if (g_CubeMaps.bAllRegionsIllum) cubeMapMipLevel = g_CubeMaps.allRegionsIllumDiffuseMipLevel;

	if (renderCubeMapInThisRegion)
	{
		cubeMapSpecular   = g_CubeMaps.regionSpecular[region];
		cubeMapAmbientInt = g_CubeMaps.regionAmbientInt[region];
		cubeMapAmbientMin = g_CubeMaps.regionAmbientMin[region];
		cubeMapMipLevel   = g_CubeMaps.regionDiffuseMipLevel[region];
		if (renderIllumCubeMapInThisRegion) cubeMapMipLevel = g_CubeMaps.regionIllumDiffuseMipLevel[region];
	}

	// An HDR cubemap: in the new PBR shading, its ambient light and its reflections get the scale of
	// its sun (SetLights()), instead of AmbientInt and Specular, times HDRAmbientIntensity. The
	// legacy shading uses AmbientInt and Specular as blend amounts (0..1) with the displayed sky
	// (PBRAddCommon.h), not as the sky's brightness: it keeps them, times HDRAmbientIntensity.
	if (g_fHDRLightScale > 0.0f)
	{
		if (IsPBRShadingV2Active())
		{
			cubeMapAmbientInt = g_fHDRLightScale * g_fHDRAmbientIntensity;
			cubeMapSpecular   = g_fHDRLightScale * g_fHDRAmbientIntensity;
		}
		else
		{
			cubeMapAmbientInt *= g_fHDRAmbientIntensity;
			cubeMapSpecular   *= g_fHDRAmbientIntensity;
		}
	}

	const bool bInHyperspace = (g_HyperspacePhaseFSM != HS_INIT_ST);
	const bool cubeMappingEnabled = !bInHyperspace && !*g_playerInHangar && g_config.EnableCubeMaps &&
		(g_CubeMaps.bRenderAllRegions || renderCubeMapInThisRegion);
	const bool illumCubeMappingEnabled = cubeMappingEnabled &&
		(g_CubeMaps.bAllRegionsIllum || renderIllumCubeMapInThisRegion);
	// Set the Vertex Shader Constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	// Set the SSDO Pixel Shader constant buffer
	g_SSAO_PSCBuffer.screenSizeX = g_fCurScreenWidth;
	g_SSAO_PSCBuffer.screenSizeY = g_fCurScreenHeight;
	g_SSAO_PSCBuffer.amplifyFactor = 1.0f;
	g_SSAO_PSCBuffer.fn_enable = g_bFNEnable;
	g_SSAO_PSCBuffer.debug = g_bShowSSAODebug;
	g_SSAO_PSCBuffer.cubeMappingEnabled = cubeMappingEnabled;
	if (illumCubeMappingEnabled) g_SSAO_PSCBuffer.cubeMappingEnabled = 2;
	g_SSAO_PSCBuffer.cubeMapSpecInt     = cubeMapSpecular;
	g_SSAO_PSCBuffer.cubeMapAmbientInt  = cubeMapAmbientInt;
	g_SSAO_PSCBuffer.cubeMapAmbientMin  = cubeMapAmbientMin;
	g_SSAO_PSCBuffer.cubeMapMipLevel    = cubeMapMipLevel;
	resources->InitPSConstantBufferSSAO(resources->_ssaoConstantBuffer.GetAddressOf(), &g_SSAO_PSCBuffer);

	// The new PBR shading takes the cubemap's ambient light from its spherical-harmonic
	// irradiance: the one of the cubemap whose ambient it would sample (the _illum one when
	// there's one), picked like cubeMapMipLevel above.
	if (IsPBRShadingV2Active())
	{
		const float (*sh)[4] = g_CubeMaps.allRegionsSH;
		if (g_CubeMaps.bAllRegionsIllum) sh = g_CubeMaps.allRegionsIllumSH;
		if (renderCubeMapInThisRegion)
		{
			sh = g_CubeMaps.regionSH[region];
			if (renderIllumCubeMapInThisRegion) sh = g_CubeMaps.regionIllumSH[region];
		}
		memcpy(g_ShadingSys_PSBuffer.env_sh, sh, sizeof(g_ShadingSys_PSBuffer.env_sh));
		// HDRAmbientSaturation: each coefficient moves toward its luminance (the SH are linear, so
		// this desaturates the ambient light in every direction, and keeps its brightness)
		if (g_fHDRLightScale > 0.0f && g_fHDRAmbientSaturation != 1.0f)
		{
			for (int b = 0; b < 9; b++)
			{
				float* c = g_ShadingSys_PSBuffer.env_sh[b];
				const float lum = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
				for (int k = 0; k < 3; k++)
					c[k] = lum + g_fHDRAmbientSaturation * (c[k] - lum);
			}
		}
		g_ShadingSys_PSBuffer.env_sh_valid = (cubeMappingEnabled && sh[0][3] > 0.5f) ? 1.0f : 0.0f;

		// The reflections: the GGX-prefiltered version of the cubemap that's drawn as the
		// background (pbr_cubemap_prefilter)
		ID3D11ShaderResourceView* prefSRV = g_CubeMaps.allRegionsPrefSRV;
		if (renderCubeMapInThisRegion) prefSRV = g_CubeMaps.regionPrefSRV[region];
		const bool bPrefilter = g_bPBRCubeMapPrefilter && cubeMappingEnabled && prefSRV != nullptr;
		if (bPrefilter)
			context->PSSetShaderResources(22, 1, &prefSRV);
		g_ShadingSys_PSBuffer.env_prefilter = bPrefilter ? 1.0f : 0.0f;
		resources->InitPSConstantShadingSystem(resources->_shadingSysBuffer.GetAddressOf(), &g_ShadingSys_PSBuffer);
	}

	// Set the layout
	context->IASetInputLayout(resources->_mainInputLayout);
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

	if (!g_bEnableHeadLights)
	{
		resources->InitPixelShader(GetDeferredShadingPS(resources));
	}
	else
	{
		resources->InitPixelShader(g_bUseSteamVR ? resources->_headLightsPS_VR : resources->_headLightsPS);
	}

	// Set the PCF sampler state
	if (g_ShadowMapping.bEnabled)
		context->PSSetSamplers(7, 1, resources->_shadowPCFSamplerState.GetAddressOf());

	// The pos/depth texture must be resolved to _depthAsInput/_depthAsInputR already
	// Deferred pass, Left Image
	{
		g_GTAOGPUTimer.Mark(context, GTAO_TIMER_LIGHTING);
		// The pixel shader was set above, after the soft-shadow filter, GI and GTAO passes:
		// the deferred shading, or the headlights in missions that turn them on
		// input: offscreenAsInput (resolved here), normBuf
		// output: offscreenBuf, bloomMask
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width	  = screen_res_x;
		viewport.Height   = screen_res_y;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);
		// ssaoBuf was bound as an RTV, so let's bind the RTV first to unbind ssaoBuf
		// so that it can be used as an SRV
		ID3D11RenderTargetView *rtvs[5] = {
			resources->_renderTargetView.Get(),
			resources->_renderTargetViewBloomMask.Get(),
			NULL, NULL, NULL,
		};
		context->OMSetRenderTargets(5, rtvs, NULL);

		// Resolve offscreenBuf. With the indirect light, BounceLightPass() already did it, and
		// nothing has rendered to it since (GTAO only writes its own buffers).
		if (!bGI)
			context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer,
				0, BACKBUFFER_FORMAT);
		context->ResolveSubresource(resources->_backgroundBufferAsInput, 0, resources->_backgroundBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR) {
			if (!bGI)
				context->ResolveSubresource(
					resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
					resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			context->ResolveSubresource(
				resources->_backgroundBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_backgroundBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}
		else {
			context->ResolveSubresource(resources->_ReticleBufAsInput, 0, resources->_ReticleBufMSAA,
				0, BACKBUFFER_FORMAT);
		}

		// In map mode, the background is empty, so we'll pass offscreenBuffer for the background SRV instead:
		if (g_bMapMode) context->CopyResource(resources->_backgroundBufferAsInput, resources->_offscreenBufferAsInput);

		ID3D11ShaderResourceView *srvs_pass[10] = {
			resources->_offscreenAsInputShaderResourceView.Get(), // 0: Color buffer
			bGTAO ? resources->_gtaoDenoisedSRV.Get() : NULL,     // 1: GTAO (new PBR shading)
			resources->_backgroundBufferSRV.Get(),                // 2: Background buffer
			resources->_ssaoMaskSRV.Get(),                        // 3: SSAO Mask

			resources->_depthBufSRV.Get(),                        // 4: Depth buffer
			resources->_normBufSRV.Get(),                         // 5: Normals buffer
			resources->_ssMaskSRV.Get(),                          // 6: Shading System buffer
			g_ShadowMapping.bEnabled ?                            // 7: The shadow map
				resources->_shadowMapArraySRV.Get() : NULL,
		};
		context->PSSetShaderResources(0, 8, srvs_pass);
		// Coarse GTAO (t8), and the indirect light's bounce light (t9), gathered light (t10),
		// gathered light after its filters (t11), and the emitters' gathered light after its
		// filters (t12) and their light (t13)
		const bool bEmitters = bGI && g_ShadingSys_PSBuffer.gi_emitters > 0.5f;
		ID3D11ShaderResourceView* coarseSRVs[6] = {
			(bGTAO && g_bGTAOCoarse) ? resources->_gtaoCoarseSRV.Get() : NULL,
			bGI ? resources->_bounceLightSRV.Get() : NULL,
			bGI ? resources->_giSRV.Get() : NULL,
			bGI ? resources->_giDenoisedSRV.Get() : NULL,
			bEmitters ? resources->_emitterGIDenoisedSRV.Get() : NULL,
			bEmitters ? resources->_emittersSRV.Get() : NULL,
		};
		context->PSSetShaderResources(8, 6, coarseSRVs);
		// The temporal filter's validation views (pbr_gi_debug 7 and 8) and the non-finite values
		// (9): the bounce light's history written this frame
		ID3D11ShaderResourceView* temporalSRV[1] = {
			(bGI && (g_iPBRGIDebug == 7 || g_iPBRGIDebug == 8 || g_iPBRGIDebug == 9)) ?
				GITemporalLastSRV(resources, GI_TEMPORAL_BOUNCE) : NULL };
		context->PSSetShaderResources(25, 1, temporalSRV);
		// The geometric normals (t28, pbr_geometric_normals)
		ID3D11ShaderResourceView* geomNormalSRV[1] = {
			g_ShadingSys_PSBuffer.geom_normals > 0.5f ? resources->_geomNormSRV.Get() : NULL };
		context->PSSetShaderResources(28, 1, geomNormalSRV);

		if (g_bRTEnabled)
		{
			ID3D11ShaderResourceView* srvs[] = {
				resources->_RTBvhSRV.Get(),        // 14
				resources->_RTMatricesSRV.Get(),   // 15
				resources->_RTTLASBvhSRV.Get(),    // 16
				resources->_rtShadowMaskSRV.Get(), // 17
			};
			// Slots 14-17 are used for Raytracing buffers (BLASes, Matrices, TLAS, RTShadowMask)
			context->PSSetShaderResources(14, 4, srvs);
		}
		// The filtered soft shadows (t24)
		ID3D11ShaderResourceView* softShadowSRV[1] = { bSoftShadowPass ? resources->_rtSoftShadowSRV.Get() : NULL };
		context->PSSetShaderResources(24, 1, softShadowSRV);

		{
			ID3D11ShaderResourceView* srvs[] = {
				resources->_transp1SRV.Get(), // 18
				resources->_transp2SRV.Get(), // 19
				resources->_ReticleSRV.Get(), // 20
			};
			context->PSSetShaderResources(18, 3, srvs);
		}

		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	// Clear RT SRVs slots that are only used for the shadows to avoid DirectX errors
	ID3D11ShaderResourceView* srvs[] = { NULL, NULL, NULL, NULL };
	context->PSSetShaderResources(14, 4, srvs);
	// Unbind the GTAO buffers and the indirect light's too: the next frame renders to them
	context->PSSetShaderResources(1, 1, srvs);
	context->PSSetShaderResources(8, 4, srvs);
	context->PSSetShaderResources(12, 2, srvs);
	context->PSSetShaderResources(24, 1, srvs);
	context->PSSetShaderResources(28, 1, srvs); // The geometric normals

	if (bGPUTimer)
	{
		g_GTAOGPUTimer.End(context);

		GPUTimer::Stats stats;
		int tag;
		if (g_GTAOGPUTimer.GetReport(5000, &stats, &tag))
		{
			const char* gtaoState = tag ? "on" : "off";
			const double* section = stats.sectionAvgMs;
			log_debug("[DBG] [GTAO] PBR lighting GPU time, GTAO %s: avg %0.3f ms, min %0.3f ms, max %0.3f ms, %d frames",
				gtaoState, stats.avgMs, stats.minMs, stats.maxMs, stats.numFrames);
			log_debug("[DBG] [GTAO]   setup %0.3f, bounce %0.3f, gtao %0.3f, denoise %0.3f, coarse %0.3f, gather %0.3f, gi denoise %0.3f, lighting %0.3f ms",
				section[GTAO_TIMER_SETUP], section[GTAO_TIMER_BOUNCE], section[GTAO_TIMER_GTAO],
				section[GTAO_TIMER_DENOISE], section[GTAO_TIMER_COARSE], section[GTAO_TIMER_GATHER],
				section[GTAO_TIMER_GI_DENOISE], section[GTAO_TIMER_LIGHTING]);
			// ("gi denoise" includes the wider filter, pbr_gi_blur_radius)
			// Shown for a bit longer than the reporting window so the message doesn't flicker.
			// Row 3 (the last one, see MAX_TIMED_MESSAGES), so it doesn't cover the bloom timer.
			DisplayTimedMessageV(6, 3, "PBR lighting GPU time (GTAO %s): %0.3f ms", gtaoState, stats.avgMs);
		}
	}

	// Restore previous rendertarget, etc
	// TODO: Is this really needed?
	viewport.Width = screen_res_x;
	viewport.Height = screen_res_y;
	resources->InitViewport(&viewport);
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, this->_deviceResources->_renderTargetView.GetAddressOf(),
		this->_deviceResources->_depthStencilViewL.Get());

	if (g_bDumpSSAOBuffers)
	{
		DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"C:\\Temp\\_offscreenBufferAfterDeferredPass.dds");
	}

	UnbindClusteredLights(resources);
	this->_deviceResources->EndAnnotatedEvent();
}


void InitHeadingMatrix() {
	/*
	Matrix4 rotX, refl;
	rotX.identity();
	rotX.rotateX(90.0f);
	refl.set(
		1,  0,  0,  0,
		0, -1,  0,  0,
		0,  0,  1,  0,
		0,  0,  0,  1
	);
	g_ReflRotX = refl * rotX;
	static bool bFirstTime = true;
	if (bFirstTime) {
		ShowMatrix4(g_ReflRotX, "g_ReflRotX");
	}

	// This is the matrix we want (looks like it's a simple Y-Z axis swap
		[14444][DBG] 1.000000, 0.000000, 0.000000, 0.000000
		[14444][DBG] 0.000000, 0.000000, 1.000000, 0.000000
		[14444][DBG] 0.000000, 1.000000, 0.000000, 0.000000
		[14444][DBG] 0.000000, 0.000000, 0.000000, 1.000000
	*/

	g_ReflRotX.set(
		1.0, 0.0, 0.0, 0.0, // 1st column
		0.0, 0.0, 1.0, 0.0,
		0.0, 1.0, 0.0, 0.0,
		0.0, 0.0, 0.0, 1.0
	);
}

/*
 * For a simple direction vector Fs (like a light vector), return
 * a matrix R such that:
 * 
 * R * Fs = |F| * [0, 0, 1]
 * 
 * In other words, R aligns Fs with Z+.
 */
Matrix4 GetSimpleDirectionMatrix(Vector4 Fs, bool invert) {
	Vector4 temp = Fs;
	temp.normalize(); // TODO: Check if we need to normalize every time
	// Rotate the vector around the X-axis to align it with the X-Z plane
	float AngX = atan2(temp.y, temp.z) / 0.01745f;
	float AngY = -asin(temp.x) / 0.01745f;
	Matrix4 rotX, rotY, rotFull;
	rotX.rotateX(AngX);
	rotY.rotateY(AngY);
	rotFull = rotY * rotX;
	// DEBUG
	//Vector4 debugFs = rotFull * temp;
	// The following line should always display: (0,0,1)
	//log_debug("[DBG] debugFs: %0.3f, %0.3f, %0.3f", debugFs.x, debugFs.y, debugFs.z);
	// DEBUG
	if (invert)
		rotFull.invert(); // Full inversion for now, should replace for either transpose, or just invert AngX,AngY
	return rotFull;
}

/*
 * For a *unitary* direction vector Fs, return a matrix R such that:
 *
 * R * Fs = [0, 0, 1]
 *
 * In other words, R aligns Fs with Z+.
 */
Matrix4 GetDirectionMatrixUnitaryVector(Vector4 Fs) {
	Vector4 temp = Fs;
	//if (temp.x < -1.0f) temp.x = -1.0f;
	//if (temp.x > 1.0f) temp.x = 1.0f;
	// Rotate the vector around the X-axis to align it with the X-Z plane
	float AngX = atan2(temp.y, temp.z) * RAD_TO_DEG;
	float AngY = -asin(temp.x) * RAD_TO_DEG;
	Matrix4 rotX, rotY, rotFull;
	rotX.rotateX(AngX);
	rotY.rotateY(AngY);
	rotFull = rotY * rotX;
	// DEBUG
	//Vector4 debugFs = rotFull * temp;
	// The following line should always display: (0,0,1)
	//log_debug("[DBG] debugFs: %0.3f, %0.3f, %0.3f", debugFs.x, debugFs.y, debugFs.z);
	// DEBUG
	return rotFull;
}

/*
 * Return a rotation matrix that rotates about axis A.
 * A must be an unitary direction vector.
 */
Matrix4 RotateAroundAxis(const Vector4 A, const float degrees)
{
	Matrix4 R = GetDirectionMatrixUnitaryVector(A);
	Matrix4 Rinv = R;
	Matrix4 Rot;
	Rot.rotate(degrees, 0.0f, 0.0f, 1.0f);
	Rinv.invert(); // TODO: Maybe we only need to do a transpose here, R *should* be orthonormal
	return Rinv * Rot * R;
}

/*
 * XWA's coordinate system:
 * X+ = right 
 * Y+ = forward
 * Z+ = up
 */
Vector4 PlayerRs(1,0,0, 0);
Vector4 PlayerUs(0,0,1, 0);
Vector4 PlayerFs(0,1,0, 0);

float AngleDiff(float deg1, float deg2)
{
	while (deg1 < -0.001f) deg1 += 360.0f;
	while (deg2 < -0.001f) deg2 += 360.0f;
	return fabs(deg1 - deg2);
}

void ReOrthogonalize(Vector4& R, Vector4& U, Vector4& F)
{
	// Compute a new U
	// Rx Ry Rz
	// Fx Fy Fz
	U.x = R.y * F.z - R.z * F.y;
	U.y = R.z * F.x - R.x * F.z;
	U.z = R.x * F.y - R.y * F.x;

	// Compute a new R
	// Fx Fy Fz
	// Ux Uy Uz
	R.x = F.y * U.z - F.z * U.y;
	R.y = F.z * U.x - F.x * U.z;
	R.z = F.x * U.y - F.y * U.x;
}

/// <summary>
/// Converts an orthonormal Us,Fs system to XWA's yaw, pitch, roll
/// </summary>
/// <param name="Us">The unitary up vector</param>
/// <param name="Fs">The unitary forward vector</param>
/// <param name="yaw_out"></param>
/// <param name="pitch_out"></param>
/// <param name="roll_out"></param>
/// <param name="invert_roll"></param>
void ShipOrientationToYPR(const Vector4& Us, const Vector4& Fs, float* yaw_out, float* pitch_out, float* roll_out)
{
	Matrix4 rotMatrixYaw, rotMatrixPitch, rotMatrixFull;
	*yaw_out = atan2(Fs.y, Fs.x);
	*pitch_out = acos(Fs.z / Fs.length());

	rotMatrixYaw.identity();   rotMatrixYaw.rotateZ(90.0f - (*yaw_out * RAD_TO_DEG));
	rotMatrixPitch.identity(); rotMatrixPitch.rotateX((*pitch_out * RAD_TO_DEG) - 90.0f);

	// The following transform should align Fs with Y+:
	rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	// This transformation makes testU lie in the X-Z plane (y --> 0)
	Vector4 testU = rotMatrixFull * Us;
	testU.normalize();
	//Vector4 F = rotMatrixFull * Fs;
	//log_debug("[DBG] (CHECK) F: [%0.3f, %0.3f, %0.3f]", F.x, F.y, F.z);
	//log_debug("[DBG] (CHECK) testU: [%0.3f, %0.3f, %0.3f]", testU.x, testU.y, testU.z);
	//log_debug("[DBG] (CHECK) Us: [%0.3f, %0.3f, %0.3f], testU: [%0.3f, %0.3f, %0.3f]",
	//	Us.x, Us.y, Us.z,
	//	testU.x, testU.y, testU.z);

	*roll_out = -acos(testU.z);
	if (testU.x > 0) *roll_out = -(*roll_out);
}

void YPRToShipOrientation(float yaw_deg, float pitch_deg, float roll_deg, Vector4 &Rs, Vector4& Us, Vector4& Fs)
{
	Matrix4 rotMatrixYaw, rotMatrixPitch, rotMatrixRoll, rotMatrixFull;

	rotMatrixYaw.identity();   rotMatrixYaw.rotateZ(90.0f - yaw_deg);
	rotMatrixPitch.identity(); rotMatrixPitch.rotateX(pitch_deg - 90.0f);
	rotMatrixRoll.identity();  rotMatrixPitch.rotateY(-roll_deg);

	// The following transform should align Fs with Y+:
	rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	// Now we build the canonical orthonormal system
	Rs.x = 1; Rs.y = 0; Rs.z = 0; Rs.w = 0;
	Us.x = 0; Us.y = 0; Us.z = 1; Us.w = 0;
	Fs.x = 0; Fs.y = 1; Fs.z = 0; Fs.w = 0;
	// Apply the roll
	Rs = rotMatrixRoll * Rs;
	Us = rotMatrixRoll * Us;
	// Invert the transform
	rotMatrixFull.invert();
	// Transform RUF back into the global coord system
	Rs = rotMatrixFull * Rs;
	Us = rotMatrixFull * Us;
	Fs = rotMatrixFull * Fs;
	ReOrthogonalize(Rs, Us, Fs);
	Rs.normalize(); Us.normalize(); Fs.normalize();
}

void InitializePlayerYawPitchRoll()
{
	ObjectEntry* object = NULL;
	MobileObjectEntry* mobileObject = NULL;

	if (GetPlayerCraftInstanceSafe(&object, &mobileObject) == NULL)
		return;
	if (object == NULL)
		return;

	Vector4 Rs, Us, Fs;
	Rs.y = -mobileObject->transformMatrix.Right_X / 32768.0f;
	Rs.x = -mobileObject->transformMatrix.Right_Y / 32768.0f;
	Rs.z = -mobileObject->transformMatrix.Right_Z / 32768.0f;
	Rs.w = 0;
	float R = Rs.length();

	Us.y = mobileObject->transformMatrix.Up_X / 32768.0f;
	Us.x = mobileObject->transformMatrix.Up_Y / 32768.0f;
	Us.z = mobileObject->transformMatrix.Up_Z / 32768.0f;
	Us.w = 0;
	float U = Us.length();

	Fs.y = mobileObject->transformMatrix.Front_X / 32768.0f;
	Fs.x = mobileObject->transformMatrix.Front_Y / 32768.0f;
	Fs.z = mobileObject->transformMatrix.Front_Z / 32768.0f;
	Fs.w = 0;
	float F = Fs.length();

	if (R < 0.5f || U < 0.5f || F < 0.5f)
		// RUF must be orthonormal, but in some cases, the rotation matrix is
		// not ready yet and we need to ignore it.
		return;

	float dotR = Rs.x * PlayerRs.x + Rs.y * PlayerRs.y + Rs.z * PlayerRs.z;
	float dotU = Us.x * PlayerUs.x + Us.y * PlayerUs.y + Us.z * PlayerUs.z;
	float dotF = Fs.x * PlayerFs.x + Fs.y * PlayerFs.y + Fs.z * PlayerFs.z;
	//log_debug("[DBG] dotRUF: %0.3f, %0.3f, %0.3f", dotR, dotU, dotF);
	// If any of these dot products is lower than 0.99, then the game has
	// modified the orientation of the ship and we need to update PlayerRUF
	// accordingly
	if (dotR < 0.999f || dotU < 0.999f || dotF < 0.999f)
	{
		PlayerRs = Rs;
		PlayerUs = Us;
		PlayerFs = Fs;
		ReOrthogonalize(PlayerRs, PlayerUs, PlayerFs);
		PlayerRs.normalize();
		PlayerUs.normalize();
		PlayerFs.normalize();
		//log_debug("[DBG] Initialized PlayerRUF");
		/*
		log_debug("[DBG] Init:RUF: [%0.3f, %0.3f, %0.3f], [%0.3f, %0.3f, %0.3f], [%0.3f, %0.3f, %0.3f]",
			PlayerRs.x, PlayerRs.y, PlayerRs.z,
			PlayerUs.x, PlayerUs.y, PlayerUs.z,
			PlayerFs.x, PlayerFs.y, PlayerFs.z);
		*/
	}

	/*
	const float yaw   = object->yaw   / 65535.0f * 360.0f;
	const float pitch = object->pitch / 65535.0f * 360.0f;
	const float roll  = object->roll  / 65535.0f * 360.0f;
	YPRToShipOrientation(yaw, pitch, roll, PlayerRs, PlayerUs, PlayerFs);
	*/
}

void ApplyYawPitchRoll(float yaw_inc_deg, float pitch_inc_deg, float roll_inc_deg)
{
	ObjectEntry* object = NULL;

	if (GetPlayerCraftInstanceSafe(&object) == NULL)
		return;
	if (object == NULL)
		return;

	// This is how we could conceivably write the RUF matrix directly to the
	// mobileObject, but we're going to need a hook:
	/*
	mobileObject->transformMatrix.Right_X = (short)(PlayerRs.x * 32768.0f);
	mobileObject->transformMatrix.Right_Y = (short)(PlayerRs.y * 32768.0f);
	mobileObject->transformMatrix.Right_Z = (short)(PlayerRs.z * 32768.0f);

	mobileObject->transformMatrix.Up_X = (short)(PlayerUs.x * 32768.0f);
	mobileObject->transformMatrix.Up_Y = (short)(PlayerUs.y * 32768.0f);
	mobileObject->transformMatrix.Up_Z = (short)(PlayerUs.z * 32768.0f);

	mobileObject->transformMatrix.Front_X = (short)(PlayerFs.x * 32768.0f);
	mobileObject->transformMatrix.Front_Y = (short)(PlayerFs.y * 32768.0f);
	mobileObject->transformMatrix.Front_Z = (short)(PlayerFs.z * 32768.0f);
	return;
	*/

	// The player's Rs,Us,Fs system must be rotated about the Us axis to apply yaw
	Matrix4 R_yaw = RotateAroundAxis(PlayerUs, yaw_inc_deg);
	PlayerRs = R_yaw * PlayerRs;
	PlayerUs = R_yaw * PlayerUs;
	PlayerFs = R_yaw * PlayerFs;
	PlayerRs.normalize(); PlayerUs.normalize(); PlayerFs.normalize();

	// Now we need to rotate the system around the Rs axis
	Matrix4 R_pitch = RotateAroundAxis(PlayerRs, pitch_inc_deg);
	PlayerRs = R_pitch * PlayerRs;
	PlayerUs = R_pitch * PlayerUs;
	PlayerFs = R_pitch * PlayerFs;
	PlayerRs.normalize(); PlayerUs.normalize(); PlayerFs.normalize();

	// Finally, we can rotate the system around the Fs axis
	Matrix4 R_roll = RotateAroundAxis(PlayerFs, roll_inc_deg);
	PlayerRs = R_roll * PlayerRs;
	PlayerUs = R_roll * PlayerUs;
	PlayerFs = R_roll * PlayerFs;
	ReOrthogonalize(PlayerRs, PlayerUs, PlayerFs);
	PlayerRs.normalize(); PlayerUs.normalize(); PlayerFs.normalize();

	// The following matrix satisfies:
	// M * RUF = I
	// In other words, M transforms RUF back into the major axes
	// meaning that M' transforms major axes into RUF
	/*
	Matrix4 M(
		PlayerRs.x, PlayerUs.x, PlayerFs.x, 0,
		PlayerRs.y, PlayerUs.y, PlayerFs.y, 0,
		PlayerRs.z, PlayerUs.z, PlayerFs.z, 0,
		0, 0, 0, 1
	);
	Vector4 Rs = M * PlayerRs;
	Vector4 Us = M * PlayerUs;
	Vector4 Fs = M * PlayerFs;
	// The following should always display (1,0,0), (0,1,0), (0,0,1)
	log_debug("[DBG] RUFs: [%0.3f, %0.3f, %0.3f], [%0.3f, %0.3f, %0.3f], [%0.3f, %0.3f, %0.3f]",
		Rs.x, Rs.y, Rs.z,
		Us.x, Us.y, Us.z,
		Fs.x, Fs.y, Fs.z);
	*/

	float yaw, pitch, roll;
	ShipOrientationToYPR(PlayerUs, PlayerFs, &yaw, &pitch, &roll);

	object->yaw   = (short)(yaw   / 3.141593f * 32768.0f);
	object->pitch = (short)(pitch / 3.141593f * 32768.0f);
	object->roll  = (short)(roll  / 3.141593f * 32768.0f);
}

// This is the function that I used to figure out the formulas used to convert an
// orthonormal RUF system into XWA yaw, pitch, roll
void TestShipOrientationToYPR(Vector4& Rs_out, Vector4& Us_out, Vector4& Fs_out, bool invert=false, bool debug=false)
{
	Matrix4 rotMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
	Vector4 Rs, Us, Fs;
	ObjectEntry* object = NULL;

	if (GetPlayerCraftInstanceSafe(&object) == NULL)
		return;
	if (object == NULL)
		return;

	// The range for these angles is [0..65535] = [0..360]
	const float yaw   = object->yaw   / 65535.0f * 360.0f;
	const float pitch = object->pitch / 65535.0f * 360.0f;
	const float roll  = object->roll  / 65535.0f * 360.0f;

	// Compute the full rotation that aligns ypr with Y+ (forward)
	rotMatrixFull.identity();
	rotMatrixYaw.identity();   rotMatrixYaw.rotateZ(90 - yaw);
	rotMatrixPitch.identity(); rotMatrixPitch.rotateX(pitch - 90);
	rotMatrixRoll.identity();  rotMatrixRoll.rotateY(-roll);

	// rotMatrixYaw aligns the orientation with the y-z plane (x --> 0)
	// rotMatrixPitch aligns the orientation with the x-z plane (z --> 0)
	// So the vector is aligned with Y+ (forward) and the roll is applied along that axis.

	float cosTheta, cosPhi, sinTheta, sinPhi;
	cosTheta = cos(yaw * DEG_TO_RAD), sinTheta = sin(yaw * DEG_TO_RAD);
	cosPhi = cos(pitch * DEG_TO_RAD), sinPhi = sin(pitch * DEG_TO_RAD);

	Fs.x = sinPhi * cosTheta;
	Fs.y = sinPhi * sinTheta;
	Fs.z = cosPhi;
	const float test_yaw = atan2(Fs.y, Fs.x);
	const float test_pitch = acos(Fs.z / Fs.length());

	// The yaw is indeed the z-axis (up) rotation, it goes from -180 to 0 to 180.
	// When pitch == 90, the craft is actually seeing the horizon
	// When pitch == 0, the craft is looking towards the sun

	// The following transform chain will always transform (Fs.x,Fs.y,Fs.z) into (0, 1, 0) (forward)
	// To verify this, display Fs after multiplying it by rotMatrixFull
	rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	//Fs = rotMatrixFull * Fs;
	//log_debug("[DBG] Fs(DEBUG): [%0.3f, %0.3f, %0.3f]", Fs.x, Fs.y, Fs.z);

	// Fs = (0, 1, 0) after the previous transform
	Us.x = 0; Us.y = 0; Us.z = 1; Us.w = 0; // Up vector
	Rs.x = 1; Rs.y = 0; Rs.z = 0; Rs.w = 0; // Right vector
	// Apply the roll around the Y+ axis (forward)
	Us = rotMatrixRoll * Us;
	Rs = rotMatrixRoll * Rs;
	float test_roll = acos(Us.z);
	if (Us.x > 0) test_roll = -test_roll;

	// Invert the transforms to go back to the original frame of reference, but now
	// we'll have a new orthonormal system: testRUF. testRUF should be equivalent
	// to the original ypr
	rotMatrixFull.invert();
	Vector4 testR = rotMatrixFull * Rs;
	Vector4 testU = rotMatrixFull * Us;
	Vector4 testF = rotMatrixFull * Vector4(0, 1, 0, 0);
	// TEST: testF and F should be equal
	//float dotF = Fs.x * testF.x + Fs.y * testF.y + Fs.z * testF.z;
	// TEST: if testF = [0,1,0], then testR = [1,0,0] and testU = [0,0,1]
	/*
	log_debug("[DBG] Fs:[%0.3f, %0.3f, %0.3f] (%d) Rs: [%0.3f, %0.3f, %0.3f], Us: [%0.3f, %0.3f, %0.3f]",
		testF.x, testF.y, testF.z, fabs(dotF - 1.0) < 0.001f,
		testR.x, testR.y, testR.z,
		testU.x, testU.y, testU.z);
	*/
	
	float diff_y = AngleDiff(yaw,   test_yaw   * RAD_TO_DEG);
	float diff_p = AngleDiff(pitch, test_pitch * RAD_TO_DEG);
	float diff_r = AngleDiff(roll,  test_roll  * RAD_TO_DEG);
	
	// Here we're comparing the original yaw,pitch,roll with the ypr coming
	// from testRUF. They should be equal, thus proving that our formulas are
	// correct.
	log_debug("[DBG] ypr(1): (%0.1f, %0.1f, %0.1f)-(%0.1f, %0.1f, %0.1f)::eq:[%d, %d, %d]",
		yaw, pitch, roll,
		test_yaw * RAD_TO_DEG, test_pitch * RAD_TO_DEG, test_roll * RAD_TO_DEG,
		diff_y < 0.01f, diff_p < 0.01f, diff_r < 0.01f);

	// Now let's test that ShipOrientationToYPR() also returns the same angles
	float y, p, r;
	ShipOrientationToYPR(testU, testF, &y, &p, &r);
	r = -r;
	diff_y = AngleDiff(yaw,   y * RAD_TO_DEG);
	diff_p = AngleDiff(pitch, p * RAD_TO_DEG);
	diff_r = AngleDiff(roll,  r * RAD_TO_DEG);
	log_debug("[DBG] ypr(2): (%0.1f, %0.1f, %0.1f)-(%0.1f, %0.1f, %0.1f)::eq:[%d, %d, %d]",
		yaw, pitch, roll,
		y * RAD_TO_DEG, p * RAD_TO_DEG, r * RAD_TO_DEG,
		diff_y < 0.01f, diff_p < 0.01f, diff_r < 0.01f);

	// Apply the new ypr to object (this operation should be idempotent)
	//object->yaw   = (short)(y / 3.141593f * 32768.0f);
	//object->pitch = (short)(p / 3.141593f * 32768.0f);
	//object->roll  = (short)(r / 3.141593f * 32768.0f);
}

/*
 * Compute the current ship's orientation. Returns:
 * Rs: The "Right" vector in global coordinates
 * Us: The "Up" vector in global coordinates
 * Fs: The "Forward" vector in global coordinates
 * When invert=false:
 *     A matrix that maps [Rs, Us, Fs] to the major [X, Y, Z] axes
 */
Matrix4 GetCurrentHeadingMatrix(Vector4 &Rs, Vector4 &Us, Vector4 &Fs, bool invert=false, bool debug=false)
{
	const float DEG2RAD = 3.141593f / 180;
	float yaw, pitch, roll;
	Matrix4 rotMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
	Vector4 T, B, N;
	// Compute the full rotation
	yaw   = PlayerDataTable[*g_playerIndex].Camera.CraftYaw   / 65536.0f * 360.0f;
	pitch = PlayerDataTable[*g_playerIndex].Camera.CraftPitch / 65536.0f * 360.0f;
	roll  = PlayerDataTable[*g_playerIndex].Camera.CraftRoll  / 65536.0f * 360.0f;

	// To test how (x,y,z) is aligned with either the Y+ or Z+ axis, just multiply rotMatrixPitch * rotMatrixYaw * (x,y,z)
	//Matrix4 rotMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
	rotMatrixFull.identity();
	rotMatrixYaw.identity();   rotMatrixYaw.rotateY(-yaw);
	rotMatrixPitch.identity(); rotMatrixPitch.rotateX(-pitch);
	rotMatrixRoll.identity();  rotMatrixRoll.rotateY(roll);

	// rotMatrixYaw aligns the orientation with the y-z plane (x --> 0)
	// rotMatrixPitch * rotMatrixYaw aligns the orientation with y+ (x --> 0 && z --> 0)
	// so the remaining rotation must be around the y axis (?)
	// DEBUG, x = z, y = x, z = y;
	// The yaw is indeed the y-axis rotation, it goes from -180 to 0 to 180.
	// When pitch == 90, the craft is actually seeing the horizon
	// When pitch == 0, the craft is looking towards the sun
	// New approach: let's build a TBN system here to avoid the gimbal lock problem
	float cosTheta, cosPhi, sinTheta, sinPhi;
	cosTheta = cos(yaw * DEG2RAD), sinTheta = sin(yaw * DEG2RAD);
	cosPhi = cos(pitch * DEG2RAD), sinPhi = sin(pitch * DEG2RAD);
	N.z = cosTheta * sinPhi;
	N.x = sinTheta * sinPhi;
	N.y = cosPhi;
	N.w = 0;

	// This transform chain will always transform (N.x,N.y,N.z) into (0, 1, 0)
	// To make an orthonormal basis, we need x+ and z+
	N = rotMatrixPitch * rotMatrixYaw * N;
	//log_debug("[DBG] N(DEBUG): %0.3f, %0.3f, %0.3f", N.x, N.y, N.z); // --> displays (0,1,0)
	B.x = 0; B.y = 0; B.z = -1; B.w = 0;
	T.x = 1; T.y = 0; T.z =  0; T.w = 0;
	B = rotMatrixRoll * B;
	T = rotMatrixRoll * T;
	// Our new basis is T,B,N; but we need to invert the yaw/pitch rotation we applied
	rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	rotMatrixFull.invert();
	T = rotMatrixFull * T;
	B = rotMatrixFull * B;
	N = rotMatrixFull * N;
	// Our TBN basis is now in absolute coordinates
	Fs = g_ReflRotX * N;
	Us = g_ReflRotX * B;
	Rs = g_ReflRotX * T;
	Fs.w = 0; Rs.w = 0; Us.w = 0;
	// This transform chain gets us the orientation of the craft in XWA's coord system:
	// [1,0,0] is right, [0,1,0] is forward, [0,0,1] is up
	//log_debug("[DBG] [GUN] Fs: [%0.3f, %0.3f, %0.3f] ypr: %0.3f, %0.3f, %0.3f ***********", Fs.x, Fs.y, Fs.z, yaw, pitch, roll);

	// Facing forward we get: T: [1, 0, 0], B: [0, -1, 0], N: [0, 0, -1]
	if (debug)
		log_debug("[DBG] [H] Rs: [%0.3f, %0.3f, %0.3f], Us: [%0.3f, %0.3f, %0.3f], Fs: [%0.3f, %0.3f, %0.3f]",
			Rs.x, Rs.y, Rs.z, Us.x, Us.y, Us.z, Fs.x, Fs.y, Fs.z);

	Matrix4 viewMatrix;
	if (!invert) { // Transform current ship's heading to Global Coordinates (Major Axes)
		viewMatrix = Matrix4(
			Rs.x, Us.x, Fs.x, 0,
			Rs.y, Us.y, Fs.y, 0,
			Rs.z, Us.z, Fs.z, 0,
			0, 0, 0, 1
		);
		// Rs, Us, Fs is an orthonormal basis
	} else { // Transform Global Coordinates to the Ship's Coordinate System
		viewMatrix = Matrix4(
			Rs.x, Rs.y, Rs.z, 0,
			Us.x, Us.y, Us.z, 0,
			Fs.x, Fs.y, Fs.z, 0,
			0, 0, 0, 1
		);
		// Rs, Us, Fs is an orthonormal basis
	}
	return viewMatrix;
}

/*
 * Get the combined Heading + Cockpit Camera View matrix that transforms from XWA's system to
 * PixelShader (Z+) coordinates.
 */
// The roll inertia CockpitLook applied to XWA's camera this frame (cockpit_roll_inertia_enabled),
// in degrees around the craft's forward axis; 0 without CockpitLook
float CockpitRollInertiaDegrees()
{
	if (g_pSharedDataCockpitLook == nullptr || !g_SharedMemCockpitLook.IsDataReady())
		return 0.0f;
	return g_pSharedDataCockpitLook->rollInertia;
}

/*
 * The roll inertia as a rotation in the craft's frame (+Z forward), the way the camera matrices
 * here use it: world -> camera = View * roll * Heading, where Heading takes the world into the
 * craft's frame (GetCurrentHeadingMatrix()) and View is the head's look (VR: the headset's pose).
 * Measured against the camera XWA drew with (GetFilmCamera()) while the roll inertia swung +-6
 * degrees: flat mode within 0.06 degrees, looking ahead and 60+ degrees away (CockpitLook rolls
 * the camera around the craft's forward axis); VR 0.03 degrees (median).
 */
constexpr float ROLL_INERTIA_SIGN = -1.0f;
Matrix4 CockpitRollInertiaMatrix()
{
	Matrix4 R;
	R.identity();
	const float roll = CockpitRollInertiaDegrees();
	if (roll != 0.0f)
		R.rotateZ(ROLL_INERTIA_SIGN * roll);
	return R;
}

// The same roll for SetLights()'s VR path, whose craft frame (GetPlayerCraftMatrix()) has +Y
// forward, and the rotation goes the other way. Measured against the camera XWA drew with in VR
// while banking: 1.3 degrees (median; the path is off by a constant 1.2 degrees without the roll
// too), the other direction 12 degrees
Matrix4 CockpitRollInertiaMatrixLightsVR()
{
	Matrix4 R;
	R.identity();
	const float roll = CockpitRollInertiaDegrees();
	if (roll != 0.0f)
		R.rotateY(roll);
	return R;
}

Matrix4 GetCurrentHeadingViewMatrix(bool applyHeadingInGunnerTurret) {
	Vector4 Rs, Us, Fs;
	Matrix4 H = GetCurrentHeadingMatrix(Rs, Us, Fs, false, false);

	if (g_bEnableVR) {
		Matrix4 ViewMatrix = g_VSMatrixCB.fullViewMat;
		// Apply the headtracking transform to the ViewMatrix
		ViewMatrix.invert();
		if (PlayerDataTable[*g_playerIndex].gunnerTurretActive) {
			Matrix4 GunnerMatrix;
			Matrix4 S = Matrix4().scale(1, 1, -1);
			GetGunnerTurretViewMatrixSpeedEffect(&GunnerMatrix, applyHeadingInGunnerTurret);
			ViewMatrix = S * ViewMatrix * S * GunnerMatrix;
		}
		else {
			Matrix4 S = Matrix4().scale(1, 1, -1);
			// (No roll inertia here: in VR this matrix doesn't match the camera XWA draws with even
			// without the roll, so where the roll would go isn't known. Used by the shadow maps.)
			ViewMatrix = S * g_VSMatrixCB.fullViewMat * S * H;
		}
		return ViewMatrix;
	}

	float viewYaw, viewPitch;
	if (PlayerDataTable[*g_playerIndex].Camera.ExternalCamera) {
		viewYaw   = PlayerDataTable[*g_playerIndex].Camera.Yaw   / 65536.0f * 360.0f;
		viewPitch = PlayerDataTable[*g_playerIndex].Camera.Pitch / 65536.0f * 360.0f;
	}
	else {
		viewYaw   = PlayerDataTable[*g_playerIndex].MousePositionX / 65536.0f * 360.0f;
		viewPitch = PlayerDataTable[*g_playerIndex].MousePositionY / 65536.0f * 360.0f;
	}
	Matrix4 viewMatrixYaw, viewMatrixPitch;
	viewMatrixYaw.identity();
	viewMatrixPitch.identity();
	viewMatrixYaw.rotateY(g_fViewYawSign   * viewYaw);
	viewMatrixYaw.rotateX(g_fViewPitchSign * viewPitch);
	// The cockpit's roll inertia, in the craft's frame (CockpitLook rolls XWA's camera the same way)
	return viewMatrixPitch * viewMatrixYaw * CockpitRollInertiaMatrix() * H;
}

void GetCockpitViewMatrix(Matrix4 *result, bool invert=true) {
	float yaw, pitch;
	
	if (PlayerDataTable[*g_playerIndex].Camera.ExternalCamera) {
		yaw   = (float)PlayerDataTable[*g_playerIndex].Camera.Yaw   / 65536.0f * 360.0f + 180.0f;
		pitch = (float)PlayerDataTable[*g_playerIndex].Camera.Pitch / 65536.0f * 360.0f;
	}
	else {
		yaw   = (float)PlayerDataTable[*g_playerIndex].MousePositionX / 65536.0f * 360.0f + 180.0f;
		pitch = (float)PlayerDataTable[*g_playerIndex].MousePositionY / 65536.0f * 360.0f;
	}

	Matrix4 rotMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
	rotMatrixFull.identity();
	rotMatrixYaw.identity();   rotMatrixYaw.rotateY(yaw);
	rotMatrixPitch.identity(); rotMatrixPitch.rotateX(pitch);
	rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	if (invert)
		*result = rotMatrixFull.invert();
	else
		*result = rotMatrixFull;
}

/*
 * Returns the current camera or external matrix for the speed effect. The coord sys is slightly
 * different from the one used in the shadertoy pixel shaders, so we need a new version of
 * GetCockpitViewMatrix.
 */
void GetCockpitViewMatrixSpeedEffect(Matrix4 *result, bool invert=true)
{
	Matrix4 rotMatrixFull;

	if (PlayerDataTable[*g_playerIndex].gunnerTurretActive)
	{
		GetGunnerTurretViewMatrixSpeedEffect(&rotMatrixFull);
	}
	else 
	{
		float yaw, pitch;
		const bool externalCamera = g_bUseExternalCameraState ? g_externalCameraState.externalCamera :
			PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;

		if (externalCamera)
		{
			yaw   = -(float)PlayerDataTable[*g_playerIndex].Camera.Yaw   / 65536.0f * 360.0f;
			pitch =  (float)PlayerDataTable[*g_playerIndex].Camera.Pitch / 65536.0f * 360.0f;

			if (g_bUseExternalCameraState)
			{
				yaw   = g_externalCameraState.yaw;
				pitch = g_externalCameraState.pitch;
			}
		}
		else {
			yaw   = -(float)PlayerDataTable[*g_playerIndex].MousePositionX / 65536.0f * 360.0f;
			pitch =  (float)PlayerDataTable[*g_playerIndex].MousePositionY / 65536.0f * 360.0f;
		}

		Matrix4 rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
		rotMatrixFull.identity();
		rotMatrixYaw.identity();   rotMatrixYaw.rotateY(yaw);
		rotMatrixPitch.identity(); rotMatrixPitch.rotateX(pitch);
		rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	}

	if (invert)
		*result = rotMatrixFull.invert();
	else
		*result = rotMatrixFull;
}

/// <summary>
/// Same as GetCockpitViewMatrixSpeedEffect(), but yaw is applied around the Z axis because
/// in OPT coords, that's the vertical axis. Used to rotate objects in global OPT coords.
/// </summary>
void GetCockpitViewMatrixSpeedEffectOPTSys(Matrix4 *result, bool invert=true)
{
	Matrix4 rotMatrixFull;

	if (PlayerDataTable[*g_playerIndex].gunnerTurretActive)
	{
		// TODO:
		GetGunnerTurretViewMatrixSpeedEffect(&rotMatrixFull);
	}
	else
	{
		float yaw, pitch;

		if (PlayerDataTable[*g_playerIndex].Camera.ExternalCamera) {
			yaw = -(float)PlayerDataTable[*g_playerIndex].Camera.Yaw / 65536.0f * 360.0f;
			pitch = (float)PlayerDataTable[*g_playerIndex].Camera.Pitch / 65536.0f * 360.0f;
		}
		else {
			yaw = -(float)PlayerDataTable[*g_playerIndex].MousePositionX / 65536.0f * 360.0f;
			pitch = (float)PlayerDataTable[*g_playerIndex].MousePositionY / 65536.0f * 360.0f;
		}

		Matrix4 rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
		rotMatrixFull.identity();
		rotMatrixYaw.identity();   rotMatrixYaw.rotateZ(yaw);
		rotMatrixPitch.identity(); rotMatrixPitch.rotateX(pitch);
		rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	}

	if (invert)
		*result = rotMatrixFull.invert();
	else
		*result = rotMatrixFull;
}

/*
 * Returns the gunner turret view matrix
 */
void GetGunnerTurretViewMatrix(Matrix4 *result) {
	// This is what the matrix looks like when looking forward:
	// F: [-0.257, 0.963, 0.080], R: [0.000, 0.083, -0.996], U: [-0.966, -0.256, -0.021]
	const float factor = 32768.0f;
	/*
	short *Turret = (short *)(0x8B94E0 + 0x21E);
	Vector3 F(Turret[0] / factor, Turret[1] / factor, Turret[2] / factor);
	Vector3 R(Turret[3] / factor, Turret[4] / factor, Turret[5] / factor);
	Vector3 U(Turret[6] / factor, Turret[7] / factor, Turret[8] / factor);
	*/
	Vector3 F(
		PlayerDataTable[*g_playerIndex].gunnerTurretF[0] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretF[1] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretF[2] / factor
	);
	Vector3 R(
		PlayerDataTable[*g_playerIndex].gunnerTurretR[0] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretR[1] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretR[2] / factor
	);
	Vector3 U(
		PlayerDataTable[*g_playerIndex].gunnerTurretU[0] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretU[1] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretU[2] / factor
	);

	// Pointing straight at the sun or "straight up":
	// [4344] [DBG] F: [-0.015, -0.003, 1.000], R: [0.000, 1.000, 0.002], U: [-1.000, 0.000, -0.015]
	// [12316] [DBG] F: [-0.004, 0.146, 0.989], R: [0.000, 0.989, -0.146], U: [-1.000, -0.000, -0.004]
	// Pointing up again. ship looking at 90 to the right:
	// [12316] [DBG] F: [0.020, 0.001, 0.999], R: [0.984, -0.177, -0.020], U: [0.177, 0.984, -0.004]
	// Pointing up again, ship looking at 45 in the horizon:
	// [12316] [DBG] F: [0.004, 0.061, 0.998], R: [0.691, 0.721, -0.047], U: [-0.723, 0.690, -0.039]
	// Pointing up again; ship looking backwards:
	// [12316] [DBG] F: [0.040, -0.013, 0.999], R: [-0.030, -0.999, -0.011], U: [0.998, -0.030, -0.040]
	// Pointing up again, ship looking -90 left:
	// [12316] [DBG] F: [-0.060, 0.003, 0.998], R: [-0.993, 0.097, -0.060], U: [-0.097, -0.995, -0.002]

	// Pointing forward:
	// [12316] [DBG] F: [0.001, 0.996, 0.076], R: [0.090, 0.076, -0.992], U: [-0.995, 0.008, -0.090]
	// Pointing right:
	// [12316][DBG] F: [0.992, -0.101, 0.071], R : [0.069, -0.028, -0.997], U : [0.102, 0.994, -0.021]
	// Pointing backwards:
	// [12316] [DBG] F: [-0.019, -0.992, -0.116], R: [-0.179, -0.110, 0.977], U: [-0.983, 0.039, -0.176]
	// Pointing right because the ship rolled 90 deg right:
	// [12316] [DBG] F: [0.974, 0.022, 0.221], R: [-0.002, 0.995, -0.089], U: [-0.222, 0.087, 0.970]
	// Pointing left because the ship rolled 90 deg left:
	// [12316] [DBG] F: [-0.998, 0.000, 0.043], R: [-0.004, 0.995, -0.090], U: [-0.043, -0.090, -0.995]

	// Ship facing down from starting position, so that turret looks straight ahead:
	// [16224][DBG] F: [0.000, 0.997, 0.069], R : [0.000, 0.069, -0.997], U : [-1.000, 0.000, 0.000]

	Vector4 Rs, Us, Fs;
	Matrix4 Heading = GetCurrentHeadingMatrix(Rs, Us, Fs);
	//log_debug("[DBG] [GUN] (1) R: [%0.3f, %0.3f, %0.3f], U: [%0.3f, %0.3f, %0.3f], F: [%0.3f, %0.3f, %0.3f]",
	//	R.x, R.y, R.z, U.x, U.y, U.z, F.x, F.y, F.z);

	// Transform the turret's orientation into the canonical x-y-z axes:
	R = Heading * R;
	U = Heading * U;
	F = Heading * F;
	// At this point the original [R, U, F] should always map to [0,0,1], [-1,0,0], [0,1,0] and this should only
	// change if the turret moves
	//log_debug("[DBG] [GUN] (2) R: [%0.3f, %0.3f, %0.3f], U: [%0.3f, %0.3f, %0.3f], F: [%0.3f, %0.3f, %0.3f]",
	//	R.x, R.y, R.z, U.x, U.y, U.z, F.x, F.y, F.z);

	//float tpitch = atan2(F.y, F.x); // .. range?
	//float tyaw   = acos(F.z); // 0..PI
	//log_debug("[DBG] [GUN] tpitch: %0.3f, tyaw: %0.3f", 	tpitch / DEG2RAD, tyaw / DEG2RAD);

	Matrix4 viewMat = Matrix4(
		-R.x, -U.x, F.x, 0,
		-R.y, -U.y, F.y, 0,
		-R.z, -U.z, F.z, 0,
		0, 0, 0, 1
	);
	Matrix4 rotX;
	rotX.rotateX(180.0f);
	*result = rotX * viewMat.invert();
}

/*
 * Returns the current camera or external matrix for the hyperspace effect.
 */
void PrimarySurface::GetHyperspaceEffectMatrix(Matrix4 *result) {
	Matrix4 rotMatrixFull;

	// SteamVR and DirectSBS use a new tracking system that require a different transform chain
	if (g_bEnableVR) {
		if (PlayerDataTable[*g_playerIndex].gunnerTurretActive) {
			Matrix4 viewMat;
			GetGunnerTurretViewMatrix(&viewMat);
			*result = viewMat * Matrix4().scale(1, -1, 1) * g_VSMatrixCB.fullViewMat * Matrix4().scale(1, -1, 1);
		} else {
			GetCockpitViewMatrix(result);
			*result = g_VSMatrixCB.fullViewMat * (*result);
		}
		return;
	}

	if (PlayerDataTable[*g_playerIndex].gunnerTurretActive)
	{
		GetGunnerTurretViewMatrixSpeedEffect(&rotMatrixFull);
	}
	else
	{
		float yaw, pitch;

		if (PlayerDataTable[*g_playerIndex].Camera.ExternalCamera) {
			yaw = -(float)PlayerDataTable[*g_playerIndex].Camera.Yaw / 65536.0f * 360.0f;
			pitch = (float)PlayerDataTable[*g_playerIndex].Camera.Pitch / 65536.0f * 360.0f;
		}
		else {
			yaw = -(float)PlayerDataTable[*g_playerIndex].MousePositionX / 65536.0f * 360.0f;
			pitch = (float)PlayerDataTable[*g_playerIndex].MousePositionY / 65536.0f * 360.0f;
		}

		Matrix4 rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
		rotMatrixFull.identity();
		rotMatrixYaw.identity();   rotMatrixYaw.rotateY(yaw);
		rotMatrixPitch.identity(); rotMatrixPitch.rotateX(pitch);
		rotMatrixFull = rotMatrixPitch * rotMatrixYaw;
	}

	*result = rotMatrixFull;
}

/*
 * Returns the gunner turret view matrix for the speed effect shaders.
 * If applyHeading is true, then the ship's *inverse* heading is applied to the matrix,
 * which makes the resulting matrix relative to the gunner turret only. This is what we need
 * for the speed effect, because we're only interested in the relative motion between the
 * gunner turret and the ship.
 * If applyHeading is false, then the ship's heading is part of the resulting matrix. This is
 * what we need if we want to transform the global lights or a textue cube into the gunner turret's
 * frame of reference.
 */
void GetGunnerTurretViewMatrixSpeedEffect(Matrix4 *result, Vector3& R, Vector3& U, Vector3& F, bool applyHeading)
{
	// This is what the matrix looks like when looking forward:
	// F: [-0.257, 0.963, 0.080], R: [0.000, 0.083, -0.996], U: [-0.966, -0.256, -0.021]
	static const float factor = 32768.0f;
	/*
	short *Turret = (short *)(0x8B94E0 + 0x21E);
	Vector3 F(Turret[0] / factor, Turret[1] / factor, Turret[2] / factor);
	Vector3 R(Turret[3] / factor, Turret[4] / factor, Turret[5] / factor);
	Vector3 U(Turret[6] / factor, Turret[7] / factor, Turret[8] / factor);
	*/
	F = Vector3(
		PlayerDataTable[*g_playerIndex].gunnerTurretF[0] / factor, 
		PlayerDataTable[*g_playerIndex].gunnerTurretF[1] / factor, 
		PlayerDataTable[*g_playerIndex].gunnerTurretF[2] / factor
	);
	R = Vector3(
		PlayerDataTable[*g_playerIndex].gunnerTurretR[0] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretR[1] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretR[2] / factor
	);
	U = Vector3(
		PlayerDataTable[*g_playerIndex].gunnerTurretU[0] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretU[1] / factor,
		PlayerDataTable[*g_playerIndex].gunnerTurretU[2] / factor
	);

	Vector4 Rs, Us, Fs;
	Matrix4 Heading = GetCurrentHeadingMatrix(Rs, Us, Fs);
	//log_debug("[DBG] [GUN] (1) R: [%0.3f, %0.3f, %0.3f], U: [%0.3f, %0.3f, %0.3f], F: [%0.3f, %0.3f, %0.3f]",
	//	R.x, R.y, R.z, U.x, U.y, U.z, F.x, F.y, F.z);

	// Transform the turret's orientation into the canonical x-y-z axes:
	if (applyHeading)
	{
		R = Heading * R;
		U = Heading * U;
		F = Heading * F;
	}
	// At this point the original [R, U, F] should always map to [0,0,1], [-1,0,0], [0,1,0] and this should only
	// change if the turret moves
	//log_debug("[DBG] [GUN] (2) R: [%0.3f, %0.3f, %0.3f], U: [%0.3f, %0.3f, %0.3f], F: [%0.3f, %0.3f, %0.3f]",
	//	R.x, R.y, R.z, U.x, U.y, U.z, F.x, F.y, F.z);

	Matrix4 viewMat = Matrix4(
		R.x, U.x, -F.x, 0,
		R.y, U.y, -F.y, 0,
		R.z, U.z, -F.z, 0,
		0, 0, 0, 1
	);
	Matrix4 rotX;
	rotX.rotateX(180.0f);
	*result = rotX * viewMat;
}

/*
* Returns the gunner turret view matrix for the speed effect shaders
*/
void GetGunnerTurretViewMatrixSpeedEffect(Matrix4 *result, bool applyHeadingInGunnerTurret)
{
	Vector3 R, U, F;
	GetGunnerTurretViewMatrixSpeedEffect(result, R, U, F, applyHeadingInGunnerTurret);
}

/*
 * Returns either the cockpit view matrix or the gunner turret view matrix.
 */
void GetCraftViewMatrix(Matrix4 *result) {
	const float DEG2RAD = 0.01745f;
	if (PlayerDataTable[*g_playerIndex].gunnerTurretActive)
		GetGunnerTurretViewMatrix(result);
	else
		GetCockpitViewMatrix(result);

	// Apply the head pose matrix to the view matrix to fix the reticle and other 2D elements positioning.
	// With the current CockpitLook headtracking mode, MousePositionX,Y = 0 so the reticle is fixed to the camera
	// It should stay aligned with the craft heading instead.
	if (g_bEnableVR) {
		if (PlayerDataTable[*g_playerIndex].gunnerTurretActive) {
			Matrix4 viewMatrix;
			GetCockpitViewMatrix(&viewMatrix);
			
			// This fixes the position of the reticle in the gunner turrets. This is why:
			// The reticle is now always fixed to the center of the screen. When we turn
			// our heads, we use g_VSMatrixCB.fullViewMat to place the reticle in the right
			// position. The same logic applies for the gunner turret.
			*result = g_VSMatrixCB.fullViewMat * viewMatrix;
		} 
		else
			*result = g_VSMatrixCB.fullViewMat * (*result);
	}
}

/*
 * Computes Heading Difference (this is similar to cockpit inertia; but we don't care about smoothing the effect)
 * Input: The current Heading matrix H, the current forward vector Fs
 * Output: The X,Y,Z displacement
 */
/*
void ComputeHeadingDifference(const Matrix4 &H, Vector4 Fs, Vector4 Us, float fCurSpeed, int playerIndex, float *XDisp, float *YDisp, float *ZDisp) {
	const float g_fCockpitInertia = 0.35f, g_fCockpitMaxInertia = 0.2f;
	static bool bFirstFrame = true;
	static float fLastSpeed = 0.0f;
	static time_t prevT = 0;
	time_t curT = time(NULL);

	// Reset the first frame if the time between successive queries is too big: this
	// implies the game was either paused or a new mission was loaded
	bFirstFrame |= curT - prevT > 2; // Reset if +2s have elapsed
	// Skip the very first frame: there's no inertia to compute yet
	if (bFirstFrame || g_bHyperspaceTunnelLastFrame || g_bHyperspaceLastFrame)
	{
		bFirstFrame = false;
		*XDisp = *YDisp = *ZDisp = 0.0f;
		//log_debug("Resetting X/Y/ZDisp");
		// Update the previous heading vectors
		g_prevFs = Fs;
		g_prevUs = Us;
		prevT = curT;
		fLastSpeed = fCurSpeed;
		return;
	}

	Matrix4 HT = H;
	HT.transpose();
	// Multiplying the current Rs, Us, Fs with H will yield the major axes:
	//Vector4 X = HT * Rs; // --> always returns [1, 0, 0]
	//Vector4 Y = HT * Us; // --> always returns [0, 1, 0]
	//Vector4 Z = HT * Fs; // --> always returns [0, 0, 1]
	//log_debug("[DBG] X: [%0.3f, %0.3f, %0.3f], Y: [%0.3f, %0.3f, %0.3f], Z: [%0.3f, %0.3f, %0.3f]",
	//	X.x, X.y, X.z, Y.x, Y.y, Y.z, Z.x, Z.y, Z.z);

	//Vector4 X = HT * g_prevRs; // --> returns something close to [1, 0, 0]
	Vector4 Y = HT * g_prevUs; // --> returns something close to [0, 1, 0]
	Vector4 Z = HT * g_prevFs; // --> returns something close to [0, 0, 1]
	//log_debug("[DBG] X: [%0.3f, %0.3f, %0.3f], Y: [%0.3f, %0.3f, %0.3f], Z: [%0.3f, %0.3f, %0.3f]",
	//	X.x, X.y, X.z, Y.x, Y.y, Y.z, Z.x, Z.y, Z.z);
	Vector4 curFs(0, 0, 1, 0);
	Vector4 curUs(0, 1, 0, 0);
	Vector4 diffZ = curFs - Z;
	Vector4 diffY = curUs - Y;

	*XDisp = g_fCockpitInertia * diffZ.x;
	*YDisp = g_fCockpitInertia * diffZ.y;
	*ZDisp = g_fCockpitInertia * diffY.x;
	if (*XDisp < -g_fCockpitMaxInertia) *XDisp = -g_fCockpitMaxInertia; else if (*XDisp > g_fCockpitMaxInertia) *XDisp = g_fCockpitMaxInertia;
	if (*YDisp < -g_fCockpitMaxInertia) *YDisp = -g_fCockpitMaxInertia; else if (*YDisp > g_fCockpitMaxInertia) *YDisp = g_fCockpitMaxInertia;
	if (*ZDisp < -g_fCockpitMaxInertia) *ZDisp = -g_fCockpitMaxInertia; else if (*ZDisp > g_fCockpitMaxInertia) *ZDisp = g_fCockpitMaxInertia;

	// Update the previous heading smoothly, otherwise the cockpit may shake a bit
	g_prevFs = 0.1f * Fs + 0.9f * g_prevFs;
	g_prevUs = 0.1f * Us + 0.9f * g_prevUs;
	fLastSpeed = 0.1f * fCurSpeed + 0.9f * fLastSpeed;
	prevT = curT;

	//if (g_HyperspacePhaseFSM == HS_HYPER_ENTER_ST || g_HyperspacePhaseFSM == HS_INIT_ST)
	//if (g_bHyperspaceLastFrame || g_bHyperspaceTunnelLastFrame)
	//	log_debug("[%d] X/YDisp: %0.3f, %0.3f",  g_iHyperspaceFrame, *XDisp, *YDisp);
}
*/

/*
 * Input: _shaderToyAuxBuf (already resolved): Should hold the background (everything minus the cockpit)
 *		  _shaderToyBuf (already resolved): Contains the foreground (only the cockpit) when exiting hyperspace.
 *		  (Probably) unused in all other circumstances.
 * Output: Renders over _offscreenBufferPost and copies to _offscreenBuffer.
 *		   Overwrites _offscreenBufferAsInputShaderResourceView
 *
 * When rendering regular 3D content, we capture the cockpit to the shadertoyBuffers using SelectOffscreenBuffer().
 * These buffers are resolved before this method is called. Here we render the hyperspace effect on a distant,
 * flat screen, and then compose the cockpit, in the form of a flat image (or 2 for the VR path) on top of it.
 * Hyperzoom is computed first when needed.
 */
void PrimarySurface::RenderHyperspaceEffect(D3D11_VIEWPORT *lastViewport,
	ID3D11PixelShader *lastPixelShader, XwaTextureData *lastTextureSelected,
	ID3D11Buffer *lastVertexBuffer, UINT *lastVertexBufStride, UINT *lastVertexBufOffset)
{
	/*
	  Jedi Fallen Order sample hyperspace entry effect:
	  https://youtu.be/GLZoDkbTakg?t=197
	*/
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float x0, y0, x1, y1;
	static float iTime = 0.0f, iTimeAtHyperExit = 0.0f;
	static float fLightRotationAngle = 0.0f;
	float timeInHyperspace = (float)PlayerDataTable[*g_playerIndex].timeInHyperspace;
	float iLinearTime = 0.0f; // We need a "linear" time that we can use to control the speed of the shake and light rotation
	float fShakeAmplitude = 0.0f;
	//bool bBGTextureAvailable = (g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST);
	bool bBGTextureAvailable = (g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST || g_HyperspacePhaseFSM == HS_HYPER_ENTER_ST);
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	D3D11_VIEWPORT viewport{};

	// We need this to ensure backface culling is disabled
	resources->InitRasterizerState(resources->_rasterizerState);

	// Prevent rendering the hyperspace effect multiple times per frame:
	if (g_bHyperspaceEffectRenderedOnCurrentFrame)
		return;
	g_bHyperspaceEffectRenderedOnCurrentFrame = true;

	/*
		Hyperspace Data:
			2: Entering hyperspace
				max time: 489, 553
			4: Traveling through hyperspace (animation plays back at this point)
				max time: 1291, 1290
			3: Exiting hyperspace
				max time: 236, 231
	*/

	this->_deviceResources->BeginAnnotatedEvent(L"RenderHyperspaceEffect");

	// Constants for the post-hyper-exit effect:
	const float T2 = 2.0f; // Time in seconds for the trails
	const float T2_ZOOM = 1.5f; // Time in seconds for the hyperzoom
	const float T_OVERLAP = 1.5f; // Overlap between the trails and the zoom

	static float fXRotationAngle = 0.0f, fYRotationAngle = 0.0f, fZRotationAngle = 0.0f;
	Matrix4 ShakeMat;

	if (g_bHyperDebugMode && g_iHyperStyle == HYPER_INTERDICTION_STYLE)
		g_bInterdictionActive = true;

	// Adjust the time according to the current hyperspace phase
	//switch (PlayerDataTable[*g_playerIndex].hyperspacePhase) 
	switch (g_HyperspacePhaseFSM)
	{
	case HS_HYPER_ENTER_ST:
		// Max internal time: ~500
		// Max shader time: 2.0 (t2)
		g_bKeybExitHyperspace = false;
		resources->InitPixelShader(resources->_hyperZoomPS); // hyperEntryPS is activated after the HyperZoom shader
		timeInHyperspace = timeInHyperspace / 650.0f; // 550.0f
		iTime = lerp(0.0f, 2.0f, timeInHyperspace);
		if (iTime > 2.0f) iTime = 2.0f;
		fShakeAmplitude = lerp(0.0f, 4.0f, timeInHyperspace);
		iLinearTime = iTime;
		g_ShadertoyBuffer.bloom_strength = g_BloomConfig.fHyperStreakStrength;
		//log_debug("[DBG] [INT] Destination Region: %d, Mission: %s",
		//	PlayerDataTable[*g_playerIndex].criticalMessageObjectIndex, xwaMissionFileName);
		break;
	case HS_HYPER_TUNNEL_ST:
	{
		/*
		From Jeremy:
		To increase the time in hyperspace:
		At offset 0029D6, replace 1205 with XXXX.
		Base is 0x0400C00 (?)

		XXXX is a hex value.
		The default value is 0x0512 which correspond to 1298 (5.5s).

		To set 10s, the value will be 2360 (10 * 236). XXXX will be 3809
		*/
		// Max internal time: ~1290 (about 5.5s, it's *tunnelTime / 236.0)
		// Max shader time: 4.0 (arbitrary)
		uint16_t *tunnelTime = (uint16_t *)(0x0400C00 + 0x0029D6); // 0x0400C00 is XWA's base process address.
		//*tunnelTime = 2360;
		resources->InitPixelShader(resources->_hyperTunnelPS);
		//timeInHyperspace = timeInHyperspace / 1290.0f;
		timeInHyperspace = timeInHyperspace / (float )(*tunnelTime); // It's better to read the hyperspace time from this offset
		iTime = lerp(0.0f, 4.0f, timeInHyperspace);

		// Rotate the lights while travelling through the hyper-tunnel:
		for (int i = 0; i < 2; i++) {
			g_LightVector[i].x = (float)cos((fLightRotationAngle + (i * 90.0f)) * 0.01745f);
			g_LightVector[i].y = (float)sin((fLightRotationAngle + (i * 90.0f)) * 0.01745f);
			g_LightVector[i].z = 0.0f;

			// lerp the color of the lights from blue to red if an interdiction is happening
			if (g_bInterdictionActive) {
				const float t2 = min(max(0.0f, 2.0f * timeInHyperspace - 0.5f), 1.0f);
				g_LightColor[i].x = lerp(0.10f, 1.50f, t2);
				g_LightColor[i].y = lerp(0.15f, 0.15f, t2);
				g_LightColor[i].z = lerp(1.50f, 0.10f, t2);
			}
		}
		fShakeAmplitude = lerp(4.0f, 7.0f, timeInHyperspace);
		iLinearTime = 2.0f + iTime;
		g_ShadertoyBuffer.bloom_strength = g_BloomConfig.fHyperTunnelStrength;
		// Re-set the twirl for the tunnel later. This field is used in other places with different meanings
		//g_ShadertoyBuffer.twirl = 1.0f;
		g_ShadertoyBuffer.twirl = g_HyperTwirl;

		if (g_config.StayInHyperspace) {
			if (!g_bKeybExitHyperspace) {
				if (PlayerDataTable[*g_playerIndex].timeInHyperspace > 900 && PlayerDataTable[*g_playerIndex].timeInHyperspace < 1000)
					PlayerDataTable[*g_playerIndex].timeInHyperspace -= 500;
			}
			else {
				PlayerDataTable[*g_playerIndex].timeInHyperspace = 1050;
				g_bKeybExitHyperspace = false;
			}
		}
		break;
	}
	case HS_HYPER_EXIT_ST:
		g_bKeybExitHyperspace = false;
		// Time is reversed here and in post-hyper-exit because this effect was originally
		// the hyper-entry in reverse; but then I changed it and I didn't "un-revert" the
		// time axis. Oh well, yet another TODO for me...
		// Max internal time: ~236
		// Max shader time: 1.5 (t2 minus a small fraction)
		resources->InitPixelShader(resources->_hyperExitPS);
		timeInHyperspace = timeInHyperspace / 200.0f;
		iTime = lerp(T2 + T2_ZOOM - T_OVERLAP, T2_ZOOM, timeInHyperspace);
		//iTime = lerp(0.0f, T2 - T_OVERLAP, timeInHyperspace);
		iTimeAtHyperExit = iTime;
		iLinearTime = 6.0f + ((T2 + T2_ZOOM - T_OVERLAP) - iTime);
		fShakeAmplitude = lerp(7.0f, 0.0f, timeInHyperspace);
		g_ShadertoyBuffer.bloom_strength = g_BloomConfig.fHyperStreakStrength;
		break;
	case HS_POST_HYPER_EXIT_ST:
		// Max internal time: MAX_POST_HYPER_EXIT_FRAMES
		// Max shader time: T2_ZOOM
		resources->InitPixelShader(resources->_hyperZoomPS); // hyperExitPS is activated after the HyperZoom shader
		timeInHyperspace = (float)g_iHyperExitPostFrames / MAX_POST_HYPER_EXIT_FRAMES;
		if (timeInHyperspace > 1.0f) timeInHyperspace = 1.0f;
		iTime = lerp(iTimeAtHyperExit, 0.0f, timeInHyperspace);
		iLinearTime = ((T2 + T2_ZOOM - T_OVERLAP) - iTimeAtHyperExit) + timeInHyperspace;
		//iTime = lerp(iTimeAtHyperExit, T2 + T2_ZOOM - T_OVERLAP, timeInHyperspace);
		g_ShadertoyBuffer.bloom_strength = g_BloomConfig.fHyperStreakStrength;
		break;
	}

	//#ifdef HYPER_OVERRIDE
		
	if (g_bHyperDebugMode) {
		//iTime = g_fHyperTimeOverride;

		static float TimeOverride = 0.0f;
		TimeOverride += 0.01f;
		if (TimeOverride > 2.0f) TimeOverride = 0.0f;
		iTime = TimeOverride;
	}
	//#endif

	// Shake the cockpit if an interdiction is happening
	if (g_bInterdictionActive && g_HyperspacePhaseFSM == HS_HYPER_TUNNEL_ST) {
		Matrix4 RX, RY;
		float fTotalInterdictionShake = g_fInterdictionShake;
		if (g_bEnableVR || g_bSteamVREnabled)
			fTotalInterdictionShake *= g_fInterdictionShakeInVR;
		const float t2 = max(0.0f, (iTime * 1.25f) - 0.9f);
		float shake_amp = 3.0f * t2 * fTotalInterdictionShake;
		float ax = -1.2f * shake_amp * cos(g_fInterdictionAngleScale * 20.0f * t2);
		float ay =  2.3f * shake_amp * sin(g_fInterdictionAngleScale * 20.0f * t2);

		shake_amp = 0.5f * t2 * fTotalInterdictionShake;
		ax += shake_amp * cos(g_fInterdictionAngleScale * 100.0f * t2);
		ay += shake_amp * sin(g_fInterdictionAngleScale * 100.0f * t2);

		RX.rotateX(ax);
		RY.rotateY(ay);
		ShakeMat = RX * RY;
	}

	fLightRotationAngle = 25.0f * iLinearTime * g_fHyperLightRotationSpeed;
	// TODO: Where am I setting the lights for the new shading model?
	//		 Am I setting the ssMask in the RTVs like I do during Execute()? Do I even need to do that?
	
	/*
	// TODO: The extra geometry shader shakes by itself when this block is enabled. Cockpit Inertia kills this
	//       effect, so we need to read that flag from CockpitLook.cfg... or we can just remove this whole block.

	fXRotationAngle = 25.0f * iLinearTime * g_fHyperShakeRotationSpeed;
	fYRotationAngle = 30.0f * iLinearTime * g_fHyperShakeRotationSpeed;
	fZRotationAngle = 35.0f * iLinearTime * g_fHyperShakeRotationSpeed;

	// Shake the cockpit a little bit:
	float fShakeX = cos(fXRotationAngle * 0.01745f);
	float fShakeZ = sin(fZRotationAngle * 0.01745f);
	float fShakeY = cos(fYRotationAngle * 0.01745f);;
	int iShakeX = (int)(fShakeAmplitude * fShakeX);
	int iShakeY = (int)(fShakeAmplitude * fShakeY);
	int iShakeZ = (int)(fShakeAmplitude * fShakeZ);

	if (*xwa::numberOfPlayersInGame == 1 && !g_bCockpitInertiaEnabled) 
	{
		PlayerDataTable[*g_playerIndex].Camera.ShakeX = iShakeX;
		PlayerDataTable[*g_playerIndex].Camera.ShakeY = iShakeY;
		PlayerDataTable[*g_playerIndex].Camera.ShakeZ = iShakeZ;
	}
	*/

	// DEBUG Test the hyperzoom
	/*
	if (g_HyperspacePhaseFSM == HS_HYPER_EXIT_ST || g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST) {
		float fGetTime = iTime - T2_ZOOM + T_OVERLAP;
		log_debug("[DBG] FSM %d, iTime: %0.3f, getTime: %0.3f, bUseHyperZoom: %d, g_iHyperExitPostFrames: %d",
			g_HyperspacePhaseFSM, iTime, fGetTime, bBGTextureAvailable, g_iHyperExitPostFrames);
	}
	*/
	// DEBUG
	bool bDirectSBS = (g_bEnableVR && !g_bUseSteamVR);

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	if (g_bEnableVR)
		GetHyperspaceEffectMatrix(&g_ShadertoyBuffer.viewMat); // New version for SteamVR
	else
		GetCraftViewMatrix(&g_ShadertoyBuffer.viewMat); // Original version

	// Apply the interdiction shake computed before
	if (g_bInterdictionActive && g_HyperspacePhaseFSM == HS_HYPER_TUNNEL_ST)
	{
		g_ShadertoyBuffer.viewMat = ShakeMat * g_ShadertoyBuffer.viewMat;
	}

	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	g_ShadertoyBuffer.tunnel_speed = g_fHyperspaceTunnelSpeed;
	g_ShadertoyBuffer.srand  = g_fHyperspaceRand;
	g_ShadertoyBuffer.iTime  = iTime;
	g_ShadertoyBuffer.VRmode = g_bUseSteamVR ? 2 : (int)bDirectSBS;
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	g_ShadertoyBuffer.hyperspace_phase = g_HyperspacePhaseFSM;

	/*
	if (g_bEnableVR) {
		if (g_HyperspacePhaseFSM == HS_HYPER_TUNNEL_ST)
			g_ShadertoyBuffer.iResolution[1] *= g_fAspectRatio;
	}
	*/
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	//const int CAPTURE_FRAME = 75; // Hyper-entry
	//const int CAPTURE_FRAME = 150; // Tunnel

	if (g_bDumpSSAOBuffers)
	{
		DirectX::SaveDDSTextureToFile(context, resources->_backgroundBuffer, L"C:\\Temp\\_hyperZoomBgInput.dds");
		DirectX::SaveDDSTextureToFile(context, resources->_backgroundAuxBuffer, L"C:\\Temp\\_backgroundAuxBuffer.dds");
	}

	// Pre-render: Apply the hyperzoom if necessary
	// input:  _shadertoyAuxBufSRV (OPT/3D content), _backgroundBufferSRV (stellar background)
	// output: Renders to renderTargetViewPost, then resolves the output to _shadertoyAuxBuf
	if (bBGTextureAvailable)
	{
		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		viewport.Width  = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bUseSteamVR) {
			viewport.Width  = (float)resources->_backbufferWidth;
			viewport.Height = (float)resources->_backbufferHeight;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio      =  g_fAspectRatio;
		g_VSCBuffer.z_override        = -1.0f;
		g_VSCBuffer.sz_override       = -1.0f;
		g_VSCBuffer.mult_z_override   = -1.0f;
		g_VSCBuffer.apply_uv_comp     =  false;
		g_VSCBuffer.bPreventTransform =  0.0f;
		g_VSCBuffer.bFullTransform    =  0.0f;
		if (g_bUseSteamVR)
		{
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			// non-VR and DirectSBS cases:
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// Since the HUD is all rendered on a flat surface, we lose the vrparams that make the 3D object
		// and text float
		g_VSCBuffer.z_override     = 65535.0f;
		g_VSCBuffer.scale_override = 1.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;

		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		if (g_bUseSteamVR)
			resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
		else
			// The original (non-VR) code used _vertexShader:
			resources->InitVertexShader(resources->_vertexShader);

		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->ResolveSubresource(resources->_backgroundBufferAsInput, 0, resources->_backgroundBuffer,
			0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(resources->_backgroundBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_backgroundBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

		if (g_bDumpSSAOBuffers)
		{
			DirectX::SaveDDSTextureToFile(context, resources->_shadertoyAuxBuf, L"C:\\Temp\\_hyperZoomOPTInput.dds");
		}

		// Set the RTV:
		context->OMSetRenderTargets(1, resources->_renderTargetViewPost.GetAddressOf(), NULL);
		// Set the SRVs:
		context->PSSetShaderResources(0, 1, resources->_shadertoyAuxSRV.GetAddressOf());
		context->PSSetShaderResources(2, 1, (g_HyperspacePhaseFSM == HS_HYPER_ENTER_ST) ?
			resources->_backgroundAuxBufferSRV.GetAddressOf() : resources->_backgroundBufferSRV.GetAddressOf());

		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		context->ResolveSubresource(resources->_shadertoyAuxBuf, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(resources->_shadertoyAuxBuf, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

		resources->InitPixelShader((g_HyperspacePhaseFSM == HS_HYPER_ENTER_ST) ? resources->_hyperEntryPS : resources->_hyperExitPS);
	}
	// End of hyperzoom

	// First render: Render the hyperspace effect itself
	// input: None
	// output: renderTargetViewPost
	{
		// Set the new viewport (a full quad covering the full screen)
		viewport.Width  = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bEnableVR) {
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.

		g_VSCBuffer.aspect_ratio      =  g_fAspectRatio;
		g_VSCBuffer.z_override        = -1.0f;
		g_VSCBuffer.sz_override       = -1.0f;
		g_VSCBuffer.mult_z_override   = -1.0f;
		g_VSCBuffer.apply_uv_comp     =  false;
		g_VSCBuffer.bPreventTransform =  0.0f;
		g_VSCBuffer.bFullTransform    =  0.0f;
		g_VSCBuffer.s_V0x08B94CC      = *(float*)0x08B94CC;
		g_VSCBuffer.s_V0x05B46B4      = *(float*)0x05B46B4;
		if (g_bEnableVR) 
		{
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}
		//g_VSCBuffer.viewportScale[3] = 1.0f;
		//g_VSCBuffer.viewportScale[3] = g_fGlobalScale;

		// Since the HUD is all rendered on a flat surface, we lose the vrparams that make the 3D object
		// and text float
		g_VSCBuffer.z_override     = 65535.0f;
		g_VSCBuffer.scale_override = 1.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		//resources->InitPSConstantBuffer3D(resources->_PSConstantBuffer.GetAddressOf(), &g_PSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		if (g_bEnableVR)
			resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
		else
			// The original (non-VR) code used _vertexShader:
			resources->InitVertexShader(resources->_vertexShader);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		
		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};

		context->OMSetRenderTargets(1, rtvs, NULL);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		// Render the right image
		if (g_bEnableVR && !g_bUseSteamVR) {
			// VIEWPORT-RIGHT
			viewport.Width = (float)resources->_backbufferWidth / 2.0f;
			viewport.TopLeftX = (float)viewport.Width;
			viewport.Height = (float)resources->_backbufferHeight;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			resources->InitViewport(&viewport);
			// Set the right projection matrix
			g_VSMatrixCB.projEye[0] = g_FullProjMatrixRight;
			resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

			if (g_bUseSteamVR)
				context->OMSetRenderTargets(1, resources->_renderTargetViewPostR.GetAddressOf(), NULL);
			else
				context->OMSetRenderTargets(1, resources->_renderTargetViewPost.GetAddressOf(), NULL);
			context->Draw(6, 0);
		}
	}
	
	// DEBUG
	/*if (g_iPresentCounter == CAPTURE_FRAME)
	{
		DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatJpeg,
			L"C:\\Temp\\_offscreenBufferPost-0.jpg");
	}*/
	// DEBUG

	// We can't capture the background here (yet). The hyper effects needs to be combined with the
	// hyperzoom effect and that happens when we call hyperComposePS

	// Second render: compose the cockpit over the previous effect
	{
		// Reset the viewport for non-VR mode:
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width	  = g_fCurScreenWidth;
		viewport.Height	  = g_fCurScreenHeight;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);

		// Reset the vertex shader to regular 2D post-process
		// Set the Vertex Shader Constant buffers
		resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
			0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

		// Set/Create the VertexBuffer and set the topology, etc
		UINT stride = sizeof(MainVertex), offset = 0;
		resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_mainInputLayout);
		resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

		// Reset the UV limits for this shader
		GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
		g_ShadertoyBuffer.x0 = x0;
		g_ShadertoyBuffer.y0 = y0;
		g_ShadertoyBuffer.x1 = x1;
		g_ShadertoyBuffer.y1 = y1;
		g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
		g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
		// Tint the bloom red, but only if an interdiction is happening and only
		// after the second half of the hyper tunnel (we don't want to tint the
		// entry into the hypertunnel red).
		if (g_bInterdictionActive && g_HyperspacePhaseFSM > HS_HYPER_ENTER_ST)
			g_ShadertoyBuffer.twirl = min(1.0f, 2.5f * timeInHyperspace);
		else
			g_ShadertoyBuffer.twirl = 0.0f;
		resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

		resources->InitPixelShader(g_bUseSteamVR ? resources->_hyperComposePS_VR : resources->_hyperComposePS);
		// Clear all the render target views
		ID3D11RenderTargetView *rtvs_null[6] = {
			NULL, // Main RTV
			NULL, // Bloom
			NULL, // Depth
			NULL, // Norm Buf
			NULL, // SSAO Mask
			NULL, // SS Mask
		};
		context->OMSetRenderTargets(6, rtvs_null, NULL);

		// DEBUG
		/*
		if (g_iPresentCounter == CAPTURE_FRAME)
		{
			DirectX::SaveWICTextureToFile(context, resources->_shadertoyAuxBuf, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_shadertoyAuxBuf.jpg");
			DirectX::SaveWICTextureToFile(context, resources->_shadertoyBuf, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_shadertoyBuf.jpg");
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBuffer, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_offscreenBuf-1.jpg");
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_offscreenBufferPost-1.jpg");
		}
		*/
		// DEBUG

		// The output from the previous effect will be in offscreenBufferPost, so let's resolve it
		// to _offscreenBufferAsInput to re-use in the next step:
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
		context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
		{
			context->ResolveSubresource(
				resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			context->ResolveSubresource(
				resources->_shadertoyBuf, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		if (!g_bReshadeEnabled) {
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewPost.Get(),
			};
			context->OMSetRenderTargets(1, rtvs, NULL);
		}
		else {
			ID3D11RenderTargetView *rtvs[6] = {
				resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
				resources->_renderTargetViewBloomMask.Get(),
				NULL, // Depth
				NULL, // Norm Buf
				NULL, // SSAO Mask
				NULL, // SS Mask //resources->_renderTargetViewSSMask.Get(),
			};
			context->OMSetRenderTargets(6, rtvs, NULL);
		}
		if (g_bDumpSSAOBuffers) {
			// This is the foreground of the hyperspace effect (the cockpit). We can dump this texture to check
			// that the transparency is OK.
			DirectX::SaveDDSTextureToFile(context, resources->_shadertoyBuf, L"c:\\temp\\_hyperFG.dds");
			DirectX::SaveDDSTextureToFile(context, resources->_shadertoyAuxBuf, L"c:\\temp\\_hyperBG.dds");
			DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferAsInput, L"c:\\temp\\_hyperEffect.dds");
		}
		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[3] = {
			resources->_shadertoySRV.Get(),    // Foreground (cockpit)
			resources->_shadertoyAuxSRV.Get(), // Background (stellar background, hyperzoomed)
			resources->_offscreenAsInputShaderResourceView.Get(), // Previous hyper effect (trails or tunnel)
		};
		context->PSSetShaderResources(0, 3, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		// Capture the background buffer: it should contain the hyper effect + hyper zoom, and we'll
		// need it for the final DeferredPass() below
		context->CopyResource(resources->_backgroundBuffer, resources->_offscreenBufferPost);
		if (g_bDumpSSAOBuffers)
			DirectX::SaveDDSTextureToFile(context, resources->_backgroundBuffer, L"c:\\temp\\_backgroundBufferHyper.dds");
	}

	// Restore the original state: VertexBuffer, Shaders, Topology, Z-Buffer state, etc...
	resources->InitViewport(lastViewport);
	// TODO: None of these functions will actually *apply* any changes if they don't internally see
	//       any difference. The fix is to use a proper InitXXX() above to update the internal state
	//	     of these functions.
	if (lastTextureSelected != NULL) {
		//lastTextureSelected->_refCount++;
		context->PSSetShaderResources(0, 1, lastTextureSelected->_textureView.GetAddressOf());
		//lastTextureSelected->_refCount--;
	}
	resources->InitInputLayout(resources->_inputLayout);
	if (g_bEnableVR)
		this->_deviceResources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
	else
		this->_deviceResources->InitVertexShader(resources->_vertexShader);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitPixelShader(lastPixelShader);
	resources->InitRasterizerState(resources->_rasterizerState);
	if (lastVertexBuffer != NULL)
		resources->InitVertexBuffer(&lastVertexBuffer, lastVertexBufStride, lastVertexBufOffset);
	resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
	resources->InitPSConstantBuffer3D(resources->_PSConstantBuffer.GetAddressOf(), &g_PSCBuffer);

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::RenderFXAA()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderFXAA");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float x0, y0, x1, y1;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	D3D11_VIEWPORT viewport{};

	// We only need the iResolution field from the shadertoy CB in the FXAA shader
	// ... and maybe the UV limits; but that's it. I think we can safely re-use the CB
	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	// Reset the viewport for non-VR mode:
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width    = g_fCurScreenWidth;
	viewport.Height   = g_fCurScreenHeight;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);
	SetScissoRectFullScreen();

	// Reset the vertex shader to regular 2D post-process
	// Set the Vertex Shader Constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

	// Set/Create the VertexBuffer and set the topology, etc
	UINT stride = sizeof(MainVertex), offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);
	resources->InitPixelShader(g_bUseSteamVR ? resources->_fxaaPS_VR : resources->_fxaaPS);
	// Clear all the render target views
	ID3D11RenderTargetView *rtvs_null[5] = {
		NULL, // Main RTV
		NULL, // Bloom
		NULL, // Depth
		NULL, // Norm Buf
		NULL, // SSAO Mask
	};
	context->OMSetRenderTargets(5, rtvs_null, NULL);

	// Do we need to resolve the offscreen buffer?
	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
	context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);

	ID3D11RenderTargetView *rtvs[1] = {
		resources->_renderTargetViewPost.Get(),
	};
	context->OMSetRenderTargets(1, rtvs, NULL);
	// Set the SRVs:
	ID3D11ShaderResourceView *srvs[1] = {
		resources->_offscreenAsInputShaderResourceView.Get(),
	};
	context->PSSetShaderResources(0, 1, srvs);
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
	else
		context->Draw(6, 0);

	// Copy the result (_offscreenBufferPost) to the _offscreenBuffer so that it gets displayed
	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout); // Not sure this is really needed

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::RenderLevels()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderLevels");
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	D3D11_VIEWPORT viewport{};

	// Save the current context
	SaveContext();

	// Apply the constants for this effect
	g_ShadertoyBuffer.twirl = g_fLevelsWhitePoint;
	g_ShadertoyBuffer.bloom_strength = g_fLevelsBlackPoint;
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	// Reset the viewport for non-VR mode:
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width = g_fCurScreenWidth;
	viewport.Height = g_fCurScreenHeight;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);
	SetScissoRectFullScreen();

	// Reset the vertex shader to regular 2D post-process
	// Set the Vertex Shader Constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

	// Set/Create the VertexBuffer and set the topology, etc
	UINT stride = sizeof(MainVertex), offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);
	resources->InitPixelShader(resources->_levelsPS);
	// Clear all the render target views
	ID3D11RenderTargetView *rtvs_null[5] = {
		NULL, // Main RTV
		NULL, // Bloom
		NULL, // Depth
		NULL, // Norm Buf
		NULL, // SSAO Mask
	};
	context->OMSetRenderTargets(5, rtvs_null, NULL);

	// Do we need to resolve the offscreen buffer?
	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
	context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);

	ID3D11RenderTargetView *rtvs[1] = {
		resources->_renderTargetViewPost.Get(),
	};
	context->OMSetRenderTargets(1, rtvs, NULL);
	// Set the SRVs:
	ID3D11ShaderResourceView *srvs[1] = {
		resources->_offscreenAsInputShaderResourceView.Get(),
	};
	context->PSSetShaderResources(0, 1, srvs);
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
	else
		context->Draw(6, 0);

	// Copy the result (_offscreenBufferPost) to the _offscreenBuffer so that it gets displayed
	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore the previous context
	RestoreContext();
	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::RenderStarDebug()
{
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	bool bDirectSBS = (g_bEnableVR && !g_bUseSteamVR);
	float x0, y0, x1, y1;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	GetCraftViewMatrix(&g_ShadertoyBuffer.viewMat);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	//g_ShadertoyBuffer.iTime = 0;
	//g_ShadertoyBuffer.VRmode = bDirectSBS;
	g_ShadertoyBuffer.VRmode = g_bEnableVR ? (bDirectSBS ? 1 : 2) : 0; // 0 = non-VR, 1 = SBS, 2 = SteamVR
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	g_ShadertoyBuffer.y_center = bExternalView ? 0.0f : g_fYCenter;
	g_ShadertoyBuffer.FOVscale = g_fFOVscale;

	// DEBUG: Display the light at index i:
	int i = 1;
	Vector4 xwaLight = Vector4(
		s_XwaGlobalLights[i].PositionX / 32768.0f,
		s_XwaGlobalLights[i].PositionY / 32768.0f,
		s_XwaGlobalLights[i].PositionZ / 32768.0f,
		0.0f);
	// Convert the XWA light direction into viewspace coordinates:
	Vector4 light = g_CurrentHeadingViewMatrix * xwaLight;

	Vector3 L(light.x, light.y, light.z);
	L *= 65536.0f;
	Vector3 p = projectMetric(L, g_viewMatrix, g_FullProjMatrixLeft, false);
	//log_debug("[DBG] p: %0.3f, %0.3f", p.x, p.y);
	g_ShadingSys_PSBuffer.MainLight.x = p.x;
	g_ShadingSys_PSBuffer.MainLight.y = g_bEnableVR ? -p.y : p.y;
	g_ShadingSys_PSBuffer.MainLight.z = light.z;
	resources->InitPSConstantShadingSystem(resources->_shadingSysBuffer.GetAddressOf(), &g_ShadingSys_PSBuffer);

	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
	resources->InitPixelShader(resources->_starDebugPS);
	// We need this to ensure backface culling is disabled
	resources->InitRasterizerState(resources->_rasterizerState);

	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1), 
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

	// Render the star centroid
	{
		// Set the new viewport (a full quad covering the full screen)
		viewport.Width = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bEnableVR) {
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio = g_fAspectRatio;
		g_VSCBuffer.z_override = -1.0f;
		g_VSCBuffer.sz_override = -1.0f;
		g_VSCBuffer.mult_z_override = -1.0f;
		g_VSCBuffer.apply_uv_comp = false;
		g_VSCBuffer.bPreventTransform = 0.0f;
		g_VSCBuffer.bFullTransform = 0.0f;
		if (g_bEnableVR)
		{
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.viewportScale[0] = 2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// These are the same settings we used previously when rendering the HUD during a draw() call.
		// We use these settings to place the HUD at different depths
		g_VSCBuffer.z_override = g_fHUDDepth;
		// The Aiming HUD is now visible in external view using the exterior hook, let's put it at
		// infinity
		if (bExternalView)
			g_VSCBuffer.z_override = 65536.0f;
		if (g_bFloatingAimingHUD)
			g_VSCBuffer.bPreventTransform = 1.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		//resources->FillReticleVertexBuffer(g_fCurInGameWidth, g_fCurInGameHeight);
		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		if (g_bEnableVR)
			resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
		else
			resources->InitVertexShader(resources->_vertexShader);

		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[2] = {
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_ReticleSRV.Get(),
		};
		context->PSSetShaderResources(0, 2, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		if (!g_bEnableVR)
			goto out;

		// Second render: If VR mode is enabled, then compose the previous render with the offscreen buffer
		{
			// Reset the viewport for non-VR mode, post-proc viewport (cover the whole screen)
			viewport.TopLeftX = 0.0f;
			viewport.TopLeftY = 0.0f;
			viewport.Width = g_fCurScreenWidth;
			viewport.Height = g_fCurScreenHeight;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			resources->InitViewport(&viewport);

			// Reset the vertex shader to regular 2D post-process
			// Set the Vertex Shader Constant buffers
			resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
				0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

			// Set/Create the VertexBuffer and set the topology, etc
			UINT stride = sizeof(MainVertex), offset = 0;
			resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
			resources->InitInputLayout(resources->_mainInputLayout);
			resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

			// Reset the UV limits for this shader
			GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
			g_ShadertoyBuffer.x0 = x0;
			g_ShadertoyBuffer.y0 = y0;
			g_ShadertoyBuffer.x1 = x1;
			g_ShadertoyBuffer.y1 = y1;
			g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
			g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
			resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
			resources->InitPixelShader(resources->_addGeomComposePS);

			// The output from the previous effect will be in offscreenBufferPost, so let's resolve it
			// to _shadertoyBuf to use it now:
			context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
			if (g_bUseSteamVR)
				context->ResolveSubresource(
					resources->_shadertoyBuf, D3D11CalcSubresource(0, 1, 1),
					resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

			context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
			};
			context->OMSetRenderTargets(1, rtvs, NULL);
			// Set the SRVs:
			ID3D11ShaderResourceView *srvs[2] = {
				resources->_offscreenAsInputShaderResourceView.Get(), // The current render
				resources->_shadertoySRV.Get(),	 // The effect rendered in the previous pass
			};
			context->PSSetShaderResources(0, 2, srvs);
			if (g_bUseSteamVR)
				context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
			else
				context->Draw(6, 0);
		}
	}

out:
	// Copy the result (_offscreenBufferPost) to the _offscreenBuffer so that it gets displayed
	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout); // Not sure this is really needed
}

/*
 * The large FOV needed for VR causes the reticle to become huge as well. This shader is being reused
 * to resize the reticle to a more reasonable size in VR. It may also help in reducing the distortion
 * that happens when looking near the edges of the screen in VR mode.
 * Render an aiming reticle in cockpit/external view. Made obsolete by Jeremy's exterior hook, but
 * good for debugging the FOVscale and y_center params -- and good for displaying the lights as
 * well.
 */
void PrimarySurface::RenderExternalHUD()
{
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	bool bDirectSBS = (g_bEnableVR && !g_bUseSteamVR);
	float x0, y0, x1, y1;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	const bool bReticleInvisible = g_ReticleCentroid.x < 0.0f || g_ReticleCentroid.y < 0.0f;
	const bool bTriangleInvisible = g_TriangleCentroid.x < 0.0f || g_TriangleCentroid.y < 0.0f;

	// The reticle centroid is not visible and the triangle pointer isn't visible: nothing to do
	if (bReticleInvisible && bTriangleInvisible)
		return;

	this->_deviceResources->BeginAnnotatedEvent(L"RenderExternalHUD");

	// DEBUG
	//g_MetricRecCBuffer.mr_debug_value = g_fDebugFOVscale;
	//resources->InitVSConstantBufferMetricRec(resources->_metricRecVSConstantBuffer.GetAddressOf(), &g_MetricRecCBuffer);
	//resources->InitPSConstantBufferMetricRec(resources->_metricRecPSConstantBuffer.GetAddressOf(), &g_MetricRecCBuffer);
	// DEBUG

	//float sz, rhw;
	//ZToDepthRHW(g_fHUDDepth, &sz, &rhw);
	//log_debug("[DBG] sz: %0.3f, rhw: %0.3f", sz, rhw);

	// g_ReticleCentroid is in in-game coordinates. For the shader, we need to transform that into UVs:
	//float x = g_ReticleCentroid.x / g_fCurInGameWidth, y = g_ReticleCentroid.y / g_fCurInGameHeight;
	float x, y;
	InGameToScreenCoords((UINT)g_nonVRViewport.TopLeftX, (UINT)g_nonVRViewport.TopLeftY,
		(UINT)g_nonVRViewport.Width, (UINT)g_nonVRViewport.Height, g_ReticleCentroid.x, g_ReticleCentroid.y, &x, &y);
	x /= g_fCurScreenWidth;
	y /= g_fCurScreenHeight;

	//log_debug("[DBG] g_ReticleCentroid, in-game coords: %0.3f, %0.3f", g_ReticleCentroid.x, g_ReticleCentroid.y);
	//log_debug("[DBG] ReticleCentroid UV: %0.3f, %0.3f, coords: %0.3f, %0.3f", x, y, x * g_fCurScreenWidth, y * g_fCurScreenHeight);

	// SunCoords[0].xy: Reticle Centroid
	// SunCoords[0].z: Inverse reticle scale
	// SunCoords[0].w: Reticle visible (0 off, 1 on)

	// SunCoords[1].x: Triangle pointer angle
	// SunCoords[1].y: Triangle pointer displacement
	// SunCoords[1].z: Triangle pointer scale (animated)
	// SunCoords[1].w: Render triangle pointer (0 off, 1 on)

	// Send the reticle centroid to the shader:
	g_ShadertoyBuffer.SunCoords[0].x = x;
	g_ShadertoyBuffer.SunCoords[0].y = y;
	g_ShadertoyBuffer.SunCoords[0].z = 1.0f / g_fReticleScale;
	g_ShadertoyBuffer.SunCoords[0].w = (float)(!bReticleInvisible);

	/*static float ang = 0.0f;
	ang += 6.0f * 0.01745f;
	if (ang > PI * 2.0f)
		ang -= (PI * 2.0f);*/
	static float time = 0.0f;
	time += 0.1f;
	if (time > 1.0f) time = 0.0f;
	// Convert the triangle centroid to screen coords:
	//InGameToScreenCoords((UINT)g_nonVRViewport.TopLeftX, (UINT)g_nonVRViewport.TopLeftY,
	//	(UINT)g_nonVRViewport.Width, (UINT)g_nonVRViewport.Height, g_TriangleCentroid.x, g_TriangleCentroid.y, &x, &y);
	//Vector2 TriangleCentroidSC(x, y);
	g_TriangleCentroid -= 0.5f * Vector2(g_fCurInGameWidth, g_fCurInGameHeight);
	// Not sure if multiplying by preserveAspectRatioComp is necessary
	//g_TriangleCentroidSC.x *= g_ShadertoyBuffer.preserveAspectRatioComp[0];
	//g_TriangleCentroidSC.y *= g_ShadertoyBuffer.preserveAspectRatioComp[1];
	float ang = PI + atan2(g_TriangleCentroid.y, g_TriangleCentroid.x);
	g_ShadertoyBuffer.SunCoords[1].x = ang;
	g_ShadertoyBuffer.SunCoords[1].y = g_fTrianglePointerDist;
	g_ShadertoyBuffer.SunCoords[1].z = 0.1f + 0.05f * time;
	g_ShadertoyBuffer.SunCoords[1].w = (float)(!bTriangleInvisible);

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	GetCraftViewMatrix(&g_ShadertoyBuffer.viewMat);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	//g_ShadertoyBuffer.iTime = 0;
	//g_ShadertoyBuffer.VRmode = bDirectSBS;
	g_ShadertoyBuffer.VRmode = g_bEnableVR ? (bDirectSBS ? 1 : 2) : 0; // 0 = non-VR, 1 = SBS, 2 = SteamVR
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	g_ShadertoyBuffer.y_center = bExternalView ? 0.0f : g_fYCenter;
	g_ShadertoyBuffer.FOVscale = g_fFOVscale;
	
	/*/
	// DEBUG: Display light at index i:
	int i = 1;
	Vector4 xwaLight = Vector4(
		s_XwaGlobalLights[i].PositionX / 32768.0f,
		s_XwaGlobalLights[i].PositionY / 32768.0f,
		s_XwaGlobalLights[i].PositionZ / 32768.0f,
		0.0f);
	// Convert the XWA light direction into viewspace coordinates:
	Vector4 light = g_CurrentHeadingViewMatrix * xwaLight;
	
	Vector3 L(light.x, light.y, light.z);
	L *= 65536.0f;
	Vector3 p = projectMetric(L, g_viewMatrix, g_FullProjMatrixLeft);
	//log_debug("[DBG] p: %0.3f, %0.3f", p.x, p.y);
	g_ShadingSys_PSBuffer.MainLight.x = p.x;
	g_ShadingSys_PSBuffer.MainLight.y = g_bEnableVR ? -p.y : p.y;
	g_ShadingSys_PSBuffer.MainLight.z = light.z;
	resources->InitPSConstantShadingSystem(resources->_shadingSysBuffer.GetAddressOf(), &g_ShadingSys_PSBuffer);
	*/
	
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
	resources->InitPixelShader(g_bUseSteamVR ? resources->_externalHUDPS_VR : resources->_externalHUDPS);
	// We need this to ensure backface culling is disabled
	resources->InitRasterizerState(resources->_rasterizerState);

	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1), 
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
	// Resolve the Reticle buffer
	{
		context->ResolveSubresource(resources->_ReticleBufAsInput, 0, resources->_ReticleBufMSAA, 0, BACKBUFFER_FORMAT);
		if (g_bDumpSSAOBuffers) {
			DirectX::SaveWICTextureToFile(context, resources->_ReticleBufAsInput, GUID_ContainerFormatPng,
				L"C:\\Temp\\_reticleBufAsInput.png");
		}
	}

	// Render the external HUD
	{
		// Set the new viewport (a full quad covering the full screen)
		viewport.Width  = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bEnableVR) {
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio      =  g_fAspectRatio;
		g_VSCBuffer.z_override        = -1.0f;
		g_VSCBuffer.sz_override       = -1.0f;
		g_VSCBuffer.mult_z_override   = -1.0f;
		g_VSCBuffer.apply_uv_comp     =  false;
		g_VSCBuffer.bPreventTransform =  0.0f;
		g_VSCBuffer.bFullTransform    =  0.0f;
		if (g_bEnableVR)
		{
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// These are the same settings we used previously when rendering the HUD during a draw() call.
		// We use these settings to place the HUD at different depths
		g_VSCBuffer.z_override = g_fHUDDepth;
		// The Aiming HUD is now visible in external view using the exterior hook, let's put it at
		// infinity
		if (bExternalView)
			g_VSCBuffer.z_override = 65536.0f;
		if (g_bFloatingAimingHUD)
			g_VSCBuffer.bPreventTransform = 1.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		//resources->FillReticleVertexBuffer(g_fCurInGameWidth, g_fCurInGameHeight);
		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		//resources->InitVertexBuffer(resources->_reticleVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		if (g_bEnableVR)
			resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
		else
			resources->InitVertexShader(resources->_vertexShader);

		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[2] = {
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_ReticleSRV.Get(),
		};
		context->PSSetShaderResources(0, 2, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		if (!g_bEnableVR)
			goto out;

		if (g_bDumpSSAOBuffers) {
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_offscreenBufPostExternalHUD.jpg");
		}

		// Second render: If VR mode is enabled, then compose the previous render with the offscreen buffer
		{
			// Reset the viewport for non-VR mode, post-proc viewport (cover the whole screen)
			viewport.TopLeftX = 0.0f;
			viewport.TopLeftY = 0.0f;
			viewport.Width    = g_fCurScreenWidth;
			viewport.Height   = g_fCurScreenHeight;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			resources->InitViewport(&viewport);

			// Reset the vertex shader to regular 2D post-process
			// Set the Vertex Shader Constant buffers
			resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
				0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

			// Set/Create the VertexBuffer and set the topology, etc
			UINT stride = sizeof(MainVertex), offset = 0;
			resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
			resources->InitInputLayout(resources->_mainInputLayout);
			resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

			// Reset the UV limits for this shader
			GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
			g_ShadertoyBuffer.x0 = x0;
			g_ShadertoyBuffer.y0 = y0;
			g_ShadertoyBuffer.x1 = x1;
			g_ShadertoyBuffer.y1 = y1;
			g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
			g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
			resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
			resources->InitPixelShader(resources->_addGeomComposePS);

			// The output from the previous effect will be in offscreenBufferPost, so let's resolve it
			// to _shadertoyBuf to use it now:
			context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
			if (g_bUseSteamVR)
				context->ResolveSubresource(
					resources->_shadertoyBuf, D3D11CalcSubresource(0, 1, 1),
					resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

			context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
			};
			context->OMSetRenderTargets(1, rtvs, NULL);
			// Set the SRVs:
			ID3D11ShaderResourceView *srvs[2] = {
				resources->_offscreenAsInputShaderResourceView.Get(), // The current render
				resources->_shadertoySRV.Get(),	 // The effect rendered in the previous pass
			};
			context->PSSetShaderResources(0, 2, srvs);
			if (g_bUseSteamVR)
				context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
			else
				context->Draw(6, 0);
		}
	}

out:
	// Copy the result (_offscreenBufferPost) to the _offscreenBuffer so that it gets displayed
	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout); // Not sure this is really needed

	this->_deviceResources->EndAnnotatedEvent();
}

void ReOrtho(Vector4& R, Vector4& U, Vector4& F)
{
	Vector3 R3 = Vector3(R.x, R.y, R.z);
	Vector3 U3 = Vector3(U.x, U.y, U.z);
	Vector3 F3 = Vector3(F.x, F.y, F.z);
	F3 = U3.cross(R3);
	U3 = R3.cross(F3);
	R3 = F3.cross(U3);

	R = R3.normalize();
	U = U3.normalize();
	F = F3.normalize();
}

void CubeMapEditResetAngles()
{
	g_CubeMaps.editAngX = 0;
	g_CubeMaps.editAngY = 0;
	g_CubeMaps.editAngZ = 0;
	g_CubeMaps.editOvrAngX = 0;
	g_CubeMaps.editOvrAngY = 0;
	g_CubeMaps.editOvrAngZ = 0;
	g_CubeMaps.editParamsModified = false;
	g_CubeMaps.editPrevRegion = 0xFFFF;
}

void CubeMapEditResetRUF()
{
	g_CubeMaps.editAllRegionsR = Vector4(1, 0, 0, 0);
	g_CubeMaps.editAllRegionsU = Vector4(0, 1, 0, 0);
	g_CubeMaps.editAllRegionsF = Vector4(0, 0, -1, 0);

	g_CubeMaps.editAllRegionsOvrR = Vector4(1, 0, 0, 0);
	g_CubeMaps.editAllRegionsOvrU = Vector4(0, 1, 0, 0);
	g_CubeMaps.editAllRegionsOvrF = Vector4(0, 0, -1, 0);
	for (int i = 0; i < MAX_MISSION_REGIONS; i++)
	{
		g_CubeMaps.RVector(i) = g_CubeMaps.editAllRegionsR;
		g_CubeMaps.UVector(i) = g_CubeMaps.editAllRegionsU;
		g_CubeMaps.FVector(i) = g_CubeMaps.editAllRegionsF;

		g_CubeMaps.OvrRVector(i) = g_CubeMaps.editAllRegionsOvrR;
		g_CubeMaps.OvrUVector(i) = g_CubeMaps.editAllRegionsOvrU;
		g_CubeMaps.OvrFVector(i) = g_CubeMaps.editAllRegionsOvrF;
	}
	g_CubeMaps.editParamsModified = false;
}

void CubeMapEditIncrAngX(float mult, bool overlay)
{
	if (overlay)
		g_CubeMaps.editOvrAngX += mult * g_CubeMaps.editAngIncr;
	else
		g_CubeMaps.editAngX += mult * g_CubeMaps.editAngIncr;
	g_CubeMaps.editParamsModified = true;
}

void CubeMapEditIncrAngY(float mult, bool overlay)
{
	if (overlay)
		g_CubeMaps.editOvrAngY += mult * g_CubeMaps.editAngIncr;
	else
		g_CubeMaps.editAngY += mult * g_CubeMaps.editAngIncr;
	g_CubeMaps.editParamsModified = true;
}

void CubeMapEditIncrAngZ(float mult, bool overlay)
{
	if (overlay)
		g_CubeMaps.editOvrAngZ += mult * g_CubeMaps.editAngIncr;
	else
		g_CubeMaps.editAngZ += mult * g_CubeMaps.editAngIncr;
	g_CubeMaps.editParamsModified = true;
}

void PrimarySurface::RenderDefaultBackground(bool drawCubeMap, bool drawCubeMapOvr)
{
	if (!g_bRenderDefaultStarfield || !g_bRendering3D || g_bDefaultStarfieldRendered)
		return;

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;

	float x0, y0, x1, y1;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	const bool bGunnerTurret = PlayerDataTable[*g_playerIndex].gunnerTurretActive;
	Matrix4 cubeMapRot, ovrCubeMapRot;

	this->_deviceResources->BeginAnnotatedEvent(L"RenderDefaultBackground");

	EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
	renderer->SaveContext();

	const bool playerInHangar = (g_playerInHangar != nullptr && *g_playerInHangar);
	const int cameraObjIdx = PlayerDataTable[*g_playerIndex].Camera.CraftIndex;
	//const int objectIndex  = PlayerDataTable[*g_playerIndex].objectIndex;
	// If the external camera is enabled and objectIndex != cameraObjIdx, then the camera is
	// trained on a ship that is not controlled by the player. In that case, the heading of
	// the player's ship should not affect the current view.
	//const bool bUseHeading = !bExternalView || (cameraObjIdx == objectIndex);
	//const bool bUseHeading = true;

	Vector4 Rs, Us, Fs;
	Matrix4 Heading, ViewMatrix;
	// The following transform chain was copied from RenderSkyBox() because why duplicate
	// efforts? We just need to make sure the direction vector in the shader is the same
	// we used in PixelShaderVRGeom
	if (g_bUseSteamVR)
	{
		ViewMatrix = g_VSMatrixCB.fullViewMat; // See RenderSpeedEffect() for details
		ViewMatrix.invert();

		// The skymap appears to be upside down, so let's rotate it around the
		// Z axis to recover the regular orientation:
		Matrix4 SkyMapRotation = Matrix4().rotateZ(180.0f);

		if (bGunnerTurret)
		{
			Heading = GetCurrentHeadingViewMatrix(false);
			Heading.invert();
			g_ShadertoyBuffer.viewMat = Heading;
		}
		else
		{
			/*if (bUseHeading)*/ Heading = GetCurrentHeadingMatrix(Rs, Us, Fs, false);
			Matrix4 S = Matrix4().scale(-1, -1, 1);
			ViewMatrix = S * ViewMatrix * S * Heading;

			// ViewMatrix maps OPT-World coords to "Normal Mapping"/DX11 Viewspace coords:
			// X+ (Rt, OPT) maps to X+
			// Z+ (Up, OPT) maps to Y+
			// Y- (Fd, OPT) maps to Z+
			// In order to map from DX11 Viewspace coords to DX11 World coords, we need
			// to invert ViewMatrix and then rename Z+ --> Y+ and Z+ --> Y-
			Matrix4 swapScale({ 1,0,0,0,  0,0,1,0,  0,-1,0,0,  0,0,0,1 });

			ViewMatrix.invert();
			// The damnedest thing happened here... We're rendering a single quad, and we're
			// in this path right after we update fullViewMat, so the matrix should be valid.
			// And yet, when the external camera is enabled in VR, I get the "swimming background"
			// effect. But why? Is the matrix not orthonormal in external view?
			g_ShadertoyBuffer.viewMat = SkyMapRotation * swapScale * ViewMatrix;
		}
	}
	else
	{
		// Non-VR path:
		Matrix4 swap({ 1,0,0,0,  0,0,1,0,  0,1,0,0,  0,0,0,1 });

		// When the hangar is in external view, we need to use a different camera:
		if (playerInHangar && g_playerIndex != nullptr)
		{
			float yaw   = PlayerDataTable[*g_playerIndex].Camera.CraftYaw   / 65536.0f * 360.0f;
			float pitch = PlayerDataTable[*g_playerIndex].Camera.CraftPitch / 65536.0f * 360.0f;
			//Rz (roll) * Ry (yaw) * Rx (pitch);
			Heading = Matrix4().rotateY(-yaw) * Matrix4().rotateX(-pitch);
		}
		else
		{
			/*if (bUseHeading)*/ Heading = GetPlayerCraftMatrix(Rs, Us, Fs, 1.0f, true, false);
		}
		GetCockpitViewMatrixSpeedEffect(&ViewMatrix, true);
		ViewMatrix = swap * Heading * swap * ViewMatrix;
		g_ShadertoyBuffer.viewMat = ViewMatrix;
	}

	int region = 0;
	const bool renderCubeMapInThisRegion      = RenderCubeMapInThisRegion(&region);
	const bool renderIllumCubeMapInThisRegion = RenderIllumCubeMapInThisRegion();
	const bool renderOvrCubeMapInThisRegion   = RenderOverlayCubeMapInThisRegion();
	const bool renderCubeMap    = (renderCubeMapInThisRegion    || g_CubeMaps.bRenderAllRegions);
	const bool renderOvrCubeMap = (renderOvrCubeMapInThisRegion || g_CubeMaps.bAllRegionsOvr);

	// If we just jumped to a new region, and we're in edit mode, then we need to update
	// the edit angles...
	g_CubeMaps.editCurRegion = GetCurrentCubeMapRegion();
	// Only the "standard" (azimuth/elevation) mode needs to get the edit angles copied from
	// the .ini file. The "local_coords" format resets the edit angles to 0 every frame.
	if (g_CubeMaps.editMode == CubeMapEditMode::AZIMUTH_ELEVATION &&
		g_CubeMaps.editCurRegion != g_CubeMaps.editPrevRegion)
	{
		// If we switched regions, or if we switched from AllRegions to one region, then
		// set the edit angles...
		if (g_CubeMaps.editCurRegion >= 0 && g_CubeMaps.editCurRegion < MAX_MISSION_REGIONS)
		{
			g_CubeMaps.editAngX = g_CubeMaps.regionAngX[g_CubeMaps.editCurRegion];
			g_CubeMaps.editAngY = g_CubeMaps.regionAngY[g_CubeMaps.editCurRegion];
			g_CubeMaps.editAngZ = g_CubeMaps.regionAngZ[g_CubeMaps.editCurRegion];

			g_CubeMaps.editOvrAngX = g_CubeMaps.regionOvrAngX[g_CubeMaps.editCurRegion];
			g_CubeMaps.editOvrAngY = g_CubeMaps.regionOvrAngY[g_CubeMaps.editCurRegion];
			g_CubeMaps.editOvrAngZ = g_CubeMaps.regionOvrAngZ[g_CubeMaps.editCurRegion];
		}
		else
		{
			g_CubeMaps.editAngX = g_CubeMaps.allRegionsAngX;
			g_CubeMaps.editAngY = g_CubeMaps.allRegionsAngY;
			g_CubeMaps.editAngZ = g_CubeMaps.allRegionsAngZ;

			g_CubeMaps.editOvrAngX = g_CubeMaps.allRegionsOvrAngX;
			g_CubeMaps.editOvrAngY = g_CubeMaps.allRegionsOvrAngY;
			g_CubeMaps.editOvrAngZ = g_CubeMaps.allRegionsOvrAngZ;
		}
	}
	g_CubeMaps.editPrevRegion = g_CubeMaps.editCurRegion;

	// This part needs some explanation.
	// The DefaultStarfield is rendered all the time, and we're using the same path to render
	// cubemaps. However, if we should render a cubemap in this region/mission, but cubemaps
	// are disabled, that means we shouldn't render a cubemap at all, and we can skip to the
	// end of this function. This fixes an artifact where the cubemap shows through the Sun's
	// corona, and also saves us a draw() call that won't be visible in the end.
	// ... We should also disable cubemaps if we're in hyperspace!
	const bool bInHyperspace = (g_HyperspacePhaseFSM != HS_INIT_ST);
	if (renderCubeMap && (!g_config.EnableCubeMaps || bInHyperspace))
		goto out;

	const bool bPlayerInHangar = (!g_CubeMaps.bUseNewOrientation) && (g_playerInHangar != nullptr ? (*g_playerInHangar) : false);
	float angX = bPlayerInHangar ? g_CubeMaps.hangarAngX : g_CubeMaps.allRegionsAngX;
	float angY = bPlayerInHangar ? g_CubeMaps.hangarAngY : g_CubeMaps.allRegionsAngY;
	float angZ = bPlayerInHangar ? g_CubeMaps.hangarAngZ : g_CubeMaps.allRegionsAngZ;
	float ovrAngX = bPlayerInHangar ? g_CubeMaps.hangarOvrAngX : g_CubeMaps.allRegionsOvrAngX;
	float ovrAngY = bPlayerInHangar ? g_CubeMaps.hangarOvrAngY : g_CubeMaps.allRegionsOvrAngY;
	float ovrAngZ = bPlayerInHangar ? g_CubeMaps.hangarOvrAngZ : g_CubeMaps.allRegionsOvrAngZ;
	if (renderCubeMapInThisRegion)
	{
		angX = bPlayerInHangar ? g_CubeMaps.hangarAngX : g_CubeMaps.regionAngX[region];
		angY = bPlayerInHangar ? g_CubeMaps.hangarAngY : g_CubeMaps.regionAngY[region];
		angZ = bPlayerInHangar ? g_CubeMaps.hangarAngZ : g_CubeMaps.regionAngZ[region];
		ovrAngX = bPlayerInHangar ? g_CubeMaps.hangarOvrAngX : g_CubeMaps.regionOvrAngX[region];
		ovrAngY = bPlayerInHangar ? g_CubeMaps.hangarOvrAngY : g_CubeMaps.regionOvrAngY[region];
		ovrAngZ = bPlayerInHangar ? g_CubeMaps.hangarOvrAngZ : g_CubeMaps.regionOvrAngZ[region];
	}

	const int editRegion = renderCubeMapInThisRegion ? region : -1;
	switch (g_CubeMaps.editMode)
	{
		case CubeMapEditMode::LOCAL_COORDS:
		{
			Vector4 R = g_CubeMaps.RVector(editRegion);
			Vector4 U = g_CubeMaps.UVector(editRegion);
			Vector4 F = g_CubeMaps.FVector(editRegion);

			Vector4 ovrR = g_CubeMaps.OvrRVector(editRegion);
			Vector4 ovrU = g_CubeMaps.OvrUVector(editRegion);
			Vector4 ovrF = g_CubeMaps.OvrFVector(editRegion);

			angX = -g_CubeMaps.editAngX;
			angY = -g_CubeMaps.editAngY;
			angZ = -g_CubeMaps.editAngZ;
			ovrAngX = -g_CubeMaps.editOvrAngX;
			ovrAngY = -g_CubeMaps.editOvrAngY;
			ovrAngZ = -g_CubeMaps.editOvrAngZ;
			const Matrix4 Rx = Matrix4().rotateX(angX);
			const Matrix4 Ry = Matrix4().rotateY(angY);
			const Matrix4 Rz = Matrix4().rotateZ(angZ);
			const Matrix4 ovrRx = Matrix4().rotateX(ovrAngX);
			const Matrix4 ovrRy = Matrix4().rotateY(ovrAngY);
			const Matrix4 ovrRz = Matrix4().rotateZ(ovrAngZ);

			Matrix4 M, Minv;
			Matrix4 ovrM, ovrMinv;
			{
				float mInv[16] = { R.x, U.x, -F.x, 0,
				                   R.y, U.y, -F.y, 0,
				                   R.z, U.z, -F.z, 0,
				                   0, 0, 0, 1 };
				float m[16] = { R.x, R.y, R.z, 0,
				                U.x, U.y, U.z, 0,
				                -F.x, -F.y, -F.z, 0,
				                0, 0, 0, 1 };
				// Multiplying F = M * F moves F in the same direction as F = Ry * F
				M.set(m);
				Minv.set(mInv);

				float ovrmInv[16] = {
					ovrR.x, ovrU.x, -ovrF.x, 0,
					ovrR.y, ovrU.y, -ovrF.y, 0,
				    ovrR.z, ovrU.z, -ovrF.z, 0,
				    0, 0, 0, 1 };
				float ovrm[16] = {
					ovrR.x, ovrR.y, ovrR.z, 0,
					ovrU.x, ovrU.y, ovrU.z, 0,
					-ovrF.x, -ovrF.y, -ovrF.z, 0,
					0, 0, 0, 1 };
				ovrM.set(ovrm);
				ovrMinv.set(ovrmInv);
			}
			Matrix4 Rot, ovrRot;

			if (g_CubeMaps.editAngX != 0) Rot = M * Rx * Minv;
			if (g_CubeMaps.editAngY != 0) Rot = M * Ry * Minv;
			if (g_CubeMaps.editAngZ != 0) Rot = M * Rz * Minv;
			R = Rot * R;
			U = Rot * U;
			F = Rot * F;
			ReOrtho(R, U, F);
			g_CubeMaps.RVector(editRegion) = R;
			g_CubeMaps.UVector(editRegion) = U;
			g_CubeMaps.FVector(editRegion) = F;

			if (g_CubeMaps.editOvrAngX != 0) ovrRot = ovrM * ovrRx * ovrMinv;
			if (g_CubeMaps.editOvrAngY != 0) ovrRot = ovrM * ovrRy * ovrMinv;
			if (g_CubeMaps.editOvrAngZ != 0) ovrRot = ovrM * ovrRz * ovrMinv;
			ovrR = ovrRot * ovrR;
			ovrU = ovrRot * ovrU;
			ovrF = ovrRot * ovrF;
			ReOrtho(ovrR, ovrU, ovrF);
			g_CubeMaps.OvrRVector(editRegion) = ovrR;
			g_CubeMaps.OvrUVector(editRegion) = ovrU;
			g_CubeMaps.OvrFVector(editRegion) = ovrF;

			{
				float m[16] = { R.x, R.y, R.z, 0,
				                U.x, U.y, U.z, 0,
				                -F.x, -F.y, -F.z, 0,
				                0, 0, 0, 1 };
				cubeMapRot.set(m);
				cubeMapRot.transpose(); // Not sure why we need this, but it works!
				Vector3 Vec = RotationMatrixToEulerAngles(cubeMapRot);

				float ovrm[16] = {
					ovrR.x, ovrR.y, ovrR.z, 0,
					ovrU.x, ovrU.y, ovrU.z, 0,
					-ovrF.x, -ovrF.y, -ovrF.z, 0,
					0, 0, 0, 1 };
				ovrCubeMapRot.set(ovrm);
				ovrCubeMapRot.transpose(); // Not sure why we need this, but it works!
				Vector3 ovrVec = RotationMatrixToEulerAngles(ovrCubeMapRot);

				if (!playerInHangar)
				{
					if (g_CubeMaps.editOverlays)
						log_debug_vr("Rotation X: %0.3f, Y: %0.3f, Z: %0.3f",
							ovrVec.x, ovrVec.y, ovrVec.z);
					else
						log_debug_vr("Rotation X: %0.3f, Y: %0.3f, Z: %0.3f",
							Vec.x, Vec.y, Vec.z);
				}

				if (g_CubeMaps.editParamsModified)
				{
					SaveCubeMapRotationToIniFile(editRegion,
						Vec.x, Vec.y, Vec.z,
						ovrVec.x, ovrVec.y, ovrVec.z);
					g_CubeMaps.editParamsModified = false;
				}
			}

			CubeMapEditResetAngles();
			break;
		}
		case CubeMapEditMode::AZIMUTH_ELEVATION:
		{
			angX = g_CubeMaps.editAngX;
			angY = g_CubeMaps.editAngY;
			angZ = g_CubeMaps.editAngZ;

			ovrAngX = g_CubeMaps.editOvrAngX;
			ovrAngY = g_CubeMaps.editOvrAngY;
			ovrAngZ = g_CubeMaps.editOvrAngZ;
			if (!playerInHangar)
			{
				if (g_CubeMaps.editOverlays)
					log_debug_vr("Rotation X: %0.3f, Y: %0.3f, Z: %0.3f",
						ovrAngX, ovrAngY, ovrAngZ);
				else
					log_debug_vr("Rotation X: %0.3f, Y: %0.3f, Z: %0.3f",
						angX, angY, angZ);
			}
			const Matrix4 Rx = Matrix4().rotateX(angX);
			const Matrix4 Ry = Matrix4().rotateY(angY);
			const Matrix4 Rz = Matrix4().rotateZ(angZ);
			const Matrix4 ovrRx = Matrix4().rotateX(ovrAngX);
			const Matrix4 ovrRy = Matrix4().rotateY(ovrAngY);
			const Matrix4 ovrRz = Matrix4().rotateZ(ovrAngZ);
			cubeMapRot = Rz * Ry * Rx;
			ovrCubeMapRot = ovrRx * ovrRy * ovrRz;

			if (g_CubeMaps.editParamsModified)
			{
				SaveCubeMapRotationToIniFile(editRegion,
					g_CubeMaps.editAngX, g_CubeMaps.editAngY, g_CubeMaps.editAngZ,
					g_CubeMaps.editOvrAngX, g_CubeMaps.editOvrAngY, g_CubeMaps.editOvrAngZ);
				g_CubeMaps.editParamsModified = false;
			}
			break;
		}
		case CubeMapEditMode::DISABLED:
		{
			const Matrix4 Rx = Matrix4().rotateX(angX);
			const Matrix4 Ry = Matrix4().rotateY(angY);
			const Matrix4 Rz = Matrix4().rotateZ(angZ);
			const Matrix4 ovrRx = Matrix4().rotateX(ovrAngX);
			const Matrix4 ovrRy = Matrix4().rotateY(ovrAngY);
			const Matrix4 ovrRz = Matrix4().rotateZ(ovrAngZ);
			cubeMapRot = Rz * Ry * Rx;
			ovrCubeMapRot = ovrRx * ovrRy * ovrRz;
			break;
		}
	}
	{
		if (g_CubeMaps.bUseNewOrientation)
		{
			//const Matrix4 swap({ 1,0,0,0,  0,0,1,0,  0,1,0,0,  0,0,0,1 });
			//const Matrix4 swapFlip({ -1,0,0,0,  0,0,1,0,  0,-1,0,0,  0,0,0,1 });
			//const Matrix4 swapFlipInv({ -1,0,0,0,  0,0,-1,0,  0,1,0,0,  0,0,0,1 });
			//const Matrix4 rotX = Matrix4().rotateX(-90.0f);
			//Matrix4 viewMat = rotX * swapFlipInv * swap * g_BackdropTransform * swap * swapFlip;
			// preSwap and postSwap apply the same transforms as in the previous line:
			const Matrix4 preSwap( { -1,0,0,0,  0,1,0,0,   0,0,-1,0,  0,0,0,1 });
			const Matrix4 postSwap({ -1,0,0,0,  0,0,-1,0,  0,-1,0,0,  0,0,0,1 });
			Matrix4 viewMat = postSwap * g_BackdropTransform * preSwap;
			g_ShadertoyBuffer.viewMat   = cubeMapRot * viewMat;
			g_ShadertoyBuffer.secondMat = ovrCubeMapRot * viewMat;
		}
		else
		{
			Matrix4 viewMat = g_ShadertoyBuffer.viewMat;
			g_ShadertoyBuffer.viewMat   = cubeMapRot * viewMat;
			g_ShadertoyBuffer.secondMat = ovrCubeMapRot * viewMat;
		}
	}

	// An HDR cubemap's sun: its direction in the space of the skybox's rays, for its flare
	// (PrepareHDRSunFlare()). viewMat maps the rays to the cubemap; this is the inverse.
	{
		HDRRegionSettings hdrSet;
		const HDRCubeMapInfo* hdr = GetActiveHDRCubeMap(hdrSet);
		if (renderCubeMap && hdr != nullptr && hdr->bHasSun)
		{
			Matrix4 inv = g_ShadertoyBuffer.viewMat;
			inv.invert();
			const Vector4 d = inv * Vector4(hdr->sunDir[0], hdr->sunDir[1], hdr->sunDir[2], 0.0f);
			const float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
			if (len > 0.0f)
			{
				g_HDRSunViewDir = Vector3(d.x / len, d.y / len, d.z / len);
				g_bHDRSunInView = g_HDRSunViewDir.z > 0.0f;
			}
		}
	}

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	//g_ShadertoyBuffer.VRmode = g_bEnableVR ? (bDirectSBS ? 1 : 2) : 0; // 0 = non-VR, 1 = SBS, 2 = SteamVR
	g_ShadertoyBuffer.VRmode = renderCubeMap ? 4 : 3; /* Render DefaultStarfield.dds */
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	// This setting (y_center) interacts with g_MetricRecCBuffer.mr_y_center, even if they're
	// actually different values used in different places (one is a VS constant, the other is
	// a post-proc PS constant). Now that g_MetricRecCBuffer is applied on every frame, we need
	// to go back to the old behavior where an external view needs y_center = 0, otherwise the
	// background will "swim" again:
	g_ShadertoyBuffer.y_center = bExternalView ? 0.0f : g_fYCenter;
	g_ShadertoyBuffer.FOVscale = g_fFOVscale;

	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
	resources->InitPixelShader(g_bUseSteamVR ? resources->_externalHUDPS_VR : resources->_externalHUDPS);
	// We need this to ensure backface culling is disabled
	resources->InitRasterizerState(resources->_rasterizerState);
	// _mainDepthState is D3D11_COMPARISON_ALWAYS, so the starfield should always be displayed
	resources->InitDepthStencilState(resources->_mainDepthState, nullptr);

	// We're rendering the default starfield *after* the backdrops. That means that the
	// destination RTV may already have a populated alpha channel. Since we want to preserve
	// the existing render, we need a custom blending operation.
	// For the non-VR path, the custom blending is done in the ExternalHUD pixel shader.
	// For the VR path, we need two (2) renders. The first pass renders the skybox, the
	// second render does the blending.
	// s_transparentBlendState is the regular blend mode, and it's the same as
	// Direct3DDevice::EnableTransparency().
	static ComPtr<ID3D11BlendState> s_transparentBlendState = nullptr;
	if (s_transparentBlendState == nullptr)
	{
		D3D11_BLEND_DESC transparentBlendDesc{};
		transparentBlendDesc.AlphaToCoverageEnable       = FALSE;
		transparentBlendDesc.IndependentBlendEnable      = FALSE;
		transparentBlendDesc.RenderTarget[0].BlendEnable = TRUE;
		transparentBlendDesc.RenderTarget[0].SrcBlend  = D3D11_BLEND_SRC_ALPHA;
		transparentBlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		transparentBlendDesc.RenderTarget[0].BlendOp   = D3D11_BLEND_OP_ADD;
		transparentBlendDesc.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_SRC_ALPHA;
		transparentBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		transparentBlendDesc.RenderTarget[0].BlendOpAlpha   = D3D11_BLEND_OP_ADD;
		transparentBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		device->CreateBlendState(&transparentBlendDesc, &s_transparentBlendState);
	}
	resources->InitBlendState(s_transparentBlendState, nullptr);

	// Render the default background.
	// For the non-VR path, the blending is done here too.
	{
		// Set the new viewport (a full quad covering the full screen)
		viewport.Width  = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bEnableVR) {
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio      =  g_fAspectRatio;
		g_VSCBuffer.z_override        = -1.0f;
		g_VSCBuffer.sz_override       = -1.0f;
		g_VSCBuffer.mult_z_override   = -1.0f;
		g_VSCBuffer.apply_uv_comp     =  false;
		g_VSCBuffer.bPreventTransform =  0.0f;
		g_VSCBuffer.bFullTransform    =  0.0f;
		if (g_bEnableVR)
		{
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// These are the same settings we used previously when rendering the HUD during a draw() call.
		// We use these settings to place the HUD at different depths
		g_VSCBuffer.z_override = 65536.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		if (g_bEnableVR)
			resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
		else
			resources->InitVertexShader(resources->_vertexShader);

		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->ResolveSubresource(resources->_backgroundBufferAsInput, 0, resources->_backgroundBuffer, 0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
		{
			context->ResolveSubresource(resources->_backgroundBufferAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_backgroundBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
			if (renderOvrCubeMap)
				context->ClearRenderTargetView(resources->_renderTargetViewPostR, bgColor);
		}

		if (g_bDumpSSAOBuffers)
		{
			DirectX::SaveDDSTextureToFile(context, resources->_backgroundBuffer, L"C:\\Temp\\_backgroundBufBefore.dds");
		}

		// Set the RTV:
		ID3D11RenderTargetView* rtvs[] = {
			// In SteamVR mode the skybox is first rendered on its own to _offscreenBufferPost
			g_bUseSteamVR ? resources->_renderTargetViewPost.Get() : resources->_backgroundRTV.Get(),
			g_bUseSteamVR ? resources->_renderTargetViewPostR.Get() : nullptr,
		};
		context->OMSetRenderTargets(g_bUseSteamVR ? 2 : 1, rtvs, NULL);

		ID3D11ShaderResourceView*         cubeMapSRV = resources->_textureCubeSRV;
		if (g_CubeMaps.bRenderAllRegions) cubeMapSRV = g_CubeMaps.allRegionsSRV;
		if (renderCubeMapInThisRegion)    cubeMapSRV = g_CubeMaps.regionSRV[region];

		ID3D11ShaderResourceView*           cubeMapIllumSRV = nullptr;
		if (g_CubeMaps.bAllRegionsIllum)    cubeMapIllumSRV = g_CubeMaps.allRegionsIllumSRV;
		if (renderIllumCubeMapInThisRegion) cubeMapIllumSRV = g_CubeMaps.regionIllumSRV[region];

		ID3D11ShaderResourceView*         overlaySRV = nullptr;
		if (g_CubeMaps.bAllRegionsOvr)    overlaySRV = g_CubeMaps.allRegionsOvrSRV;
		if (renderOvrCubeMapInThisRegion) overlaySRV = g_CubeMaps.regionOvrSRV[region];

		// AddRef() might be necessary here because when cubeMapSRV goes out of scope,
		// it will call Release() automatically
		if (cubeMapSRV      != nullptr) cubeMapSRV->AddRef();
		if (cubeMapIllumSRV != nullptr) cubeMapIllumSRV->AddRef();
		if (overlaySRV      != nullptr) overlaySRV->AddRef();
		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[] = {
			cubeMapSRV,      // 21
			g_bUseSteamVR  ? nullptr : resources->_backgroundBufferSRV.Get(), // 22
			drawCubeMap    ? cubeMapIllumSRV : nullptr, // 23
			drawCubeMapOvr ? overlaySRV      : nullptr, // 24
			nullptr,
		};

		context->PSSetShaderResources(21, 4, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	// VR path: Blend the default starfield and the current background:
	if (g_bUseSteamVR)
	{
		// Reset the viewport for non-VR mode:
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width	  = g_fCurScreenWidth;
		viewport.Height	  = g_fCurScreenHeight;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);

		// Reset the vertex shader to regular 2D post-process
		// Set the Vertex Shader Constant buffers
		resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
			0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

		// Set/Create the VertexBuffer and set the topology, etc
		UINT stride = sizeof(MainVertex), offset = 0;
		resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_mainInputLayout);
		resources->InitVertexShader(resources->_mainVertexShaderVR);

		// Reset the UV limits for this shader
		GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
		g_ShadertoyBuffer.x0 = x0;
		g_ShadertoyBuffer.y0 = y0;
		g_ShadertoyBuffer.x1 = x1;
		g_ShadertoyBuffer.y1 = y1;
		g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
		g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
		g_ShadertoyBuffer.VRmode = 3;
		resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

		resources->InitPixelShader(resources->_hyperComposePS_VR);
		// Clear all the render target views
		ID3D11RenderTargetView *rtvs_null[6] = {
			NULL, // Main RTV
			NULL, // Bloom
			NULL, // Depth
			NULL, // Norm Buf
			NULL, // SSAO Mask
			NULL, // SS Mask
		};
		context->OMSetRenderTargets(6, rtvs_null, NULL);

		// The output from the previous effect will be in _offscreenBufferPost, so let's resolve it
		// to _offscreenBufferAsInput to re-use in the next step:
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
		context->ResolveSubresource(resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		// If the cubemap overlay is enabled, then it was rendered to _offscreenBufferPostR, so we need to
		// resolve it...
		if (renderOvrCubeMap)
		{
			context->ResolveSubresource(resources->_offscreenBufferAsInputR, 0, resources->_offscreenBufferPostR, 0, BACKBUFFER_FORMAT);
			context->ResolveSubresource(resources->_offscreenBufferAsInputR, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBufferPostR, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}

		//context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		ID3D11RenderTargetView *rtvs[6] = {
			resources->_backgroundRTV.Get(),
			NULL, // Bloom
			NULL, // Depth
			NULL, // Norm Buf
			NULL, // SSAO Mask
			NULL, // SS Mask
		};
		context->OMSetRenderTargets(6, rtvs, NULL);

		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[] = {
			resources->_offscreenAsInputShaderResourceView.Get(), // DefaultStarfield.dds
			resources->_backgroundBufferSRV.Get(), // Current background
			nullptr, // This is the hyperspace effect SRV -- we don't use it here.
			renderOvrCubeMap ? resources->_offscreenAsInputShaderResourceViewR.Get() : nullptr,
		};
		context->PSSetShaderResources(0, renderOvrCubeMap ? 4 : 2, srvs);
		context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
	}

out:
	// The overlay layer is the last cubemap layer. So, if it's enabled, then that
	// means we have finished rendering cubemaps
	if (drawCubeMapOvr) g_bDefaultStarfieldRendered = true;

	// Restore previous rendertarget, etc
	renderer->RestoreContext();

	this->_deviceResources->EndAnnotatedEvent();
}

char RenderBackdropsHook()
{
	char (*XwaRenderBackdrops)() = (char(*)()) 0x405FE0;
	// The sequence of events goes like this:
	// XwaRenderBackdrops() (enter & exit)
	// Backdrop 1
	// Backdrop 2
	// ...
	// So, in other words, it looks like XwaRenderBackdrops() only
	// enqueues the draw calls but doesn't execute them while inside
	// the function.

	// We can render the DefaultStarfield/CubeMap here, right before all the
	// backdrops are enqueued. Sounds like a good way to get rid of that awkward
	// blending mode that we need to use when DefaultStarfield is rendered on top
	// of existing backdrops... Only, the resulting images don't blend that well!
	// If the "Golden" render mode is enabled, we use this path to render
	// cubemaps.
	if (g_CubeMaps.renderMode == CubeMapRenderMode::GOLDEN &&
		!g_bInTechRoom && !g_bMapMode && !g_bDefaultStarfieldRendered)
	{
		g_bUseExternalCameraState = true;
		// In GOLDEN mode, we only render the CubeMap layer. The overlay layer is rendered later.
		g_deviceResources->_primarySurface->RenderDefaultBackground(true, false);
		g_bUseExternalCameraState = false;
	}

	return XwaRenderBackdrops(); // Looks like the return value is always 0
}

inline void ProjectSpeedPoint(const Matrix4 &ViewMatrix, D3DTLVERTEX *particles, int idx)
{
	const float FOVFactor = g_ShadertoyBuffer.FOVscale;
	const float y_center = g_ShadertoyBuffer.y_center;
	//const float y_center = 0.0f;
	Vector4 P;
	P.x = particles[idx].sx;
	P.y = particles[idx].sy;
	P.z = particles[idx].sz;
	P.w = 1.0f;
	// Transform the point with the view matrix
	P = ViewMatrix * P;
	// Project to 2D
	P.x /= g_fAspectRatio; // TODO: Should this be g_fCurInGameAspectRatio?
	particles[idx].sx = FOVFactor * (P.x / P.z);
	particles[idx].sy = FOVFactor * (P.y / P.z) + y_center;
	particles[idx].sz = 0.0f; // We need to do this or the point will be clipped by DX. Setting it to 2.0 will clip it
	particles[idx].rhw = P.z; // Stores the original metric Z. Used in non-VR to clip particles. In VR it's also used for back-projection.
}

inline void PrimarySurface::AddSpeedPoint(const Matrix4 &ViewMatrix, D3DTLVERTEX *particles,
	Vector4 Q, float zdisp, int ofs, float craft_speed)
{
	D3DTLVERTEX sample;
	// For VR we need to make the particles a little bigger or they'll be almost invisible:
	const float part_size = g_bEnableVR ? g_fSpeedShaderParticleSize * 2.0f : g_fSpeedShaderParticleSize;
	int j = ofs;
	//const float FOVFactor = g_ShadertoyBuffer.FOVscale;

	sample.sz = 0.0f;
	sample.rhw = 0.0f;
	// For VR we need a higher intensity or the effect will be almost invisible
	float gray = g_bEnableVR ? 1.0f : g_fSpeedShaderMaxIntensity * min(craft_speed, 1.0f);
	// Move the cutoff point a little above speed 0: we want the particles to disappear
	// a little before the craft stops.
	gray -= 0.1f;
	if (gray < 0.0f) gray = 0.0f;
	// The color is RRGGBB, so this value gets encoded in the blue component:
	// Disable the following line so that particles are still displayed when parked.
	sample.color = (uint32_t)(gray * 255.0f);
	// DEBUG: Do not fade speed particles
	//sample.color = 0xFFFFFFFF;
	// DEBUG

	// top
	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y - part_size;
	particles[j].sz = Q.z;
	particles[j].tu = -1.0;
	particles[j].tv =  1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z - part_size;
	particles[j].tu = -1.0;
	particles[j].tv = -1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z + zdisp;
	particles[j].tu = 1.0;
	particles[j].tv = 1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	// bottom
	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y + part_size;
	particles[j].sz = Q.z;
	particles[j].tu =  1.0;
	particles[j].tv = -1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z - part_size;
	particles[j].tu = -1.0;
	particles[j].tv = -1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z + zdisp;
	particles[j].tu = 1.0;
	particles[j].tv = 1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;


	// left
	particles[j] = sample;
	particles[j].sx = Q.x - part_size;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z;
	particles[j].tu = -1.0;
	particles[j].tv =  1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z - part_size;
	particles[j].tu = -1.0;
	particles[j].tv = -1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z + zdisp;
	particles[j].tu = 1.0;
	particles[j].tv = 1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	// right
	particles[j] = sample;
	particles[j].sx = Q.x + part_size;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z;
	particles[j].tu = 1.0;
	particles[j].tv = -1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z - part_size;
	particles[j].tu = -1.0;
	particles[j].tv = -1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z + zdisp;
	particles[j].tu = 1.0;
	particles[j].tv = 1.0;
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

}

/*
 * The speed effect's matrices: Heading takes XWA's world axes to the craft's (X right, Y up,
 * Z forward), and View takes the craft's axes to the camera's, in the cockpit, the gunner
 * turret and the external view, flat or VR. View * Heading is the camera's orientation in the
 * world. The fog's test grid uses them too (RenderFogGridTest()).
 */
static void GetSpeedEffectMatrices(Matrix4* View, Matrix4* Heading)
{
	Vector4 Rs, Us, Fs;
	*Heading = GetCurrentHeadingMatrix(Rs, Us, Fs, false);
	if (g_bEnableVR) {
		// Apply the headtracking transform to the ViewMatrix
		Matrix4 ViewMatrix = g_VSMatrixCB.fullViewMat;
		ViewMatrix.invert();
		if (PlayerDataTable[*g_playerIndex].gunnerTurretActive) {
			Matrix4 GunnerMatrix;
			Matrix4 S = Matrix4().scale(1, 1, -1);
			GetGunnerTurretViewMatrixSpeedEffect(&GunnerMatrix);
			ViewMatrix = S * ViewMatrix * S * GunnerMatrix;
		}
		else {
			Matrix4 S = Matrix4().scale(-1, -1, 1);
			// The cockpit's roll inertia, in the craft's frame: View * roll * Heading
			ViewMatrix = S * ViewMatrix * S * CockpitRollInertiaMatrix();
		}
		*View = ViewMatrix;
	}
	else
	{
		GetCockpitViewMatrixSpeedEffect(View, false);
		// The cockpit's roll inertia, in the craft's frame: View * roll * Heading
		*View = *View * CockpitRollInertiaMatrix();
	}
}

void PrimarySurface::RenderSpeedEffect()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderSpeedEffect");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	bool bDirectSBS = (g_bEnableVR && !g_bUseSteamVR);
	float x0, y0, x1, y1;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	int NumParticleVertices = 0, NumParticles = 0;
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	static float ZTimeDisp[MAX_SPEED_PARTICLES] = { 0 };
	float craft_speed = PlayerDataTable[*g_playerIndex].currentSpeed / g_fSpeedShaderScaleFactor;

	SaveContext();

	/*
	viewMode1 and viewMode2 both become 18 in external view and 0 in cockpit view.
	They don't change when fly-by camera is active
	log_debug("[DBG] RelatedToCamera: %d, viewMode1: %d viewMode2: %d",
		PlayerDataTable[*g_playerIndex]._RelatedToCamera_,
		PlayerDataTable[*g_playerIndex].viewMode1,
		PlayerDataTable[*g_playerIndex].viewMode2);
	*/

	Matrix4 ViewMatrix, HeadingMatrix;
	GetSpeedEffectMatrices(&ViewMatrix, &HeadingMatrix);

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	g_ShadertoyBuffer.y_center = bExternalView ? 0.0f : g_fYCenter;
	g_ShadertoyBuffer.VRmode = bDirectSBS;
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	g_ShadertoyBuffer.iTime = g_fSpeedShaderMaxIntensity;
	//g_ShadertoyBuffer.craft_speed = craft_speed;
	// The A-Wing's max speed seems to be 270
	//log_debug("[DBG] speed: %d", PlayerDataTable[*g_playerIndex].currentSpeed);
	// g_ShadertoyBuffer.FOVscale must be set! We'll need it for this shader

	// Blend the speed particle with the current offscreenBuffer.
	static ComPtr<ID3D11BlendState> s_transparentBlendState = nullptr;
	if (s_transparentBlendState == nullptr)
	{
		D3D11_BLEND_DESC transparentBlendDesc{};
		transparentBlendDesc.AlphaToCoverageEnable       = FALSE;
		transparentBlendDesc.IndependentBlendEnable      = FALSE;
		transparentBlendDesc.RenderTarget[0].BlendEnable = TRUE;
		// The original blending is a simple addition of the two colors:
		transparentBlendDesc.RenderTarget[0].SrcBlend    = D3D11_BLEND_SRC_ALPHA;
		transparentBlendDesc.RenderTarget[0].DestBlend   = D3D11_BLEND_ONE;
		transparentBlendDesc.RenderTarget[0].BlendOp     = D3D11_BLEND_OP_ADD;

		transparentBlendDesc.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_SRC_ALPHA;
		transparentBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_DEST_ALPHA;
		transparentBlendDesc.RenderTarget[0].BlendOpAlpha   = D3D11_BLEND_OP_ADD;
		transparentBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		device->CreateBlendState(&transparentBlendDesc, &s_transparentBlendState);
	}
	resources->InitBlendState(s_transparentBlendState, nullptr);

	resources->InitPixelShader(g_bUseSteamVR ? resources->_speedEffectPS_VR : resources->_speedEffectPS);
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	// Update the position of the particles, project them to 2D and add them to the vertex buffer
	{
		// If the range is big, we also need to increase the speed of the particles. The default
		// range size is 10.0f, the following factor will accelerate the particles if the range
		// is bigger than that.
		const float SPEED_CONST = g_fSpeedShaderParticleRange / 10.0f;
		Vector4 QH, QT, RH, RT;
		for (int i = 0; i < MAX_SPEED_PARTICLES; i++) {
			float zdisp = 0.0f;
			// Transform the particles from worldspace to craftspace (using the craft's heading):
			QH = HeadingMatrix * g_SpeedParticles[i];
			// Update the position in craftspace. In this coord system,
			// Forward is always Z+, so we just have to translate points
			// along the Z axis.
			QH.z -= ZTimeDisp[i];
			// ZTimeDisp has to be updated like this to avoid the particles from moving
			// backwards when we brake
			ZTimeDisp[i] += 0.0166f * SPEED_CONST * craft_speed;
			// This is the Head-to-tail displacement along the z-axis:
			zdisp = craft_speed * g_fSpeedShaderTrailSize;

			// Transform the current particle into viewspace
			// QH is the head of the particle, QT is the tail:
			QT = QH; QT.z += zdisp;
			RH = ViewMatrix * QH; // Head
			RT = ViewMatrix * QT; // Tail
			// If the particle is behind the camera, or outside the clipping space, then
			// compute a new position for it. We need to test both the head and the tail
			// of the particle, or we'll get ugly artifacts when looking back.
			if (// Clip the head
				RH.z < 1.0f || RH.z > g_fSpeedShaderParticleRange ||
				RH.x < -g_fSpeedShaderParticleRange || RH.x > g_fSpeedShaderParticleRange ||
				RH.y < -g_fSpeedShaderParticleRange || RH.y > g_fSpeedShaderParticleRange ||
				// Clip the tail
				RT.z < 1.0f || RT.z > g_fSpeedShaderParticleRange ||
				RT.x < -g_fSpeedShaderParticleRange || RT.x > g_fSpeedShaderParticleRange ||
				RT.y < -g_fSpeedShaderParticleRange || RT.y > g_fSpeedShaderParticleRange)
			{
				// Compute a new random position for this particle
				float x = (((float)rand() / RAND_MAX) - 0.5f);
				float y = (((float)rand() / RAND_MAX) - 0.5f);
				float z = (((float)rand() / RAND_MAX) - 0.5f);
				// We multiply x and y by 0.5 so that most of the particles appear in the direction
				// of travel... or that's the idea anyway
				g_SpeedParticles[i].x = x * g_fSpeedShaderParticleRange * 0.5f;
				g_SpeedParticles[i].y = y * g_fSpeedShaderParticleRange * 0.5f;
				g_SpeedParticles[i].z = z * g_fSpeedShaderParticleRange;
				ZTimeDisp[i] = 0.0f;
			}
			else
			{
				// Transform the current point with the camera matrix, project it and
				// add it to the vertex buffer
				if (NumParticles < g_iSpeedShaderMaxParticles)
				{
					AddSpeedPoint(ViewMatrix, g_SpeedParticles2D, QH, zdisp, NumParticleVertices, craft_speed);
					NumParticleVertices += 12;
					NumParticles++;
				}
			}
		}

		D3D11_MAPPED_SUBRESOURCE map;
		HRESULT hr = context->Map(resources->_speedParticlesVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
		if (SUCCEEDED(hr))
		{
			size_t length = sizeof(D3DTLVERTEX) * NumParticleVertices;
			memcpy(map.pData, g_SpeedParticles2D, length);
			context->Unmap(resources->_speedParticlesVertexBuffer, 0);
		}

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_speedParticlesVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		resources->InitVertexShader(g_bUseSteamVR ? resources->_speedEffectVS_VR : resources->_speedEffectVS);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	}

	// input: depthBuf (to mask the cockpit)
	// output: renderTargetView
	{
		if (g_bUseSteamVR)
		{
			viewport.Width    = (float)resources->_backbufferWidth;
			viewport.Height   = (float)resources->_backbufferHeight;
			viewport.TopLeftX = 0.0f;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
		}
		else
		{
			viewport.Width    = g_fCurScreenWidth;
			viewport.Height   = g_fCurScreenHeight;
			viewport.TopLeftX = 0.0f;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
		}
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio		=  g_bEnableVR ? g_fAspectRatio : g_fCurInGameAspectRatio;
		g_VSCBuffer.z_override			= -1.0f;
		g_VSCBuffer.sz_override			= -1.0f;
		g_VSCBuffer.mult_z_override		= -1.0f;
		g_VSCBuffer.apply_uv_comp       =  false;
		g_VSCBuffer.bPreventTransform	=  0.0f;
		if (g_bEnableVR)
		{
			g_VSCBuffer.bFullTransform   = 1.0f; // Setting bFullTransform tells the VS to use VR projection matrices
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.bFullTransform   =  0.0f; // Setting bFullTransform tells the VS to use VR projection matrices
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		context->ResolveSubresource(resources->_depthBufAsInput, 0, resources->_depthBuf, 0, AO_DEPTH_BUFFER_FORMAT);
		if (g_bUseSteamVR)
		{
			context->ResolveSubresource(resources->_depthBufAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_depthBuf, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
		}

		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetView.Get(), // Render directly to the offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);

		ID3D11ShaderResourceView *SRVs[1] = {
			resources->_depthBufSRV.Get(), // 4: Depth buffer
		};
		context->PSSetShaderResources(4, 1, SRVs);

		if (g_bUseSteamVR)
			context->DrawInstanced(NumParticleVertices, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(NumParticleVertices, 0);

		if (g_bEnableVR && !g_bUseSteamVR) {
			// VIEWPORT-RIGHT
			viewport.Width = (float)resources->_backbufferWidth / 2.0f;
			viewport.TopLeftX = (float)viewport.Width;
			viewport.Height = (float)resources->_backbufferHeight;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			resources->InitViewport(&viewport);
			// Set the right projection matrix
			g_VSMatrixCB.projEye[0] = g_FullProjMatrixRight;
			resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

			context->OMSetRenderTargets(1, resources->_renderTargetViewPost.GetAddressOf(), NULL);
			context->Draw(NumParticleVertices, 0);
		}
	}

	// Restore previous rendertarget, etc
	RestoreContext();

	this->_deviceResources->EndAnnotatedEvent();
}

/*
 * The camera while a film plays back, from what XWA draws: films play the external camera back
 * without updating PlayerDataTable's Camera (Yaw, Pitch, Position stay where they were).
 * Each object XWA draws comes with its object -> camera transform (captured in g_GIMotionCur:
 * rotation T, translation t, in OPT units), and the object's pose in the world is its position
 * (XWA units, the same as OPT units) and its transformMatrix (Right, Front, Up, 1/32768). With
 * N = [R F U] and C = S = diag(1, -1, 1):
 *   viewToWorld = S * C * N * C * T^T * S  (row r, column c of camera -> world; the camera's
 *                 X right, Y up, Z forward; the world: XWA's, with Y negated)
 *   position    = objectPosition - N * C * T^T * t  (XWA units)
 * Measured in regular flight against the yaw/pitch camera (GetSpeedEffectMatrices()) and
 * Camera.Position: the rotation within 0.013, the position within 2 units from the player's
 * craft. XWA's 16-bit rotations put the position off by about 0.1% of the object's distance, so
 * it comes from the nearest object.
 * The candidates: the player's craft (its exterior, or the cockpit; not the gunner turret, which
 * wasn't measured) and every other object drawn with a world rotation. The rotation most of them
 * agree with wins (an object whose first mesh is an animated part disagrees), and the position
 * comes from the nearest of the ones that agree. False if this frame drew none.
 */
static bool GetFilmCamera(float viewToWorld[3][3], int position[3])
{
	// Once per frame: FillWorldRayCB() and the clouds' position must agree
	static int s_frame = -1;
	static bool s_valid = false;
	static float s_rot[3][3];
	static int s_pos[3];
	if (s_frame != g_iPresentCounter)
	{
		s_frame = g_iPresentCounter;
		s_valid = false;
		const GIMotionFrame& f = g_GIMotionCur;
		constexpr int MAX_CANDIDATES = 16;
		struct Candidate { double rot[3][3]; double pos[3]; double dist; };
		Candidate cand[MAX_CANDIDATES];
		int n = 0;
		auto add = [&](const GIMat4& T, const RotationMatrix3D& m, int px, int py, int pz) {
			if (n >= MAX_CANDIDATES)
				return;
			const double N[3][3] = {
				{ m.Right_X / 32768.0, m.Front_X / 32768.0, m.Up_X / 32768.0 },
				{ m.Right_Y / 32768.0, m.Front_Y / 32768.0, m.Up_Y / 32768.0 },
				{ m.Right_Z / 32768.0, m.Front_Z / 32768.0, m.Up_Z / 32768.0 },
			};
			const double c[3] = { 1.0, -1.0, 1.0 };
			Candidate& k = cand[n];
			// N * C * T^T (the camera's axes in XWA's world, in the OPT camera's axes)
			double NCTt[3][3];
			for (int r = 0; r < 3; r++)
				for (int j = 0; j < 3; j++)
				{
					double sum = 0.0;
					for (int i = 0; i < 3; i++)
						sum += N[r][i] * c[i] * T.m[j][i];
					NCTt[r][j] = sum;
				}
			// viewToWorld = S * C * (N * C * T^T) * S = (N * C * T^T) with both Y's negated twice:
			// S * C = I, so it's (N * C * T^T) * S
			for (int r = 0; r < 3; r++)
				for (int j = 0; j < 3; j++)
					k.rot[r][j] = NCTt[r][j] * c[j];
			// position = objectPosition - N * C * T^T * t
			const double t[3] = { T.m[0][3], T.m[1][3], T.m[2][3] };
			const double p[3] = { (double)px, (double)py, (double)pz };
			for (int r = 0; r < 3; r++)
				k.pos[r] = p[r] - (NCTt[r][0] * t[0] + NCTt[r][1] * t[1] + NCTt[r][2] * t[2]);
			k.dist = sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
			n++;
		};
		if (f.presentCounter == g_iPresentCounter)
		{
			// The player's craft
			if (f.attachedValid && !PlayerDataTable[*g_playerIndex].gunnerTurretActive)
			{
				ObjectEntry* object = nullptr;
				MobileObjectEntry* mobileObject = nullptr;
				int16_t craftIndex = PlayerDataTable[*g_playerIndex].Camera.CraftIndex;
				if (craftIndex < 0) craftIndex = 0;
				if (GetCraftInstanceSafe(craftIndex, &object, &mobileObject) != NULL)
					add(f.attachedT, mobileObject->transformMatrix, object->x, object->y, object->z);
			}
			for (const auto& it : f.objects)
			{
				const XwaObject* obj = (const XwaObject*)it.first;
				if (obj->pMobileObject != 0)
					add(it.second.T, ((const MobileObjectEntry*)obj->pMobileObject)->transformMatrix,
						obj->PositionX, obj->PositionY, obj->PositionZ);
			}
		}
		if (n > 0)
		{
			// The rotation most of them agree with (the first one on a tie)
			auto agree = [&](int a, int b) {
				double diff = 0.0;
				for (int r = 0; r < 3; r++)
					for (int k = 0; k < 3; k++)
						diff = fmax(diff, fabs(cand[a].rot[r][k] - cand[b].rot[r][k]));
				return diff < 0.01;
			};
			int best = 0, bestVotes = -1;
			for (int a = 0; a < n; a++)
			{
				int votes = 0;
				for (int b = 0; b < n; b++)
					votes += agree(a, b) ? 1 : 0;
				if (votes > bestVotes)
				{
					best = a;
					bestVotes = votes;
				}
			}
			// The position: the nearest of the ones that agree
			int nearest = best;
			for (int a = 0; a < n; a++)
				if (agree(a, best) && cand[a].dist < cand[nearest].dist)
					nearest = a;
			// Orthonormal columns (Gram-Schmidt), in case a transform carries a scale
			double col[3][3];
			for (int k = 0; k < 3; k++)
				for (int r = 0; r < 3; r++)
					col[k][r] = cand[best].rot[r][k];
			bool ok = true;
			for (int k = 0; k < 3 && ok; k++)
			{
				for (int j = 0; j < k; j++)
				{
					const double d = col[k][0] * col[j][0] + col[k][1] * col[j][1] + col[k][2] * col[j][2];
					for (int r = 0; r < 3; r++)
						col[k][r] -= d * col[j][r];
				}
				const double len = sqrt(col[k][0] * col[k][0] + col[k][1] * col[k][1] + col[k][2] * col[k][2]);
				ok = len > 1e-6;
				if (ok)
					for (int r = 0; r < 3; r++)
						col[k][r] /= len;
			}
			if (ok)
			{
				for (int r = 0; r < 3; r++)
				{
					for (int k = 0; k < 3; k++)
						s_rot[r][k] = (float)col[k][r];
					s_pos[r] = (int)floor(cand[nearest].pos[r] + 0.5);
				}
				s_valid = true;
			}
		}
	}
	if (!s_valid)
		return false;
	memcpy(viewToWorld, s_rot, sizeof(s_rot));
	memcpy(position, s_pos, sizeof(s_pos));
	return true;
}

// True while a film plays back in flat mode: the clouds' camera then comes from GetFilmCamera()
static bool UseFilmCamera()
{
	return !g_bEnableVR && *viewingFilmState != 0;
}

/*
 * The view ray's fields of a world-space pass's constant buffer (WorldRayCommon.h): the
 * scene's projection, captured with the first 3D draw of the frame (GIMotion.h), and the
 * camera's orientation in the world from the speed effect's matrices. False if there's no
 * projection yet this frame.
 */
template<class CB> static bool FillWorldRayCB(CB& cb, DeviceResources* resources)
{
	// The projection is captured with the frame's first 3D draw. A frame can have none (the
	// cockpit hidden and nothing else in view), so the last valid one is kept: only the projection
	// itself is used here (projEye, XWA's projection values and the viewport), and it only changes
	// with the FOV or the resolution.
	static GIProjection s_lastProj = {};
	if (g_GIMotionCur.proj.valid)
		s_lastProj = g_GIMotionCur.proj;
	const GIProjection& p = s_lastProj;
	if (!p.valid)
		return false;
	// The camera's axes in the world: from the speed effect's matrices, except while a film plays
	// back in flat mode: films don't update the external camera's yaw and pitch, so the camera
	// comes from the objects XWA drew this frame (GetFilmCamera()). VR keeps the speed
	// effect's (the headset's pose isn't in XWA's transforms); so does a frame that drew nothing.
	float objCam[3][3];
	int objPos[3];
	if (UseFilmCamera() && GetFilmCamera(objCam, objPos))
	{
		for (int r = 0; r < 3; r++)
		{
			for (int c = 0; c < 3; c++)
				cb.viewToWorld[r][c] = objCam[r][c];
			cb.viewToWorld[r][3] = 0.0f;
		}
	}
	else
	{
		Matrix4 View, Heading;
		GetSpeedEffectMatrices(&View, &Heading);
		// World -> camera, inverted: the camera's axes in the world (the rotation part)
		Matrix4 W = View * Heading;
		W.invert();
		const float* w = W.get();
		for (int r = 0; r < 3; r++)
		{
			// Matrix4 is column-major: element (r, c) is w[c * 4 + r]
			cb.viewToWorld[r][0] = w[0 * 4 + r];
			cb.viewToWorld[r][1] = w[1 * 4 + r];
			cb.viewToWorld[r][2] = w[2 * 4 + r];
			cb.viewToWorld[r][3] = 0.0f;
		}
	}
	for (int eye = 0; eye < 2; eye++)
	{
		Matrix4 inv = p.projEye[eye];
		inv.invert();
		memcpy(cb.invProjEye[eye], inv.get(), 16 * sizeof(float));
	}
	cb.proj[0] = p.projectionValue1;
	cb.proj[1] = p.projectionDeltaX;
	cb.proj[2] = p.projectionDeltaY;
	cb.proj[3] = 0.0f;
	for (int k = 0; k < 4; k++)
	{
		cb.viewportScale[k] = p.viewportScale[k];
		cb.viewport[k] = p.viewport[k];
	}
	cb.fullSize[0] = (float)resources->_backbufferWidth;
	cb.fullSize[1] = (float)resources->_backbufferHeight;
	cb.vrMode = g_bUseSteamVR ? 1.0f : 0.0f;
	return true;
}

/*
 * Draws a full-screen world-space pass (its constant buffer must already be bound), with the
 * positions in t0, the given SRVs in t1..., and the given sampler in s0. By default it draws into
 * the offscreen buffer: srcBlend/destBlend apply to the colors, and the alpha channel is left
 * alone. With a target (rtv, its size, and optionally a second one of the same size, rtv2), it
 * writes all the channels there without blending (srcBlend/destBlend are ignored).
 * resolvePositions = false reuses the positions that a previous pass resolved this frame. The
 * caller saves and restores the context.
 */
static void DrawWorldRayPass(DeviceResources* resources, ID3D11PixelShader* ps, D3D11_BLEND srcBlend,
	D3D11_BLEND destBlend, ID3D11ShaderResourceView* const* extraSRVs, int numExtraSRVs, ID3D11SamplerState* sampler,
	ID3D11RenderTargetView* rtv = nullptr, UINT rtvWidth = 0, UINT rtvHeight = 0, bool resolvePositions = true,
	ID3D11RenderTargetView* rtv2 = nullptr)
{
	auto& context = resources->_d3dDeviceContext;

	// The positions
	if (resolvePositions)
	{
		context->ResolveSubresource(resources->_depthBufAsInput, 0, resources->_depthBuf, 0, AO_DEPTH_BUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(resources->_depthBufAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_depthBuf, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
	}

	UINT stride = sizeof(MainVertex), offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);
	resources->InitPixelShader(ps);

	D3D11_DEPTH_STENCIL_DESC depthDesc{};
	ComPtr<ID3D11DepthStencilState> depthState;
	depthDesc.DepthEnable = FALSE;
	depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	depthDesc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &depthDesc);

	D3D11_BLEND_DESC blendDesc{};
	if (rtv == nullptr)
	{
		blendDesc.RenderTarget[0].BlendEnable = TRUE;
		blendDesc.RenderTarget[0].SrcBlend = srcBlend;
		blendDesc.RenderTarget[0].DestBlend = destBlend;
		blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
		blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
		blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED |
			D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
	}
	else
	{
		blendDesc.RenderTarget[0].BlendEnable = FALSE;
		blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
		blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
		blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
		blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	}
	resources->InitBlendState(nullptr, &blendDesc);

	D3D11_VIEWPORT viewport{};
	viewport.Width = (float)(rtv != nullptr ? rtvWidth : resources->_backbufferWidth);
	viewport.Height = (float)(rtv != nullptr ? rtvHeight : resources->_backbufferHeight);
	viewport.MinDepth = D3D11_MIN_DEPTH;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	resources->InitViewport(&viewport);

	ID3D11RenderTargetView* rtvs[2] = { rtv != nullptr ? rtv : resources->_renderTargetView.Get(), rtv2 };
	context->OMSetRenderTargets(rtv != nullptr && rtv2 != nullptr ? 2 : 1, rtvs, NULL);
	ID3D11ShaderResourceView* srvs[8] = { resources->_depthBufSRV.Get(), NULL, NULL, NULL, NULL, NULL, NULL, NULL };
	for (int i = 0; i < numExtraSRVs && i < 7; i++)
		srvs[1 + i] = extraSRVs[i];
	const int numSRVs = 1 + min(numExtraSRVs, 7);
	context->PSSetShaderResources(0, numSRVs, srvs);
	if (sampler != nullptr)
		context->PSSetSamplers(0, 1, &sampler);
	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0);
	else
		context->Draw(6, 0);
	ID3D11ShaderResourceView* nullSRVs[8] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
	context->PSSetShaderResources(0, numSRVs, nullSRVs);
}

/*
 * TEMPORARY (fog, step 2): a world-anchored grid (FogGridCommon.h), lines every 100 m colored
 * by direction (X red, Y green, Z blue), added to the offscreen buffer. It checks that the
 * camera's world position (Camera.Position*) and orientation (GetSpeedEffectMatrices()) are
 * right in every view: the lines must stay put when the camera turns and stream past when the
 * craft moves. Toggled with Ctrl+Alt+B (developer mode). Flat and SteamVR only.
 */
void PrimarySurface::RenderFogGridTest()
{
	auto& resources = this->_deviceResources;
	ID3D11PixelShader* ps = g_bUseSteamVR ? resources->_fogGridPS_VR.Get() : resources->_fogGridPS.Get();
	if (ps == nullptr || (g_bEnableVR && !g_bUseSteamVR))
		return;
	FogGridCBuffer cb = {};
	if (!FillWorldRayCB(cb, resources))
		return;

	resources->BeginAnnotatedEvent(L"RenderFogGridTest");
	SaveContext();

	// 100 m is 4096 XWA units, so the camera's offset in its grid cell is exact
	constexpr int GRID_UNITS = 4096;
	const PlayerCamera& cam = PlayerDataTable[*g_playerIndex].Camera;
	int pos[3] = { cam.PositionX, cam.PositionY, cam.PositionZ };
	// Films don't update Camera.Position: the camera's position comes from what XWA drew
	float filmRot[3][3];
	if (UseFilmCamera())
		GetFilmCamera(filmRot, pos);
	for (int i = 0; i < 3; i++)
	{
		int m = pos[i] % GRID_UNITS;
		if (m < 0) m += GRID_UNITS;
		cb.camOfs[i] = m * OPT_TO_METERS;
	}
	cb.gridSpacing = GRID_UNITS * OPT_TO_METERS;
	cb.lineWidth = 0.0015f;
	cb.maxDist = 1000.0f;
	resources->InitPSConstantBufferFogGrid(&cb);

	if (g_bShowPlayerPosDiag && (g_iPresentCounter % 60) == 0)
	{
		// Fs: the craft's forward axis in the world. It should match the direction of Obj d in [POS].
		Vector4 Rs, Us, Fs;
		GetCurrentHeadingMatrix(Rs, Us, Fs, false);
		log_debug("[DBG] [PROF] [GRID] camOfs: %0.2f, %0.2f, %0.2f m, Fs: %0.3f, %0.3f, %0.3f, "
			"cam fwd (world): %0.3f, %0.3f, %0.3f, cam up (world): %0.3f, %0.3f, %0.3f, bFullTransform: %0.0f",
			cb.camOfs[0], cb.camOfs[1], cb.camOfs[2], Fs.x, Fs.y, Fs.z,
			cb.viewToWorld[0][2], cb.viewToWorld[1][2], cb.viewToWorld[2][2],
			cb.viewToWorld[0][1], cb.viewToWorld[1][1], cb.viewToWorld[2][1], g_GIMotionCur.proj.bFullTransform);
	}

	// Added to the colors
	DrawWorldRayPass(resources, ps, D3D11_BLEND_ONE, D3D11_BLEND_ONE, nullptr, 0, nullptr);

	RestoreContext();
	resources->EndAnnotatedEvent();
}

/*
 * The clouds' low-resolution buffers, at 1 / Downsample of the screen's size (rounded up), arrays
 * of two in SteamVR: the march's result (premultiplied color, alpha = coverage), its depths (m:
 * the cloud's, and where it stopped), and the temporal filter's history. The depths and the
 * history are ping-pong: the temporal filter reads the previous frame's. Created on first use
 * and again when the size changes.
 */
struct CloudsLowResTarget
{
	ComPtr<ID3D11Texture2D> tex;
	ComPtr<ID3D11RenderTargetView> rtv;
	ComPtr<ID3D11ShaderResourceView> srv;
};

static struct CloudsLowResBuffers
{
	CloudsLowResTarget color, depth[2], history[2];
	UINT width = 0, height = 0;
	bool vr = false;
	bool failed = false;
	int generation = 0; // Changes when the buffers are recreated: the history starts over
} s_cloudsLowRes;

static bool CreateCloudsLowResTarget(DeviceResources* resources, UINT width, UINT height, DXGI_FORMAT format,
	CloudsLowResTarget& t)
{
	const UINT slices = g_bUseSteamVR ? 2 : 1;
	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = slices;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	auto& device = resources->_d3dDevice;
	if (FAILED(device->CreateTexture2D(&desc, nullptr, t.tex.GetAddressOf())))
		return false;
	D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	rtvDesc.Format = srvDesc.Format = format;
	if (g_bUseSteamVR)
	{
		rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
		rtvDesc.Texture2DArray.ArraySize = slices;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
		srvDesc.Texture2DArray.MipLevels = 1;
		srvDesc.Texture2DArray.ArraySize = slices;
	}
	else
	{
		rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = 1;
	}
	return SUCCEEDED(device->CreateRenderTargetView(t.tex.Get(), &rtvDesc, t.rtv.GetAddressOf())) &&
		SUCCEEDED(device->CreateShaderResourceView(t.tex.Get(), &srvDesc, t.srv.GetAddressOf()));
}

static void ReleaseCloudsLowResTarget(CloudsLowResTarget& t)
{
	t.tex.Release();
	t.rtv.Release();
	t.srv.Release();
}

static void ReleaseCloudsFroxels();
static void ReleaseCloudsEmitterTree();

void ReleaseCloudsResources()
{
	CloudsLowResBuffers& b = s_cloudsLowRes;
	ReleaseCloudsFroxels();
	ReleaseCloudsEmitterTree();
	if (b.color.tex != nullptr)
		log_debug("[DBG] [PROF] [CLOUDS] No clouds in this mission: released the %ux%u%s march buffers and the noise",
			b.width, b.height, b.vr ? " x 2" : "");
	ReleaseCloudsLowResTarget(b.color);
	ReleaseCloudsLowResTarget(b.depth[0]);
	ReleaseCloudsLowResTarget(b.depth[1]);
	ReleaseCloudsLowResTarget(b.history[0]);
	ReleaseCloudsLowResTarget(b.history[1]);
	// The next mission with clouds creates them again (a new generation: the temporal filter's
	// history starts over)
	b.width = b.height = 0;
	b.failed = false;
	ReleaseCloudsNoise();
}

static bool GetCloudsLowResBuffers(DeviceResources* resources, UINT width, UINT height)
{
	CloudsLowResBuffers& b = s_cloudsLowRes;
	const bool sameSize = b.width == width && b.height == height && b.vr == g_bUseSteamVR;
	if (sameSize && b.color.tex != nullptr)
		return true;
	if (sameSize && b.failed)
		return false;
	ReleaseCloudsLowResTarget(b.color);
	ReleaseCloudsLowResTarget(b.depth[0]);
	ReleaseCloudsLowResTarget(b.depth[1]);
	ReleaseCloudsLowResTarget(b.history[0]);
	ReleaseCloudsLowResTarget(b.history[1]);
	b.width = width;
	b.height = height;
	b.vr = g_bUseSteamVR;
	b.generation++;
	b.failed = !(CreateCloudsLowResTarget(resources, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, b.color) &&
		CreateCloudsLowResTarget(resources, width, height, DXGI_FORMAT_R32G32_FLOAT, b.depth[0]) &&
		CreateCloudsLowResTarget(resources, width, height, DXGI_FORMAT_R32G32_FLOAT, b.depth[1]) &&
		CreateCloudsLowResTarget(resources, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, b.history[0]) &&
		CreateCloudsLowResTarget(resources, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, b.history[1]));
	if (b.failed)
	{
		log_debug("[DBG] [PROF] [CLOUDS] Could not create the %ux%u low-resolution buffers", width, height);
		ReleaseCloudsLowResTarget(b.color);
		ReleaseCloudsLowResTarget(b.depth[0]);
		ReleaseCloudsLowResTarget(b.depth[1]);
		ReleaseCloudsLowResTarget(b.history[0]);
		ReleaseCloudsLowResTarget(b.history[1]);
		return false;
	}
	log_debug("[DBG] [PROF] [CLOUDS] March buffer: %ux%u%s (screen %ux%u)", width, height, g_bUseSteamVR ? " x 2" : "",
		resources->_backbufferWidth, resources->_backbufferHeight);
	return true;
}

/*
 * The temporal filter's memory of the previous frame: its camera (position, axes, projection),
 * the clouds' drift, and which history buffer holds its result
 */
static struct CloudsTemporalState
{
	bool valid = false;
	int frame = -1000;
	int region = -1;
	int generation = -1;
	int camPos[3] = {};
	double drift[3] = {};
	float viewToWorld[3][4] = {};
	float projEye[2][16] = {};
	float proj[4] = {}, viewportScale[4] = {}, viewport[4] = {};
	int history = 0; // The buffer that holds the last result
} s_cloudsTemporal;

/*
 * The temporal filter's fields of the clouds' constant buffer: the per-frame offset, and the
 * reprojection from this frame's camera to the previous frame's. The history is used only if it
 * holds the previous frame, of the same region and buffers, and the camera didn't jump.
 */
static void FillCloudsTemporalCB(CloudsCBuffer& cb, int region, const int camPos[3])
{
	CloudsTemporalState& s = s_cloudsTemporal;
	// The golden ratio's fraction: the offsets cover 0..1 evenly over the frames
	cb.frameJitter = cb.historyWeight > 0.0f ? (float)fmod(g_iPresentCounter * 0.6180339887498949, 1.0) : 0.0f;

	double drift[3];
	GetCloudsDrift(drift);
	// The camera's motion (m), minus the drift: a cloud seen now was drift - s.drift behind
	double move[3];
	double moveLen2 = 0.0;
	for (int i = 0; i < 3; i++)
	{
		move[i] = (camPos[i] - s.camPos[i]) / 40.96 - (drift[i] - s.drift[i]);
		moveLen2 += move[i] * move[i];
	}
	const bool valid = s.valid && s.frame == g_iPresentCounter - 1 && s.region == region &&
		s.generation == s_cloudsLowRes.generation && moveLen2 < 500.0 * 500.0;
	cb.historyValid = valid ? 1.0f : 0.0f;

	// This frame's camera axes -> the previous frame's: R_prev^T * R_cur, and the motion in the
	// previous axes. viewToWorld[r][c] is row r, column c of R (camera axes -> world).
	for (int r = 0; r < 3; r++)
	{
		for (int c = 0; c < 3; c++)
		{
			float sum = 0.0f;
			for (int k = 0; k < 3; k++)
				sum += s.viewToWorld[k][r] * cb.viewToWorld[k][c];
			cb.reprojView[r][c] = sum;
		}
		double t = 0.0;
		for (int k = 0; k < 3; k++)
			t += s.viewToWorld[k][r] * move[k];
		cb.reprojView[r][3] = (float)t;
	}
	memcpy(cb.prevProjEye, s.projEye, sizeof(cb.prevProjEye));
	memcpy(cb.prevProj, s.proj, sizeof(cb.prevProj));
	memcpy(cb.prevViewportScale, s.viewportScale, sizeof(cb.prevViewportScale));
	memcpy(cb.prevViewport, s.viewport, sizeof(cb.prevViewport));

	// This frame becomes the previous one
	s.valid = true;
	s.frame = g_iPresentCounter;
	s.region = region;
	s.generation = s_cloudsLowRes.generation;
	for (int i = 0; i < 3; i++)
	{
		s.camPos[i] = camPos[i];
		s.drift[i] = drift[i];
	}
	memcpy(s.viewToWorld, cb.viewToWorld, sizeof(s.viewToWorld));
	for (int eye = 0; eye < 2; eye++)
	{
		Matrix4 projEye(cb.invProjEye[eye]);
		projEye.invert();
		memcpy(s.projEye[eye], projEye.get(), 16 * sizeof(float));
	}
	memcpy(s.proj, cb.proj, sizeof(s.proj));
	memcpy(s.viewportScale, cb.viewportScale, sizeof(s.viewportScale));
	memcpy(s.viewport, cb.viewport, sizeof(s.viewport));
	// Without the filter, the history isn't written: it can't be used when the filter comes back
	if (cb.historyWeight <= 0.0f)
		s.valid = false;
}

/*
 * Volumetric clouds (CloudsCommon.h, Clouds.cpp), for the regions whose mission .ini enables
 * them ([Clouds]). Two passes: the march, at 1 / Downsample of the resolution (Clouds.hlsl), and
 * the upscale (CloudsUpsample.hlsl), which blends it over the offscreen buffer as premultiplied
 * alpha, guided by the depth so that the ships' edges stay sharp. Flat and SteamVR.
 */
// ---- The dynamic lights' clusters (LightClustersDefs.h) ----
// Every dynamic light that SetLights() kept (up to MAX_DYNAMIC_LIGHTS) goes to a GPU buffer, and
// LightClustersBuild.hlsl lists, for each cluster of the view (tiles x slices along the view
// ray, per eye in VR), the lights whose range reaches it.
constexpr UINT LIGHT_CLUSTERS_X = 32, LIGHT_CLUSTERS_Y = 18, LIGHT_CLUSTERS_Z = 32; // LightClustersDefs.h
constexpr UINT LIGHT_CLUSTER_STRIDE = 33; // CLUSTER_STRIDE: the count, then MAX_LIGHTS_PER_CLUSTER indices
static struct LightClusterBuffers
{
	// Typed buffers, not structured ones: the lighting shaders (shader model 4.1) read them too
	ComPtr<ID3D11Buffer> lights; // DynamicLightGPU (4 float4 each), rewritten every frame
	ComPtr<ID3D11ShaderResourceView> lightsSRV;
	ComPtr<ID3D11Buffer> clusters; // The clusters' light lists (R32_UINT), room for both eyes
	ComPtr<ID3D11UnorderedAccessView> clustersUAV;
	ComPtr<ID3D11ShaderResourceView> clustersSRV;
	int builtFrame = -1; // g_iPresentCounter when they were last built: once per frame is enough
	bool failed = false;
} s_lightClusters;

static bool CreateLightClusterBuffers(DeviceResources* resources)
{
	LightClusterBuffers& b = s_lightClusters;
	auto& device = resources->_d3dDevice;
	// The lights: float4s, DYNAMIC_LIGHT_FLOAT4S per light
	D3D11_BUFFER_DESC desc = {};
	desc.ByteWidth = MAX_DYNAMIC_LIGHTS * sizeof(DynamicLightGPU);
	desc.Usage = D3D11_USAGE_DYNAMIC;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	srvDesc.Buffer.NumElements = MAX_DYNAMIC_LIGHTS * (sizeof(DynamicLightGPU) / 16);
	if (FAILED(device->CreateBuffer(&desc, nullptr, b.lights.GetAddressOf())) ||
		FAILED(device->CreateShaderResourceView(b.lights.Get(), &srvDesc, b.lightsSRV.GetAddressOf())))
		return false;
	// The clusters: uints
	const UINT clusterUints = LIGHT_CLUSTERS_X * LIGHT_CLUSTERS_Y * LIGHT_CLUSTERS_Z * 2 * LIGHT_CLUSTER_STRIDE;
	D3D11_BUFFER_DESC cdesc = {};
	cdesc.ByteWidth = clusterUints * 4;
	cdesc.Usage = D3D11_USAGE_DEFAULT;
	cdesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
	uavDesc.Format = DXGI_FORMAT_R32_UINT;
	uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	uavDesc.Buffer.NumElements = clusterUints;
	D3D11_SHADER_RESOURCE_VIEW_DESC csrvDesc = {};
	csrvDesc.Format = DXGI_FORMAT_R32_UINT;
	csrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	csrvDesc.Buffer.NumElements = clusterUints;
	return SUCCEEDED(device->CreateBuffer(&cdesc, nullptr, b.clusters.GetAddressOf())) &&
		SUCCEEDED(device->CreateUnorderedAccessView(b.clusters.Get(), &uavDesc, b.clustersUAV.GetAddressOf())) &&
		SUCCEEDED(device->CreateShaderResourceView(b.clusters.Get(), &csrvDesc, b.clustersSRV.GetAddressOf()));
}

// Uploads this frame's dynamic lights and builds the clusters. cb gets the view ray's fields and
// the light count, and stays in _lightClustersConstantBuffer for the passes that read the
// clusters. False if they couldn't be built.
static bool BuildLightClusters(DeviceResources* resources, LightClustersCBuffer& cb)
{
	LightClusterBuffers& b = s_lightClusters;
	if (resources->_lightClustersBuildCS == nullptr || b.failed)
		return false;
	if (b.clustersSRV == nullptr && !CreateLightClusterBuffers(resources))
	{
		log_debug("[DBG] [PROF] [LIGHTS] Could not create the light clusters' buffers");
		b = LightClusterBuffers();
		b.failed = true;
		return false;
	}
	cb = {};
	if (!FillWorldRayCB(cb, resources))
		return false;
	const int numLights = min(g_iNumDynamicLights, MAX_DYNAMIC_LIGHTS);
	cb.numDynamicLights = (float)numLights;
	// Already built this frame (the lighting pass builds them first, the clouds reuse them)
	if (b.builtFrame == g_iPresentCounter)
	{
		resources->_d3dDeviceContext->UpdateSubresource(resources->_lightClustersConstantBuffer.Get(), 0, nullptr, &cb, 0, 0);
		return true;
	}
	b.builtFrame = g_iPresentCounter;

	auto& context = resources->_d3dDeviceContext;
	D3D11_MAPPED_SUBRESOURCE map;
	if (FAILED(context->Map(b.lights.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
		return false;
	memcpy(map.pData, g_DynamicLights, numLights * sizeof(DynamicLightGPU));
	context->Unmap(b.lights.Get(), 0);
	context->UpdateSubresource(resources->_lightClustersConstantBuffer.Get(), 0, nullptr, &cb, 0, 0);

	resources->BeginAnnotatedEvent(L"LightClusters");
	ID3D11UnorderedAccessView* nullUAV = nullptr;
	ID3D11ShaderResourceView* nullSRV = nullptr;
	context->CSSetConstantBuffers(13, 1, resources->_lightClustersConstantBuffer.GetAddressOf());
	context->CSSetShaderResources(0, 1, b.lightsSRV.GetAddressOf());
	context->CSSetUnorderedAccessViews(0, 1, b.clustersUAV.GetAddressOf(), nullptr);
	context->CSSetShader(resources->_lightClustersBuildCS.Get(), nullptr, 0);
	// A thread group is a row of clusters; z: the slices, times the eyes
	context->Dispatch(1, LIGHT_CLUSTERS_Y, LIGHT_CLUSTERS_Z * (g_bUseSteamVR ? 2 : 1));
	context->CSSetShaderResources(0, 1, &nullSRV);
	context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);
	resources->EndAnnotatedEvent();
	return true;
}

// The new PBR shading with pbr_clustered_lights: builds the light clusters for this frame and
// binds them to the lighting pass (t26: the lights, t27: the clusters), with the clusters' scene
// in the shading system's constant buffer (clustered_lights = 1). Call it after SetLights().
// Otherwise (or if they can't be built) the lighting reads the 16 lights in the constant buffer.
static void PrepareClusteredLights(DeviceResources* resources, bool bPBRShadingV2)
{
	g_ShadingSys_PSBuffer.clustered_lights = 0.0f;
	LightClustersCBuffer lcb;
	if (bPBRShadingV2 && g_bPBRClusteredLights && BuildLightClusters(resources, lcb))
	{
		const bool vr = lcb.vrMode > 0.5f;
		g_ShadingSys_PSBuffer.cluster_scene_rect[0] = vr ? 0.0f : lcb.viewport[0];
		g_ShadingSys_PSBuffer.cluster_scene_rect[1] = vr ? 0.0f : lcb.viewport[1];
		g_ShadingSys_PSBuffer.cluster_scene_rect[2] = vr ? lcb.fullSize[0] : lcb.viewport[2];
		g_ShadingSys_PSBuffer.cluster_scene_rect[3] = vr ? lcb.fullSize[1] : lcb.viewport[3];
		g_ShadingSys_PSBuffer.clustered_lights = 1.0f;
		ID3D11ShaderResourceView* srvs[2] = { s_lightClusters.lightsSRV.Get(), s_lightClusters.clustersSRV.Get() };
		resources->_d3dDeviceContext->PSSetShaderResources(26, 2, srvs);
	}
	resources->InitPSConstantShadingSystem(resources->_shadingSysBuffer.GetAddressOf(), &g_ShadingSys_PSBuffer);
}

// Unbinds the clusters from the lighting pass (the cluster pass writes them again)
static void UnbindClusteredLights(DeviceResources* resources)
{
	ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
	resources->_d3dDeviceContext->PSSetShaderResources(26, 2, nullSRVs);
}

// ---- The cloud emitters' hierarchy (Emitters with LightVolume = 1, CloudsEmitterTreeDefs.h) ----
constexpr UINT EMITTER_TREE_BLOCK_PX = 8; // EMITTER_TREE_BLOCK
constexpr UINT EMITTER_TREE_BASE_GROUP_TEXELS = 4; // BASE_GROUP_TEXELS (CloudsEmitterTreeBaseCommon.h): base texels per group, along each axis
constexpr int EMITTER_TREE_MAX_LEVELS = 16;
static struct CloudsEmitterTree
{
	// Four RGBA32F textures with all their mips (the sums tree0, tree1 and the bounding boxes
	// treeMin, treeMax): per level, a UAV to write it and an SRV to read it for the next one, and
	// the SRVs of the whole chain for the light volume
	static constexpr int NUM_TEX = 4;
	ComPtr<ID3D11Texture2D> tex[NUM_TEX];
	ComPtr<ID3D11UnorderedAccessView> uav[NUM_TEX][EMITTER_TREE_MAX_LEVELS];
	ComPtr<ID3D11ShaderResourceView> levelSRV[NUM_TEX][EMITTER_TREE_MAX_LEVELS];
	ComPtr<ID3D11ShaderResourceView> srv[NUM_TEX];
	UINT width = 0, height = 0; // The base level (powers of two)
	int levels = 0;
	bool failed = false;
} s_cloudsEmitterTree;

static void ReleaseCloudsEmitterTree()
{
	CloudsEmitterTree& t = s_cloudsEmitterTree;
	for (int k = 0; k < CloudsEmitterTree::NUM_TEX; k++)
	{
		for (int l = 0; l < EMITTER_TREE_MAX_LEVELS; l++)
		{
			t.uav[k][l].Release();
			t.levelSRV[k][l].Release();
		}
		t.srv[k].Release();
		t.tex[k].Release();
	}
	t.width = t.height = 0;
	t.levels = 0;
	t.failed = false;
}

static UINT NextPowerOfTwo(UINT v)
{
	UINT p = 8; // At least one thread group
	while (p < v)
		p <<= 1;
	return p;
}

// Builds the emitters' hierarchy for this frame (its base level from the scene's emitter texels,
// then each level from the previous one) and returns its four textures' SRVs for the light volume's
// t5 to t8, with its top level in cb.emitterTreeTop. The clouds' constant buffer must already be
// filled (InitPSConstantBufferClouds()), and the positions resolved. False if it couldn't be built.
static bool RenderCloudsEmitterTree(DeviceResources* resources, CloudsCBuffer& cb, ID3D11ShaderResourceView* srvs[4])
{
	CloudsEmitterTree& t = s_cloudsEmitterTree;
	ID3D11ComputeShader* baseCS = g_bUseSteamVR ? resources->_cloudsEmitterTreeBaseCS_VR.Get() : resources->_cloudsEmitterTreeBaseCS.Get();
	ID3D11ComputeShader* reduceCS = resources->_cloudsEmitterTreeReduceCS.Get();
	if (baseCS == nullptr || reduceCS == nullptr || t.failed)
		return false;
	// The base level covers the scene (the viewport in flat mode, the eye's buffer in VR)
	const float sceneW = cb.vrMode > 0.5f ? cb.fullSize[0] : cb.viewport[2];
	const float sceneH = cb.vrMode > 0.5f ? cb.fullSize[1] : cb.viewport[3];
	const UINT width = NextPowerOfTwo((UINT)ceilf(sceneW / EMITTER_TREE_BLOCK_PX));
	const UINT height = NextPowerOfTwo((UINT)ceilf(sceneH / EMITTER_TREE_BLOCK_PX));
	if (t.srv[0] == nullptr || t.width != width || t.height != height)
	{
		ReleaseCloudsEmitterTree();
		int levels = 1;
		while ((max(width, height) >> (levels - 1)) > 1)
			levels++;
		auto& device = resources->_d3dDevice;
		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = width;
		desc.Height = height;
		desc.MipLevels = levels;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		bool ok = levels <= EMITTER_TREE_MAX_LEVELS;
		for (int k = 0; k < CloudsEmitterTree::NUM_TEX && ok; k++)
		{
			ok = SUCCEEDED(device->CreateTexture2D(&desc, nullptr, t.tex[k].GetAddressOf())) &&
				SUCCEEDED(device->CreateShaderResourceView(t.tex[k].Get(), nullptr, t.srv[k].GetAddressOf()));
			for (int l = 0; l < levels && ok; l++)
			{
				D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
				uavDesc.Format = desc.Format;
				uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
				uavDesc.Texture2D.MipSlice = l;
				D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
				srvDesc.Format = desc.Format;
				srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				srvDesc.Texture2D.MostDetailedMip = l;
				srvDesc.Texture2D.MipLevels = 1;
				ok = SUCCEEDED(device->CreateUnorderedAccessView(t.tex[k].Get(), &uavDesc, t.uav[k][l].GetAddressOf())) &&
					SUCCEEDED(device->CreateShaderResourceView(t.tex[k].Get(), &srvDesc, t.levelSRV[k][l].GetAddressOf()));
			}
		}
		if (!ok)
		{
			log_debug("[DBG] [PROF] [CLOUDS] Could not create the emitters' hierarchy (%ux%u)", width, height);
			ReleaseCloudsEmitterTree();
			t.failed = true;
			return false;
		}
		t.width = width;
		t.height = height;
		t.levels = levels;
		log_debug("[DBG] [PROF] [CLOUDS] Emitters' hierarchy: %ux%u, %d levels", width, height, levels);
	}

	auto& context = resources->_d3dDeviceContext;
	ID3D11ShaderResourceView* nullSRVs[4] = { nullptr, nullptr, nullptr, nullptr };
	ID3D11UnorderedAccessView* nullUAVs[4] = { nullptr, nullptr, nullptr, nullptr };
	resources->BeginAnnotatedEvent(L"CloudsEmitterTree");
	// The base level, from the scene: t0 the positions, t1 the color buffer (the scene's colors
	// before the lighting), t2 the shading system's mask, t3 the material mask
	context->CSSetConstantBuffers(4, 1, resources->_shadingSysBuffer.GetAddressOf());
	context->CSSetConstantBuffers(13, 1, resources->_cloudsConstantBuffer.GetAddressOf());
	ID3D11ShaderResourceView* baseSRVs[4] = { resources->_depthBufSRV.Get(), resources->_offscreenAsInputShaderResourceView.Get(),
		resources->_ssMaskSRV.Get(), resources->_ssaoMaskSRV.Get() };
	ID3D11UnorderedAccessView* uavs[4] = { t.uav[0][0].Get(), t.uav[1][0].Get(), t.uav[2][0].Get(), t.uav[3][0].Get() };
	context->CSSetShaderResources(0, 4, baseSRVs);
	context->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
	context->CSSetShader(baseCS, nullptr, 0);
	// EMITTER_TREE_BASE_GROUP_TEXELS x EMITTER_TREE_BASE_GROUP_TEXELS base texels per group
	context->Dispatch(t.width / EMITTER_TREE_BASE_GROUP_TEXELS, t.height / EMITTER_TREE_BASE_GROUP_TEXELS, 1);
	context->CSSetShaderResources(0, 4, nullSRVs);
	context->CSSetUnorderedAccessViews(0, 4, nullUAVs, nullptr);
	// Each level from the previous one
	context->CSSetShader(reduceCS, nullptr, 0);
	for (int l = 1; l < t.levels; l++)
	{
		const UINT w = max(t.width >> l, 1u), h = max(t.height >> l, 1u);
		ID3D11ShaderResourceView* childSRVs[4];
		ID3D11UnorderedAccessView* levelUAVs[4];
		for (int k = 0; k < 4; k++)
		{
			childSRVs[k] = t.levelSRV[k][l - 1].Get();
			levelUAVs[k] = t.uav[k][l].Get();
		}
		context->CSSetShaderResources(0, 4, childSRVs);
		context->CSSetUnorderedAccessViews(0, 4, levelUAVs, nullptr);
		context->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
		context->CSSetShaderResources(0, 4, nullSRVs);
		context->CSSetUnorderedAccessViews(0, 4, nullUAVs, nullptr);
	}
	context->CSSetShader(nullptr, nullptr, 0);
	resources->EndAnnotatedEvent();
	cb.emitterTreeTop = (float)(t.levels - 1);
	cb.emitterTreeOn = 1.0f;
	for (int k = 0; k < CloudsEmitterTree::NUM_TEX; k++)
		srvs[k] = t.srv[k].Get();
	return true;
}

// ---- The clouds' light volume (LightVolume = 1, CloudsFroxelDefs.h) ----
constexpr UINT CLOUD_FROXELS_X = 128, CLOUD_FROXELS_Y = 72, CLOUD_FROXELS_Z = 64; // CloudsFroxelDefs.h
static struct CloudsFroxelBuffers
{
	ComPtr<ID3D11Texture3D> tex; // RGBA16F, FROXELS_Z slices per eye: up to each column's farthest surface
	ComPtr<ID3D11UnorderedAccessView> uav;
	ComPtr<ID3D11ShaderResourceView> srv;
	ComPtr<ID3D11Texture3D> nearTex; // The same, up to each column's nearest surface
	ComPtr<ID3D11UnorderedAccessView> nearUAV;
	ComPtr<ID3D11ShaderResourceView> nearSRV;
	ComPtr<ID3D11SamplerState> sampler; // Trilinear, clamp (the march's s1)
	// The nearest and farthest surfaces per cell column (CloudsFroxelSurfaceCommon.h): RG32F, FROXELS_X x FROXELS_Y per eye
	ComPtr<ID3D11Texture2D> surfaceTex;
	ComPtr<ID3D11UnorderedAccessView> surfaceUAV;
	ComPtr<ID3D11ShaderResourceView> surfaceSRV;
	int eyes = 0;
	bool failed = false;
} s_cloudsFroxels;

static void ReleaseCloudsFroxels()
{
	CloudsFroxelBuffers& f = s_cloudsFroxels;
	f.srv.Release(); f.uav.Release(); f.tex.Release(); f.sampler.Release();
	f.nearSRV.Release(); f.nearUAV.Release(); f.nearTex.Release();
	f.surfaceSRV.Release(); f.surfaceUAV.Release(); f.surfaceTex.Release();
	f.eyes = 0;
	f.failed = false;
}

// Builds the light clusters, then the light volume from them (CloudsFroxels.hlsl). The clouds'
// constant buffer must already be filled (InitPSConstantBufferClouds()), and the shading
// system's too, and the positions resolved. emitterTreeSRVs: the cloud emitters' hierarchy (or nulls). Returns the
// volume for the march's t5 (its sampler in sampler), or null if it couldn't be built; *nearSRV:
// the volume up to the nearest surfaces, for its t6.
static ID3D11ShaderResourceView* RenderCloudsFroxels(DeviceResources* resources,
	ID3D11ShaderResourceView* const* emitterTreeSRVs, ID3D11SamplerState** sampler, ID3D11ShaderResourceView** nearSRV)
{
	CloudsFroxelBuffers& f = s_cloudsFroxels;
	if (resources->_cloudsFroxelsCS == nullptr || f.failed)
		return nullptr;
	const int eyes = g_bUseSteamVR ? 2 : 1;
	if (f.srv == nullptr || f.eyes != eyes)
	{
		ReleaseCloudsFroxels();
		auto& device = resources->_d3dDevice;
		D3D11_TEXTURE3D_DESC desc = {};
		desc.Width = CLOUD_FROXELS_X;
		desc.Height = CLOUD_FROXELS_Y;
		desc.Depth = CLOUD_FROXELS_Z * eyes;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		D3D11_SAMPLER_DESC sd = {};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sd.MaxLOD = D3D11_FLOAT32_MAX;
		D3D11_TEXTURE2D_DESC sdesc = {};
		sdesc.Width = CLOUD_FROXELS_X;
		sdesc.Height = CLOUD_FROXELS_Y * eyes;
		sdesc.MipLevels = 1;
		sdesc.ArraySize = 1;
		sdesc.Format = DXGI_FORMAT_R32G32_FLOAT;
		sdesc.SampleDesc.Count = 1;
		sdesc.Usage = D3D11_USAGE_DEFAULT;
		sdesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		if (FAILED(device->CreateTexture3D(&desc, nullptr, f.tex.GetAddressOf())) ||
			FAILED(device->CreateUnorderedAccessView(f.tex.Get(), nullptr, f.uav.GetAddressOf())) ||
			FAILED(device->CreateShaderResourceView(f.tex.Get(), nullptr, f.srv.GetAddressOf())) ||
			FAILED(device->CreateTexture3D(&desc, nullptr, f.nearTex.GetAddressOf())) ||
			FAILED(device->CreateUnorderedAccessView(f.nearTex.Get(), nullptr, f.nearUAV.GetAddressOf())) ||
			FAILED(device->CreateShaderResourceView(f.nearTex.Get(), nullptr, f.nearSRV.GetAddressOf())) ||
			FAILED(device->CreateSamplerState(&sd, f.sampler.GetAddressOf())) ||
			FAILED(device->CreateTexture2D(&sdesc, nullptr, f.surfaceTex.GetAddressOf())) ||
			FAILED(device->CreateUnorderedAccessView(f.surfaceTex.Get(), nullptr, f.surfaceUAV.GetAddressOf())) ||
			FAILED(device->CreateShaderResourceView(f.surfaceTex.Get(), nullptr, f.surfaceSRV.GetAddressOf())))
		{
			log_debug("[DBG] [PROF] [CLOUDS] Could not create the light volume");
			ReleaseCloudsFroxels();
			f.failed = true;
			return nullptr;
		}
		f.eyes = eyes;
		log_debug("[DBG] [PROF] [CLOUDS] Light volume: %ux%ux%u%s", CLOUD_FROXELS_X, CLOUD_FROXELS_Y, CLOUD_FROXELS_Z,
			eyes == 2 ? " x 2" : "");
	}

	// The clusters: they bind their own constant buffer to the compute shaders' b13
	LightClustersCBuffer lcb;
	if (!BuildLightClusters(resources, lcb))
		return nullptr;

	auto& context = resources->_d3dDeviceContext;
	ID3D11ShaderResourceView* nullSRVs[8] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
	ID3D11UnorderedAccessView* nullUAV = nullptr;
	context->CSSetConstantBuffers(4, 1, resources->_shadingSysBuffer.GetAddressOf());
	context->CSSetConstantBuffers(13, 1, resources->_cloudsConstantBuffer.GetAddressOf());
	// The nearest and farthest surfaces per cell column, from the positions (t0)
	ID3D11ComputeShader* surfaceCS = g_bUseSteamVR ? resources->_cloudsFroxelSurfaceCS_VR.Get() : resources->_cloudsFroxelSurfaceCS.Get();
	if (surfaceCS == nullptr)
		return nullptr;
	resources->BeginAnnotatedEvent(L"CloudsFroxelSurface");
	context->CSSetShaderResources(0, 1, resources->_depthBufSRV.GetAddressOf());
	context->CSSetUnorderedAccessViews(0, 1, f.surfaceUAV.GetAddressOf(), nullptr);
	context->CSSetShader(surfaceCS, nullptr, 0);
	context->Dispatch(CLOUD_FROXELS_X, CLOUD_FROXELS_Y, eyes); // A thread group per cell column
	context->CSSetShaderResources(0, 1, nullSRVs);
	context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
	resources->EndAnnotatedEvent();
	// The light volume
	resources->BeginAnnotatedEvent(L"CloudsFroxels");
	// t1, t2: the lights and the clusters; t3: unused; t4: the surfaces;
	// t5 to t8: the emitters' hierarchy. u0, u1: the volumes up to the farthest and the nearest surfaces.
	ID3D11ShaderResourceView* srvs[8] = { s_lightClusters.lightsSRV.Get(), s_lightClusters.clustersSRV.Get(), nullptr,
		f.surfaceSRV.Get(), emitterTreeSRVs[0], emitterTreeSRVs[1], emitterTreeSRVs[2], emitterTreeSRVs[3] };
	context->CSSetShaderResources(1, 8, srvs);
	ID3D11UnorderedAccessView* uavs[2] = { f.uav.Get(), f.nearUAV.Get() };
	context->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
	context->CSSetShader(resources->_cloudsFroxelsCS.Get(), nullptr, 0);
	context->Dispatch(CLOUD_FROXELS_X / 8, CLOUD_FROXELS_Y / 8, CLOUD_FROXELS_Z * eyes);
	context->CSSetShaderResources(1, 8, nullSRVs);
	ID3D11UnorderedAccessView* nullUAVs[2] = { nullptr, nullptr };
	context->CSSetUnorderedAccessViews(0, 2, nullUAVs, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);
	resources->EndAnnotatedEvent();
	*sampler = f.sampler.Get();
	*nearSRV = f.nearSRV.Get();
	return f.srv.Get();
}

// The clouds' result this frame (the low-resolution texture the upscale reads: premultiplied
// color, alpha = coverage), for the sun flare (RenderSunFlare()), which dims itself by the clouds
// in front of the sun. Null when no clouds were drawn this frame.
static ID3D11ShaderResourceView* s_cloudsFrameResult = nullptr;

void PrimarySurface::RenderClouds()
{
	auto& resources = this->_deviceResources;
	if (g_bEnableVR && !g_bUseSteamVR)
		return;
	const int region = PlayerDataTable[*g_playerIndex].currentRegion;
	if (!UpdateClouds(region))
		return;
	ID3D11PixelShader* ps = g_bUseSteamVR ? resources->_cloudsPS_VR.Get() : resources->_cloudsPS.Get();
	ID3D11PixelShader* upsamplePS = g_bUseSteamVR ? resources->_cloudsUpsamplePS_VR.Get() : resources->_cloudsUpsamplePS.Get();
	ID3D11PixelShader* temporalPS = g_bUseSteamVR ? resources->_cloudsTemporalPS_VR.Get() : resources->_cloudsTemporalPS.Get();
	// The march's t1, t2: the noise; t3: the blue noise
	ID3D11ShaderResourceView* srvs[3] = { nullptr, nullptr, nullptr };
	ID3D11SamplerState* sampler = nullptr;
	if (ps == nullptr || upsamplePS == nullptr || temporalPS == nullptr ||
		!GetCloudsNoise(resources->_d3dDevice, &srvs[0], &srvs[1], &srvs[2], &sampler))
		return;
	const UINT scale = (UINT)GetCloudsDownsample(region);
	const UINT lowWidth = (resources->_backbufferWidth + scale - 1) / scale;
	const UINT lowHeight = (resources->_backbufferHeight + scale - 1) / scale;
	if (!GetCloudsLowResBuffers(resources, lowWidth, lowHeight))
		return;
	CloudsCBuffer cb = {};
	if (!FillWorldRayCB(cb, resources))
		return;
	const PlayerCamera& cam = PlayerDataTable[*g_playerIndex].Camera;
	int pos[3] = { cam.PositionX, cam.PositionY, cam.PositionZ };
	// Films don't update Camera.Position: the camera's position comes from what XWA drew
	float filmRot[3][3];
	if (UseFilmCamera())
		GetFilmCamera(filmRot, pos);

	// XWA's global lights, exactly as they light the ships: the direction from the game (world
	// axes), the shading system's final color (SetLights(), which moves them one slot down when
	// the headlights take slot 0), and the lighting pass's rule (PBRAddV2Common.h): the lights
	// that cast shadows (black level <= 0.95, the suns) at full strength, the others (backdrops:
	// planets, nebulae...) at 25%. The shadow casters first, then the brightest: only the first
	// one shadows the clouds, and only if it's a shadow caster.
	CloudLight lights[MAX_XWA_LIGHTS];
	int numLights = 0;
	const int shift = g_bEnableHeadLights ? 1 : 0;
	const int xwaLights = min((int)*s_XwaGlobalLightsCount, MAX_XWA_LIGHTS - shift);
	for (int i = 0; i < xwaLights; i++)
	{
		Vector4 L = GetXwaLightDir(i);
		const float len = sqrtf(L.x * L.x + L.y * L.y + L.z * L.z);
		const float4& col = g_ShadingSys_PSBuffer.LightColor[i + shift];
		if (len < 1e-4f || col.x + col.y + col.z <= 0.0f)
			continue;
		CloudLight& cl = lights[numLights++];
		cl.shadowCaster = g_ShadowMapVSCBuffer.sm_black_levels[i] <= 0.95f;
		const float modulation = cl.shadowCaster ? 1.0f : 0.25f;
		cl.dir[0] = L.x / len; cl.dir[1] = L.y / len; cl.dir[2] = L.z / len;
		cl.color[0] = modulation * col.x; cl.color[1] = modulation * col.y; cl.color[2] = modulation * col.z;
	}
	std::sort(lights, lights + numLights, [](const CloudLight& a, const CloudLight& b) {
		if (a.shadowCaster != b.shadowCaster)
			return a.shadowCaster;
		return a.color[0] + a.color[1] + a.color[2] > b.color[0] + b.color[1] + b.color[2];
	});
	// The scene's ambient light, as the ships get it (pbr_ambient * pbr_ambient_color, or the
	// active shading mode's own settings)
	const float sceneAmbient[3] = {
		g_ShadingSys_PSBuffer.ambient * g_ShadingSys_PSBuffer.ambient_tint[0],
		g_ShadingSys_PSBuffer.ambient * g_ShadingSys_PSBuffer.ambient_tint[1],
		g_ShadingSys_PSBuffer.ambient * g_ShadingSys_PSBuffer.ambient_tint[2],
	};
	FillCloudsCB(cb, region, pos, lights, min(numLights, 4), sceneAmbient);
	FillCloudsTemporalCB(cb, region, pos);
	const bool bTemporal = cb.historyWeight > 0.0f;
	// The new PBR shading leaves the scene exposed, tonemapped and in sRGB, so the clouds' light
	// gets the same treatment. The other modes don't tonemap: the clouds' colors are used as they are.
	cb.tonemap = IsPBRShadingV2Active() ? 1.0f : 0.0f;
	cb.exposure = g_ShadingSys_PSBuffer.exposure_mult;
	// The dynamic lights' clouds-only strength (light_cloud_strength in their materials)
	for (uint32_t i = 0; i < MAX_CB_POINT_LIGHTS; i++)
		cb.dynamicLightCloudStrength[i] = i < g_ShadingSys_PSBuffer.num_lasers ? g_fDynamicLightCloudStrength[i] : 0.0f;

	if (g_bShowPlayerPosDiag && (g_iPresentCounter % 60) == 0 && numLights > 0)
	{
		// TEMPORARY (Ctrl+Alt+P): the brightest light's world direction, turned into the clouds'
		// camera axes (X right, Y up, Z forward), to compare with what lights the ships
		float v[3];
		for (int c = 0; c < 3; c++)
			v[c] = cb.viewToWorld[0][c] * lights[0].dir[0] + cb.viewToWorld[1][c] * lights[0].dir[1] +
				cb.viewToWorld[2][c] * lights[0].dir[2];
		log_debug("[DBG] [PROF] [CLOUDS] %d lights; first: world %0.3f, %0.3f, %0.3f, camera %0.3f, %0.3f, %0.3f, "
			"color %0.2f, %0.2f, %0.2f, shadow caster: %d; ambient %0.3f, %0.3f, %0.3f",
			numLights, lights[0].dir[0], lights[0].dir[1], lights[0].dir[2], v[0], v[1], v[2],
			lights[0].color[0], lights[0].color[1], lights[0].color[2], (int)lights[0].shadowCaster,
			sceneAmbient[0], sceneAmbient[1], sceneAmbient[2]);
		// The dynamic lights the clouds get (the lighting pass's list, after its range culling and
		// merging): how many are cones (engine lights with light_angle), and the nearest cone
		int cones = 0, nearest = -1;
		const int n = (int)g_ShadingSys_PSBuffer.num_lasers;
		for (int i = 0; i < n; i++)
			if (g_ShadingSys_PSBuffer.LightPointDirection[i].w != 0.0f)
			{
				cones++;
				if (nearest < 0 || -g_ShadingSys_PSBuffer.LightPoint[i].z < -g_ShadingSys_PSBuffer.LightPoint[nearest].z)
					nearest = i;
			}
		log_debug("[DBG] [PROF] [CLOUDS] dynamic lights: %d (in g_LaserList: %d), cones: %d; nearest cone: depth %0.0f m, "
			"falloff %0.0f, range %0.0f m",
			n, g_LaserList._size, cones,
			nearest >= 0 ? -g_ShadingSys_PSBuffer.LightPoint[nearest].z : 0.0f,
			nearest >= 0 ? g_ShadingSys_PSBuffer.LightPoint[nearest].w : 0.0f,
			nearest >= 0 ? sqrtf(g_ShadingSys_PSBuffer.LightPointColor[nearest].w) : 0.0f);
		log_debug("[DBG] [PROF] [CLOUDS] camera altitude along FadeAxis: %0.0f m%s",
			GetCloudsAltitude(region, pos), cb.fadeEnabled > 0.5f ? "" : " (no layers in this region)");
	}

	// In flat mode without the external HUD, the lighting passes (SSAO, SSDO, deferred) blend the
	// reticle into the scene (reticleTex, t20), so the clouds would cover it. The shader thins the
	// clouds where the reticle is. VR and the external HUD draw the reticle after the clouds
	// (RenderExternalHUD()).
	const bool bReticleInScene = !g_bEnableVR && !g_bExternalHUDEnabled && g_bAOEnabled;
	cb.reticleInScene = bReticleInScene ? 1.0f : 0.0f;
	// The temporal filter reads the previous result from one history buffer and writes the new
	// one into the other. The upscale reads the new one (or the march's, without the filter).
	const int prevHistory = s_cloudsTemporal.history;
	const int nextHistory = 1 - prevHistory;
	// The march writes its depths into the same index, and the filter compares them with the
	// previous frame's (where the march stopped), to drop the history where a ship moved.
	ID3D11ShaderResourceView* temporalSRVs[4] = { s_cloudsLowRes.color.srv.Get(), s_cloudsLowRes.depth[nextHistory].srv.Get(),
		s_cloudsLowRes.history[prevHistory].srv.Get(), s_cloudsLowRes.depth[prevHistory].srv.Get() };
	// The upscale's t1: the clouds; t3 (flat mode): the reticle
	ID3D11ShaderResourceView* upsampleSRVs[3] = {
		bTemporal ? s_cloudsLowRes.history[nextHistory].srv.Get() : s_cloudsLowRes.color.srv.Get(), nullptr,
		bReticleInScene ? resources->_ReticleSRV.Get() : nullptr };

	resources->BeginAnnotatedEvent(L"RenderClouds");
	SaveContext();
	cb.numDynamicLights = (float)min(g_iNumDynamicLights, MAX_DYNAMIC_LIGHTS);
	// With the light volume, the cone lights that the march evaluates per step (RenderCloudsFroxels()
	// resets it if there's no volume)
	cb.numMarchCones = cb.lightVolume > 0.5f ? (float)g_iNumMarchCones : 0.0f;
	for (int i = 0; i < g_iNumMarchCones; i++)
		cb.marchCones[i] = g_MarchCones[i];
	resources->InitPSConstantBufferClouds(&cb);
	// b4: the shading system's lights. The clouds read the lasers', explosions' and light
	// emitters' lights from it (LightPoint*, num_lasers), as the lighting pass does.
	resources->InitPSConstantShadingSystem(resources->_shadingSysBuffer.GetAddressOf(), &g_ShadingSys_PSBuffer);
	// The light volume (LightVolume) and its cloud emitters (Emitters) need the positions first, so
	// they're resolved here instead of in the march's pass (t4, the old emitter lights, is unused)
	bool bPositionsResolved = false;
	ID3D11ShaderResourceView* marchSRVs[7] = { srvs[0], srvs[1], srvs[2], nullptr, nullptr, nullptr, nullptr };
	if (cb.emitterLights > 0.5f || cb.lightVolume > 0.5f)
	{
		auto& context = resources->_d3dDeviceContext;
		context->ResolveSubresource(resources->_depthBufAsInput, 0, resources->_depthBuf, 0, AO_DEPTH_BUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(resources->_depthBufAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_depthBuf, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
		bPositionsResolved = true;
	}
	// The cloud emitters (only with the light volume, FillCloudsCB()): their hierarchy, for the
	// light volume's t5..t8
	ID3D11ShaderResourceView* emitterTreeSRVs[4] = { nullptr, nullptr, nullptr, nullptr };
	if (cb.emitterLights > 0.5f)
	{
		if (!RenderCloudsEmitterTree(resources, cb, emitterTreeSRVs))
			cb.emitterLights = 0.0f; // No hierarchy: no emitters
		resources->InitPSConstantBufferClouds(&cb); // emitterTreeOn, emitterTreeTop, emitterLights
	}
	// The light volume (LightVolume): the dynamic lights' and the emitters' light, for the march's
	// t5 and t6 (and their sampler, s1); t7: the dynamic lights, for the cones it evaluates per step
	ID3D11SamplerState* froxelSampler = nullptr;
	if (cb.lightVolume > 0.5f)
	{
		marchSRVs[4] = RenderCloudsFroxels(resources, emitterTreeSRVs, &froxelSampler, &marchSRVs[5]);
		if (marchSRVs[4] == nullptr)
		{
			// Without the volume, the march evaluates the lights per step (and there are no emitters)
			cb.lightVolume = 0.0f;
			cb.numMarchCones = 0.0f;
			cb.emitterLights = 0.0f;
			resources->InitPSConstantBufferClouds(&cb);
		}
		else
		{
			resources->_d3dDeviceContext->PSSetSamplers(1, 1, &froxelSampler);
			if (cb.numMarchCones > 0.0f)
				marchSRVs[6] = s_lightClusters.lightsSRV.Get(); // t7: the cone lights
		}
	}
	// The march, into the low-resolution buffers: the color and the cloud's depth
	resources->BeginAnnotatedEvent(L"CloudsMarch");
	DrawWorldRayPass(resources, ps, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, marchSRVs, 7, sampler,
		s_cloudsLowRes.color.rtv.Get(), lowWidth, lowHeight, !bPositionsResolved, s_cloudsLowRes.depth[nextHistory].rtv.Get());
	resources->EndAnnotatedEvent();
	if (froxelSampler != nullptr)
	{
		ID3D11SamplerState* nullSampler = nullptr;
		resources->_d3dDeviceContext->PSSetSamplers(1, 1, &nullSampler);
	}
	// The temporal filter, at the same resolution
	if (bTemporal)
	{
		resources->BeginAnnotatedEvent(L"CloudsTemporal");
		DrawWorldRayPass(resources, temporalPS, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, temporalSRVs, 4, sampler,
			s_cloudsLowRes.history[nextHistory].rtv.Get(), lowWidth, lowHeight, false);
		resources->EndAnnotatedEvent();
		s_cloudsTemporal.history = nextHistory;
	}
	// The upscale. Premultiplied alpha: the clouds' light plus what they let through of the scene.
	s_cloudsFrameResult = upsampleSRVs[0];
	resources->BeginAnnotatedEvent(L"CloudsUpsample");
	DrawWorldRayPass(resources, upsamplePS, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, upsampleSRVs,
		bReticleInScene ? 3 : 1, sampler, nullptr, 0, 0, false);
	resources->EndAnnotatedEvent();
	RestoreContext();
	resources->EndAnnotatedEvent();
}

inline D3DCOLOR PrimarySurface::EncodeNormal(Vector3 N)
{
	N.normalize();
	uint32_t x = (uint32_t)(255.0f * (0.5f * N.x + 0.5f));
	uint32_t y = (uint32_t)(255.0f * (0.5f * N.y + 0.5f));
	uint32_t z = (uint32_t)(255.0f * (0.5f * N.z + 0.5f));
	D3DCOLOR col = (x << 24) | (y << 16) | (z << 8);
	return col;
}

/*
 * Adds geometry and returns the number of vertices added
 */
inline int PrimarySurface::AddGeometry(const Matrix4 &ViewMatrix, D3DTLVERTEX *particles,
	Vector4 Q, float zdisp, int ofs)
{
	D3DTLVERTEX sample;
	const float part_size = 0.025f;
	int j = ofs;

	sample.sz = 0.0f;
	sample.rhw = 0.0f;
	// AARRGGBB
	sample.color = 0xFFFFFF00;

	// y- is down
	// Fun fact: in external view, the origin is exactly on top of the aiming reticle

	// top-left
	particles[j] = sample;
	particles[j].sx = Q.x - part_size;
	particles[j].sy = Q.y + part_size;
	particles[j].sz = Q.z;
	particles[j].tu = -1.0;
	particles[j].tv =  1.0;
	particles[j].specular = EncodeNormal(Vector3(0.0f, 0.0f, -1.0f));
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	// top-right
	particles[j] = sample;
	particles[j].sx = Q.x + part_size;
	particles[j].sy = Q.y + part_size;
	particles[j].sz = Q.z;
	particles[j].tu = 1.0;
	particles[j].tv = 1.0;
	particles[j].specular = EncodeNormal(Vector3(0.0f, 0.0f, -1.0f));
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	// center
	particles[j] = sample;
	particles[j].sx = Q.x;
	particles[j].sy = Q.y;
	particles[j].sz = Q.z;
	particles[j].tu = 0.0;
	particles[j].tv = 0.0;
	particles[j].specular = EncodeNormal(Vector3(0.0f, 0.0f, -1.0f));
	ProjectSpeedPoint(ViewMatrix, particles, j);
	j++;

	return j - ofs;
}

/*
 * Computes a matrix that can be used to render OBJs modeled in Blender over the OPTs.
 * OBJs have to be pre-scaled by (1.64,1.64,-1.64). It also returns the current
 * HeadingMatrix and the current CockpitCamera matrix.
 *
 * Computes a matrix that transforms points in Modelspace -- as in the framework
 * used to model the OPTs -- into Viewspace 3D.
 *
 * This Viewspace 3D coord sys is *not* directly compatible with backprojected 3D 
 * -- as in the coord sys created during (SBS)VertexShader backprojection -- but
 * a further Viewspace 3D --> 2D projection that compensates for FOVscale and y_center
 * will project into XWA 2D (see AddGeometryVertexShader).
 *
 * In other words, things modeled in Blender over the OPT can be added to the current
 * cockpit using this matrix.
 *
 * The transform chain is:
 *
 * -POV --> CockpitCamera --> -CockpitTranslation
 *
 * In Matrix form:
 *
 * Result = -CockpitTranslation * CockpitCamera * (-POV)
 *
 * In other words:
 *
 * "Translate POV to origin, apply current cockpit camera, apply current cockpit translation"
 *
 * After applying this matrix, do the following to project to XWA 2D:
 *
 * P.x /= sm_aspect_ratio;
 * P.x = FOVscale * (P.x / P.z);
 * P.y = FOVscale * (P.y / P.z) + y_center;
 *
 * This function is used in RenderAdditionalGeometry() and RenderShadowMapOBJ().
 */
Matrix4 PrimarySurface::ComputeAddGeomViewMatrix(Matrix4 *HeadingMatrix, Matrix4 *CockpitMatrix)
{
	Vector4 Rs, Us, Fs, T;
	Matrix4 ViewMatrix, Translation;
	*HeadingMatrix = GetCurrentHeadingMatrix(Rs, Us, Fs, false);
	GetCockpitViewMatrixSpeedEffect(CockpitMatrix, false);
	ViewMatrix = *CockpitMatrix;

	// Apply the roll in VR mode:
	if (g_bEnableVR)
		ViewMatrix = g_VSMatrixCB.viewMat * ViewMatrix;

	// Translate the model so that the origin is at the POV and then scale it
	Matrix4 POVTrans;
	g_ShadowMapVSCBuffer.POV.x = -(*g_POV_X) / g_ShadowMapping.POV_XY_FACTOR;
	g_ShadowMapVSCBuffer.POV.y = -(*g_POV_Z) / g_ShadowMapping.POV_XY_FACTOR;
	g_ShadowMapVSCBuffer.POV.z =  (*g_POV_Y) / g_ShadowMapping.POV_Z_FACTOR; // For some reason, depth is inverted w.r.t POV_Y0
	POVTrans.translate(g_ShadowMapVSCBuffer.POV.x, g_ShadowMapVSCBuffer.POV.y, g_ShadowMapVSCBuffer.POV.z);
	ViewMatrix = ViewMatrix * POVTrans;

	if (g_bDumpSSAOBuffers) {
		log_debug("[DBG] [SHW] X/W HP: %d, %d, %d",
			CraftDefinitionTable[0].LaserEndingHardpoint[0],
			CraftDefinitionTable[0].LaserEndingHardpoint[1],
			CraftDefinitionTable[0].LaserEndingHardpoint[2]);
		log_debug("[DBG] [SHW] Y/W HP: %d, %d, %d",
			CraftDefinitionTable[1].LaserEndingHardpoint[0],
			CraftDefinitionTable[1].LaserEndingHardpoint[1],
			CraftDefinitionTable[1].LaserEndingHardpoint[2]);

		//log_debug("[DBG] object->y: %d", (*objects)[PlayerDataTable[*g_playerIndex].objectIndex].y);
		//log_debug("[DBG] objects: 0x%x, g_objectPtr: 0x%x", objects, *g_objectPtr);
		//log_debug("[DBG] objectIndex: %d, g_FlightSurfaceHeight: %d, cameraY: %d",
			//PlayerDataTable[*g_playerIndex].objectIndex,
			//objects[PlayerDataTable[*g_playerIndex].objectIndex].y, 
			//g_FlightSurfaceHeight, // Not relevant
			//PlayerDataTable[*g_playerIndex].cameraY); // This looks like the absolute pos of the camera

		//log_debug("[DBG] [SHW] POV0: %0.3f, %0.3f, %0.3f", (float)*g_POV_X0, (float)*g_POV_Z0, (float)*g_POV_Y0);
		log_debug("[DBG] [SHW] POV (Original): %0.3f, %0.3f, %0.3f", *g_POV_X, *g_POV_Z, *g_POV_Y);
		log_debug("[DBG] [SHW] Using POV: %0.3f, %0.3f, %0.3f",
			g_ShadowMapVSCBuffer.POV.x, g_ShadowMapVSCBuffer.POV.y, g_ShadowMapVSCBuffer.POV.z);
	}

	// Add the CockpitRef translation
	T.x = PlayerDataTable[*g_playerIndex].Camera.ShakeX * g_fCockpitTranslationScale;
	T.y = PlayerDataTable[*g_playerIndex].Camera.ShakeY * g_fCockpitTranslationScale;
	T.z = PlayerDataTable[*g_playerIndex].Camera.ShakeZ * g_fCockpitTranslationScale;

	T.w = 0.0f;
	T = *HeadingMatrix * T; // The heading matrix is needed to convert the translation into the correct frame
	Translation.translate(-T.x, -T.y, -T.z);
	ViewMatrix = ViewMatrix * Translation;

	if (g_bEnableVR)
	{
		Matrix4 S = Matrix4().scale(-1, -1, 1);
		Matrix4 trackingMat = g_VSMatrixCB.fullViewMat;

		// Get the translation vector
		const float *m = trackingMat.get();
		Vector4 t(m[12], m[13], m[14], 1.0f);
		Matrix4 T = Matrix4().translate(-t.x, -t.y, t.z);

		// Zero-out the translation component
		Vector4 Zero(0, 0, 0, 1);
		trackingMat.setColumn(3, Zero);

		trackingMat.invert();
		ViewMatrix = S * trackingMat * S * T * ViewMatrix;
	}
	return ViewMatrix;
}

void PrimarySurface::RenderAdditionalGeometry()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderAdditionalGeometry");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float x0, y0, x1, y1;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	int NumParticleVertices = 0, NumParticles = 0;
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	Matrix4 HeadingMatrix, CockpitMatrix;

	Matrix4 ViewMatrix = ComputeAddGeomViewMatrix(&HeadingMatrix, &CockpitMatrix);
	
	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	g_ShadertoyBuffer.y_center = bExternalView ? 0.0f : g_fYCenter;
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;

	resources->InitPixelShader(resources->_addGeomPS);
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

	// Update the position of the particles, project them to 2D and add them to the vertex buffer
	/*
	{
		Vector4 QH, QT, RH, RT;
		for (int i = 0; i < 1; i++) {
			// Transform the particles from worldspace to craftspace (using the craft's heading):
			//QH = HeadingMatrix * g_SpeedParticles[i];
			QH.x = 0.0f;
			QH.y = 0.0f;
			QH.z = 1.0f;

			// Transform the current particle into viewspace
			RH = ViewMatrix * QH;

			// Clip the geometry
			if (RH.z > 0.1f && RH.z < g_fSpeedShaderParticleRange &&
				RH.x > -g_fSpeedShaderParticleRange && RH.x < g_fSpeedShaderParticleRange &&
				RH.y > -g_fSpeedShaderParticleRange && RH.y < g_fSpeedShaderParticleRange
			   )
			{
				// Transform the current point with the camera matrix, project it and
				// add it to the vertex buffer
				if (NumParticleVertices < MAX_SPEED_PARTICLES)
					NumParticleVertices += AddGeometry(ViewMatrix, g_SpeedParticles2D, QH, 0.0f, NumParticleVertices);
			}
		}

		D3D11_MAPPED_SUBRESOURCE map;
		HRESULT hr = context->Map(resources->_speedParticlesVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
		if (SUCCEEDED(hr))
		{
			size_t length = sizeof(D3DTLVERTEX) * NumParticleVertices;
			memcpy(map.pData, g_SpeedParticles2D, length);
			context->Unmap(resources->_speedParticlesVertexBuffer, 0);
		}

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_speedParticlesVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		resources->InitVertexShader(resources->_addGeomVS);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	}
	*/

	// Render the Shadow Map OBJ as additional geometry
	UINT stride = sizeof(D3DTLVERTEX), offset = 0;
	resources->InitVertexBuffer(resources->_shadowVertexBuffer.GetAddressOf(), &stride, &offset);
	resources->InitIndexBuffer(resources->_shadowIndexBuffer.Get(), false);
	resources->InitInputLayout(resources->_inputLayout);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitVertexShader(resources->_addGeomVS);

	// Set the ViewMatrix
	g_ShadowMapVSCBuffer.Camera = ViewMatrix;
	g_ShadowMapVSCBuffer.sm_aspect_ratio = g_fCurInGameAspectRatio;
	resources->InitVSConstantBufferShadowMap(resources->_shadowMappingVSConstantBuffer.GetAddressOf(), &g_ShadowMapVSCBuffer);
	resources->InitVSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	// First render: Render the additional geometry
	// input: None
	// output: renderTargetViewPost
	{
		if (g_bEnableVR)
		{
			// This should be the same viewport used in the Execute() function
			// Set the new viewport (a full quad covering the full screen)
			// VIEWPORT-LEFT
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
			viewport.Height = g_fCurScreenHeight;
			viewport.TopLeftX = 0.0f;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			resources->InitViewport(&viewport);
		}
		else
			resources->InitViewport(&g_nonVRViewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio		=  g_fAspectRatio;
		g_VSCBuffer.z_override			= -1.0f;
		g_VSCBuffer.sz_override			= -1.0f;
		g_VSCBuffer.mult_z_override		= -1.0f;
		g_VSCBuffer.apply_uv_comp       =  false;
		g_VSCBuffer.bPreventTransform	=  0.0f;
		if (g_bEnableVR)
		{
			g_VSCBuffer.bFullTransform   = 1.0f; // Setting bFullTransform tells the VS to use VR projection matrices
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.bFullTransform   =  0.0f; // Setting bFullTransform tells the VS to use VR projection matrices
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		if (g_bUseSteamVR)
			context->DrawIndexedInstanced(g_ShadowMapping.NumIndices, 2, 0, 0, 0); // Draw OBJ // if (g_bUseSteamVR)
		else
			context->DrawIndexed(g_ShadowMapping.NumIndices, 0, 0);

		// Render the additional geometry on the right eye
		if (g_bEnableVR && !g_bUseSteamVR) {
			// VIEWPORT-RIGHT
			viewport.Width = (float)resources->_backbufferWidth / 2.0f;
			viewport.TopLeftX = (float)viewport.Width;
			viewport.Height = (float)resources->_backbufferHeight;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			resources->InitViewport(&viewport);
			// Set the right projection matrix
			g_VSMatrixCB.projEye[0] = g_FullProjMatrixRight;
			resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

			if (g_bUseSteamVR)
				context->OMSetRenderTargets(1, resources->_renderTargetViewPostR.GetAddressOf(), NULL);
			else
				context->OMSetRenderTargets(1, resources->_renderTargetViewPost.GetAddressOf(), NULL);
			context->DrawIndexed(g_ShadowMapping.NumIndices, 0, 0); // Draw OBJ
		}
	}

	/*
	if (g_bDumpSSAOBuffers)
	{
		DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatPng, L"C:\\Temp\\_addGeom.png");
	}
	*/

	// Second render: compose
	{
		// Reset the viewport for non-VR mode, post-proc viewport (cover the whole screen)
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width    = g_fCurScreenWidth;
		viewport.Height   = g_fCurScreenHeight;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);

		// Reset the vertex shader to regular 2D post-process
		// Set the Vertex Shader Constant buffers
		resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
			0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

		// Set/Create the VertexBuffer and set the topology, etc
		UINT stride = sizeof(MainVertex), offset = 0;
		resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_mainInputLayout);
		resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

		// Reset the UV limits for this shader
		GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
		g_ShadertoyBuffer.x0 = x0;
		g_ShadertoyBuffer.y0 = y0;
		g_ShadertoyBuffer.x1 = x1;
		g_ShadertoyBuffer.y1 = y1;
		g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
		g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
		resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

		resources->InitPixelShader(resources->_addGeomComposePS);
		// Clear all the render target views
		ID3D11RenderTargetView *rtvs_null[5] = {
			NULL, // Main RTV
			NULL, // Bloom
			NULL, // Depth
			NULL, // Norm Buf
			NULL, // SSAO Mask
		};
		context->OMSetRenderTargets(5, rtvs_null, NULL);

		// DEBUG
		/*
		if (g_iPresentCounter == CAPTURE_FRAME)
		{
			DirectX::SaveWICTextureToFile(context, resources->_shadertoyAuxBuf, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_shadertoyAuxBuf.jpg");
			DirectX::SaveWICTextureToFile(context, resources->_shadertoyBuf, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_shadertoyBuf.jpg");
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBuffer, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_offscreenBuf-1.jpg");
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_offscreenBufferPost-1.jpg");
		}
		*/
		// DEBUG

		// The output from the previous effect will be in offscreenBufferPost, so let's resolve it
		// to _shadertoyBuf to use it now:
		context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR)
			context->ResolveSubresource(
				resources->_shadertoyBuf, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[2] = {
			resources->_offscreenAsInputShaderResourceView.Get(), // The current render
			resources->_shadertoySRV.Get(),	 // The effect rendered in the previous pass
			//resources->_depthBufSRV.Get(),   // The depth buffer
		};
		context->PSSetShaderResources(0, 2, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	// Copy the result (_offscreenBufferPost) to the _offscreenBuffer so that it gets displayed
	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout); // Not sure this is really needed

	this->_deviceResources->EndAnnotatedEvent();
}

/*
 * Computes the Parallel Projection Matrix from the point of view of the current light.
 * Since this is a parallel projection, the result is a Rotation Matrix that aligns the
 * ViewSpace coordinates so that the origin is now the current light looking at the
 * previous ViewSpace origin.
 */
Matrix4 ComputeLightViewMatrix(int idx, Matrix4 &Heading, bool invert)
{
	Matrix4 L;
	L.identity();

	// Use the same light direction as SetLights(), so the shadow maps follow the sun override
	Vector4 xwaLight = GetXwaLightDir(idx);

	xwaLight = Heading * xwaLight;
	xwaLight.normalize();
	//log_debug("[DBG] [SHW] xwaLight: %0.3f, %0.3f, %0.3f", xwaLight.x, xwaLight.y, xwaLight.z);

	// Rotate the light vector so that it lies in the X-Z plane
	//Vector4 temp;
	Matrix4 rotX, rotY, rot;
	float pitch = atan2(xwaLight.y, xwaLight.z);
	rotX.rotateX(pitch / DEG2RAD);
	//temp = rotX * xwaLight;
	// temp lies now in the X-Z plane, so Y is always zero:
	//log_debug("[DBG] [SHW] temp: %0.3f, %0.3f, %0.3f", temp.x, temp.y, temp.z);

	// Rotate the vector around the Y axis so that x --> 0
	rotY.rotateY(-asin(xwaLight.x) / DEG2RAD);
	//temp = rotY * temp;
	rot = rotY * rotX;
	//temp = rot * xwaLight;
	// x and y should now be 0, with z = 1 all the time:
	//log_debug("[DBG] [SHW] temp: %0.3f, %0.3f, %0.3f", temp.x, temp.y, temp.z);

	// It is now easy to build a TBN matrix:
	Vector4 R(1.0f, 0.0f, 0.0f, 0.0f);
	Vector4 U(0.0f, 1.0f, 0.0f, 0.0f);
	Vector4 F(0.0f, 0.0f, -1.0f, 0.0f); // We use -1 here so that the light points towards the origin

	// Invert the rotation chain:
	rot.transpose();
	// Invert the TBN system
	R = rot * R;
	U = rot * U;
	F = rot * F;
	// Build a TBN matrix in ViewSpace
	if (!invert)
		L.set(
			R.x, U.x, F.x, 0,
			R.y, U.y, F.y, 0,
			R.z, U.z, F.z, 0,
			0, 0, 0, 1
		);
	else
		L.set(
			R.x, R.y, R.z, 0,
			U.x, U.y, U.z, 0,
			F.x, F.y, F.z, 0,
			0, 0, 0, 1
		);

	return L;
}

void IncreaseSMZFactor(float Delta) {
	g_ShadowMapVSCBuffer.sm_z_factor += Delta;
	log_debug("[DBG] [SHW] sm_z_factor: %0.3f, FOVscale: %0.3f, FOVDist: %0.3f",
		g_ShadowMapVSCBuffer.sm_z_factor, g_ShadowMapVSCBuffer.sm_FOVscale, *g_fRawFOVDist);
}

/*
 * WE CANNOT DELETE THIS FUNCTION YET.
 * Tagging using the FlightGroup info does not work during film playback, so we need
 * to use this version for that case.
 *
 * For each Sun Centroid stored in the previous frame, check if they match any of
 * XWA's lights. If there's a match, we have found the global sun and we can stop
 * computing shadows from the other lights.
 * For each light that doesn't match, if the light isn't near the edge of the screen,
 * then we know that this light doesn't correspond to a sun, so we can stop computing
 * shadows for that light.
 */
void PrimarySurface::OldTagXWALights()
{
	int NumTagged = 0;
	// Get the screen limits, we'll need them to tell when a light is visible on the screen
	float x0, y0, x1, y1;
	bool bExternal = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	// Don't bother tagging lights if we're parked in the hangar.
	// Don't tag anything in external view if the y_center hasn't been fixed
	// A few lines below, we use projectMetric() and that uses y_center.
	//if (*g_playerInHangar || (bExternal && !g_bYCenterHasBeenFixed))
	if (*g_playerInHangar || bExternal)
		return;
#undef RT_SIDE_LIGHTS
#ifdef RT_SIDE_LIGHTS
	return;
#endif
	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1, true);

	// Check all the lights to see if they match any sun centroid
	for (int LightIdx = 0; LightIdx < *s_XwaGlobalLightsCount; LightIdx++)
	{
		// Skip lights that have been tagged. If we have tagged everything, then
		// we can stop tagging lights in future frames
		if (g_XWALightInfo[LightIdx].bTagged) {
			NumTagged++;
			if (NumTagged >= *s_XwaGlobalLightsCount) {
				log_debug("[DBG] [SHW] All lights have been tagged. Will set bAllLightsTagged to stop tagging lights");
				g_ShadowMapping.bAllLightsTagged = true;
				return;
			}
			continue;
		}

		Vector4 xwaLight = Vector4(
			s_XwaGlobalLights[LightIdx].PositionX / 32768.0f,
			s_XwaGlobalLights[LightIdx].PositionY / 32768.0f,
			s_XwaGlobalLights[LightIdx].PositionZ / 32768.0f,
			0.0f);
		// Convert the XWA light direction into viewspace coordinates:
		Vector4 light = g_CurrentHeadingViewMatrix * xwaLight;

		// Only test lights in front of the camera:
		if (light.z <= 0.0f)
			continue;

		// Project this light to screen coords to see if it's visible
		Vector3 L(light.x, light.y, light.z);
		L *= 65536.0f;
		Vector3 p = projectMetric(L, g_viewMatrix, g_FullProjMatrixLeft, true);
		// p is now in post-proc UV coords. If it's within (x0,y0)-(x1,y1) then this
		// light is visible on the screen
		/*if (p.x < x0 + 0.05f || p.x > x1 - 0.05f ||
			p.y < y0 + 0.05f || p.y > y1 - 0.05f)
			continue;*/
		bool Visible = x0 + 0.05f < p.x && p.x < x1 - 0.05f && 
			           y0 + 0.05f < p.y && p.y < y1 - 0.05f;
		if (!Visible)
			continue;

		// If we reach this point, it means this light is visible on the screen
		for (int CentroidIdx = 0; CentroidIdx < g_iNumSunCentroids; CentroidIdx++)
		{
			float X, Y, Z;
			Vector3 c, SunCentroid = g_SunCentroids[CentroidIdx];

			// Compensate point...
			X = SunCentroid.x;
			//Y = SunCentroid.y + bExternal ? 0.0f : g_ShadertoyBuffer.y_center;
			Y = SunCentroid.y + g_ShadertoyBuffer.y_center;
			Z = SunCentroid.z;

			c.set(X, Y, Z);
			c.normalize();
			light.normalize();
			// Here we're taking the dot product between the light's direction and the compensated
			// centroid. Note that a centroid c = [0,0,0] is directly in the middle of the screen.
			// So the vertical FOV should help us predict if the compensated centroid is visible
			// in the screen or not.
			float dot = c.x*light.x + c.y*light.y + c.z*light.z;
			/*log_debug("[DBG] [SHW] sun vector: [%0.3f, %0.3f, %0.3f], Centroid: [%0.3f, %0.3f, %0.3f]",
				c.x, c.y, c.z, X, Y, Z);
			log_debug("[DBG] [SHW] light: [%0.3f, %0.3f, %0.3f], dot: %0.3f, SUN: %d",
				light.x, light.y, light.z, dot, dot > 0.98f);*/

			if (dot > 0.98f)
			{
				// Associate an XWA light to this texture and stop checking
				log_debug("[DBG] [SHW] Sun Found: Light %d, dot: %0.3f", LightIdx, dot);
				log_debug("[DBG] [SHW] centr: [%0.3f, %0.3f, %0.3f], light: [%0.3f, %0.3f, %0.3f]",
					c.x, c.y, c.z, light.x, light.y, light.z);

				if (g_ShadowMapping.bMultipleSuns) 
				{
					// There may be missions with multiple suns, so, let's tag this one as a sun
					// but let's keep tagging.
					g_XWALightInfo[LightIdx].bIsSun = true;
					g_XWALightInfo[LightIdx].bTagged = true;
					break;
				}
				else {
					// At this point, I probably only want one sun casting shadows. So, as soon as we find our sun, we
					// can stop tagging and shut down all the other lights as shadow casters.
					for (int j = 0; j < *s_XwaGlobalLightsCount; j++)
					{
						g_XWALightInfo[j].bIsSun = (j == LightIdx); // LightIdx is the current light being tagged
						g_XWALightInfo[j].bTagged = true;
					}
					g_ShadowMapping.bAllLightsTagged = true; // We found the global sun, stop tagging lights
					return;
				}

			}
		}

		// If we reach this point, the light is visible and it has been tested against all
		// centroids. If the light was not tagged, then it's not a sun
		if (!g_XWALightInfo[LightIdx].bTagged && NumTagged < *s_XwaGlobalLightsCount - 1) // Keep at least one light as shadow caster
		{
			// If we reach this point, then the light hasn't been tagged, it's clearly visible 
			// on the screen and it's not a sun
			g_XWALightInfo[LightIdx].bTagged = true;
			g_XWALightInfo[LightIdx].bIsSun = false;
			log_debug("[DBG] [SHW] Light: %d is *NOT* a Sun", LightIdx);
			log_debug("[DBG] [SHW] light: %0.3f, %0.3f, %0.3f", light.x, light.y, light.z);
			log_debug("[DBG] [SHW] p: %0.3f, %0.3f", p.x, p.y);
			log_debug("[DBG] [SHW] limits: (%0.3f, %0.3f)-(%0.3f, %0.3f)", x0, y0, x1, y1);
			log_debug("[DBG] [SHW] g_bCustomFOVApplied: %d, Frame: %d, VR mode: %d",
				g_bCustomFOVApplied, g_iPresentCounter, g_bEnableVR);
			ShowMatrix4(g_CurrentHeadingViewMatrix, "g_CurrentHeadingViewMatrix");
		}
	} // for LightIdx
}

/*
 * Tag the lights by looking at the Flight Groups and checking the GroupId-ImageId.
 */
void PrimarySurface::TagXWALights()
{
	int numSuns = 0;
	const int numLights = *s_XwaGlobalLightsCount;
	// When the player is in the hangar, the current region is maxRegion + 1 (apparently).
	// So, in that case, we're defaulting to the first region instead.
	const int curRegion = *g_playerInHangar ? 0 : PlayerDataTable[*g_playerIndex].currentRegion;

	constexpr int MAX_FLIGHT_GROUPS = 192;
	constexpr int MAX_PLANET_IDS    = 104;
	constexpr int MAX_MODEL_IDX     = 557;
	constexpr int CraftId_183_9001_1100_ResData_Backdrop = 183;
	const XwaMission* mission = *(XwaMission**)0x09EB8E0;

	log_debug("[DBG] [FG] ------------------------------");
	log_debug("[DBG] [FG] Tagging Lights. curRegion: %d", curRegion);

	// Clear all previous tags so that we can start from scratch.
	for (int i = 0; i < numLights; i++)
	{
		g_XWALightInfo[i].bIsSun = false;
		g_XWALightInfo[i].bTagged = false;
		g_XWALightInfo[i].backdropKey = -1;
	}

	for (int FGIdx = 0; FGIdx < MAX_FLIGHT_GROUPS; FGIdx++)
	{
		if (g_ShadowMapping.bAllLightsTagged)
			break;

		const int CraftId  = mission->FlightGroups[FGIdx].CraftId;
		const int PlanetId = mission->FlightGroups[FGIdx].PlanetId;

		if (CraftId == CraftId_183_9001_1100_ResData_Backdrop && PlanetId < MAX_PLANET_IDS)
		{
			const short SX     = mission->FlightGroups[FGIdx].StartPoints->X;
			const short SY     = mission->FlightGroups[FGIdx].StartPoints->Y;
			const short SZ     = mission->FlightGroups[FGIdx].StartPoints->Z;
			const int   region = mission->FlightGroups[FGIdx].StartPointRegions[0];

			// By looking here:
			// https://github.com/MikeG621/Platform/blob/master/Xwa/FlightGroup.cs
			// and Yogeme, it turns out that GlobalCargo is mapped to the "shadow" field
			// when this is a backdrop -- and sometimes this field can be negative, hence
			// the use of max(0, X) below:
			int shadow = (int)mission->FlightGroups[FGIdx].GlobalCargoIndex;
			const char* spCargo = mission->FlightGroups[FGIdx].SpecialCargo;
			if (shadow == 255) shadow = 0;

			// The scale of the backdrops is pre-determined. The first two backdrops are
			// scale = 0.895 (and it appears that "shadow" is always 5 in this case).
			// The rest of the backdrops are scale 1.055 and "shadow" can be any number
			// See Yogeme, XwaForm.cs, search for "0.895"

			const int ModelIndex = g_XwaPlanets[PlanetId].ModelIndex;
			const uint8_t BackdropFlags = g_XwaPlanets[PlanetId].BackdropFlags;

			/*log_debug("[DBG] [FG] FGIdx: %d, PlanetId: %d-%d, region: %d, ModelIndex: %d",
				FGIdx, PlanetId, shadow, region, ModelIndex);*/
			if (region == curRegion && ModelIndex < MAX_MODEL_IDX)
			{
				const int GroupId = g_ExeObjectsTable[ModelIndex].DataIndex1;
				const int ImageId = g_ExeObjectsTable[ModelIndex].DataIndex2;

				Vector3 S = Vector3((float)SX, (float)-SY, (float)SZ);
				S = S.normalize();

				// The backdrop of each light: its light points at it, like the suns' below.
				// HDR cubemaps turn off the lights of the backdrops they hide.
				const int backdropKey = MakeKeyFromGroupIdImageId(GroupId, ImageId);
				for (int LightIdx = 0; LightIdx < min(numLights, MAX_XWA_LIGHTS); LightIdx++)
				{
					if (g_XWALightInfo[LightIdx].backdropKey >= 0)
						continue;
					Vector3 L = Vector3(
						s_XwaGlobalLights[LightIdx].PositionX / 32768.0f,
						s_XwaGlobalLights[LightIdx].PositionY / 32768.0f,
						s_XwaGlobalLights[LightIdx].PositionZ / 32768.0f);
					L = L.normalize();
					if (L.dot(S) > 0.975f)
						g_XWALightInfo[LightIdx].backdropKey = backdropKey;
				}

				// These are the GroupIds that correspond to suns:
				if (9001 <= GroupId && GroupId <= 9010)
				{
					log_debug("[DBG] [FG] [%s], CraftId: %d, PlanetId: %d, S:[%0.3f, %0.3f, %0.3f]",
						mission->FlightGroups[FGIdx].Name, CraftId, PlanetId, S.x, S.y, S.z);
					log_debug("[DBG] [FG]    region: %d, curRegion: %d, Group-Id: %d-%d",
						region, curRegion, GroupId, ImageId);

					// Now check the lights in this region to find a match
					for (int LightIdx = 0; LightIdx < numLights; LightIdx++)
					{
						if (!g_XWALightInfo[LightIdx].bTagged)
						{
							Vector3 L = Vector3(
								s_XwaGlobalLights[LightIdx].PositionX / 32768.0f,
								s_XwaGlobalLights[LightIdx].PositionY / 32768.0f,
								s_XwaGlobalLights[LightIdx].PositionZ / 32768.0f);
							L = L.normalize();
							float dot = L.dot(S);

							log_debug("[DBG] [FG] light: %d: [%0.3f, %0.3f, %0.3f], dot: %0.3f, %s",
								LightIdx, L.x, L.y, L.z, dot, (dot > 0.975f) ? "SUN" : "");
							if (dot > 0.975f)
							{
								// There may be missions with multiple suns, so, let's tag this one as a sun
								// but let's keep tagging.
								g_XWALightInfo[LightIdx].bIsSun = true;
								g_XWALightInfo[LightIdx].bTagged = true;
								numSuns++;
							}
						}
					}
				}
			}
		}
	}
	// The hangar appears to be maxRegion + 1, which means there's never an entry
	// for it in the FGs.

	// Finish tagging all the other lights
	for (int i = 0; i < numLights; i++)
	{
		g_XWALightInfo[i].bTagged = true;
	}
	g_ShadowMapping.bAllLightsTagged = true;

	// Disable multiple suns if necessary
	if (!g_ShadowMapping.bMultipleSuns && numSuns > 1)
	{
		for (int i = numLights - 1; i >= 0; i--)
		{
			if (g_XWALightInfo[i].bIsSun)
			{
				g_XWALightInfo[i].bIsSun = false;
				numSuns--;
				if (numSuns == 1)
					break;
			}
		}
	}

	// Check how many suns we have left after all the tagging and leave at least one
	numSuns = 0;
	for (int i = 0; i < numLights; i++)
	{
		if (g_XWALightInfo[i].bIsSun)
		{
			log_debug("[DBG] [FG] Light: %d is a SUN", i);
			numSuns++;
		}
	}

	if (numSuns == 0)
	{
		log_debug("[DBG] [FG] WARNING: No suns after tagging! Enabling first light");
		g_XWALightInfo[0].bIsSun = true;
	}
	log_debug("[DBG] [FG] ------------------------------");
}

/*
* Tag the backdrops by looking at the Flight Groups and checking the GroupId-ImageId.
*/
void PrimarySurface::TagXWABackdrops()
{
	if (g_iBackdropsToTag > 0 && g_iBackdropsToTag == g_iBackdropsTagged)
		return;

	if (g_playerIndex == nullptr || g_playerInHangar == nullptr)
		return;

	// When the player is in the hangar, the current region is maxRegion + 1 (apparently).
	// So, in that case, we're defaulting to the first region instead.
	const int curRegion = *g_playerInHangar ? 0 : PlayerDataTable[*g_playerIndex].currentRegion;

	constexpr int MAX_FLIGHT_GROUPS = 192;
	constexpr int MAX_PLANET_IDS    = 104;
	constexpr int MAX_MODEL_IDX     = 557;
	constexpr int CraftId_183_9001_1100_ResData_Backdrop = 183;
	const XwaMission* mission = *(XwaMission**)0x09EB8E0;

	if (g_bBackdropsReset)
	{
		log_debug("[DBG] [CUBE] ------------------------------");
		log_debug("[DBG] [CUBE] Tagging Backdrops. curRegion: %d", curRegion);
	}

	// From:
	// https://github.com/JeremyAnsel/xwa_hooks/blob/master/xwa_hook_backdrops/hook_backdrops/backdrops.cpp
	// Starfield Zenith (Up) is Z+ (StarPoints[0].Z = 1)
	// GlobalCargoIndex is the same as shadow (for instance 5)
	// Cargo = "0.0" (string)
	// SpecialCargo = "0.94" (string). This is the scale.

	// Nadir is Z-, all other fields are equal to the Zenith
	// North (Fwd) is Y-, SpecialCargo is "1.053"

	for (int FGIdx = 0; FGIdx < MAX_FLIGHT_GROUPS; FGIdx++)
	{
		const int CraftId  = mission->FlightGroups[FGIdx].CraftId;
		const int PlanetId = mission->FlightGroups[FGIdx].PlanetId;

		if (CraftId == CraftId_183_9001_1100_ResData_Backdrop && PlanetId < MAX_PLANET_IDS)
		{
			const short SX     = mission->FlightGroups[FGIdx].StartPoints->X;
			const short SY     = mission->FlightGroups[FGIdx].StartPoints->Y;
			const short SZ     = mission->FlightGroups[FGIdx].StartPoints->Z;
			const int   region = mission->FlightGroups[FGIdx].StartPointRegions[0];

			// By looking here:
			// https://github.com/MikeG621/Platform/blob/master/Xwa/FlightGroup.cs
			// and Yogeme, it turns out that GlobalCargo is mapped to the "shadow" field
			// when this is a backdrop -- and sometimes this field can be negative, hence
			// the use of max(0, X) below:
			int shadow = (int)mission->FlightGroups[FGIdx].GlobalCargoIndex;
			const char* spCargo = mission->FlightGroups[FGIdx].SpecialCargo;
			if (shadow == 255) shadow = 0;

			// The scale of the backdrops is pre-determined. The first two backdrops are
			// scale = 0.895 (and it appears that "shadow" is always 5 in this case).
			// The rest of the backdrops are scale 1.055 and "shadow" can be any number
			// See Yogeme, XwaForm.cs, search for "0.895"

			const int ModelIndex = g_XwaPlanets[PlanetId].ModelIndex;
			const uint8_t BackdropFlags = g_XwaPlanets[PlanetId].BackdropFlags;

			/*log_debug("[DBG] [FG] FGIdx: %d, PlanetId: %d-%d, region: %d, ModelIndex: %d",
			FGIdx, PlanetId, shadow, region, ModelIndex);*/
			if (region == curRegion && ModelIndex < MAX_MODEL_IDX)
			{
				const int GroupId = g_ExeObjectsTable[ModelIndex].DataIndex1;
				const int ImageId = g_ExeObjectsTable[ModelIndex].DataIndex2;

				Vector3 S = Vector3((float)SX, (float)SY, (float)SZ);
				S.normalize();

				if (9001 <= GroupId && GroupId <= 9010)
				{
					// This is a Sun, ignore for now...
				}
				// Starfields tend to have ModelIndex == 0
				else if (ModelIndex == 0 && GroupId < 0)
				{
					if (g_bBackdropsReset)
						log_debug("[DBG] [CUBE] Backdrop. region: %d, PlanetId: %d-%d, S:[%0.3f, %0.3f, %0.3f], scale: %s",
							region, PlanetId, shadow, S.x, S.y, S.z, spCargo);

					// Let's see if this backdrop is contained in Planet2.dat:
					const auto& it = g_BackdropIdToGroupId.find(PlanetId);
					if (it != g_BackdropIdToGroupId.end())
					{
						// This backdrop can be a planet, nebula or starfield
						int groupId = it->second;
						int key = MakeKeyFromGroupIdImageId(groupId, shadow);
						// Check if this backdrop is a starfield
						if (g_StarfieldGroupIdImageIdMap.find(key) != g_StarfieldGroupIdImageIdMap.end())
						{
							if (g_bBackdropsReset) g_iBackdropsToTag++;
							if (g_bBackdropsReset)
								log_debug("[DBG] [CUBE]    STARFIELD --> GroupId-ImageId: %d-%d", groupId, shadow);
							const auto& it = g_GroupIdImageIdToTextureMap.find(key);
							if (it != g_GroupIdImageIdToTextureMap.end())
							{
								Direct3DTexture* tex = (Direct3DTexture*)it->second;
								if (g_bBackdropsReset)
									log_debug("[DBG] [CUBE]        Corresponding Texture Found: 0x%x, 0x%x",
										tex, tex->_textureData._textureView.Get());
								g_iBackdropsTagged++;
								// Classify this starfield and store it
								if (fabs(S.z - 1.0f) < 0.01f)
								{
									g_StarfieldSRVs[STARFIELD_TYPE::TOP] = tex;
								}
								else if (fabs(S.z + 1.0f) < 0.01f)
								{
									g_StarfieldSRVs[STARFIELD_TYPE::BOTTOM] = tex;
								}
								else if (fabs(S.x - 1.0f) < 0.01f)
								{
									g_StarfieldSRVs[STARFIELD_TYPE::RIGHT] = tex;
								}
								else if (fabs(S.x + 1.0f) < 0.01f)
								{
									g_StarfieldSRVs[STARFIELD_TYPE::LEFT] = tex;
								}
								else if (fabs(S.y - 1.0f) < 0.01f)
								{
									g_StarfieldSRVs[STARFIELD_TYPE::BACK] = tex;
								}
								else if (fabs(S.y + 1.0f) < 0.01f)
								{
									g_StarfieldSRVs[STARFIELD_TYPE::FRONT] = tex;
								}
							}
							else
							{
								if (g_bBackdropsReset)
									log_debug("[DBG] [CUBE]        NO Corresponding Texture Found!!!");
							}
						}
						else
						{
							// This backdrop is a planet
							if (g_bBackdropsReset)
								log_debug("[DBG] [CUBE]    PLANET/NEBULA --> GroupId-ImageId: %d-%d", groupId, shadow);
						}
					}
					else
					{
						if (g_bBackdropsReset)
							log_debug("[DBG] [CUBE]    UNCLASSIFIED");
					}
				}
				else
				{
					// NEBULA.DAT
					// 7001-100  --> 64-0
					// 7002-200  --> 65-0
					// ...
					// 7011-1100 --> 73-0

					// GALAXY.DAT
					// 8001-100  --> 74-0
					// ...
					// 8007-700  --> 80-0
					// ...
					// 8010-1000 --> 83-0
					if (g_bBackdropsReset)
						log_debug("[DBG] [CUBE] UNK: GroupId-ImageId: %d-%d, PlanetId: %d",
							GroupId, ImageId, PlanetId);
				}
			}
		}
	}

	if (g_bBackdropsReset)
	{
		log_debug("[DBG] [CUBE] Total backdrops: %d, tagged so far: %d",
			g_iBackdropsToTag, g_iBackdropsTagged);
		log_debug("[DBG] [CUBE] ------------------------------");
	}
	g_bBackdropsReset = false;
}

/*
 * Calls TagXWALights and then fades the lights if necessary.
 */
void PrimarySurface::TagAndFadeXWALights()
{
	auto &resources = this->_deviceResources;
	auto &device = resources->_d3dDevice;
	auto &context = resources->_d3dDeviceContext;
	Matrix4 HeadingMatrix, CockpitMatrix;
	Matrix4 T, Ry, Rx, S;

	// Tag the XWA global lights unless everything has been tagged
	// Looks like the very first frame cannot be used to tag anything: the lights are probably not in
	// the right places and the FOV hasn't been computed, so let's wait until the FOV has been computed
	// to tag anything and we've finished rendering a few frames
	if (g_bCustomFOVApplied && !g_ShadowMapping.bAllLightsTagged && g_iPresentCounter > 5)
	{
		if (!(*viewingFilmState))
			TagXWALights();
		// Films can't use TagXWALights() (there's no FlightGroup info), and OldTagXWALights()
		// doesn't tag in external view: the lights stayed untagged, so all of them were suns
		// and all of them cast RT shadows (the ones at grazing angles left streaks on the hulls).
		// With an HDR cubemap's sun, the light it replaces is the only sun, like after
		// TagXWALights() in flight: the brightest one, which UpdateHDRSun() picks while all the
		// lights are suns. The others go out at once: these tags don't depend on what's on the
		// screen, so they don't need the fade below.
		else if (IsHDRSunReplacingXWASun())
		{
			const int numLights = min(MAX_XWA_LIGHTS, *s_XwaGlobalLightsCount);
			int sunIdx = -1;
			for (int j = 0; j < numLights; j++)
				if (g_XWALightInfo[j].bIsSun && (sunIdx < 0 || s_XwaGlobalLights[j].Intensity > s_XwaGlobalLights[sunIdx].Intensity))
					sunIdx = j;
			if (sunIdx >= 0)
			{
				for (int j = 0; j < numLights; j++)
				{
					g_XWALightInfo[j].bIsSun = (j == sunIdx);
					g_XWALightInfo[j].bTagged = true;
					if (j != sunIdx)
						g_ShadowMapVSCBuffer.sm_black_levels[j] = 1.0f;
				}
				g_ShadowMapping.bAllLightsTagged = true;
				log_debug("[DBG] [SHW] Film with an HDR sun: light %d is the sun", sunIdx);
			}
		}
		else
		{
			// When viewing a film, the lights are apparently not in the right position (!)
			OldTagXWALights();
		}
	}

	// WIP: Re-enable later
	/*if (g_iPresentCounter > 0)
	{
		TagXWABackdrops();
	}*/

	// Display debug information on g_XWALightInfo (are the lights tagged, are they suns?)
	if (g_bDumpSSAOBuffers) {
		log_debug("[DBG] [SHW] RealVFOV: %0.3f, RealHFOV: %0.3f", g_fRealVertFOV / DEG2RAD, g_fRealHorzFOV / DEG2RAD);
		for (int j = 0; j < *s_XwaGlobalLightsCount; j++)
		{
			log_debug("[DBG] [SHW] light[%d], bIsSun: %d, bTagged: %d, black_level: %0.3f",
				j, g_XWALightInfo[j].bIsSun, g_XWALightInfo[j].bTagged, g_ShadowMapVSCBuffer.sm_black_levels[j]);
		}
	}

	// Turn lights on or off
	for (int j = 0; j < *s_XwaGlobalLightsCount; j++) 
	{
		// Instantaneous:
		//g_ShadowMapVSCBuffer.sm_black_levels[j] = g_XWALightInfo[j].bIsSun ? g_ShadowMapping.black_level : 1.0f;

		// Soft transition:
		if (g_ShadowMapVSCBuffer.sm_black_levels[j] >= 0.95f)
			continue;

		// If this light has been tagged and isn't a sun, then fade it!
		if (g_XWALightInfo[j].bTagged && !g_XWALightInfo[j].bIsSun) {
			//g_XWALightInfo[j].fadeout += 0.01f;
			g_ShadowMapVSCBuffer.sm_black_levels[j] += 0.02f;
			if (g_ShadowMapVSCBuffer.sm_black_levels[j] > 0.95f)
				log_debug("[DBG] [SHW] Light %d FADED", j);
		}
	}

	// We do not render the shadowmap in this path if the D3dRendererHook is enabled. See
	// XwaD3dRendererHook:RenderShadowMap()
}

/*
 * In VR mode, the centroid of the sun texture is a new vertex in metric
 * 3D space. We need to project it to the vertex buffer that is used to
 * render the flare (the hyperspace vertex buffer, so it's placed at
 * ~22km away). This projection yields a uv-coordinate in this distant
 * vertex buffer. Then we need to project this distant point to post-proc
 * screen coordinates. The screen-space coords (u,v) have (0,0) at the
 * center of the screen. The output u is further multiplied by the aspect
 * ratio to put the flare exactly on top of the sun.
 * This function projects the 3D centroid to post-proc coords.
 */
void PrimarySurface::ProjectCentroidToPostProc(Vector3 Centroid, float *u, float *v) {
	/*
	 * The following circus happens because the vertex buffer we're using to render the flare
	 * is at ~22km away. We want it there, so that it's at "infinity". So we need to trace a ray
	 * from the camera through the Centroid and then extend that until it intersects the vertex
	 * buffer at that depth. Then we compute the UV coords of the intersection and use that for
	 * the shader. This should avoid visual artifacts in SteamVR because we're using an actual 3D
	 * canvas (the vertex buffer at ~21km) that gets transformed with the regular projection matrices.
	 */
	float U0, U1, U2;
	float V0, V1, V2;
	Vector3 v0, v1, v2, P, orig = Vector3(0.0f, 0.0f, 0.0f), dir;
	float t, tu, tv;
	// The depth of the hyperspace buffer is: 
	float hb_rhw_depth = 0.000863f;
	//g_ShadertoyBuffer.iResolution[1] *= g_fAspectRatio;

	/*
	// Back-project to the depth of the vertex buffer we're using here:
	backProject(QL.x, QL.y, hb_rhw_depth, &QL);
	backProject(QR.x, QR.y, hb_rhw_depth, &QR);
	log_debug("[DBG] Centroid: %0.3f, %0.3f, %0.3f --> Q: %0.3f, %0.3f, %0.3f",
		Centroid.x, Centroid.y, Centroid.z, QL.x, QL.y, QL.z);
	*/

	// Convert the centroid into a direction coming from the origin:
	dir = Centroid;
	dir.normalize();

	// Test the first triangle that makes up the hyperspace VB for an intersection:
	backProjectMetric(0.0f, 0.0f, hb_rhw_depth, &v0);
	backProjectMetric(g_fCurInGameWidth, 0.0f, hb_rhw_depth, &v1);
	backProjectMetric(0.0f, g_fCurInGameHeight, hb_rhw_depth, &v2);
	if (rayTriangleIntersect(orig, dir, v0, v1, v2, t, P, tu, tv, 0)) {
		U0 = 0.0f; U1 = 1.0f; U2 = 0.0f;
		V0 = 0.0f; V1 = 0.0f; V2 = 1.0f;
	}
	else 
	{
		// Test the second triangle that makes up the hyperspace VB for an intersection:
		backProjectMetric(g_fCurInGameWidth, 0.0f, hb_rhw_depth, &v0);
		backProjectMetric(g_fCurInGameWidth, g_fCurInGameHeight, hb_rhw_depth, &v1);
		backProjectMetric(0.0f, g_fCurInGameHeight, hb_rhw_depth, &v2);
		rayTriangleIntersect(orig, dir, v0, v1, v2, t, P, tu, tv, 0);
		U0 = 1.0f; U1 = 1.0f; U2 = 0.0f;
		V0 = 0.0f; V1 = 1.0f; V2 = 1.0f;
	}
	// Interpolate the texture UV using the barycentric (tu, tv) coords:
	*u = tu * U0 + tv * U1 + (1.0f - tu - tv) * U2;
	*v = tu * V0 + tv * V1 + (1.0f - tu - tv) * V2;
	// Change the range to -1..1:
	*u = 2.0f * *u - 1.0f;
	*v = 2.0f * *v - 1.0f;
	// Apply the aspect ratio
	*u *= g_fCurScreenWidth / g_fCurScreenHeight;
}

void PrimarySurface::RenderSunFlare()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderSunFlare");
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	bool bDirectSBS = (g_bEnableVR && !g_bUseSteamVR);
	float x0, y0, x1, y1;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	static float iTime = 0.0f;
	Vector3 Centroid, QL[MAX_SUN_FLARES], QR[MAX_SUN_FLARES];
	Vector2 Q[MAX_SUN_FLARES];
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;

	iTime += 0.01f;
	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_ShadertoyBuffer.x0 = x0;
	g_ShadertoyBuffer.y0 = y0;
	g_ShadertoyBuffer.x1 = x1;
	g_ShadertoyBuffer.y1 = y1;
	g_ShadertoyBuffer.iTime = iTime;
	g_ShadertoyBuffer.y_center = bExternalView ? 0.0f : g_fYCenter;
	g_ShadertoyBuffer.VRmode = g_bEnableVR;
	g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
	// Apply the sun colors stored during previous draw calls
	for (int i = 0; i < g_iSunFlareCount; i++)
		g_ShadertoyBuffer.SunColor[i] = g_SunColors[i];
	g_ShadertoyBuffer.SunFlareCount = g_iSunFlareCount;

	// SteamVR: one full-screen pass per eye, like the flat path, with the sun's center where the
	// procedural sun was drawn in each eye (ProjectSunCentroidVR(), when the sun was drawn). The
	// shaders only draw the flare of sun 0.
	if (g_bUseSteamVR)
	{
		const float W = (float)resources->_backbufferWidth, H = (float)resources->_backbufferHeight;
		extern Vector2 g_SunEyeUVsVR[MAX_SUN_FLARES][2];
		g_ShadertoyBuffer.iResolution[0] = W;
		g_ShadertoyBuffer.iResolution[1] = H;
		g_ShadertoyBuffer.SunCoords[0].x = g_SunEyeUVsVR[0][0].x * W;
		g_ShadertoyBuffer.SunCoords[0].y = g_SunEyeUVsVR[0][0].y * H;
		g_ShadertoyBuffer.SunCoords[0].z = g_SunEyeUVsVR[0][1].x * W;
		g_ShadertoyBuffer.SunCoords[0].w = g_SunEyeUVsVR[0][1].y * H;
		resources->InitRasterizerState(resources->_rasterizerState);
		resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
		resources->InitPixelShader(resources->_sunFlareShaderPS_VR);

		// Both eyes' current image
		context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width    = W;
		viewport.Height   = H;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// A full-screen quad per eye
		resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
			0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
		UINT stride = sizeof(MainVertex), offset = 0;
		resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_mainInputLayout);
		resources->InitVertexShader(resources->_mainVertexShaderVR);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		context->OMSetRenderTargets(1, resources->_renderTargetViewPost.GetAddressOf(), NULL);
		// t3: the volumetric clouds, which dim the flare (null: no clouds)
		ID3D11ShaderResourceView* srvs[4] = {
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_depthBufSRV.Get(),
			resources->_backgroundBufferSRV.Get(),
			s_cloudsFrameResult
		};
		context->PSSetShaderResources(0, 4, srvs);
		context->DrawInstanced(6, 2, 0, 0);

		// The clouds' texture is a render target again next frame
		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->PSSetShaderResources(3, 1, &nullSRV);

		if (g_bDumpSSAOBuffers)
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatPng, L"C:\Temp\_sunFlare.png");

		context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);
		resources->InitInputLayout(resources->_inputLayout);
		this->_deviceResources->EndAnnotatedEvent();
		return;
	}

	// g_ShadertoyBuffer.FOVscale must be set! We'll need it for this shader
	if (g_bEnableVR) {
		float u, v;
		if (bDirectSBS)
			g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth / 2.0f;

		// This is a first step towards having multiple flares; but more work is needed
		// because flares are blocked depending on stuff that lies in front of them, so
		// we can't render all flares on the same go. It has to be done one by one, eye
		// by eye. So, at this point, even though we have an array of flares, it's all
		// hard-coded to only render flare 0 in the shaders.
		// Project all flares to post-proc coords in the hyperspace vertex buffer:
		for (int i = 0; i < g_ShadertoyBuffer.SunFlareCount; i++) {
			Centroid.x = g_ShadertoyBuffer.SunCoords[i].x;
			Centroid.y = g_ShadertoyBuffer.SunCoords[i].y;
			Centroid.z = g_ShadertoyBuffer.SunCoords[i].z;
			// To keep TagXwaLights() working in non-VR space even when VR is enabled,
			// the centroid is always stored in the nonVR coord sys. For VR, we need to 
			// flip the Y coord:
			if (g_bEnableVR) Centroid.y = -Centroid.y;
			/*
			ProjectCentroidToPostProc(Centroid, &u, &v);
			*/
			
			// The Sun Centroid is in in-game coords, convert to the range [-1..1]:
			u = (g_SunCentroids2D[i].x / g_fCurInGameWidth - 0.5f) * 2.0f;
			v = (g_SunCentroids2D[i].y / g_fCurInGameHeight - 0.5f) * 2.0f;
			if (bDirectSBS) {
				v *= g_fCurScreenHeight / (g_fCurScreenWidth / 2.0f);
			}
			else {
				// SteamVR mode
				if (g_steamVRWidth < g_steamVRHeight)
					v *= (float)g_steamVRHeight / (float)g_steamVRWidth;
				else
					u *= (float)g_steamVRWidth / (float)g_steamVRHeight;
			}

			// Overwrite the centroid with the new 2D coordinates for the left/right images.
			// In VR mode, these UVs are *the same* for both eyes because they are defined
			// with respect to distant the hyperspace VB. This is *not* a bug.
			g_ShadertoyBuffer.SunCoords[i].x = u;
			g_ShadertoyBuffer.SunCoords[i].y = v;

			// Also project the centroid to 2D directly -- we'll need that during the compose pass
			// to mask the flare. In VR mode, projectToInGameCoordsMetric produces post-proc
			// coords, not in-game coords
			QL[i] = projectToInGameOrPostProcCoordsMetric(Centroid, g_viewMatrix, g_FullProjMatrixLeft);
			QR[i] = projectToInGameOrPostProcCoordsMetric(Centroid, g_viewMatrix, g_FullProjMatrixRight);
			//log_debug("[DBG] QL: %0.3f, %0.3f", QL[i].x, QL[i].y);
		}
	}
	// We need this to ensure backface culling is disabled
	resources->InitRasterizerState(resources->_rasterizerState);
	// Set the shadertoy constant buffer:
	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
	resources->InitPixelShader(g_bUseSteamVR ? resources->_sunFlareShaderPS_VR : resources->_sunFlareShaderPS);

	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

#ifdef GENMIPMAPS_DEBUG
	// DEBUG
	// An easy way to check if the mip maps are being generated is by calling GenerateMipMaps here and then sampling
	// a higher level in the sun flare shader.
	context->GenerateMips(resources->_offscreenAsInputShaderResourceView);
#endif

	// Render the Sun Flare
	// output: _offscreenBufferPost, _offscreenBufferPostR
	// The non-VR case produces a fully-finished image.
	// The VR case produces only the flare on these buffers. The flare must be composed on top of the image in a further step
	// The VR flare is rendered on a distant VB buffer. The uv coords in this buffer are the same regardless of the
	// view because their frame of reference is the same VB buffer
	{
		// Set the new viewport (a full quad covering the full screen)
		viewport.Width  = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bEnableVR) {
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio      =  g_fAspectRatio;
		g_VSCBuffer.z_override        = -1.0f;
		g_VSCBuffer.sz_override       = -1.0f;
		g_VSCBuffer.mult_z_override   = -1.0f;
		g_VSCBuffer.apply_uv_comp     =  false;
		g_VSCBuffer.bPreventTransform =  0.0f;
		g_VSCBuffer.bFullTransform    =  0.0f;
		if (g_bEnableVR)
		{
			g_VSCBuffer.viewportScale[0] = 1.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = 1.0f / resources->_displayHeight;
		}
		else
		{
			g_VSCBuffer.viewportScale[0] =  2.0f / resources->_displayWidth;
			g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;
		}

		// Since the HUD is all rendered on a flat surface, we lose the vrparams that make the 3D object
		// and text float
		g_VSCBuffer.z_override = 65535.0f;
		g_VSCBuffer.scale_override = 1.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		if (g_bEnableVR)
			resources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
		else
			resources->InitVertexShader(resources->_vertexShader);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs. t3, flat mode: the volumetric clouds, which dim the flare (null: no clouds)
		ID3D11ShaderResourceView *srvs[4] = {
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_depthBufSRV.Get(),
			resources->_backgroundBufferSRV.Get(),
			g_bEnableVR ? nullptr : s_cloudsFrameResult
		};
		context->PSSetShaderResources(0, 4, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		// Render the right image
		if (g_bEnableVR && !g_bUseSteamVR)
		{
			// VIEWPORT-RIGHT
			viewport.Width = (float)resources->_backbufferWidth / 2.0f;
			viewport.TopLeftX = (float)viewport.Width;
			viewport.Height = (float)resources->_backbufferHeight;
			viewport.TopLeftY = 0.0f;
			viewport.MinDepth = D3D11_MIN_DEPTH;
			viewport.MaxDepth = D3D11_MAX_DEPTH;
			resources->InitViewport(&viewport);
			// Set the right projection matrix
			g_VSMatrixCB.projEye[0] = g_FullProjMatrixRight;
			resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

			// DirectSBS case
			context->OMSetRenderTargets(1, resources->_renderTargetViewPost.GetAddressOf(), NULL);
			// Set the SRVs:
			ID3D11ShaderResourceView *srvs[2] = {
				resources->_offscreenAsInputShaderResourceView.Get(),
				resources->_depthBufSRV.Get(),
			};
			context->PSSetShaderResources(0, 2, srvs);
			context->Draw(6, 0);
		}
	}
	
	{
		// The clouds' texture is a render target again next frame
		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->PSSetShaderResources(3, 1, &nullSRV);
	}

	if (g_bDumpSSAOBuffers) {
		DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatPng, L"C:\\Temp\\_sunFlare.png");
		if (g_bUseSteamVR)
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPostR, GUID_ContainerFormatPng, L"C:\\Temp\\_sunFlareR.png");
	}

	// Post-process: compose the flare on top of the offscreen buffers
	if (g_bEnableVR)
	{
		// Reset the viewport for non-VR mode:
		viewport.TopLeftX	= 0.0f;
		viewport.TopLeftY	= 0.0f;
		viewport.Width		= g_fCurScreenWidth;
		viewport.Height		= g_fCurScreenHeight;
		viewport.MaxDepth	= D3D11_MAX_DEPTH;
		viewport.MinDepth	= D3D11_MIN_DEPTH;
		resources->InitViewport(&viewport);

		// Reset the vertex shader to regular 2D post-process
		// Set the Vertex Shader Constant buffers
		resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
			0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

		// Set/Create the VertexBuffer and set the topology, etc
		UINT stride = sizeof(MainVertex), offset = 0;
		resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_mainInputLayout);
		resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

		// Reset the UV limits for this shader
		GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
		g_ShadertoyBuffer.x0 = x0;
		g_ShadertoyBuffer.y0 = y0;
		g_ShadertoyBuffer.x1 = x1;
		g_ShadertoyBuffer.y1 = y1;
		g_ShadertoyBuffer.VRmode = bDirectSBS;
		g_ShadertoyBuffer.iResolution[0] = g_fCurScreenWidth;
		g_ShadertoyBuffer.iResolution[1] = g_fCurScreenHeight;
		// Project the centroid to the left/right eyes
		for (int i = 0; i < g_ShadertoyBuffer.SunFlareCount; i++) {
			//QL = projectToInGameCoords(Centroid, g_viewMatrix, g_FullProjMatrixLeft);
			g_ShadertoyBuffer.SunCoords[i].x = QL[i].x;
			g_ShadertoyBuffer.SunCoords[i].y = QL[i].y;
		}
		resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
		resources->InitPixelShader(g_bUseSteamVR ? resources->_sunFlareComposeShaderPS_VR : resources->_sunFlareComposeShaderPS);

		// The output from the previous effect will be in offscreenBufferPost, so let's resolve it
		// to _shaderToyBuf to re-use in the next step:
		context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
		if (g_bUseSteamVR) {
			context->ResolveSubresource(
				resources->_shadertoyBuf, D3D11CalcSubresource(0, 1, 1),
				resources->_offscreenBufferPost, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
		}
		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs:
		ID3D11ShaderResourceView *srvs[3] = {
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_shadertoySRV.Get(),
			resources->_depthBufSRV.Get(),
		};
		context->PSSetShaderResources(0, 3, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);

		// Post-process the right image
		if (g_bUseSteamVR) {
			//QR = projectToInGameCoords(Centroid, g_viewMatrix, g_FullProjMatrixRight);
			for (int i = 0; i < g_ShadertoyBuffer.SunFlareCount; i++) {
				g_ShadertoyBuffer.SunCoords[i].x = QR[i].x;
				g_ShadertoyBuffer.SunCoords[i].y = QR[i].y;
			}
			resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);
			ID3D11RenderTargetView *rtvs[1] = {
				resources->_renderTargetViewPostR.Get(),
			};
			context->OMSetRenderTargets(1, rtvs, NULL);
			// Set the SRVs:
			ID3D11ShaderResourceView *srvs[3] = {
				resources->_offscreenAsInputShaderResourceViewR.Get(),
				resources->_shadertoySRV_R.Get(),
				resources->_depthBufSRV_R.Get(),
			};
			context->PSSetShaderResources(0, 3, srvs);
			context->Draw(6, 0);
		}
	}

	// Copy the result (_offscreenBufferPost) to the _offscreenBuffer so that it gets displayed
	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout); // Not sure this is really needed

	this->_deviceResources->EndAnnotatedEvent();
}

// ****************************************************************************
// This section is the CPU version of the raytracing traversal code in
// RTCommon.h
// ****************************************************************************

#define MAX_RT_STACK 32
// TLAS leaves use the following fields for a different purpose:
#define BLASMatrixSlot rootIdx
#define BLASId rootIdx
#define BLASBaseNodeOffset numChildren

extern std::vector<Matrix4> g_TLASMatrices;

float3 cross(const float3& A, const float3& B)
{
	// A.x A.y A.z
	// B.x B.y B.z
	return float3(A.y * B.z - A.z * B.y,
                  A.z * B.x - A.x * B.z,
                  A.x * B.y - A.y * B.x);
}

float dot(const float3& A, const float3& B)
{
	return A.x * B.x + A.y * B.y + A.z * B.z;
}

// --------------------------------------------
// The vertices of the triangle are A, B and C
// --------------------------------------------
Intersection RayTriangleIntersection(Ray ray, float3 A, float3 B, float3 C)
{
	Intersection inters;
	inters.TriID = -1;

	float3 P, T, Q;
	float3 E1 = B - A;
	float3 E2 = C - A;
	P = cross(ray.dir, E2);
	float det = 1.0f / dot(E1, P);
	T = ray.origin - A;
	inters.U = dot(T, P) * det;
	Q = cross(T, E1);
	inters.V = dot(ray.dir, Q) * det;
	inters.T = dot(E2, Q) * det;

	return inters;
}

// ------------------------------------------
// Ray-Triangle intersection test
// ------------------------------------------
bool RayTriangleTest(const Intersection& inters)
{
	return (
            (inters.U >= 0.0f) &&
            (inters.V >= 0.0f) &&
            (inters.U + inters.V <= 1.0f) &&
            (inters.T > 0.0f)
           );
}

/// <summary>
/// Given a triangle defined by vertices v0, v1, v2, and a point P inside this
/// triangle. This code will compute the barycentric coordinates (u, v) for P.
/// (u, v, 1 - (u + v)) can then be used to interpolate other attributes at point P,
/// such as texture coordinates.
/// This code is also part of Direct3DDevice::rayTriangleIntersect()
/// </summary>
void ComputeBaryCoords(float3 v0, float3 v1, float3 v2, float3 P,
	float& u, float& v)
{
	float3 v0v1 = v1 - v0;
	float3 v0v2 = v2 - v0;

	// Compute u-v again to make them consistent with tex coords
	float3 N = cross(v0v1, v0v2);
	float3 C;
	// edge 1
	float3 edge1 = v2 - v1;
	float3 vp1 = P - v1;
	C = cross(edge1, vp1);
	u = dot(N, C);

	// edge 2
	float3 edge2 = v0 - v2;
	float3 vp2 = P - v2;
	C = cross(edge2, vp2);
	v = dot(N, C);

	float denom = dot(N, N);
	u /= denom;
	v /= denom;
}


// ------------------------------------------
// Checks if the ray hits the node's AABB
// ------------------------------------------
// Returns: T[0] the min distance to the box
//          T[1] the max distance to the box
// if T[1] >= T[0], then there's an intersection.
// See also: https://tavianator.com/2011/ray_box.html
float2 _BVHIntersectBox(float3 box_min, float3 box_max, const float3& start, const float3& inv_dir)
{
	const float3 diff_max = (box_max.xyz() - start) * inv_dir;
	const float3 diff_min = (box_min.xyz() - start) * inv_dir;
	float2 T;

	T[0] = min(diff_min.x, diff_max.x);
	T[1] = max(diff_min.x, diff_max.x);

	T[0] = max(T[0], min(diff_min.y, diff_max.y));
	T[1] = min(T[1], max(diff_min.y, diff_max.y));

	T[0] = max(T[0], min(diff_min.z, diff_max.z));
	T[1] = min(T[1], max(diff_min.z, diff_max.z));

	return T;
}

float2 BVHIntersectBox(const BVHNode* BVH, const float3 start, const float3 inv_dir, const int node)
{
	const float3 box_min(BVH[node].min);
	const float3 box_max(BVH[node].max);
	return _BVHIntersectBox(box_min, box_max, start, inv_dir);
}

float3 ClosestPointOnBox(const BVHNode* BVH, const float3& origin, const int node)
{
	const float3 box_min(BVH[node].min);
	const float3 box_max(BVH[node].max);

	// Clamp origin to the box, that's the closest point:
	float3 P = origin;
	if (P.x < box_min.x) P.x = box_min.x;
	if (P.y < box_min.y) P.y = box_min.y;
	if (P.z < box_min.z) P.z = box_min.z;

	if (P.x > box_max.x) P.x = box_max.x;
	if (P.y > box_max.y) P.y = box_max.y;
	if (P.z > box_max.z) P.z = box_max.z;

	return P;
}

inline float length(float3 P)
{
	return sqrt(P.x * P.x + P.y * P.y + P.z * P.z);
}

// Ray traversal, Embedded Geometry version
Intersection _TraceRaySimpleHit(BVHNode* g_BVH, Ray ray, int Offset)
{
	int stack[MAX_RT_STACK];
	int stack_top  = 0;
	int curnode    = -1;
	float3 inv_dir = 1.0f / ray.dir;
	Intersection best_inters;

	// Read the padding from the first BVHNode. It will contain the location of the root
	int root = g_BVH[Offset].rootIdx + Offset;

	stack[stack_top++] = root; // Push the root on the stack
	while (stack_top > 0) {
		// Pop a node from the stack
		curnode = stack[--stack_top];
		BVHNode node = g_BVH[curnode];
		const int TriID = node.ref;

		if (TriID == -1) {
			// This node is a box. Do the ray-box intersection test
			float2 T = BVHIntersectBox(g_BVH, ray.origin, inv_dir, curnode);

			// T[1] >= T[0] is the standard test, but lines are infinite, so it will also intersect
			// boxes behind the ray. To skip those boxes, we need to add T[1] >= 0, to make sure
			// the box is in front of the ray (for rays originating inside a box, we'll have T[0] < 0,
			// so we can't use that test).
			if (T[1] >= 0 && T[1] >= T[0])
			{
				// Ray intersects the box
				// Inner node: push the children of this node on the stack
				if (stack_top + 4 < MAX_RT_STACK) {
					// Push the valid children of this node into the stack
					for (int i = 0; i < 4; i++) {
						int child = node.children[i];
						if (child == -1) break;
						stack[stack_top++] = child + Offset;
					}
				}
			}
		}
		else
		{
			// This node is a triangle. Do the ray-triangle intersection test.
			float3 A = float3(node.min);
			float3 B = float3(node.max);
			const float* fchildren = (float*)node.children;
			const float3 C = float3(
				fchildren[0],
				fchildren[1],
				fchildren[2]);

			Intersection inters = RayTriangleIntersection(ray, A, B, C);
			if (RayTriangleTest(inters) && inters.T < best_inters.T)
			{
				inters.TriID = TriID;
				// Compute the barycentric coords for the intersection:
				float3 P = ray.origin + inters.T * ray.dir;
				ComputeBaryCoords(A, B, C, P, inters.U, inters.V);

				best_inters = inters;
				// return best_inters; // Don't terminate early, keep searching the tree until we find the best intersection
			}
		}
	}

	return best_inters;
}

// Similar to _TraceRaySimpleHit, but finds the closest point on the BVH, from the given.
Intersection ClosestHit(BVHNode* g_BVH, float3 origin, int Offset, float3& P_out,
	ac_uv_coords* coords, int contIdx)
{
	int stack[MAX_RT_STACK];
	int stack_top = 0;
	int curnode = -1;
	Intersection best_inters;

	// Read the padding from the first BVHNode. It will contain the location of the root
	int root = g_BVH[Offset].rootIdx + Offset;

	stack[stack_top++] = root; // Push the root on the stack
	while (stack_top > 0) {
		// Pop a node from the stack
		curnode = stack[--stack_top];
		BVHNode node = g_BVH[curnode];
		const int TriID = node.ref;

		if (TriID == -1)
		{
			// This node is a box. Find the closest point on the box
			float3 P = ClosestPointOnBox(g_BVH, origin, curnode);

			// If origin is inside the box, then P == origin, otherwise, P will be on the
			// surface of the box and it will be the closest point to origin.
			float dist = length(P - origin);

			// The sphere around origin intersects this box, let's recurse:
			if (dist < GLOVE_NEAR_THRESHOLD_OPTSCALE)
			{
				// Ray intersects the box
				// Inner node: push the children of this node on the stack
				if (stack_top + 4 < MAX_RT_STACK) {
					// Push the valid children of this node into the stack
					for (int i = 0; i < 4; i++) {
						int child = node.children[i];
						if (child == -1) break;
						stack[stack_top++] = child + Offset;
					}
				}
			}
		}
		else
		{
			// This node is a triangle. Find the closest point on the triangle
			float3 A = float3(node.min);
			float3 B = float3(node.max);
			const float* fchildren = (float*)node.children;
			const float3 C = float3(fchildren[0], fchildren[1], fchildren[2]);

			Vector3* O  = (Vector3*)&origin;
			Vector3* v0 = (Vector3*)&A;
			Vector3* v1 = (Vector3*)&B;
			Vector3* v2 = (Vector3*)&C;
			Vector3 P;
			float u, v;
			float dist = ClosestPointOnTriangle(*O, *v0, *v1, *v2, P, u, v, 0.001f);
			if (dist < best_inters.T)
			{
				bool match = true;
				if (coords != nullptr)
				{
					match = false;

					const float w = 1.0f - u - v;
					const int index0 = TriID * 3;

					const int t0Idx = g_vrGlovesMeshes[contIdx].texIndices[index0 + 0];
					const int t1Idx = g_vrGlovesMeshes[contIdx].texIndices[index0 + 1];
					const int t2Idx = g_vrGlovesMeshes[contIdx].texIndices[index0 + 2];

					const XwaTextureVertex bestUV0 = g_vrGlovesMeshes[contIdx].texCoords[t0Idx];
					const XwaTextureVertex bestUV1 = g_vrGlovesMeshes[contIdx].texCoords[t1Idx];
					const XwaTextureVertex bestUV2 = g_vrGlovesMeshes[contIdx].texCoords[t2Idx];

					const float texU = u * bestUV0.u + v * bestUV1.u + w * bestUV2.u;
					const float texV = u * bestUV0.v + v * bestUV1.v + w * bestUV2.v;

					for (int i = 0; i < coords->numCoords; i++)
					{
						if (coords->area[i].x0 <= texU && texU <= coords->area[i].x1 &&
							coords->area[i].y0 <= texV && texV <= coords->area[i].y1)
						{
							match = true;
							break;
						}
					}
				}

				if (match) // dist is already better than best_inters.T
				{
					best_inters.TriID = TriID;
					best_inters.T = dist;
					best_inters.U = u;
					best_inters.V = v;
					P_out = { P.x, P.y, P.z };
					// Don't terminate early, keep searching the tree until we find the best intersection
				}
			}
		}
	}

	return best_inters;
}

// This is a copy of the code in RTCommon.h, translated so that it runs in C/C++
Intersection _TLASTraceRaySimpleHit(Ray ray)
{
	int stack[MAX_RT_STACK];
	int stack_top = 0;
	int curnode = -1;
	float3 inv_dir = 1.0f / ray.dir;
	Intersection blank_inters;

	// Read the index of the root node
	BVHNode* g_TLAS = g_ACTLASTree->nodes;
	int root = g_TLAS[0].rootIdx;

	stack[stack_top++] = root; // Push the root on the stack
	while (stack_top > 0)
	{
		// Pop a node from the stack
		curnode = stack[--stack_top];
		const BVHNode node = g_TLAS[curnode];
		const int ID = node.ref;

		if (ID == -1)
		{
			// This is an inner node. Do the ray-box intersection test
			float2 T = BVHIntersectBox(g_TLAS, ray.origin, inv_dir, curnode);

			// T[1] >= T[0] is the standard test, but lines are infinite, so it will also intersect
			// boxes behind the ray. To skip those boxes, we need to add T[1] >= 0, to make sure
			// the box is in front of the ray (for rays originating inside a box, we'll have T[0] < 0,
			// so we can't use that test).
			if (T[1] >= 0 && T[1] >= T[0])
			{
				// Ray intersects the box
				// Inner node: push the children of this node on the stack
				if (stack_top + 4 < MAX_RT_STACK) {
					// Push the valid children of this node into the stack
					for (int i = 0; i < 4; i++) {
						int child = node.children[i];
						if (child == -1) break;
						stack[stack_top++] = child;
					}
				}
			}
		}
		else
		{
			// This node is a TLAS leaf. Here we need to do two things:
			// Intersect the ray with the AABB.
			// Intersect the ray with the OBB.
			// If both tests pass, then:
			// - Fetch the offset for the corresponding BLAS.
			// - Continue tracing with the proper BLAS (adding the BLAS offset to all the nodes)

			// Intersect the ray with the TLAS leaf's AABB:
			float2 T = BVHIntersectBox(g_TLAS, ray.origin, inv_dir, curnode);
			if (T[1] >= 0 && T[1] >= T[0])
			{
				// Ray intersects the box, fetch the BLAS entry and continue the search from there
				int BLASOffset = g_TLAS[curnode].BLASBaseNodeOffset;
				int blasID     = g_TLAS[curnode].BLASId;
				auto it        = g_BLASMap.find(blasID);
				if (it != g_BLASMap.end())
				{
					BLASData blasData = it->second;
					LBVH* bvh = (LBVH* )BLASGetBVH(blasData);
					if (bvh != nullptr)
					{
						// The Active Cockpit TLAS is in OPT coords and the input
						// ray is already in OPT coords: no need to use the WorldView matrices
						//Matrix4 Matrix = g_TLASMatrices[matrixSlot];

						/*
						float* fchildren = (float*)g_TLAS[curnode].children;
						float3 obb_min = float3(
							g_TLAS[curnode].min[3],
							g_TLAS[curnode].max[3],
							fchildren[3]);
						float3 obb_max = float3(
							fchildren[0],
							fchildren[1],
							fchildren[2]);
						*/
						// Transform the ray into the same coord sys as the OBB
						//Ray new_ray;
						//Vector4 temp(ray.origin.x, ray.origin.y, ray.origin.z, 1.0f);
						//temp = Matrix * temp;
						//new_ray.origin = float3(temp);

						//temp = Vector4(ray.dir.x, ray.dir.y, ray.dir.z, 0.0f);
						//temp = Matrix * temp;
						//new_ray.dir = float3(temp);

						// Before traversing the BLAS, check if the ray intersects the OBB
						//const float3 new_ray_inv_dir = { 1.0f / new_ray.dir.x, 1.0f / new_ray.dir.y, 1.0f / new_ray.dir.z };
						//float2 T2 = _BVHIntersectBox(obb_min, obb_max, new_ray.origin, new_ray_inv_dir);
						//const float3 new_ray_inv_dir = 1.0f / ray.dir;
						//float2 T2 = _BVHIntersectBox(obb_min, obb_max, ray.origin, new_ray_inv_dir);
						// The ray intersects the OBB, check the BLAS for triangle intersections
						//if (T2[1] >= 0 && T2[1] >= T2[0])
						{
							//Intersection inters = _TraceRaySimpleHit(resources, new_ray, BLASOffset);
							//log_debug("[DBG] [AC] Traversing BLAS");
							Intersection inters = _TraceRaySimpleHit(bvh->nodes, ray, 0);
							if (inters.TriID != -1)
								return inters;
						}
					}
				}
			}

		}
	}

	return blank_inters;
}

// Trace a ray and return as soon as we hit geometry.
// metric system: Y+ is up, Z+ is forward
// OPT system: Y- forward?, Z+ is up?
Intersection TLASTraceRaySimpleHit(Ray ray)
{
	float3 pos3D = ray.origin;
	// ray.origin is in the pos3D frame (Metric, Y+ is up, Z+ is forward)
	// we need to revert it into OPT coords, but the TLAS and the ray are
	// in the same coord sys. There's no need to transform anything
	pos3D.y = -pos3D.y;
	pos3D *= 40.96f;

	// pos3D and dir are now in WorldView coords. We can cast the ray
	ray.origin = pos3D;
	// Ray needs to have its direction inverted. Also Y is flipped for the same reason
	// pos3D.y is flipped (Y+ is up)
	ray.max_dist *= 40.96f;
	return _TLASTraceRaySimpleHit(ray);
}

extern std::vector<TLASLeafItem> g_ACtlasLeaves;
// ****************************************************************************

// P is in the internal metric system:
// X+: Right
// Y+: Up
// Z+: Towards the camera
Vector4 MetricToOPTCoords(Vector4 P)
{
	Vector4 Q;

	float cockpitOriginX = *g_POV_X;
	float cockpitOriginY = *g_POV_Y;
	float cockpitOriginZ = *g_POV_Z;

	// Convert to OPT scale
	P.x *= METERS_TO_OPT;
	P.y *= METERS_TO_OPT;
	P.z *= METERS_TO_OPT;

	// Swap Z-Y axes to match XWA's coord sys and move the origin to this cockpit's POV:
	Q.x = P.w * cockpitOriginX + P.x;
	Q.y = P.w * cockpitOriginY - P.z; // Y- is forwards in the XWA coord sys
	Q.z = P.w * cockpitOriginZ + P.y;
	Q.w = P.w;

	return Q;
}

// P is in the SteamVR metric system:
// X+: Right
// Y+: Up
// Z-: Forwards
Vector4 SteamVRToOPTCoords(Vector4 P)
{
	Vector4 Q;

	float cockpitOriginX = *g_POV_X;
	float cockpitOriginY = *g_POV_Y;
	float cockpitOriginZ = *g_POV_Z;

	float dispX = P.w * (cockpitOriginX + (g_pSharedDataCockpitLook->POVOffsetX * g_pSharedDataCockpitLook->povFactor));
	float dispY = P.w * (cockpitOriginY - (g_pSharedDataCockpitLook->POVOffsetZ * g_pSharedDataCockpitLook->povFactor));
	float dispZ = P.w * (cockpitOriginZ + (g_pSharedDataCockpitLook->POVOffsetY * g_pSharedDataCockpitLook->povFactor));

	// Swap Z-Y axes to match XWA's coord sys and move the origin to this cockpit's POV:
	Q.x = (P.x * METERS_TO_OPT) + dispX;
	Q.y = (P.z * METERS_TO_OPT) + dispY; // Y- is forwards in XWA and Z- is forwards in SteamVR, so we're even
	Q.z = (P.y * METERS_TO_OPT) + dispZ;
	Q.w = P.w;

	return Q;
}

// P is in the XWA coord system:
// X+: Right
// Y-: Forwards
// Z+: Up
Vector4 OPTCoordsToSteamVR(Vector4 P)
{
	Vector4 Q;

	float cockpitOriginX = *g_POV_X;
	float cockpitOriginY = *g_POV_Y;
	float cockpitOriginZ = *g_POV_Z;

	float dispX = P.w * (cockpitOriginX + (g_pSharedDataCockpitLook->POVOffsetX * g_pSharedDataCockpitLook->povFactor));
	float dispY = P.w * (cockpitOriginY - (g_pSharedDataCockpitLook->POVOffsetZ * g_pSharedDataCockpitLook->povFactor));
	float dispZ = P.w * (cockpitOriginZ + (g_pSharedDataCockpitLook->POVOffsetY * g_pSharedDataCockpitLook->povFactor));

	// Swap Z-Y axes to match XWA's coord sys and move the origin to this cockpit's POV:
	P.x = (Q.x - dispX) * OPT_TO_METERS;
	P.y = (Q.z - dispY) * OPT_TO_METERS; // Y- is forwards in XWA and Z- is forwards in SteamVR, so we're even
	P.z = (Q.y - dispZ) * OPT_TO_METERS;
	Q.w = P.w;

	return Q;
}

/// <summary>
/// Converts the controller SteamVR position to Viewspace OPT coords.
/// </summary>
void VRControllerToOPTCoords(Vector4 contOrigin[2], Vector4 contDir[2])
{
	for (int i = 0; i < 2; i++)
	{
		if (g_bUseSteamVR)
		{
			contOrigin[i] = SteamVRToOPTCoords(g_contOriginWorldSpace[i]);
			contDir[i]    = SteamVRToOPTCoords(g_contDirWorldSpace[i]);
		}
		else
		{
			contOrigin[i] = MetricToOPTCoords(g_contOriginWorldSpace[i]);
			contDir[i]    = MetricToOPTCoords(g_contDirWorldSpace[i]);
		}
	}
}

void OPTVertexToPostProcCoords(float* viewportScale, const Vector4& P, float *screenX, float *screenY)
{
	for (int i = 0; i < 4; i++)
		g_VSCBuffer.viewportScale[i] = viewportScale[i];
	float4 pos2D = TransformProjectionScreen(float3(P));

	// pos2D is now in in-game screen coords. We need to convert that to post-proc UV coords:
	UINT left   = (UINT)g_nonVRViewport.TopLeftX;
	UINT top    = (UINT)g_nonVRViewport.TopLeftY;
	UINT width  = (UINT)g_nonVRViewport.Width;
	UINT height = (UINT)g_nonVRViewport.Height;

	InGameToScreenCoords(left, top, width, height, pos2D.x, pos2D.y, screenX, screenY);
	*screenX /= g_fCurScreenWidth;
	*screenY /= g_fCurScreenHeight;
}

/*
 * pos2D = EyeProj * Headset * OPT_TO_METERS * WorldView * pos3D
 * According to my own notes, in SteamVR, the coordinate system is as follows:
 * +x is right
 * +y is up
 * -z is forward
 */
void PrimarySurface::OPTVertexToSteamVRPostProcCoords(Vector4 pos3D, Vector4 pos2D[2])
{
	const bool bGunnerTurret = (g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME) ?
		PlayerDataTable[*g_playerIndex].gunnerTurretActive : false;

	EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
	// TODO: When pos3D comes from the Gunner Turret, then W should be the identity matrix
	const Matrix4 W = Matrix4(renderer->_CockpitConstants.transformWorldView);
	const float pos3Dw = pos3D.w;
	const Matrix4 V = g_VSMatrixCB.fullViewMat;
	Vector4 P;

	if (!bGunnerTurret)
	{
		// Transform to WorldView coords:
		P = W * pos3D;
		P *= OPT_TO_METERS;

		pos3D.x = P.x;
		pos3D.y = P.z;
		pos3D.z = P.y;
		// At this point, output.pos3D is metric, X+ is right, Y+ is up and Z- is forward (away from the camera), because
		// that's the SteamVR coord sys

		// Apply the current SteamVR headset orientation:
		// I know this is weird, but we need to set w = 0 because the translation is already
		// applied to the World through the Cockpit Look Hook. So if we apply it here again,
		// the cursor will be translated twice. So, we set w = 0 and thus avoid the translation...
		pos3D.w = 0.0f;
		pos3D = V * pos3D;
		// ... but then we need to set w = 1 back here to enable the regular projection that is
		// effected below.
		pos3D.w = pos3Dw;
	}
	else
	{
		pos3D = OPT_TO_METERS * pos3D;
		pos3D.z = -pos3D.z;
		pos3D.w = pos3Dw;
	}

	for (int eye = 0; eye < 2; eye++)
	{
		// Project:
		pos2D[eye] = g_VSMatrixCB.projEye[eye] * pos3D;
		// DirectX divides by w internally after the PixelShader output is written. We don't
		// see that division in the shader; but we have to do it explicitly here because
		// that's what actually accomplishes the 3D -> 2D projection (it's like a weighed
		// division by Z)
		pos2D[eye] *= (1.0f / pos2D[eye].w);

		// P is now in the internal DirectX coord sys: xy in (-1..1)
		// So let's transform to the range 0..1 for post-proc coords:
		pos2D[eye].x = pos2D[eye].x * 0.5f + 0.5f;
		pos2D[eye].y = pos2D[eye].y * 0.5f + 0.5f;
		// Post-proc coords are 0 on the top and 1 at the bottom, so we need to invert the Y axis:
		pos2D[eye].y = 1.0f - pos2D[eye].y;
	}
}

/*
 * Input: offscreenBuffer (resolved here)
 * Output: offscreenBufferPost
 */
void PrimarySurface::RenderLaserPointer(D3D11_VIEWPORT *lastViewport,
	ID3D11PixelShader *lastPixelShader, XwaTextureData *lastTextureSelected,
	ID3D11Buffer *lastVertexBuffer, UINT *lastVertexBufStride, UINT *lastVertexBufOffset)
{
	EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
	if (!renderer->_bCockpitConstantsCaptured)
		return;

	this->_deviceResources->BeginAnnotatedEvent(L"RenderLaserPointer");

	// DEBUG: Display contOrigin and intersVR inside the cockpit. Looks nice, BTW
#ifdef DISABLED
	{
		std::string msg;
		Vector3 P;
		Vector4 Q;
		int contIdx = 0;
		int y = 50;

		// Both P and Q are in the viewspace system and they are not affected by inertia.
		Q = g_contOriginWorldSpace[contIdx];
		msg = "contOrigin[" + std::to_string(contIdx) + "]: " + std::to_string(Q.x) + ", " + std::to_string(Q.y) + ", " + std::to_string(Q.z);
		DisplayCenteredText((char *)msg.c_str(), FONT_LARGE_IDX, y, FONT_BLUE_COLOR);
		y += 25;

		P = g_LaserPointerIntersSteamVR[contIdx]; // Use this for the Gunner Turret
		msg = "intersVR[" + std::to_string(contIdx) + "]: " + std::to_string(P.x) + ", " + std::to_string(P.y) + ", " + std::to_string(P.z);
		DisplayCenteredText((char*)msg.c_str(), FONT_LARGE_IDX, y, FONT_BLUE_COLOR);
		y += 25;

		P = g_LaserPointer3DIntersection[contIdx]; // Use this for the Cockpit
		msg = "intersOPT[" + std::to_string(contIdx) + "]: " + std::to_string(P.x) + ", " + std::to_string(P.y) + ", " + std::to_string(P.z);
		DisplayCenteredText((char*)msg.c_str(), FONT_LARGE_IDX, y, FONT_BLUE_COLOR);
		y += 25;
	}
#endif

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float x0, y0, x1, y1;
	static float iTime = 0.0f;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	D3D11_VIEWPORT viewport{};
	// The viewport covers the *whole* screen, including areas that were not rendered during the forward pass
	// because this is a post-process effect

	const bool bGunnerTurret = (g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME) ?
		PlayerDataTable[*g_playerIndex].gunnerTurretActive : false;
	const bool bInHangar = *g_playerInHangar;

	context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
	if (g_bUseSteamVR)
		context->ResolveSubresource(
			resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
			resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);

	resources->InitPixelShader(g_bUseSteamVR ? resources->_laserPointerPS_VR :resources->_laserPointerPS);

	//g_LaserPointerBuffer.DirectSBSEye = -1;
	//if (g_bEnableVR && !g_bUseSteamVR)
	//	g_LaserPointerBuffer.DirectSBSEye = 1;

	// contOriginDisplay is in OPT coords, viewspace
	Vector4 contOriginDisplay[2], contDirDisplay[2];
	if (!bGunnerTurret && !bInHangar)
		VRControllerToOPTCoords(contOriginDisplay, contDirDisplay);
	else
		for (int i = 0; i < 2; i++)
		{
			// This is the same transform chain used in IntersectVRGeometry()
			Matrix4 swap({ 1,0,0,0,  0,0,1,0,  0,1,0,0,  0,0,0,1 });
			Matrix4 Sinv = Matrix4().scale(METERS_TO_OPT);
			Matrix4 toOPT = Sinv * swap;
			g_contOriginWorldSpace[i].w = 1.0f;
			contOriginDisplay[i] = toOPT * g_contOriginWorldSpace[i];
		}

	GetScreenLimitsInUVCoords(&x0, &y0, &x1, &y1);
	g_LaserPointerBuffer.x0 = x0;
	g_LaserPointerBuffer.y0 = y0;
	g_LaserPointerBuffer.x1 = x1;
	g_LaserPointerBuffer.y1 = y1;
	g_LaserPointerBuffer.iResolution[0] = g_fCurScreenWidth;
	g_LaserPointerBuffer.iResolution[1] = g_fCurScreenHeight;
	// Let's fix the aspect ratio of the laser pointer in non-VR mode:
	g_LaserPointerBuffer.lp_aspect_ratio[0] = g_bEnableVR ? 1.0f : g_MetricRecCBuffer.mr_screen_aspect_ratio;
	g_LaserPointerBuffer.lp_aspect_ratio[1] = 1.0f;
	g_LaserPointerBuffer.bDebugMode = 0;

	g_LaserPointerBuffer.bDisplayLine[0] = false;
	g_LaserPointerBuffer.bDisplayLine[1] = false;
	/*g_LaserPointerBuffer.bDisplayLine[0] = true;
	g_LaserPointerBuffer.bDisplayLine[1] = true;*/

	// TODO: Don't allow intersections with negative distances!
	Matrix4 W = XwaTransformToMatrix4(renderer->_CockpitWorldView);
	for (int contIdx = 0; contIdx < 2; contIdx++)
	{
		const bool gloveVisible = g_vrGlovesMeshes[contIdx].visible;
		if (!gloveVisible)
			g_LaserPointerBuffer.bDisplayLine[contIdx] = true;

		// Push button detection
		static bool bPrevPushButton = false;
		static int buttonState = 0;
		bool bPushButton    = (g_iBestIntersTexIdx[contIdx] != -1) && (g_fBestIntersectionDistance[contIdx] <= g_fPushButtonThreshold);
		bool bReleaseButton = (g_iBestIntersTexIdx[contIdx] == -1) || (g_fBestIntersectionDistance[contIdx] >  g_fReleaseButtonThreshold);
		bool bButtonTrigger = false;

		// Small FSM to better control button behavior. Makes it more difficult to trigger a button multiple times
		switch (buttonState)
		{
		case 0:
			if (!bPrevPushButton && bPushButton)
			{
				bButtonTrigger = true;
				buttonState = 1;
			}
			break;
		case 1:
			bButtonTrigger = false; // Only trigger the button action once
			// Only go back to "unpushed" if the distance is big enough:
			if (bReleaseButton)
				buttonState = 0;
			break;
		}

		// Detect triggers:
		//if (g_bACLastTriggerState[contIdx] && !g_bACTriggerState[contIdx]) // || bButtonTrigger) // Push-button behavior is flaky. Needs better algorithms.
		if (!g_bACLastTriggerState[contIdx] && g_bACTriggerState[contIdx])
			g_bACActionTriggered[contIdx] = true;

		// The trigger button was released. Erase the clickRegion for this controller.
		if (g_bACLastTriggerState[contIdx] && !g_bACTriggerState[contIdx])
			g_vrKeybState.clickRegions[contIdx] = { -1, -1, -1, -1 };

		g_bACLastTriggerState[contIdx] = g_bACTriggerState[contIdx];
		// Update the display
		//g_LaserPointerBuffer.TriggerState = g_bACTriggerState || (buttonState == 1);
		g_LaserPointerBuffer.TriggerState[contIdx] = g_bACTriggerState[contIdx]; // Push-button behavior is flaky. Needs better algorithms.
		bPrevPushButton = bPushButton;

		// Regular transform chain: OPT to in-game screen coords.
		/*contOriginDisplay = Vector4(0.0f, -1.0f, 0.5f, 1.0f);
		contOriginDisplay *= METERS_TO_OPT;
		contOriginDisplay.w = 1.0f;
		contOriginDisplay = W * contOriginDisplay;*/

		// contOriginDisplay is now in OPT coords. We can now use g_ACTLASTree to find the closest hit
		// OPT coord system:
		//    X+ --> right
		//    Y+ --> backwards
		//    Z+ --> up
		Ray ray;
		ray.origin   = float3(contOriginDisplay[contIdx]);
		ray.dir      = float3(contDirDisplay[contIdx]);
		ray.max_dist = RT_MAX_DIST * METERS_TO_OPT;

		Intersection inters;
		// The intersection was already found with an active element in EffectsRenderer:ApplyActiveCockpit()
		// There's no need to traverse the BVH again here
		if (g_iBestIntersTexIdx[contIdx] != -1)
		{
			inters.T     = g_fBestIntersectionDistance[contIdx];
			inters.TriID = g_iBestIntersTexIdx[contIdx];
			// Enable the following line and LASER_VR_DEBUG in LaserPointerCommon.h to display
			// the geometry behind the AC elements:
			//g_LaserPointerBuffer.bDebugMode = g_enable_ac_debug;
		}
		// I don't think we need these intersection markers when the gloves are visible
		else if (!g_vrGlovesMeshes[contIdx].visible)
		{
			//inters = TLASTraceRaySimpleHit(ray);
			// Find the ray-geometry intersection by iterating over all the BLASes
			for (const auto& leaf : g_ACtlasLeaves)
			{
				auto it = g_BLASMap.find(leaf.PrimID);
				if (it != g_BLASMap.end())
				{
					BLASData blasData = it->second;
					LBVH* bvh = (LBVH*)BLASGetBVH(blasData);
					if (bvh != nullptr)
					{
						Intersection tempInters = _TraceRaySimpleHit(bvh->nodes, ray, 0);
						if (tempInters.TriID != -1 && // There was an intersection
							tempInters.T > 0.0f &&    // It's not behind the ray's origin
							tempInters.T < inters.T)  // It's better than the best intersection so far
						{
							inters = tempInters;
						}
					}
				}
			}
		}

		if (!bGunnerTurret && !bInHangar)
			contOriginDisplay[contIdx] = W * contOriginDisplay[contIdx];
		// contOriginDisplay is now in Worldview coords
		g_LaserPointerBuffer.bContOrigin[contIdx] = (contOriginDisplay[contIdx].z > 0.01f); // Don't display the cursor if it's behind the camera

		float screenX, screenY;
		Vector4 pos2D[2];

		// Compute the correct radius of the projected cursor origin
		if (!g_bUseSteamVR)
		{
			OPTVertexToPostProcCoords(renderer->_CockpitConstants.viewportScale, contOriginDisplay[contIdx], &screenX, &screenY);
			g_LaserPointerBuffer.contOrigin[contIdx][0].x = screenX;
			g_LaserPointerBuffer.contOrigin[contIdx][0].y = screenY;
			g_LaserPointerBuffer.contOrigin[contIdx][0].z = contOriginDisplay[contIdx].z * OPT_TO_METERS;

			// Project a point 4mm to the right of contOriginDisplay to get the proper radius
			float sX1;
			Vector4 Q = contOriginDisplay[contIdx];
			Q.x += (0.004f * METERS_TO_OPT);
			OPTVertexToPostProcCoords(renderer->_CockpitConstants.viewportScale, Q, &sX1, &screenY);
			g_LaserPointerBuffer.cursor_radius[contIdx] = (sX1 - screenX);
		}
		else
		{
			// contOriginDisplay is now in ViewSpace coords (it was multiplied by W above).
			OPTVertexToSteamVRPostProcCoords(contOriginDisplay[contIdx], pos2D);
			// Left eye cursor
			g_LaserPointerBuffer.contOrigin[contIdx][0].x = pos2D[0].x;
			g_LaserPointerBuffer.contOrigin[contIdx][0].y = pos2D[0].y;
			g_LaserPointerBuffer.contOrigin[contIdx][0].z = contOriginDisplay[contIdx].z * OPT_TO_METERS;

			// Right eye cursor
			g_LaserPointerBuffer.contOrigin[contIdx][1].x = pos2D[1].x;
			g_LaserPointerBuffer.contOrigin[contIdx][1].y = pos2D[1].y;
			g_LaserPointerBuffer.contOrigin[contIdx][1].z = contOriginDisplay[contIdx].z * OPT_TO_METERS;

			// Project a point 3mm to the right of contOriginDisplay to get the proper radius
			float sX0 = pos2D[0].x;
			Vector4 Q = contOriginDisplay[contIdx];
			Q.x += (0.003f * METERS_TO_OPT);
			OPTVertexToSteamVRPostProcCoords(Q, pos2D);
			g_LaserPointerBuffer.cursor_radius[contIdx] = (pos2D[0].x - sX0);
		}

		g_fLaserIntersectionDistance[contIdx] = FLT_MAX;
		float3 P;
		if (inters.TriID != -1)
		{
			if (g_iBestIntersTexIdx[contIdx] != -1)
			{
				P = g_LaserPointer3DIntersection[contIdx];
			}
			else
			{
				P = ray.origin + inters.T * ray.dir;
			}

			g_LaserPointerBuffer.bIntersection[contIdx] = true;
			//g_LaserPointerBuffer.bIntersection[contIdx] = false;
			Vector3 O = { ray.origin.x, ray.origin.y, ray.origin.z };
			Vector3 D = { P.x, P.y, P.z };
			if (bGunnerTurret || bInHangar)
			{
				O.x = g_contOriginWorldSpace[contIdx].x;
				O.y = g_contOriginWorldSpace[contIdx].y;
				O.z = g_contOriginWorldSpace[contIdx].z;

				D.x = g_LaserPointerIntersSteamVR[contIdx].x;
				D.y = g_LaserPointerIntersSteamVR[contIdx].y;
				D.z = g_LaserPointerIntersSteamVR[contIdx].z;
			}
			g_fLaserIntersectionDistance[contIdx] = (D - O).length();
			if (bGunnerTurret || bInHangar)
				D *= OPT_TO_METERS;

			// DEBUG
#ifdef DISABLED
			{
				Vector4 pos2D[2];
				Vector4 P;

				P = W * Vector4(g_debug_v0.x, g_debug_v0.y, g_debug_v0.z, 1.0f);
				OPTVertexToSteamVRPostProcCoords(P, pos2D);
				g_LaserPointerBuffer.v0L = pos2D[0];
				g_LaserPointerBuffer.v0R = pos2D[1];

				P = W * Vector4(g_debug_v1.x, g_debug_v1.y, g_debug_v1.z, 1.0f);
				OPTVertexToSteamVRPostProcCoords(P, pos2D);
				g_LaserPointerBuffer.v1L = pos2D[0];
				g_LaserPointerBuffer.v1R = pos2D[1];

				P = W * Vector4(g_debug_v2.x, g_debug_v2.y, g_debug_v2.z, 1.0f);
				OPTVertexToSteamVRPostProcCoords(P, pos2D);
				g_LaserPointerBuffer.v2L = pos2D[0];
				g_LaserPointerBuffer.v2R = pos2D[1];
			}
#endif
		}
		else // When there's no intersection, just draw a line pointing in the direction of the ray
		{
			// ray.dir is already in OPT metric (i.e. its length is 40.96), so the following line is equivalent to:
			// 0.5f * METERS_TO_OPT * normalize(ray.dir)
			P = ray.origin + 0.5f * ray.dir;
			g_LaserPointerBuffer.bIntersection[contIdx] = false;
		}

		// If we're gripping either the throttle or the joystick, don't display the intersections -- looks weird
		if (g_contStates[contIdx].buttons[VRButtons::GRIP])
			g_LaserPointerBuffer.bIntersection[contIdx] = false;

		// Compute the projected size of the intersection point (P)
		{
			// P is in OPT coords, now we need to transform it to WorldView coords for the projection:
			// If the Gunner Turret is active, then P is in SteamVR coords, so we need to make some adjustments.
			Vector4 Q = Vector4(P.x, P.y, P.z, 1.0f);
			if (!bGunnerTurret && !bInHangar)
				Q = W * Q;

			// Don't display the intersection if it's behind the camera
			// This is not a mistake, Q is in OPT scale, but Z is depth. The multiplication by W
			// above does the axis swap for the regular cockpit, and for the Gunner Turret, we
			// make sure to do the swap in IntersectVRGeometry()
			if (Q.z > 0.01f)
			{
				if (!g_bUseSteamVR)
				{
					OPTVertexToPostProcCoords(renderer->_CockpitConstants.viewportScale, Q, &screenX, &screenY);
					if (contIdx == 0)
					{
						g_LaserPointerBuffer.intersection[contIdx][0][0] = screenX;
						g_LaserPointerBuffer.intersection[contIdx][0][1] = screenY;
						g_LaserPointerBuffer.intersection[contIdx][0][2] = Q.z * OPT_TO_METERS;
					}

					// Project a point 2.5mm to the right of Q to get the proper 3D radius
					float sX1;
					Q.x += (0.0025f * METERS_TO_OPT);
					OPTVertexToPostProcCoords(renderer->_CockpitConstants.viewportScale, Q, &sX1, &screenY);
					g_LaserPointerBuffer.inters_radius[contIdx] = (sX1 - screenX);
				}
				else
				{
					OPTVertexToSteamVRPostProcCoords(Q, pos2D);
					// Left eye
					g_LaserPointerBuffer.intersection[contIdx][0][0] = pos2D[0].x;
					g_LaserPointerBuffer.intersection[contIdx][0][1] = pos2D[0].y;
					g_LaserPointerBuffer.intersection[contIdx][0][2] = Q.z * OPT_TO_METERS;

					// Right eye
					g_LaserPointerBuffer.intersection[contIdx][1][0] = pos2D[1].x;
					g_LaserPointerBuffer.intersection[contIdx][1][1] = pos2D[1].y;
					g_LaserPointerBuffer.intersection[contIdx][1][2] = Q.z * OPT_TO_METERS;

					// Project a point 1.5mm to the right of Q to get the proper 3D radius
					float sX0 = pos2D[0].x;
					Q.x += (0.0015f * METERS_TO_OPT);
					OPTVertexToSteamVRPostProcCoords(Q, pos2D);
					g_LaserPointerBuffer.inters_radius[contIdx] = (pos2D[0].x - sX0);
				}
			}
		}

		// If there was an intersection, find the action and execute it.
		// (I don't think this code needs to be here; but I put it here with the rest of the render function)
		if (g_LaserPointerBuffer.bIntersection[contIdx] &&
			g_iBestIntersTexIdx[contIdx] > -1 &&
			g_iBestIntersTexIdx[contIdx] < g_iNumACElements)
		{
			ac_uv_coords *coords = &(g_ACElements[g_iBestIntersTexIdx[contIdx]].coords);
			// g_iBestIntersTexIdx and g_LaserPointerBuffer.uv are populated in EffectsRenderer.cpp:ApplyActiveCockpit()
			float u = g_LaserPointerBuffer.uv[contIdx][0];
			float v = g_LaserPointerBuffer.uv[contIdx][1];
			float u0 = u, v0 = v;

			// Fix negative UVs (yes, some OPTs may have negative UVs)
			while (u < 0.0f) u += 1.0f;
			while (v < 0.0f) v += 1.0f;
			// Fix UVs beyond 1
			while (u > 1.0f) u -= 1.0f;
			while (v > 1.0f) v -= 1.0f;

			for (int i = 0; i < coords->numCoords; i++)
			{
				if (coords->area[i].x0 <= u && u <= coords->area[i].x1 &&
					coords->area[i].y0 <= v && v <= coords->area[i].y1)
				{
					g_LaserPointerBuffer.bHoveringOnActiveElem[contIdx] = 1;
					if (g_bACActionTriggered[contIdx]) {
						/*
						short width  = g_ACElements[g_iBestIntersTexIdx[contIdx]].width;
						short height = g_ACElements[g_iBestIntersTexIdx[contIdx]].height;

						log_debug("[DBG} [AC] *************");
						log_debug("[DBG] [AC] g_iBestIntersTexIdx: %d", g_iBestIntersTexIdx);
						log_debug("[DBG] [AC] Texture name: %s", g_ACElements[g_iBestIntersTexIdx].name);
						log_debug("[DBG] [AC] numCoords: %d", g_ACElements[g_iBestIntersTexIdx].coords.numCoords);
						log_debug("[DBG] [AC] Running action: [%s]", coords->action_name[i]);
						log_debug("[DBG] [AC] uv coords: (%0.3f, %0.3f)-(%0.3f, %0.3f)",
							coords->area[i].x0, coords->area[i].y0,
							coords->area[i].x1, coords->area[i].y1);
						log_debug("[DBG] [AC] laser uv (raw): (%0.3f, %0.3f)", u0, v0);
						log_debug("[DBG] [AC] laser uv: (%0.3f, %0.3f)-(%d, %d)",
							u, v, (short)(width * u), (short)(height * v));
						*/

						// Run the action itself
						ACRunAction(coords->action[i], coords->area[i], g_iBestIntersTexIdx[contIdx], contIdx);
						//log_debug("[DBG} [AC] *************");
					}
					break;
				}
			}
		}
		g_bACActionTriggered[contIdx] = false;
	}

	// If the gloves are visible, then there's no need to render the ball-and-sticks pointers:
	// RenderVRDots() will take care of rendering the intersection markers
	if (g_vrGlovesMeshes[0].visible)
		return;
	// ******************************************************

	// Render the laser pointer and intersections
	// Temporarily disable ZWrite: we won't need it for post-proc
	D3D11_DEPTH_STENCIL_DESC desc;
	ComPtr<ID3D11DepthStencilState> depthState;
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	// Dump some debug info to see what's happening with the intersection
#ifdef DISABLED
	if (g_bDumpLaserPointerDebugInfo) {
		Vector3 pos3D = Vector3(g_LaserPointer3DIntersection.x, g_LaserPointer3DIntersection.y, g_LaserPointer3DIntersection.z);
		Vector3 p = projectMetric(pos3D, g_viewMatrix, g_FullProjMatrixLeft /*, NULL, NULL*/);
		bool bIntersection = g_LaserPointerBuffer.bIntersection;
		log_debug("[DBG] [AC] bIntersection: %d", bIntersection);
		if (bIntersection) {
			short width = g_iBestIntersTexIdx > -1 ? g_ACElements[g_iBestIntersTexIdx].width : 0;
			short height = g_iBestIntersTexIdx > -1 ? g_ACElements[g_iBestIntersTexIdx].height : 0;
			log_debug("[DBG] [AC] g_iBestIntersTexIdx: %d", g_iBestIntersTexIdx);
			if (g_iBestIntersTexIdx > -1)
				log_debug("[DBG] [AC] Texture: %s", g_ACElements[g_iBestIntersTexIdx].name);
			else
				log_debug("[DBG] [AC] NULL Texture name (-1 index)");
			log_debug("[DBG] [AC] intersection: (%0.3f, %0.3f, %0.3f) --> (%0.3f, %0.3f)",
				pos3D.x, pos3D.y, pos3D.z, p.x, p.y);
			log_debug("[DBG] [AC] laser uv: (%0.3f, %0.3f)-(%d, %d)",
				g_LaserPointerBuffer.uv[0], g_LaserPointerBuffer.uv[1],
				(short)(width * g_LaserPointerBuffer.uv[0]), (short)(height * g_LaserPointerBuffer.uv[1]));
		}
		//log_debug("[DBG] [AC] g_contOrigin: (%0.3f, %0.3f, %0.3f)", g_contOriginWorldSpace.x, g_contOriginWorldSpace.y, g_contOriginWorldSpace.z);
		//log_debug("[DBG] [AC] g_contDirection: (%0.3f, %0.3f, %0.3f)", g_contDirWorldSpace.x, g_contDirWorldSpace.y, g_contDirWorldSpace.z);
		log_debug("[DBG] [AC] Triangle, best t: %0.3f: ", g_fBestIntersectionDistance);
		//log_debug("[DBG] [AC] v0: (%0.3f, %0.3f)", g_LaserPointerBuffer.v0[0], g_LaserPointerBuffer.v0[1]);
		//log_debug("[DBG] [AC] v1: (%0.3f, %0.3f)", g_LaserPointerBuffer.v1[0], g_LaserPointerBuffer.v1[1]);
		//log_debug("[DBG] [AC] v2: (%0.3f, %0.3f)", g_LaserPointerBuffer.v2[0], g_LaserPointerBuffer.v2[1]);

		/*
		FILE *file = NULL;
		fopen_s(&file, "./test-tri-inters.obj", "wt");
		fprintf(file, "# Triangle\n");
		fprintf(file, "v %0.6f %0.6f %0.6f\n", g_debug_v0.x, g_debug_v0.y, g_debug_v0.z);
		fprintf(file, "v %0.6f %0.6f %0.6f\n", g_debug_v1.x, g_debug_v1.y, g_debug_v1.z);
		fprintf(file, "v %0.6f %0.6f %0.6f\n", g_debug_v2.x, g_debug_v2.y, g_debug_v2.z);
		fprintf(file, "\n# Origin\n");
		fprintf(file, "v %0.6f %0.6f %0.6f\n", g_contOriginViewSpace.x, g_contOriginViewSpace.y, g_contOriginViewSpace.z);
		fprintf(file, "\n# Intersection\n");
		fprintf(file, "v %0.6f %0.6f %0.6f\n", g_LaserPointer3DIntersection.x, g_LaserPointer3DIntersection.y, g_LaserPointer3DIntersection.z);
		fprintf(file, "\n# Triangle\n");
		fprintf(file, "f 1 2 3\n");
		fprintf(file, "# Line\n");
		fprintf(file, "f 4 5\n");
		fclose(file);
		log_debug("[DBG] [AC] test-tri-inters.obj dumped");
		*/

		//g_bDumpLaserPointerDebugInfo = false;
	}
#endif

	{
		// Set the new viewport (a full quad covering the full screen)
		viewport.Width  = g_fCurScreenWidth;
		viewport.Height = g_fCurScreenHeight;
		// VIEWPORT-LEFT
		if (g_bEnableVR) {
			if (g_bUseSteamVR)
				viewport.Width = (float)resources->_backbufferWidth;
			else
				viewport.Width = (float)resources->_backbufferWidth / 2.0f;
		}
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// Set the vertex buffer
		UINT stride = sizeof(MainVertex);
		UINT offset = 0;
		resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		resources->InitInputLayout(resources->_mainInputLayout);
		
		resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices
		resources->InitPSConstantBufferLaserPointer(resources->_laserPointerConstantBuffer.GetAddressOf(), &g_LaserPointerBuffer);
		resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);

		context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Set the RTV:
		ID3D11RenderTargetView *rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs:
		ID3D11ShaderResourceView* srvs[] = {
			resources->_offscreenAsInputShaderResourceView.Get(),
			resources->_depthBufSRV.Get()
		};
		context->PSSetShaderResources(0, 2, srvs);
		if (g_bUseSteamVR)
			context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
		else
			context->Draw(6, 0);
	}

	context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);

	// Restore previous rendertarget, etc
	resources->InitInputLayout(resources->_inputLayout);
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(),
		resources->_depthStencilViewL.Get());

	// Don't restore anything...
	// I wonder if this is causing the bug that makes the menu go black? Maybe I need to restore
	// the 2D vertex buffer here?
	//goto out;

	/*
	// Restore the original state: VertexBuffer, Shaders, Topology, Z-Buffer state, etc...
	resources->InitViewport(lastViewport);
	if (lastTextureSelected != NULL) {
		lastTextureSelected->_refCount++;
		context->PSSetShaderResources(0, 1, lastTextureSelected->_textureView.GetAddressOf());
		lastTextureSelected->_refCount--;
	}
	resources->InitInputLayout(resources->_inputLayout);
	if (g_bEnableVR)
		this->_deviceResources->InitVertexShader(resources->_sbsVertexShader); // if (g_bEnableVR)
	else
		this->_deviceResources->InitVertexShader(resources->_vertexShader);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitPixelShader(lastPixelShader);
	resources->InitRasterizerState(resources->_rasterizerState);
	if (lastVertexBuffer != NULL)
		resources->InitVertexBuffer(&lastVertexBuffer, lastVertexBufStride, lastVertexBufOffset);
	resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
	resources->InitPSConstantBuffer3D(resources->_PSConstantBuffer.GetAddressOf(), &g_PSCBuffer);
out:
*/

	this->_deviceResources->EndAnnotatedEvent();
}

/*
 * Compute the current view matrices from SteamVR or FreePIE and store them in
 * g_VSMatrixCB.viewMat, and g_VSMatrixCB.fullViewMat = rotMatrixFull.
 * This function also updates the laser pointer (this is mostly "TO-DO" at the moment)
 */
void UpdateViewMatrix()
{
	float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
	float x = 0.0f, y = 0.0f, z = 0.0f;
	static float home_yaw = 0.0f, home_pitch = 0.0f, home_roll = 0.0f;

	if (g_bUseSteamVR)
	{
		Matrix4 viewMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll, posMatrix;
		GetSteamVRPositionalData(&yaw, &pitch, &roll, &x, &y, &z, &viewMatrixFull);
		for (int i = 0; i < 2; i++)
		{
			if (g_ACJoyEmul.joyHandIdx == i)
				// If this controller is also a joystick emulator, then the trigger is only active when
				// the controller isn't gripping the stick.
				g_bACTriggerState[i] = (g_contStates[i].buttons[VRButtons::TRIGGER] && !g_contStates[i].buttons[VRButtons::GRIP]);
			else
				g_bACTriggerState[i] = g_contStates[i].buttons[VRButtons::TRIGGER];
		}

		yaw   *= RAD_TO_DEG * g_fYawMultiplier;
		pitch *= RAD_TO_DEG * g_fPitchMultiplier;
		roll  *= RAD_TO_DEG * g_fRollMultiplier;
		//g_HMDYaw = yaw;
		//g_HMDPitch = pitch;
		//g_HMDRoll = roll;

		// DEBUG
		if (g_bSteamVRYawPitchRollFromMouseLook)
			GetFakeYawPitchRollFromMouseLook(&yaw, &pitch, &roll);
		// DEBUG

		yaw   += g_fYawOffset;
		pitch += g_fPitchOffset;

		// There is no rotation to apply since the full rotation+translation is applied in CockpitLook now.
		g_viewMatrix.identity();

		g_VSMatrixCB.viewMat     = g_viewMatrix;
		g_VSMatrixCB.fullViewMat = viewMatrixFull;

		for (int i = 0; i < 2; i++)
		{
			float disp = g_vrGlovesMeshes[i].visible ?
			             g_vrGlovesMeshes[i].forwardPmeters[VRGlovesProfile::POINT] : 0.0f;
			// Displace the origin so that it's at the tip of the pointing finger
			g_contOriginWorldSpace[i]   = g_contStates[i].pose * (Vector4(0, 0, 0, 1) + disp * g_controllerForwardVector);
			g_contOriginWorldSpace[i].w = 1.0f;
			g_contDirWorldSpace[i]      = g_contStates[i].pose * g_controllerForwardVector;
			g_contDirWorldSpace[i].w    = 0.0f;
		}

		//if (g_bResetHeadCenter)
		//{
		//	for (int i = 0; i < 2; i++)
		//	{
		//		g_contStates[i].centerYaw  = g_contStates[i].yaw;
		//		g_contStates[i].centerRoll = g_contStates[i].roll;
		//		//log_debug("[DBG] [AC] Center YPR captured for controller %d", i);
		//	}
		//}
	}
	else 
	{
		for (int i = 0; i < 2; i++)
			g_contDirWorldSpace[i] = Vector4(0, 0, 1, 0);

		// non-VR and DirectSBS modes, read the roll and position from FreePIE
		//static Vector4 headCenterPos(0, 0, 0, 0);

		// Read yaw/pitch/roll from FreePIE
		if (g_iFreePIESlot > -1 && ReadFreePIE(g_iFreePIESlot)) {
			if (g_bResetHeadCenter) {
				home_yaw   = g_FreePIEData.yaw;
				home_pitch = g_FreePIEData.pitch;
				home_roll  = g_FreePIEData.roll;
				g_bResetHeadCenter = false;
			}
			yaw   =  (g_FreePIEData.yaw   - home_yaw)   * g_fYawMultiplier;
			pitch =  (g_FreePIEData.pitch - home_pitch) * g_fPitchMultiplier;
			roll  =  (g_FreePIEData.roll  - home_roll)  * g_fRollMultiplier;
		}

		if (g_bYawPitchFromMouseOverride) {
			// If FreePIE could not be read, then get the yaw/pitch from the mouse:
			yaw   =  (float)PlayerDataTable[*g_playerIndex].MousePositionX / 32768.0f * 180.0f;
			pitch = -(float)PlayerDataTable[*g_playerIndex].MousePositionY / 32768.0f * 180.0f;
		}

		if (g_bEnableVR) {
			// Compute the rotation matrices with the current yaw, pitch, roll:
			Matrix4 rotMatrixFull, rY, rX, rZ;
			rY.rotateY(-yaw);
			rX.rotateX(-pitch);
			rZ.rotateZ(-roll);
			// This is the same transform chain we have in cockpitlook.cpp::DoRotationPitchHook()
			rotMatrixFull = rY * rX * rZ;

			g_viewMatrix.identity();
			g_VSMatrixCB.viewMat.identity();
			g_VSMatrixCB.fullViewMat = rotMatrixFull;

			// When rendering the concourse, menus, etc, we need the inverse of rotMatrixFull
			if (!g_bUseSteamVR && !g_bRendering3D)
				g_VSMatrixCB.fullViewMat.transpose();
		}
	}

	if (g_bResetHeadCenter)
		g_bResetHeadCenter = false;

	// At this point, yaw, pitch, roll contain the data read from either SteamVR or FreePIE.
}

void PrimarySurface::Add3DVisionSignature()
{
	/*
	static byte data[] =
	{
		0x4e, 0x56, 0x33, 0x44, // NVSTEREO_IMAGE_SIGNATURE         = 0x4433564e
		0x00, 0x0F, 0x00, 0x00, // Screen width * 2 = 1920*2 = 3840 = 0x00000F00
		0x38, 0x04, 0x00, 0x00, // Screen height = 1080             = 0x00000438
		0x20, 0x00, 0x00, 0x00, // dwBPP = 32                       = 0x00000020
		0x03, 0x00, 0x00, 0x00  // dwFlags = SIH_SCALE_TO_FIT       = 0x00000003
	};
	*/

	auto &resources = this->_deviceResources;
	auto &context = resources->_d3dDeviceContext;
	D3D11_MAPPED_SUBRESOURCE map;
	HRESULT hr = context->Map(resources->_vision3DStaging, 0, D3D11_MAP_WRITE, 0, &map);

	if (SUCCEEDED(hr))
	{
		uint32_t LastRow = map.RowPitch * resources->_backbufferHeight;
		
		DWORD dwWidth = resources->_backbufferWidth * 2;
		DWORD dwHeight = resources->_backbufferHeight;
		DWORD dwBPP = 32;
		DWORD dwFlags = 0x02; // Side by Side

		uint8_t *ptr;
		uint8_t signature[] = {
			0x4e, 0x56, 0x33, 0x44,	// NVSTEREO_IMAGE_SIGNATURE
			0x00, 0x00, 0x00, 0x00, // Width
			0x00, 0x00, 0x00, 0x00,	// Height
			0x00, 0x00, 0x00, 0x00,	// BPP
			0x00, 0x00, 0x00, 0x00,	// Flags
		};
		ptr = (uint8_t *)&dwWidth;
		for (int i = 0; i < 4; i++)
			signature[4 + i] = ptr[i];

		ptr = (uint8_t *)&dwHeight;
		for (int i = 0; i < 4; i++)
			signature[8 + i] = ptr[i];

		ptr = (uint8_t *)&dwBPP;
		for (int i = 0; i < 4; i++)
			signature[12 + i] = ptr[i];

		ptr = (uint8_t *)&dwFlags;
		for (int i = 0; i < 4; i++)
			signature[16 + i] = ptr[i];

		if (g_bDumpSSAOBuffers) {
			log_debug("[DBG] [3DV] Add3DVisionSignature resources->backbuffer size: %d, %d",
				resources->_backbufferWidth * 2, resources->_backbufferHeight);
			int Ofs = 0;
			log_debug("[DBG] [3DV] -----------------------------------");
			for (int j = 0; j < 5; j++, Ofs += 4)
				log_debug("[DBG] [3DV] 0x%02x, 0x%02x, 0x%02x, 0x%02x",
					signature[Ofs], signature[Ofs+1], signature[Ofs+2], signature[Ofs+3]);
			log_debug("[DBG] [3DV] ===================================");
		}

		// Debug: the following line draws a thin white line on the top of the image. I'm using
		// this to verify that the signature is being added. We need to remove this line later.
		//memset(map.pData, 0xFF, 10 * 4 * resources->_backbufferWidth);
		// Debug: the following line should write a white line on the last row of the image:
		//memset((char *)((uint32_t)map.pData + LastRow), 0xFF, 4 * resources->_backbufferWidth);

		// Add the 3D vision signature to the last row of the image
		memcpy((byte *)((uint32_t)map.pData + LastRow), signature, 20);
		context->Unmap(resources->_vision3DStaging, 0);
	}
	else {
		if (g_bDumpSSAOBuffers)
			log_debug("[DBG] [3DV] _vision3DStaging could not be mapped: 0x%x", hr);
	}
}

void PrimarySurface::RenderEdgeDetector()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderEdgeDetector");

	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	D3D11_VIEWPORT viewport;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const bool bExternalView = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	D3D11_DEPTH_STENCIL_DESC desc;
	D3D11_BLEND_DESC blendDesc{};
	ComPtr<ID3D11DepthStencilState> depthState;

	DCElemSrcBox* dcElemSrcBox = &g_DCElemSrcBoxes.src_boxes[TARGET_COMP_DC_ELEM_SRC_IDX];
	if (dcElemSrcBox->bComputed) {
		float W = dcElemSrcBox->coords.x1 - dcElemSrcBox->coords.x0;
		float H = dcElemSrcBox->coords.y1 - dcElemSrcBox->coords.y0;

		// Send the UV coords down to the shader as well
		g_ShadertoyBuffer.x0 = dcElemSrcBox->coords.x0;
		g_ShadertoyBuffer.y0 = dcElemSrcBox->coords.y0;
		g_ShadertoyBuffer.x1 = dcElemSrcBox->coords.x1;
		g_ShadertoyBuffer.y1 = dcElemSrcBox->coords.y1;

		viewport.Width = g_fCurScreenWidth * W;
		viewport.Height = g_fCurScreenHeight * H;
		viewport.TopLeftX = g_fCurScreenWidth * dcElemSrcBox->coords.x0;
		viewport.TopLeftY = g_fCurScreenHeight * dcElemSrcBox->coords.y0;
		viewport.MinDepth = D3D11_MIN_DEPTH;
		viewport.MaxDepth = D3D11_MAX_DEPTH;
		resources->InitViewport(&viewport);

		// Convert the UVs into in-game UVs for the subCMD bracket
		float x0, y0, x1, y1;
		// Convert screen coords to in-game coords:
		ScreenCoordsToInGame(g_nonVRViewport.TopLeftX, g_nonVRViewport.TopLeftY,
			g_nonVRViewport.Width, g_nonVRViewport.Height,
			viewport.TopLeftX, viewport.TopLeftY,
			&x0, &y0);
		ScreenCoordsToInGame(g_nonVRViewport.TopLeftX, g_nonVRViewport.TopLeftY,
			g_nonVRViewport.Width, g_nonVRViewport.Height,
			viewport.TopLeftX + viewport.Width, viewport.TopLeftY + viewport.Height,
			&x1, &y1);
		//log_debug("[DBG] subCMD box: (%0.3f, %0.3f)-(%0.3f, %0.3f)", x0, y0, x1, y1);
		// Convert to UVs:
		g_ShadertoyBuffer.SunCoords[1].x = x0 / g_fCurInGameWidth;
		g_ShadertoyBuffer.SunCoords[1].y = y0 / g_fCurInGameHeight;
		g_ShadertoyBuffer.SunCoords[1].z = x1 / g_fCurInGameWidth;
		g_ShadertoyBuffer.SunCoords[1].w = y1 / g_fCurInGameHeight;
		// Send the in-game resolution:
		g_ShadertoyBuffer.SunCoords[2].x = 1.0f / g_fCurInGameWidth;
		g_ShadertoyBuffer.SunCoords[2].y = 1.0f / g_fCurInGameHeight;
		// If the Radar2DRenderer is enabled, then we'll put the subCMD bracket coords in
		// SunCoords[3] and set SunCoords[3].w to 1.0. If not, then SunCoords[3].w will be set to 0.
		if (g_config.Radar2DRendererEnabled) {
			float x, y;
			static float pulse = 3.0f;
			pulse += 0.5f;
			if (pulse > 12.0f)
				pulse = 3.0f;
			//log_debug("[DBG] g_SubCMDBracket: %0.3f, %0.3f", g_SubCMDBracket.x, g_SubCMDBracket.y);
			// Convert In-game coords to post-proc UVs
			InGameToScreenCoords((UINT)g_nonVRViewport.TopLeftX, (UINT)g_nonVRViewport.TopLeftY,
				(UINT)g_nonVRViewport.Width, (UINT)g_nonVRViewport.Height, g_SubCMDBracket.x, g_SubCMDBracket.y, &x, &y);
			g_ShadertoyBuffer.SunCoords[3].x = x / g_fCurScreenWidth;
			g_ShadertoyBuffer.SunCoords[3].y = y / g_fCurScreenHeight;
			g_ShadertoyBuffer.SunCoords[3].w = 1.0f;
			g_ShadertoyBuffer.iTime = pulse;
		}
		else
			g_ShadertoyBuffer.SunCoords[3].w = 0.0f;
	}
	else
	{
		this->_deviceResources->EndAnnotatedEvent();
		return;
	}

	// SunCoords[1] are the UV coords for the buffer that has the SubCMD when the 2D renderer is disabled
	// SunCoords[2].xy is the in-game resolution
	// SunCoords[3].xy is the center of the SubCMD component if the 2D renderer is enabled

	// SunColor[0].xyz is the color of the wireframe
	// SunColor[0].w is the contrast enhancer
	// SunColor[1] is the luminance vector
	g_ShadertoyBuffer.SunColor[1] = g_DCWireframeLuminance;

	// We need to set the blend state properly
	blendDesc.AlphaToCoverageEnable = FALSE;
	blendDesc.IndependentBlendEnable = FALSE;
	blendDesc.RenderTarget[0].BlendEnable = TRUE;
	blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
	//blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO; // This will replace the Dest alpha with the Src alpha, overwriting it
	blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	resources->InitBlendState(nullptr, &blendDesc);

	// Temporarily disable ZWrite
	desc.DepthEnable = FALSE;
	desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	desc.StencilEnable = FALSE;
	resources->InitDepthStencilState(depthState, &desc);

	g_ShadertoyBuffer.iResolution[0] = 1.0f / g_fCurScreenWidth;
	g_ShadertoyBuffer.iResolution[1] = 1.0f / g_fCurScreenHeight;
	// Set a default color for the wireframe
	g_ShadertoyBuffer.SunColor[0].x = 0.1f;
	g_ShadertoyBuffer.SunColor[0].y = 0.1f;
	g_ShadertoyBuffer.SunColor[0].z = 0.5f;

	// Read the IFF of the current target and use it to colorize the wireframe display
	//short currentTargetIndex = PlayerDataTable[*g_playerIndex].currentTargetIndex;
	// Jeremy says I should use this to get the target index:
	short currentTargetIndex = *g_playerInHangar ?
		PlayerDataTable[*g_playerIndex].objectIndex : PlayerDataTable[*g_playerIndex].currentTargetIndex;

	// I think I remember that when currentTargetIndex is 0, the game crashed; but Jeremy
	// just told me that currentTargetIndex can be 0 (it's -1 when no target is selected).
	// So, updating changing this code to allow target 0:
	if (currentTargetIndex >= 0) {
		if (*objects == NULL) goto nocolor;
		ObjectEntry* object = &((*objects)[currentTargetIndex]);
		if (object == NULL) goto nocolor;
		MobileObjectEntry* mobileObject = object->MobileObjectPtr;
		if (mobileObject == NULL) goto nocolor;
		if (g_bGreenAndRedForIFFColorsOnly) {
			if (IsObjectEnemy(currentTargetIndex, PlayerDataTable[*g_playerIndex].team))
				g_ShadertoyBuffer.SunColor[0] = g_DCTargetingFoe;
			else
				g_ShadertoyBuffer.SunColor[0] = g_DCTargetingFriend;
		}
		else {
			int IFF = mobileObject->IFF;
			if (IFF >= 0 && IFF <= 5)
				g_ShadertoyBuffer.SunColor[0] = g_DCTargetingIFFColors[IFF];
		}
	}
nocolor:
	// Override all of the above if the current DC file has a wireframe color set:
	if (g_DCTargetingColor.w > 0.0f) {
		g_ShadertoyBuffer.SunColor[0] = g_DCTargetingColor;
	}
	// Send the contrast data
	g_ShadertoyBuffer.SunColor[0].w = g_DCWireframeContrast;
	// Set the time
	static float time = 0.0f;
	time += 0.1f;
	if (time > 2.0f) time = 0.0f;
	g_ShadertoyBuffer.iTime = time;

	/*
	// The noise effect doesn't look that great on all cockpits, and in VR it becomes really low-res
	// I'm going to disable it, but this block can be used to re-enable it in the future.
	// Check the state of the targeted craft. If it's destroyed, then add some noise to the screen...
	static float destroyedTimer = 0.0f;
	if (currentTargetIndex > -1) {
		ObjectEntry *object = &((*objects)[currentTargetIndex]);
		if (object == NULL) goto reset;
		MobileObjectEntry *mobileObject = object->MobileObjectPtr;
		if (mobileObject == NULL) goto reset;
		CraftInstance *craftInstance = mobileObject->craftInstancePtr;
		if (craftInstance == NULL) goto reset;
		if (craftInstance->CraftState == 3 && !bExternalView) {
			destroyedTimer += 0.005f;
			destroyedTimer = min(destroyedTimer, 1.0f);
		}
		else
			destroyedTimer = 0.0f;
	}
	else {
reset:
		destroyedTimer = 0.0f;
	}
	g_ShadertoyBuffer.twirl = destroyedTimer;
	*/

	// Shut down the CMD if the target has been destroyed. Otherwise we might see some artifacts
	// due to explosions and gas.
	g_ShadertoyBuffer.twirl = 1.0f; // Display the CMD
	if (currentTargetIndex > -1) {
		if (*objects == NULL) goto nochange;
		ObjectEntry* object = &((*objects)[currentTargetIndex]);
		if (object == NULL) goto nochange;
		MobileObjectEntry* mobileObject = object->MobileObjectPtr;
		if (mobileObject == NULL) goto nochange;
		CraftInstance* craftInstance = mobileObject->craftInstancePtr;
		if (craftInstance == NULL) goto nochange;
		if (craftInstance->CraftState == 3)
			g_ShadertoyBuffer.twirl = 0.0f; // Shut down the CMD
	}
nochange:

	resources->InitPSConstantBufferHyperspace(resources->_hyperspaceConstantBuffer.GetAddressOf(), &g_ShadertoyBuffer);

	resources->InitPixelShader(resources->_edgeDetectorPS);
	if (g_bDumpSSAOBuffers) {
		DirectX::SaveWICTextureToFile(context, resources->_offscreenAsInputDynCockpit, GUID_ContainerFormatJpeg,
			L"C:\\Temp\\_edgeDetectorInput.jpg");
	}

	// Apply the edge detector to the DC foreground buffer
	{
		// We don't need to clear the current vertex and pixel constant buffers.
		// Since we've just finished rendering 3D, they should contain values that
		// can be reused. So let's just overwrite the values that we need.
		g_VSCBuffer.aspect_ratio = g_fAspectRatio;
		g_VSCBuffer.z_override = -1.0f;
		g_VSCBuffer.sz_override = -1.0f;
		g_VSCBuffer.mult_z_override = -1.0f;
		g_VSCBuffer.apply_uv_comp = false;
		g_VSCBuffer.bPreventTransform = 0.0f;
		g_VSCBuffer.bFullTransform = 0.0f;
		g_VSCBuffer.viewportScale[0] = 2.0f / resources->_displayWidth;
		g_VSCBuffer.viewportScale[1] = -2.0f / resources->_displayHeight;

		// Since the HUD is all rendered on a flat surface, we lose the vrparams that make the 3D object
		// and text float
		g_VSCBuffer.z_override = 65535.0f;
		g_VSCBuffer.scale_override = 1.0f;

		// Set the left projection matrix (the viewMatrix is set at the beginning of the frame)
		g_VSMatrixCB.projEye[0] = g_FullProjMatrixLeft;
		g_VSMatrixCB.projEye[1] = g_FullProjMatrixRight;
		resources->InitVSConstantBuffer3D(resources->_VSConstantBuffer.GetAddressOf(), &g_VSCBuffer);
		resources->InitVSConstantBufferMatrix(resources->_VSMatrixBuffer.GetAddressOf(), &g_VSMatrixCB);

		UINT stride = sizeof(D3DTLVERTEX), offset = 0;
		resources->InitVertexBuffer(resources->_hyperspaceVertexBuffer.GetAddressOf(), &stride, &offset);
		resources->InitInputLayout(resources->_inputLayout);
		resources->InitVertexShader(resources->_vertexShader);
		resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		// We need this to ensure backface culling is disabled
		resources->InitRasterizerState(resources->_rasterizerState);

		//context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
		// Instead of clearing the RTV, we copy the DC FG buffer to the offscreenBufferPost, that way the
		// viewport only overwrites the section we're going to process.
		context->CopySubresourceRegion(resources->_offscreenBufferPost, 0, 0, 0, 0, resources->_offscreenBufferDynCockpit,0,NULL);
		// Set the RTV:
		ID3D11RenderTargetView* rtvs[1] = {
			resources->_renderTargetViewPost.Get(), // Render to offscreenBufferPost instead of offscreenBuffer
		};
		context->OMSetRenderTargets(1, rtvs, NULL);
		// Set the SRVs:
		resources->InitPSShaderResourceView(resources->_offscreenAsInputDynCockpitSRV);
		context->PSSetShaderResources(1, 1, resources->_mainDisplayTextureView.GetAddressOf());
		context->Draw(6, 0);

		if (g_bDumpSSAOBuffers) {
			DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatJpeg,
				L"C:\\Temp\\_edgeDetectorOutput.jpg");
		}
	}

	// When rendering the map in VR mode, we don't Resolve() here. We defer that operation until
	// we render the HUD.
	if (!g_bUseSteamVR || !g_bMapMode)
	{
		// Copy or resolve the result
		if (g_config.MultisamplingAntialiasingEnabled)
			context->ResolveSubresource(resources->_offscreenAsInputDynCockpit, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
		else
			context->CopySubresourceRegion(resources->_offscreenAsInputDynCockpit, 0, 0, 0, 0, resources->_offscreenBufferPost, 0, NULL);
	}

	// Restore previous rendertarget: this line is necessary or the 2D content won't be displayed
	// after applying this effect.
	// The reason we need this is because the original ddraw never expects another RTV other than
	// _renderTargetView, so there isn't an InitRenderTargetView() function -- there's no need since
	// this RTV is always going to be set. If we break that assumption here, things will stop working.
	context->OMSetRenderTargets(1, resources->_renderTargetView.GetAddressOf(), NULL);

	// This method may be called multiple times per frame, because the Execute() method may be called
	// multiple times per frame, depending on how many lighting effects are rendered. For instance,
	// laser impacts or the beam effect on the current ship are apparently rendered in Execute(). If
	// multiple such effects are rendered per frame, we'll end up here multiple times too. That's fine,
	// we just need to prevent applying this effect multiple times.
	g_bEdgeEffectApplied = true;

	this->_deviceResources->EndAnnotatedEvent();
}

// TEMPORARY diagnostic (Ctrl+Alt+T, heat map): every 2 seconds, reads the RT shadow mask back
// (RTShadowMaskDiagHeatPS: x = the BVH nodes visited, y = the triangles tested, per pixel) and
// logs their distribution over the pixels that traced a ray. The readback stalls the GPU, so
// don't profile in this mode.
static void LogRTNodeVisits(DeviceResources* resources)
{
	static ULONGLONG s_lastTime = 0;
	const ULONGLONG now = GetTickCount64();
	if (now - s_lastTime < 2000)
		return;
	s_lastTime = now;

	auto& context = resources->_d3dDeviceContext;
	static ComPtr<ID3D11Texture2D> s_staging;
	D3D11_TEXTURE2D_DESC desc;
	resources->_rtShadowMask->GetDesc(&desc);
	if (s_staging != nullptr)
	{
		D3D11_TEXTURE2D_DESC stagingDesc;
		s_staging->GetDesc(&stagingDesc);
		if (stagingDesc.Width != desc.Width || stagingDesc.Height != desc.Height || stagingDesc.ArraySize != desc.ArraySize)
			s_staging.Release();
	}
	if (s_staging == nullptr)
	{
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		if (FAILED(resources->_d3dDevice->CreateTexture2D(&desc, nullptr, s_staging.GetAddressOf())))
		{
			log_debug("[DBG] [PROF] [RT] Heat map: could not create the staging texture");
			return;
		}
	}
	context->CopyResource(s_staging.Get(), resources->_rtShadowMask.Get());
	D3D11_MAPPED_SUBRESOURCE map;
	if (FAILED(context->Map(s_staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
		return;

	// The mask's viewport (RenderRTShadowMask())
	const UINT w = min(desc.Width,  (UINT)(g_fCurScreenWidth  / g_RTConstantsBuffer.RTShadowMaskSizeFactor));
	const UINT h = min(desc.Height, (UINT)(g_fCurScreenHeight / g_RTConstantsBuffer.RTShadowMaskSizeFactor));
	std::vector<uint32_t> nodes;
	nodes.reserve(w * h);
	double nodeSum = 0, triSum = 0;
	uint32_t triMax = 0;
	for (UINT y = 0; y < h; y++)
	{
		const uint16_t* row = (const uint16_t*)((const uint8_t*)map.pData + y * map.RowPitch);
		for (UINT x = 0; x < w; x++)
		{
			const float n = DirectX::PackedVector::XMConvertHalfToFloat(row[2 * x]);
			if (n < 0.5f)
				continue; // No ray
			const uint32_t tri = (uint32_t)(DirectX::PackedVector::XMConvertHalfToFloat(row[2 * x + 1]) + 0.5f);
			nodes.push_back((uint32_t)(n + 0.5f));
			nodeSum += n;
			triSum += tri;
			triMax = max(triMax, tri);
		}
	}
	context->Unmap(s_staging.Get(), 0);

	if (nodes.empty())
	{
		log_debug("[DBG] [PROF] [RT] Heat map: no rays");
		return;
	}
	const size_t count = nodes.size();
	std::sort(nodes.begin(), nodes.end());
	auto pct = [&](double p) { return nodes[min(count - 1, (size_t)(p * count))]; };
	// The heat map's color bands
	const uint32_t bands[] = { 16, 64, 128, 256, 512 };
	size_t bandCount[6] = {};
	for (uint32_t n : nodes)
	{
		int b = 0;
		while (b < 5 && n >= bands[b]) b++;
		bandCount[b]++;
	}
	log_debug("[DBG] [PROF] [RT] Heat map: %u pixels with rays (%0.1f%% of the %ux%u mask). Nodes visited per pixel: avg %0.1f, median %u, p90 %u, p99 %u, max %u. Triangles tested: avg %0.1f, max %u",
		(uint32_t)count, 100.0 * count / (w * h), w, h, nodeSum / count, pct(0.5), pct(0.9), pct(0.99), nodes[count - 1], triSum / count, triMax);
	log_debug("[DBG] [PROF] [RT] Heat map: pixels by nodes visited: <16 %0.1f%%, 16-63 %0.1f%%, 64-127 %0.1f%%, 128-255 %0.1f%%, 256-511 %0.1f%%, 512+ %0.1f%%. Share of all node visits by the top 10%% of pixels: %0.1f%%",
		100.0 * bandCount[0] / count, 100.0 * bandCount[1] / count, 100.0 * bandCount[2] / count,
		100.0 * bandCount[3] / count, 100.0 * bandCount[4] / count, 100.0 * bandCount[5] / count,
		[&]() { double top = 0; for (size_t i = count - count / 10; i < count; i++) top += nodes[i]; return 100.0 * top / nodeSum; }());
	DisplayTimedMessageV(3, 0, "RT nodes/pixel: avg %0.0f, median %u, p99 %u, max %u", nodeSum / count, pct(0.5), pct(0.99), nodes[count - 1]);
}

void PrimarySurface::RenderRTShadowMask()
{
	this->_deviceResources->BeginAnnotatedEvent(L"RenderRTShadowMask");
	auto& resources = this->_deviceResources;
	auto& device = resources->_d3dDevice;
	auto& context = resources->_d3dDeviceContext;
	float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	D3D11_VIEWPORT viewport{};

	// Save the current context
	SaveContext();

	// Reset the viewport for non-VR mode:
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width    = g_fCurScreenWidth  / g_RTConstantsBuffer.RTShadowMaskSizeFactor;
	viewport.Height   = g_fCurScreenHeight / g_RTConstantsBuffer.RTShadowMaskSizeFactor;
	viewport.MaxDepth = D3D11_MAX_DEPTH;
	viewport.MinDepth = D3D11_MIN_DEPTH;
	resources->InitViewport(&viewport);
	SetScissoRectFullScreen();

	// Don't forget to set the lights!
	SetLights(resources, 0.0f);

	// Reset the vertex shader to regular 2D post-process
	// Set the Vertex Shader Constant buffers
	resources->InitVSConstantBuffer2D(resources->_mainShadersConstantBuffer.GetAddressOf(),
		0.0f, 1.0f, 1.0f, 1.0f, 0.0f); // Do not use 3D projection matrices

	// Set/Create the VertexBuffer and set the topology, etc
	UINT stride = sizeof(MainVertex), offset = 0;
	resources->InitVertexBuffer(resources->_postProcessVertBuffer.GetAddressOf(), &stride, &offset);
	resources->InitTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	resources->InitInputLayout(resources->_mainInputLayout);

	resources->InitVertexShader(g_bUseSteamVR ? resources->_mainVertexShaderVR : resources->_mainVertexShader);
	// TEMPORARY (Ctrl+Alt+T): the diagnostics, non-VR only
	if (!g_bUseSteamVR && g_iRTDiagMode == 1)
		resources->InitPixelShader(resources->_rtShadowMaskDiagNoTracePS);
	else if (!g_bUseSteamVR && g_iRTDiagMode == 2)
		resources->InitPixelShader(resources->_rtShadowMaskDiagHeatPS);
	else
		resources->InitPixelShader(g_bUseSteamVR ? resources->_rtShadowMaskPS_VR : resources->_rtShadowMaskPS);

	// Clear all the render target views
	ID3D11RenderTargetView* rtvs_null[5] = {
		NULL, // Main RTV
		NULL, // Bloom
		NULL, // Depth
		NULL, // Norm Buf
		NULL, // SSAO Mask
	};
	context->OMSetRenderTargets(5, rtvs_null, NULL);
	context->ClearRenderTargetView(resources->_rtShadowMaskRTV, bgColor);

	// I need to Resolve by Resolves... I'm pretty sure some of these are redundant:
	if (resources->_useMultisampling) {
		context->ResolveSubresource(resources->_normBuf, 0, resources->_normBufMSAA, 0, AO_DEPTH_BUFFER_FORMAT);
	}
	resources->ResolveGeomNormals();
	// The depth buffer is normally resolved already: during Execute() when the HUD starts, or
	// in Present() right before the background, and nothing writes it after that. Resolving it
	// again here cost a full-screen copy: the RT shadow mask went from 1.20 to 1.07 ms without
	// it (3200x1880, mask at 1600x940).
	if (!g_bDepthBufferResolved)
		context->ResolveSubresource(resources->_depthBufAsInput, 0, resources->_depthBuf, 0, AO_DEPTH_BUFFER_FORMAT);
	if (g_bUseSteamVR) {
		if (resources->_useMultisampling) {
			context->ResolveSubresource(resources->_normBuf, D3D11CalcSubresource(0, 1, 1),
				resources->_normBufMSAA, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
		}
		if (!g_bDepthBufferResolved)
			context->ResolveSubresource(resources->_depthBufAsInput, D3D11CalcSubresource(0, 1, 1),
				resources->_depthBuf, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
	}

	// Set the SRVs:
	ID3D11ShaderResourceView* srvs[3] = {
		resources->_normBufSRV.Get(),
		resources->_depthBufSRV.Get(),
		// The geometric normals (RTShadowMaskPSCommon.h)
		g_ShadingSys_PSBuffer.geom_normals > 0.5f ? resources->_geomNormSRV.Get() : NULL,
	};
	context->PSSetShaderResources(0, 3, srvs);

	// Set the BVH SRVs:
	ID3D11ShaderResourceView* srvs2[] = {
		resources->_RTBvhSRV.Get(),          // 14
		resources->_RTMatricesSRV.Get(),     // 15
		resources->_RTTLASBvhSRV.Get(),      // 16
		NULL,                                // 17 Unbind the rtShadowMask set during lighting pass to avoid a D3D warning below
	};
	// Slots 14-17 are used for Raytracing buffers (BLASes, Matrices, TLAS)
	context->PSSetShaderResources(14, 4, srvs2);

	ID3D11RenderTargetView* rtvs[1] = {
		resources->_rtShadowMaskRTV.Get(),
	};
	context->OMSetRenderTargets(1, rtvs, NULL);

	if (g_bUseSteamVR)
		context->DrawInstanced(6, 2, 0, 0); // if (g_bUseSteamVR)
	else
		context->Draw(6, 0);

	// TEMPORARY (Ctrl+Alt+T): the heat map's numbers
	if (!g_bUseSteamVR && g_iRTDiagMode == 2)
		LogRTNodeVisits(resources);

	// Post-process the right image
	//if (g_bUseSteamVR) {
	//	context->ClearRenderTargetView(resources->_rtShadowMaskRTV_R, bgColor);
	//	ID3D11RenderTargetView* rtvs[1] = {
	//		resources->_rtShadowMaskRTV_R.Get(),
	//	};
	//	context->OMSetRenderTargets(1, rtvs, NULL);

	//	// Set the SRVs:
	//	ID3D11ShaderResourceView* srvs[2] = {
	//		resources->_normBufSRV_R.Get(),
	//		resources->_depthBufSRV_R.Get(),
	//	};
	//	context->PSSetShaderResources(0, 2, srvs);
	//	context->Draw(6, 0);
	//}

	if (g_bDumpSSAOBuffers)
	{
		DirectX::SaveDDSTextureToFile(context, resources->_rtShadowMask, L"C:\\Temp\\_rtShadowMask.dds");
	}

	// Restore the previous context
	RestoreContext();
	this->_deviceResources->EndAnnotatedEvent();
}

/// <summary>
/// Call this function every frame to detect when a mission has restarted.
/// Courtesy of Jeremy, of course :)
/// </summary>
// The frame rate on the screen (ShowFPS in ddraw.cfg, or while the frame profiler is on): the
// average of the frames presented in the last half second. Only a clock read per frame.
static struct
{
	LONGLONG last = 0, ticks = 0, freq = 0;
	int frames = 0;
	double fps = 0.0, frameMs = 0.0;
} s_fpsCounter;

static bool IsFpsCounterOn()
{
	return g_config.ShowFPS || g_FrameProfiler.IsEnabled();
}

// Called right after each 3D Present
static void UpdateFpsCounter()
{
	if (!IsFpsCounterOn())
	{
		s_fpsCounter.last = 0;
		return;
	}
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (s_fpsCounter.freq == 0)
	{
		LARGE_INTEGER freq;
		QueryPerformanceFrequency(&freq);
		s_fpsCounter.freq = freq.QuadPart;
	}
	if (s_fpsCounter.last != 0)
	{
		const LONGLONG ticks = now.QuadPart - s_fpsCounter.last;
		// Long gaps (loading, menus without 3D) aren't frames
		if (ticks < s_fpsCounter.freq)
		{
			s_fpsCounter.frames++;
			s_fpsCounter.ticks += ticks;
			if (2 * s_fpsCounter.ticks >= s_fpsCounter.freq)
			{
				s_fpsCounter.frameMs = 1000.0 * s_fpsCounter.ticks / s_fpsCounter.freq / s_fpsCounter.frames;
				s_fpsCounter.fps = 1000.0 / s_fpsCounter.frameMs;
				s_fpsCounter.frames = 0;
				s_fpsCounter.ticks = 0;
			}
		}
	}
	s_fpsCounter.last = now.QuadPart;
}

void DetectMissionRestart()
{
	static std::string _mission;
	static int _missionIndex = 0;

	const char* xwaMissionFileName = (const char*)0x06002E8;
	const int missionFileNameIndex = *(int*)0x06002E4;

	if (missionFileNameIndex == 0 ? (_mission != xwaMissionFileName) : (_missionIndex != missionFileNameIndex))
	{
		_mission = xwaMissionFileName;
		_missionIndex = missionFileNameIndex;

		// mission is reloaded
		log_debug("[DBG] [DC] MISSION RESTARTED");
		DCResetSubRegions();
		//ResetObjectIndexMap();
	}
}

/*
 * TEMPORARY (fog, step 1): shows the candidates for the player's global position so we
 * can tell which one moves with the ship. Toggled with Ctrl+Alt+P (developer mode only).
 * Raw values are XWA units (40.96 units = 1 m); "d" is the change since the last frame.
 */
static void DisplayPlayerPosDiag()
{
	if (!g_bShowPlayerPosDiag) return;
	if (g_playerIndex == nullptr || g_playerInHangar == nullptr) return;

	PlayerDataEntry *player = &(PlayerDataTable[*g_playerIndex]);
	ObjectEntry *object = nullptr;
	MobileObjectEntry *mobileObject = nullptr;
	GetPlayerCraftInstanceSafe(&object, &mobileObject);
	if (object == nullptr) return;

	static int prevX = 0, prevY = 0, prevZ = 0;
	const int dx = object->x - prevX, dy = object->y - prevY, dz = object->z - prevZ;
	prevX = object->x; prevY = object->y; prevZ = object->z;
	const int speed = (mobileObject != nullptr) ? mobileObject->currentSpeed : -1;

	log_debug_vr("Region: %d, hangar: %d, speed: %d, objIdx: %d",
		(int)player->currentRegion, (int)*g_playerInHangar, speed, player->objectIndex);
	log_debug_vr("Obj: %d, %d, %d  (km: %0.3f, %0.3f, %0.3f)",
		object->x, object->y, object->z,
		object->x * OPT_TO_METERS * 0.001f, object->y * OPT_TO_METERS * 0.001f, object->z * OPT_TO_METERS * 0.001f);
	log_debug_vr("Obj d: %d, %d, %d", dx, dy, dz);
	log_debug_vr("Cam: %d, %d, %d", player->Camera.PositionX, player->Camera.PositionY, player->Camera.PositionZ);
	log_debug_vr("pos: %d, %d, %d", player->posX, player->posY, player->posZ);

	if ((g_iPresentCounter % 60) == 0)
	{
		log_debug("[DBG] [PROF] [POS] region: %d, hangar: %d, speed: %d, obj: %d, %d, %d, d: %d, %d, %d, "
			"cam: %d, %d, %d, pos: %d, %d, %d",
			(int)player->currentRegion, (int)*g_playerInHangar, speed,
			object->x, object->y, object->z, dx, dy, dz,
			player->Camera.PositionX, player->Camera.PositionY, player->Camera.PositionZ,
			player->posX, player->posY, player->posZ);
	}
}

HRESULT PrimarySurface::Flip(
	LPDIRECTDRAWSURFACE lpDDSurfaceTargetOverride,
	DWORD dwFlags
	)
{
	this->_deviceResources->BeginAnnotatedEvent(L"PrimarySurfaceFlip");

	static uint64_t frame, lastFrame = 0;
	static float seconds;

#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;

	if (lpDDSurfaceTargetOverride == nullptr)
	{
		str << " NULL";
	}
	else if (lpDDSurfaceTargetOverride == this->_deviceResources->_backbufferSurface)
	{
		str << " BackbufferSurface";
	}
	else if (lpDDSurfaceTargetOverride == this->_deviceResources->_frontbufferSurface)
	{
		str << " FrontbufferSurface";
	}
	else
	{
		str << " " << lpDDSurfaceTargetOverride;
	}

	if (dwFlags & DDFLIP_WAIT)
	{
		str << " WAIT";
	}

	LogText(str.str());
#endif

	auto &resources = this->_deviceResources;
	auto &context = resources->_d3dDeviceContext;
	auto &device = resources->_d3dDevice;
	this->_deviceResources->sceneRenderedEmpty = this->_deviceResources->sceneRendered == false;
	this->_deviceResources->sceneRendered = false;
	bool bHyperspaceFirstFrame = g_bHyperspaceFirstFrame; // Used to clear the shadowMap DSVs *after* they're used

	/* Display VR movies */
	if (g_bUseSteamVR && g_pSharedDataTgSmush != nullptr &&
		g_pSharedDataTgSmush->videoFrameIndex > 0)
	{
		// Create or resize the TgSmush texture. If we already created this texture and there's
		// no change in dimensions, CreateTgSmushTexture() will do nothing.
		resources->CreateTgSmushTexture(g_pSharedDataTgSmush->videoFrameWidth, g_pSharedDataTgSmush->videoFrameHeight);

		if (resources->_tgSmushTex != nullptr && g_VR2Doverlay != vr::k_ulOverlayHandleInvalid)
		{
			static int lastFrameRendered = -1;
			vr::Texture_t overlay_texture;

			// Avoid mapping the resource if the frame hasn't changed.
			if (lastFrameRendered != g_pSharedDataTgSmush->videoFrameIndex) {
				D3D11_MAPPED_SUBRESOURCE map;
				HRESULT hr = context->Map(resources->_tgSmushTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
				if (SUCCEEDED(hr)) {
					uint32_t size = g_pSharedDataTgSmush->videoFrameWidth * g_pSharedDataTgSmush->videoFrameHeight * 4;
					// Copy the data from TgSmush into this texture
					memcpy(map.pData, g_pSharedDataTgSmush->videoDataPtr, size);
					//memcpy(map.pData, g_pSharedDataTgSmush->videoDataPtr, g_pSharedDataTgSmush->videoDataLength);
					context->Unmap(resources->_tgSmushTex, 0);
				}
				lastFrameRendered = g_pSharedDataTgSmush->videoFrameIndex;
			}

			overlay_texture.eType = vr::TextureType_DirectX;
			overlay_texture.eColorSpace = vr::ColorSpace_Auto;
			overlay_texture.handle = resources->_tgSmushTex;
			// Fade compositor to black while the overlay is shown and we are not rendering the 3D scene.
			g_pVRCompositor->FadeToColor(0.1f, 0.0f, 0.0f, 0.0f, 1.0f, false);
			g_pVROverlay->SetOverlayTexture(g_VR2Doverlay, &overlay_texture); // Display VR movies
			// Let's make movies larger than the regular 2D overlay:
			//g_pVROverlay->SetOverlayWidthInMeters(g_VR2Doverlay, 10.0f);
			g_pVROverlay->ShowOverlay(g_VR2Doverlay); // Display VR movies
		}
	}

	if (g_pSharedDataTgSmush != nullptr && g_pSharedDataTgSmush->videoFrameIndex > 0)
		// Early exit in case Flip is being called from Tgsmush to avoid doing anything unnecessary that can cause crashes.
		return DD_OK;

	if (this->_deviceResources->sceneRenderedEmpty && this->_deviceResources->_frontbufferSurface != nullptr && this->_deviceResources->_frontbufferSurface->wasBltFastCalled)
	{
		if (!this->_deviceResources->IsInConcourseHd()) {
			if (!g_bHyperspaceFirstFrame) {
				context->ClearRenderTargetView(resources->_renderTargetView, resources->clearColor);
				context->ClearRenderTargetView(resources->_shadertoyRTV, resources->clearColorRGBA);
			}
			context->ClearRenderTargetView(resources->_renderTargetViewPost, resources->clearColorRGBA);
			if (g_b3DVisionEnabled)
				context->ClearRenderTargetView(resources->_RTVvision3DPost, resources->clearColorRGBA);
			if (g_bUseSteamVR) {
				if (!g_bHyperspaceFirstFrame) {
					context->ClearRenderTargetView(resources->_renderTargetViewR, resources->clearColor);
					context->ClearRenderTargetView(resources->_shadertoyRTV_R, resources->clearColorRGBA);
					context->ClearRenderTargetView(resources->_renderTargetViewHd, resources->clearColor);
				}
				context->ClearRenderTargetView(resources->_renderTargetViewPostR, resources->clearColorRGBA);
			}
		}

		if (!g_bHyperspaceFirstFrame) {
			context->ClearDepthStencilView(resources->_depthStencilViewL, D3D11_CLEAR_DEPTH, resources->clearDepth, 0);
			if (g_bUseSteamVR)
				context->ClearDepthStencilView(resources->_depthStencilViewR, D3D11_CLEAR_DEPTH, resources->clearDepth, 0);
		}
	}

	/* Present 2D content */
	if (lpDDSurfaceTargetOverride != nullptr)
	{
		if (lpDDSurfaceTargetOverride == this->_deviceResources->_frontbufferSurface)
		{
			HRESULT hr;

			if (FAILED(hr = this->_deviceResources->_backbufferSurface->BltFast(0, 0, this->_deviceResources->_frontbufferSurface, nullptr, 0)))
			{
				this->_deviceResources->EndAnnotatedEvent();
				return hr;
			}

			this->_deviceResources->EndAnnotatedEvent();
			return this->Flip(this->_deviceResources->_backbufferSurface, 0);
		}

		/* Present 2D content */
		if (lpDDSurfaceTargetOverride == this->_deviceResources->_backbufferSurface)
		{
			bool isInConcourseHd = this->_deviceResources->IsInConcourseHd();
			g_bInTechRoom = (g_iDrawCounter > 0);
			g_iDrawCounter = 0;

			//if (g_bInTechRoom) log_debug("[DBG] IN TECH ROOM");
			// If we don't have the metric params ready by the time the Tech Room is presented,
			// then nothing will show up, so it's better to initialize the params (with default
			// values) just in case we go into the tech room before we load any mission.
			// This is only needed in VR mode:
			if (g_bEnableVR && g_bInTechRoom)
			{
				//float y_center_temp = g_MetricRecCBuffer.mr_y_center;
				*g_fRawFOVDist = 256.0f;
				*g_cachedFOVDist = *g_fRawFOVDist / 512.0f;
				*g_rawFOVDist = (uint32_t)*g_fRawFOVDist;
				//g_bYCenterHasBeenFixed = false; // Force the recomputation of YCenter when a mission loads
				g_bCustomFOVApplied = false;
				g_bCustomFOVReady = false;

				// Compute the metric scale factor conversion
				g_fOBJCurMetricScale = g_fCurInGameHeight * g_fOBJGlobalMetricMult / (SHADOW_OBJ_SCALE * 3200.0f);
				
				g_MetricRecCBuffer.mr_y_center = 0.0f;
				g_MetricRecCBuffer.mr_cur_metric_scale = g_fOBJCurMetricScale;
				g_MetricRecCBuffer.mr_aspect_ratio = g_fCurInGameAspectRatio;
				if (g_bSteamVREnabled) {
					// Compensate the distortion that happens when rendering the 3D craft over the 2D background in the tech room. 
					//g_MetricRecCBuffer.mr_aspect_ratio = ((float)g_WindowHeight / (float)g_WindowWidth) * g_fConcourseAspectRatio * ((float)g_steamVRHeight / (float)g_steamVRWidth);
					g_MetricRecCBuffer.mr_aspect_ratio = 0.5f;
					//g_MetricRecCBuffer.mr_aspect_ratio = g_fCurInGameAspectRatio * (((float)g_WindowHeight / (float)g_WindowWidth) * (4.0f / 3.0f));
				}
				g_MetricRecCBuffer.mr_z_metric_mult = g_fOBJ_Z_MetricMult;
				g_MetricRecCBuffer.mr_shadow_OBJ_scale = SHADOW_OBJ_SCALE;

				// We need to set these CBs here if the Tech Room is displayed before any mission has set the FOV params
				resources->InitVSConstantBufferMetricRec(resources->_metricRecVSConstantBuffer.GetAddressOf(), &g_MetricRecCBuffer);
				resources->InitPSConstantBufferMetricRec(resources->_metricRecPSConstantBuffer.GetAddressOf(), &g_MetricRecCBuffer);
				// Restore the previous y_center:
				//g_MetricRecCBuffer.mr_y_center = y_center_temp;
				//log_debug("[DBG] Initializing 2D Metric Params");
			}

			// Read yaw,pitch,roll from SteamVR/FreePIE and apply the rotation to the 2D content
			// on the next frame
			UpdateViewMatrix();
#ifdef DISABLED
			//if (g_bEnableVR)
			{
				float yaw, pitch, roll, x,y,z;
				Matrix3 rotMatrix;

				if (g_bUseSteamVR) {
					GetSteamVRPositionalData(&yaw, &pitch, &roll, &x, &y, &z, &rotMatrix);
					// We need to multiply the yaw and pitch in SteamVR mode to invert the rotation
					yaw   *= RAD_TO_DEG * g_fYawMultiplier * -1.0f;
					pitch *= RAD_TO_DEG * g_fPitchMultiplier * -1.0f;
					roll  *= RAD_TO_DEG * g_fRollMultiplier;
					yaw   += g_fYawOffset;
					pitch += g_fPitchOffset;
				}
				else {
					// DirectSBS case
					static float home_yaw = 0.0f, home_pitch = 0.0f, home_roll = 0.0f;
					// Read yaw/pitch/roll from FreePIE
					if (g_iFreePIESlot > -1 && ReadFreePIE(g_iFreePIESlot)) {
						if (g_bResetHeadCenter) {
							home_yaw   = g_FreePIEData.yaw;
							home_pitch = g_FreePIEData.pitch;
							home_roll  = g_FreePIEData.roll;
							g_bResetHeadCenter = false;
						}
						yaw   = (g_FreePIEData.yaw   - home_yaw)   * g_fYawMultiplier;
						pitch = (g_FreePIEData.pitch - home_pitch) * g_fPitchMultiplier;
						roll  = (g_FreePIEData.roll  - home_roll)  * g_fRollMultiplier;
					}
				}

				// DEBUG
				/*
				GetFakeYawPitchRollFromKeyboard(&yaw, &pitch, &roll);
				*/
				// DEBUG

				// Compute the full rotation
				Matrix4 rotMatrixFull, rotMatrixYaw, rotMatrixPitch, rotMatrixRoll;
				rotMatrixFull.identity();
				rotMatrixYaw.identity();   rotMatrixYaw.rotateY(g_f2DYawMul * yaw);
				rotMatrixPitch.identity(); rotMatrixPitch.rotateX(g_f2DPitchMul * pitch);
				rotMatrixRoll.identity();  rotMatrixRoll.rotateZ(g_f2DRollMul * roll);
				rotMatrixFull = rotMatrixRoll * rotMatrixPitch * rotMatrixYaw;

				g_VSMatrixCB.fullViewMat = rotMatrixFull;
			}
#endif

			if (!isInConcourseHd && this->_deviceResources->_frontbufferSurface == nullptr)
			{
				if (FAILED(this->_deviceResources->RenderMain(this->_deviceResources->_backbufferSurface->_buffer, this->_deviceResources->_displayWidth, this->_deviceResources->_displayHeight, this->_deviceResources->_displayBpp)))
				{
					this->_deviceResources->EndAnnotatedEvent();
					return DDERR_GENERIC;
				}
			}
			else if (!isInConcourseHd)
			{
				const unsigned short colorKey = 0x8080;

				int width = 640;
				int height = 480;

				int topBlack = 0;

				if (this->_deviceResources->_displayBpp == 2)
				{
					int w = this->_deviceResources->_displayWidth;
					int x = (this->_deviceResources->_displayWidth - width) / 2;
					int y = (this->_deviceResources->_displayHeight - height) / 2;
					unsigned short* buffer = (unsigned short*)this->_deviceResources->_backbufferSurface->_buffer + y * w + x;

					for (int i = 0; i < height / 2; i++)
					{
						if (buffer[i * w] != colorKey)
							break;

						topBlack++;
					}
				}
				else
				{
					const unsigned int colorKey32 = convertColorB5G6R5toB8G8R8X8(colorKey);

					int w = this->_deviceResources->_displayWidth;
					int x = (this->_deviceResources->_displayWidth - width) / 2;
					int y = (this->_deviceResources->_displayHeight - height) / 2;
					unsigned int* buffer = (unsigned int*)this->_deviceResources->_backbufferSurface->_buffer + y * w + x;

					for (int i = 0; i < height / 2; i++)
					{
						if (buffer[i * w] != colorKey32)
							break;

						topBlack++;
					}
				}

				if (topBlack < height / 2)
				{
					height -= topBlack * 2;
				}

				RECT rc;
				rc.left = (this->_deviceResources->_displayWidth - width) / 2;
				rc.top = (this->_deviceResources->_displayHeight - height) / 2;
				rc.right = rc.left + width;
				rc.bottom = rc.top + height;

				int length = width * height * this->_deviceResources->_displayBpp;
				char* buffer = new char[length];

				copySurface(buffer, width, height, this->_deviceResources->_displayBpp, this->_deviceResources->_backbufferSurface->_buffer, this->_deviceResources->_displayWidth, this->_deviceResources->_displayHeight, this->_deviceResources->_displayBpp, 0, 0, &rc, false);

				HRESULT hr = this->_deviceResources->RenderMain(buffer, width, height, this->_deviceResources->_displayBpp);

				delete[] buffer;

				if (FAILED(hr))
				{
					this->_deviceResources->EndAnnotatedEvent();
					return DDERR_GENERIC;
				}
			}

			HRESULT hr;

			/* Present Concourse, ESC Screen Menu */
			if (this->_deviceResources->_swapChain)
			{
				// If we're in the Tech Room, chances are the ship displayed has a cockpit with transparency.
				// In that case, we'd have stored all those draw calls for deferred rendering. This is where
				// we can finally execute those calls.
				RenderDeferredDrawCalls();

				// 2D path final post-processing step. Copied from ReShade's Levels.fx
				if (g_bEnableLevelsShader) {
					RenderLevels();
				}

				UINT rate = 24 * this->_deviceResources->_refreshRate.Denominator;
				UINT numerator = this->_deviceResources->_refreshRate.Numerator + this->_flipFrames;
				UINT interval = numerator / rate;
				this->_flipFrames = numerator % rate;

				interval = max(interval, 1);

				hr = DD_OK;

				interval = g_iNaturalConcourseAnimations ? interval : 1;
				if (g_iNaturalConcourseAnimations > 1)
					interval = g_iNaturalConcourseAnimations;

				for (UINT i = 0; i < interval; i++)
				{
					// In the original code the offscreenBuffer is simply resolved into the backBuffer.
					// this->_deviceResources->_d3dDeviceContext->ResolveSubresource(this->_deviceResources->_backBuffer, 0, this->_deviceresources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);

					if (!g_bDisableBarrelEffect && g_bEnableVR && !g_bUseSteamVR) {
						// Barrel effect enabled for DirectSBS mode.
						// If 3D vision is enabled, then we use a different shader that will expand _offscreenBuffer into
						// _vision3DPost.
						barrelEffect2D(i);
						if (g_b3DVisionEnabled) {
							// Resolve _vision3DPost, which is MSAA, into _vision3DNoMSAA. We can't resolve _vision3DPost directly
							// into _vision3DStaging because the flags used to create that last buffer won't allow it. So we need
							// this intermediate buffer (_vision3DNoMSAA) to help us get the data into the staging buffer.
							context->ResolveSubresource(resources->_vision3DNoMSAA, 0, resources->_vision3DPost, 0, BACKBUFFER_FORMAT);
							//context->CopyResource(resources->_vision3DStaging, resources->_vision3DNoMSAA);
							// Add the 3D vision signature to _vision3DStaging
							//Add3DVisionSignature();

							// The staging buffer now has the signature, we can copy it to the backbuffer
							D3D11_BOX box;
							box.left = 0; box.right = resources->_backbufferWidth;
							box.top = 0; box.bottom = resources->_backbufferHeight;
							box.front = 0; box.back = 1;
							context->CopySubresourceRegion(resources->_backBuffer, D3D11CalcSubresource(0, 0, 1), 0, 0, 0, resources->_vision3DNoMSAA, 0, &box);
							//context->CopySubresourceRegion(resources->_backBuffer, D3D11CalcSubresource(0, 0, 1), 0, 0, 0, resources->_vision3DStaging, 0, &box);

							// DEBUG: Just copy _vision3DPost (without the signature) to _offscreenBufferPost and resolve.
							//context->CopySubresourceRegion(resources->_offscreenBufferPost, D3D11CalcSubresource(0, 0, 1), 0, 0, 0, resources->_vision3DPost, 0, &box);
							//context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);

							if (g_bDumpSSAOBuffers) {
								log_debug("[DBG] [3DV] Dumping _vision3DNoMSAA...");
								//DirectX::SaveWICTextureToFile(context, resources->_vision3DPost, GUID_ContainerFormatPng, L"C:\\Temp\\_vision3DPost.png");
								DirectX::SaveWICTextureToFile(context, resources->_vision3DNoMSAA, GUID_ContainerFormatPng, L"C:\\Temp\\_vision3DNoMSAA.png");
								DirectX::SaveDDSTextureToFile(context, resources->_vision3DNoMSAA, L"C:\\Temp\\_vision3DNoMSAA.dds");
								//DirectX::SaveWICTextureToFile(context, resources->_vision3DStaging, GUID_ContainerFormatPng, L"C:\\Temp\\_vision3DStaging.png");
							}
						}
						else {
							context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
						}
					}
					else {
						// In SteamVR mode this will display the left image:
						if (g_bUseSteamVR) {
							if (g_bDumpSSAOBuffers)
							{
								DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferHd, L"C:\\Temp\\_offscreenBufferHd.dds");
								DirectX::SaveDDSTextureToFile(context, resources->_steamVROverlayBuffer, L"C:\\Temp\\_steamVROverlayBuffer.dds");
							}

							if (g_VR2Doverlay != vr::k_ulOverlayHandleInvalid)
							{
								vr::Texture_t overlay_texture;
								overlay_texture.eType = vr::TextureType_DirectX;
								overlay_texture.eColorSpace = vr::ColorSpace_Auto;
								overlay_texture.handle = resources->_steamVROverlayBuffer;
								// Fade compositor to black while the overlay is shown and we are not rendering the 3D scene.
								g_pVRCompositor->FadeToColor(0.1f, 0.0f, 0.0f, 0.0f, 1.0f, false);
								g_pVROverlay->SetOverlayTexture(g_VR2Doverlay, &overlay_texture); // Present 2D
								g_pVROverlay->SetOverlayWidthInMeters(g_VR2Doverlay, g_fSteamVROverlayWidthInMeters);
								g_pVROverlay->ShowOverlay(g_VR2Doverlay); // Present 2D
							}

							resizeForSteamVR(0, true);
							context->ResolveSubresource(resources->_backBuffer, 0, resources->_steamVRPresentBuffer, 0, BACKBUFFER_FORMAT);
						}
						else {
							// Non-VR path
							context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
						}
					}
					
					// Enable capturing 3D objects even when rendering 2D. This happens in the Tech Library
#ifdef DBG_VR
					if (g_bStart3DCapture && !g_bDo3DCapture) {
						g_bDo3DCapture = true;
					}
					else if (g_bStart3DCapture && g_bDo3DCapture) {
						g_bDo3DCapture = false;
						g_bStart3DCapture = false;
						fclose(g_HackFile);
						g_HackFile = NULL;
					}
#endif

					// Reset the 2D draw counter -- that'll help us increase the parallax for the Tech Library
					g_iDraw2DCounter = 0;				
					SetPresentCounter(0, 0);
					if (g_bUseSteamVR) {
						// HACK ALERT:
						// We're calling UpdateViewMatrix here and then running the mouse emulation code so that
						// the mouse emulation gets refreshed at least 25fps. If we don't do this, the emulation is
						// too choppy.
						UpdateViewMatrix();
						EmulMouseWithVRControllers();

						/*vr::EVRCompositorError error = vr::VRCompositorError_None;
						vr::Texture_t leftEyeTexture = { this->_deviceResources->_offscreenBuffer.Get(), vr::TextureType_DirectX, vr::ColorSpace_Auto };
						vr::Texture_t rightEyeTexture = { this->_deviceResources->_offscreenBufferR.Get(), vr::TextureType_DirectX, vr::ColorSpace_Auto };
						error = g_pVRCompositor->Submit(vr::Eye_Left, &leftEyeTexture);
						error = g_pVRCompositor->Submit(vr::Eye_Right, &rightEyeTexture);*/
					}
					
					g_bRendering3D = false;
					g_iD3DExecuteCounter = 0; // Reset the draw call counter for the D3DRendererHook
					if (g_bDumpSSAOBuffers) {
						//DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"c:\\temp\\_backgroundBuffer.dds");
						DirectX::SaveDDSTextureToFile(context, resources->_normBuf, L"C:\\Temp\\_normBuf.dds");
						DirectX::SaveDDSTextureToFile(context, resources->_depthBufAsInput, L"C:\\Temp\\_depthBuf.dds");
						DirectX::SaveDDSTextureToFile(context, resources->_depthStencilL, L"C:\\Temp\\_depthStencilL.dds");
						DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferAsInputBloomMask, L"C:\\Temp\\_bloomMask1.dds");

						if (g_bUseSteamVR)
						{
							DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"C:\\Temp\\_offscreenBufL.dds");
							context->CopySubresourceRegion(resources->_offscreenBuffer,
								D3D11CalcSubresource(0, 0, 1), 0, 0, 0,
								resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), NULL);
							DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"C:\\Temp\\_offscreenBufR.dds");
						}
						else
							DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, L"C:\\Temp\\_offscreenBuf.dds");

						DirectX::SaveDDSTextureToFile(context, resources->_ssaoMask, L"C:\\Temp\\_ssaoMask.dds");
						DirectX::SaveDDSTextureToFile(context, resources->_ssMask, L"C:\\Temp\\_ssMask.dds");
						log_debug("[DBG] [AO] Captured debug buffers");

						g_bDumpSSAOBuffers = false;
					}

					//if (g_bDumpOptNodes)
					//	g_bDumpOptNodes = false;

					if (g_iDelayedDumpDebugBuffers) {
						g_iDelayedDumpDebugBuffers--;
						if (g_iDelayedDumpDebugBuffers == 0)
							g_bDumpSSAOBuffers = true;
					}

					if (g_fCurInGame2DWidth < 0)
					{
						g_fCurInGame2DWidth = g_fCurInGameWidth;
						g_fCurInGame2DHeight = g_fCurInGameHeight;
					}

					//g_HyperspacePhaseFSM = HS_INIT_ST; // Resetting the hyperspace state when presenting a 2D image messes up the state
					// This is because the user can press [ESC] to display the menu while in hyperspace and that's a 2D present.
					// Present 2D
					//log_debug("[DBG] ------------------- Present 2D");
					if (FAILED(hr = this->_deviceResources->_swapChain->Present(g_iNaturalConcourseAnimations,
						this->_deviceResources->GetPresentFlags(g_iNaturalConcourseAnimations))))
					{
						static bool messageShown = false;
						
						if (!messageShown)
						{
							MessageBox(nullptr, _com_error(hr).ErrorMessage(), __FUNCTION__, MB_ICONERROR);
						}

						messageShown = true;

						hr = DDERR_SURFACELOST;
						break;
					}

					if (g_bUseSteamVR) {
						if (g_bTogglePostPresentHandoff)
							g_pVRCompositor->PostPresentHandoff();
					}
				}

				// Clear the RTVs for the next frame
				{
					const int currentGameState = *(int*)(0x009F60E0 + 0x25FA9);
					const int updateCallback = *(int*)(0x009F60E0 + 0x25FB1 + 0x850 * currentGameState + 0x0844);
					const bool isL00559E10GameStateUpdate = updateCallback == 0x00559E10;

					// We're about to switch from 3D to 2D rendering.
					// Let's clear the render target for the next iteration or we'll get multiple images during
					// the animation
					auto &context = this->_deviceResources->_d3dDeviceContext;
					float bgColor[4] = { 0, 0, 0, 0 };
					// When message config is displayed (press ESC -> General Options -> Msg #)
					// we should not erase the offscreenBuffer. Otherwise the pop-up text box
					// appears on a black background:
					if (!isL00559E10GameStateUpdate)
						context->ClearRenderTargetView(resources->_renderTargetView, bgColor);
					if (g_bUseSteamVR) {
						context->ClearRenderTargetView(resources->_renderTargetViewR, bgColor);
						//context->ClearRenderTargetView(resources->_renderTargetViewSteamVRResize, bgColor);
					}
				}
			}
			else
			{
				hr = DD_OK;
			}

			if (this->_deviceResources->_frontbufferSurface != nullptr)
			{
				if (this->_deviceResources->_frontbufferSurface->wasBltFastCalled)
				{
					memcpy(this->_deviceResources->_frontbufferSurface->_buffer2, this->_deviceResources->_frontbufferSurface->_buffer, this->_deviceResources->_frontbufferSurface->_bufferSize);
				}

				if (g_config.HDConcourseEnabled)
				{
					ConcourseTakeScreenshot();
				}

				this->_deviceResources->_frontbufferSurface->wasBltFastCalled = false;
			}

			if (g_config.HDConcourseEnabled)
			{
				const int currentGameState = *(int*)(0x009F60E0 + 0x25FA9);
				const int updateCallback = *(int*)(0x009F60E0 + 0x25FB1 + 0x850 * currentGameState + 0x0844);
				const bool isConfigMenuGameStateUpdate = updateCallback == 0x0051D100;
				const bool isL00559E10GameStateUpdate = updateCallback == 0x00559E10;

				if (!isConfigMenuGameStateUpdate && !isL00559E10GameStateUpdate && this->_deviceResources->IsInConcourseHd())
				{
					if (g_bUseSteamVR)
						this->_deviceResources->_d3dDeviceContext->CopyResource(this->_deviceResources->_offscreenBufferHd, this->_deviceResources->_offscreenBufferHdBackground);
					else
						this->_deviceResources->_d3dDeviceContext->CopyResource(this->_deviceResources->_offscreenBuffer, this->_deviceResources->_offscreenBufferHdBackground);
				}
			}
			else
			{
				this->_deviceResources->_d3dDeviceContext->ClearRenderTargetView(this->_deviceResources->_renderTargetView, this->_deviceResources->clearColor);
			}

			this->_deviceResources->EndAnnotatedEvent();
			return hr;
		}
	}
	/* Present 3D content */
	else
	{
		HRESULT hr;
		auto &resources = this->_deviceResources;
		auto &context = resources->_d3dDeviceContext;
		auto &device = resources->_d3dDevice;
		const bool bExternalCamera = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
		const bool bCockpitDisplayed = PlayerDataTable[*g_playerIndex].cockpitDisplayed;
		const int cameraObjIdx = PlayerDataTable[*g_playerIndex].Camera.CraftIndex;
		const int FlyByCameraTime = PlayerDataTable[*g_playerIndex].Camera.FlyByCameraTime;

		// This moves the external camera when in the hangar:
		//static __int16 yaw = 0;
		//PlayerDataTable[*g_playerIndex].Camera.Yaw   += 40 * *mouseLook_X;
		//PlayerDataTable[*g_playerIndex].Camera.Pitch += 15 * *mouseLook_Y;
		//yaw += 600;
		//log_debug("[DBG] roll: %0.3f", PlayerDataTable[*g_playerIndex].roll / 32768.0f * 180.0f);
		/*
		if (*g_playerInHangar) 
		{
			static int yaw = 0;
			yaw += 256;
			log_debug("[DBG] yaw: %0.3f", (float)yaw / 65536.0f);
			if (bExternalCamera) {
				PlayerDataTable[*g_playerIndex].Camera.Yaw = yaw;
			}
			else {
				PlayerDataTable[*g_playerIndex].cockpitCameraYaw = yaw;
			}

			if (yaw > 65535)
				yaw -= 65535;
		}
		*/

		if (this->_deviceResources->_swapChain)
		{
			hr = DD_OK;

			// If there's a targeted object, we probably already rendered all the deferred lasers draw calls.
			// However, if the GUI is hidden, there may be some outstanding draw calls. Here we render those
			// calls in that case. If there's nothing to draw, no harm done!
			// Render any outstanding deferred calls
			RenderDeferredDrawCalls();

			// Clear the DC RTVs -- we should've done this during Execute(); but if the GUI was disabled
			// then we didn't do it!
			if (!g_bDCWasClearedOnThisFrame) {
				float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				if (!g_bUseSteamVR || !g_bMapMode)
				{
					context->ClearRenderTargetView(resources->_renderTargetViewDynCockpit, bgColor);
					context->ClearRenderTargetView(resources->_renderTargetViewDynCockpitBG, bgColor);
					context->ClearRenderTargetView(resources->_DCTextRTV, bgColor);
				}
				g_bDCWasClearedOnThisFrame = true;
				//log_debug("[DBG] DC Clearing RTVs because GUI was off");
			}

			if (g_bDumpSSAOBuffers) {
				DirectX::SaveWICTextureToFile(context, resources->_ReticleBufMSAA, GUID_ContainerFormatPng,
					L"C:\\Temp\\_reticleBufMSAA.png");
			}

			//this->RenderBracket(); // Don't render the bracket yet, wait until all the shading has been applied
			// We can render the enhanced radar and text now; because they will go to DCTextBuf -- not directly to the screen
			if (g_config.Radar2DRendererEnabled)
				this->RenderRadar();

			if (g_config.Text2DRendererEnabled) {
				if (g_bDCEnabled && (g_bRenderLaserIonEnergyLevels || g_bRenderThrottle))
					this->RenderSynthDCElems();
			}
			
			if (g_config.Text2DRendererEnabled) {
				/*
				short x = 250, y = 260;
				x = AddText("Hello ", 0, x, y, 0x5555FF);
				x = AddText("Weird ", 1, x, y, 0x5555FF);
				x = AddText("World ", 2, x, y, 0x5555FF);
				*/
				//AddCenteredText("Hello World", FONT_LARGE_IDX, 260, 0x5555FF);
				// The following text gets captured as part of the missile count DC element:
				//AddCenteredText("XXXXXXXXXXXXXXXXXXXXXXXX", FONT_LARGE_IDX, 17, 0x5555FF);
				//if (g_EnhancedHUDData.Enabled)
				{
					// This function has been extended to extract various DC areas that are useful
					// not only for the Enhanced HUD, but also for Telemetry. So it's a good idea
					// to call it even if the Enhanced HUD is disabled.
					this->ExtractDCText();
					/*log_debug_vr("[DBG] tmp: [%s], name: [%s]",
						g_EnhancedHUDData.sTmp.c_str(), g_EnhancedHUDData.sName.c_str());*/
					/*log_debug_vr("[DBG] name: [%s], shd: [%d], hull: [%d], sys: [%d]",
						g_EnhancedHUDData.sName.c_str(), g_EnhancedHUDData.shields,
						g_EnhancedHUDData.hull, g_EnhancedHUDData.sys);
					log_debug_vr("[DBG] dist: [%0.1f], cargo: [%s], subCmp: [%s]",
						g_EnhancedHUDData.dist, g_EnhancedHUDData.sCargo.c_str(),
						g_EnhancedHUDData.sSubCmp.c_str());*/
				}
				DisplayPlayerPosDiag();
				this->RenderText();
			}

			// If we didn't render any GUI/HUD elements so far, then here's the place where we do some management
			// of the state that is normally done in Execute():
			// We capture the frame-so-far into shadertoyAuxBuf -- this is needed for the hyperspace effect.
			if (!g_bSwitchedToGUI) 
			{
				g_bSwitchedToGUI = true;
				// Capture the background/current-frame-so-far for the new hyperspace effect; but only if we're
				// not travelling through hyperspace:
				if (g_bHyperDebugMode || g_HyperspacePhaseFSM == HS_INIT_ST || g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST)
				{
					g_fLastCockpitCameraYaw   = PlayerDataTable[*g_playerIndex].MousePositionX;
					g_fLastCockpitCameraPitch = PlayerDataTable[*g_playerIndex].MousePositionY;
					g_lastCockpitXReference	  = PlayerDataTable[*g_playerIndex].Camera.ShakeX;
					g_lastCockpitYReference   = PlayerDataTable[*g_playerIndex].Camera.ShakeY;
					g_lastCockpitZReference   = PlayerDataTable[*g_playerIndex].Camera.ShakeZ;

					context->ResolveSubresource(resources->_shadertoyAuxBuf, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
					if (g_bUseSteamVR)
						context->ResolveSubresource(
							resources->_shadertoyAuxBuf, D3D11CalcSubresource(0, 1, 1),
							resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
				}
			}

			// Here we're only tagging and fading lights, the shadowmap is now rendered in EffectsRenderer::RenderShadowMap()
			// Lights should also be tagged when Raytracing is enabled, or we'll have multiple shadows
			if ((g_bRTEnabled || (g_ShadowMapping.bEnabled && g_ShadowMapping.bUseShadowOBJ)) &&
				g_HyperspacePhaseFSM == HS_INIT_ST)
			{
				TagAndFadeXWALights();
			}

			// Render the hyperspace effect if necessary
			if (g_HyperspacePhaseFSM != HS_INIT_ST)
			{
				UINT vertexBufferStride = sizeof(D3DTLVERTEX), vertexBufferOffset = 0;
				// Preconditions:
				//		shadertoyBufMSAA has a copy of the cockpit.
				//		shadertoyAuxBufMSAA has a copy of the offscreen buffer (the background, if applicable).
				// When we're in hyperspace, the cockpit should be rendered to shadertoyBufMSAA through shadertoyRTV.
				// This happens in SelectOffscreenBuffer() when we pass the relevant flags. Here, we resolve shaderToyBufMSAA
				// to shadertoyBuf. This is later used in PrimarySurface::RenderHyperspaceEffect() to compose the cockpit,
				// in the form of left/right 2D images on top of the the hyperspace effect itself.
				if (resources->_useMultisampling) {
					context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_shadertoyBufMSAA, 0, BACKBUFFER_FORMAT);
					if (g_bUseSteamVR)
						//context->ResolveSubresource(resources->_shadertoyBufR, 0, resources->_shadertoyBufMSAA_R, 0, BACKBUFFER_FORMAT);
						context->ResolveSubresource(resources->_shadertoyBuf, D3D11CalcSubresource(0, 1, 1),
							resources->_shadertoyBufMSAA, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
				}

				if (g_bDumpSSAOBuffers) {
					DirectX::SaveDDSTextureToFile(context, resources->_shadertoyBuf, L"C:\\Temp\\_shadertoyBuf.dds");
					//DirectX::SaveDDSTextureToFile(context, resources->_shadertoyAuxBuf, L"C:\\Temp\\_shadertoyAuxBuf.dds");
					if (g_bUseSteamVR)
						DirectX::SaveDDSTextureToFile(context, resources->_shadertoyBufR, L"C:\\Temp\\_shadertoyBufR.dds");
				}

				// This is the right spot to render the post-hyper-exit effect: we've captured the current offscreenBuffer into
				// shadertoyAuxBuf and we've finished rendering the cockpit/foreground too.
				RenderHyperspaceEffect(&g_nonVRViewport, resources->_pixelShaderTexture, NULL, NULL, &vertexBufferStride, &vertexBufferOffset);
			}

			// Resolve the Bloom, Normals and SSMask before the SSAO and Bloom effects.
			if (g_bReshadeEnabled)
			{
				// Resolve whatever is in the _offscreenBufferBloomMask into _offscreenBufferAsInputBloomMask, and
				// do the same for the right (SteamVR) image -- I'll worry about the details later.
				// _offscreenBufferAsInputReshade was previously resolved during Execute() -- right before any GUI is rendered
				context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, 0,
					resources->_offscreenBufferBloomMask, 0, BLOOM_BUFFER_FORMAT);
				if (g_bUseSteamVR)
					context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, D3D11CalcSubresource(0, 1, 1),
						resources->_offscreenBufferBloomMask, D3D11CalcSubresource(0, 1, 1), BLOOM_BUFFER_FORMAT);

				// Resolve the normals, ssaoMask and ssMask buffers if necessary
				// Notice how we don't care about the g_bDepthBufferResolved flag here, we just resolve and move on
				if (resources->_useMultisampling) {
					context->ResolveSubresource(resources->_normBuf, 0, resources->_normBufMSAA, 0, AO_DEPTH_BUFFER_FORMAT);
					context->ResolveSubresource(resources->_ssaoMask, 0, resources->_ssaoMaskMSAA, 0, AO_MASK_FORMAT);
					context->ResolveSubresource(resources->_ssMask, 0, resources->_ssMaskMSAA, 0, AO_MASK_FORMAT);
					resources->ResolveGeomNormals(); // Both eyes
					if (g_bUseSteamVR) {
						context->ResolveSubresource(resources->_normBuf, D3D11CalcSubresource(0, 1, 1),
							resources->_normBufMSAA, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
						context->ResolveSubresource(resources->_ssaoMask, D3D11CalcSubresource(0, 1, 1), 
							resources->_ssaoMaskMSAA, D3D11CalcSubresource(0, 1, 1), AO_MASK_FORMAT);
						context->ResolveSubresource(resources->_ssMask, D3D11CalcSubresource(0, 1, 1),
							resources->_ssMaskMSAA, D3D11CalcSubresource(0, 1, 1), AO_MASK_FORMAT);
					}
				} 
				// if MSAA is not enabled, then the RTVs already populated normBuf, ssaoMask and ssMask, 
				// so nothing to do here!
			}

			if (!g_bDepthBufferResolved)
			{
				// If the depth buffer wasn't resolved during the regular Execute() then resolve it here.
				// This may happen if there is no GUI (all HUD indicators were switched off) or the
				// external camera is active.
				context->ResolveSubresource(resources->_depthBufAsInput, 0, resources->_depthBuf, 0, AO_DEPTH_BUFFER_FORMAT);
				if (g_bUseSteamVR)
					context->ResolveSubresource(resources->_depthBufAsInput, D3D11CalcSubresource(0, 1, 1),
						resources->_depthBuf, D3D11CalcSubresource(0, 1, 1), AO_DEPTH_BUFFER_FORMAT);
				// RenderRTShadowMask() checks this to skip its own resolve
				g_bDepthBufferResolved = true;
			}

			// Rendering the DefaultStarfield/CubeMap here produces better blending than
			// doing it in the backdrops hook. This is the original path used to render
			// Cubemaps in the FX ddraw:
			if (!g_bInTechRoom && !g_bMapMode && !g_bDefaultStarfieldRendered)
			{
				g_bUseExternalCameraState = true;
				// When CubeMapRenderMode is set to EFFECTS, then both the CubeMaps and Overlay
				// layers are rendered. When it's set to GOLDEN, then only the Overlay layer is
				// rendered. So in both cases, the overlay layer is rendered here
				resources->_primarySurface->RenderDefaultBackground(
					g_CubeMaps.renderMode == CubeMapRenderMode::EFFECTS,
					true);
				g_bUseExternalCameraState = false;
			}

			// Overwrite the backdrop with a texture cube. Warning: This obviously interferes with the
			// SkyCylinder below. Use one or the other!
#ifdef DISABLED
			if (g_bUseTextureCube && !g_bReplaceBackdrops && !g_bMapMode)
			{
				RenderSkyBoxVR(false);
				g_bBackgroundCaptured = true;
				if (g_bDumpSSAOBuffers)
					DirectX::SaveDDSTextureToFile(context, resources->_backgroundBuffer, L"c:\\temp\\_backgroundBufferAfterSkybox.dds");
			}
#endif

			if (!g_bUseTextureCube && g_bReplaceBackdrops && !g_bMapMode)
			{
				/*if (RenderSkyCylinder())
					g_bBackgroundCaptured = true;*/

				if (g_bDumpSSAOBuffers)
					DirectX::SaveDDSTextureToFile(context, resources->_backgroundBuffer, L"c:\\temp\\_backgroundBufferAfterSkyCylinder.dds");
			}

#ifdef DISABLED
			if (!g_bBackgroundCaptured)
			{
				g_bBackgroundCaptured = true;

				if (!g_bMapMode)
				{
					context->CopyResource(resources->_backgroundBuffer, resources->_offscreenBuffer);
					// Wipe out the background:
					context->ClearRenderTargetView(resources->_renderTargetView, resources->clearColor);
					if (g_bUseSteamVR)
						context->ClearRenderTargetView(resources->_renderTargetViewHd, resources->clearColor);
				}
			}
#endif
			if (g_bDumpSSAOBuffers)
				DirectX::SaveDDSTextureToFile(context, resources->_backgroundBuffer, L"c:\\temp\\_backgroundBuffer.dds");

			context->ResolveSubresource(resources->_transpBufferAsInput1, 0, resources->_transpBuffer1, 0, BACKBUFFER_FORMAT);
			context->ResolveSubresource(resources->_transpBufferAsInput2, 0, resources->_transpBuffer2, 0, BACKBUFFER_FORMAT);
			if (g_bUseSteamVR)
			{
				context->ResolveSubresource(resources->_transpBufferAsInput1, D3D11CalcSubresource(0, 1, 1),
					resources->_transpBuffer1, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
				context->ResolveSubresource(resources->_transpBufferAsInput2, D3D11CalcSubresource(0, 1, 1),
					resources->_transpBuffer2, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);
			}

			if (g_bDumpSSAOBuffers)
			{
				DirectX::SaveDDSTextureToFile(context, resources->_transpBufferAsInput1, L"c:\\Temp\\_transpBufferAsInput1.dds");
				DirectX::SaveDDSTextureToFile(context, resources->_transpBufferAsInput2, L"c:\\Temp\\_transpBufferAsInput2.dds");
			}

			// Render the Raytraced shadow mask
			if (g_bRTEnabled && g_bRTEnableSoftShadows)
			{
				RenderRTShadowMask();
			}

			// AO must (?) be computed before the bloom shader -- or at least output to a different buffer
			// Render the Deferred, SSAO or SSDO passes
			if (g_bAOEnabled) {
#ifdef GENMIPMAPS
				context->GenerateMips(resources->_depthBufSRV);
				if (g_bUseSteamVR)
					context->GenerateMips(resources->_depthBufSRV_R);
#endif

				// We need to set the blend state properly for SSAO
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it to display SSAO
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				context->PSSetSamplers(1, 1, &resources->_mirrorSamplerState);

				if (g_bDumpSSAOBuffers) {
					DirectX::SaveDDSTextureToFile(context, resources->_normBuf, L"C:\\Temp\\_normBuf.dds");
					DirectX::SaveDDSTextureToFile(context, resources->_depthBufAsInput, L"C:\\Temp\\_depthBuf.dds");
					DirectX::SaveDDSTextureToFile(context, resources->_depthStencilL, L"C:\\Temp\\_depthStencilL.dds");
					DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferAsInputBloomMask, L"C:\\Temp\\_bloomMask1.dds");
					DirectX::SaveWICTextureToFile(context, resources->_offscreenBuffer, GUID_ContainerFormatJpeg,
						L"C:\\Temp\\_offscreenBuf.jpg");
					if (g_bUseSteamVR)
						DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferR, GUID_ContainerFormatJpeg,
							L"C:\\Temp\\_offscreenBufR.jpg");
					DirectX::SaveDDSTextureToFile(context, resources->_ssaoMask, L"C:\\Temp\\_ssaoMask.dds");
					DirectX::SaveDDSTextureToFile(context, resources->_ssMask, L"C:\\Temp\\_ssMask.dds");
					log_debug("[DBG] [AO] Captured debug buffers");
				}

				// Input: depthBufAsInput (already resolved during Execute())
				// Output: normalsBuf
				//SmoothNormalsPass(1.0f);

				// Input: depthBuf, normBuf, randBuf
				// Output: _bloom1
				switch (g_SSAO_Type) {
					case SSO_AMBIENT:
						SSAOPass(g_fSSAOZoomFactor);
						// Resolve the bloom mask again: SSDO can modify this mask
						context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, 0,
							resources->_offscreenBufferBloomMask, 0, BLOOM_BUFFER_FORMAT);
						if (g_bUseSteamVR)
							context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, D3D11CalcSubresource(0, 1, 1),
								resources->_offscreenBufferBloomMask, D3D11CalcSubresource(0, 1, 1), BLOOM_BUFFER_FORMAT);
						break;
					case SSO_DIRECTIONAL:
					case SSO_BENT_NORMALS:
						SSDOPass(g_fSSAOZoomFactor, g_fSSAOZoomFactor2);
						// Resolve the bloom mask again: SSDO can modify this mask
						context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, 0,
							resources->_offscreenBufferBloomMask, 0, BLOOM_BUFFER_FORMAT);
						if (g_bUseSteamVR)
							context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, D3D11CalcSubresource(0, 1, 1),
								resources->_offscreenBufferBloomMask, D3D11CalcSubresource(0, 1, 1), BLOOM_BUFFER_FORMAT);
						break;
					case SSO_DEFERRED:
					case SSO_PBR:
						DeferredPass();
						// Resolve the bloom mask again: the deferred pass can modify this mask
						context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, 0,
							resources->_offscreenBufferBloomMask, 0, BLOOM_BUFFER_FORMAT);
						if (g_bUseSteamVR)
							context->ResolveSubresource(resources->_offscreenBufferAsInputBloomMask, D3D11CalcSubresource(0, 1, 1),
								resources->_offscreenBufferBloomMask, D3D11CalcSubresource(0, 1, 1), BLOOM_BUFFER_FORMAT);
						if (g_bDumpSSAOBuffers)
						{
							DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatPng, L"C:\\Temp\\_sunFlare.png");
						}
						break;
				}

				// The VR dots are shadeless and should appear on top of everything else, so we render
				// them after the Deferred/SSAO pass above
				if (g_bUseSteamVR && g_bActiveCockpitEnabled)
				{
					EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
					renderer->RenderVRDots();
				}

				// Render the skybox after the deferred pass. This helps debug the skybox, for instance,
				// by highlighting areas designated as "Up" or "Forward" that are visible at all times.
				/*
				if (g_bUseSteamVR && g_bUseTextureCube && !g_bMapMode)
				{
					RenderSkyBox(true);
				}
				*/

				if (g_bDumpSSAOBuffers) {
					//DirectX::SaveWICTextureToFile(context, resources->_offscreenBuffer, GUID_ContainerFormatJpeg, L"C:\\Temp\\_offscreenBuffer.jpg");
					DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferAsInputBloomMask, L"C:\\Temp\\_bloomMask2.dds");
					//DirectX::SaveDDSTextureToFile(context, resources->_bentBuf, L"C:\\Temp\\_bentBuf.dds");
					//DirectX::SaveWICTextureToFile(context, resources->_bentBuf, GUID_ContainerFormatJpeg, L"C:\\Temp\\_bentBuf.jpg");
					DirectX::SaveDDSTextureToFile(context, resources->_ssaoBuf, L"C:\\Temp\\_ssaoBuf.dds");
					//DirectX::SaveWICTextureToFile(context, resources->_ssaoBufR, GUID_ContainerFormatJpeg, L"C:\\Temp\\_ssaoBufR.jpg");
					DirectX::SaveDDSTextureToFile(context, resources->_ssaoBufR, L"C:\\Temp\\_ssaoBufR.dds");
					DirectX::SaveDDSTextureToFile(context, resources->_normBuf, L"C:\\Temp\\_normBuf.dds");
					//DirectX::SaveWICTextureToFile(context, resources->_shadertoyAuxBuf, GUID_ContainerFormatJpeg, L"C:\\Temp\\_shadertoyAuxBuf.jpg");
					//DirectX::SaveWICTextureToFile(context, resources->_shadertoyAuxBuf, GUID_ContainerFormatJpeg, L"C:\\Temp\\_shadertoyAuxBuf.jpg");
					DumpHyperspaceVertexBuffer(g_fCurInGameWidth, g_fCurInGameHeight);
				}
			}

			s_cloudsFrameResult = nullptr; // RenderClouds() sets it when it draws clouds
			// The volumetric clouds, right after the scene's lighting: they belong to the 3D scene, so
			// everything composited after this point (the sun flare, FXAA, the brackets and their text,
			// the reticle, the speed trails and the HUD) stays on top of them.
			// g_bCustomFOVReady, not g_bCustomFOVApplied: the latter is also cleared to re-apply the same
			// FOV (e.g. when "." toggles the cockpit), and the clouds would vanish for that frame.
			if (g_bCustomFOVReady && !*g_playerInHangar && !g_bMapMode &&
				(g_HyperspacePhaseFSM == HS_INIT_ST || g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST) &&
				g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME)
			{
				RenderClouds();
			}

			// Render the sun flare (if applicable). With an HDR cubemap, it's on its sun.
			PrepareHDRSunFlare();
			g_ShadertoyBuffer.flare_size = GetSunFlareSizeFromCubeMap();
			if (g_bReshadeEnabled && g_bProceduralSuns && !g_b3DSunPresent && !g_b3DSkydomePresent &&
				g_ShadertoyBuffer.SunFlareCount > 0 && g_ShadertoyBuffer.flare_intensity > 0.01f &&
				IsSunFlareEnabledByCubeMap() && g_ShadertoyBuffer.flare_size > 0.0f &&
				(!g_bEnableVR || g_bUseSteamVR)) // Not in DirectSBS (unused)
			{
				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it for post-proc effects
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				RenderSunFlare();
			}

			//if (g_bDumpSSAOBuffers) {
				//DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferPost, GUID_ContainerFormatPng, L"C:\\Temp\\_offscreenBufferPost.png");
				//DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferPost, L"C:\\Temp\\_offscreenBufferPost.dds");
			//}

			// Apply FXAA
			if (g_config.FXAAEnabled)
			{
				// _offscreenBufferAsInputBloomMask is resolved earlier, before the SSAO pass because
				// SSAO uses that mask to prevent applying SSAO on bright areas

				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it to display Bloom
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				//UINT vertexBufferStride = sizeof(D3DTLVERTEX), vertexBufferOffset = 0;
				RenderFXAA();
			}

			// Render the enhanced bracket after all the shading has been applied.
			if (g_config.Radar2DRendererEnabled)
			{
				if (!g_bEnableVR || (g_bUseSteamVR && g_bMapMode))
				{
					if (g_bRendering3D && g_EnhancedHUDData.Enabled && !g_bMapMode && !g_bUseSteamVR)
					{
						CraftInstance *craftInstance = GetCraftInstanceForCurrentTargetSafe();
						const bool bDestroyed = (craftInstance == nullptr) ||
							(craftInstance->CraftState == Craftstate_Dying) ||
							(craftInstance->CraftState == Craftstate_DiedInstantly);
						g_EnhancedHUDData.bgTextBoxComputed = false;
						this->ClearEnhancedHUD();
						this->RenderEnhancedHUDText();
						this->RenderEnhancedHUDBars(bDestroyed);
						this->RenderText(true);

						if (g_bDumpSSAOBuffers && g_EnhancedHUDData.Enabled)
						{
							DirectX::SaveDDSTextureToFile(context, resources->_enhancedHUDBuffer, L"C:\\Temp\\_enhancedHUDBuffer.dds");
						}
					}
					RenderBracket();
					if (g_bTrianglePointerEnabled && !g_bMapMode && !g_bUseSteamVR)
						RenderTrianglePointer();
					if (g_EnhancedHUDData.Enabled && !g_bMapMode)
						DrawEnhancedHUDVertices();
				}
				else if (g_bRendering3D)
				{
					if (g_EnhancedHUDData.Enabled)
					{
						CraftInstance *craftInstance = GetCraftInstanceForCurrentTargetSafe();
						const bool bDestroyed = (craftInstance == nullptr) ||
							(craftInstance->CraftState == Craftstate_Dying) ||
							(craftInstance->CraftState == Craftstate_DiedInstantly);
						g_EnhancedHUDData.bgTextBoxComputed = false;
						g_EnhancedHUDData.subCmpBoxComputed = false;
						g_EnhancedHUDData.barsBoxComputed   = false;
						g_EnhancedHUDData.bgTextBoxNumLines = 0;
						this->ClearEnhancedHUD();
						this->RenderEnhancedHUDText();
						this->RenderEnhancedHUDBars(bDestroyed);

						_renderTextAbsCoords = true;
						this->RenderText(true);
						_renderTextAbsCoords = false;

						if (g_bDumpSSAOBuffers)
						{
							DirectX::SaveDDSTextureToFile(context, resources->_enhancedHUDBuffer, L"C:\\Temp\\_enhancedHUDBuffer.dds");
						}
					}

					this->CacheBracketsVR();
					// The enhanced VR HUD needs to be rendered right here or there will be a one-frame delay
					// that is noticeable as a shaky bracket
					if (g_EnhancedHUDData.Enabled)
						((EffectsRenderer*)g_current_renderer)->RenderVREnhancedHUD();
				}
				ResetGlobalBrackets();
			}

			// Draw the reticle on top of everything else
			if (g_bExternalHUDEnabled || g_bEnableVR)
			{
				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it to display Bloom
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				RenderExternalHUD();
			}

			if (g_bStarDebugEnabled)
			{
				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it to display Bloom
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				RenderStarDebug();
			}

			// Apply the speed shader
			// Adding g_bCustomFOVApplied to condition below prevents this effect from getting rendered
			// on the first frame (sometimes it can happen and it's quite visible/ugly)
			if (g_bCustomFOVApplied && g_bEnableSpeedShader && !*g_playerInHangar && !g_bMapMode &&
				// In external view, only when the camera is on the player's craft. Camera.CraftIndex is an
				// object index, so it's compared with the player's objectIndex (not with *g_playerIndex)
				(!bExternalCamera || PlayerDataTable[*g_playerIndex].objectIndex == cameraObjIdx) &&
				(g_HyperspacePhaseFSM == HS_INIT_ST || g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST) &&
				FlyByCameraTime == 0)
			{
				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it to display Bloom
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				/*context->ResolveSubresource(resources->_offscreenBufferAsInput, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
				if (g_bUseSteamVR)
					context->ResolveSubresource(
						resources->_offscreenBufferAsInput, D3D11CalcSubresource(0, 1, 1),
						resources->_offscreenBuffer, D3D11CalcSubresource(0, 1, 1), BACKBUFFER_FORMAT);*/
				RenderSpeedEffect();
			}

			// TEMPORARY (fog, step 2): the world-anchored test grid (Ctrl+Alt+B)
			if (g_bFogGridTest && g_bCustomFOVReady && !*g_playerInHangar && !g_bMapMode &&
				(g_HyperspacePhaseFSM == HS_INIT_ST || g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST) &&
				FlyByCameraTime == 0)
			{
				RenderFogGridTest();
			}

			// Render the additional geometry
			// Adding g_bCustomFOVApplied to condition below prevents this effect from getting rendered 
			// on the first frame (sometimes it can happen and it's quite visible/ugly
			if (g_bCustomFOVApplied && g_bEnableAdditionalGeometry)
			{
				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Temporarily disable ZWrite: we won't need it to display Bloom
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				RenderAdditionalGeometry();
			}

			// Apply the Bloom effect
			if (g_bBloomEnabled) {
				resources->BeginAnnotatedEvent(L"Bloom");
				if (g_bBloomGPUTimer)
					g_BloomGPUTimer.Begin(device, context, 0);
				// _offscreenBufferAsInputBloomMask is resolved earlier, before the SSAO pass because
				// SSAO uses that mask to prevent applying SSAO on bright areas

				// We need to set the blend state properly for Bloom, or else we might get
				// different results when brackets are rendered because they alter the 
				// blend state.
				// All the bloom shaders output alpha = 1, so blending is disabled: the result is
				// the same, but the GPU doesn't have to read the render targets back.
				// The alpha blend state is restored after the bloom passes.
				D3D11_BLEND_DESC blendDesc{};
				blendDesc.AlphaToCoverageEnable = FALSE;
				blendDesc.IndependentBlendEnable = FALSE;
				blendDesc.RenderTarget[0].BlendEnable = FALSE;
				blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				// Sometimes the bloom effect will disappear unless we set the rasterizer state here
				resources->InitRasterizerState(resources->_rasterizerState);

				// Temporarily disable ZWrite: we won't need it to display Bloom
				D3D11_DEPTH_STENCIL_DESC desc;
				ComPtr<ID3D11DepthStencilState> depthState;
				desc.DepthEnable = FALSE;
				desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
				desc.StencilEnable = FALSE;
				resources->InitDepthStencilState(depthState, &desc);

				//int HyperspacePhase = PlayerDataTable[*g_playerIndex].hyperspacePhase;
				//bool bHyperStreaks = (HyperspacePhase == 2) || (HyperspacePhase == 3);
				bool bHyperStreaks = g_HyperspacePhaseFSM == HS_HYPER_ENTER_ST ||
					g_HyperspacePhaseFSM == HS_HYPER_EXIT_ST ||
					g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST;

				// DEBUG
				/*if (g_bDumpSSAOBuffers) {
					log_debug("[DBG] Dumping bloom buffers");
					DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferAsInputBloomMask,
						L"c:\\temp\\_offscreenBufferBloomMask.dds");
				}*/
				// DEBUG

				{
					float fScale = 2.0f;
					// The bloom sampler returns zero outside the textures. That way we prevent the
					// bloom effect from "bleeding" around the edge of the screen.
					context->PSSetSamplers(0, 1, resources->_bloomSamplerState.GetAddressOf());
					context->PSSetSamplers(1, 1, resources->_bloomSamplerState.GetAddressOf());
					for (int i = 1; i <= g_BloomConfig.iNumPasses; i++) {
						int AdditionalPasses = g_iBloomPasses[i] - 1;
						// Zoom level 2.0f with only one pass tends to show artifacts unless
						// the spread is set to 1
						BloomPyramidLevelPass(i, AdditionalPasses, fScale);
						fScale *= 2.0f;
					}
				}

				//if (!g_bAOEnabled) {
					// TODO: Check the statement below, I'm not sure it's current anymore (?)
					// If SSAO is not enabled, then we can merge the bloom buffer with the offscreen buffer
					// here. Otherwise, we'll merge it along with the SSAO buffer later.
					// Add all the bloom levels to the offscreen buffer
					// Input: _bloomLevel, _offscreenBufferAsInput
					// Output: _offscreenBuffer
					{
						g_BloomPSCBuffer.numLevels = g_BloomConfig.iNumPasses;
						float fScale = 2.0f;
						for (int i = 0; i < MAX_BLOOM_LEVELS; i++, fScale *= 2.0f) {
							// Each level covers screen / fScale of its texture, see CreateBloomLevelBuffers()
							const float texWidth  = (float)resources->_bloomLevelWidth[i];
							const float texHeight = (float)resources->_bloomLevelHeight[i];
							g_BloomPSCBuffer.levelUV[i][0] = (float)resources->_backbufferWidth  / fScale / texWidth;
							g_BloomPSCBuffer.levelUV[i][1] = (float)resources->_backbufferHeight / fScale / texHeight;
							g_BloomPSCBuffer.levelUV[i][2] = 0.5f / texWidth;
							g_BloomPSCBuffer.levelUV[i][3] = 0.5f / texHeight;
							g_BloomPSCBuffer.levelStrength[i] = g_fBloomLayerMult[i + 1];
						}
						resources->InitPSConstantBufferBloom(resources->_bloomConstantBuffer.GetAddressOf(), &g_BloomPSCBuffer);
					}
					resources->BeginAnnotatedEvent(L"BloomCombinePass");
					BloomBasicPass(5, 1.0f, 0);
					resources->EndAnnotatedEvent();
				//}

				// Restore the alpha blend state, the code after this point expects it.
				blendDesc.RenderTarget[0].BlendEnable = TRUE;
				hr = resources->InitBlendState(nullptr, &blendDesc);

				if (g_bBloomGPUTimer)
				{
					g_BloomGPUTimer.End(context);

					GPUTimer::Stats stats;
					int tag;
					if (g_BloomGPUTimer.GetReport(5000, &stats, &tag))
					{
						log_debug("[DBG] [Bloom] GPU time: avg %0.3f ms, min %0.3f ms, max %0.3f ms, %d frames",
							stats.avgMs, stats.minMs, stats.maxMs, stats.numFrames);
						const double* section = stats.sectionAvgMs;
						log_debug("[DBG] [Bloom]   setup %0.3f, blur %0.3f, combine resolve %0.3f, combine %0.3f ms",
							section[BLOOM_TIMER_SETUP], section[BLOOM_TIMER_BLUR],
							section[BLOOM_TIMER_COMBINE_RESOLVE], section[BLOOM_TIMER_COMBINE]);
						// Shown for a bit longer than the reporting window so the message doesn't flicker
						DisplayTimedMessageV(6, 2, "Bloom GPU time: %0.3f ms", stats.avgMs);
					}
				}
				resources->EndAnnotatedEvent(); // Bloom

				// DEBUG
				/*if (g_iPresentCounter == 100 || g_bDumpBloomBuffers) {
					wchar_t filename[80];

					swprintf_s(filename, 80, L".\\_bloomMask-Final-%d.jpg", CaptureCounter);
					DirectX::SaveWICTextureToFile(context, resources->_bloomOutput1, GUID_ContainerFormatJpeg, filename);
					swprintf_s(filename, 80, L".\\_bloomMask-Final-%d.dds", CaptureCounter);
					DirectX::SaveDDSTextureToFile(context, resources->_bloomOutput1, filename);

					swprintf_s(filename, 80, L".\\_offscreenBuffer-Final-%d.jpg", CaptureCounter);
					DirectX::SaveWICTextureToFile(context, resources->_offscreenBuffer, GUID_ContainerFormatJpeg, filename);
					swprintf_s(filename, 80, L".\\_offscreenBuffer-Final-%d.dds", CaptureCounter);
					DirectX::SaveDDSTextureToFile(context, resources->_offscreenBuffer, filename);

					CaptureCounter++;
					g_bDumpBloomBuffers = false;
				}*/
				// DEBUG
			}

			// Draw the HUD
			/*
			if (bExteriorCamera && (g_bDynCockpitEnabled || g_bReshadeEnabled) &&
				g_iHUDOffscreenCommandsRendered && resources->_bHUDVerticesReady) 
			*/
			// For some reason we have to call this or the ESC menu will disappear...
			/*
			 * If the new Text renderer and Bloom are both enabled, then the following block will cause the landing
			 * sequence to freeze _and I don't know why!_, I suspect the ResolveSubResource from the _offscreenBuffer
			 * to the _backBuffer isn't working properly; but I don't see why that should be the case. So, instead of
			 * fixing that, I'm disabling this block when the player is in the hangar, the exterior camera is enabled,
			 * and the new 2D renderer is enabled.
			 */
			//if (!(*g_playerInHangar && bExteriorCamera))
			if (!(*g_playerInHangar && bExternalCamera && g_config.Text2DRendererEnabled)) 
			{
				// If we're not in external view, then clear everything we don't want to display from the HUD
				if (g_bDCEnabled && g_bDCApplyEraseRegionCommands && !bExternalCamera)
					ClearHUDRegions();

				// DTM's Yavin map exposed a weird bug when the next if() is enabled: if the XwingCockpit.dc file
				// doesn't match the XwingCockpit.opt, then we'll erase all HUD regions; but we will not render
				// any DC elements. Pressing ESC to see the menu while flying only shows a black screen. The black
				// screen goes away if we remove the next if:
				//if (num_regions_erased < MAX_DC_REGIONS - 1)
				// I don't know why; but if we call DrawHUDVertices, or if we enable AC, the problem goes away.
				// Looks like we need the state set by DrawHUDVertices() after all...
				// ... also: we need to call DrawHUDVertices to move the HUD regions anyway (but only if there
				// are any HUD regions that weren't erased!)
				// So, we're going to call DrawHUDVertices to set the state; but skip the Draw() calls if all
				// HUD regions were erased
				//DrawHUDVertices(num_regions_erased < MAX_DC_REGIONS - 1);

				// If we jump into hyperspace while the external camera is activated, the cockpit will be displayed
				// but bExternalCamera will remain true. When this happens, we won't capture the HUD background, because
				// we don't do that when the external camera is active. This places us in a weird situation, because
				// we have the HUD text, without background and the cockpit behind. Let's avoid displaying the HUD
				// altogether in this edge case
				if (!bExternalCamera || g_HyperspacePhaseFSM == HS_INIT_ST)
					DrawHUDVertices();
			}

			// I should probably render the laser pointer before the HUD; but if I do that, then the
			// HUD gets messed up. I guess I'm destroying the state somehow
			// Render the Laser Pointer for VR
			if (g_bActiveCockpitEnabled && g_bRendering3D && !PlayerDataTable[*g_playerIndex].Camera.ExternalCamera)
			{
				UINT vertexBufferStride = sizeof(D3DTLVERTEX), vertexBufferOffset = 0;
				RenderLaserPointer(&g_nonVRViewport, resources->_pixelShaderTexture, NULL, NULL, &vertexBufferStride, &vertexBufferOffset);
			}

			// 3D path final post-processing step. Copied from ReShade's Levels.fx
			if (g_bEnableLevelsShader) {
				RenderLevels();
			}
			
			if (g_bDumpLaserPointerDebugInfo)
				g_bDumpLaserPointerDebugInfo = false;

			// In the original code, the offscreenBuffer is resolved to the backBuffer
			//this->_deviceResources->_d3dDeviceContext->ResolveSubresource(this->_deviceResources->_backBuffer, 0, this->_deviceresources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);

			if (g_bDumpSSAOBuffers && !g_bAOEnabled) {
				log_debug("[DBG] SSAO Disabled. Dumping buffers");
				// If SSAO is OFF we would still like to dump some information.
				DirectX::SaveWICTextureToFile(context, resources->_offscreenBuffer, GUID_ContainerFormatJpeg,
					L"C:\\Temp\\_offscreenBuf.jpg");
				DirectX::SaveDDSTextureToFile(context, resources->_offscreenBufferAsInputBloomMask, L"C:\\Temp\\_bloomMask1.dds");
			}

			// Final _offscreenBuffer --> _backBuffer copy. The offscreenBuffer SHOULD CONTAIN the fully-rendered image at this point.
			if (g_bEnableVR) {
				if (g_bUseSteamVR) {
					/*
					// The new Metric VR reconstruction shouldn't need any barrel effect distortion 
					if (!g_bDisableBarrelEffect) {
						// Do the barrel effect (_offscreenBuffer -> _offscreenBufferPost)
						barrelEffectSteamVR();
						context->CopyResource(resources->_offscreenBuffer, resources->_offscreenBufferPost);
						context->CopyResource(resources->_offscreenBufferR, resources->_offscreenBufferPostR);
					}
					*/
					// Resize the buffer to be presented (_offscreenBuffer -> _steamVRPresentBuffer)
					// TODO: Compensate for the difference in aspect ratio between SteamVR's window
					//       and the actual window size on the screen.
					resizeForSteamVR(0, false);
					// Resolve steamVRPresentBuffer to backBuffer so that it gets presented on the screen
					context->ResolveSubresource(resources->_backBuffer, 0, resources->_steamVRPresentBuffer, 0, BACKBUFFER_FORMAT);
				} 
				else { // Direct SBS mode
					if (!g_bDisableBarrelEffect) {
						barrelEffect3D();
						if (g_b3DVisionEnabled) {
							// Resolve _vision3DPost, which is MSAA, into _vision3DNoMSAA. We can't resolve _vision3DPost directly
							// into _vision3DStaging because the flags used to create that last buffer won't allow it. So we need
							// this intermediate buffer (_vision3DNoMSAA) to help us get the data into the staging buffer.
							context->ResolveSubresource(resources->_vision3DNoMSAA, 0, resources->_vision3DPost, 0, BACKBUFFER_FORMAT);
							/*
							context->CopyResource(resources->_vision3DStaging, resources->_vision3DNoMSAA);
							// Add the 3D vision signature to _vision3DStaging
							Add3DVisionSignature();
							*/

							// The staging buffer now has the signature, we can copy it to the backbuffer
							D3D11_BOX box;
							box.left = 0; box.right = resources->_backbufferWidth;
							box.top = 0; box.bottom = resources->_backbufferHeight;
							box.front = 0; box.back = 1;
							context->CopySubresourceRegion(resources->_backBuffer, D3D11CalcSubresource(0, 0, 1), 0, 0, 0, resources->_vision3DNoMSAA, 0, &box);
							//context->CopySubresourceRegion(resources->_backBuffer, D3D11CalcSubresource(0, 0, 1), 0, 0, 0, resources->_vision3DStaging, 0, &box);
							// DEBUG: Just copy _vision3DPost to _offscreenBufferPost and resolve.
							//context->CopySubresourceRegion(resources->_offscreenBufferPost, D3D11CalcSubresource(0, 0, 1), 0, 0, 0, resources->_vision3DPost, 0, &box);
							//context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);

							if (g_bDumpSSAOBuffers) {
								log_debug("[DBG] [3DV] Dumping _vision3DNoMSAA...");
								//DirectX::SaveWICTextureToFile(context, resources->_vision3DPost, GUID_ContainerFormatPng, L"C:\\Temp\\_vision3DPost.png");
								DirectX::SaveDDSTextureToFile(context, resources->_vision3DNoMSAA, L"C:\\Temp\\_vision3DNoMSAA.dds");
								DirectX::SaveWICTextureToFile(context, resources->_vision3DNoMSAA, GUID_ContainerFormatPng, L"C:\\Temp\\_vision3DNoMSAA.png");
								//DirectX::SaveWICTextureToFile(context, resources->_vision3DStaging, GUID_ContainerFormatPng, L"C:\\Temp\\_vision3DStaging.png");
							}
						}
						else
							context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
					} else
						context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
				}
			}
			else { // Non-VR mode
				// D3D11CalcSubresource(0, 0, 1),
				context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBuffer, 0, BACKBUFFER_FORMAT);
				//context->CopyResource(resources->_offscreenBufferPost, resources->_offscreenBuffer);
				//context->ResolveSubresource(resources->_backBuffer, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
				//log_debug("[DBG] (%d) offscreenBuffer --> backBuffer", g_iPresentCounter);
				if (g_bDumpSSAOBuffers)
					DirectX::SaveDDSTextureToFile(context, resources->_backBuffer, L"C:\\Temp\\_backBuffer.dds");
			}

			if (g_bDumpSSAOBuffers)
			{
				ResetXWALightInfo();
				TagXWALights();
			}

			if (g_bDumpSSAOBuffers) 
			{
				// These values match MXvTED exactly:
				//short *POV_Y0 = (short *)(0x5BB480 + 0x238);
				//short *POV_Z0 = (short *)(0x5BB480 + 0x23A);
				//short *POV_X0 = (short *)(0x5BB480 + 0x23C);

				//*POV_X0 = 5; // This had no obvious effect

				// These are almost the same values as the above, as floats:
				// The difference is that Y has the sign inverted
				/*float *POV_X1 = (float *)(0x8B94E0 + 0x20D);
				float *POV_Y1 = (float *)(0x8B94E0 + 0x211);
				float *POV_Z1 = (float *)(0x8B94E0 + 0x215);*/

				//*POV_X1 = 5.0f; // This had no obvious effect

				// This is the same POV as the above; but Y is now -Y and it has been
				// transformed by the camera heading. So, this value changes depending
				// on the current orientation of the craft.
				// That's what Jeremy meant by "transform matrix in the MobileObject struct
				// (offset 0xC7)" <-- That's what I call the "Heading Matrix".
				// This transform matrix is *not* affected by the cockpit camera. It's just
				// the current heading.
				/*float *POV_X2 = (float *)(0x8B94E0 + 0x201);
				float *POV_Y2 = (float *)(0x8B94E0 + 0x205);
				float *POV_Z2 = (float *)(0x8B94E0 + 0x209);*/

				//log_debug("[DBG] [SHW] [POV] X0,Z0,Y0: %d, %d, %d", *g_POV_X0, *g_POV_Z0, *g_POV_Y0);
				//log_debug("[DBG] [SHW] [POV] X1,Z1,Y1: %f, %f, %f", *g_POV_X, *g_POV_Z, *g_POV_Y);
				//log_debug("[DBG] [POV] X2,Z2,Y2: %f, %f, %f", *POV_X2, *POV_Z2, *POV_Y2);

				/*
				DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferDynCockpit, GUID_ContainerFormatJpeg, L"c:\\temp\\_DC-FG-2.jpg");
				DirectX::SaveWICTextureToFile(context, resources->_offscreenBufferDynCockpitBG, GUID_ContainerFormatJpeg, L"c:\\temp\\_DC-BG-2.jpg");
				DirectX::SaveWICTextureToFile(context, resources->_DCTextMSAA, GUID_ContainerFormatJpeg, L"c:\\temp\\_DC-Text-2.jpg");
				*/
				//log_debug("[DBG] g_playerIndex: %d, objectIndex: %d, currentTarget: %d",
				//	*g_playerIndex, PlayerDataTable[*g_playerIndex].objectIndex, PlayerDataTable[*g_playerIndex].currentTargetIndex);
				//log_debug("[DBG] mapState: %d", PlayerDataTable[*g_playerIndex].mapState);
				// Read the int value at offset 0B54 in the player struct and compare it with the player object index
				//int *pEntry = (int *)(&PlayerDataTable[*g_playerIndex] + 0x0B54);
				//log_debug("[DBG] Focus idx: %d", PlayerDataTable[*g_playerIndex].cameraFG);

				//uint32_t hud_color = (*g_XwaFlightHudColor) & 0x00FFFFFF;
				// This will change the color of the HUD
				//*g_XwaFlightHudBorderColor = 0xffffb7d2;
				//*g_XwaFlightHudColor = 0xff805c69;
				//log_debug("[DBG] hud_color, border: 0x%x, inside: 0x%x", *g_XwaFlightHudBorderColor, *g_XwaFlightHudColor);
			}

			// RESET CONTROL VARS, FRAME COUNTERS, CLEAR VECTORS, RESET COUNTERS, ETC
			{
				g_iDrawCounter = 0; // g_iExecBufCounter = 0;
				g_iNonZBufferCounter = 0; g_iDrawCounterAfterHUD = -1;
				g_iFloatingGUIDrawnCounter = 0;
				g_bTargetCompDrawn = false;
				g_bPrevIsFloatingGUI3DObject = false;
				g_bIsFloating3DObject = false;
				g_bStartedGUI = false;
				g_bPrevStartedGUI = false;
				g_bIsScaleableGUIElem = false;
				g_bPrevIsScaleableGUIElem = false;
				g_bScaleableHUDStarted = false;
				g_bIsTrianglePointer = false;
				g_bLastTrianglePointer = false;
				g_iHUDOffscreenCommandsRendered = 0;
				g_bSkyBoxJustFinished = false;
				g_bPrevIsPlayerObject = false;
				g_bIsPlayerObject = false;
				g_bLastFrameWasExterior = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
				// Disable the Dynamic Cockpit whenever we're in external camera mode:
				//g_bDCManualActivate = !g_bLastFrameWasExterior;
				g_bDepthBufferResolved = false;
				g_bHyperspaceEffectRenderedOnCurrentFrame = false;
				g_bSwitchedToGUI = false;
				g_ShadertoyBuffer.SunFlareCount = 0;
				g_bHDRSunInView = false; // RenderDefaultBackground() sets it again
				g_bPrevIsTargetHighlighted = g_bIsTargetHighlighted;
				g_bIsTargetHighlighted = false;
				g_bExecuteBufferLock = false;
				g_bDCWasClearedOnThisFrame = false;
				g_bEdgeEffectApplied = false;
				g_TriangleCentroid.x = g_TriangleCentroid.y = -1.0f;
				g_iNumSunCentroids = 0; // Reset the number of sun centroids seen in this frame
				g_iReactorExplosionCount = 0;
				g_iD3DExecuteCounter = 0; // Reset the draw call counter for the D3DRendererHook
				g_bDefaultStarfieldRendered = false;
				g_bBackdropTransformCaptured = false;

				if (g_bDCEnabled && !g_DcEnergyBarData.bComputed && g_DcEnergyBarData.src_boxes.size() > 0)
				{
					g_DcEnergyBarData.ComputeDCEnergyBoxes();
				}

				if (*g_playerInHangar && !g_bPrevPlayerInHangar)
				{
					// Restore the cockpit if we just landed in the hangar and the flag is set.
					if (g_bResetCockpitDamageInHangar)
						g_bResetCockpitDamage = true;
				}
				// Reset the frame counter if we just exited the hangar
				if (!(*g_playerInHangar) && g_bPrevPlayerInHangar) {
					SetPresentCounter(0, 0);
					ResetXWALightInfo();
					log_debug("[DBG] EXITED HANGAR");
				}
				g_bPrevPlayerInHangar = *g_playerInHangar;
				// Force recomputation of y_center at the beginning of each match, or after exiting the hangar
				if (g_iPresentCounter == 5)
					g_bYCenterHasBeenFixed = false;

				if (g_bTriggerReticleCapture) {
					//DisplayBox("Reticle Limits: ", g_ReticleCenterLimits);
					log_debug("Reticle Centroid: %0.3f, %0.3f", g_ReticleCentroid.x, g_ReticleCentroid.y);
					g_bTriggerReticleCapture = false;
				}
				
				// Increase the post-hyperspace-exit frames; but only when we're in the right state:
				if (g_HyperspacePhaseFSM == HS_POST_HYPER_EXIT_ST)
					g_iHyperExitPostFrames++;
				else
					g_iHyperExitPostFrames = 0;
				// If we just rendered the first hyperspace frame, then it's safe to clear the aux buffer:
				if (g_bHyperspaceFirstFrame && !g_bClearedAuxBuffer) {
					float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
					g_bClearedAuxBuffer = true;
					context->ClearRenderTargetView(resources->_renderTargetViewPost, bgColor);
					context->ResolveSubresource(resources->_shadertoyAuxBuf, 0, resources->_offscreenBufferPost, 0, BACKBUFFER_FORMAT);
					if (g_bUseSteamVR)
						// Copy right eye subresource onto right eye just for clearing
						context->CopySubresourceRegion(resources->_shadertoyAuxBuf, D3D11CalcSubresource(0, 1, 1),
							0, 0, 0, resources->_shadertoyAuxBuf, D3D11CalcSubresource(0, 0, 1),NULL);
				}
				g_bHyperspaceFirstFrame = false;
				g_bHyperHeadSnapped = false;
				//*g_playerInHangar = 0;
				if (g_bDumpSSAOBuffers)
					g_bDumpSSAOBuffers = false;
				//if (g_bDumpOptNodes)
				//	g_bDumpOptNodes = false;

				// Reset the laser pointer intersection
				if (g_bActiveCockpitEnabled) {
					g_bPrevHoveringOnActiveElem[0] = g_LaserPointerBuffer.bHoveringOnActiveElem[0];
					g_bPrevHoveringOnActiveElem[1] = g_LaserPointerBuffer.bHoveringOnActiveElem[1];
					g_LaserPointerBuffer.bIntersection[0] = 0;
					g_LaserPointerBuffer.bIntersection[1] = 0;
					g_LaserPointerBuffer.bHoveringOnActiveElem[0] = 0;
					g_LaserPointerBuffer.bHoveringOnActiveElem[1] = 0;
					g_fBestIntersectionDistance[0] = FLT_MAX;
					g_fBestIntersectionDistance[1] = FLT_MAX;
					g_iBestIntersTexIdx[0] = -1;
					g_iBestIntersTexIdx[1] = -1;
					g_enable_ac_debug = false;
				}

				// Clear the laser list for the next frame
				if (g_bEnableLaserLights) {
					g_LaserList.clear();
					// If the headlights are ON, let's add one light right away near the cockpit's center:
					//if (g_bEnableHeadLights)
					//	g_LaserList.insert(g_HeadLightsPosition, g_HeadLightsColor);
				}

				// Select other alternate explosions if none were displayed
				if (!g_bExplosionsDisplayedOnCurrentFrame &&
					g_iPresentCounter % 300 == 0 /* Shuffle every 5 seconds (assuming 60fps) */)
				{
					for (int i = 0; i < MAX_XWA_EXPLOSIONS; i++) {
						// There's MAX_ALT_EXPLOSIONS to choose from plus the original version, so in reality, we have
						// MAX_ALT_EXPLOSIONS + 1 choices
						int rand_choice = rand() % (MAX_ALT_EXPLOSIONS + 1);
						// rand_choice goes from 0 to MAX_ALT_EXPLOSIONS, but we need it to be in the range
						// -1 .. MAX_ALT_EXPLOSIONS - 1, so we use rand_choice - 1
						g_AltExplosionSelector[i] = rand_choice - 1;
					}
				}
				g_bExplosionsDisplayedOnCurrentFrame = false;
			}

			// Apply the custom FOV
			// I tried applying these settings on DLL load, and on the first draw call in Execute(); but they didn't work.
			// Apparently I have to wait until the first frame is fully executed in order to apply the custom FOV
			if (!g_bCustomFOVApplied) {
				log_debug("[DBG] [FOV] [Flip] Applying Custom FOV.");

				switch (g_CurrentFOVType) {
				case GLOBAL_FOV:
					// Loads Focal_Length.cfg and applies the FOV using ApplyFocalLength()
					log_debug("[DBG] [FOV] [Flip] GLOBAL_FOV Loading Focal_Length.cfg");
					if (!LoadFocalLength()) {
						if (g_bEnableVR) {
							// We couldn't load the custom FOV and we're running in VR mode, let's apply
							// the current VR FOV...
							ApplyFocalLength(RealVertFOVToRawFocalLength(g_fVR_FOV));
							// ... and save it
							SaveFocalLength();
						}
						else {
							// We couldn't load the focal length and we're not running in VR mode.
							// We still need to compute the FOVscale and y_center:
							ComputeHyperFOVParams();
						}
					}
					// else: LoadFocalLength calls ApplyFocalLength, which in turn calls ComputeHyperFOVParams, which is
					// where we compute y_center and FOVscale, so we're good.
					break;
				case XWAHACKER_FOV:
					// If the current ship's DC file has a focal length, apply it:
					if (g_fCurrentShipFocalLength > 0.0f) {
						log_debug("[DBG] [FOV] [Flip] XWAHACKER_FOV Applying DC REGULAR Focal Length: %0.3f", g_fCurrentShipFocalLength);
						ApplyFocalLength(g_fCurrentShipFocalLength);
					}
					else {
						// Loads Focal_Length.cfg and applies the FOV using ApplyFocalLength()
						log_debug("[DBG] [FOV] [Flip] XWAHACKER_FOV Loading Focal_Length.cfg");
						LoadFocalLength();
					}
					break;
				case XWAHACKER_LARGE_FOV:
					// If the current ship's DC file has a focal length, apply it:
					if (g_fCurrentShipLargeFocalLength > 0.0f) {
						log_debug("[DBG] [FOV] [Flip] XWAHACKER_LARGE_FOV Applying DC LARGE Focal Length: %0.3f", g_fCurrentShipLargeFocalLength);
						ApplyFocalLength(g_fCurrentShipLargeFocalLength);
					}
					else {
						// Loads Focal_Length.cfg and applies the FOV using ApplyFocalLength()
						log_debug("[DBG] [FOV] [Flip] XWAHACKER_LARGE_FOV Loading Focal_Length.cfg");
						LoadFocalLength();
					}
					break;
				} // switch

				g_bCustomFOVApplied = true; // Becomes false in OnSizeChanged()
				g_bCustomFOVReady = true;
				ComputeHyperFOVParams();
			}

			// Reapply the MetricRec constants if necessary
			//if (g_bMetricParamsNeedReapply)
			{
				const bool bExternalView = (g_playerIndex == nullptr) ? false : PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
				const float y_center = g_MetricRecCBuffer.mr_y_center;
				// In external view, we need to set y_center to 0, or the background will "swim".
				// In cockpit view, we must use mr_y_center. Either way, we store the current value
				// before modifying it, and then we restore it at the end.
				g_MetricRecCBuffer.mr_y_center = bExternalView ? 0.0f : y_center;
				// This probably is a good place to set the VS constant buffer:
				resources->InitVSConstantBufferMetricRec(resources->_metricRecVSConstantBuffer.GetAddressOf(), &g_MetricRecCBuffer);
				// TODO: Do we need this CB in the pixel shaders? Maybe if we replace the Shadertoy CB settings...
				resources->InitPSConstantBufferMetricRec(resources->_metricRecPSConstantBuffer.GetAddressOf(), &g_MetricRecCBuffer);
				//log_debug("[DBG] Reapplied MetricRec CBs");
				g_MetricRecCBuffer.mr_y_center = y_center;
				g_bMetricParamsNeedReapply = false;
			}
			// Reset the Reticle Centroid *after* it has been used by ComputeHyperFOVParams
			g_ReticleCentroid.set(-1.0f, -1.0f);

//#define HYPER_OVERRIDE 1
//#ifdef HYPER_OVERRIDE
			//g_fHyperTimeOverride += 0.025f;
			if (g_bHyperDebugMode) {
				//g_fHyperTimeOverride = 1.0f;
				g_fHyperTimeOverride = 2.0f;
				if (g_fHyperTimeOverride > 2.0f) // Use 2.0 for entry, 4.0 for tunnel, 2.0 for exit, 1.5 for post-hyper-exit
					g_fHyperTimeOverride = 0.0f;
			}
			/*
			// Update the state
			if (g_fHyperTimeOverride >= 2.0f)
				g_iHyperStateOverride = 3; // HYPER_EXIT
			else
				g_iHyperStateOverride = 4; // POST_HYPER_EXIT
			*/
//#endif

			// Resolve the Dynamic Cockpit FG, BG and Text buffers.
			// This step has to be done here, after we clear the HUD regions, or we'll erase
			// the contents of these buffers for the next frame
			// g_bDynCockpitEnabled is now always true, so the following conditional
			// is true all the time:
			//if (g_bDynCockpitEnabled || g_bReshadeEnabled || g_config.Text2DRendererEnabled)
			{
				// We don't Resolve() the DC buffer here when rending the map in VR mode. We defer
				// that operation until the HUD is rendered.
				if (!g_bUseSteamVR || !g_bMapMode)
				{
					context->ResolveSubresource(_deviceResources->_offscreenAsInputDynCockpit,
						0, _deviceResources->_offscreenBufferDynCockpit, 0, BACKBUFFER_FORMAT);
					context->ResolveSubresource(_deviceResources->_offscreenAsInputDynCockpitBG,
						0, _deviceResources->_offscreenBufferDynCockpitBG, 0, BACKBUFFER_FORMAT);
					context->ResolveSubresource(_deviceResources->_DCTextAsInput,
						0, _deviceResources->_DCTextMSAA, 0, BACKBUFFER_FORMAT);

					// Apply the Edge Detector effect to the DC foreground texture
					if (g_bEdgeDetectorEnabled && g_bRendering3D && !g_bEdgeEffectApplied)
						RenderEdgeDetector();
				}

				/*
				// Should this block be here? This fixes the HUD not getting cleared when the new 2D Renderer
				// Is enabled; but it breaks when it isn't
				float bgColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				context->ClearRenderTargetView(resources->_renderTargetViewDynCockpit, bgColor);
				context->ClearRenderTargetView(resources->_renderTargetViewDynCockpitBG, bgColor);
				context->ClearRenderTargetView(resources->_DCTextRTV, bgColor);
				*/
				//log_debug("[DBG] Resolve DC RTVs.");

				/*static bool bDump = true;
				if (g_iPresentCounter == 100 && bDump) {
					DirectX::SaveWICTextureToFile(context, resources->_offscreenAsInputDynCockpit, GUID_ContainerFormatPng,
						L"C:\\Temp\\_DC-FG.png");
					DirectX::SaveWICTextureToFile(context, resources->_offscreenAsInputDynCockpitBG, GUID_ContainerFormatPng,
						L"C:\\Temp\\_DC-BG.png");
					bDump = false;
				}*/
			}

			/*
			// Clear the Shadow Map buffers
			if (bHyperspaceFirstFrame && g_ShadowMapping.Enabled) {
				context->ClearDepthStencilView(resources->_shadowMapDSV, D3D11_CLEAR_DEPTH, 1.0f, 0);
			}
			*/

#ifdef DBG_VR
			if (g_bStart3DCapture && !g_bDo3DCapture) {
				g_bDo3DCapture = true;
			}
			else if (g_bStart3DCapture && g_bDo3DCapture) {
				g_bDo3DCapture = false;
				g_bStart3DCapture = false;
				fclose(g_HackFile);
				g_HackFile = NULL;
			}
#endif

			// Submit images to SteamVR
			if (g_bUseSteamVR) {
				//if (!g_pHMD->GetTimeSinceLastVsync(&seconds, &frame))
				//	log_debug("[DBG] No Vsync info available");
				vr::EVRCompositorError error = vr::VRCompositorError_None;
				vr::Texture_t leftEyeTexture;
				vr::Texture_t rightEyeTexture;

				leftEyeTexture = { this->_deviceResources->_offscreenBuffer.Get(), vr::TextureType_DirectX, vr::ColorSpace_Auto };
				rightEyeTexture = { this->_deviceResources->_offscreenBuffer.Get(), vr::TextureType_DirectX, vr::ColorSpace_Auto };

				//log_debug("[DBG] Submit 3D");
				error = g_pVRCompositor->Submit(vr::Eye_Left, &leftEyeTexture);
				error = g_pVRCompositor->Submit(vr::Eye_Right, &rightEyeTexture);
			}

			// We're about to switch to 3D rendering.
			// * Update the hyperspace FSM if necessary
			// * Apply custom HUD colors
			if (!g_bRendering3D) {
				// We were presenting 2D content and now we're about to show 3D content. If we were in
				// hyperspace, we might need to reset the hyperspace FSM and restore any settings we
				// changed previously
				if (g_HyperspacePhaseFSM != HS_INIT_ST && PlayerDataTable[*g_playerIndex].hyperspacePhase == 0) {
					if (g_HyperspacePhaseFSM == HS_HYPER_TUNNEL_ST) {
						// Restore the previous color of the lights
						for (int i = 0; i < 2; i++) {
							memcpy(&g_LightVector[i], &g_TempLightVector[i], sizeof(Vector4));
							memcpy(&g_LightColor[i], &g_TempLightColor[i], sizeof(Vector4));
						}
					}
					g_bHyperspaceLastFrame = (g_HyperspacePhaseFSM == HS_HYPER_EXIT_ST);
					g_HyperspacePhaseFSM = HS_INIT_ST;
				}

				ApplyCustomHUDColor();

				if (g_bUseSteamVR) {
					g_pVROverlay->HideOverlay(g_VR2Doverlay);
					g_pVRCompositor->FadeToColor(0.2f, 0.0f, 0.0f, 0.0f, 0.0f, false);
				}
			}
			// Make sure the hyperspace effect is off if we're back in the hangar. This is necessary to fix
			// the Holdo bug (but more changes may be needed).
			if (*g_playerInHangar)
				g_HyperspacePhaseFSM = HS_INIT_ST;
			// We're about to show 3D content, so let's set the corresponding flag
			g_bRendering3D = true;
			SetPresentCounter(g_iPresentCounter + 1, 0);

			if (g_iDelayedDumpDebugBuffers) {
				g_iDelayedDumpDebugBuffers--;
				if (g_iDelayedDumpDebugBuffers == 0)
					g_bDumpSSAOBuffers = true;
			}

			// This is Jeremy's code:
			//if (FAILED(hr = this->_deviceResources->_swapChain->Present(g_config.VSyncEnabled ? 1 : 0, 0)))
			// For VR, we probably want to disable VSync to get as much frames a possible:
			//if (FAILED(hr = this->_deviceResources->_swapChain->Present(0, 0)))
			bool bEnableVSync = g_config.VSyncEnabled;
			if (*g_playerInHangar)
				bEnableVSync = g_config.VSyncEnabledInHangar;
			// If SteamVR is on, we do NOT want to do VSync with the monitor as well: that'll kill the performance.
			if (g_bUseSteamVR)
				bEnableVSync = false;
			log_debug_vr_reset();
			// Doing Present(1, 0) limits the framerate to 30fps, without it, it can go up to 60; but usually
			// stays around 45 in my system
			//log_debug("[DBG] ******************* PRESENT 3D");
			ClearTextureBuffers();
			DetectMissionRestart();
			// The frame profiler starts as EnableFrameProfiler says (ddraw.cfg); Ctrl+Alt+Y toggles it
			static bool s_frameProfilerInit = false;
			if (!s_frameProfilerInit)
			{
				g_FrameProfiler.requestedMode = g_config.FrameProfilerMode;
				s_frameProfilerInit = true;
			}
			g_FrameProfiler.PresentBegin(this->_deviceResources->_d3dDevice, this->_deviceResources->_d3dDeviceContext);
			hr = this->_deviceResources->_swapChain->Present(bEnableVSync ? 1 : 0,
				this->_deviceResources->GetPresentFlags(bEnableVSync ? 1 : 0));
			// The frame profiler's frame ends here (EnableFrameProfiler, Ctrl+Alt+Y)
			g_FrameProfiler.PresentEnd(this->_deviceResources->_d3dDevice, this->_deviceResources->_d3dDeviceContext);
			UpdateFpsCounter();
			if (FAILED(hr))
			{
				static bool messageShown = false;
				log_debug("[DBG] Present 3D failed, hr: 0x%x", hr);
				if (!messageShown)
				{
					MessageBox(nullptr, _com_error(hr).ErrorMessage(), __FUNCTION__, MB_ICONERROR);
				}
				messageShown = true;
				hr = DDERR_SURFACELOST;
			}
			// We may still need the PostPresentHandoff here...
			if (g_bUseSteamVR && g_bTogglePostPresentHandoff) {
				g_pVRCompositor->PostPresentHandoff();
			}
		}
		else
		{
			hr = DD_OK;
		}
		this->_deviceResources->EndAnnotatedEvent();
		return hr;
	}

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	_deviceResources->EndAnnotatedEvent();
	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetAttachedSurface(
	LPDDSCAPS lpDDSCaps,
	LPDIRECTDRAWSURFACE FAR *lplpDDAttachedSurface
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	if (lpDDSCaps == nullptr)
	{
#if LOGGER
		str.str("\tDDERR_INVALIDPARAMS");
		LogText(str.str());
#endif

		return DDERR_INVALIDPARAMS;
	}

	if (lpDDSCaps->dwCaps & DDSCAPS_BACKBUFFER)
	{
		if (!this->_hasBackbufferAttached)
		{
#if LOGGER
			str.str("\tDDERR_INVALIDOBJECT");
			LogText(str.str());
#endif

			return DDERR_INVALIDOBJECT;
		}

		*lplpDDAttachedSurface = this->_backbufferSurface;
		this->_backbufferSurface->AddRef();

#if LOGGER
		str.str("");
		str << "\tBackbufferSurface\t" << *lplpDDAttachedSurface;
		LogText(str.str());
#endif

		return DD_OK;
	}

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetBltStatus(
	DWORD dwFlags
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetCaps(
	LPDDSCAPS lpDDSCaps
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetClipper(
	LPDIRECTDRAWCLIPPER FAR *lplpDDClipper
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetColorKey(
	DWORD dwFlags,
	LPDDCOLORKEY lpDDColorKey
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetDC(
	HDC FAR *lphDC
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	if (lphDC)
	{
		PrimaryDC* pDC = (PrimaryDC*)lphDC;

		if (g_bUseSteamVR)
		{
			// For the HD Concourse, we need to specify HD width/height or else
			// the resulting image will be cropped
			pDC->width = HD_CONCOURSE_WIDTH;
			pDC->height = HD_CONCOURSE_HEIGHT;
		}
		else
		{
			pDC->width = this->_deviceResources->_backbufferWidth;
			pDC->height = this->_deviceResources->_backbufferHeight;
		}
		pDC->displayWidth = this->_deviceResources->_displayWidth;
		pDC->displayHeight = this->_deviceResources->_displayHeight;
		pDC->aspectRatioPreserved = g_config.AspectRatioPreserved;
		pDC->d2d1Factory = this->_deviceResources->_d2d1Factory;
		// FX ddraw version:
		pDC->d2d1RenderTarget = this->_deviceResources->_d2d1OffscreenRenderTarget;
		// Golden ddraw version:
		//pDC->d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		pDC->d2d1DrawingStateBlock = this->_deviceResources->_d2d1DrawingStateBlock;
		pDC->dwriteFactory = this->_deviceResources->_dwriteFactory;
		pDC->d3d11RenderTargetView = (g_bUseSteamVR && g_config.HDConcourseEnabled) ?
			pDC->d3d11RenderTargetView = this->_deviceResources->_renderTargetViewHd :
			pDC->d3d11RenderTargetView = this->_deviceResources->_renderTargetView;
		pDC->d3d11Device = this->_deviceResources->_d3dDevice;
		pDC->d3d11DeviceContext = this->_deviceResources->_d3dDeviceContext;
		pDC->dxgiSwapChain = this->_deviceResources->_swapChain;
	}

	return DD_OK;
}

HRESULT PrimarySurface::GetFlipStatus(
	DWORD dwFlags
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetOverlayPosition(
	LPLONG lplX,
	LPLONG lplY
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetPalette(
	LPDIRECTDRAWPALETTE FAR *lplpDDPalette
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetPixelFormat(
	LPDDPIXELFORMAT lpDDPixelFormat
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::GetSurfaceDesc(
	LPDDSURFACEDESC lpDDSurfaceDesc
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	if (lpDDSurfaceDesc == nullptr)
	{
#if LOGGER
		str.str("\tDDERR_INVALIDPARAMS");
		LogText(str.str());
#endif

		return DDERR_INVALIDPARAMS;
	}

	*lpDDSurfaceDesc = {};
	lpDDSurfaceDesc->dwSize = sizeof(DDSURFACEDESC);
	lpDDSurfaceDesc->dwFlags = DDSD_CAPS | DDSD_PIXELFORMAT | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH;
	lpDDSurfaceDesc->ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_VIDEOMEMORY;
	lpDDSurfaceDesc->ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
	lpDDSurfaceDesc->ddpfPixelFormat.dwFlags = DDPF_RGB;
	lpDDSurfaceDesc->ddpfPixelFormat.dwRGBBitCount = 16;
	lpDDSurfaceDesc->ddpfPixelFormat.dwRBitMask = 0xF800;
	lpDDSurfaceDesc->ddpfPixelFormat.dwGBitMask = 0x7E0;
	lpDDSurfaceDesc->ddpfPixelFormat.dwBBitMask = 0x1F;
	lpDDSurfaceDesc->dwHeight = this->_deviceResources->_displayHeight;
	lpDDSurfaceDesc->dwWidth = this->_deviceResources->_displayWidth;
	lpDDSurfaceDesc->lPitch = this->_deviceResources->_displayWidth * 2;

#if LOGGER
	str.str("");
	str << "\t" << tostr_DDSURFACEDESC(lpDDSurfaceDesc);
	LogText(str.str());
#endif

	return DD_OK;
}

HRESULT PrimarySurface::Initialize(
	LPDIRECTDRAW lpDD,
	LPDDSURFACEDESC lpDDSurfaceDesc
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::IsLost()
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::Lock(
	LPRECT lpDestRect,
	LPDDSURFACEDESC lpDDSurfaceDesc,
	DWORD dwFlags,
	HANDLE hEvent
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::ReleaseDC(
	HDC hDC
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::Restore()
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::SetClipper(
	LPDIRECTDRAWCLIPPER lpDDClipper
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::SetColorKey(
	DWORD dwFlags,
	LPDDCOLORKEY lpDDColorKey
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::SetOverlayPosition(
	LONG lX,
	LONG lY
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::SetPalette(
	LPDIRECTDRAWPALETTE lpDDPalette
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::Unlock(
	LPVOID lpSurfaceData
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::UpdateOverlay(
	LPRECT lpSrcRect,
	LPDIRECTDRAWSURFACE lpDDDestSurface,
	LPRECT lpDestRect,
	DWORD dwFlags,
	LPDDOVERLAYFX lpDDOverlayFx
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::UpdateOverlayDisplay(
	DWORD dwFlags
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	auto& resources = this->_deviceResources;
	auto& context = resources->_d3dDeviceContext;

	/* Display VR movies in SteamVR */
	if (g_bUseSteamVR && g_pSharedDataTgSmush != nullptr &&
		g_pSharedDataTgSmush->videoFrameIndex > 0)
	{
		// Create or resize the TgSmush texture. If we already created this texture and there's
		// no change in dimensions, CreateTgSmushTexture() will do nothing.
		resources->CreateTgSmushTexture(g_pSharedDataTgSmush->videoFrameWidth, g_pSharedDataTgSmush->videoFrameHeight);

		if (resources->_tgSmushTex != nullptr && g_VR2Doverlay != vr::k_ulOverlayHandleInvalid)
		{
			static int lastFrameRendered = -1;
			vr::Texture_t overlay_texture;

			// Avoid mapping the resource if the frame hasn't changed.
			if (lastFrameRendered != g_pSharedDataTgSmush->videoFrameIndex) {
				D3D11_MAPPED_SUBRESOURCE map;
				HRESULT hr = context->Map(resources->_tgSmushTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
				if (SUCCEEDED(hr)) {
					uint32_t size = g_pSharedDataTgSmush->videoFrameWidth * g_pSharedDataTgSmush->videoFrameHeight * 4;
					// Copy the data from TgSmush into this texture
					memcpy(map.pData, g_pSharedDataTgSmush->videoDataPtr, size);
					//memcpy(map.pData, g_pSharedDataTgSmush->videoDataPtr, g_pSharedDataTgSmush->videoDataLength);
					context->Unmap(resources->_tgSmushTex, 0);
				}
				lastFrameRendered = g_pSharedDataTgSmush->videoFrameIndex;
			}

			overlay_texture.eType = vr::TextureType_DirectX;
			overlay_texture.eColorSpace = vr::ColorSpace_Auto;
			overlay_texture.handle = resources->_tgSmushTex;
			// Fade compositor to black while the overlay is shown and we are not rendering the 3D scene.
			g_pVRCompositor->FadeToColor(0.1f, 0.0f, 0.0f, 0.0f, 1.0f, false);
			g_pVROverlay->SetOverlayTexture(g_VR2Doverlay, &overlay_texture);
			// Let's make movies larger than the regular 2D overlay:
			//g_pVROverlay->SetOverlayWidthInMeters(g_VR2Doverlay, 10.0f);
			g_pVROverlay->ShowOverlay(g_VR2Doverlay); // Movies (?)

			// Movies already have the right aspect ratio, here we just make sure it's not modified:
			g_pVROverlay->SetOverlayTexelAspect(g_VR2Doverlay, 1.0f);
		}
		return DD_OK;
	}		

#if LOGGER
	str.str("\tDDERR_UNSUPPORTED");
	LogText(str.str());
#endif

	return DDERR_UNSUPPORTED;
}

HRESULT PrimarySurface::UpdateOverlayZOrder(
	DWORD dwFlags,
	LPDIRECTDRAWSURFACE lpDDSReference
	)
{
#if LOGGER
	std::ostringstream str;
	str << this << " " << __FUNCTION__;
	LogText(str.str());
#endif

	this->_deviceResources->_d3dDeviceContext->ResolveSubresource(this->_deviceResources->_backBuffer, 0, this->_deviceResources->_offscreenBuffer, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
	this->_deviceResources->_swapChain->Present(1, 0);

	return DD_OK;
}

ComPtr<IDWriteTextFormat> textFormats[3];
int fontSizes[] = { 12, 16, 10 };
D2D1_POINT_2F origin;
IDWriteFactory* pDWriteFactory_;
ID2D1Factory* pD2DFactory_;
ComPtr<IDWriteTextLayout> layouts[381];
ComPtr<ID2D1SolidColorBrush> brushes[32];
int brushColors[32] = {};
bool font_initialized = false;

/*
  Computes the width of the given message. Use this function before adding messages to be
  displayed.
 */
short ComputeMsgWidth(char* str, int font_size_index) {
	int x = 0;
	if (!font_initialized)
		return x;

	unsigned char* fontWidths[] = { (unsigned char*)0x007D4C80, (unsigned char*)0x007D4D80, (unsigned char*)0x007D4E80 };
	for (int i = 0; str[i]; i++)
		x += fontWidths[font_size_index][(uint8_t)str[i]];
	return x;
}

/*
  Adds the given text to the buffer that is used by RenderText to display messages.
  This function requires Jeremy's new Text Renderer to work.

  font_size_index must be an integer in the range 0..2
		index 0: small
		index 1: regular
		index 2: smallest

  color is in 0xRRGGBB format.

  x,y must be in in-game coordinates

  returns the x coordinate after the last char rendered
 */
short DisplayText(char* str, int font_size_index, short x, short y, uint32_t color) {
	if (!font_initialized)
		return x;

	// There are 3 font sizes (see the fontSizes global definition): 12, 16, 10
	int fontSize = fontSizes[font_size_index];
	// In XwaDrawTextHook, the fontWidths are populated using DWRITE_TEXT_METRICS and other variables.
	// Here we can just use the values computed by the hook.
	// Otherwise we would need to do the following for every ASCII char:
	/*
		DWRITE_TEXT_METRICS textMetrics;
		int layoutIndex = index * 256 + (int)character;
		s_textLayouts[layoutIndex]->GetMetrics(&textMetrics);
		w = (short)textMetrics.width;
		h = (short)textMetrics.height;
	*/
	unsigned char* fontWidths[] = { (unsigned char*)0x007D4C80, (unsigned char*)0x007D4D80, (unsigned char*)0x007D4E80 };
	XwaText xwaText;

	// Common attributes for all the chars in the string
	xwaText.color = color;
	xwaText.fontSize = fontSize;

	for (int i = 0; str[i]; i++) {
		char c = str[i];
		//RenderCharHook(x, y, 0, fontSize, c, color);

		// To speed things up a little bit, I'm not calling RenderCharHook here. Instead
		// I'm inserting the text directly into g_xwa_text. However, the code below should
		// follow RenderCharHook.
		xwaText.positionX = x;
		xwaText.positionY = y;
		xwaText.textChar = c;
		g_xwa_text.push_back(xwaText);

		x += fontWidths[font_size_index][(uint8_t)c];
	}
	return x;
}

/*
  Adds centered text at the given vertical position.
  Returns the x coordinate where the next char can be placed
 */
short DisplayCenteredText(char* str, int font_size_index, short y, uint32_t color) {
	short width = ComputeMsgWidth(str, font_size_index);
	short x = (short)(g_fCurInGameWidth / 2.0f) - width / 2;
	return DisplayText(str, font_size_index, x, y, color);
}

/*
  Adds a timed message in one of the 3 available slots, overwriting and reseting
  the timer on whatever is in that slot. The hard-coded values are screen-height
  relative and seem to work fine across different resolutions.
 */
void DisplayTimedMessage(uint32_t seconds, int row, const char* msg) {
	// g_TimedMessages only has MAX_TIMED_MESSAGES rows
	if (row < 0 || row >= MAX_TIMED_MESSAGES)
		return;
	short y_pos = (short)(g_fCurInGameHeight * (0.189f + 0.05f * row));
	g_TimedMessages[row].SetMsg(msg, seconds, y_pos, FONT_LARGE_IDX, FONT_BLUE_COLOR);
}

uint32_t EnhanceTextColor(uint32_t col)
{
	Vector3 C = {
		(float)((col >> 16) & 0xFF),
		(float)((col >>  8) & 0xFF),
		(float)((col >>  0) & 0xFF)
	};
	// Compute lightness (value):
	float val = C.dot(Vector3(0.333f, 0.333f, 0.333f));
	Vector3 V = { val, val, val };
	// Approx and increase saturation (the difference between gray and this color)
	Vector3 Diff = 1.30f * (C - V);
	// Increase the brightness:
	C = 1.30f * (V + Diff);
	C.x = max(0, min(255.0f, C.x));
	C.y = max(0, min(255.0f, C.y));
	C.z = max(0, min(255.0f, C.z));
	col = 0xFF000000 |
		(uint32_t)(C.x) << 16 |
		(uint32_t)(C.y) <<  8 |
		(uint32_t)(C.z);
	return col;
}

/// <summary>
/// Extract DC strings from the contents of g_xwa_text by comparing the coords of each char
/// against the DC source regions. The output is stored in g_EnhancedHUDData.
/// </summary>
void PrimarySurface::ExtractDCText()
{
	if (!g_bRendering3D)
		return;

	const bool bExternalCamera = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	static int postExternalCameraCounter = 0;
	static int postHangarFrameCounter = 0;

	if (postHangarFrameCounter == PLAYERDATATABLE_MIN_SAFE_FRAME ||
		postExternalCameraCounter == PLAYERDATATABLE_MIN_SAFE_FRAME)
	{
		DCResetSubRegions();
	}

	if (*g_playerInHangar)
	{
		postHangarFrameCounter = 0;
		return;
	}
	else
	{
		postHangarFrameCounter++;
	}

	if (bExternalCamera)
	{
		postExternalCameraCounter = 0;
	}
	else
	{
		postExternalCameraCounter++;
	}

	const bool isProvingGround  = *(unsigned char*)(0x08053E0 + 0x05) != 0;
	unsigned char* fontWidths[] = { (unsigned char*)0x007D4C80, (unsigned char*)0x007D4D80, (unsigned char*)0x007D4E80 };
	static   short s_rowSize    = (short)(0.0185f * g_fCurInGameHeight);
	static   float s_lastInGameWidth = 0, s_lastInGameHeight = 0;
	//static   int   s_fontSizes[3] = { 12, 16, 10 };

	// g_bRecomputeFontHeights is set to true on OnSizeChanged(), causing the font heights to be
	// recomputed. The first step happens in RenderText(), where screen-heights are computed. The
	// second step happens here, where we convert screen heights to in-game heights:
	if (g_bRecomputeFontHeights)
	{
		for (int index = 0; index < 3; index++)
		{
			float x, y0, y1;
			ScreenCoordsToInGame(g_fCurScreenWidth, g_fCurScreenHeight, &x, &y0);
			ScreenCoordsToInGame(g_fCurScreenWidth, g_fCurScreenHeight + g_screenFontHeights[index], &x, &y1);
			g_inGameFontHeights[index] = y1 - y0 + 1;
		}
		// As soon as in-game heights are computed, we're done:
		g_bRecomputeFontHeights = false;
	}

	g_EnhancedHUDData.sName    = "";
	g_EnhancedHUDData.sTime    = "";
	g_EnhancedHUDData.sTmp     = ""; // This is used to temporaily store the name of the craft (it's two rows)
	g_EnhancedHUDData.sTgtShds = "";
	g_EnhancedHUDData.sTgtHull = "";
	g_EnhancedHUDData.sTgtSys  = "";
	g_EnhancedHUDData.sTgtDist = "";
	g_EnhancedHUDData.sSubCmp  = "";
	g_EnhancedHUDData.sCargo   = "";

	g_EnhancedHUDData.sShieldsFwd = "";
	g_EnhancedHUDData.sShieldsBck = "";
	g_EnhancedHUDData.sShipName   = "";
	g_EnhancedHUDData.sMissiles   = "";
	g_EnhancedHUDData.sSpeed      = "";
	g_EnhancedHUDData.sChaff      = "";
	g_EnhancedHUDData.sMissilesMis = "";

	g_EnhancedHUDData.tgtShds = -1;
	g_EnhancedHUDData.tgtHull = -1;
	g_EnhancedHUDData.tgtSys  = -1;
	g_EnhancedHUDData.tgtDist = -1.0f;
	g_EnhancedHUDData.primMsls[0] = -1;
	g_EnhancedHUDData.primMsls[1] = -1;

	uint32_t nameColors[4] = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };
	int      nameColorIdx  = -1, nameColorPosY = -1;
	bool     bNameCaptured = false;

	// These are indices of dcSrcRegions:
	constexpr int TGT_NAME_IDX  = 0;
	constexpr int SHD_IDX       = 1;
	constexpr int HULL_IDX      = 2;

	constexpr int SYS_IDX       = 3;
	constexpr int DIST_IDX      = 4;
	constexpr int SUBCMP_IDX    = 5;

	constexpr int CARGO_IDX     = 6;

	constexpr int SHD_FWD_IDX   = 7;
	constexpr int SHD_BCK_IDX   = 8;
	constexpr int SHIP_NAME_IDX = 9;
	constexpr int MISSILES_IDX  = 10;
	constexpr int SPEED_IDX     = 11;
	constexpr int CHAFF_IDX     = 12;
	constexpr int TIME_IDX      = 13;
	constexpr int MISSILES_MIS_IDX = 14;

	constexpr int MAX_IDX = 15;

	// This Finite State Machine is used to parse the missile count and make
	// two bounding boxes.
	int mslsFSM = 0;
	static Box  s_boxes[MAX_IDX] = {};
	static bool s_boxesComputed[MAX_IDX] = {
		false, false, false,
		false, false, false,
		false,
		false, false, false,
		false, false, false,
		false, false,
	};
	static int s_numComputedBoxes    = 0;
	const  int dcSrcRegions[MAX_IDX] = {
		TARGETED_OBJ_NAME_SRC_IDX, TARGETED_OBJ_SHD_SRC_IDX, TARGETED_OBJ_HULL_SRC_IDX,
		TARGETED_OBJ_SYS_SRC_IDX, TARGETED_OBJ_DIST_SRC_IDX, TARGETED_OBJ_SUBCMP_SRC_IDX,
		TARGETED_OBJ_CARGO_SRC_IDX,
		SHIELDS_FRONT_DC_ELEM_SRC_IDX, SHIELDS_BACK_DC_ELEM_SRC_IDX, NAME_TIME_DC_ELEM_SRC_IDX,
		MISSILES_DC_ELEM_SRC_IDX, SPEED_N_THROTTLE_DC_ELEM_SRC_IDX, NUM_CRAFTS_DC_ELEM_SRC_IDX,
		NAME_TIME_DC_ELEM_SRC_IDX,
		MISSILES_DC_ELEM_SRC_IDX,
	};
	std::string *strings[] = {
		&g_EnhancedHUDData.sTmp, &g_EnhancedHUDData.sTgtShds, &g_EnhancedHUDData.sTgtHull,
		&g_EnhancedHUDData.sTgtSys, &g_EnhancedHUDData.sTgtDist, &g_EnhancedHUDData.sSubCmp,
		&g_EnhancedHUDData.sCargo,
		&g_EnhancedHUDData.sShieldsFwd, &g_EnhancedHUDData.sShieldsBck, &g_EnhancedHUDData.sShipName,
		&g_EnhancedHUDData.sMissiles, &g_EnhancedHUDData.sSpeed, &g_EnhancedHUDData.sChaff,
		&g_EnhancedHUDData.sTime, &g_EnhancedHUDData.sMissilesMis,
	};
	int rows[MAX_IDX] = { -1, -1, -1,   -1, -1, -1,   -1,   -1, -1, -1,  -1, -1, -1,  -1, -1 };
	constexpr int MAX_TGT_BOXES = 7;
	Box* tgtBoxes[MAX_TGT_BOXES] = { &g_tgtNameBox, &g_tgtShdBox, &g_tgtHullBox,
		&g_tgtSysBox, &g_tgtDistBox, &g_tgtSubCmpBox,
		&g_tgtCargoBox
	};

	// Detect when the in-game screen resolution has changed so that we can recompute the
	// DC boxes.
	if (s_lastInGameWidth != g_fCurInGameWidth || s_lastInGameHeight != g_fCurInGameHeight)
	{
		s_numComputedBoxes = 0;
		for (int i = 0; i < MAX_IDX; i++) s_boxesComputed[i] = false;

		s_lastInGameWidth  = g_fCurInGameWidth;
		s_lastInGameHeight = g_fCurInGameHeight;
	}

	// Precompute the box sizes
	if (s_numComputedBoxes < MAX_IDX)
	{
		for (int dcCurRegion = 0; dcCurRegion < MAX_IDX; dcCurRegion++)
		{
			if (s_boxesComputed[dcCurRegion])
				continue;

			DCElemSrcBox* src_box = &g_DCElemSrcBoxes.src_boxes[dcSrcRegions[dcCurRegion]];
			if (!src_box->bComputed)
				continue;

			float box_x0, box_y0, box_x1, box_y1;
			float x0 = g_fCurScreenWidth  * src_box->coords.x0;
			float y0 = g_fCurScreenHeight * src_box->coords.y0;
			float x1 = g_fCurScreenWidth  * src_box->coords.x1;
			float y1 = g_fCurScreenHeight * src_box->coords.y1;

			// Use "DC Sub Regions" for specific indices to capture specific
			// areas within DC src regions
			auto UseDCSubRegion = [&](int region)
			{
				auto& aBox = g_DCSubRegions[region];
				if (aBox.bComputed)
				{
					x0 = g_fCurScreenWidth  * aBox.coords.x0;
					y0 = g_fCurScreenHeight * aBox.coords.y0;
					x1 = g_fCurScreenWidth  * aBox.coords.x1;
					y1 = g_fCurScreenHeight * aBox.coords.y1;
				}
			};

			if (dcCurRegion == SHIP_NAME_IDX)
			{
				UseDCSubRegion(DC_SUB_NAME_IDX);
#if DEBUG_DC_BOX == 1
				//g_DCDebugBox.x0 = x0; g_DCDebugBox.y0 = y0;
				//g_DCDebugBox.x1 = x1; g_DCDebugBox.y1 = y1;
#endif
			}
			else if (dcCurRegion == TIME_IDX)
			{
				UseDCSubRegion(DC_SUB_TIME_IDX);
#if DEBUG_DC_BOX == 1
				//g_DCDebugBox.x0 = x0; g_DCDebugBox.y0 = y0;
				//g_DCDebugBox.x1 = x1; g_DCDebugBox.y1 = y1;
#endif
			}
			else if (dcCurRegion == SPEED_IDX)
			{
				UseDCSubRegion(DC_SUB_SPEED_IDX);
#if DEBUG_DC_BOX == 1
				//g_DCDebugBox.x0 = x0; g_DCDebugBox.y0 = y0;
				//g_DCDebugBox.x1 = x1; g_DCDebugBox.y1 = y1;
#endif
			}
			else if (dcCurRegion == CHAFF_IDX)
			{
				UseDCSubRegion(DC_SUB_CHAFF_IDX);
#if DEBUG_DC_BOX == 1
				//g_DCDebugBox.x0 = x0; g_DCDebugBox.y0 = y0;
				//g_DCDebugBox.x1 = x1; g_DCDebugBox.y1 = y1;
#endif
			}
			else if (dcCurRegion == MISSILES_MIS_IDX)
			{
				UseDCSubRegion(DC_SUB_MIS_MIS_IDX);
#if DEBUG_DC_BOX == 1
				//g_DCDebugBox.x0 = x0; g_DCDebugBox.y0 = y0;
				//g_DCDebugBox.x1 = x1; g_DCDebugBox.y1 = y1;
#endif
			}

			ScreenCoordsToInGame(x0, y0, &box_x0, &box_y0);
			ScreenCoordsToInGame(x1, y1, &box_x1, &box_y1);
			s_boxes[dcCurRegion].x0 = box_x0;
			s_boxes[dcCurRegion].y0 = box_y0;
			s_boxes[dcCurRegion].x1 = box_x1;
			s_boxes[dcCurRegion].y1 = box_y1;
			s_boxesComputed[dcCurRegion] = true;
			s_numComputedBoxes++;
		}
	}

	if (s_numComputedBoxes < MAX_IDX)
		return;

	g_EnhancedHUDData.shdFwdNumChars = 0;
	g_EnhancedHUDData.shdBckNumChars = 0;
	g_EnhancedHUDData.shipNameNumChars = 0;
	// The following DC components should not shrink. Instead, they are initialized
	// to the original default values in their respective DC src regions. If we allowed
	// these boxes to shrink, then we end up with distorted text, like "hull" or "junk"
	// for subcmp and cargo -- and that looks ugly.
	g_tgtNameBox   = g_DCElemSrcBoxes.src_boxes[TARGETED_OBJ_NAME_SRC_IDX].coords;
	g_tgtSubCmpBox = g_DCElemSrcBoxes.src_boxes[TARGETED_OBJ_SUBCMP_SRC_IDX].coords;
	g_tgtCargoBox  = g_DCElemSrcBoxes.src_boxes[TARGETED_OBJ_CARGO_SRC_IDX].coords;
	for (const auto& xwaText : g_xwa_text)
	{
		int fontIndex = 0;
		if (xwaText.fontSize == 12) fontIndex = 0;
		else if (xwaText.fontSize == 16) fontIndex = 1;
		else if (xwaText.fontSize == 10) fontIndex = 2;

		const float x0 = (float)xwaText.positionX;
		const float y0 = (float)xwaText.positionY;
		const float x1 = (float)xwaText.positionX + (float)fontWidths[fontIndex][(uint8_t)xwaText.textChar];
		//const float y1 = (float)xwaText.positionY + (float)s_rowSize;
		const float y1 = (float)xwaText.positionY + g_inGameFontHeights[fontIndex];

		// We don't care about any text appearing on the text boxes: it's not used neither by the
		// Enhanced HUD, nor the DC Autosize.
		if (y1 > 0.5f * g_fCurInGameHeight &&
			(x1 < 0.333f * g_fCurInGameWidth || x1 > 0.666f * g_fCurInGameWidth))
			continue;

		for (int dcCurRegion = 0; dcCurRegion < MAX_IDX; dcCurRegion++)
		{
			if (!s_boxesComputed[dcCurRegion])
				continue;

			const Box& box = s_boxes[dcCurRegion];
			/*if (box.x0 <= xwaText.positionX && xwaText.positionX <= box.x1 &&
				box.y0 <= xwaText.positionY && xwaText.positionY <= box.y1)*/
			if (IsOverlapping(box.x0, box.y0, box.x1, box.y1,
				x0, y0, x1, y1))
			{
				// Update the boxes for the target areas (shields, hull, sys, etc)
				if (dcCurRegion < MAX_TGT_BOXES)
				{
					Box* tgtBox = tgtBoxes[dcCurRegion];

					float sx0, sy0, sx1, sy1;
					// Char coords are in in-game coords, so we need to convert them to
					// normalized UV first:
					InGameToScreenCoords(x0, y0, &sx0, &sy0);
					InGameToScreenCoords(x1, y1, &sx1, &sy1);
					sx0 *= g_fCurScreenWidthRcp;
					sy0 *= g_fCurScreenHeightRcp;
					sx1 *= g_fCurScreenWidthRcp;
					sy1 *= g_fCurScreenHeightRcp;

					// Now we can expand the target boxes...
					tgtBox->x0 = min(tgtBox->x0, sx0);
					tgtBox->y0 = min(tgtBox->y0, sy0);
					tgtBox->x1 = max(tgtBox->x1, sx1);
					tgtBox->y1 = max(tgtBox->y1, sy1);

					// ... and update the DC source region:
					DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[dcSrcRegions[dcCurRegion]]);
					box->coords = *tgtBox;
					box->bComputed = true;
				}

				// The name field sometimes has two colors on the first row. We want to capture the second color:
				if (dcCurRegion == TGT_NAME_IDX)
				{
					if (nameColorPosY == -1)
						nameColorPosY = xwaText.positionY;

					if (nameColorIdx < 0 ||
						(nameColors[nameColorIdx] != xwaText.color &&
						 nameColorPosY == xwaText.positionY &&
						 nameColorIdx < 3))
					{
						nameColors[++nameColorIdx] = xwaText.color;
					}
				}

				if (rows[dcCurRegion] == -1 || rows[dcCurRegion] != xwaText.positionY)
				{
					// Parse the beginning of the first row for certain key areas:
					if (rows[dcCurRegion] == -1)
					{
						// Store the colors of key areas for later use.
						// Colors are in the format AARRGGBB
						switch (dcCurRegion)
						{
						case SHD_IDX:
							g_EnhancedHUDData.statsColor  = xwaText.color;
							break;
						case SUBCMP_IDX:
							g_EnhancedHUDData.subCmpColor = xwaText.color;
							break;
						}
					}
					else
					{
						// Parse the existing string at the beginning of the second row
						switch (dcCurRegion)
						{
						case TGT_NAME_IDX:
							g_EnhancedHUDData.sName = *strings[dcCurRegion];
							bNameCaptured = true;
							break;
						case SHD_IDX:
						case HULL_IDX:
						case SYS_IDX:
						case DIST_IDX:
							*strings[dcCurRegion] = ""; // Clear the first row, only the second row is important
							break;
						}
					}

					rows[dcCurRegion] = xwaText.positionY;
				}

				if (dcCurRegion == MISSILES_IDX)
				{
					if (isProvingGround)
					{
						g_mslsBoxBoth = { 0 };
						g_mslsBox[0]  = { 0 };
						g_mslsBox[1]  = { 0 };
						g_chaffBox    = { 0 };
					}
					else
					{
						g_mslsBoxBoth.x0 = min(g_mslsBoxBoth.x0, x0);
						g_mslsBoxBoth.y0 = min(g_mslsBoxBoth.y0, y0);
						g_mslsBoxBoth.x1 = max(g_mslsBoxBoth.x1, x1);
						g_mslsBoxBoth.y1 = max(g_mslsBoxBoth.y1, y1);

						// The text for missiles has whitespaces in it. We don't want that:
						if (xwaText.textChar != ' ')
						{
							if (xwaText.textChar == ':')
							{
								mslsFSM = 1;
							}
							else
							{
								// The colon char should not be accumulated for the right bounding box
								g_mslsBox[mslsFSM].x0 = min(g_mslsBox[mslsFSM].x0, x0);
								g_mslsBox[mslsFSM].y0 = min(g_mslsBox[mslsFSM].y0, y0);
								g_mslsBox[mslsFSM].x1 = max(g_mslsBox[mslsFSM].x1, x1);
								g_mslsBox[mslsFSM].y1 = max(g_mslsBox[mslsFSM].y1, y1);
							}
							// Accumulate the current char to form a string:
							*strings[dcCurRegion] += xwaText.textChar;
						}
					}
				}
				else if (dcCurRegion == MISSILES_MIS_IDX)
				{
					if (isProvingGround)
					{
						g_mslsBoxMis  = { 0 };
					}
					else
					{
						g_mslsBoxMis.x0 = min(g_mslsBoxMis.x0, x0);
						g_mslsBoxMis.y0 = min(g_mslsBoxMis.y0, y0);
						g_mslsBoxMis.x1 = max(g_mslsBoxMis.x1, x1);
						g_mslsBoxMis.y1 = max(g_mslsBoxMis.y1, y1);

						// Accumulate the current char to form a string:
						*strings[dcCurRegion] += xwaText.textChar;

						DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[AUTO_MSLS_MIS_SRC_IDX]);
						InGameToScreenCoords(g_mslsBoxMis.x0, g_mslsBoxMis.y0, &(box->coords.x0), &(box->coords.y0));
						InGameToScreenCoords(g_mslsBoxMis.x1, g_mslsBoxMis.y1, &(box->coords.x1), &(box->coords.y1));

						// Normalize to uv coords:
						box->coords.x0 *= g_fCurScreenWidthRcp;
						box->coords.y0 *= g_fCurScreenHeightRcp;
						box->coords.x1 *= g_fCurScreenWidthRcp;
						box->coords.y1 *= g_fCurScreenHeightRcp;
						box->bComputed = true;
					}
				}
				else if (dcCurRegion == SPEED_IDX)
				{
					// Skip chars that aren't digits: we only want to capture the speed proper
					if (xwaText.textChar >= '0' && xwaText.textChar <= '9')
					{
						g_speedBox.x0 = min(g_speedBox.x0, x0);
						g_speedBox.y0 = min(g_speedBox.y0, y0);
						g_speedBox.x1 = max(g_speedBox.x1, x1);
						g_speedBox.y1 = max(g_speedBox.y1, y1);
						*strings[dcCurRegion] += xwaText.textChar;

						DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[AUTO_SPEED_DC_SRC_IDX]);
						InGameToScreenCoords(g_speedBox.x0, g_speedBox.y0, &(box->coords.x0), &(box->coords.y0));
						InGameToScreenCoords(g_speedBox.x1, g_speedBox.y1, &(box->coords.x1), &(box->coords.y1));

						// Normalize to uv coords:
						box->coords.x0 *= g_fCurScreenWidthRcp;
						box->coords.y0 *= g_fCurScreenHeightRcp;
						box->coords.x1 *= g_fCurScreenWidthRcp;
						box->coords.y1 *= g_fCurScreenHeightRcp;
						box->bComputed = true;

#if DEBUG_DC_BOX == 1
						//InGameToScreenCoords(g_speedBox.x0, g_speedBox.y0, &g_DCDebugBox.x0, &g_DCDebugBox.y0);
						//InGameToScreenCoords(g_speedBox.x1, g_speedBox.y1, &g_DCDebugBox.x1, &g_DCDebugBox.y1);
#endif
					}
				}
				else if (dcCurRegion == CHAFF_IDX)
				{
					if (xwaText.textChar != ' ')
					{
						g_chaffBox.x0 = min(g_chaffBox.x0, x0);
						g_chaffBox.y0 = min(g_chaffBox.y0, y0);
						g_chaffBox.x1 = max(g_chaffBox.x1, x1);
						g_chaffBox.y1 = max(g_chaffBox.y1, y1);
						*strings[dcCurRegion] += xwaText.textChar;

						DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[AUTO_CHAFF_DC_SRC_IDX]);
						InGameToScreenCoords(g_chaffBox.x0, g_chaffBox.y0, &(box->coords.x0), &(box->coords.y0));
						InGameToScreenCoords(g_chaffBox.x1, g_chaffBox.y1, &(box->coords.x1), &(box->coords.y1));

						// Normalize to uv coords:
						box->coords.x0 *= g_fCurScreenWidthRcp;
						box->coords.y0 *= g_fCurScreenHeightRcp;
						box->coords.x1 *= g_fCurScreenWidthRcp;
						box->coords.y1 *= g_fCurScreenHeightRcp;
						box->bComputed = true;
					}
				}
				else if (dcCurRegion == SHIP_NAME_IDX)
				{
					g_nameBox.x0 = min(g_nameBox.x0, x0);
					g_nameBox.y0 = min(g_nameBox.y0, y0);
					g_nameBox.x1 = max(g_nameBox.x1, x1);
					g_nameBox.y1 = max(g_nameBox.y1, y1);

					DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[AUTO_NAME_DC_SRC_IDX]);
					InGameToScreenCoords(g_nameBox.x0, g_nameBox.y0, &(box->coords.x0), &(box->coords.y0));
					InGameToScreenCoords(g_nameBox.x1, g_nameBox.y1, &(box->coords.x1), &(box->coords.y1));

					// Normalize to uv coords:
					box->coords.x0 *= g_fCurScreenWidthRcp;
					box->coords.y0 *= g_fCurScreenHeightRcp;
					box->coords.x1 *= g_fCurScreenWidthRcp;
					box->coords.y1 *= g_fCurScreenHeightRcp;
					box->bComputed = true;

#if DEBUG_DC_BOX == 1
					//InGameToScreenCoords(g_nameBox.x0, g_nameBox.y0, &g_DCDebugBox.x0, &g_DCDebugBox.y0);
					//InGameToScreenCoords(g_nameBox.x1, g_nameBox.y1, &g_DCDebugBox.x1, &g_DCDebugBox.y1);
#endif
				}
				else if (dcCurRegion == TIME_IDX)
				{
					if (xwaText.textChar != ' ' && xwaText.textChar >= '0' && xwaText.textChar <= '9' ||
						xwaText.textChar == ':')
					{
						g_timeBox.x0 = min(g_timeBox.x0, x0);
						g_timeBox.y0 = min(g_timeBox.y0, y0);
						g_timeBox.x1 = max(g_timeBox.x1, x1);
						g_timeBox.y1 = max(g_timeBox.y1, y1);

						DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[AUTO_TIME_DC_SRC_IDX]);
						InGameToScreenCoords(g_timeBox.x0, g_timeBox.y0, &(box->coords.x0), &(box->coords.y0));
						InGameToScreenCoords(g_timeBox.x1, g_timeBox.y1, &(box->coords.x1), &(box->coords.y1));

						// Normalize to uv coords:
						box->coords.x0 *= g_fCurScreenWidthRcp;
						box->coords.y0 *= g_fCurScreenHeightRcp;
						box->coords.x1 *= g_fCurScreenWidthRcp;
						box->coords.y1 *= g_fCurScreenHeightRcp;
						box->bComputed = true;

#if DEBUG_DC_BOX == 1
						//InGameToScreenCoords(g_timeBox.x0, g_timeBox.y0, &g_DCDebugBox.x0, &g_DCDebugBox.y0);
						//InGameToScreenCoords(g_timeBox.x1, g_timeBox.y1, &g_DCDebugBox.x1, &g_DCDebugBox.y1);
#endif
					}
				}
				else
				{
					// Accumulate the current char to form a string:
					*strings[dcCurRegion] += xwaText.textChar;
				}

				// Sometimes letters are rendered twice with a horizontal offset of 1
				// pixel (I think this is probably how the game renders *bold*). Here
				// we detect and remove those duplicates:
				auto AddIfNotDuplicate = [&](DCChar* chars, int& numChars, int maxChars)
				{
					for (int i = 0; i < numChars; i++)
					{
						if (chars[i].c == xwaText.textChar &&
							abs(chars[i].x - xwaText.positionX) <= 1 &&
							chars[i].y == xwaText.positionY)
						{
							return;
						}
					}

					// Not a duplicate character, add it
					if (numChars < maxChars)
					{
						chars[numChars].c = xwaText.textChar;
						chars[numChars].x = xwaText.positionX;
						chars[numChars].y = xwaText.positionY;
						numChars++;
					}
				};

				if (dcCurRegion == SHD_FWD_IDX || dcCurRegion == SHD_BCK_IDX)
				{

					int &numChars = (dcCurRegion == SHD_FWD_IDX) ?
						g_EnhancedHUDData.shdFwdNumChars :
						g_EnhancedHUDData.shdBckNumChars;
					DCChar* chars = (dcCurRegion == SHD_FWD_IDX) ?
						g_EnhancedHUDData.shdFwdChars :
						g_EnhancedHUDData.shdBckChars;
					AddIfNotDuplicate(chars, numChars, MAX_DC_SHIELDS_CHARS);
				}
				else if (dcCurRegion == SHIP_NAME_IDX)
				{
					int& numChars = g_EnhancedHUDData.shipNameNumChars;
					DCChar* chars = g_EnhancedHUDData.shipNameChars;
					AddIfNotDuplicate(chars, numChars, MAX_DC_SHIP_NAME_CHARS);
				}
			}
		}
	}

	// Convert missile box coords to screen coords:
	for (int i = 0; i < 2; i++)
	{
		int slot = (i == 0) ? AUTO_MSLS_LEFT_DC_SRC_IDX : AUTO_MSLS_RIGHT_DC_SRC_IDX;
		DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[slot]);
		InGameToScreenCoords(g_mslsBox[i].x0, g_mslsBox[i].y0, &box->coords.x0, &box->coords.y0);
		InGameToScreenCoords(g_mslsBox[i].x1, g_mslsBox[i].y1, &box->coords.x1, &box->coords.y1);

#if DEBUG_DC_BOX == 1
		//if (i == 1) g_DCDebugBox = box->coords;
#endif

		// Normalize to uv coords:
		box->coords.x0 *= g_fCurScreenWidthRcp;
		box->coords.y0 *= g_fCurScreenHeightRcp;
		box->coords.x1 *= g_fCurScreenWidthRcp;
		box->coords.y1 *= g_fCurScreenHeightRcp;
		box->bComputed = true;
	}

	{
		DCElemSrcBox* box = &(g_DCElemSrcBoxes.src_boxes[AUTO_MSLS_BOTH_SRC_IDX]);
		InGameToScreenCoords(g_mslsBoxBoth.x0, g_mslsBoxBoth.y0, &box->coords.x0, &box->coords.y0);
		InGameToScreenCoords(g_mslsBoxBoth.x1, g_mslsBoxBoth.y1, &box->coords.x1, &box->coords.y1);

		// Normalize to uv coords:
		box->coords.x0 *= g_fCurScreenWidthRcp;
		box->coords.y0 *= g_fCurScreenHeightRcp;
		box->coords.x1 *= g_fCurScreenWidthRcp;
		box->coords.y1 *= g_fCurScreenHeightRcp;
		box->bComputed = true;
	}

	if (!bNameCaptured)
	{
		// Sometimes the name field is only one row. In that case, we need to capture
		// whatever we have in sTmp:
		g_EnhancedHUDData.sName = *strings[TGT_NAME_IDX];
	}

	// Names sometimes have two colors. The craft type is darker than the craft's name proper.
	// We want to capture the second color if it's there:
	g_EnhancedHUDData.nameColor = (nameColorIdx >= 1) ? nameColors[1] : nameColors[0];

	// We can make the text brighter for readability
	if (g_EnhancedHUDData.enhanceNameColor)
	{
		g_EnhancedHUDData.nameColor   = EnhanceTextColor(g_EnhancedHUDData.nameColor);
		g_EnhancedHUDData.subCmpColor = EnhanceTextColor(g_EnhancedHUDData.subCmpColor);
	}

	if (g_EnhancedHUDData.sTgtShds.size() > 0)
		g_EnhancedHUDData.tgtShds = atoi(g_EnhancedHUDData.sTgtShds.c_str());
	if (g_EnhancedHUDData.sTgtHull.size() > 0)
		g_EnhancedHUDData.tgtHull = atoi(g_EnhancedHUDData.sTgtHull.c_str());
	if (g_EnhancedHUDData.sTgtSys.size() > 0)
		g_EnhancedHUDData.tgtSys = atoi(g_EnhancedHUDData.sTgtSys.c_str());
	if (g_EnhancedHUDData.sTgtDist.size() > 0)
		g_EnhancedHUDData.tgtDist = (float)atof(g_EnhancedHUDData.sTgtDist.c_str());
	if (g_EnhancedHUDData.sMissiles.size() > 0)
	{
		size_t idx = g_EnhancedHUDData.sMissiles.find(':');
		std::string sLeft  = g_EnhancedHUDData.sMissiles.substr(0, idx);
		std::string sRight = g_EnhancedHUDData.sMissiles.substr(idx + 1);
	}

	if (g_pSharedDataTelemetry != nullptr)
	{
		// Compute Telemetry
		auto CharsToString = [](const DCChar* chars, const int numChars)
		{
			std::string msg = "";
			for (int i = 0; i < numChars; i++)
			{
				msg += chars[i].c;
			}
			return msg;
		};

		g_EnhancedHUDData.sShieldsFwd = CharsToString(
			g_EnhancedHUDData.shdFwdChars, g_EnhancedHUDData.shdFwdNumChars);
		g_EnhancedHUDData.sShieldsBck = CharsToString(
			g_EnhancedHUDData.shdBckChars, g_EnhancedHUDData.shdBckNumChars);
		g_EnhancedHUDData.sShipName = CharsToString(
			g_EnhancedHUDData.shipNameChars, g_EnhancedHUDData.shipNameNumChars);

		if (g_EnhancedHUDData.sShieldsFwd.size() > 0)
		{
			if (g_EnhancedHUDData.sShieldsFwd.back() == '%')
				g_EnhancedHUDData.sShieldsFwd.pop_back();
			g_pSharedDataTelemetry->shieldsFwd = atoi(g_EnhancedHUDData.sShieldsFwd.c_str());
		}
		if (g_EnhancedHUDData.sShieldsBck.size() > 0)
		{
			if (g_EnhancedHUDData.sShieldsBck.back() == '%')
				g_EnhancedHUDData.sShieldsBck.pop_back();
			g_pSharedDataTelemetry->shieldsBck = atoi(g_EnhancedHUDData.sShieldsBck.c_str());
		}

#if 0
		if (g_EnhancedHUDData.sSpeed.size() > 0)
		{
			int idx = g_EnhancedHUDData.sSpeed.find_first_of("0123456789");
			g_pSharedDataTelemetry->speed = atoi(g_EnhancedHUDData.sSpeed.substr(idx).c_str());
		}

		if (g_EnhancedHUDData.sThrottle.size() > 0)
		{
			if (g_EnhancedHUDData.sThrottle.back() == '%')
				g_EnhancedHUDData.sThrottle.pop_back();
			int idx = g_EnhancedHUDData.sThrottle.find_first_of("0123456789");
			g_pSharedDataTelemetry->throttle = atoi(g_EnhancedHUDData.sThrottle.substr(idx).c_str());
		}
#endif

		g_pSharedDataTelemetry->tgtShds = g_EnhancedHUDData.tgtShds;
		g_pSharedDataTelemetry->tgtHull = g_EnhancedHUDData.tgtHull;
		g_pSharedDataTelemetry->tgtSys  = g_EnhancedHUDData.tgtSys;
		g_pSharedDataTelemetry->tgtDist = g_EnhancedHUDData.tgtDist;
		memset(g_pSharedDataTelemetry->tgtName,   0, TLM_MAX_NAME);
		memset(g_pSharedDataTelemetry->tgtCargo,  0, TLM_MAX_CARGO);
		memset(g_pSharedDataTelemetry->tgtSubCmp, 0, TLM_MAX_SUBCMP);
		memset(g_pSharedDataTelemetry->shipName,  0, TLM_MAX_SHIP_NAME);
		strncpy_s(g_pSharedDataTelemetry->tgtName,   g_EnhancedHUDData.sName.c_str(),     TLM_MAX_NAME - 1);
		strncpy_s(g_pSharedDataTelemetry->tgtCargo,  g_EnhancedHUDData.sCargo.c_str(),    TLM_MAX_CARGO - 1);
		strncpy_s(g_pSharedDataTelemetry->tgtSubCmp, g_EnhancedHUDData.sSubCmp.c_str(),   TLM_MAX_SUBCMP - 1);
		strncpy_s(g_pSharedDataTelemetry->shipName,  g_EnhancedHUDData.sShipName.c_str(), TLM_MAX_SHIP_NAME - 1);

		g_pSharedDataTelemetry->counter++;
		g_SharedMemTelemetry.SetDataReady();
	}
}

void PrimarySurface::RenderText(bool earlyExit)
{
	static ID2D1RenderTarget* s_d2d1RenderTarget = nullptr;
	static DWORD s_displayWidth = 0;
	static DWORD s_displayHeight = 0;
	static int s_fontSizes[3] = { 12, 16, 10 };
	static ComPtr<IDWriteTextFormat> s_textFormats[3];
	static ComPtr<IDWriteTextLayout> s_textLayouts[3 * 256];
	static ComPtr<ID2D1SolidColorBrush> s_brush;
	static ComPtr<ID2D1SolidColorBrush> s_black_brush;
	static UINT s_left;
	static UINT s_top;
	static float s_scaleX;
	static float s_scaleY;
	static short s_rowSize = (short)(0.0185f * g_fCurInGameHeight);

	if (!g_PrimarySurfaceInitialized)
	{
		s_d2d1RenderTarget = nullptr;
		s_displayWidth = 0;
		s_displayHeight = 0;

		for (int index = 0; index < 3; index++)
		{
			s_textFormats[index].Release();

			for (int c = 0; c < 256; c++)
			{
				int layoutIndex = index * 256 + c;
				s_textLayouts[layoutIndex].Release();
			}
		}

		s_brush.Release();
		s_black_brush.Release();
		return;
	}

	this->_deviceResources->BeginAnnotatedEvent(L"RenderText");

	if (this->_deviceResources->_d2d1RenderTarget != s_d2d1RenderTarget || this->_deviceResources->_displayWidth != s_displayWidth || this->_deviceResources->_displayHeight != s_displayHeight)
	{
		s_d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		s_displayWidth = this->_deviceResources->_displayWidth;
		s_displayHeight = this->_deviceResources->_displayHeight;

		UINT w;
		UINT h;

		if (g_config.AspectRatioPreserved)
		{
			if (this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth <= this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight)
			{
				w = this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth / this->_deviceResources->_displayHeight;
				h = this->_deviceResources->_backbufferHeight;
			}
			else
			{
				w = this->_deviceResources->_backbufferWidth;
				h = this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight / this->_deviceResources->_displayWidth;
			}
		}
		else
		{
			w = this->_deviceResources->_backbufferWidth;
			h = this->_deviceResources->_backbufferHeight;
		}

		s_left = (this->_deviceResources->_backbufferWidth - w) / 2;
		s_top = (this->_deviceResources->_backbufferHeight - h) / 2;

		s_scaleX = (float)w / (float)this->_deviceResources->_displayWidth;
		s_scaleY = (float)h / (float)this->_deviceResources->_displayHeight;

		for (int index = 0; index < 3; index++)
		{
			this->_deviceResources->_dwriteFactory->CreateTextFormat(
				g_config.TextFontFamily.c_str(),
				nullptr,
				DWRITE_FONT_WEIGHT_NORMAL,
				DWRITE_FONT_STYLE_NORMAL,
				DWRITE_FONT_STRETCH_NORMAL,
				(float)s_fontSizes[index] * min(s_scaleX, s_scaleY),
				L"en-US",
				&s_textFormats[index]);

			// g_bRecomputeFontHeights is set to true on OnSizeChanged(), causing the font heights
			// to be recomputed. This is only the first part of the process, though. The second part
			// converts screen-heights to in-game heights. See ExtractDCText() for details.
			if (g_bRecomputeFontHeights) g_screenFontHeights[index] = s_textFormats[index]->GetFontSize();

			for (int c = 33; c < 256; c++)
			{
				char t[2];
				t[0] = (char)c;
				t[1] = 0;

				std::wstring wtext = string_towstring(t);

				if (wtext.empty())
				{
					continue;
				}

				int layoutIndex = index * 256 + c;
				this->_deviceResources->_dwriteFactory->CreateTextLayout(
					wtext.c_str(),
					wtext.length(),
					s_textFormats[index],
					(FLOAT)this->_deviceResources->_backbufferWidth,
					(FLOAT)this->_deviceResources->_backbufferHeight,
					&s_textLayouts[layoutIndex]);
			}
		}

		this->_deviceResources->_d2d1RenderTarget->CreateSolidColorBrush(D2D1::ColorF(0x0, 1.0f), &s_brush);
		this->_deviceResources->_d2d1RenderTarget->CreateSolidColorBrush(D2D1::ColorF(0x0, 1.0f), &s_black_brush);
	}

	// When rendering the enhanced HUD text, we can use _d2d1RenderTarget, but
	// that introduces a 1-frame delay because this buffer is used for DC and the text
	// will get captured and displayed in the DC elements. We don't want that.
	// If we render directly to _d2d1OffscreenRenderTarget, that avoids the delay and the
	// text displays properly everywhere but it only works for non-VR.
	ID2D1RenderTarget* rtv = earlyExit ? this->_deviceResources->_d2d1OffscreenRenderTarget : this->_deviceResources->_d2d1RenderTarget;
	// When the Enhanced HUD is enabled, we'll render the information to its own buffer to be displayed
	// later as a "transparent" overlay in the cockpit:
	if (earlyExit && g_EnhancedHUDData.Enabled)
		rtv = this->_deviceResources->_d2d1EnhancedHUDRenderTarget;

	rtv->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	rtv->BeginDraw();

	// DEBUG: Display the coords of one of the DC boxes:
	if (g_bEnableDCDebug && !g_bUseSteamVR)
	{
		float width = 3.0f;
		if (g_iDCDebugSrcIndex != -1)
		{
			DCElemSrcBox* src_box = &g_DCElemSrcBoxes.src_boxes[g_iDCDebugSrcIndex];
			g_DCDebugBox.x0 = g_fCurScreenWidth  * src_box->coords.x0;
			g_DCDebugBox.y0 = g_fCurScreenHeight * src_box->coords.y0;
			g_DCDebugBox.x1 = g_fCurScreenWidth  * src_box->coords.x1;
			g_DCDebugBox.y1 = g_fCurScreenHeight * src_box->coords.y1;
			width = 1.0f;
		}
		s_brush->SetColor(D2D1::ColorF(0xFFFFFF));
		rtv->DrawRectangle(D2D1::RectF(g_DCDebugBox.x0, g_DCDebugBox.y0, g_DCDebugBox.x1, g_DCDebugBox.y1), s_brush, width);
		if (g_bDCDebugDisplayLabels)
		{
			char* str = (char*)g_DCDebugLabel.c_str();
			int width = ComputeMsgWidth(str, FONT_LARGE_IDX);

			float x = (g_DCDebugBox.x0 + g_DCDebugBox.x1) / 2;
			float y = g_DCDebugBox.y1 + 20;
			float ix, iy;
			// Don't put labels below the end of the screen:
			if (y >= g_fCurScreenHeight)
				y = g_DCDebugBox.y0 - 60;
			ScreenCoordsToInGame(x, y, &ix, &iy);
			ix = ix - width / 2;

			const short ix1 = DisplayText(str, FONT_LARGE_IDX, (int)ix, (int)iy, 0xFFFFFF);

			// Render a rectangle under the text (the reason it appears under the text is that
			// DisplayText() renders the text later.
#if 0
			{
				float sx0, sy0, sx1, dummy;
				InGameToScreenCoords(ix, iy, &sx0, &sy0);
				InGameToScreenCoords(ix1, 0, &sx1, &dummy);
				s_brush->SetColor(D2D1::ColorF(0x3080F0, 0.75f));
				const float margin = 18.0f;
				rtv->FillRectangle(D2D1::RectF(sx0 - margin, sy0 - margin,
					sx1 + margin, sy0 + g_screenFontHeights[FONT_LARGE_IDX] + margin), s_brush);
			}
#endif
		}
	}

	unsigned int brushColor = 0;
	s_brush->SetColor(D2D1::ColorF(brushColor));

	IDWriteTextLayout* layout = nullptr;

	if (!font_initialized)
	{
		for (int index = 0; index < 3; index++)
		{
			this->_deviceResources->_dwriteFactory->CreateTextFormat(
				g_config.TextFontFamily.c_str(),
				nullptr,
				DWRITE_FONT_WEIGHT_NORMAL,
				DWRITE_FONT_STYLE_NORMAL,
				DWRITE_FONT_STRETCH_NORMAL,
				(float)fontSizes[index] * min(s_scaleX, s_scaleY),
				L"en-US",
				&textFormats[index]);
		}

		D2D1CreateFactory(
			D2D1_FACTORY_TYPE_SINGLE_THREADED,
			&pD2DFactory_
		);

		DWriteCreateFactory(
			DWRITE_FACTORY_TYPE_SHARED,
			__uuidof(IDWriteFactory),
			reinterpret_cast<IUnknown**>(&pDWriteFactory_)
		);

		origin = D2D1::Point2F(
			static_cast<FLOAT>(0),
			static_cast<FLOAT>(0)
		);

		for (int size_index = 0; size_index < 3; size_index++)
		{
			for (int char_index = 0; char_index < 127; char_index++)
			{
				char tm[2];
				tm[0] = char_index;
				tm[1] = 0;
				std::wstring ttext = string_towstring(tm);
				pDWriteFactory_->CreateTextLayout(
					ttext.c_str(),     
					ttext.length(),  
					textFormats[size_index],
					fontSizes[size_index] * s_scaleX,
					fontSizes[size_index] * s_scaleY,
					&layouts[size_index * 127 + char_index]
				);
			}
		}
		for (int brush_index = 0; brush_index < 32; brush_index++)
		{
			brushColors[brush_index] = -1;
		}
		font_initialized = true;
		//log_debug("[DBG] s_scaleX: %0.3f, s_scaleY: %0.3f, min: %0.3f", s_scaleX, s_scaleY, min(s_scaleX, s_scaleY));
	}

	int size_index = 0;
	for (const auto& xwaText : g_xwa_text)
	{
		if (xwaText.textChar == ' ')
		{
			continue;
		}

		IDWriteTextLayout* textLayout = nullptr;

		for (int index = 0; index < 3; index++)
		{
			if (xwaText.fontSize == s_fontSizes[index])
			{
				int layoutIndex = index * 256 + (int)(unsigned char)xwaText.textChar;
				textLayout = s_textLayouts[layoutIndex];
				break;
			}
		}

		if (!textLayout)
		{
			continue;
		}

		if (xwaText.color != brushColor)
		{
			brushColor = xwaText.color;
			s_brush->SetColor(D2D1::ColorF(brushColor));
		}

		float x, y;
		if (!_renderTextAbsCoords)
		{
			x = (float)s_left + (float)xwaText.positionX * s_scaleX;
			y = (float)s_top + (float)xwaText.positionY * s_scaleY;
		}
		else
		{
			s_textScaleX = s_scaleX;
			s_textScaleY = s_scaleY;
			x = (float)xwaText.positionX * s_scaleX;
			y = (float)xwaText.positionY * s_scaleY;
		}

		//textLayout->SetFontStretch(DWRITE_FONT_STRETCH_ULTRA_EXPANDED, { 0, 256 });
		//this->_deviceResources->_d2d1RenderTarget->DrawTextLayout(
		rtv->DrawTextLayout(
			D2D1_POINT_2F{ x, y },
			textLayout,
			s_brush);
	}

	if (earlyExit) goto early_out;

	// Clear the text. We'll add extra text now and render it.
	g_xwa_text.clear();
	g_xwa_text.reserve(4096);

	// The text from the left and right panels sometimes "overflows" outside the limits
	// of the VR viewport and can be seen floating on a flat plane near the bottom of the cockpit.
	// To fix this, we need to erase the text RTV outside the regular viewport:
	{
		static D2D1_RECT_F rect;
		// All coordinates are in screen coords
		const float vertMargin = 0.5f * (g_fCurScreenHeight - g_nonVRViewport.Height);
		if (vertMargin > 0.0f)
		{
			rect.left = rect.top = 0;
			rect.right = g_fCurScreenWidth;
			rect.bottom = vertMargin;
			_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_black_brush);

			rect.top = vertMargin + g_nonVRViewport.Height - 2; // Extra margin because otherwise there's still a single-pixel row visible!
			rect.bottom = g_fCurScreenHeight;
			_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_black_brush);
		}
	}

	bool bExternalCamera = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	// It looks like sometimes the craftInstance table/pointer is not valid during the first few
	// frames of a new mission. I've seen some intermittent cores when playing with the GUN or
	// the MIS and then switching to other craft. So adding g_iPresentCounter > 5 seems to prevent
	// this problem, since we wait for a few frames at the beginning of the mission before we
	// try to access the CraftInstance table.
	if (g_bReRenderMissilesNCounterMeasures && g_iPresentCounter > 5 &&
		g_bDCApplyEraseRegionCommands && !bExternalCamera)
	{
		// Gather the data we'll need to replace the missiles and countermeasures
		CraftInstance *craftInstance = GetPlayerCraftInstanceSafe();
		if (craftInstance == NULL) goto out;

		int speed = (int)(PlayerDataTable[*g_playerIndex].currentSpeed / 2.25f);
		short throttle = (short)(100.0f * craftInstance->EngineThrottleInput / 65535.0f);
		int countL = 0, countR = 0, countermeasures = 0;
		countermeasures = craftInstance->CountermeasureAmount;
		int warheadStartIdx = craftInstance->NumberOfLasers;
		// If the secondary warheads are armed, then offset the warheadStartIdx accordingly:
		if (PlayerDataTable[*g_playerIndex].warheadArmed && PlayerDataTable[*g_playerIndex].primarySecondaryArmed)
			warheadStartIdx += 2;
		if (warheadStartIdx < 16)
			countL = GetHardpoint(craftInstance, warheadStartIdx++).Count;
		if (warheadStartIdx < 16)
			countR = GetHardpoint(craftInstance, warheadStartIdx++).Count;

		// The following will render a rectangle on the text buffer, which is then captured by DC. This can be used
		// to clear text right here without using more shaders.
		//D2D1_RECT_F rect = D2D1::RectF(0.0f, 100.0f, 1500.0f, 800.0f);
		//this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_black_brush);

		// The following can be used to draw laser energy bars to the DC buffer: it gets captured
		// in the CMD. Coords are in the backbuffer frame (desktop resolution).
		//D2D1_RECT_F rectR = D2D1::RectF(1200.0f,1100.0f, 1800.0f,1600.0f);
		//this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rectR, s_red_brush);

		// Clear the box for the missiles, countermeasures, speed & throttle, and add new 
		// text to replace the ones we're clearing here
		D2D1_RECT_F rect;
		DCElemSrcBox *dcElemSrcBox;
		float fx, fy;
		static short ofs = (short)(0.005f * g_fCurInGameHeight);

		dcElemSrcBox = &g_DCElemSrcBoxes.src_boxes[MISSILES_DC_ELEM_SRC_IDX];
		if (dcElemSrcBox->bComputed) {
			rect.left = g_fCurScreenWidth * dcElemSrcBox->coords.x0;
			rect.top = g_fCurScreenHeight * dcElemSrcBox->coords.y0;
			rect.right = g_fCurScreenWidth * dcElemSrcBox->coords.x1;
			rect.bottom = g_fCurScreenHeight * dcElemSrcBox->coords.y1;
			this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_black_brush);
			
			ScreenCoordsToInGame(g_nonVRViewport.TopLeftX, g_nonVRViewport.TopLeftY,
				g_nonVRViewport.Width, g_nonVRViewport.Height,
				rect.left, rect.top, &fx, &fy);
			char buf[40];
			sprintf_s(buf, 40, "%d %d", countL, countR);
			DisplayText(buf, FONT_MEDIUM_IDX, (short)fx + ofs, (short)fy + ofs, 0xFFFFFF);
		}

		dcElemSrcBox = &g_DCElemSrcBoxes.src_boxes[NUM_CRAFTS_DC_ELEM_SRC_IDX];
		if (dcElemSrcBox->bComputed) {
			rect.left = g_fCurScreenWidth * dcElemSrcBox->coords.x0;
			rect.top = g_fCurScreenHeight * dcElemSrcBox->coords.y0;
			rect.right = g_fCurScreenWidth * dcElemSrcBox->coords.x1;
			rect.bottom = g_fCurScreenHeight * dcElemSrcBox->coords.y1;
			this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_black_brush);
			ScreenCoordsToInGame(g_nonVRViewport.TopLeftX, g_nonVRViewport.TopLeftY,
				g_nonVRViewport.Width, g_nonVRViewport.Height,
				rect.left, rect.top, &fx, &fy);

			char buf[40];
			sprintf_s(buf, 40, "%d", countermeasures);
			DisplayText(buf, FONT_MEDIUM_IDX, (short)fx + ofs, (short)fy + ofs, 0xFFFFFF);
		}

		dcElemSrcBox = &g_DCElemSrcBoxes.src_boxes[SPEED_N_THROTTLE_DC_ELEM_SRC_IDX];
		if (dcElemSrcBox->bComputed) {
			rect.left = g_fCurScreenWidth * dcElemSrcBox->coords.x0;
			rect.top = g_fCurScreenHeight * dcElemSrcBox->coords.y0;
			rect.right = g_fCurScreenWidth * dcElemSrcBox->coords.x1;
			rect.bottom = g_fCurScreenHeight * dcElemSrcBox->coords.y1;
			this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_black_brush);
			ScreenCoordsToInGame(g_nonVRViewport.TopLeftX, g_nonVRViewport.TopLeftY,
				g_nonVRViewport.Width, g_nonVRViewport.Height,
				rect.left, rect.top, &fx, &fy);

			char buf[40];
			sprintf_s(buf, 40, "SPD: %d", speed);
			DisplayText(buf, FONT_MEDIUM_IDX, (short)fx + ofs, (short)fy + ofs, 0xFFFFFF);
			sprintf_s(buf, 40, "THR: %d%%", throttle);
			DisplayText(buf, FONT_MEDIUM_IDX, (short)fx + ofs, (short)fy + ofs + s_rowSize, 0xFFFFFF);
		}
	}

out:
	// Add the custom text that will be displayed
	for (int i = 0; i < MAX_TIMED_MESSAGES; i++) {
		if (g_TimedMessages[i].IsExpired())
			continue;
		g_TimedMessages[i].Tick();
		DisplayCenteredText(g_TimedMessages[i].msg, g_TimedMessages[i].font_size_idx,
			g_TimedMessages[i].y, g_TimedMessages[i].color);
	}

	// The frame rate (ShowFPS, or while the frame profiler is on). It's centered above the
	// timed messages (their first row is at 0.189 of the height): with the dynamic cockpit,
	// ClearHUDRegions() erases the 2D HUD's corners (the sensors are at the top), and the
	// text there was never seen.
	if (IsFpsCounterOn() && s_fpsCounter.fps > 0.0)
	{
		char buf[64];
		sprintf_s(buf, 64, "%0.1f fps (%0.2f ms)", s_fpsCounter.fps, s_fpsCounter.frameMs);
		DisplayCenteredText(buf, FONT_MEDIUM_IDX, (short)(0.07f * g_fCurInGameHeight), 0xFFFFFF);
	}

	// Render the additional text
	size_index = 0;
	for (const auto& xwaText : g_xwa_text)
	{
		if (xwaText.textChar == ' ')
		{
			continue;
		}

		IDWriteTextLayout* textLayout = nullptr;

		for (int index = 0; index < 3; index++)
		{
			if (xwaText.fontSize == s_fontSizes[index])
			{
				int layoutIndex = index * 256 + (int)(unsigned char)xwaText.textChar;
				textLayout = s_textLayouts[layoutIndex];
				break;
			}
		}

		if (!textLayout)
		{
			continue;
		}

		if (xwaText.color != brushColor)
		{
			brushColor = xwaText.color;
			s_brush->SetColor(D2D1::ColorF(brushColor));
		}

		float x = (float)s_left + (float)xwaText.positionX * s_scaleX;
		float y = (float)s_top + (float)xwaText.positionY * s_scaleY;

		//textLayout->SetFontStretch(DWRITE_FONT_STRETCH_ULTRA_EXPANDED, { 0, 256 });
		this->_deviceResources->_d2d1RenderTarget->DrawTextLayout(
			D2D1_POINT_2F{ x, y },
			textLayout,
			s_brush);
	}

early_out:
	rtv->EndDraw();
	rtv->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	g_xwa_text.clear();
	g_xwa_text.reserve(4096);

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::RenderRadar()
{
	static ID2D1RenderTarget* s_d2d1RenderTarget = nullptr;
	static DWORD s_displayWidth = 0;
	static DWORD s_displayHeight = 0;
	static ComPtr<ID2D1SolidColorBrush> s_brush;
	static UINT s_left;
	static UINT s_top;
	static float s_scaleX;
	static float s_scaleY;

	if (!g_PrimarySurfaceInitialized)
	{
		s_d2d1RenderTarget = nullptr;
		s_displayWidth = 0;
		s_displayHeight = 0;

		s_brush.Release();
		return;
	}

	this->_deviceResources->BeginAnnotatedEvent(L"RenderRadar");

	if (this->_deviceResources->_d2d1RenderTarget != s_d2d1RenderTarget || this->_deviceResources->_displayWidth != s_displayWidth || this->_deviceResources->_displayHeight != s_displayHeight)
	{
		s_d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		s_displayWidth = this->_deviceResources->_displayWidth;
		s_displayHeight = this->_deviceResources->_displayHeight;

		UINT w;
		UINT h;

		if (g_config.AspectRatioPreserved)
		{
			if (this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth <= this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight)
			{
				w = this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth / this->_deviceResources->_displayHeight;
				h = this->_deviceResources->_backbufferHeight;
			}
			else
			{
				w = this->_deviceResources->_backbufferWidth;
				h = this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight / this->_deviceResources->_displayWidth;
			}
		}
		else
		{
			w = this->_deviceResources->_backbufferWidth;
			h = this->_deviceResources->_backbufferHeight;
		}

		s_left = (this->_deviceResources->_backbufferWidth - w) / 2;
		s_top = (this->_deviceResources->_backbufferHeight - h) / 2;

		s_scaleX = (float)w / (float)this->_deviceResources->_displayWidth;
		s_scaleY = (float)h / (float)this->_deviceResources->_displayHeight;

		this->_deviceResources->_d2d1RenderTarget->CreateSolidColorBrush(D2D1::ColorF(0), &s_brush);
	}

	this->_deviceResources->_d2d1RenderTarget->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	this->_deviceResources->_d2d1RenderTarget->BeginDraw();

	unsigned int brushColor = 0;
	s_brush->SetColor(D2D1::ColorF(brushColor));

	for (const auto& xwaRadar : g_xwa_radar)
	{
		unsigned short si = ((unsigned short*)0x08D9420)[xwaRadar.colorIndex];
		unsigned int esi;

		if (((bool(*)())0x0050DC50)() != 0)
		{
			unsigned short eax = si & 0x001F;
			unsigned short ecx = si & 0x7C00;
			unsigned short edx = si & 0x03E0;

			esi = (eax << 3) | (edx << 6) | (ecx << 9);
		}
		else
		{
			unsigned short eax = si & 0x001F;
			unsigned short edx = si & 0xF800;
			unsigned short ecx = si & 0x07E0;

			esi = (eax << 3) | (ecx << 5) | (edx << 8);
		}

		if (esi != brushColor)
		{
			brushColor = esi;
			s_brush->SetColor(D2D1::ColorF(brushColor));
		}

		float x = s_left + (float)xwaRadar.positionX * s_scaleX;
		float y = s_top + (float)xwaRadar.positionY * s_scaleY;

		float deltaX = 2.0f * s_scaleX;
		float deltaY = 2.0f * s_scaleY;

		this->_deviceResources->_d2d1RenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), deltaX, deltaY), s_brush);
	}

	if (g_xwa_radar_selected_positionX != -1 && g_xwa_radar_selected_positionY != -1)
	{
		s_brush->SetColor(D2D1::ColorF(D2D1::ColorF::Yellow));

		float x = s_left + (float)g_xwa_radar_selected_positionX * s_scaleX;
		float y = s_top + (float)g_xwa_radar_selected_positionY * s_scaleY;

		float deltaX = 4.0f * s_scaleX;
		float deltaY = 4.0f * s_scaleY;

		this->_deviceResources->_d2d1RenderTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), deltaX, deltaY), s_brush);
	}

	this->_deviceResources->_d2d1RenderTarget->EndDraw();
	this->_deviceResources->_d2d1RenderTarget->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	g_xwa_radar.clear();
	g_xwa_radar_selected_positionX = -1;
	g_xwa_radar_selected_positionY = -1;

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::RenderBracket()
{
	static ID2D1RenderTarget* s_d2d1RenderTarget = nullptr;
	static DWORD s_displayWidth = 0;
	static DWORD s_displayHeight = 0;
	// It's probably not necessary to have two brushes, but I don't think it hurts either and
	// I'm doing this just in case brushes can't be shared between different RTVs
	static ComPtr<ID2D1SolidColorBrush> s_brushOffscreen, s_brushDC, s_brush;
	static UINT s_left;
	static UINT s_top;
	static float s_scaleX;
	static float s_scaleY;
	const bool bForceDC = g_bUseSteamVR && g_bMapMode;

	if (!g_PrimarySurfaceInitialized)
	{
		s_d2d1RenderTarget = nullptr;
		s_displayWidth = 0;
		s_displayHeight = 0;

		s_brush.Release();
		s_brushDC.Release();
		s_brushOffscreen.Release();
		return;
	}

	this->_deviceResources->BeginAnnotatedEvent(L"RenderBracket");

	if (this->_deviceResources->_d2d1RenderTarget != s_d2d1RenderTarget || this->_deviceResources->_displayWidth != s_displayWidth || this->_deviceResources->_displayHeight != s_displayHeight)
	{
		s_d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		s_displayWidth = this->_deviceResources->_displayWidth;
		s_displayHeight = this->_deviceResources->_displayHeight;

		UINT w;
		UINT h;

		if (g_config.AspectRatioPreserved)
		{
			if (this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth <= this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight)
			{
				w = this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth / this->_deviceResources->_displayHeight;
				h = this->_deviceResources->_backbufferHeight;
			}
			else
			{
				w = this->_deviceResources->_backbufferWidth;
				h = this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight / this->_deviceResources->_displayWidth;
			}
		}
		else
		{
			w = this->_deviceResources->_backbufferWidth;
			h = this->_deviceResources->_backbufferHeight;
		}

		s_left = (this->_deviceResources->_backbufferWidth - w) / 2;
		s_top = (this->_deviceResources->_backbufferHeight - h) / 2;

		s_scaleX = (float)w / (float)this->_deviceResources->_displayWidth;
		s_scaleY = (float)h / (float)this->_deviceResources->_displayHeight;

		this->_deviceResources->_d2d1OffscreenRenderTarget->CreateSolidColorBrush(D2D1::ColorF(0), &s_brushOffscreen);
		this->_deviceResources->_d2d1DCRenderTarget->CreateSolidColorBrush(D2D1::ColorF(0), &s_brushDC);
	}

	this->_deviceResources->_d2d1OffscreenRenderTarget->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	this->_deviceResources->_d2d1OffscreenRenderTarget->BeginDraw();

	this->_deviceResources->_d2d1DCRenderTarget->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	this->_deviceResources->_d2d1DCRenderTarget->BeginDraw();

	unsigned int brushColor = 0;
	s_brushOffscreen->SetColor(D2D1::ColorF(brushColor));
	s_brushDC->SetColor(D2D1::ColorF(brushColor));

	for (const auto& xwaBracket : g_xwa_bracket)
	{
		unsigned short si = ((unsigned short*)0x08D9420)[xwaBracket.colorIndex];
		unsigned int esi;

		if (((bool(*)())0x0050DC50)() != 0)
		{
			unsigned short eax = si & 0x001F;
			unsigned short ecx = si & 0x7C00;
			unsigned short edx = si & 0x03E0;

			esi = (eax << 3) | (edx << 6) | (ecx << 9);
		}
		else
		{
			unsigned short eax = si & 0x001F;
			unsigned short edx = si & 0xF800;
			unsigned short ecx = si & 0x07E0;

			esi = (eax << 3) | (ecx << 5) | (edx << 8);
		}

		if (esi != brushColor)
		{
			brushColor = esi;
			s_brushOffscreen->SetColor(D2D1::ColorF(brushColor));
			s_brushDC->SetColor(D2D1::ColorF(brushColor));
		}

		static float variableScale = 5.0f;

		float posX = s_left + (float)xwaBracket.positionX * s_scaleX;
		float posY = s_top + (float)xwaBracket.positionY * s_scaleY;
		float posW = (float)xwaBracket.width * s_scaleX;
		float posH = (float)xwaBracket.height * s_scaleY;
		float posSide = 0.125;

		if (xwaBracket.isSubComponent)
		{
			const float centerX = posX + 0.5f * posW;
			const float centerY = posY + 0.5f * posH;
			// variableScale goes from 5 to 0. Here we normalize it to a different range:
			const float bracketScale = 0.7f + 0.3f * (variableScale / 5.0f);
			posH *= bracketScale;
			posW *= bracketScale;

			posX = centerX - 0.5f * posW;
			posY = centerY - 0.5f * posH;
		}

		float centerX = posX + posW * 0.5f;
		float centerY = posY + posH * 0.5f;

		// Original version:
		float strokeWidth = 2.0f * min(s_scaleX, s_scaleY);
		float extraScale = 2.0f;
		if (g_EnhancedHUDData.Enabled && xwaBracket.isSubComponent)
		{
			extraScale += variableScale;
			posSide += 0.03f * variableScale;
		}
		// This version makes the stroke change its width
		//float strokeWidth = extraScale * min(s_scaleX, s_scaleY);

		// Update variableScale:
		if (g_EnhancedHUDData.Enabled && xwaBracket.isSubComponent)
		{
			variableScale -= 5.0f * g_HiResTimer.elapsed_s;
			if (variableScale < 0.0f) variableScale = 5.0f;
		}

		bool fill = xwaBracket.width <= 4 || xwaBracket.height <= 4;
		// Select the DC RTV if this bracket was classified as belonging to
		// the Dynamic Cockpit display
		ID2D1RenderTarget *rtv = (xwaBracket.DC || bForceDC) ? this->_deviceResources->_d2d1DCRenderTarget : this->_deviceResources->_d2d1OffscreenRenderTarget;
		s_brush = xwaBracket.DC ? s_brushDC : s_brushOffscreen;

		if (fill)
		{
			rtv->FillRectangle(D2D1::RectF(posX, posY, posX + posW, posY + posH), s_brush);
		}
		else
		{
			// top left
			rtv->DrawLine(D2D1::Point2F(posX, posY), D2D1::Point2F(posX + posW * posSide, posY), s_brush, strokeWidth);
			rtv->DrawLine(D2D1::Point2F(posX, posY), D2D1::Point2F(posX, posY + posH * posSide), s_brush, strokeWidth);

			// top right
			rtv->DrawLine(D2D1::Point2F(posX + posW - posW * posSide, posY), D2D1::Point2F(posX + posW, posY), s_brush, strokeWidth);
			rtv->DrawLine(D2D1::Point2F(posX + posW, posY), D2D1::Point2F(posX + posW, posY + posH * posSide), s_brush, strokeWidth);

			// bottom left
			rtv->DrawLine(D2D1::Point2F(posX, posY + posH - posH * posSide), D2D1::Point2F(posX, posY + posH), s_brush, strokeWidth);
			rtv->DrawLine(D2D1::Point2F(posX, posY + posH), D2D1::Point2F(posX + posW * posSide, posY + posH), s_brush, strokeWidth);

			// bottom right
			rtv->DrawLine(D2D1::Point2F(posX + posW - posW * posSide, posY + posH), D2D1::Point2F(posX + posW, posY + posH), s_brush, strokeWidth);
			rtv->DrawLine(D2D1::Point2F(posX + posW, posY + posH - posH * posSide), D2D1::Point2F(posX + posW, posY + posH), s_brush, strokeWidth);
		}
	}

	this->_deviceResources->_d2d1DCRenderTarget->EndDraw();
	this->_deviceResources->_d2d1DCRenderTarget->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	this->_deviceResources->_d2d1OffscreenRenderTarget->EndDraw();
	this->_deviceResources->_d2d1OffscreenRenderTarget->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	// Need to set s_brush to NULL to avoid dangling references. Otherwise, we may get
	// crashes when exiting.
	s_brush = nullptr;
	g_xwa_bracket.clear();

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::RenderTrianglePointer()
{
	static ID2D1RenderTarget* s_d2d1RenderTarget = nullptr;
	static DWORD s_displayWidth  = 0;
	static DWORD s_displayHeight = 0;
	static ComPtr<ID2D1SolidColorBrush> s_brush;
	static float scale = 1.0f;

	const bool bTriangleInvisible = (g_TriangleCentroid.x < 0.0f || g_TriangleCentroid.y < 0.0f);
	if (bTriangleInvisible)
		return;

	if (!g_PrimarySurfaceInitialized)
	{
		s_d2d1RenderTarget = nullptr;
		s_displayWidth     = 0;
		s_displayHeight    = 0;

		s_brush.Release();
		return;
	}

	this->_deviceResources->BeginAnnotatedEvent(L"RenderTrianglePointer");

	ID2D1RenderTarget *rtv = this->_deviceResources->_d2d1OffscreenRenderTarget;

	if (this->_deviceResources->_d2d1RenderTarget != s_d2d1RenderTarget ||
		this->_deviceResources->_displayWidth != s_displayWidth ||
		this->_deviceResources->_displayHeight != s_displayHeight)
	{
		s_d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		s_displayWidth     = this->_deviceResources->_displayWidth;
		s_displayHeight    = this->_deviceResources->_displayHeight;
		rtv->CreateSolidColorBrush(D2D1::ColorF(0), &s_brush);
	}

	rtv->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	rtv->BeginDraw();

	// ig = In-Game, sc = Screen-Coords
	Vector2 igCenter = 0.5f * Vector2(g_fCurInGameWidth, g_fCurInGameHeight);
	Vector2 igTriVector = g_TriangleCentroid - igCenter;
	igTriVector.normalize();

	// g_fTrianglePointerDist is in normalized [0..1] UV coords, so we need to
	// convert it to in-game coords:
	const float avgIgSize = (g_fCurInGameWidth + g_fCurInGameHeight) * 0.5f;
	const float triDist = 2.0f * g_fTrianglePointerDist * avgIgSize;
	Vector2 igTriPos = igCenter + triDist * igTriVector;

	// Compute the size of the new triangle pointer in screen coords:
	const float avgScSize = (g_fCurScreenWidth + g_fCurScreenHeight) * 0.5f;
	// "scale" is a static variable that makes the triangle pulsate
	const float triSize = 0.01f * g_fTrianglePointerSize * scale * avgScSize;

	Vector2 scTriPos, scCenter;
	InGameToScreenCoords(igTriPos.x, igTriPos.y, &scTriPos.x, &scTriPos.y);
	InGameToScreenCoords(igCenter.x, igCenter.y, &scCenter.x, &scCenter.y);

	Vector2 scTriVector = scTriPos - scCenter;
	scTriVector.normalize();
	Vector2 scOrthoTriVector = Vector2(-scTriVector.y, scTriVector.x);

	Vector2 P, Q, R;
	s_brush->SetColor(D2D1::ColorF(0xFFFF00));

	// Render the triangle:
	P = scTriPos + 0.7f * triSize * scOrthoTriVector;
	Q = scTriPos + 2.0f * triSize * scTriVector;
	R = scTriPos - 0.7f * triSize * scOrthoTriVector;
	//rtv->DrawLine(D2D1::Point2F(P.x, P.y), D2D1::Point2F(Q.x, Q.y), s_brush, 4.0f);
	//rtv->DrawLine(D2D1::Point2F(Q.x, Q.y), D2D1::Point2F(R.x, R.y), s_brush, 4.0f);
	//rtv->DrawLine(D2D1::Point2F(R.x, R.y), D2D1::Point2F(P.x, P.y), s_brush, 4.0f);

	ID2D1Factory* pFactory = this->_deviceResources->_d2d1Factory;
	if (pFactory != nullptr)
	{
		ID2D1PathGeometry* pathGeometry = nullptr;
		ID2D1GeometrySink* pSink = nullptr;
		pFactory->CreatePathGeometry(&pathGeometry);
		pathGeometry->Open(&pSink);
		pSink->BeginFigure(D2D1::Point2F(P.x, P.y), D2D1_FIGURE_BEGIN_FILLED);
		pSink->AddLine(D2D1::Point2F(Q.x, Q.y));
		pSink->AddLine(D2D1::Point2F(R.x, R.y));
		pSink->EndFigure(D2D1_FIGURE_END_CLOSED);
		pSink->Close();
		pSink->Release();

		if (pathGeometry != nullptr)
			rtv->FillGeometry(pathGeometry, s_brush);
		pathGeometry->Release();
	}

	rtv->EndDraw();
	rtv->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	// Make the triangle pointer pulsate:
	scale += 1.0f * g_HiResTimer.elapsed_s;
	if (scale > 1.3f)
		scale = 1.0f;

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::ClearEnhancedHUD()
{
	ID2D1RenderTarget *rtv = _deviceResources->_d2d1EnhancedHUDRenderTarget;
	rtv->SaveDrawingState(_deviceResources->_d2d1DrawingStateBlock);
	rtv->BeginDraw();
	rtv->Clear(NULL);
	rtv->EndDraw();
	rtv->RestoreDrawingState(_deviceResources->_d2d1DrawingStateBlock);
}

void PrimarySurface::RenderEnhancedHUDBars(bool bDestroyed)
{
	if (!g_EnhancedHUDData.displayBars || *g_playerInHangar)
		return;

	static ID2D1RenderTarget* s_d2d1RenderTarget = nullptr;
	static DWORD s_displayWidth  = 0;
	static DWORD s_displayHeight = 0;
	static ComPtr<ID2D1SolidColorBrush> s_shieldsBrush, s_hullBrush, s_sysBrush, s_boxBrush;
	static UINT s_left;
	static UINT s_top;
	static float s_scaleX;
	static float s_scaleY;

	if (!g_PrimarySurfaceInitialized)
	{
		s_d2d1RenderTarget = nullptr;
		s_displayWidth = 0;
		s_displayHeight = 0;

		s_shieldsBrush.Release();
		s_hullBrush.Release();
		s_sysBrush.Release();
		s_boxBrush.Release();
		return;
	}

	this->_deviceResources->BeginAnnotatedEvent(L"RenderEnhancedHUDBars");

	if (this->_deviceResources->_d2d1RenderTarget != s_d2d1RenderTarget || this->_deviceResources->_displayWidth != s_displayWidth || this->_deviceResources->_displayHeight != s_displayHeight)
	{
		s_d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		s_displayWidth     = this->_deviceResources->_displayWidth;
		s_displayHeight    = this->_deviceResources->_displayHeight;

		UINT w;
		UINT h;

		if (g_config.AspectRatioPreserved)
		{
			if (this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth <= this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight)
			{
				w = this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth / this->_deviceResources->_displayHeight;
				h = this->_deviceResources->_backbufferHeight;
			}
			else
			{
				w = this->_deviceResources->_backbufferWidth;
				h = this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight / this->_deviceResources->_displayWidth;
			}
		}
		else
		{
			w = this->_deviceResources->_backbufferWidth;
			h = this->_deviceResources->_backbufferHeight;
		}

		s_left = (this->_deviceResources->_backbufferWidth - w) / 2;
		s_top  = (this->_deviceResources->_backbufferHeight - h) / 2;

		s_scaleX = (float)w / (float)this->_deviceResources->_displayWidth;
		s_scaleY = (float)h / (float)this->_deviceResources->_displayHeight;

		this->_deviceResources->_d2d1EnhancedHUDRenderTarget->CreateSolidColorBrush(D2D1::ColorF(g_EnhancedHUDData.shieldsCol, 1.0f), &s_shieldsBrush);
		this->_deviceResources->_d2d1EnhancedHUDRenderTarget->CreateSolidColorBrush(D2D1::ColorF(0x0000FF00, 1.0f), &s_hullBrush);
		this->_deviceResources->_d2d1EnhancedHUDRenderTarget->CreateSolidColorBrush(D2D1::ColorF(g_EnhancedHUDData.sysCol, 1.0f), &s_sysBrush);
		this->_deviceResources->_d2d1EnhancedHUDRenderTarget->CreateSolidColorBrush(D2D1::ColorF(0x0, 0.4f), &s_boxBrush);
	}

	ID2D1RenderTarget *rtv = this->_deviceResources->_d2d1EnhancedHUDRenderTarget;
	rtv->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	rtv->BeginDraw();

	// Draw a semi-transparent dark box behind the text to make it more readable
	if (!g_bUseSteamVR && g_EnhancedHUDData.bgTextBoxEnabled && g_EnhancedHUDData.bgTextBoxComputed)
	{
		const Box& srcBox = g_EnhancedHUDData.bgTextBox;
		Box box;
		InGameToScreenCoords(srcBox.x0, srcBox.y0, &box.x0, &box.y0);
		InGameToScreenCoords(srcBox.x1, srcBox.y1, &box.x1, &box.y1);
		box.x0 -= 8.0f; box.y0 -= 8.0f;
		box.x1 += 8.0f; box.y1 += 8.0f;
		rtv->FillRectangle(D2D1::RectF(box.x0, box.y0, box.x1, box.y1), s_boxBrush);
	}

	if (!bDestroyed)
	{
		const auto& xwaBracket = g_curTargetBracket;
		float posX = s_left + (float)xwaBracket.positionX * s_scaleX;
		float posY = s_top  + (float)xwaBracket.positionY * s_scaleY;
		float posW = (float)xwaBracket.width  * s_scaleX;
		float posH = (float)xwaBracket.height * s_scaleY;

		float centerX = posX + posW * 0.5f;
		float centerY = posY + posH * 0.5f;

		// Don't render the bars if the bracket is out of view
		{
			const int bracketCenterX = xwaBracket.positionX + xwaBracket.width / 2;
			const int bracketCenterY = xwaBracket.positionY + xwaBracket.height / 2;
			if (bracketCenterX < 0 || bracketCenterX >(int)g_fCurInGameWidth &&
			    bracketCenterY < 0 || bracketCenterY >(int)g_fCurInGameHeight)
				goto out;
		}

		// Original version:
		float strokeWidth = 2.0f * min(s_scaleX, s_scaleY);

		// Render bars for shields, hull and sys:
		const float strokeSize = g_EnhancedHUDData.barStrokeSize;

		const float minBarW = g_EnhancedHUDData.minBarW;
		const float maxBarW = g_EnhancedHUDData.maxBarW;
		const float barH    = g_EnhancedHUDData.barH;
		const float gapH    = g_EnhancedHUDData.gapH;
		const float shd     = g_EnhancedHUDData.tgtShds / 100.0f;
		const float hull    = g_EnhancedHUDData.tgtHull / 100.0f;
		const float sys     = g_EnhancedHUDData.tgtSys / 100.0f;
		float barW = g_bUseSteamVR ? maxBarW : max(minBarW, min(maxBarW, posW * 0.7f));
		constexpr float vrCenterX = VR_ENHANCED_HUD_BUFFER_SIZE / 2.0f;
		constexpr float vrCenterY = VR_ENHANCED_HUD_BUFFER_SIZE / 2.0f;

		// Let's make the hull change color depending on its value
		float3 hullCol;
		if (hull > 0.5f)
			hullCol = lerp(g_EnhancedHUDData.hullCol2, g_EnhancedHUDData.hullCol1, (hull - 0.5f) / 0.5f);
		else
			hullCol = lerp(g_EnhancedHUDData.hullCol3, g_EnhancedHUDData.hullCol2, hull / 0.5f);
		s_hullBrush->SetColor(D2D1::ColorF(hullCol.x, hullCol.y, hullCol.z));

		if (g_bUseSteamVR || (!g_bUseSteamVR && !g_EnhancedHUDData.verticalBarLayout))
		{
			const float centerX = g_bUseSteamVR ? vrCenterX : posX + posW * 0.5f;
			const float startX  = centerX - barW * 0.5f;
			float y = g_bUseSteamVR ? vrCenterY : posY + posH + gapH;

			// Group box: this box encompasses all bars
			g_EnhancedHUDData.barsBox.x0 = startX;
			g_EnhancedHUDData.barsBox.x1 = startX + barW;
			g_EnhancedHUDData.barsBox.y0 = y;

			// Individual boxes
			g_EnhancedHUDData.shdBarBox.x0 = g_EnhancedHUDData.barsBox.x0;
			g_EnhancedHUDData.shdBarBox.x1 = g_EnhancedHUDData.barsBox.x1;

			g_EnhancedHUDData.hullBarBox.x0 = g_EnhancedHUDData.barsBox.x0;
			g_EnhancedHUDData.hullBarBox.x1 = g_EnhancedHUDData.barsBox.x1;

			g_EnhancedHUDData.sysBarBox.x0 = g_EnhancedHUDData.barsBox.x0;
			g_EnhancedHUDData.sysBarBox.x1 = g_EnhancedHUDData.barsBox.x1;

			g_EnhancedHUDData.shdBarBox.y0 = y;
			g_EnhancedHUDData.shdBarBox.y1 = y + barH;
			if (g_EnhancedHUDData.tgtShds >= 0)
			{
				s_shieldsBrush->SetColor(D2D1::ColorF(g_EnhancedHUDData.shieldsCol));
				rtv->DrawRectangle(D2D1::RectF(startX, y, startX + barW, y + barH), s_shieldsBrush, strokeSize);
				rtv->FillRectangle(D2D1::RectF(startX, y, startX + min(1.0f, shd) * barW, y + barH), s_shieldsBrush);
				// Shields can go up to 200%, in that case, we draw another bar on top of the first one:
				if (shd > 1.0f)
				{
					s_shieldsBrush->SetColor(D2D1::ColorF(g_EnhancedHUDData.overShdCol));
					rtv->FillRectangle(D2D1::RectF(startX, y, startX + (shd - 1.0f) * barW, y + barH), s_shieldsBrush);
				}
			}
			y += barH + gapH;

			g_EnhancedHUDData.hullBarBox.y0 = y;
			g_EnhancedHUDData.hullBarBox.y1 = y + barH;
			if (g_EnhancedHUDData.tgtHull >= 0)
			{
				rtv->DrawRectangle(D2D1::RectF(startX, y, startX + barW, y + barH), s_hullBrush, strokeSize);
				rtv->FillRectangle(D2D1::RectF(startX, y, startX + hull * barW, y + barH), s_hullBrush);
			}
			y += barH + gapH;

			g_EnhancedHUDData.barsBox.y1 = y;

			g_EnhancedHUDData.sysBarBox.y0 = y;
			g_EnhancedHUDData.sysBarBox.y1 = y + barH;
			// Only display the sys bar when there's damage
			if (g_EnhancedHUDData.tgtSys >= 0 && g_EnhancedHUDData.tgtSys < 100)
			{
				rtv->DrawRectangle(D2D1::RectF(startX, y, startX + barW, y + barH), s_sysBrush, strokeSize);
				rtv->FillRectangle(D2D1::RectF(startX, y, startX + sys * barW, y + barH), s_sysBrush);
				g_EnhancedHUDData.barsBox.y1 += (barH + gapH);
			}
			g_EnhancedHUDData.barsBoxComputed = true;
		}
		else
		{
			const float centerY = posY + posH * 0.5f;
			const float startY  = centerY + barW * 0.5f;
			if (g_EnhancedHUDData.tgtShds >= 0)
			{
				const float x = posX - gapH - barH;
				s_shieldsBrush->SetColor(D2D1::ColorF(g_EnhancedHUDData.shieldsCol));
				rtv->DrawRectangle(D2D1::RectF(x, startY, posX - gapH, startY - barW), s_shieldsBrush, strokeSize);
				rtv->FillRectangle(D2D1::RectF(x, startY, posX - gapH, startY - min(1.0f, shd) * barW), s_shieldsBrush);
				// Shields can go up to 200%, in that case, we draw another bar on top of the first one:
				if (shd > 1.0f)
				{
					s_shieldsBrush->SetColor(D2D1::ColorF(g_EnhancedHUDData.overShdCol));
					rtv->FillRectangle(D2D1::RectF(posX - gapH - barH, startY, posX - gapH, startY - (shd - 1.0f) * barW), s_shieldsBrush);
				}
			}

			if (g_EnhancedHUDData.tgtHull >= 0)
			{
				const float x = posX + posW + gapH;
				rtv->DrawRectangle(D2D1::RectF(x, startY, x + barH, startY - barW), s_hullBrush, strokeSize);
				rtv->FillRectangle(D2D1::RectF(x, startY, x + barH, startY - hull * barW), s_hullBrush);
			}

			// Only display the sys bar when there's damage
			if (g_EnhancedHUDData.tgtSys >= 0 && g_EnhancedHUDData.tgtSys < 100)
			{
				const float centerX = posX + posW * 0.5f;
				const float startX  = centerX - barW * 0.5f;
				float y = posY + posH + gapH;

				rtv->DrawRectangle(D2D1::RectF(startX, y, startX + barW, y + barH), s_sysBrush, strokeSize);
				rtv->FillRectangle(D2D1::RectF(startX, y, startX + sys * barW, y + barH), s_sysBrush);
			}
		}
	}

out:
	this->_deviceResources->_d2d1EnhancedHUDRenderTarget->EndDraw();
	this->_deviceResources->_d2d1EnhancedHUDRenderTarget->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	this->_deviceResources->EndAnnotatedEvent();
}

void PrimarySurface::CacheBracketsVR()
{
	const bool bExternalCamera = g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME &&
		PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;

	// Save the current projection constants
	float f0 = *(float*)0x08C1600;
	float f1 = *(float*)0x0686ACC;
	float f2 = *(float*)0x080ACF8;
	float f3 = *(float*)0x07B33C0;
	float f4 = *(float*)0x064D1AC;

	if (bExternalCamera)
	{
		// These are the constants used when rendering the cockpit. The HUD is not at the center
		// of the screen when using these:
		*(float*)0x08C1600 = g_f0x08C1600;
		*(float*)0x0686ACC = g_f0x0686ACC;
		*(float*)0x080ACF8 = g_f0x080ACF8;
		*(float*)0x07B33C0 = g_f0x07B33C0;
		*(float*)0x064D1AC = g_f0x064D1AC;
	}

	const float Zfar = *(float*)0x05B46B4;
	unsigned int brushColor = 0;
	const Vector4 screenCenter = Vector4(g_fCurInGameWidth / 2.0f, g_fCurInGameHeight / 2.0f, 0, 1);
	// Back-project the center of the screen:
	float X, Y, desiredZ = 65536.0f;
	// The following division is correct. Znear is actually greater than Zfar because the
	// depth is inverted (0 is far, 1 is close). It's also normalized.
	float Z = Zfar / (desiredZ * METERS_TO_OPT + Zfar);
	float3 C = InverseTransformProjectionScreen({ screenCenter.x, screenCenter.y, Z, Z }); // CacheBracketsVR
	C.y = -C.y;
	C.z = -C.z;

	// Let's measure the width of the stroke now:
	constexpr float STROKE_WIDTH_PX = 1.0f;
	X = screenCenter.x + STROKE_WIDTH_PX;
	Y = screenCenter.y;
	float3 U = InverseTransformProjectionScreen({ X, Y, Z, Z }); // CacheBracketsVR
	// This is the width of the stroke in OPT coordinates at the given depth
	const float strokeWidthOPT = fabs(C.x - U.x);

	g_curTargetBracketVRCaptured = false;
	g_curSubCmpBracketVRCaptured = false;
	for (const auto& xwaBracket : g_xwa_bracket)
	{
		unsigned short si = ((unsigned short*)0x08D9420)[xwaBracket.colorIndex];
		unsigned int esi;

		if (((bool(*)())0x0050DC50)() != 0)
		{
			unsigned short eax = si & 0x001F;
			unsigned short ecx = si & 0x7C00;
			unsigned short edx = si & 0x03E0;

			esi = (eax << 3) | (edx << 6) | (ecx << 9);
		}
		else
		{
			unsigned short eax = si & 0x001F;
			unsigned short edx = si & 0xF800;
			unsigned short ecx = si & 0x07E0;

			esi = (eax << 3) | (ecx << 5) | (edx << 8);
		}

		if (esi != brushColor)
		{
			brushColor = esi;
		}

		// Skip brackets that should be rendered in the CMD:
		//if (xwaBracket.DC)
		//	continue;

		// xwaBracket is in in-game coords.
		// xwaBracket.positionX/Y is the top-left corner, so adding halfWidth/Height gives us
		// the center of the bracket:
		X = (float)(xwaBracket.positionX + xwaBracket.width  / 2.0f);
		Y = (float)(xwaBracket.positionY + xwaBracket.height / 2.0f);
		float3 V = InverseTransformProjectionScreen({ X, Y, Z, Z }); // CacheBracketsVR
		V.y = -V.y;
		V.z = -V.z;

		// This would be the lower-right corner of the bracket. Measuring it from the center
		// of the screen also works.
		X = screenCenter.x + xwaBracket.width  / 2.0f;
		Y = screenCenter.y + xwaBracket.height / 2.0f;
		float3 W = InverseTransformProjectionScreen({ X, Y, Z, Z }); // CacheBracketsVR
		W.y = -W.y;
		W.z = -W.z;

		BracketVR bracketVR;
		bracketVR.posOPT       = { V.x, V.z, V.y };
		bracketVR.halfWidthOPT = fabs(W.x - C.x);
		bracketVR.widthPix     = xwaBracket.width;
		bracketVR.strokeWidth  = strokeWidthOPT / (2.0f * bracketVR.halfWidthOPT);
		bracketVR.color.x = (float)((brushColor >> 16) & 0xFF) / 255.0f;
		bracketVR.color.y = (float)((brushColor >>  8) & 0xFF) / 255.0f;
		bracketVR.color.z = (float)((brushColor >>  0) & 0xFF) / 255.0f;
		bracketVR.isSubComponent = xwaBracket.isSubComponent;
		g_bracketsVR.push_back(bracketVR);

		if (g_EnhancedHUDData.Enabled)
		{
			if (xwaBracket.isCurrentTarget)
			{
				// For the enhanced HUD, we'll add a special bracket just to render the text.
				g_curTargetBracketVR = bracketVR;
				g_curTargetBracketVRCaptured = true;
			}
			if (xwaBracket.isSubComponent)
			{
				g_curSubCmpBracketVR = bracketVR;
				g_curSubCmpBracketVRCaptured = true;
			}
		}
	}
	g_xwa_bracket.clear();

	// Restore the original projection deltas
	if (bExternalCamera)
	{
		*(float*)0x08C1600 = f0;
		*(float*)0x0686ACC = f1;
		*(float*)0x080ACF8 = f2;
		*(float*)0x07B33C0 = f3;
		*(float*)0x064D1AC = f4;
	}

	// This method should only be called in VR mode:
	EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
	renderer->RenderVRBrackets();
}

void RenderSkyBox()
{
	if (g_iPresentCounter <= PLAYERDATATABLE_MIN_SAFE_FRAME) return;
	if (!g_bRendering3D || g_playerIndex == nullptr) return;
	if (g_HyperspacePhaseFSM != HS_INIT_ST) return;

	const bool bExternalCamera = g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME &&
		PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;

	// DEBUG: Replace the sides of the texture map with custom data. In this case, the sides
	// will be painted different colors.
#ifdef DISABLED
	auto& resources = _deviceResources;
	auto& context = resources->_d3dDeviceContext;
	bool bFirstTime = true;
	if (bFirstTime)
	{
		D3D11_BOX box;
		box.left = 0;
		box.top = 0;
		box.front = 0;
		box.right = 1024;
		box.bottom = 1024;
		box.back = 1;
		float colors[6][4] = {
			{ 1.0f, 0.0f, 0.0f, 1.0f },
			{ 0.0f, 1.0f, 0.0f, 1.0f },
			{ 0.0f, 0.0f, 1.0f, 1.0f },

			{ 0.0f, 1.0f, 1.0f, 1.0f },
			{ 1.0f, 0.0f, 1.0f, 1.0f },
			{ 1.0f, 1.0f, 0.0f, 1.0f }
		};

		for (int i = 0; i < 6; i++)
		{
			context->ClearRenderTargetView(resources->_shadertoyRTV, colors[i]);
			context->ResolveSubresource(resources->_shadertoyBuf, 0, resources->_shadertoyBufMSAA, 0, BACKBUFFER_FORMAT);
			context->CopySubresourceRegion(resources->_textureCube, i, 0, 0, 0,
				resources->_shadertoyBuf, 0, &box);
		}
		bFirstTime = true;
	}
#endif

	const float Zfar = *(float*)0x05B46B4;
	// Save the current projection constants
	float f0 = *(float*)0x08C1600;
	float f1 = *(float*)0x0686ACC;
	float f2 = *(float*)0x080ACF8;
	float f3 = *(float*)0x07B33C0;
	float f4 = *(float*)0x064D1AC;

	if (bExternalCamera)
	{
		// These are the constants used when rendering the cockpit. The HUD is not at the center
		// of the screen when using these:
		*(float*)0x08C1600 = g_f0x08C1600;
		*(float*)0x0686ACC = g_f0x0686ACC;
		*(float*)0x080ACF8 = g_f0x080ACF8;
		*(float*)0x07B33C0 = g_f0x07B33C0;
		*(float*)0x064D1AC = g_f0x064D1AC;
	}

	//Matrix4 Heading;
	//GetHyperspaceEffectMatrix(&Heading);
	//GetCockpitViewMatrix(&Heading);
	Vector4 Rs, Us, Fs;
	Matrix4 Heading, ViewMatrix;
	if (g_bUseSteamVR)
	{
		Heading = GetCurrentHeadingMatrix(Rs, Us, Fs, false);
		ViewMatrix = g_VSMatrixCB.fullViewMat; // See RenderSpeedEffect() for details
		ViewMatrix.invert();
		Matrix4 S = Matrix4().scale(-1, -1, 1);
		ViewMatrix = S * ViewMatrix * S * Heading;

		// DEBUG:
		//Vector4 U = ViewMatrix * Vector4(0, 0, 1, 0);
		//Vector4 F = ViewMatrix * Vector4(0, -1, 0, 0);
		//g_VRGeometryCBuffer.U = float4(U.x, U.y, U.z, 0);
		//g_VRGeometryCBuffer.F = float4(F.x, F.y, F.z, 0);
		//log_debug_vr("Up: %0.3f, %0.3f, %0.3f", U.x, U.y, U.z);
		//log_debug_vr("Fd: %0.3f, %0.3f, %0.3f", F.x, F.y, F.z);

		// ViewMatrix maps OPT-World coords to "Normal Mapping"/DX11 Viewspace coords:
		// X+ (Rt, OPT) maps to X+
		// Z+ (Up, OPT) maps to Y+
		// Y- (Fd, OPT) maps to Z+
		// In order to map from DX11 Viewspace coords to DX11 World coords, we need
		// to invert ViewMatrix and then rename Z+ --> Y+ and Z+ --> Y-
		Matrix4 swapScale({ 1,0,0,0,  0,0,1,0,  0,-1,0,0,  0,0,0,1 });
		// Finally, the skymap appears to be upside down, so let's rotate it around the
		// Z axis to recover the regular orientation:
		Matrix4 SkyMapRotation = Matrix4().rotateZ(180.0f);
		ViewMatrix.invert();
		g_VRGeometryCBuffer.viewMat = SkyMapRotation * swapScale * ViewMatrix;
	}
	else
	{
		// Non-VR path:
		Matrix4 swap({ 1,0,0,0,  0,0,1,0,  0,1,0,0,  0,0,0,1 });

		Matrix4 Heading = GetPlayerCraftMatrix(Rs, Us, Fs, 1.0f, true, false);
		GetCockpitViewMatrixSpeedEffect(&ViewMatrix, true);
		ViewMatrix = swap * Heading * swap * ViewMatrix;
		g_VRGeometryCBuffer.viewMat = ViewMatrix;
	}

	static bool bBracketIsCached = false;
	static BracketVR screenBracket = {};

	// Add a single bracket covering the whole screen
	g_bracketsVR.clear();
	if (!bBracketIsCached)
	{
		float W = g_fCurInGameWidth;
		float H = g_fCurInGameHeight;
		float desiredZ = 65536.0f;
		float X = W / 2.0f, Y = H / 2.0f;
		float Z = Zfar / (desiredZ * METERS_TO_OPT);
		float3 P = InverseTransformProjectionScreen({ X, Y, Z, Z });
		P.y = -P.y;
		P.z = -P.z;

		float3 Q = InverseTransformProjectionScreen({ X + W, Y + H, Z, Z });
		Q.y = -Q.y;
		Q.z = -Q.z;

		screenBracket.posOPT.x = P.x;
		screenBracket.posOPT.y = P.z;
		screenBracket.posOPT.z = P.y;
		screenBracket.halfWidthOPT = fabs(Q.x - P.x);
		screenBracket.color = Vector3(1, 1, 1);
		//if (g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME) bBracketIsCached = true;
	}
	g_bracketsVR.push_back(screenBracket);

	// Restore the original projection deltas
	if (bExternalCamera)
	{
		*(float*)0x08C1600 = f0;
		*(float*)0x0686ACC = f1;
		*(float*)0x080ACF8 = f2;
		*(float*)0x07B33C0 = f3;
		*(float*)0x064D1AC = f4;
	}

	EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
	renderer->RenderSkyBox(false);
}

bool PrimarySurface::RenderSkyCylinder()
{
	if (!g_bRendering3D) return false;

	const bool bExternalCamera = g_iPresentCounter > PLAYERDATATABLE_MIN_SAFE_FRAME &&
		PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	const bool bPlayerInHangar = *g_playerInHangar;

	if (g_bUseSteamVR)
	{
		if (bPlayerInHangar)
		{
			// If VR is on, and we're in the hangar and inside the cockpit, then we don't need to run
			// this code. In fact, we only need this for VR + Exterior view, but it's nice to see this
			// working inside the cockpit as well.
			if (!bExternalCamera)
				return false;
		}
	}
	else
	{
		// In Non-VR mode, the mouse look code follows a different path -- which I won't bother
		// coding for!
		if (bPlayerInHangar)
			return false;
	}

	Vector4 Rs, Us, Fs;
	Matrix4 ViewMatrix;
	Matrix4 Heading = GetPlayerCraftMatrix(Rs, Us, Fs, -1.0f, false, false);
	if (g_bUseSteamVR)
	{
		Matrix4 swap({ 1,0,0,0,  0,0,1,0,  0,1,0,0,  0,0,0,1 });
		ViewMatrix = g_VSMatrixCB.fullViewMat; // See RenderSpeedEffect() for details
		ViewMatrix.invert();
		ViewMatrix = swap * ViewMatrix * swap * Heading;
	}
	else
	{
		// Non-VR path:
		GetCockpitViewMatrixSpeedEffectOPTSys(&ViewMatrix, false);
		ViewMatrix = ViewMatrix * Heading;
	}
	g_VRGeometryCBuffer.viewMat = ViewMatrix;

	EffectsRenderer* renderer = (EffectsRenderer*)g_current_renderer;
	renderer->RenderSkyCylinder();
	return true;
}

/*
 * Renders synthetic DC elements, like the Laser and Ion energy levels and the Throttle-as-a-bar
 */
void PrimarySurface::RenderSynthDCElems()
{
	static ID2D1RenderTarget* s_d2d1RenderTarget = nullptr;
	static DWORD s_displayWidth = 0;
	static DWORD s_displayHeight = 0;
	static ComPtr<ID2D1SolidColorBrush> s_gray_brush, s_content_brush;
	D2D1_RECT_F rect;
	DCElemSrcBox *dcElemSrcBox;
	bool bExternalCamera = PlayerDataTable[*g_playerIndex].Camera.ExternalCamera;
	//static UINT s_left;
	//static UINT s_top;
	//static float s_scaleX;
	//static float s_scaleY;

	if (!g_PrimarySurfaceInitialized)
	{
		s_d2d1RenderTarget = nullptr;
		s_displayWidth = 0;
		s_displayHeight = 0;

		s_gray_brush.Release();
		s_content_brush.Release();
		return;
	}

	this->_deviceResources->BeginAnnotatedEvent(L"RenderSynthDCElems");

	if (this->_deviceResources->_d2d1RenderTarget != s_d2d1RenderTarget || this->_deviceResources->_displayWidth != s_displayWidth || this->_deviceResources->_displayHeight != s_displayHeight)
	{
		s_d2d1RenderTarget = this->_deviceResources->_d2d1RenderTarget;
		s_displayWidth = this->_deviceResources->_displayWidth;
		s_displayHeight = this->_deviceResources->_displayHeight;

		UINT w;
		UINT h;

		if (g_config.AspectRatioPreserved)
		{
			if (this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth <= this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight)
			{
				w = this->_deviceResources->_backbufferHeight * this->_deviceResources->_displayWidth / this->_deviceResources->_displayHeight;
				h = this->_deviceResources->_backbufferHeight;
			}
			else
			{
				w = this->_deviceResources->_backbufferWidth;
				h = this->_deviceResources->_backbufferWidth * this->_deviceResources->_displayHeight / this->_deviceResources->_displayWidth;
			}
		}
		else
		{
			w = this->_deviceResources->_backbufferWidth;
			h = this->_deviceResources->_backbufferHeight;
		}

		//s_left = (this->_deviceResources->_backbufferWidth - w) / 2;
		//s_top = (this->_deviceResources->_backbufferHeight - h) / 2;

		//s_scaleX = (float)w / (float)this->_deviceResources->_displayWidth;
		//s_scaleY = (float)h / (float)this->_deviceResources->_displayHeight;

		this->_deviceResources->_d2d1RenderTarget->CreateSolidColorBrush(D2D1::ColorF(0x101010, 1.0f), &s_gray_brush);
		this->_deviceResources->_d2d1RenderTarget->CreateSolidColorBrush(D2D1::ColorF(0xFF0000, 0.35f), &s_content_brush);
	}

	this->_deviceResources->_d2d1RenderTarget->SaveDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);
	this->_deviceResources->_d2d1RenderTarget->BeginDraw();

	// Fetch the pointer to the current CraftInstance
	CraftInstance *craftInstance = GetPlayerCraftInstanceSafe();
	if (craftInstance == NULL) goto out;

	// The Simple HUD is activated with Alt+. and it only displays the reticle
	if (g_bRenderLaserIonEnergyLevels && !PlayerDataTable[*g_playerIndex].simpleHUD && *g_IsCMDVisible &&
		g_GameEvent.CockpitInstruments.LaserIon) 
	{
		//log_debug("[DBG] HUD visible: %d, CMD Visible: %d", PlayerDataTable[*g_playerIndex].simpleHUD, *g_IsCMDVisible);
		dcElemSrcBox = &g_DCElemSrcBoxes.src_boxes[EIGHT_LASERS_BOTH_SRC_IDX];
		if (dcElemSrcBox->bComputed) {
			rect.left = g_fCurScreenWidth * dcElemSrcBox->coords.x0;
			rect.top = g_fCurScreenHeight * dcElemSrcBox->coords.y0;
			rect.right = g_fCurScreenWidth * dcElemSrcBox->coords.x1;
			rect.bottom = g_fCurScreenHeight * dcElemSrcBox->coords.y1;
			float H = rect.bottom - rect.top, W = rect.right - rect.left;
			float BarW = W * 0.46f, BarH = H / 4.0f;
			// Fill the whole background for this element
			//this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_green_brush);
			s_content_brush->SetColor(g_DCLaserColor);

			int LaserIdx = 0;
			for (int i = 0; i < craftInstance->NumberOfLasers; i++) {
				BYTE WeaponType = GetHardpoint(craftInstance, i).WeaponType;
				if (WeaponType == 1 || WeaponType == 2) {
					// Render the laser and ion energy bars
					//float Energy = (float)GetHardpoint(craftInstance, i).Energy / 127.0f;
					// The game displays 12 energy bars 6 bars stacked on top of each other.
					// 127 / 12 = 10.58, so we divide by 10.58 and see how many bars we should
					// display:
					float Energy = trunc((float)(GetHardpoint(craftInstance, i).Energy) / 10.58f);
					float Energy0 = Energy > 6.0f ? 1.0f : Energy / 6.0f;
					float Energy1 = Energy > 6.0f ? (Energy - 6.0f) / 6.0f : 0.0f;
					D2D1_RECT_F bar;
					bar.left = (LaserIdx & 0x1) == 0x0 ? rect.left : rect.right - BarW;
					//bar.right = bar.left + Energy * BarW;

					bar.bottom = rect.bottom - (LaserIdx >> 1) * BarH;
					bar.top = bar.bottom - BarH * 0.8f;

					// Background
					bar.right = bar.left + BarW;
					this->_deviceResources->_d2d1RenderTarget->FillRectangle(&bar, s_gray_brush);

					if (WeaponType == 1)
						s_content_brush->SetColor(g_DCLaserColor);
					else
						s_content_brush->SetColor(g_DCIonColor);
					// First bar
					bar.right = bar.left + Energy0 * BarW;
					this->_deviceResources->_d2d1RenderTarget->FillRectangle(&bar, s_content_brush);
					// Second bar
					if (Energy > 6.0f) {
						bar.right = bar.left + Energy1 * BarW;
						this->_deviceResources->_d2d1RenderTarget->FillRectangle(&bar, s_content_brush);
					}
					LaserIdx++;
				}
			}

		}
	}

	if (g_bRenderThrottle && g_bDCApplyEraseRegionCommands &&
		!bExternalCamera && g_GameEvent.CockpitInstruments.Throttle)
	{
		dcElemSrcBox = &g_DCElemSrcBoxes.src_boxes[THROTTLE_BAR_DC_SRC_IDX];
		if (dcElemSrcBox->bComputed) {
			rect.left = g_fCurScreenWidth * dcElemSrcBox->coords.x0;
			rect.top = g_fCurScreenHeight * dcElemSrcBox->coords.y0;
			rect.right = g_fCurScreenWidth * dcElemSrcBox->coords.x1;
			rect.bottom = g_fCurScreenHeight * dcElemSrcBox->coords.y1;
			float H = rect.bottom - rect.top, W = rect.right - rect.left;

			s_content_brush->SetColor(g_DCThrottleColor);
			float throttle = craftInstance->EngineThrottleInput / 65535.0f;
			D2D1_RECT_F bar;
			bar.left = rect.left; bar.right = rect.right;
			bar.bottom = rect.bottom;
			bar.top = rect.bottom - throttle * H;

			// Background
			this->_deviceResources->_d2d1RenderTarget->FillRectangle(&rect, s_gray_brush);
			// Throttle
			this->_deviceResources->_d2d1RenderTarget->FillRectangle(&bar, s_content_brush);
		}
	}

out:
	this->_deviceResources->_d2d1RenderTarget->EndDraw();
	this->_deviceResources->_d2d1RenderTarget->RestoreDrawingState(this->_deviceResources->_d2d1DrawingStateBlock);

	this->_deviceResources->EndAnnotatedEvent();
}
