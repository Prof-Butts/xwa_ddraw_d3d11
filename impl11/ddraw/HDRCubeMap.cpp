/*
 * HDR cubemaps: the .hdr faces are converted into a cache of JPGs (what's displayed), a small
 * float cubemap and a text file (the lighting). See HDRCubeMap.h.
 *
 * The conversion reads each .hdr file twice, one scanline at a time, so it never holds a whole
 * face in memory (the process is 32-bit, and a 4096x4096 face is 200 MB as floats):
 *   1. The average of each block of texels (256x256 blocks per face) and its brightest texel. The
 *      sun, the sky without it and its SH come from these blocks.
 *   2. The JPGs, and the size of the sun's disk at full resolution.
 * The six faces are converted in parallel.
 */
#ifndef NOMINMAX
#define NOMINMAX // std::min and std::max, not the macros
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <chrono>
#include <filesystem>
#include <algorithm>
#include "HDRCubeMap.h"

void log_debug(const char* format, ...);

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace
{
	// Bump it when the cache's contents change: the caches made by older versions are rebuilt
	// (2: the sun's removed region grew past its disk's edge)
	constexpr int CACHE_VERSION = 2;
	// The lighting's resolution per face: the blocks of pass 1, the SH and light.dds (the
	// prefilter works at 256 at most)
	constexpr int LIGHT_SIZE = 256;
	// The JPGs' largest size per face
	constexpr int MAX_SKY_SIZE = 4096;
	// The sun's disk: the blocks within SUN_MAX_ANGLE of the brightest one that are at least
	// SUN_THRESHOLD as bright. Everything within SUN_EDGE_TEXELS past them is removed too: the
	// blocks that the disk's edge only partly covers are below the threshold, and they left a
	// bright ring around the removed disk. It's only a sun if it has at least HDRSunThreshold of
	// the sky's light (HDRCacheSettings::sunThreshold).
	constexpr double SUN_MAX_ANGLE = 10.0; // deg
	constexpr double SUN_THRESHOLD = 0.05;
	constexpr double SUN_EDGE_TEXELS = 2.0;
	// The sun's disk: its full-resolution texels above this fraction of its peak
	constexpr double SUN_DISK_THRESHOLD = 0.5;
	constexpr double PI = 3.14159265358979323846;

	// The subfolder of a cubemap with its .hdr faces, light.dds and light.txt
	constexpr const char* HDR_DIR = "\\hdr";

	// A face's JPG in the cache: its .hdr file's name, with .jpg (it keeps the digit before the
	// extension that orders the faces)
	std::string SkyJPGName(const std::string& hdrFace)
	{
		return fs::path(hdrFace).stem().string() + ".jpg";
	}

	// True if name is a face's JPG: the digit before .jpg is 0..5, like ListFiles() wants
	bool IsFaceJPGName(const std::string& name)
	{
		const size_t dot = name.find_last_of('.');
		if (dot == std::string::npos || dot == 0 || _stricmp(name.c_str() + dot, ".jpg") != 0)
			return false;
		const int key = name[dot - 1] - '0';
		return key >= 0 && key <= 5;
	}

	// True if skyDir has exactly the six faces' JPGs: the ones named in jpgNames, or (nullptr: a
	// cache without its .hdr files) six JPGs with the digits 0..5 before the extension, like
	// ListFiles() wants
	bool HasSkyJPGs(const std::string& skyDir, const std::string* jpgNames)
	{
		std::error_code ec;
		if (jpgNames != nullptr)
		{
			for (int f = 0; f < 6; f++)
				if (!fs::exists(skyDir + "\\" + jpgNames[f], ec))
					return false;
		}
		bool seen[6] = {};
		int files = 0;
		for (fs::directory_iterator it(skyDir, ec), end; !ec && it != end; it.increment(ec))
		{
			if (!it->is_regular_file(ec))
				continue;
			files++;
			const std::string name = it->path().filename().string();
			const size_t dot = name.find_last_of('.');
			if (dot == std::string::npos || dot == 0 || _stricmp(name.c_str() + dot, ".jpg") != 0)
				return false;
			const int key = name[dot - 1] - '0';
			if (key < 0 || key > 5 || seen[key])
				return false;
			seen[key] = true;
		}
		return !ec && files == 6;
	}

	using Clock = std::chrono::steady_clock;
	double Seconds(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

	inline float Luminance(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
	inline double Luminance(const double* c) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

	// The direction of the point (u, v) (-1..1) of a face, not normalized: the D3D cubemap
	// convention, as in ComputeCubeMapSH()
	inline void FaceDir(int face, double u, double v, double d[3])
	{
		switch (face)
		{
		case 0:  d[0] =  1; d[1] = -v; d[2] = -u; break;
		case 1:  d[0] = -1; d[1] = -v; d[2] =  u; break;
		case 2:  d[0] =  u; d[1] =  1; d[2] =  v; break;
		case 3:  d[0] =  u; d[1] = -1; d[2] = -v; break;
		case 4:  d[0] =  u; d[1] = -v; d[2] =  1; break;
		default: d[0] = -u; d[1] = -v; d[2] = -1; break;
		}
	}

	std::wstring Widen(const std::string& s)
	{
		const int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
		std::wstring w(n > 0 ? n - 1 : 0, L'\0');
		if (n > 1)
			MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, &w[0], n);
		return w;
	}

	// Buffered reads, so a file isn't loaded whole
	class FileReader
	{
	public:
		~FileReader() { if (m_file != nullptr) fclose(m_file); }

		bool Open(const std::string& path)
		{
			if (fopen_s(&m_file, path.c_str(), "rb") != 0)
			{
				m_file = nullptr;
				return false;
			}
			m_buf.resize(1 << 20);
			return true;
		}

		// The next byte, -1 at the end of the file
		int Get()
		{
			if (m_pos == m_len && !Fill())
				return -1;
			return m_buf[m_pos++];
		}

		bool Read(uint8_t* dst, size_t n)
		{
			while (n > 0)
			{
				if (m_pos == m_len && !Fill())
					return false;
				const size_t k = std::min(n, m_len - m_pos);
				memcpy(dst, &m_buf[m_pos], k);
				m_pos += k;
				dst += k;
				n -= k;
			}
			return true;
		}

		// A line without its '\n'
		bool ReadLine(std::string& line)
		{
			line.clear();
			for (;;)
			{
				const int c = Get();
				if (c < 0)
					return !line.empty();
				if (c == '\n')
					return true;
				if (line.size() >= 4096)
					return false;
				line.push_back((char)c);
			}
		}

	private:
		bool Fill()
		{
			m_pos = 0;
			m_len = m_file != nullptr ? fread(m_buf.data(), 1, m_buf.size(), m_file) : 0;
			return m_len > 0;
		}

		FILE* m_file = nullptr;
		std::vector<uint8_t> m_buf;
		size_t m_pos = 0, m_len = 0;
	};

	// Reads a Radiance .hdr file (RGBE), one scanline at a time
	class HDRReader
	{
	public:
		int width = 0, height = 0;
		std::string error;

		bool Open(const std::string& path)
		{
			if (!m_reader.Open(path))
				return Fail("can't open the file");
			std::string line;
			if (!m_reader.ReadLine(line) || line.compare(0, 2, "#?") != 0)
				return Fail("not a Radiance .hdr file");
			// The header ends with an empty line
			for (;;)
			{
				if (!m_reader.ReadLine(line))
					return Fail("the header has no end");
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (line.empty())
					break;
				if (line.compare(0, 7, "FORMAT=") == 0 && line.find("32-bit_rle_rgbe") == std::string::npos)
					return Fail("only the RGBE format is supported (not XYZE)");
			}
			if (!m_reader.ReadLine(line) || sscanf_s(line.c_str(), "-Y %d +X %d", &height, &width) != 2 ||
				width <= 0 || height <= 0)
				return Fail("only the standard orientation is supported (-Y height +X width)");

			m_planes.resize((size_t)width * 4);
			for (int e = 0; e < 256; e++)
				m_scale[e] = e == 0 ? 0.0f : (float)ldexp(1.0, e - 136);
			return true;
		}

		// The next scanline, as linear RGB floats (width * 3)
		bool ReadScanline(float* rgb)
		{
			if (!ReadRGBE())
				return false;
			const uint8_t* r = &m_planes[0];
			const uint8_t* g = r + width;
			const uint8_t* b = g + width;
			const uint8_t* e = b + width;
			for (int x = 0; x < width; x++)
			{
				const float f = m_scale[e[x]];
				rgb[3 * x + 0] = r[x] * f;
				rgb[3 * x + 1] = g[x] * f;
				rgb[3 * x + 2] = b[x] * f;
			}
			return true;
		}

	private:
		bool Fail(const char* msg)
		{
			if (error.empty())
				error = msg;
			return false;
		}

		// Decodes a scanline into m_planes (R, G, B and E, one after the other)
		bool ReadRGBE()
		{
			uint8_t h[4];
			if (!m_reader.Read(h, 4))
				return Fail("the file is cut short");
			// The usual encoding: each channel run-length encoded on its own
			if (width < 8 || width > 0x7FFF || h[0] != 2 || h[1] != 2 || (h[2] & 0x80) != 0)
				return ReadOldRLE(h);
			if (((h[2] << 8) | h[3]) != width)
				return Fail("bad scanline");
			for (int c = 0; c < 4; c++)
			{
				uint8_t* p = &m_planes[(size_t)c * width];
				int x = 0;
				while (x < width)
				{
					int n = m_reader.Get();
					if (n < 0)
						return Fail("the file is cut short");
					if (n > 128)
					{
						n -= 128;
						const int v = m_reader.Get();
						if (v < 0 || x + n > width)
							return Fail("bad run");
						memset(p + x, v, n);
					}
					else if (n == 0 || x + n > width || !m_reader.Read(p + x, n))
						return Fail("bad run");
					x += n;
				}
			}
			return true;
		}

		// Flat pixels, or the old encoding where (1, 1, 1, n) repeats the previous pixel.
		// first: the scanline's first pixel, already read
		bool ReadOldRLE(const uint8_t first[4])
		{
			uint8_t px[4] = { first[0], first[1], first[2], first[3] };
			uint8_t prev[4] = { 0, 0, 0, 0 };
			bool bHavePixel = true;
			int x = 0, shift = 0;
			while (x < width)
			{
				if (!bHavePixel && !m_reader.Read(px, 4))
					return Fail("the file is cut short");
				bHavePixel = false;
				if (px[0] == 1 && px[1] == 1 && px[2] == 1)
				{
					const int n = px[3] << shift;
					if (x == 0 || shift > 16 || x + n > width)
						return Fail("bad run");
					for (int i = 0; i < n; i++)
						Store(x++, prev);
					shift += 8;
				}
				else
				{
					Store(x++, px);
					memcpy(prev, px, 4);
					shift = 0;
				}
			}
			return true;
		}

		void Store(int x, const uint8_t px[4])
		{
			for (int c = 0; c < 4; c++)
				m_planes[(size_t)c * width + x] = px[c];
		}

		FileReader m_reader;
		std::vector<uint8_t> m_planes;
		float m_scale[256] = {};
	};

	// The six .hdr faces in path, in the cubemap's order: the digit before the extension, as in
	// ListFiles()
	bool ListHDRFaces(const std::string& path, std::string faces[6])
	{
		std::error_code ec;
		if (!fs::is_directory(path, ec))
			return false;
		int found = 0;
		for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
		{
			if (!it->is_regular_file(ec))
				continue;
			const std::string name = it->path().filename().string();
			const size_t dot = name.find_last_of('.');
			if (dot == std::string::npos || dot == 0 || _stricmp(name.c_str() + dot, ".hdr") != 0)
				continue;
			const int key = name[dot - 1] - '0';
			if (key < 0 || key > 5 || !faces[key].empty())
				return false;
			faces[key] = path + "\\" + name;
			found++;
		}
		return found == 6;
	}

	// ---------------------------------------------------------------------------------------
	// Pass 1: the blocks
	// ---------------------------------------------------------------------------------------

	struct FaceBlocks
	{
		int size = 0;             // The face's resolution
		int blocks = 0;           // Blocks per side: min(LIGHT_SIZE, size)
		std::vector<float> rgb;   // blocks^2 * 3: each block's average
		std::vector<float> peak;  // blocks^2: each block's brightest texel (luminance)
		std::string error;
	};

	void ReadFaceBlocks(const std::string& file, FaceBlocks& out)
	{
		HDRReader hdr;
		if (!hdr.Open(file))
		{
			out.error = hdr.error;
			return;
		}
		if (hdr.width != hdr.height)
		{
			out.error = "the face isn't square";
			return;
		}
		const int size = hdr.width;
		const int L = std::min(LIGHT_SIZE, size);
		out.size = size;
		out.blocks = L;
		out.rgb.assign((size_t)L * L * 3, 0.0f);
		out.peak.assign((size_t)L * L, 0.0f);

		std::vector<float> line((size_t)size * 3);
		std::vector<double> acc((size_t)L * 3, 0.0);
		std::vector<int> blockOf(size), colCount(L, 0);
		for (int x = 0; x < size; x++)
		{
			blockOf[x] = (int)((int64_t)x * L / size);
			colCount[blockOf[x]]++;
		}

		int rows = 0, by = 0;
		for (int y = 0; y < size; y++)
		{
			if (!hdr.ReadScanline(line.data()))
			{
				out.error = hdr.error;
				return;
			}
			float* peakRow = &out.peak[(size_t)by * L];
			for (int x = 0; x < size; x++)
			{
				const float* c = &line[3 * (size_t)x];
				const int bx = blockOf[x];
				acc[3 * bx + 0] += c[0];
				acc[3 * bx + 1] += c[1];
				acc[3 * bx + 2] += c[2];
				peakRow[bx] = std::max(peakRow[bx], Luminance(c));
			}
			rows++;
			const int nextBy = (int)((int64_t)(y + 1) * L / size);
			if (y + 1 == size || nextBy != by)
			{
				for (int bx = 0; bx < L; bx++)
				{
					const double n = (double)rows * colCount[bx];
					for (int c = 0; c < 3; c++)
						out.rgb[((size_t)by * L + bx) * 3 + c] = (float)(acc[3 * bx + c] / n);
				}
				std::fill(acc.begin(), acc.end(), 0.0);
				rows = 0;
				by = nextBy;
			}
		}
	}

	// ---------------------------------------------------------------------------------------
	// The sun, the sky without it and the SH, from the blocks
	// ---------------------------------------------------------------------------------------

	struct SunSearch
	{
		double dir[3] = { 0, 0, 0 };   // Where to look for the sun's disk in pass 2
		double cutoffCos = 2.0;        // Only the texels this close to dir (2: none)
		float diskThreshold = 0.0f;    // Luminance
	};

	// hdr\sun_location.txt: where the cubemap's author put the sun
	struct SunLocation
	{
		bool valid = false;
		int face = 0, x = 0, y = 0;    // The .hdr face (0..5) and its pixel (from the top-left corner)
	};

	const char* SIDE_NAMES[6] = { "Right", "Left", "Top", "Bottom", "Front", "Back" };

	// The sun's center, with sun_location.txt: the block with the brightest texel this close to
	// the author's pixel. That texel must be SUN_LOCATION_MIN_CONTRAST times as bright as the sky
	// just past the largest disk (SUN_MAX_ANGLE .. + 2 deg, its average) and as the whole sky's
	// average, or there's no sun there: a texel, not a block's average, so a sun a few texels wide
	// isn't diluted by its block. The disk's blocks must be that much brighter than the sky around
	// it too.
	constexpr double SUN_LOCATION_SEARCH_ANGLE = 1.0; // deg
	constexpr double SUN_LOCATION_MIN_CONTRAST = 10.0;

	// Reads sun_location.txt: one line "Side, PixelX, PixelY" (Side: a face's name or 0..5). Empty
	// lines and lines that start with ; or # are skipped. false if the file isn't there; loc.valid
	// is false if it can't be read (the reason is logged).
	bool ReadSunLocation(const std::string& path, SunLocation& loc)
	{
		loc = SunLocation();
		FILE* file = nullptr;
		if (fopen_s(&file, path.c_str(), "rt") != 0 || file == nullptr)
			return false;
		char buf[256];
		std::string line;
		while (fgets(buf, sizeof(buf), file))
		{
			line = buf;
			const size_t first = line.find_first_not_of(" \t\r\n");
			if (first == std::string::npos || line[first] == ';' || line[first] == '#')
			{
				line.clear();
				continue;
			}
			break;
		}
		fclose(file);
		while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
			line.pop_back();

		std::string fields = line;
		for (char& ch : fields)
			if (ch == ',')
				ch = ' ';
		char side[64] = {};
		int x = 0, y = 0;
		if (sscanf_s(fields.c_str(), "%63s %d %d", side, (unsigned)sizeof(side), &x, &y) != 3)
		{
			log_debug("[DBG] [PROF] [HDR] ERROR: %s: \"%s\" isn't \"Side, PixelX, PixelY\"", path.c_str(), line.c_str());
			return true;
		}
		int face = -1;
		if (side[0] >= '0' && side[0] <= '5' && side[1] == 0)
			face = side[0] - '0';
		for (int f = 0; f < 6 && face < 0; f++)
			if (_stricmp(side, SIDE_NAMES[f]) == 0)
				face = f;
		if (face < 0)
		{
			log_debug("[DBG] [PROF] [HDR] ERROR: %s: the side \"%s\" isn't Right, Left, Top, Bottom, Front, Back or 0..5",
				path.c_str(), side);
			return true;
		}
		loc.valid = true;
		loc.face = face;
		loc.x = x;
		loc.y = y;
		return true;
	}

	void AnalyzeBlocks(const FaceBlocks faces[6], std::vector<float> sky[6], HDRCubeMapInfo& info, SunSearch& search,
		float sunThreshold, const SunLocation& loc)
	{
		const int L = faces[0].blocks;
		const size_t N = (size_t)L * L;

		// The direction and solid angle of each block
		std::vector<float> dirs(6 * N * 3), w(6 * N);
		double wSum = 0;
		for (int f = 0; f < 6; f++)
			for (int j = 0; j < L; j++)
				for (int i = 0; i < L; i++)
				{
					double d[3];
					FaceDir(f, 2.0 * (i + 0.5) / L - 1.0, 2.0 * (j + 0.5) / L - 1.0, d);
					const double len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
					const double len = sqrt(len2);
					const size_t k = f * N + (size_t)j * L + i;
					for (int c = 0; c < 3; c++)
						dirs[3 * k + c] = (float)(d[c] / len);
					w[k] = (float)(1.0 / (len2 * len));
					wSum += w[k];
				}
		// The weights add up to the whole sphere, 4 PI
		const double wNorm = 4.0 * PI / wSum;
		for (float& x : w)
			x = (float)(x * wNorm);

		for (int f = 0; f < 6; f++)
			sky[f] = faces[f].rgb;

		// The brightest block, and all the light
		size_t peakK = 0, peakFullK = 0;
		float peakLum = -1.0f, peakFull = 0.0f;
		double total = 0;
		for (int f = 0; f < 6; f++)
			for (size_t n = 0; n < N; n++)
			{
				const float lum = Luminance(&faces[f].rgb[3 * n]);
				total += (double)lum * w[f * N + n];
				if (lum > peakLum)
				{
					peakLum = lum;
					peakK = f * N + n;
				}
				if (faces[f].peak[n] > peakFull)
				{
					peakFull = faces[f].peak[n];
					peakFullK = f * N + n;
				}
			}
		// The sun's center: the brightest block, or the author's pixel (sun_location.txt)
		float centerDir[3] = { dirs[3 * peakK], dirs[3 * peakK + 1], dirs[3 * peakK + 2] };
		bool bLocation = loc.valid;
		double bg = 0; // With sun_location.txt: the sky around the sun (luminance)
		size_t diskK = peakK; // The disk's center block
		if (bLocation)
		{
			const int size = faces[loc.face].size;
			if (loc.x < 0 || loc.y < 0 || loc.x >= size || loc.y >= size)
			{
				log_debug("[DBG] [PROF] [HDR] ERROR: sun_location.txt: the pixel %d, %d is outside the %s face (%dx%d): the sun is found in the sky instead",
					loc.x, loc.y, SIDE_NAMES[loc.face], size, size);
				bLocation = false;
			}
			else
			{
				double d[3];
				FaceDir(loc.face, 2.0 * (loc.x + 0.5) / size - 1.0, 2.0 * (loc.y + 0.5) / size - 1.0, d);
				const double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
				for (int i = 0; i < 3; i++)
					centerDir[i] = (float)(d[i] / len);
				// The sun's block: the one with the brightest texel near the pixel (or the nearest block)
				const double searchCos = cos(SUN_LOCATION_SEARCH_ANGLE * PI / 180.0);
				double bestCos = -2.0;
				size_t nearestK = 0;
				float sunTexel = -1.0f;
				for (size_t k = 0; k < 6 * N; k++)
				{
					const double cosA = dirs[3 * k] * centerDir[0] + dirs[3 * k + 1] * centerDir[1] + dirs[3 * k + 2] * centerDir[2];
					if (cosA > bestCos)
					{
						bestCos = cosA;
						nearestK = k;
					}
					if (cosA >= searchCos && faces[k / N].peak[k % N] > sunTexel)
					{
						sunTexel = faces[k / N].peak[k % N];
						diskK = k;
					}
				}
				if (sunTexel < 0.0f)
				{
					diskK = nearestK;
					sunTexel = faces[nearestK / N].peak[nearestK % N];
				}
				// The disk's brightness: that block's average
				peakLum = Luminance(&faces[diskK / N].rgb[3 * (diskK % N)]);
				// The sky around it
				const double bgInCos = cos(SUN_MAX_ANGLE * PI / 180.0);
				const double bgOutCos = cos((SUN_MAX_ANGLE + 2.0) * PI / 180.0);
				double bgW = 0;
				for (size_t k = 0; k < 6 * N; k++)
				{
					const double cosA = dirs[3 * k] * centerDir[0] + dirs[3 * k + 1] * centerDir[1] + dirs[3 * k + 2] * centerDir[2];
					if (cosA < bgInCos && cosA >= bgOutCos)
					{
						bg += Luminance(&faces[k / N].rgb[3 * (k % N)]) * w[k];
						bgW += w[k];
					}
				}
				if (bgW > 0)
					bg /= bgW;
				// The whole sky's average (total is luminance * sr)
				const double skyAvg = total / (4.0 * PI);
				log_debug("[DBG] [PROF] [HDR] sun_location.txt: %s (%d), pixel %d, %d of %dx%d: dir %0.4f, %0.4f, %0.4f, brightest texel near it %0.4g (its block %0.4g), the sky around it %0.4g, the whole sky %0.4g",
					SIDE_NAMES[loc.face], loc.face, loc.x, loc.y, size, size, centerDir[0], centerDir[1], centerDir[2], sunTexel, peakLum, bg, skyAvg);
				if (sunTexel <= SUN_LOCATION_MIN_CONTRAST * std::max(bg, skyAvg) || sunTexel <= 0.0f)
				{
					log_debug("[DBG] [PROF] [HDR] ERROR: sun_location.txt: nothing there is %0.0fx as bright as the sky around it and the whole sky: the sun is found in the sky instead",
						SUN_LOCATION_MIN_CONTRAST);
					bLocation = false;
					for (int i = 0; i < 3; i++)
						centerDir[i] = dirs[3 * peakK + i];
					peakLum = Luminance(&faces[peakK / N].rgb[3 * (peakK % N)]);
					diskK = peakK;
				}
			}
		}
		// The disk is centered on its brightest block (with sun_location.txt, the sun's direction is
		// still the author's pixel)
		const float* peakDir = &dirs[3 * diskK];

		// The sun's disk: how far its bright blocks go from its center
		const double maxCos = cos(SUN_MAX_ANGLE * PI / 180.0);
		const double texelAngle = (PI / 2.0) / L;
		double minCos = 1.0;
		// With sun_location.txt, the disk grows from its center in rings one block wide while at
		// least half of a ring is bright, plus the bright blocks of the first ring that isn't (its
		// soft edge): a bright area nearby (a planet) isn't part of a faint sun
		const int rings = (int)(SUN_MAX_ANGLE * PI / 180.0 / texelAngle) + 2;
		std::vector<double> ringMinCos(bLocation ? rings : 0, 2.0);
		std::vector<int> ringBlocks(bLocation ? rings : 0, 0), ringBright(bLocation ? rings : 0, 0);
		for (size_t k = 0; k < 6 * N; k++)
		{
			const double cosA = dirs[3 * k] * peakDir[0] + dirs[3 * k + 1] * peakDir[1] + dirs[3 * k + 2] * peakDir[2];
			if (cosA < maxCos)
				continue;
			const float lum = Luminance(&faces[k / N].rgb[3 * (k % N)]);
			const bool bright = lum >= SUN_THRESHOLD * peakLum && (!bLocation || lum >= SUN_LOCATION_MIN_CONTRAST * bg);
			if (!bLocation)
			{
				if (bright)
					minCos = std::min(minCos, cosA);
				continue;
			}
			const int r = std::min(rings - 1, (int)(acos(std::min(1.0, cosA)) / texelAngle));
			ringBlocks[r]++;
			if (bright)
			{
				ringBright[r]++;
				ringMinCos[r] = std::min(ringMinCos[r], cosA);
			}
		}
		for (int r = 0; bLocation && r < rings; r++)
		{
			if (ringBlocks[r] == 0)
				continue;
			if (ringBright[r] > 0)
				minCos = std::min(minCos, ringMinCos[r]);
			if (2 * ringBright[r] < ringBlocks[r])
				break;
		}
		const double diskAngle = acos(std::min(1.0, minCos));

		// The sun's blocks: all of them up to a little past the disk's edge
		const double sunAngle = diskAngle + SUN_EDGE_TEXELS * texelAngle;
		const double sunCos = cos(std::min(PI, sunAngle));
		std::vector<uint8_t> isSun(6 * N, 0);
		for (size_t k = 0; k < 6 * N; k++)
		{
			const double cosA = dirs[3 * k] * peakDir[0] + dirs[3 * k + 1] * peakDir[1] + dirs[3 * k + 2] * peakDir[2];
			isSun[k] = cosA >= sunCos ? 1 : 0;
		}

		// The sky behind the sun: the average of a thin ring of blocks around it, so it meets the
		// sun's glow at the edge without a step
		const double ringCos = cos(std::min(PI, sunAngle + 1.5 * texelAngle));
		double ring[3] = { 0, 0, 0 }, ringW = 0;
		for (size_t k = 0; k < 6 * N; k++)
		{
			if (isSun[k])
				continue;
			const double cosA = dirs[3 * k] * peakDir[0] + dirs[3 * k + 1] * peakDir[1] + dirs[3 * k + 2] * peakDir[2];
			if (cosA < ringCos)
				continue;
			const float* c = &faces[k / N].rgb[3 * (k % N)];
			for (int i = 0; i < 3; i++)
				ring[i] += c[i] * w[k];
			ringW += w[k];
		}
		if (ringW > 0)
			for (int i = 0; i < 3; i++)
				ring[i] /= ringW;

		// The sun: what its blocks have above the sky behind it
		double sunColor[3] = { 0, 0, 0 }, sunDir[3] = { 0, 0, 0 };
		for (size_t k = 0; k < 6 * N; k++)
		{
			if (!isSun[k])
				continue;
			const float* c = &faces[k / N].rgb[3 * (k % N)];
			double excess[3];
			for (int i = 0; i < 3; i++)
			{
				excess[i] = std::max(0.0, c[i] - ring[i]);
				sunColor[i] += excess[i] * w[k];
			}
			const double lum = Luminance(excess) * w[k];
			for (int i = 0; i < 3; i++)
				sunDir[i] += lum * dirs[3 * k + i];
		}
		const double sunEnergy = Luminance(sunColor);
		const double dirLen = sqrt(sunDir[0] * sunDir[0] + sunDir[1] * sunDir[1] + sunDir[2] * sunDir[2]);
		info.sunEnergyFraction = total > 0 ? (float)(sunEnergy / total) : 0.0f;
		// The author's sun is a sun whatever its share of the light, as long as it's brighter than
		// the sky around it
		info.bHasSun = (bLocation || info.sunEnergyFraction >= sunThreshold) && dirLen > 0;

		if (info.bHasSun)
		{
			for (int i = 0; i < 3; i++)
			{
				// With sun_location.txt, the sun is exactly at the author's pixel
				info.sunDir[i] = bLocation ? centerDir[i] : (float)(sunDir[i] / dirLen);
				info.sunColor[i] = (float)sunColor[i];
			}
			// The sun's blocks get the sky behind it
			for (size_t k = 0; k < 6 * N; k++)
				if (isSun[k])
					for (int i = 0; i < 3; i++)
						sky[k / N][3 * (k % N) + i] = (float)ring[i];

			// The disk's size is measured around its center (with sun_location.txt, the author's
			// pixel may be a little off it)
			for (int i = 0; i < 3; i++)
				search.dir[i] = bLocation ? peakDir[i] : info.sunDir[i];
			search.cutoffCos = cos(std::min(PI, diskAngle + texelAngle));
			// The disk: the texels above half the sun's peak. The author's sun may not have the sky's
			// brightest texel: its peak is the brightest texel of its own blocks.
			float sunPeakFull = peakFull;
			if (bLocation)
			{
				sunPeakFull = 0.0f;
				for (size_t k = 0; k < 6 * N; k++)
					if (isSun[k])
						sunPeakFull = std::max(sunPeakFull, faces[k / N].peak[k % N]);
			}
			search.diskThreshold = (float)(SUN_DISK_THRESHOLD * sunPeakFull);
		}

		// The SH of the sky without the sun, like ComputeCubeMapSH(): band factors of the cosine
		// lobe, divided by PI
		const double band[9] = { 1.0, 2.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0, 0.25, 0.25, 0.25, 0.25, 0.25 };
		double acc[9][3] = {};
		for (size_t k = 0; k < 6 * N; k++)
		{
			const double x = dirs[3 * k], y = dirs[3 * k + 1], z = dirs[3 * k + 2];
			const double Y[9] = {
				0.282095,
				0.488603 * y, 0.488603 * z, 0.488603 * x,
				1.092548 * x * y, 1.092548 * y * z, 0.315392 * (3.0 * z * z - 1.0),
				1.092548 * x * z, 0.546274 * (x * x - y * y),
			};
			const float* c = &sky[k / N][3 * (k % N)];
			for (int b = 0; b < 9; b++)
				for (int i = 0; i < 3; i++)
					acc[b][i] += c[i] * Y[b] * w[k];
		}
		for (int b = 0; b < 9; b++)
			for (int i = 0; i < 3; i++)
				info.skySH[b][i] = (float)(acc[b][i] * band[b]);

		if (bLocation)
			log_debug("[DBG] [PROF] [HDR] Sun block %0.4g (sky's brightest texel %0.1f), all the light %0.4f (lum * sr), sun %0.2f%% (sun_location.txt: HDRSunThreshold isn't used), removed %0.2f deg across, sky behind it %0.4f, %0.4f, %0.4f",
				peakLum, peakFull, total, 100.0 * info.sunEnergyFraction,
				2.0 * sunAngle * 180.0 / PI, ring[0], ring[1], ring[2]);
		else
			log_debug("[DBG] [PROF] [HDR] Peak block %0.1f (texel %0.1f), all the light %0.4f (lum * sr), sun %0.2f%% (HDRSunThreshold %0.2f%%), removed %0.2f deg across, sky behind it %0.4f, %0.4f, %0.4f",
				peakLum, peakFull, total, 100.0 * info.sunEnergyFraction, 100.0 * sunThreshold,
				2.0 * sunAngle * 180.0 / PI, ring[0], ring[1], ring[2]);
		// The sun candidate is the brightest block (an average): a small sun can lose to a large
		// bright area. Then its brightest texel is somewhere else, and no threshold finds it
		// (sun_location.txt can).
		const float* fullDir = &dirs[3 * peakFullK];
		const double fullCos = fullDir[0] * peakDir[0] + fullDir[1] * peakDir[1] + fullDir[2] * peakDir[2];
		if (!bLocation && fullCos < sunCos)
			log_debug("[DBG] [PROF] [HDR] The brightest texel (%0.1f, dir %0.4f, %0.4f, %0.4f) is %0.1f deg from the sun candidate (dir %0.4f, %0.4f, %0.4f)",
				peakFull, fullDir[0], fullDir[1], fullDir[2], acos(std::max(-1.0, std::min(1.0, fullCos))) * 180.0 / PI,
				peakDir[0], peakDir[1], peakDir[2]);
	}

	// ---------------------------------------------------------------------------------------
	// Pass 2: the JPGs and the sun's disk
	// ---------------------------------------------------------------------------------------

	bool WriteSkyFace(IWICImagingFactory* factory, const std::string& file, int face, const std::string& jpgPath,
		float exposure, const SunSearch& search, double& sunSolidAngle, std::string& error)
	{
		sunSolidAngle = 0;
		HDRReader hdr;
		if (!hdr.Open(file))
		{
			error = hdr.error;
			return false;
		}
		const int size = hdr.width;
		int k = 1;
		while (size / k > MAX_SKY_SIZE && size % (2 * k) == 0)
			k *= 2;
		const int jpgSize = size / k;

		// Linear 0..1 to sRGB 0..255 (made once: the initialization of a static is thread-safe)
		static const std::vector<uint8_t> s_toSRGB = []()
		{
			std::vector<uint8_t> lut(4096);
			for (int i = 0; i < 4096; i++)
			{
				const double c = i / 4095.0;
				const double s = c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
				lut[i] = (uint8_t)std::min(255.0, s * 255.0 + 0.5);
			}
			return lut;
		}();

		ComPtr<IWICStream> stream;
		ComPtr<IWICBitmapEncoder> encoder;
		ComPtr<IWICBitmapFrameEncode> frame;
		ComPtr<IPropertyBag2> props;
		HRESULT hr = factory->CreateStream(&stream);
		if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(Widen(jpgPath).c_str(), GENERIC_WRITE);
		if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder);
		if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
		if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &props);
		if (SUCCEEDED(hr))
		{
			PROPBAG2 option = {};
			option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
			VARIANT value;
			VariantInit(&value);
			value.vt = VT_R4;
			value.fltVal = 0.95f;
			props->Write(1, &option, &value);
			hr = frame->Initialize(props.Get());
		}
		if (SUCCEEDED(hr)) hr = frame->SetSize(jpgSize, jpgSize);
		WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
		if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
		if (SUCCEEDED(hr) && format != GUID_WICPixelFormat24bppBGR)
			hr = E_FAIL;
		if (FAILED(hr))
		{
			char msg[64];
			sprintf_s(msg, "can't create the JPG: 0x%x", (unsigned)hr);
			error = msg;
			return false;
		}

		const bool bSun = search.cutoffCos <= 1.0;
		const double texelSolidAngle = (2.0 / size) * (2.0 / size);
		const UINT stride = jpgSize * 3;
		const int BATCH = 32;
		std::vector<float> line((size_t)size * 3);
		std::vector<float> acc((size_t)jpgSize * 3, 0.0f);
		std::vector<uint8_t> batch((size_t)stride * BATCH);
		int batchRows = 0;
		const float scale = exposure / (float)(k * k);
		for (int y = 0; y < size; y++)
		{
			if (!hdr.ReadScanline(line.data()))
			{
				error = hdr.error;
				return false;
			}
			for (int x = 0; x < size; x++)
			{
				const float* c = &line[3 * (size_t)x];
				float* a = &acc[3 * (size_t)(x / k)];
				a[0] += c[0];
				a[1] += c[1];
				a[2] += c[2];
				// The sun's disk: its bright texels
				if (bSun && Luminance(c) >= search.diskThreshold)
				{
					double d[3];
					FaceDir(face, 2.0 * (x + 0.5) / size - 1.0, 2.0 * (y + 0.5) / size - 1.0, d);
					const double len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
					const double len = sqrt(len2);
					if ((d[0] * search.dir[0] + d[1] * search.dir[1] + d[2] * search.dir[2]) / len >= search.cutoffCos)
						sunSolidAngle += texelSolidAngle / (len2 * len);
				}
			}
			if ((y + 1) % k != 0)
				continue;

			uint8_t* row = &batch[(size_t)batchRows * stride];
			for (int x = 0; x < jpgSize; x++)
			{
				for (int c = 0; c < 3; c++)
				{
					const float v = std::min(1.0f, std::max(0.0f, acc[3 * x + c] * scale));
					// BGR
					row[3 * x + 2 - c] = s_toSRGB[(int)(v * 4095.0f + 0.5f)];
				}
			}
			std::fill(acc.begin(), acc.end(), 0.0f);
			batchRows++;
			if (batchRows == BATCH || y + 1 == size)
			{
				hr = frame->WritePixels(batchRows, stride, stride * batchRows, batch.data());
				if (FAILED(hr))
					break;
				batchRows = 0;
			}
		}
		if (SUCCEEDED(hr)) hr = frame->Commit();
		if (SUCCEEDED(hr)) hr = encoder->Commit();
		if (FAILED(hr))
		{
			char msg[64];
			sprintf_s(msg, "can't write the JPG: 0x%x", (unsigned)hr);
			error = msg;
			return false;
		}
		return true;
	}

	// ---------------------------------------------------------------------------------------
	// light.dds and light.txt
	// ---------------------------------------------------------------------------------------

	// The sky without its sun as a cubemap: RGBA16F, with mips down to 1x1
	bool WriteLightDDS(const std::string& path, const std::vector<float> sky[6], int L)
	{
		int levels = 1;
		for (int s = L; s > 1 && s % 2 == 0; s /= 2)
			levels++;

		uint32_t header[31] = {};
		header[0] = 124;                               // dwSize
		header[1] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000; // CAPS, HEIGHT, WIDTH, PIXELFORMAT, MIPMAPCOUNT
		header[2] = L;                                 // dwHeight
		header[3] = L;                                 // dwWidth
		header[6] = levels;                            // dwMipMapCount
		header[18] = 32;                               // ddspf.dwSize
		header[19] = 0x4;                              // DDPF_FOURCC
		header[20] = MAKEFOURCC('D', 'X', '1', '0');
		header[26] = 0x1000 | 0x8 | 0x400000;          // TEXTURE, COMPLEX, MIPMAP
		header[27] = 0x200 | 0xFC00;                   // CUBEMAP, all the faces
		const uint32_t dx10[5] = {
			10,  // DXGI_FORMAT_R16G16B16A16_FLOAT
			3,   // D3D10_RESOURCE_DIMENSION_TEXTURE2D
			0x4, // D3D11_RESOURCE_MISC_TEXTURECUBE
			1,   // One cube
			0,
		};

		FILE* file = nullptr;
		if (fopen_s(&file, path.c_str(), "wb") != 0 || file == nullptr)
			return false;
		const uint32_t magic = MAKEFOURCC('D', 'D', 'S', ' ');
		bool ok = fwrite(&magic, 4, 1, file) == 1 && fwrite(header, sizeof(header), 1, file) == 1 &&
			fwrite(dx10, sizeof(dx10), 1, file) == 1;

		std::vector<uint16_t> halves;
		for (int f = 0; f < 6 && ok; f++)
		{
			std::vector<float> mip = sky[f];
			int s = L;
			for (int level = 0; level < levels && ok; level++)
			{
				halves.resize((size_t)s * s * 4);
				for (size_t n = 0; n < (size_t)s * s; n++)
				{
					for (int c = 0; c < 3; c++)
						halves[4 * n + c] = DirectX::PackedVector::XMConvertFloatToHalf(std::min(mip[3 * n + c], 65504.0f));
					halves[4 * n + 3] = DirectX::PackedVector::XMConvertFloatToHalf(1.0f);
				}
				ok = fwrite(halves.data(), halves.size() * 2, 1, file) == 1;
				if (level + 1 < levels)
				{
					// The next mip: the average of 2x2 texels
					const int h = s / 2;
					std::vector<float> next((size_t)h * h * 3);
					for (int j = 0; j < h; j++)
						for (int i = 0; i < h; i++)
							for (int c = 0; c < 3; c++)
								next[((size_t)j * h + i) * 3 + c] = 0.25f * (
									mip[((size_t)(2 * j) * s + 2 * i) * 3 + c] + mip[((size_t)(2 * j) * s + 2 * i + 1) * 3 + c] +
									mip[((size_t)(2 * j + 1) * s + 2 * i) * 3 + c] + mip[((size_t)(2 * j + 1) * s + 2 * i + 1) * 3 + c]);
					mip.swap(next);
					s = h;
				}
			}
		}
		ok = fclose(file) == 0 && ok;
		return ok;
	}

	// HDRSunThreshold's default: it isn't in the stamp, so the caches made before it stay valid
	constexpr float DEFAULT_SUN_THRESHOLD = 0.05f;

	// What the cache was made from: when it changes, the cache is rebuilt
	std::string MakeStamp(const std::string faces[6], const HDRCacheSettings& settings, const SunLocation& loc)
	{
		char buf[96];
		sprintf_s(buf, "v%d exposure %0.4f", CACHE_VERSION, settings.exposure);
		std::string stamp = buf;
		if (fabs(settings.sunThreshold - DEFAULT_SUN_THRESHOLD) > 0.00005f)
		{
			sprintf_s(buf, " sun %0.4f", settings.sunThreshold);
			stamp += buf;
		}
		if (loc.valid)
		{
			sprintf_s(buf, " loc %d %d %d", loc.face, loc.x, loc.y);
			stamp += buf;
		}
		for (int f = 0; f < 6; f++)
		{
			struct _stat64 st = {};
			_stat64(faces[f].c_str(), &st);
			sprintf_s(buf, " %lld:%lld", (long long)st.st_size, (long long)st.st_mtime);
			stamp += buf;
		}
		return stamp;
	}

	bool WriteLightTxt(const std::string& path, const std::string& stamp, const HDRCubeMapInfo& info)
	{
		FILE* file = nullptr;
		if (fopen_s(&file, path.c_str(), "wt") != 0 || file == nullptr)
			return false;
		fprintf(file, "; Made by ddraw.dll from the .hdr files of this cubemap, with light.dds and the six JPGs. Delete this file to rebuild them.\n");
		fprintf(file, "; They work without the .hdr files too (with the exposure and the sun threshold they were made with).\n");
		fprintf(file, "stamp = %s\n", stamp.c_str());
		fprintf(file, "has_sun = %d\n", info.bHasSun ? 1 : 0);
		fprintf(file, "sun_dir = %0.9g, %0.9g, %0.9g\n", info.sunDir[0], info.sunDir[1], info.sunDir[2]);
		fprintf(file, "sun_color = %0.9g, %0.9g, %0.9g\n", info.sunColor[0], info.sunColor[1], info.sunColor[2]);
		fprintf(file, "sun_solid_angle = %0.9g\n", info.sunSolidAngle);
		fprintf(file, "sun_energy_fraction = %0.9g\n", info.sunEnergyFraction);
		for (int b = 0; b < 9; b++)
			fprintf(file, "sky_sh%d = %0.9g, %0.9g, %0.9g\n", b, info.skySH[b][0], info.skySH[b][1], info.skySH[b][2]);
		return fclose(file) == 0;
	}

	// Reads light.txt if its stamp matches and the rest of the cache is there. An empty stamp
	// accepts any (a cache without its .hdr files); storedStamp gets light.txt's. jpgNames: the
	// six JPGs that the .hdr files make (SkyJPGName()), nullptr without the .hdr files.
	bool ReadCache(const std::string& hdrDir, const std::string& skyDir, const std::string& stamp,
		HDRCubeMapInfo& info, std::string* storedStamp, const std::string* jpgNames)
	{
		std::error_code ec;
		if (!fs::exists(hdrDir + "\\light.dds", ec))
			return false;
		if (!HasSkyJPGs(skyDir, jpgNames))
			return false;

		FILE* file = nullptr;
		if (fopen_s(&file, (hdrDir + "\\light.txt").c_str(), "rt") != 0 || file == nullptr)
			return false;
		HDRCubeMapInfo r;
		bool bStamp = false;
		int found = 0;
		char buf[1024];
		while (fgets(buf, sizeof(buf), file))
		{
			std::string line = buf;
			while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
				line.pop_back();
			const size_t eq = line.find(" = ");
			if (line.empty() || line[0] == ';' || eq == std::string::npos)
				continue;
			const std::string key = line.substr(0, eq);
			const char* value = line.c_str() + eq + 3;
			int i = 0, sh = -1;
			if (key == "stamp")
			{
				bStamp = stamp.empty() || stamp == value;
				if (storedStamp != nullptr)
					*storedStamp = value;
			}
			else if (key == "has_sun" && sscanf_s(value, "%d", &i) == 1)
			{
				r.bHasSun = i != 0;
				found++;
			}
			else if (key == "sun_dir" && sscanf_s(value, "%f, %f, %f", &r.sunDir[0], &r.sunDir[1], &r.sunDir[2]) == 3)
				found++;
			else if (key == "sun_color" && sscanf_s(value, "%f, %f, %f", &r.sunColor[0], &r.sunColor[1], &r.sunColor[2]) == 3)
				found++;
			else if (key == "sun_solid_angle" && sscanf_s(value, "%f", &r.sunSolidAngle) == 1)
				found++;
			else if (key == "sun_energy_fraction" && sscanf_s(value, "%f", &r.sunEnergyFraction) == 1)
				found++;
			else if (sscanf_s(key.c_str(), "sky_sh%d", &sh) == 1 && sh >= 0 && sh < 9 &&
				sscanf_s(value, "%f, %f, %f", &r.skySH[sh][0], &r.skySH[sh][1], &r.skySH[sh][2]) == 3)
				found++;
		}
		fclose(file);
		if (!bStamp || found != 14)
			return false;
		info = r;
		return true;
	}

	bool BuildCache(const std::string faces[6], const std::string& hdrDir, const std::string& skyDir,
		const HDRCacheSettings& settings, const SunLocation& loc, const std::string& stamp, HDRCubeMapInfo& info)
	{
		const float exposure = settings.exposure;
		const auto t0 = Clock::now();
		std::error_code ec;
		// light.txt marks a finished cache: it goes first and comes back last. The old faces' JPGs
		// go too: the cubemap's folder must have only the six faces (LoadCubeMap() wants six
		// files), and the .hdr files' names may have changed. Nothing else in it is touched.
		fs::remove(hdrDir + "\\light.txt", ec);
		for (fs::directory_iterator it(skyDir, ec), end; !ec && it != end; it.increment(ec))
		{
			std::error_code ec2;
			if (it->is_regular_file(ec2) && IsFaceJPGName(it->path().filename().string()))
				fs::remove(it->path(), ec2);
		}

		// Pass 1: the blocks, the six faces in parallel
		FaceBlocks blocks[6];
		{
			std::vector<std::thread> threads;
			for (int f = 0; f < 6; f++)
				threads.emplace_back([&, f]()
				{
					try { ReadFaceBlocks(faces[f], blocks[f]); }
					catch (...) { blocks[f].error = "out of memory"; }
				});
			for (auto& t : threads)
				t.join();
		}
		for (int f = 0; f < 6; f++)
		{
			if (!blocks[f].error.empty())
			{
				log_debug("[DBG] [PROF] [HDR] ERROR: %s: %s", faces[f].c_str(), blocks[f].error.c_str());
				return false;
			}
			if (blocks[f].size != blocks[0].size)
			{
				log_debug("[DBG] [PROF] [HDR] ERROR: the faces aren't all the same size (%d, %d)", blocks[0].size, blocks[f].size);
				return false;
			}
		}
		const double t1 = Seconds(t0);

		std::vector<float> sky[6];
		SunSearch search;
		info = HDRCubeMapInfo();
		AnalyzeBlocks(blocks, sky, info, search, settings.sunThreshold, loc);
		const int L = blocks[0].blocks;
		const int size = blocks[0].size;
		for (int f = 0; f < 6; f++)
		{
			blocks[f].rgb.clear();
			blocks[f].rgb.shrink_to_fit();
			blocks[f].peak.clear();
			blocks[f].peak.shrink_to_fit();
		}
		const double t2 = Seconds(t0);

		// Pass 2: the JPGs and the sun's disk
		double solidAngles[6] = {};
		std::string errors[6];
		{
			std::vector<std::thread> threads;
			for (int f = 0; f < 6; f++)
				threads.emplace_back([&, f]()
				{
					const HRESULT hrCOM = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
					try
					{
						ComPtr<IWICImagingFactory> factory;
						if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
							errors[f] = "can't create the WIC factory";
						else
							WriteSkyFace(factory.Get(), faces[f], f, skyDir + "\\" + SkyJPGName(faces[f]),
								exposure, search, solidAngles[f], errors[f]);
					}
					catch (...) { errors[f] = "out of memory"; }
					if (SUCCEEDED(hrCOM))
						CoUninitialize();
				});
			for (auto& t : threads)
				t.join();
		}
		for (int f = 0; f < 6; f++)
			if (!errors[f].empty())
			{
				log_debug("[DBG] [PROF] [HDR] ERROR: %s: %s", faces[f].c_str(), errors[f].c_str());
				return false;
			}
		for (int f = 0; f < 6; f++)
			info.sunSolidAngle += (float)solidAngles[f];
		const double t3 = Seconds(t0);

		if (!WriteLightDDS(hdrDir + "\\light.dds", sky, L))
		{
			log_debug("[DBG] [PROF] [HDR] ERROR: can't write %s\\light.dds", hdrDir.c_str());
			return false;
		}
		if (!WriteLightTxt(hdrDir + "\\light.txt", stamp, info))
		{
			log_debug("[DBG] [PROF] [HDR] ERROR: can't write %s\\light.txt", hdrDir.c_str());
			return false;
		}
		log_debug("[DBG] [PROF] [HDR] Cache built in %0.2f s (blocks %0.2f, sun + SH %0.2f, JPGs %0.2f): faces %dx%d, light %dx%d",
			Seconds(t0), t1, t2 - t1, t3 - t2, size, size, L, L);
		return true;
	}
}

// A cache without its .hdr files (ReadCache() checks that it's complete)
static bool HasHDRCache(const std::string& path)
{
	std::error_code ec;
	return fs::exists(path + HDR_DIR + "\\light.txt", ec);
}

bool IsHDRCubeMapFolder(const std::string& path)
{
	std::string faces[6];
	return ListHDRFaces(path + HDR_DIR, faces) || HasHDRCache(path);
}

bool HDRCacheNeedsRebuild(const std::string& path, const HDRCacheSettings& settings)
{
	const std::string hdrDir = path + HDR_DIR;
	std::string faces[6], jpgNames[6];
	if (!ListHDRFaces(hdrDir, faces))
		return false;
	for (int f = 0; f < 6; f++)
		jpgNames[f] = SkyJPGName(faces[f]);
	SunLocation loc;
	ReadSunLocation(hdrDir + "\\sun_location.txt", loc);
	HDRCubeMapInfo info;
	return !ReadCache(hdrDir, path, MakeStamp(faces, settings, loc), info, nullptr, jpgNames);
}

bool PrepareHDRCubeMap(const std::string& path, const HDRCacheSettings& settings,
	std::string& skyPath, std::string& lightDDSPath, HDRCubeMapInfo& info)
{
	const float exposure = settings.exposure;
	const std::string hdrDir = path + HDR_DIR;
	skyPath = path;
	lightDDSPath = hdrDir + "\\light.dds";

	// The author's sun, if there's sun_location.txt
	SunLocation loc;
	const bool bLocationFile = ReadSunLocation(hdrDir + "\\sun_location.txt", loc);

	std::string faces[6], jpgNames[6];
	const bool bHDRFaces = ListHDRFaces(hdrDir, faces);
	if (bHDRFaces)
		for (int f = 0; f < 6; f++)
			jpgNames[f] = SkyJPGName(faces[f]);
	if (!bHDRFaces)
	{
		// No .hdr files: the cache is used as it is (a cubemap distributed without them)
		std::string storedStamp;
		if (!HasHDRCache(path) || !ReadCache(hdrDir, skyPath, "", info, &storedStamp, nullptr))
		{
			log_debug("[DBG] [PROF] [HDR] ERROR: %s doesn't have six .hdr faces (the digit before .hdr: 0..5) or a complete cache "
				"(%s\\light.txt and light.dds, and only the six faces' JPGs in %s)", hdrDir.c_str(), hdrDir.c_str(), path.c_str());
			return false;
		}
		int version = 0;
		float cacheExposure = 1.0f;
		float cacheSunThreshold = DEFAULT_SUN_THRESHOLD;
		const size_t sunPos = storedStamp.find(" sun ");
		if (sunPos != std::string::npos)
			sscanf_s(storedStamp.c_str() + sunPos, " sun %f", &cacheSunThreshold);
		if (sscanf_s(storedStamp.c_str(), "v%d exposure %f", &version, &cacheExposure) == 2)
		{
			log_debug("[DBG] [PROF] [HDR] %s: using its cache without .hdr files (v%d, exposure %0.3f, sun threshold %0.4f)",
				path.c_str(), version, cacheExposure, cacheSunThreshold);
			if (fabs(cacheExposure - exposure) > 0.0001f)
				log_debug("[DBG] [PROF] [HDR] HDRExposure %0.3f is ignored: changing it needs the .hdr files", exposure);
			if (fabs(cacheSunThreshold - settings.sunThreshold) > 0.00005f)
				log_debug("[DBG] [PROF] [HDR] HDRSunThreshold %0.4f is ignored: changing it needs the .hdr files", settings.sunThreshold);
		}
		else
			log_debug("[DBG] [PROF] [HDR] %s: using its cache without .hdr files", path.c_str());
		// The cache has the sun it was made with
		char locStamp[64] = {};
		if (loc.valid)
			sprintf_s(locStamp, " loc %d %d %d ", loc.face, loc.x, loc.y);
		if (bLocationFile && (!loc.valid || (storedStamp + " ").find(locStamp) == std::string::npos))
			log_debug("[DBG] [PROF] [HDR] sun_location.txt is ignored: changing the sun needs the .hdr files");
	}
	else if (ReadCache(hdrDir, skyPath, MakeStamp(faces, settings, loc), info, nullptr, jpgNames))
		log_debug("[DBG] [PROF] [HDR] %s: using its cache", path.c_str());
	else
	{
		const std::string stamp = MakeStamp(faces, settings, loc);
		if (loc.valid)
			log_debug("[DBG] [PROF] [HDR] %s: building its cache (exposure %0.3f, the sun from sun_location.txt)",
				path.c_str(), exposure);
		else
			log_debug("[DBG] [PROF] [HDR] %s: building its cache (exposure %0.3f, sun threshold %0.4f)",
				path.c_str(), exposure, settings.sunThreshold);
		bool ok = false;
		try { ok = BuildCache(faces, hdrDir, skyPath, settings, loc, stamp, info); }
		catch (...) { log_debug("[DBG] [PROF] [HDR] ERROR: out of memory"); }
		if (!ok)
			return false;
	}

	const float* d = info.sunDir;
	const float* c = info.sunColor;
	log_debug("[DBG] [PROF] [HDR] Sun: %s, dir %0.4f, %0.4f, %0.4f, color %0.4g, %0.4g, %0.4g, %0.1f%% of the light, disk %0.6f sr (%0.2f deg across)",
		info.bHasSun ? "yes" : "no", d[0], d[1], d[2], c[0], c[1], c[2], 100.0f * info.sunEnergyFraction,
		info.sunSolidAngle, 2.0 * sqrt(info.sunSolidAngle / PI) * 180.0 / PI);
	log_debug("[DBG] [PROF] [HDR] Sky without the sun: average light %0.4f, %0.4f, %0.4f",
		info.skySH[0][0] * 0.282095f, info.skySH[0][1] * 0.282095f, info.skySH[0][2] * 0.282095f);
	return true;
}
