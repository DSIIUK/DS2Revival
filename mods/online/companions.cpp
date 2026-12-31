// See companions.h.
//
// The map has a companion who can be hired as a person of its own (a "scid"). Whoever hires one in single player takes that very person along: the engine retires the
// scid (GoParty::RSAddMemberNow, 0x85c0f1), the story's world remembers it, and nobody stands there at the next visit. A character that comes from the GameSpy Vault
// begins the story's world anew: the companions come out of the party file, the world does not know that they are hired, and they stand in the town as well.
// Here the one in the world goes the way the hired one would have gone: deleted, retired, and the sign over the head put out. It is saved with the world.
//
// Only people whose one purpose is to be hired. Three have a part in the story, and the game takes their absence for "hired, so the story went on"
// (enter_world_fix_quests.flick): Taar, Vix and Finala go when the step they stand there for is behind the hero (story.cpp has brought the world's quest book up to date by
// then). Sartan in his cage and Evangeline in the tomb stay: the way to them is a quest.
#include "companions.h"
#include "engine.h"
#include "ghost.h"
#include <cstring>

namespace companions {
namespace {

struct Person { const char* who; DWORD scid, sign; const char* step; int state; };       // template, place in the map, what floats over the head, the step of the story they wait for
constexpr Person kPeople[] = {
    {"lothar", 0x00100A3B, 0x00100636, nullptr, 0},                       // Eirulan
    {"deru", 0x001008AF, 0x0010063B, nullptr, 0},
    {"taar", 0x001001C5, 0x001008FB, "qs:a1_p_quest_for_cure", 4},
    {"vix", 0x08A00335, 0x08A0044D, "ts:find_the_survivors", 2},
    {"amren", 0x02700FE9, 0x027007DF, nullptr, 0},                        // Aman'lu
    {"finala", 0x027001C1, 0x027007E1, "qs:a2_p_sacred_isles", 4},
};

struct Coll { void **first, **last; };
struct Engine {
    void *(__cdecl* objects)(), *(__cdecl* journal)();
    const void*(__thiscall* find)(void*, DWORD scid);
    bool(__thiscall* retired)(void*, DWORD scid);
    void(__thiscall* erase)(void*, void* go);
    void*(__thiscall* go)(const void* goid);
    void*(__thiscall* parent)(void* go);
    const Coll&(__thiscall* children)(void* go);
    const char*(__thiscall* model)(void* go);
    const void*(__thiscall* goid)(void* go);
    int(__thiscall* number)(void*, const char* key);
    int(__cdecl* event)(const char*);
    void(__cdecl* send)(int event, const void* from, DWORD scid);
    bool ok;
    template <class T> void Get(T& f, const char* name) {
        f = eng::Export<T>(name);
        if (!f) { ok = false; ds2::log().Write("mmo: companions: export missing: %s", name); }
    }
    Engine() : ok(true) {
        Get(objects, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
        Get(journal, "?FUBI_GetClassSingleton@WorldJournal@@CAPAV1@XZ");
        Get(find, "?FindGoidByScid@GoDb@@QBEPBUGoid_@@PBUScid_@@@Z");
        Get(retired, "?IsScidRetired@GoDb@@QBE_NPBUScid_@@@Z");
        Get(erase, "?SMarkGoAndChildrenForDeletion@GoDb@@QAEXPAVGo@@@Z");           // retires as well; with what it carries, or its weapons and potions lie on the ground
        Get(go, "?GetGo@Goid_@@ABEPAVGo@@XZ");
        Get(parent, "?GetParent@Go@@QBEPAV1@XZ");
        Get(children, "?GetChildren@Go@@QBEABUGopColl@@XZ");
        Get(model, "?GetTemplateName@Go@@QBEPBDXZ");
        Get(goid, "?GetGoid@Go@@QBEPBUGoid_@@XZ");
        Get(number, "?GetInt@WorldJournal@@QBEHPBD@Z");
        Get(event, "?FromString@@YA?AW4eWorldEvent@@PBD@Z");
        Get(send, "?SSendWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@PBUScid_@@@Z");
    }
};

bool InParty(const Engine& e, const Coll& members, const char* who) {
    for (void** m = members.first; m != members.last; ++m) {
        const char* model = *m ? e.model(*m) : nullptr;
        if (model && !_stricmp(model, who)) return true;
    }
    return false;
}

}  // namespace

void Tick() {
    static LONGLONG last;
    if (last && eng::SecondsSince(last) < 0.5) return;                 // the regions load long before anybody sees what stands in them
    last = eng::Ticks();
    static const Engine e;
    void* const hero = e.ok ? ghosts::Hero() : nullptr;
    void* const party = hero ? e.parent(hero) : nullptr;
    void* const objects = party ? e.objects() : nullptr;
    void* const journal = objects ? e.journal() : nullptr;
    if (!journal) return;
    const Coll& members = e.children(party);
    if (!members.first || members.last <= members.first || members.last - members.first > 64) return;
    for (const Person& p : kPeople) {
        if (e.retired(objects, p.scid) || !InParty(e, members, p.who)) continue;             // retired: hired here, or gone already
        void* const there = e.go(e.find(objects, p.scid));
        if (!there || e.parent(there) == party) continue;
        const char* model = e.model(there);
        if (!model || _stricmp(model, p.who)) continue;                                      // a mod has put somebody else there
        if (p.step && e.number(journal, p.step) < p.state) continue;
        e.send(e.event("we_user_indicate_emitter_off"), e.goid(hero), p.sign);
        e.erase(objects, there);
        ds2::log().Write("mmo: %s is in the party already: the one who waits to be hired is gone", p.who);
    }
}

}  // namespace companions
