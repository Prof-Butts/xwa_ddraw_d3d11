/*
 * Volumetric clouds: settings, drift and noise textures. See Clouds.h and CloudsCommon.h.
 *
 * The settings live in the mission's .ini, like the [SkyBoxes] (CubeMaps): AllRegions<Key> sets
 * the default for every region and Region<N><Key> overrides it for region N (0..3). Most regions
 * have no clouds: Enabled defaults to 0.
 *
 *   [Clouds]
 *   Region1Enabled    = 1
 *   Region1Color      = 0.9, 0.85, 1.0  ; The cloud's own color, like a hull's paint (also a single value: gray)
 *   Region1LightStrength = 1.0          ; Multiplies XWA's lights, which light the clouds as they light the ships
 *   Region1AmbientStrength = 1.0        ; Multiplies the scene's ambient light (pbr_ambient * pbr_ambient_color)
 *   Region1ForwardScattering = 0.5      ; 0..1: how bright the clouds get when looking toward the sun
 *   Region1DynamicLightStrength = 10.0  ; How strongly lasers, explosions and light-emitting materials light the clouds (0: off)
 *   Region1Emitters   = 1               ; 1: the illuminated texels on the screen (engine glows, windows, lights) light the clouds
 *   Region1EmitterStrength = 2.0        ; How strongly they do
 *   AllRegionsLightVolume = 1           ; 1: the dynamic lights and emitters light the clouds through a light volume
 *                                       ;    (any number of lights, one fetch per step); 0: per step, at most 16, and no
 *                                       ;    emitters. Default: the same as Emitters
 *   Region1Size       = 400             ; m: the size of the cloud shapes
 *   Region1Opacity    = 0.6             ; 0..1: how much light 100 m of full-density cloud blocks
 *   Region1MinOpacity = 0               ; 0..1: fog everywhere, even between the clouds: how much light 100 m of it blocks
 *   Region1Coverage   = 0.35            ; 0..1: the fraction of space that is cloud
 *   Region1Softness   = 0.15            ; 0..1: how fuzzy the edges are
 *   Region1Detail     = 0.5             ; 0..1: how much the small noise erodes the edges
 *   Region1DetailSize = 50              ; m: the size of that small noise
 *   Region1Range      = 3000            ; m: how far the clouds are drawn (they fade out before it)
 *   Region1Drift      = 0, 0, 0         ; m/s: wind, in XWA's world axes (Z up)
 *   Region1Evolve     = 0               ; 0..0.5: the clouds slowly change shape where they are: how much the coverage
 *                                       ;    goes up or down from place to place (0: off, and it costs nothing)
 *   Region1EvolveSpeed = 10             ; m/s: how fast they change
 *   Region1EvolveSize = 1500            ; m: the size of the areas that thicken or thin out together
 *
 * Two layers (optional): the settings above are the lower layer. Past an altitude along FadeAxis
 * the clouds change to the upper layer, which can have no clouds at all (a cloud deck you climb
 * out of). Setting FadeStart or FadeEnd turns this on. The altitude is in the region's own
 * coordinates, in meters (Ctrl+Alt+P in developer mode logs the camera's).
 *   Region1FadeAxis   = 0, 0, 1         ; The layers' "up", in XWA's world axes (Z up); any direction
 *   Region1FadeStart  = 2000            ; m: the lower layer ends here...
 *   Region1FadeEnd    = 2500            ; m: ...and the upper one starts here (FadeEnd < FadeStart turns "up" around)
 *   Region1UpperCoverage = 0            ; 0..1: the upper layer's coverage (default 0: no clouds)
 *   Region1UpperOpacity  = 0.6          ; 0..1: the upper layer's opacity (default: Opacity)
 *   Region1UpperMinOpacity = 0          ; 0..1: the upper layer's fog (default 0: none; MinOpacity is the lower layer's)
 *
 *   AllRegionsSteps   = 48              ; Samples per ray (temporary: quality goes to SSAO.cfg later)
 *   AllRegionsLightSteps = 4            ; Samples toward the sun for the clouds' own shadows, 0..8 (0: none; temporary too)
 *   AllRegionsDownsample = 4            ; The clouds' resolution: 1 full, 2 half, 4 quarter (temporary too)
 *   AllRegionsBlueNoise = 1             ; 1: blue noise for the samples' per-pixel offset; 0: the old pattern (temporary, to compare)
 *   AllRegionsTemporal = 1              ; 1: average the frames (removes the grain); 0: off (temporary, to compare)
 *   AllRegionsTemporalWeight = 0.9      ; 0..0.98: how much of the previous frames is kept (more: smoother, slower to react)
 */
#include "common.h"
#include "globals.h"
#include "Clouds.h"
#include "hook_config.h"
#include "XWAFramework.h"
#include <vector>
#include <algorithm>
#include <cmath>

namespace
{
	struct CloudRegionSettings
	{
		bool  enabled = false;
		float color[3] = { 1.0f, 1.0f, 1.0f };
		float lightStrength = 1.0f;
		float ambientStrength = 1.0f;
		float forwardScattering = 0.5f;
		float dynamicLightStrength = 10.0f;
		bool  emitters = true;         // The cloud emitters (CloudsEmitterTreeDefs.h): they need the light volume
		bool  lightVolume = true;      // The light volume (CloudsFroxelDefs.h)
		bool  lightVolumeSet = false;  // LightVolume was given (otherwise it follows Emitters)
		float emitterStrength = 2.0f;
		float size = 400.0f;
		float opacity = 0.6f;
		float coverage = 0.35f;
		float softness = 0.15f;
		float detail = 0.5f;
		float detailSize = 50.0f;
		float range = 3000.0f;
		float drift[3] = { 0.0f, 0.0f, 0.0f };
		// Evolve: the coverage varies across space and slowly over time (0: off)
		float evolve = 0.0f;
		float evolveSpeed = 40.0f;
		float evolveSize = 1500.0f;
		float steps = 48.0f;
		float lightSteps = 4.0f;
		int   downsample = 4;
		bool  blueNoise = true;
		bool  temporal = true;
		float temporalWeight = 0.9f;
		// The two layers
		bool  fade = false;
		float fadeAxis[3] = { 0.0f, 0.0f, 1.0f };
		float fadeStart = 0.0f;
		float fadeEnd = 0.0f;
		float upperCoverage = 0.0f;
		float upperOpacity = -1.0f; // < 0: the same as opacity
		// The fog (MinOpacity): the least opacity anywhere, even between the clouds
		float minOpacity = 0.0f;
		float upperMinOpacity = 0.0f;
	};

	// The base texture's tile holds BASE_CELLS cloud shapes along each axis (its lowest noise
	// frequency), so the tile is BASE_CELLS * Size meters. The same for the detail.
	constexpr int BASE_CELLS = 4;
	constexpr int DETAIL_CELLS = 4;
	constexpr int BASE_RES = 64;
	constexpr int DETAIL_RES = 32;
	constexpr int BLUE_NOISE_RES = 64;

	CloudRegionSettings s_regions[MAX_MISSION_REGIONS];
	int s_missionIndex = -2;
	std::string s_missionName;
	bool s_reload = false;
	double s_driftOfs[3] = { 0.0, 0.0, 0.0 }; // m: how far the clouds have drifted
	double s_evolveDist = 0.0; // m: how far Evolve's coverage field has slid (EvolveSpeed * time)
	LARGE_INTEGER s_lastTime = {};

	ComPtr<ID3D11ShaderResourceView> s_baseSRV, s_detailSRV, s_blueNoiseSRV;
	ComPtr<ID3D11SamplerState> s_sampler;
	bool s_noiseFailed = false;

	// The noise is computed on the CPU (about 300 ms), on a worker thread started while the first
	// mission with clouds is loading (PrepareCloudsForMission()), so it's ready by its first frame.
	// A plain thread, not std::async: a future waits for its task when it's destroyed, which could
	// hang the exit.
	struct NoiseData
	{
		std::vector<uint8_t> base, detail;
		std::vector<uint16_t> blueNoise;
		double ms = 0.0, blueNoiseMs = 0.0; // How long it took
	};
	HANDLE s_noiseThread = nullptr;
	NoiseData* s_noiseData = nullptr; // Written by the worker thread before it ends

	std::string Key(int region, const char* name)
	{
		return (region < 0 ? std::string("AllRegions") : "Region" + std::to_string(region)) + name;
	}

	float GetFloat(const std::vector<std::string>& lines, int region, const char* name, float allRegions)
	{
		return GetFileKeyValueFloat(lines, Key(region, name), allRegions);
	}

	// "r, g, b", or a single value for all three
	void GetVec3(const std::vector<std::string>& lines, int region, const char* name, float out[3])
	{
		const std::string s = GetFileKeyValue(lines, Key(region, name));
		if (s.empty())
			return;
		float v[3];
		const int n = sscanf_s(s.c_str(), "%f , %f , %f", &v[0], &v[1], &v[2]);
		if (n == 3)
			for (int i = 0; i < 3; i++) out[i] = v[i];
		else if (n == 1)
			for (int i = 0; i < 3; i++) out[i] = v[0];
	}

	void ReadSettings(const std::vector<std::string>& lines, int region, const CloudRegionSettings& def,
		CloudRegionSettings& s)
	{
		s = def;
		s.enabled    = GetFloat(lines, region, "Enabled", def.enabled ? 1.0f : 0.0f) != 0.0f;
		GetVec3(lines, region, "Color", s.color);
		s.lightStrength = max(0.0f, GetFloat(lines, region, "LightStrength", def.lightStrength));
		s.ambientStrength = max(0.0f, GetFloat(lines, region, "AmbientStrength", def.ambientStrength));
		s.forwardScattering = min(max(GetFloat(lines, region, "ForwardScattering", def.forwardScattering), 0.0f), 1.0f);
		s.dynamicLightStrength = max(0.0f, GetFloat(lines, region, "DynamicLightStrength", def.dynamicLightStrength));
		s.emitters = GetFloat(lines, region, "Emitters", def.emitters ? 1.0f : 0.0f) != 0.0f;
		s.emitterStrength = max(0.0f, GetFloat(lines, region, "EmitterStrength", def.emitterStrength));
		// LightVolume follows Emitters, unless it's given here (or in AllRegions, for a region)
		const std::string lightVolumeValue = GetFileKeyValue(lines, Key(region, "LightVolume"));
		if (!lightVolumeValue.empty())
		{
			s.lightVolume = atof(lightVolumeValue.c_str()) != 0.0;
			s.lightVolumeSet = true;
		}
		else if (!def.lightVolumeSet)
			s.lightVolume = s.emitters;
		s.size       = max(1.0f, GetFloat(lines, region, "Size", def.size));
		s.opacity    = min(max(GetFloat(lines, region, "Opacity", def.opacity), 0.0f), 0.9999f);
		s.coverage   = min(max(GetFloat(lines, region, "Coverage", def.coverage), 0.0f), 1.0f);
		s.softness   = min(max(GetFloat(lines, region, "Softness", def.softness), 0.0f), 1.0f);
		s.detail     = min(max(GetFloat(lines, region, "Detail", def.detail), 0.0f), 1.0f);
		s.detailSize = max(0.1f, GetFloat(lines, region, "DetailSize", def.detailSize));
		s.range      = max(10.0f, GetFloat(lines, region, "Range", def.range));
		GetVec3(lines, region, "Drift", s.drift);
		s.evolve      = min(max(GetFloat(lines, region, "Evolve", def.evolve), 0.0f), 0.5f);
		s.evolveSpeed = max(0.0f, GetFloat(lines, region, "EvolveSpeed", def.evolveSpeed));
		s.evolveSize  = max(10.0f, GetFloat(lines, region, "EvolveSize", def.evolveSize));
		s.steps      = min(max(GetFloat(lines, region, "Steps", def.steps), 4.0f), 128.0f);
		s.lightSteps = min(max(GetFloat(lines, region, "LightSteps", def.lightSteps), 0.0f), 8.0f);
		// 1, 2 or 4 (the nearest one below)
		const int ds = (int)GetFloat(lines, region, "Downsample", (float)def.downsample);
		s.downsample = ds >= 4 ? 4 : (ds >= 2 ? 2 : 1);
		s.blueNoise = GetFloat(lines, region, "BlueNoise", def.blueNoise ? 1.0f : 0.0f) != 0.0f;
		s.temporal = GetFloat(lines, region, "Temporal", def.temporal ? 1.0f : 0.0f) != 0.0f;
		s.temporalWeight = min(max(GetFloat(lines, region, "TemporalWeight", def.temporalWeight), 0.0f), 0.98f);

		// The layers: on if FadeStart or FadeEnd is set, here or in AllRegions
		s.fade = def.fade || !GetFileKeyValue(lines, Key(region, "FadeStart")).empty() ||
			!GetFileKeyValue(lines, Key(region, "FadeEnd")).empty();
		s.fadeStart = GetFloat(lines, region, "FadeStart", def.fadeStart);
		s.fadeEnd = GetFloat(lines, region, "FadeEnd", def.fadeEnd);
		GetVec3(lines, region, "FadeAxis", s.fadeAxis);
		s.upperCoverage = min(max(GetFloat(lines, region, "UpperCoverage", def.upperCoverage), 0.0f), 1.0f);
		s.minOpacity = min(max(GetFloat(lines, region, "MinOpacity", def.minOpacity), 0.0f), 0.9999f);
		s.upperMinOpacity = min(max(GetFloat(lines, region, "UpperMinOpacity", def.upperMinOpacity), 0.0f), 0.9999f);
		s.upperOpacity = GetFloat(lines, region, "UpperOpacity", def.upperOpacity);
		if (s.upperOpacity >= 0.0f)
			s.upperOpacity = min(s.upperOpacity, 0.9999f);
	}

	// The layers' axis, normalized, and turned around if FadeEnd < FadeStart, so that the upper
	// layer is always past FadeEnd and the fade's width is positive
	void LayerAxis(const CloudRegionSettings& s, double axis[3], double& start, double& end)
	{
		const double len = sqrt((double)s.fadeAxis[0] * s.fadeAxis[0] + (double)s.fadeAxis[1] * s.fadeAxis[1] +
			(double)s.fadeAxis[2] * s.fadeAxis[2]);
		for (int i = 0; i < 3; i++)
			axis[i] = len > 1e-6 ? s.fadeAxis[i] / len : (i == 2 ? 1.0 : 0.0);
		start = s.fadeStart;
		end = s.fadeEnd;
		if (end < start)
		{
			for (int i = 0; i < 3; i++)
				axis[i] = -axis[i];
			start = -start;
			end = -end;
		}
	}

	// The camera's altitude along the layers' axis, in meters (before any turning around)
	double Altitude(const double axis[3], const int camPos[3])
	{
		return (camPos[0] * axis[0] + camPos[1] * axis[1] + camPos[2] * axis[2]) / 40.96;
	}

	void LoadSettings()
	{
		for (int i = 0; i < MAX_MISSION_REGIONS; i++)
			s_regions[i] = CloudRegionSettings();
		s_driftOfs[0] = s_driftOfs[1] = s_driftOfs[2] = 0.0;
		s_evolveDist = 0.0;

		if (xwaMissionFileName == nullptr || xwaMissionFileName[0] == 0)
			return;
		std::string mission = xwaMissionFileName;
		const size_t dot = mission.find_last_of('.');
		mission = mission.substr(0, dot) + ".ini";
		const auto lines = GetFileLines(mission, "Clouds");
		if (lines.size() == 0)
		{
			log_debug("[DBG] [PROF] [CLOUDS] %s: no [Clouds] section", mission.c_str());
			return;
		}

		CloudRegionSettings all;
		ReadSettings(lines, -1, CloudRegionSettings(), all);
		for (int i = 0; i < MAX_MISSION_REGIONS; i++)
		{
			ReadSettings(lines, i, all, s_regions[i]);
			const CloudRegionSettings& s = s_regions[i];
			if (s.enabled)
				log_debug("[DBG] [PROF] [CLOUDS] %s, region %d: Downsample %d (1/%d resolution), Steps %0.0f, LightSteps %0.0f, "
					"BlueNoise %d, Temporal %d (weight %0.2f); size %0.0f m, coverage %0.2f, opacity %0.2f, range %0.0f m; "
					"Emitters %d (strength %0.2f), LightVolume %d, MinOpacity %0.2f",
					mission.c_str(), i, s.downsample, s.downsample, s.steps, s.lightSteps, (int)s.blueNoise,
					(int)s.temporal, s.temporalWeight,
					s.size, s.coverage, s.opacity, s.range, (int)s.emitters, s.emitterStrength, (int)s.lightVolume, s.minOpacity);
			if (s.enabled && s.emitters && !s.lightVolume)
				log_debug("[DBG] [PROF] [CLOUDS] region %d: Emitters = 1 needs LightVolume = 1: no emitters", i);
			if (s.enabled && s.fade)
				log_debug("[DBG] [PROF] [CLOUDS] region %d layers: axis %0.3f, %0.3f, %0.3f, fade %0.0f..%0.0f m, upper coverage %0.2f, "
					"upper opacity %0.2f, upper min opacity %0.2f", i, s.fadeAxis[0], s.fadeAxis[1], s.fadeAxis[2], s.fadeStart, s.fadeEnd,
					s.upperCoverage, s.upperOpacity >= 0.0f ? s.upperOpacity : s.opacity, s.upperMinOpacity);
		}
	}

	// ---- Tileable noise (the textures wrap, so every lattice coordinate is taken modulo freq) ----

	inline uint32_t Hash(uint32_t x, uint32_t y, uint32_t z, uint32_t seed)
	{
		uint32_t h = seed ^ (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ (z * 0xCB1AB31Fu);
		h ^= h >> 16; h *= 0x7FEB352Du;
		h ^= h >> 15; h *= 0x846CA68Bu;
		h ^= h >> 16;
		return h;
	}

	inline float Rand01(uint32_t h) { return (h >> 8) * (1.0f / 16777216.0f); }
	inline int Wrap(int i, int n) { const int m = i % n; return m < 0 ? m + n : m; }

	// Worley (cellular) noise: 1 at the feature points, 0 a cell or more away. p in [0,1)^3.
	float Worley(float px, float py, float pz, int freq, uint32_t seed)
	{
		const float x = px * freq, y = py * freq, z = pz * freq;
		const int cx = (int)floorf(x), cy = (int)floorf(y), cz = (int)floorf(z);
		float best = 1e9f;
		for (int dz = -1; dz <= 1; dz++)
			for (int dy = -1; dy <= 1; dy++)
				for (int dx = -1; dx <= 1; dx++)
				{
					const int ix = cx + dx, iy = cy + dy, iz = cz + dz;
					const uint32_t h = Hash(Wrap(ix, freq), Wrap(iy, freq), Wrap(iz, freq), seed);
					const float fx = ix + Rand01(h) - x;
					const float fy = iy + Rand01(Hash(h, 1, 2, seed)) - y;
					const float fz = iz + Rand01(Hash(h, 3, 4, seed)) - z;
					best = min(best, fx * fx + fy * fy + fz * fz);
				}
		return 1.0f - min(sqrtf(best), 1.0f);
	}

	inline float Grad(int ix, int iy, int iz, float fx, float fy, float fz, int freq, uint32_t seed)
	{
		// The 12 cube-edge gradients of Perlin's improved noise (4 repeated)
		const uint32_t h = Hash(Wrap(ix, freq), Wrap(iy, freq), Wrap(iz, freq), seed) & 15;
		const float u = h < 8 ? fx : fy;
		const float v = h < 4 ? fy : ((h == 12 || h == 14) ? fx : fz);
		return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
	}

	inline float Fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
	inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }

	// Perlin (gradient) noise, about -1..1. p in [0,1)^3.
	float Perlin(float px, float py, float pz, int freq, uint32_t seed)
	{
		const float x = px * freq, y = py * freq, z = pz * freq;
		const int ix = (int)floorf(x), iy = (int)floorf(y), iz = (int)floorf(z);
		const float fx = x - ix, fy = y - iy, fz = z - iz;
		const float u = Fade(fx), v = Fade(fy), w = Fade(fz);
		const float x00 = Lerp(Grad(ix, iy, iz, fx, fy, fz, freq, seed), Grad(ix + 1, iy, iz, fx - 1, fy, fz, freq, seed), u);
		const float x10 = Lerp(Grad(ix, iy + 1, iz, fx, fy - 1, fz, freq, seed), Grad(ix + 1, iy + 1, iz, fx - 1, fy - 1, fz, freq, seed), u);
		const float x01 = Lerp(Grad(ix, iy, iz + 1, fx, fy, fz - 1, freq, seed), Grad(ix + 1, iy, iz + 1, fx - 1, fy, fz - 1, freq, seed), u);
		const float x11 = Lerp(Grad(ix, iy + 1, iz + 1, fx, fy - 1, fz - 1, freq, seed), Grad(ix + 1, iy + 1, iz + 1, fx - 1, fy - 1, fz - 1, freq, seed), u);
		return Lerp(Lerp(x00, x10, v), Lerp(x01, x11, v), w);
	}

	// The base shape: Perlin-Worley (billowy Perlin, carved into round cells by Worley), then
	// equalized so that its values are spread evenly over 0..1: the fraction of space above
	// 1 - c is exactly c, which makes Coverage a true fraction.
	std::vector<uint8_t> MakeBaseNoise()
	{
		const int n = BASE_RES, count = n * n * n;
		std::vector<float> v(count);
		for (int k = 0; k < n; k++)
			for (int j = 0; j < n; j++)
				for (int i = 0; i < n; i++)
				{
					const float x = (i + 0.5f) / n, y = (j + 0.5f) / n, z = (k + 0.5f) / n;
					const int f = BASE_CELLS;
					float p = (Perlin(x, y, z, f, 11) + 0.5f * Perlin(x, y, z, 2 * f, 12) +
						0.25f * Perlin(x, y, z, 4 * f, 13)) / 1.75f;
					p = p * 0.5f + 0.5f;
					const float w = 0.625f * Worley(x, y, z, f, 21) + 0.25f * Worley(x, y, z, 2 * f, 22) +
						0.125f * Worley(x, y, z, 4 * f, 23);
					// remap(p, w - 1, 1, 0, 1)
					v[(k * n + j) * n + i] = min(max((p - (w - 1.0f)) / (2.0f - w), 0.0f), 1.0f);
				}
		std::vector<int> order(count);
		for (int i = 0; i < count; i++) order[i] = i;
		std::sort(order.begin(), order.end(), [&v](int a, int b) { return v[a] < v[b]; });
		std::vector<uint8_t> out(count);
		for (int r = 0; r < count; r++)
			out[order[r]] = (uint8_t)(255.0f * r / (count - 1) + 0.5f);
		return out;
	}

	// The detail: Worley, normalized to 0..1
	std::vector<uint8_t> MakeDetailNoise()
	{
		const int n = DETAIL_RES, count = n * n * n;
		std::vector<float> v(count);
		float lo = 1e9f, hi = -1e9f;
		for (int k = 0; k < n; k++)
			for (int j = 0; j < n; j++)
				for (int i = 0; i < n; i++)
				{
					const float x = (i + 0.5f) / n, y = (j + 0.5f) / n, z = (k + 0.5f) / n;
					const float w = 0.75f * Worley(x, y, z, DETAIL_CELLS, 31) + 0.25f * Worley(x, y, z, 2 * DETAIL_CELLS, 32);
					v[(k * n + j) * n + i] = w;
					lo = min(lo, w);
					hi = max(hi, w);
				}
		std::vector<uint8_t> out(count);
		const float s = hi > lo ? 1.0f / (hi - lo) : 0.0f;
		for (int i = 0; i < count; i++)
			out[i] = (uint8_t)(255.0f * (v[i] - lo) * s + 0.5f);
		return out;
	}

	// Blue noise (void and cluster, Ulichney 1993): a tileable n x n ranking of the pixels, 0..1,
	// where every threshold gives evenly spread points with no clumps. As a per-pixel offset its
	// noise is fine-grained (no low frequencies), so it looks smoother than white noise and
	// blurs away better.
	std::vector<uint16_t> MakeBlueNoise()
	{
		const int n = BLUE_NOISE_RES, count = n * n;
		// The energy kernel: a toroidal Gaussian, by offset
		const float sigma = 1.5f;
		std::vector<float> kernel(count);
		for (int y = 0; y < n; y++)
			for (int x = 0; x < n; x++)
			{
				const int dx = min(x, n - x), dy = min(y, n - y);
				kernel[y * n + x] = expf(-(dx * dx + dy * dy) / (2.0f * sigma * sigma));
			}
		std::vector<float> energy(count, 0.0f);
		std::vector<uint8_t> on(count, 0);
		auto toggle = [&](int p, float sign) {
			const int px = p % n, py = p / n;
			on[p] = sign > 0.0f ? 1 : 0;
			for (int y = 0; y < n; y++)
			{
				int ky = y - py; if (ky < 0) ky += n;
				const float* krow = &kernel[ky * n];
				float* erow = &energy[y * n];
				for (int x = 0; x < n; x++)
				{
					int kx = x - px; if (kx < 0) kx += n;
					erow[x] += sign * krow[kx];
				}
			}
		};
		// The tightest cluster: the set pixel with the most energy; the largest void: the empty
		// pixel with the least
		auto tightestCluster = [&]() {
			int best = -1;
			for (int i = 0; i < count; i++)
				if (on[i] && (best < 0 || energy[i] > energy[best])) best = i;
			return best;
		};
		auto largestVoid = [&]() {
			int best = -1;
			for (int i = 0; i < count; i++)
				if (!on[i] && (best < 0 || energy[i] < energy[best])) best = i;
			return best;
		};

		// The initial pattern: 10% random points, then spread evenly by moving the tightest
		// cluster's point into the largest void until it lands where it was
		const int initial = count / 10;
		uint32_t h = 0x9E3779B9u;
		for (int placed = 0; placed < initial; )
		{
			h = Hash(h, placed, 7, 41);
			const int p = (int)(h % (uint32_t)count);
			if (!on[p]) { toggle(p, 1.0f); placed++; }
		}
		for (int iter = 0; iter < 4 * count; iter++)
		{
			const int c = tightestCluster();
			toggle(c, -1.0f);
			const int v = largestVoid();
			toggle(v, 1.0f);
			if (v == c)
				break;
		}
		const std::vector<float> energy0 = energy;
		const std::vector<uint8_t> on0 = on;

		std::vector<int> rank(count, 0);
		// Phase 1: rank the initial points, removing the tightest cluster first (highest rank)
		for (int r = initial - 1; r >= 0; r--)
		{
			const int c = tightestCluster();
			toggle(c, -1.0f);
			rank[c] = r;
		}
		// Phase 2: from the initial pattern, fill the largest void, up to every pixel
		energy = energy0;
		on = on0;
		for (int r = initial; r < count; r++)
		{
			const int v = largestVoid();
			toggle(v, 1.0f);
			rank[v] = r;
		}
		std::vector<uint16_t> out(count);
		for (int i = 0; i < count; i++)
			out[i] = (uint16_t)((rank[i] * 65535LL + (count - 1) / 2) / (count - 1));
		return out;
	}

	bool CreateTexture2D(ID3D11Device* device, int n, const std::vector<uint16_t>& data, ComPtr<ID3D11ShaderResourceView>& srv)
	{
		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width = desc.Height = n;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R16_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA init = {};
		init.pSysMem = data.data();
		init.SysMemPitch = n * sizeof(uint16_t);
		ComPtr<ID3D11Texture2D> tex;
		if (FAILED(device->CreateTexture2D(&desc, &init, tex.GetAddressOf())))
			return false;
		return SUCCEEDED(device->CreateShaderResourceView(tex.Get(), nullptr, srv.GetAddressOf()));
	}

	bool CreateTexture3D(ID3D11Device* device, int n, const std::vector<uint8_t>& data, ComPtr<ID3D11ShaderResourceView>& srv)
	{
		D3D11_TEXTURE3D_DESC desc = {};
		desc.Width = desc.Height = desc.Depth = n;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R8_UNORM;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA init = {};
		init.pSysMem = data.data();
		init.SysMemPitch = n;
		init.SysMemSlicePitch = n * n;
		ComPtr<ID3D11Texture3D> tex;
		if (FAILED(device->CreateTexture3D(&desc, &init, tex.GetAddressOf())))
			return false;
		return SUCCEEDED(device->CreateShaderResourceView(tex.Get(), nullptr, srv.GetAddressOf()));
	}
}

void RequestCloudsReload()
{
	s_reload = true;
}

// Loads the settings when the mission changes (or a reload was requested). True if it loaded them.
static bool LoadSettingsIfNeeded()
{
	if (*missionIndexLoaded == s_missionIndex && s_missionName == xwaMissionFileName && !s_reload)
		return false;
	s_missionIndex = *missionIndexLoaded;
	s_missionName = xwaMissionFileName;
	s_reload = false;
	LoadSettings();
	return true;
}

void PrepareCloudsForMission()
{
	if (missionIndexLoaded == nullptr || xwaMissionFileName == nullptr || xwaMissionFileName[0] == 0)
		return;
	if (!LoadSettingsIfNeeded())
		return;
	// enable_clouds = 0 (SSAO.cfg): no clouds, whatever the mission says
	for (int i = 0; i < MAX_MISSION_REGIONS && g_bEnableClouds; i++)
		if (s_regions[i].enabled)
		{
			StartCloudsNoiseBuild();
			return;
		}
	// No clouds in this mission: free what the previous one used
	ReleaseCloudsResources();
}

bool UpdateClouds(int region)
{
	if (missionIndexLoaded == nullptr || xwaMissionFileName == nullptr)
		return false;
	LoadSettingsIfNeeded();

	// The drift, with the real time since the last frame (at most 1/4 s, so a pause or a
	// loading screen doesn't make the clouds jump)
	LARGE_INTEGER now, freq;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);
	double dt = s_lastTime.QuadPart != 0 ? (double)(now.QuadPart - s_lastTime.QuadPart) / freq.QuadPart : 0.0;
	s_lastTime = now;
	dt = min(max(dt, 0.0), 0.25);

	// enable_clouds = 0 (SSAO.cfg): no clouds, whatever the mission says
	if (!g_bEnableClouds || region < 0 || region >= MAX_MISSION_REGIONS || !s_regions[region].enabled)
		return false;
	for (int i = 0; i < 3; i++)
		s_driftOfs[i] += s_regions[region].drift[i] * dt;
	s_evolveDist += s_regions[region].evolveSpeed * dt;
	return true;
}

void FillCloudsCB(CloudsCBuffer& cb, int region, const int camPos[3], const CloudLight* lights, int numLights,
	const float sceneAmbient[3])
{
	const CloudRegionSettings& s = s_regions[region];
	const double baseTile = (double)BASE_CELLS * s.size;
	const double detailTile = (double)DETAIL_CELLS * s.detailSize;
	for (int i = 0; i < 3; i++)
	{
		// The density at a world point P is the noise at P - drift. Everything is wrapped in
		// double precision, so the shader only sees small offsets even 50,000 km from the origin.
		const double p = camPos[i] / 40.96 - s_driftOfs[i];
		const double ob = p / baseTile, od = p / detailTile;
		cb.baseOrigin[i] = (float)(ob - floor(ob));
		cb.detailOrigin[i] = (float)(od - floor(od));
		cb.cloudColor[i] = s.color[i];
		cb.ambientLight[i] = sceneAmbient[i] * s.ambientStrength;
	}
	cb.baseInvTile = (float)(1.0 / baseTile);
	cb.detailInvTile = (float)(1.0 / detailTile);

	// Evolve: the coverage goes up or down by the base noise, sampled twice at a large scale
	// (EvolveSize) where the clouds are, each copy sliding slowly in its own direction. The clouds
	// stay put and change shape; two directions keep the changes from sweeping one way.
	cb.evolve = s.evolve;
	if (s.evolve > 0.0f)
	{
		const double evolveTile = (double)BASE_CELLS * s.evolveSize;
		// Two unrelated directions, and a fixed offset so the two copies never line up
		static const double dir1[3] = { 0.80, 0.48, 0.36 }, dir2[3] = { -0.32, 0.64, -0.70 };
		static const double start2[3] = { 0.37, 0.71, 0.13 };
		for (int i = 0; i < 3; i++)
		{
			const double p = (camPos[i] / 40.96 - s_driftOfs[i]) / evolveTile;
			const double o1 = p + dir1[i] * s_evolveDist / evolveTile;
			const double o2 = p + dir2[i] * s_evolveDist / evolveTile + start2[i];
			cb.evolveOrigin1[i] = (float)(o1 - floor(o1));
			cb.evolveOrigin2[i] = (float)(o2 - floor(o2));
		}
		cb.evolveInvTile = (float)(1.0 / evolveTile);
	}
	else
	{
		cb.evolveOrigin1[0] = cb.evolveOrigin1[1] = cb.evolveOrigin1[2] = 0.0f;
		cb.evolveOrigin2[0] = cb.evolveOrigin2[1] = cb.evolveOrigin2[2] = 0.0f;
		cb.evolveInvTile = 0.0f;
	}
	cb.cloudSteps = s.steps;
	cb.marchScale = (float)s.downsample;
	cb.marchOffset[0] = cb.marchOffset[1] = 0.0f;
	cb.blueNoise = s.blueNoise ? 1.0f : 0.0f;
	cb.historyWeight = s.temporal ? s.temporalWeight : 0.0f;
	cb.coverage = s.coverage;
	cb.softness = s.softness;
	cb.detail = s.detail;
	// Opacity: the fraction of light that 100 m of full-density cloud blocks
	cb.extinction = (float)(-log(1.0 - s.opacity) / 100.0);
	cb.range = s.range;
	cb.rangeFadeStart = 0.75f * s.range;

	// The lights. The shadow samples reach about two cloud shapes toward the first light, and
	// only if it casts shadows (a sun): the backdrops' lights don't cast shadows on the ships either.
	const int n = min(max(numLights, 0), 4);
	cb.lightSteps = (n > 0 && lights[0].shadowCaster) ? s.lightSteps : 0.0f;
	cb.lightDist = 2.0f * s.size;
	cb.phaseG = 0.85f * s.forwardScattering;
	cb.dynamicLightStrength = s.dynamicLightStrength;
	// The cloud emitters. Their light is the texels' 8-bit color times their area: real lights
	// are much brighter than that, so EmitterStrength 1 is this much.
	constexpr float EMITTER_BASE_STRENGTH = 25.0f;
	// The emitters light the clouds through the light volume only
	cb.emitterLights = (s.emitters && s.lightVolume && s.emitterStrength > 0.0f) ? 1.0f : 0.0f;
	cb.emitterStrength = s.emitterStrength * EMITTER_BASE_STRENGTH;
	cb.lightVolume = s.lightVolume ? 1.0f : 0.0f;
	cb.numDynamicLights = 0.0f; // RenderClouds() sets it

	// The layers. The altitude is computed in double precision from the camera's real position
	// (the drift moves the cloud shapes, not the layers).
	double axis[3], start, end;
	LayerAxis(s, axis, start, end);
	for (int i = 0; i < 3; i++)
		cb.fadeAxis[i] = (float)axis[i];
	cb.fadeCamAlt = (float)(Altitude(axis, camPos) - start);
	cb.fadeInvWidth = (float)(1.0 / max(end - start, 1.0));
	cb.fadeEnabled = s.fade ? 1.0f : 0.0f;
	cb.upperCoverage = s.fade ? s.upperCoverage : s.coverage;
	cb.upperExtinction = s.fade && s.upperOpacity >= 0.0f ? (float)(-log(1.0 - s.upperOpacity) / 100.0) : cb.extinction;
	// The fog (MinOpacity): the least extinction anywhere. With layers, the upper one has its own.
	cb.fogExtinction = (float)(-log(1.0 - s.minOpacity) / 100.0);
	cb.upperFogExtinction = s.fade ? (float)(-log(1.0 - s.upperMinOpacity) / 100.0) : cb.fogExtinction;
	cb.emitterTreeTop = 0.0f; // RenderClouds() sets them when it builds the hierarchy
	cb.emitterTreeOn = 0.0f;
	cb.numMarchCones = 0.0f; // RenderClouds() sets them with the light volume

	cb.numLights = (float)n;
	for (int i = 0; i < n; i++)
	{
		for (int k = 0; k < 3; k++)
		{
			cb.lightDir[i][k] = lights[i].dir[k];
			cb.lightColor[i][k] = lights[i].color[k] * s.lightStrength;
		}
		cb.lightDir[i][3] = cb.lightColor[i][3] = 0.0f;
	}
}

void GetCloudsDrift(double drift[3])
{
	for (int i = 0; i < 3; i++)
		drift[i] = s_driftOfs[i];
}

int GetCloudsDownsample(int region)
{
	return region >= 0 && region < MAX_MISSION_REGIONS ? s_regions[region].downsample : 1;
}

double GetCloudsAltitude(int region, const int camPos[3])
{
	if (region < 0 || region >= MAX_MISSION_REGIONS)
		return 0.0;
	// Along FadeAxis as written (not turned around), so it compares with FadeStart and FadeEnd
	CloudRegionSettings s = s_regions[region];
	s.fadeStart = s.fadeEnd = 0.0f;
	double axis[3], start, end;
	LayerAxis(s, axis, start, end);
	return Altitude(axis, camPos);
}

namespace
{
	NoiseData* BuildNoise()
	{
		LARGE_INTEGER t0, tb, t1, freq;
		QueryPerformanceFrequency(&freq);
		QueryPerformanceCounter(&t0);
		NoiseData* d = new NoiseData();
		d->base = MakeBaseNoise();
		d->detail = MakeDetailNoise();
		QueryPerformanceCounter(&tb);
		d->blueNoise = MakeBlueNoise();
		QueryPerformanceCounter(&t1);
		d->ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / freq.QuadPart;
		d->blueNoiseMs = 1000.0 * (t1.QuadPart - tb.QuadPart) / freq.QuadPart;
		return d;
	}

	DWORD WINAPI NoiseThread(LPVOID)
	{
		s_noiseData = BuildNoise();
		return 0;
	}
}

void StartCloudsNoiseBuild()
{
	if (s_noiseThread != nullptr || s_noiseData != nullptr || s_baseSRV != nullptr || s_noiseFailed)
		return;
	s_noiseThread = CreateThread(nullptr, 0, NoiseThread, nullptr, 0, nullptr);
	if (s_noiseThread != nullptr)
		SetThreadPriority(s_noiseThread, THREAD_PRIORITY_BELOW_NORMAL);
}

void ReleaseCloudsNoise()
{
	if (s_noiseThread != nullptr)
	{
		WaitForSingleObject(s_noiseThread, INFINITE);
		CloseHandle(s_noiseThread);
		s_noiseThread = nullptr;
	}
	delete s_noiseData;
	s_noiseData = nullptr;
	s_baseSRV.Release();
	s_detailSRV.Release();
	s_blueNoiseSRV.Release();
	s_sampler.Release();
}

bool GetCloudsNoise(ID3D11Device* device, ID3D11ShaderResourceView** baseSRV,
	ID3D11ShaderResourceView** detailSRV, ID3D11ShaderResourceView** blueNoiseSRV, ID3D11SamplerState** sampler)
{
	if (s_noiseFailed)
		return false;
	if (s_baseSRV == nullptr || s_detailSRV == nullptr || s_blueNoiseSRV == nullptr || s_sampler == nullptr)
	{
		LARGE_INTEGER t0, tw, t1, freq;
		QueryPerformanceCounter(&t0);
		// The worker thread's noise; built here if it never started (or the device was recreated
		// after its noise was used)
		bool worker = false;
		if (s_noiseThread != nullptr)
		{
			WaitForSingleObject(s_noiseThread, INFINITE);
			CloseHandle(s_noiseThread);
			s_noiseThread = nullptr;
			worker = s_noiseData != nullptr;
		}
		NoiseData* d = worker ? s_noiseData : BuildNoise();
		s_noiseData = nullptr;
		QueryPerformanceCounter(&tw);
		bool ok = CreateTexture3D(device, BASE_RES, d->base, s_baseSRV) &&
			CreateTexture3D(device, DETAIL_RES, d->detail, s_detailSRV) &&
			CreateTexture2D(device, BLUE_NOISE_RES, d->blueNoise, s_blueNoiseSRV);
		D3D11_SAMPLER_DESC sd = {};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sd.MaxLOD = D3D11_FLOAT32_MAX;
		if (!ok || FAILED(device->CreateSamplerState(&sd, s_sampler.GetAddressOf())))
		{
			log_debug("[DBG] [CLOUDS] Could not create the noise textures");
			s_noiseFailed = true;
			return false;
		}
		QueryPerformanceCounter(&t1);
		QueryPerformanceFrequency(&freq);
		log_debug("[DBG] [PROF] [CLOUDS] Noise built in %0.1f ms (blue noise: %0.1f ms) %s; this frame waited %0.1f ms "
			"for it and uploaded it in %0.1f ms", d->ms, d->blueNoiseMs, worker ? "on a worker thread" : "on this thread",
			worker ? 1000.0 * (tw.QuadPart - t0.QuadPart) / freq.QuadPart : 0.0,
			1000.0 * (t1.QuadPart - tw.QuadPart) / freq.QuadPart);
		delete d;
	}
	*baseSRV = s_baseSRV.Get();
	*detailSRV = s_detailSRV.Get();
	*blueNoiseSRV = s_blueNoiseSRV.Get();
	*sampler = s_sampler.Get();
	return true;
}
