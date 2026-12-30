// Screens made of the game's own parts. The engine keeps the windows (frames, pictures, texts); this draws a screen anew from the top whenever something
// has changed: Begin, then every part in the order it lies on the screen, then End. A part takes a window that is free from the pool of its kind, and only
// what differs from the last time is passed on to the engine. The mouse and the keys are read from the messages of the game's window, before the game sees
// them (Message), so nothing under the screen reacts while it is up.
// All places are in the units of the interface, counted from the left top corner of the screen's own area (Begin centres it).
#pragma once
#include <windows.h>
#include <map>
#include <string>
#include <vector>

namespace options::gui {

enum Font { k12, k16, k22, kFonts };
enum Side { kLeft, kRight, kCentre };
constexpr unsigned kGold = 0xFFE0C484, kDim = 0xFF96846A, kBright = 0xFFFFF5DC, kNew = 0xFF78E678, kBad = 0xFFFF6A50;

struct Box { int l, t, w, h; };

class Screen {
public:
    explicit Screen(const char* name) : name_(name) {}
    // False = the engine's functions were not found (the log says which), or there is no interface now.
    bool Open();
    void Close();
    bool Up() const { return up_; }

    void Begin(int width, int height);
    void Frame(const char* look, Box at, float alpha = 1);                              // a frame of ui/config/grid_images
    void Fill(unsigned colour, Box at);
    void Picture(const std::string& texture, Box at, float alpha = 1);
    void Window(void* like, Box at);                                                    // the picture another window shows now (a portrait)
    // Too long for its width: ends with "...". Returns the width.
    int Text(Font font, int x, int y, const std::string& text, unsigned color = kGold, Side side = kLeft, int width = 0);
    int Paragraph(Font font, Box at, const std::string& text, unsigned color = kGold, Side side = kLeft);   // cut into lines at the spaces; returns their number
    int Width(Font font, const std::string& text);
    void End();

    // What can be pressed. `id` names it, `arg` says which one of several. A later one lies over an earlier one; Shield takes everything under it away.
    void Hot(int id, int arg, Box at, bool enabled = true, const char* sound = "s_ui_fe_bttn_tiny_down");
    void Shield() { hots_.clear(); }
    bool Over(int id, int arg = 0) const { return over_.id == id && over_.arg == arg; }
    bool Held(int id, int arg = 0) const { return held_.id == id && held_.arg == arg; }
    void Button(int id, int arg, Box at, const std::string& text, bool enabled = true, bool on = false);

    struct Event { enum Kind { kNone, kPress, kDouble, kWheel, kKey, kChar, kDrag, kAway } kind = kNone; int id = 0, arg = 0, value = 0; };   // kAway: pressed beside everything
    bool Message(UINT m, WPARAM w, LPARAM l);   // true = taken, the game must not see it
    // Once per frame: follows the mouse. Next: the next event, if there is one; Dirty: the screen has to be drawn again.
    void Tick();
    bool Next(Event& e);
    bool Dirty() { const bool d = dirty_; dirty_ = false; return d; }
    void Redraw() { dirty_ = true; }
    int MouseX() const { return mouseX_; }
    int MouseY() const { return mouseY_; }
    std::string Places() const;                 // for tests: what can be pressed and where, in the interface's units

private:
    struct Part { void* w = nullptr; std::string name, text; Box at{}; unsigned color = 0; int side = -1, order = -1; float alpha = -1; bool shown = false; unsigned own = 0; };
    struct Pool { std::vector<Part> parts; size_t used = 0; bool failed = false; };
    struct Place { int id = 0, arg = 0; Box at{}; bool enabled = false; const char* sound = nullptr; };
    struct Raw { UINT m; int value; bool seen = false; };
    void Take(const Raw& r);
    Part* Take(const std::string& kind, const char* from, void (*made)(void* window, const std::string& kind));
    void Put(Part& p, Box at, float alpha);
    const Place* Under(int x, int y) const;
    std::string name_;
    std::map<std::string, Pool> pools_;
    std::vector<Place> hots_;
    std::vector<Event> events_;
    std::vector<Raw> raw_;
    Place over_, held_;
    int width_ = 0, height_ = 0, left_ = 0, top_ = 0, order_ = 0, made_ = 0, mouseX_ = 0, mouseY_ = 0;
    unsigned downs_ = 0;                        // buttons whose press was taken: their release is taken too
    bool up_ = false, dirty_ = false;
};

void Sound(const char* name);

}  // namespace options::gui
