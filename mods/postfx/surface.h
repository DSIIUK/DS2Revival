#pragma once
#include <d3d9.h>

namespace gfx::surface {
void Discover();
void ReleaseAll();
bool Active();
class Material {
    unsigned source = 0;
    IDirect3DStateBlock9* state = nullptr;
public:
    explicit Material(IDirect3DDevice9* dev);
    ~Material();
    unsigned Emitter() const { return source; }
    bool Bound() const { return state != nullptr; }
    Material(const Material&) = delete;
    Material& operator=(const Material&) = delete;
};
}  // namespace gfx::surface
