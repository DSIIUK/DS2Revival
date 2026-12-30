#include "gamegui.h"
#include "editbox.h"
#include "enginetext.h"
#include "../common/plugin.h"
#include <algorithm>
#include <cstring>
#include <windowsx.h>

namespace options::gui {
namespace {

// Parts that both games have. (Edit boxes and the parts of the multiplayer forms crash when they are used outside their own screen; these do not.)
constexpr const char* kFramePart = "ui:interfaces:common:dialog_main";
constexpr const char* kPicturePart = "ui:interfaces:backend:dialogue_box:dialogue_box:window_disable_portrait";
constexpr const char* kTextPart = "ui:interfaces:backend:dialogue_box:dialogue_box:text_speaker_name";
constexpr const char* kFontNames[kFonts] = {"b_gui_fnt_12p_ringbearer-gold", "b_gui_fnt_16p_ringbearer-gold", "b_gui_fnt_22p_ringbearer-gold"};
constexpr int kTextureOff = 0xA8;       // UIWindow: which texture it shows
constexpr int kPressMessage = 9;        // msg_onbuttonpress: a frame carries its look as the action of this message

struct {
    void*(__cdecl* shell)();
    void*(__thiscall* create)(void*, const char*, const char*, const char*); void*(__thiscall* iface)(void*, const char*);
    void(__thiscall* blank)(void*, const void*); void(__thiscall* onTop)(void*, const void*); void(__thiscall* hide)(void*, const void*);
    void(__thiscall* rect)(void*, int, int, int, int, bool); void(__thiscall* visible)(void*, bool); void(__thiscall* alpha)(void*, float);
    bool(__thiscall* texture)(void*, const char*, bool); bool(__thiscall* action)(void*, int, const void*); bool(__thiscall* receive)(void*, const void*);
    void(__thiscall* text)(void*, const void*, bool); void(__thiscall* color)(void*, unsigned); void(__thiscall* side)(void*, int); void(__thiscall* font)(void*, const void*);
    bool(__thiscall* order)(void*, const void*, const void*, int); void(__thiscall* sound)(void*, const void*);
    int(__thiscall* mouseX)(void*); int(__thiscall* mouseY)(void*); int(__thiscall* width)(void*); int(__thiscall* height)(void*);
    int fontOff;
} g;
bool Engine() {
    static const bool ok = [] {
        const struct { void* at; const char* name; } want[] = {
            {&g.shell, "?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ"}, {&g.create, "?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z"},
            {&g.iface, "?FindInterface@UIShell@@QAEPAUGUInterface@@PBD@Z"}, {&g.blank, "?AddBlankInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z"},
            {&g.onTop, "?ShowInterfaceOnTop@UIShell@@QAEXABV?$gpbstring@D@@@Z"}, {&g.hide, "?HideInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z"},
            {&g.rect, "?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z"}, {&g.visible, "?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z"},
            {&g.alpha, "?SetAlpha@UIWindow@@QAEXM@Z"}, {&g.texture, "?FUBI_RENAME_LoadTexture@UIWindow@@QAE_NPBD_N@Z"},
            {&g.action, "?AddEventToAction@UIWindow@@QAE_NW4eUIMessage@@ABV?$gpbstring@D@@@Z"}, {&g.receive, "?ReceiveMessage@UIWindow@@QAE_NABV?$gpbstring@D@@@Z"},
            {&g.text, "?SetText@UIText@@AAEXABV?$gpbstring@D@@_N@Z"}, {&g.color, "?SetColor@UIText@@QAEXI@Z"},
            {&g.side, "?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z"}, {&g.font, "?SetFont@UIText@@QAEXABV?$gpbstring@D@@@Z"},
            {&g.order, "?UpdateWindowDrawOrder@UIShell@@QAE_NABV?$gpbstring@D@@0H@Z"}, {&g.sound, "?PlayUISound@UIShell@@QAEXABV?$gpbstring@D@@@Z"},
            {&g.mouseX, "?GetMouseX@UIShell@@QBEHXZ"}, {&g.mouseY, "?GetMouseY@UIShell@@QBEHXZ"},
            {&g.width, "?GetScreenWidth@UIShell@@QBEHXZ"}, {&g.height, "?GetScreenHeight@UIShell@@QBEHXZ"},
        };
        for (const auto& w : want) {
            FARPROC p = GetProcAddress(GetModuleHandleA(nullptr), w.name);
            if (!p) { ds2::log().Write("SKIP game screens: %s not found", w.name); return false; }
            *static_cast<FARPROC*>(w.at) = p;
        }
        const BYTE* f = reinterpret_cast<const BYTE*>(g.font);   // it keeps the font it finds: mov [esi+place], eax
        for (int i = 0; i < 0x40; ++i)
            if (f[i] == 0x89 && f[i + 1] == 0x86 && *reinterpret_cast<const DWORD*>(f + i + 2) < 0x400) { g.fontOff = *reinterpret_cast<const int*>(f + i + 2); break; }
        if (!g.fontOff) ds2::log().Write("SKIP game screens: the width of a text is not known; long ones are not shortened");
        return true;
    }();
    return ok;
}

void MakeFrame(void* w, const std::string& look) {
    EngineText action(("loadgridimage(" + look + ")").c_str()), press("onbuttonpress");
    if (!action.ok || !press.ok) return;
    g.action(w, kPressMessage, action.b);
    g.receive(w, press.b);
}
void MakeText(void* w, const std::string& font) {
    EngineText name(font.c_str());
    if (name.ok) g.font(w, name.b);
}

void MakeFill(void* w, const std::string& colour) {
    g.texture(w, "b_gui_el_16pxbox-gray10", false);
    EngineText action(("vertexcolor(" + colour + ")").c_str()), press("onbuttonpress");
    if (!action.ok || !press.ok) return;
    g.action(w, kPressMessage, action.b);
    g.receive(w, press.b);
}

}  // namespace

void Sound(const char* name) {
    void* shell = Engine() ? g.shell() : nullptr;
    EngineText n(name);
    if (shell && n.ok) g.sound(shell, n.b);
}

// The first word of a GUInterface: bit 0 = modal (as "modal = true" in the game's own dialogs: nothing under it answers to the pointer), bit 2 = visible.
static void Modal(void* iface, bool on) {
    unsigned& bits = *static_cast<unsigned*>(iface);
    bits = on ? bits | 1u : bits & ~1u;
}

bool Screen::Open() {
    void* shell = Engine() ? g.shell() : nullptr;
    EngineText name(name_.c_str());
    if (!shell || !name.ok) return false;
    if (!g.iface(shell, name_.c_str())) {   // the game drops its interfaces between the menus and a world
        pools_.clear();
        g.blank(shell, name.b);
        if (!g.iface(shell, name_.c_str())) return false;
    }
    g.onTop(shell, name.b);
    void* iface = g.iface(shell, name_.c_str());
    if (iface && *static_cast<unsigned*>(iface) & 4) Modal(iface, true);
    hots_.clear();
    events_.clear();
    raw_.clear();
    over_ = held_ = {};
    downs_ = 0;
    return up_ = dirty_ = true;
}

void Screen::Close() {
    if (!up_) return;
    up_ = false;
    void* shell = g.shell();
    if (!shell || !g.iface(shell, name_.c_str())) { pools_.clear(); return; }
    for (auto& pool : pools_)   // a borrowed picture belongs to the window it came from: this one gets its own back before the game may free it
        for (Part& p : pool.second.parts)
            if (p.own) { *reinterpret_cast<unsigned*>(static_cast<BYTE*>(p.w) + kTextureOff) = p.own; p.own = 0; p.text.clear(); }
    EngineText name(name_.c_str());
    Modal(g.iface(shell, name_.c_str()), false);
    if (name.ok) g.hide(shell, name.b);
}

void Screen::Begin(int width, int height) {
    void* shell = g.shell();
    width_ = width;
    height_ = height;
    left_ = (g.width(shell) - width) / 2;
    top_ = (g.height(shell) - height) / 2;
    order_ = 0;
    hots_.clear();
    for (auto& pool : pools_) pool.second.used = 0;
}

Screen::Part* Screen::Take(const std::string& kind, const char* from, void (*made)(void*, const std::string&)) {
    Pool& pool = pools_[kind];
    if (pool.used == pool.parts.size()) {
        Part p;
        p.name = "dsr_" + std::to_string(++made_);
        p.w = g.create(g.shell(), name_.c_str(), from, p.name.c_str());
        if (!p.w) {
            if (!pool.failed) ds2::log().Write("FAIL game screen %s: no window from %s", name_.c_str(), from);
            pool.failed = true;
            return nullptr;
        }
        if (made) made(p.w, kind);
        g.visible(p.w, false);
        pool.parts.push_back(std::move(p));
    }
    return &pool.parts[pool.used++];
}

void Screen::Put(Part& p, Box at, float alpha) {
    at.l += left_;
    at.t += top_;
    if (std::memcmp(&at, &p.at, sizeof(at))) { g.rect(p.w, at.l, at.l + at.w, at.t, at.t + at.h, false); p.at = at; }
    if (alpha != p.alpha) { g.alpha(p.w, alpha); p.alpha = alpha; }
    if (p.order != ++order_) {
        EngineText iface(name_.c_str()), window(p.name.c_str());
        if (iface.ok && window.ok) g.order(g.shell(), iface.b, window.b, order_);
        p.order = order_;
    }
    if (!p.shown) { g.visible(p.w, true); p.shown = true; }
}

void Screen::Frame(const char* look, Box at, float alpha) {
    if (Part* p = Take(look, kFramePart, MakeFrame)) Put(*p, at, alpha);
}

void Screen::Fill(unsigned colour, Box at) {
    char name[16];
    std::snprintf(name, sizeof(name), "0x%08X", colour);
    if (at.w > 0 && at.h > 0)
        if (Part* p = Take(name, kPicturePart, MakeFill)) Put(*p, at, (colour >> 24) / 255.0f);
}

void Screen::Picture(const std::string& texture, Box at, float alpha) {
    Part* p = Take("", kPicturePart, nullptr);
    if (!p) return;
    if (p->own) { *reinterpret_cast<unsigned*>(static_cast<BYTE*>(p->w) + kTextureOff) = p->own; p->own = 0; }
    if (p->text != texture) { g.texture(p->w, texture.c_str(), false); p->text = texture; }   // (true would give the window the place and size of the texture)
    Put(*p, at, alpha);
}

void Screen::Window(void* like, Box at) {
    Part* p = like ? Take("*", kPicturePart, nullptr) : nullptr;
    if (!p) return;
    unsigned& mine = *reinterpret_cast<unsigned*>(static_cast<BYTE*>(p->w) + kTextureOff);
    if (!p->own) p->own = mine;
    mine = *reinterpret_cast<unsigned*>(static_cast<BYTE*>(like) + kTextureOff);
    Put(*p, at, 1);
}

int Screen::Width(Font font, const std::string& text) {
    Pool& pool = pools_[kFontNames[font]];
    if (pool.parts.empty()) { Take(kFontNames[font], kTextPart, MakeText); pool.used = 0; }
    if (pool.parts.empty() || !g.fontOff) return 0;
    return FontTextWidth(*reinterpret_cast<void**>(static_cast<BYTE*>(pool.parts[0].w) + g.fontOff), text.c_str());
}

int Screen::Text(Font font, int x, int y, const std::string& text, unsigned color, Side side, int width) {
    if (text.empty()) return 0;
    std::string shown = text;
    int w = Width(font, shown);
    if (width > 0 && w > width) {
        size_t n = text.size();
        do shown = text.substr(0, --n) + "..."; while (n > 1 && (w = Width(font, shown)) > width);
    }
    Part* p = Take(kFontNames[font], kTextPart, MakeText);
    if (!p) return 0;
    if (p->text != shown) {
        EngineText t(shown.c_str());
        if (t.ok) g.text(p->w, t.b, true);
        p->text = shown;
    }
    if (p->color != color) { g.color(p->w, color); p->color = color; }
    if (p->side != side) { g.side(p->w, side); p->side = side; }
    const int room = w + 40, height = font == k12 ? 16 : font == k16 ? 20 : 28;   // the engine cuts nothing at the edge: the place only says where the text starts
    Put(*p, {side == kLeft ? x : side == kRight ? x - room : x - room / 2, y, room, height}, 1);
    return w;
}

int Screen::Paragraph(Font font, Box at, const std::string& text, unsigned color, Side side) {
    const int step = font == k12 ? 15 : font == k16 ? 20 : 28, x = side == kLeft ? at.l : side == kRight ? at.l + at.w : at.l + at.w / 2;
    std::string line;
    int lines = 0;
    const auto flush = [&] {
        if (!line.empty() && (lines + 1) * step <= at.h) Text(font, x, at.t + lines * step, line, color, side, at.w);
        ++lines;
        line.clear();
    };
    for (size_t i = 0; i < text.size();) {
        size_t end = text.find_first_of(" \n", i);
        if (end == std::string::npos) end = text.size();
        const std::string word = text.substr(i, end - i);
        if (!line.empty() && Width(font, line + " " + word) > at.w) flush();
        line += (line.empty() ? "" : " ") + word;
        if (end < text.size() && text[end] == '\n') flush();
        i = end + 1;
    }
    if (!line.empty()) flush();
    return lines;
}

void Screen::End() {
    for (auto& pool : pools_)
        for (size_t i = pool.second.used; i < pool.second.parts.size(); ++i) {
            Part& p = pool.second.parts[i];
            if (p.shown) { g.visible(p.w, false); p.shown = false; }
        }
}

void Screen::Hot(int id, int arg, Box at, bool enabled, const char* sound) { hots_.push_back({id, arg, at, enabled, sound}); }

void Screen::Button(int id, int arg, Box at, const std::string& text, bool enabled, bool on) {
    const bool over = enabled && Over(id, arg), down = enabled && (on || (over && Held(id, arg)));
    Frame(!enabled ? "ui_c_button_dialog-dis" : down ? "ui_c_button_dialog-down" : over ? "ui_c_button_dialog-over" : "ui_c_button_dialog-enabled", at);
    Text(k12, at.l + at.w / 2, at.t + (at.h - 16) / 2 + (down ? 1 : 0), text, !enabled ? kDim : over || on ? kBright : kGold, kCentre, at.w - 12);
    Hot(id, arg, at, enabled);
}

const Screen::Place* Screen::Under(int x, int y) const {
    for (auto it = hots_.rbegin(); it != hots_.rend(); ++it)
        if (x >= it->at.l && x < it->at.l + it->at.w && y >= it->at.t && y < it->at.t + it->at.h) return &*it;
    return nullptr;
}

// Once per frame. A press is looked at one frame after its message: the game brings its own pointer up to date only when it draws, so a press that comes
// right behind a movement would count for the place before it.
void Screen::Tick() {
    if (!up_) return;
    void* shell = g.shell();
    if (!shell || !g.iface(shell, name_.c_str())) { up_ = false; pools_.clear(); return; }
    const int x = g.mouseX(shell) - left_, y = g.mouseY(shell) - top_;
    if (held_.id && (x != mouseX_ || y != mouseY_)) events_.push_back({Event::kDrag, held_.id, held_.arg, 0});
    mouseX_ = x;
    mouseY_ = y;
    const Place* at = Under(x, y);
    const Place now = at && at->enabled ? *at : Place{};
    if (now.id != over_.id || now.arg != over_.arg) { over_ = now; dirty_ = true; }
    size_t ready = 0;
    while (ready < raw_.size() && raw_[ready].seen) ++ready;
    for (size_t i = 0; i < ready; ++i) Take(raw_[i]);
    raw_.erase(raw_.begin(), raw_.begin() + ready);
    for (Raw& r : raw_) r.seen = true;
}

void Screen::Take(const Raw& r) {
    switch (r.m) {
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
            const Place* at = Under(mouseX_, mouseY_);
            if (!at) { events_.push_back({Event::kAway}); break; }
            if (!at->enabled) break;
            held_ = *at;
            dirty_ = true;
            if (at->sound) Sound(at->sound);
            events_.push_back({r.m == WM_LBUTTONDOWN ? Event::kPress : Event::kDouble, at->id, at->arg, 0});
            break;
        }
        case WM_LBUTTONUP: if (held_.id) { held_ = {}; dirty_ = true; } break;
        case WM_MOUSEWHEEL: events_.push_back({Event::kWheel, over_.id, over_.arg, r.value}); break;
        case WM_KEYDOWN: events_.push_back({Event::kKey, 0, 0, r.value}); break;
        case WM_CHAR: events_.push_back({Event::kChar, 0, 0, r.value}); break;
        default: break;
    }
}

bool Screen::Next(Event& e) {
    if (events_.empty()) return false;
    e = events_.front();
    events_.erase(events_.begin());
    return true;
}

bool Screen::Message(UINT m, WPARAM w, LPARAM) {
    if (!up_) return false;
    unsigned bit = 0;
    switch (m) {
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: downs_ |= 1; raw_.push_back({m, 0}); return true;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: downs_ |= 2; return true;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: downs_ |= 4; return true;
        case WM_LBUTTONUP: bit = 1; raw_.push_back({m, 0}); break;
        case WM_RBUTTONUP: bit = 2; break;
        case WM_MBUTTONUP: bit = 4; break;
        case WM_MOUSEWHEEL: raw_.push_back({m, GET_WHEEL_DELTA_WPARAM(w)}); return true;
        case WM_KEYDOWN: raw_.push_back({m, static_cast<int>(w)}); return true;
        case WM_CHAR: raw_.push_back({m, static_cast<int>(w & 0xFF)}); return true;
        default: return false;
    }
    const bool taken = (downs_ & bit) != 0;   // the release of a button that went down before the screen came up belongs to the game
    downs_ &= ~bit;
    return taken;
}

std::string Screen::Places() const {
    std::string s;
    for (const Place& p : hots_)
        s += std::to_string(p.id) + ":" + std::to_string(p.arg) + "@" + std::to_string(left_ + p.at.l + p.at.w / 2) + "," + std::to_string(top_ + p.at.t + p.at.h / 2) + (p.enabled ? " " : "- ");
    return s;
}

}  // namespace options::gui
