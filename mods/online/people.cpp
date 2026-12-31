// See people.h. Steam v2.3 addresses; the engine's classes: include/game/go_conversation.h, docs/formats/conversations-quests.md.
//
// The game keeps its conversations in the map (conversations.gas) and has no way to load one from elsewhere. It does not need to: every page of the dialogue box, the first as well
// as the one after an answer, comes out of one function, GoConversation::GetLine (0x8a9179), which fills in a ConvInfo. For our people that is done here from the words of the
// service. The rest is the game's own: the click, the walk up to the person, the box, the portrait, the choices with their keys, and the end.
//
// An answer is a name in the game's data ("reply = ..."), and the box asks for the page of that name. Ours are called online_<page>_<answer>, so the page follows from the name.
// An answer that ends the talk never asks for a page, but the game writes down every answer (GoConversation::RSSetLastReply): there the service hears of it.
#include "people.h"
#include "engine.h"
#include "ghost.h"
#include "../common/patch.h"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

namespace people {
namespace {

constexpr unsigned kEnds = 0xFF;                             // in place of a page
constexpr const char* kName = "online_person";               // of the conversation: a person can only be spoken to when one is selected. No map has it
struct Answer { std::string say; unsigned page; };
struct Page { std::string text; std::vector<Answer> answers; };
struct Who {
    std::string key, name, model, sign, map, region;        // sign: a picture that floats over the head, or nothing
    uint32_t node = 0;
    float x = 0, y = 0, z = 0, heading = 0;
    std::vector<Page> pages;
    const void* goid = nullptr;
    const void* effect = nullptr;                            // the sign, while it is there
    LONGLONG tried = 0, old = 0;
    unsigned signing = 0;                                    // the connection that spoke of them last
};
std::map<uint32_t, Who> g_people;
std::map<uint32_t, Who> g_next;             // who comes in their place as soon as the open talk is over
bool g_ready;

void(__thiscall* g_line)(void* conversation, void* info, const char* page);
void(__thiscall* g_reply)(void* conversation, const char* const* reply);
void*(__thiscall* g_conversation)(void* go);
void*(__thiscall* g_common)(void* go);
void*(__thiscall* g_go)(const void* goid);
bool(__thiscall* g_inSight)(const void* go);
void*(__cdecl* g_effects)();
void*(__cdecl* g_box)();
bool(__thiscall* g_boxOpen)(void* box);
const void*(__thiscall* g_makeEffect)(void* effects, const void* name, const void* owner, bool, bool);
bool(__thiscall* g_bindEffect)(void* effects, const void* id, const void* property, const void* value);
bool(__thiscall* g_endEffect)(void* effects, const void* id);

void* GoOf(const void* goid) { return goid ? g_go(goid) : nullptr; }
std::pair<const uint32_t, Who>* Owner(void* conversation) {
    for (auto& kv : g_people) {
        void* go = GoOf(kv.second.goid);
        if (go && g_conversation(go) == conversation) return &kv;
    }
    return nullptr;
}
bool Label(const char* s, unsigned& page, unsigned& answer) { return s && sscanf_s(s, "online_%u_%u", &page, &answer) == 2; }

// ConvInfo has the same fields in both games. A choice got two more in Broken World: another name in front of its three switches, and a member of the party behind them.
struct Choice {
    alignas(8) BYTE b[0x20] = {};
    Choice() { eng::At<void*(__thiscall*)(void*)>(0x8a5f68)(b); }
    ~Choice() { eng::At<void(__thiscall*)(void*)>(0x4347a7)(b); }
    bool& Ends() { return *reinterpret_cast<bool*>(b + (eng::Bw() ? 0x10 : 0x0c)); }
};
struct Info {
    alignas(8) BYTE b[0x40] = {};
    Info() { eng::At<void*(__thiscall*)(void*)>(0x436841)(b); }
    ~Info() { eng::At<void(__thiscall*)(void*)>(0x436879)(b); }
    template <class T> T& Field(int off) { return *reinterpret_cast<T*>(b + off); }
};
void SetWide(void* to, const std::string& s) { eng::At<void*(__thiscall*)(void*, const void*, size_t, size_t)>(0x405067)(to, eng::WStr(s.c_str()).p(), 0, static_cast<size_t>(-1)); }
void SetNarrow(void* to, const char* s) { eng::At<void(__thiscall*)(void*, const char*)>(0x401dcb)(to, s); }

std::string HeroName() {
    void* hero = ghosts::Hero();
    void* common = hero ? g_common(hero) : nullptr;
    return common ? eng::Utf8(static_cast<BYTE*>(common) + 0x14) : std::string();
}

void Fill(void* out, const Who& w, unsigned page) {
    const Page& p = w.pages[page];
    std::string text = p.text;
    const std::string mark = "<hero_name>", hero = HeroName();
    for (size_t at = 0; (at = text.find(mark, at)) != std::string::npos; at += hero.size()) text.replace(at, mark.size(), hero);
    Info info;
    SetNarrow(info.b, kName);
    SetWide(info.b + 0x04, text);
    info.Field<float>(0x0c) = 20;                            // how fast a long text scrolls: what the game takes when the data says nothing
    for (unsigned n = 0; n < p.answers.size(); ++n) {
        char label[40];
        sprintf_s(label, "online_%u_%u", page, n);
        Choice c;
        SetWide(c.b, p.answers[n].say);
        SetNarrow(c.b + 0x08, label);
        c.Ends() = p.answers[n].page == kEnds;
        eng::At<void*(__thiscall*)(void*, const void*)>(0x8a6f13)(info.b + 0x1c, c.b);
    }
    eng::At<void*(__thiscall*)(void*, const void*)>(0x468588)(out, info.b);
}

// The name of the page is passed by value: whoever is called lets go of it.
void __fastcall Line(void* conversation, void*, void* info, const char* name) {
    const auto* who = g_people.empty() ? nullptr : Owner(conversation);
    if (!who) { g_line(conversation, info, name); return; }
    const Who& w = who->second;
    unsigned page = 0, answer = 0, next = 0;
    if (Label(name, page, answer) && page < w.pages.size() && answer < w.pages[page].answers.size() && w.pages[page].answers[answer].page < w.pages.size()) next = w.pages[page].answers[answer].page;
    Fill(info, w, next);
    ds2::log().Write("people: %s: page %u, %zu answers: %.400s", w.key.c_str(), next, w.pages[next].answers.size(), w.pages[next].text.c_str());
    eng::At<void(__thiscall*)(void*)>(0x4016c5)(&name);
}

void __fastcall Reply(void* conversation, void*, const char* const* reply) {
    unsigned page = 0, answer = 0;
    if (reply && Label(*reply, page, answer))
        if (const auto* who = Owner(conversation)) {
            world::Send(world::kPersonAnswer, world::Out().U32(who->first).U8(page).U8(answer));
            ds2::log().Write("people: %s: answer %u of page %u", who->second.key.c_str(), answer, page);
        }
    g_reply(conversation, reply);
}

// The sign over the head, as the game's own people have it (indicate_emitter.skrit): the same effect, only while its bearer is where the game draws.
void Sign(Who& w, void* go) {
    const bool want = go && !w.sign.empty() && g_inSight && g_inSight(go);
    if (want == (w.effect != nullptr) || !g_effects || !g_makeEffect || !g_bindEffect || !g_endEffect) return;
    void* const effects = g_effects();
    if (!effects) return;
    if (!want) { g_endEffect(effects, w.effect); w.effect = nullptr; return; }
    w.effect = g_makeEffect(effects, eng::Str("ffx_efct_emitter").p(), w.goid, true, false);
    if (!w.effect) { w.sign.clear(); return; }
    const std::string what = "efct_icon_indicator?target=" + std::to_string(static_cast<int>(reinterpret_cast<intptr_t>(w.goid))) + "&height=0.0&scale=1.0&indicator=" + w.sign + "&ignore_actor_height=0";
    g_bindEffect(effects, w.effect, eng::Str("EmitterEffect").p(), eng::Str(what.c_str()).p());
}

// Somebody talks to one of the people here. Whoever vanished then would leave a box whose answers do nothing any more.
bool Talking() {
    void* const box = g_box && g_boxOpen ? g_box() : nullptr;
    return box && g_boxOpen(box);
}

void Remove(Who& w) { Sign(w, nullptr); ghosts::Remove(w.goid); w.goid = nullptr; }

void Appear(Who& w) {
    w.tried = eng::Ticks();
    w.goid = ghosts::Person(w.model.c_str(), w.node, w.x, w.y, w.z, w.heading);
    void* go = GoOf(w.goid);
    if (!go) { w.goid = nullptr; return; }
    void* conversation = g_conversation(go);
    if (void* c = g_common(go)) eng::At<void(__thiscall*)(void*, const void*)>(0x40a42d)(c, eng::Str(w.name.c_str()).p());      // SSetScreenName
    if (conversation) eng::At<void(__thiscall*)(void*, const char*)>(0x8a61c0)(conversation, kName);                              // SelectConversation
    ds2::log().Write("people: %s is here as %s goid %p%s", w.key.c_str(), w.model.c_str(), w.goid, conversation ? "" : ", a figure that cannot talk");
}

// n is what the service says now. While a talk is open, only the words change; another place or another figure waits until it is over.
void Take(uint32_t id, Who& n) {
    Who& w = g_people[id];
    const bool same = w.goid && w.model == n.model && w.sign == n.sign && w.name == n.name && w.region == n.region && w.node == n.node && w.x == n.x && w.y == n.y && w.z == n.z && w.heading == n.heading;
    g_next.erase(id);
    if (same) { n.goid = w.goid; n.effect = w.effect; }                               // only other words: whoever stands there stays
    else if (w.goid && Talking()) { w.signing = n.signing; g_next[id] = n; return; }
    else if (w.goid) Remove(w);
    if (!same) ds2::log().Write("people: %s (%s) in %s, %zu pages", n.key.c_str(), n.name.c_str(), n.region.c_str(), n.pages.size());
    w = n;
}

}  // namespace

bool Install() {
    g_conversation = eng::Export<decltype(g_conversation)>("?GetConversation@Go@@QAEPAVGoConversation@@XZ");
    g_common = eng::Export<decltype(g_common)>("?GetCommon@Go@@QAEPAVGoCommon@@XZ");
    g_go = eng::Export<decltype(g_go)>("?GetGo@Goid_@@ABEPAVGo@@XZ");
    g_inSight = eng::Export<decltype(g_inSight)>("?IsVisibleInScreenWorldFrustum@Go@@QBE_NXZ");
    g_box = eng::Export<decltype(g_box)>("?FUBI_GetClassSingleton@UIDialogueHandler@@CAPAV1@XZ");
    g_boxOpen = eng::Export<decltype(g_boxOpen)>("?IsConversationActive@UIDialogueHandler@@QAE_NXZ");
    g_effects = eng::Export<decltype(g_effects)>("?FUBI_GetClassSingleton@WorldEffectsMgr@@CAPAV1@XZ");
    g_makeEffect = eng::Export<decltype(g_makeEffect)>("?CreateFlickFX@WorldEffectsMgr@@QAEPBUFFXID_@@ABV?$gpbstring@D@@PBUGoid_@@_N2@Z");
    g_bindEffect = eng::Export<decltype(g_bindEffect)>("?BindFlickFXProperty@WorldEffectsMgr@@QAE_NPBUFFXID_@@ABV?$gpbstring@D@@1@Z");
    g_endEffect = eng::Export<decltype(g_endEffect)>("?DestroyFlickFX@WorldEffectsMgr@@QAE_NPBUFFXID_@@@Z");
    const BYTE line[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x3C}, reply[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C};
    g_line = reinterpret_cast<decltype(g_line)>(eng::Hook(0x8a9179, line, sizeof(line), reinterpret_cast<void*>(Line), "mmo: the words of our people"));
    g_reply = reinterpret_cast<decltype(g_reply)>(eng::Hook(0x8a6c05, reply, sizeof(reply), reinterpret_cast<void*>(Reply), "mmo: the answers to our people"));
    g_ready = g_conversation && g_common && g_go && g_line && g_reply;
    if (!g_ready) ds2::log().Write("people: the conversations of the game are not the expected ones - off");
    return g_ready;
}

void Person(world::In& in) {
    const uint32_t id = in.U32();
    const unsigned here = in.U8();
    if (!g_ready || in.bad) return;
    if (!here) {
        const auto it = g_people.find(id);
        if (it != g_people.end()) it->second.signing = 0;                             // Tick lets them go, like somebody whom the service did not name again
        g_next.erase(id);
        return;
    }
    Who n;
    n.key = in.S8(); n.name = in.S16(); n.model = in.S8(); n.sign = in.S8(); n.map = in.S8(); n.region = in.S8();
    n.node = in.U32();
    n.x = in.F32(); n.y = in.F32(); n.z = in.F32(); n.heading = in.F32();
    n.pages.resize(in.U8());
    for (Page& p : n.pages) {
        p.text = in.S16();
        p.answers.resize(in.U8());
        for (Answer& a : p.answers) { a.say = in.S16(); a.page = in.U8(); }
        if (in.bad) break;
    }
    for (const char c : n.sign) if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') { n.sign.clear(); break; }
    if (in.bad || n.pages.empty() || !std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z) || !std::isfinite(n.heading)) { ds2::log().Write("people: a message that cannot be read"); return; }
    n.signing = world::Signings();
    Take(id, n);
}

void Tick(const std::string& region) {
    const bool talking = Talking();
    if (!talking && !g_next.empty()) {
        std::map<uint32_t, Who> next;
        next.swap(g_next);
        for (auto& kv : next) Take(kv.first, kv.second);
    }
    for (auto it = g_people.begin(); it != g_people.end();) {
        Who& w = it->second;
        if (w.signing == world::Signings()) w.old = 0;
        else if (!w.old) w.old = eng::Ticks();
        if (w.region != region || (w.old && eng::SecondsSince(w.old) > 5 && !talking)) {          // the service names them again when the player comes back, and after a new sign-in
            if (w.goid) Remove(w);
            it = g_people.erase(it);
            continue;
        }
        void* go = GoOf(w.goid);
        if (go) Sign(w, go);
        else {
            Sign(w, nullptr);
            w.goid = nullptr;
            if (!w.tried || eng::SecondsSince(w.tried) > 1) Appear(w);                // the ground is not loaded yet: later again
        }
        ++it;
    }
}

void Leave() {
    for (auto& kv : g_people) if (kv.second.goid && eng::WorldState() == eng::kWsSpIngame) { Remove(kv.second); kv.second.tried = eng::Ticks(); }
}

void Stop() {
    Leave();
    g_people.clear();
    g_next.clear();
}

}  // namespace people
