#include "art.h"
#include "portrait_model.h"
#include "../../modloader/tank.h"
#include <algorithm>
#include <mutex>

namespace portrait {
using namespace tank;
namespace {
bool g_artReady = false;
bool g_expansion = false;
struct ArtLayer {
    std::wstring path;
    int priority;
    bool folder;
    Tank tank;
};
std::vector<ArtLayer> art;
std::mutex artLock, renderLock;
}  // namespace

void AddArtLayer(const std::wstring& path, int priority, bool folder) {
    std::lock_guard<std::mutex> guard(artLock);
    for (const auto& a : art)
        if (a.priority == priority && !_wcsicmp(path.c_str(), a.path.c_str())) return;
    auto pos = std::find_if(art.begin(), art.end(), [priority](const ArtLayer& a) { return priority < a.priority; });
    art.insert(pos, ArtLayer{path, priority, folder, {}});
}
void RemoveArtLayer(const std::wstring& path, int priority) {
    std::lock_guard<std::mutex> guard(artLock);
    art.erase(std::remove_if(art.begin(), art.end(), [&](const ArtLayer& a) { return a.priority == priority && !_wcsicmp(path.c_str(), a.path.c_str()); }), art.end());
}

// Paths are internal model recipes. Never reinterpret a file from an
// overlay that failed to decode as the lower priority original.
static bool ReadArt(std::vector<ArtLayer>& layers, const std::string& path, std::string& data) {
    if (path.compare(0, 4, "art/") || path.find("..") != std::string::npos) return false;
    for (auto& a : layers) {
        if (a.folder) {
            const auto file = a.path + L"\\" + std::wstring(path.begin(), path.end());
            if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            ds2::log().Write("portrait: loose overlay %s", path.c_str());
            return ReadAll(file, data);
        }
        if (a.tank.index.empty() && !OpenTank(a.path, a.tank)) {
            a.tank = Tank{};
            continue;
        }
        TankEntry e;
        if (FindInTank(a.tank, path, e)) return ReadEntry(a.tank, e, data);
    }
    return false;
}

static bool RenderPortrait(const char* key, bool expansion, uint32_t* out) {
    // Bound scratch memory to one render. Snapshot the search order so
    // a new mount never waits for archive I/O or rasterization.
    std::lock_guard<std::mutex> render(renderLock);
    std::vector<ArtLayer> layers;
    {
        std::lock_guard<std::mutex> guard(artLock);
        layers = art;
    }
    return portrait::Render(key, expansion, [&](const std::string& path, std::string& data) {
        return ReadArt(layers, path, data);
    }, out);
}

void InitArtLayers(const std::wstring& exeDir, const std::wstring& base, bool expansion) {
    g_expansion = expansion;
    // Stock installs without any mods skip the mount hooks altogether.
    if (expansion) AddArtLayer(exeDir + L"\\Resources\\xObjects.ds2res", 0x3fffdfff, false);
    if (!base.empty()) AddArtLayer(base + L"\\Resources\\Objects.ds2res", 0x3fffffff, false);
    g_artReady = true;
}

// Called from a HUD worker. No C++ objects or allocated
// buffers cross the ASI boundary. The caller owns the 256-square result.
extern "C" __declspec(dllexport) int __cdecl DS2RenderPartyPortrait(const char* key, uint32_t* out) {
    if (!g_artReady) return 0;
    try {
        return RenderPortrait(key, g_expansion, out) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

}  // namespace portrait
