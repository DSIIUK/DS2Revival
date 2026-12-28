#include "language.h"
#include <cstring>

namespace options {

namespace {

// ---- language ------------------------------------------------------------------------------------------------------------------
// The page's texts are English in the source. The game's own language is read from what the game shows: the stock Game page's on/off
// buttons hold the language pack's "On" / "Off" words. Polish ("Wl." / "Wyl." with the Polish l-stroke) selects the Polish table; anything
// else (English, Russian, Czech ... no table yet) keeps English, which every font of the game can draw (plain ASCII). Strings are the
// game's single-byte text: Polish letters are written as Windows-1250 bytes, the code page of a Polish language pack (the pack's own
// strings are bytes of that page).
Lang g_lang = Lang::En;
struct Tr { const char* en; const char* pl; };
const Tr kTr[] = {
    {"Frame Cap", "Limit klatek"},
    {"HUD Scale", "Skala interfejsu"},
    {"Ambient Occlusion", "Okluzja otoczenia"},
    {"Fog Distance", "Zasi\xEA" "g mg\xB3y"},
    {"Keep View", "Zachowaj widok"},
    {"Stash Pages", "Strony schowka"},   // the pack's own words: "Storage Vault" = "Schowek", "Page" = "Strona", Inventory = "Ekwipunek"
    {"Inventory Pages", "Strony ekwipunku"},
    {"Monitor", "Monitor"},
    {"None", "Brak"},
    {"Auto", "Auto"},
    {"Game", "Gra"},
    {"On", "W\xB3."},
    {"Off", "Wy\xB3."},
    {"1 (off)", "1 (wy\xB3.)"},
    {"Category", "Kategoria"},
    {"All categories", "Wszystkie kategorie"},
    {"Matches", "Wyniki"},
    {"Search settings", "Szukaj ustawie\xF1"},
    {"Nothing found. Try fewer or shorter words.", "Nic nie znaleziono. Spr\xF3" "buj mniej lub kr\xF3tszych s\xB3\xF3w."},
    {"Page", "Strona"},
    {"Settings", "Ustawienia"},
    {"No effect now: ", "Bez efektu teraz: "},
    {"Applies at once.", "Dzia\xB3" "a od razu."},
    {"Saved. Restart the game to apply it.", "Zapisano. Uruchom gr\xEA ponownie."},
    {"Applies at the next game start.", "Dzia\xB3" "a po ponownym uruchomieniu gry."},
    {"More", "Wi\xEA" "cej"},
    {"Open log", "Dziennik"},
    {"Open game folder", "Folder gry"},
    {"Restore defaults", "Przywr\xF3\xE6 domy\x9Clne"},
    {"Restore", "Przywr\xF3\xE6"},
    {"Cancel", "Anuluj"},
    {"Default", "Domy\x9Clne"},
    {"Default: ", "Domy\x9Clnie: "},
    {"Now: ", "Teraz: "},
    {" (unsaved)", " (niezapisane)"},
    {"Put every setting of this category back to its default? It is saved at once; the Cancel button of this window does not undo it.", "Przywr\xF3\xE6 domy\x9Clne warto\x9C" "ci wszystkich ustawie\xF1 tej kategorii? Zapis nast\xEApuje od razu; przycisk Anuluj tego okna go nie cofnie."},
    {"Window", "Okno"},
    {"Menus", "Menu"},
    {"Interface", "Interfejs"},
    {"Image quality", "Jako\x9C\xE6 obrazu"},
    {"Camera", "Kamera"},
    {"Photo mode", "Tryb zdj\xEA\xE6"},
    {"Performance", "Wydajno\x9C\xE6"},
    {"Saves and items", "Zapisy gry"},
    {"Game fixes", "Poprawki gry"},
    {"Translations", "T\xB3umaczenia"},
    {"Multiplayer", "Gra wieloosobowa"},
    {"Network", "Sie\xE6"},
    {"Broken World", "Broken World"},
    {"Mods", "Mody"},
    {"Log", "Dziennik"},
    {"Plugins", "Wtyczki"},
    {"Window mode", "Tryb okna"},
    {"Frame rate limit", "Limit klatek"},
    {"3D resolution", "Rozdzielczo\x9C\xE6 3D"},
    {"Interface size", "Rozmiar interfejsu"},
    {"Anti-aliasing", "Antyaliasing"},
    {"Contact shadows", "Cienie kontaktowe"},
    {"Sharpening", "Ostro\x9C\xE6"},
    {"Field of view", "Pole widzenia"},
    {"Zoom out further", "Dalsze oddalenie"},
    {"Push the fog back", "Zasi\xEAg mg\xB3y"},
    {"Load the world further out", "\xA3" "aduj \x9Cwiat dalej"},
    {"Keep view after a load", "Zachowaj widok po wczytaniu"},
    {"Storage Vault pages", "Strony schowka"},
    {"Hero inventory pages", "Strony ekwipunku"},
    {"Fewer graphics crashes", "Mniej awarii grafiki"},
    {"Load mods", "\xA3" "aduj mody"},
    {"Multiplayer menu button", "Przycisk gry wieloosobowej"},
    {"Start Broken World", "Uruchom Broken World"},
    {"Texture sharpness at a slant", "Ostro\x9C\xE6 tekstur pod k\xB9tem"},
    {"Photo mode zoom limit", "Limit zbli\xBF" "enia trybu zdj\xEA\xE6"},
    {"Menu enlargement", "Powi\xEAkszenie menu"},
    {"Survive alt-tab and overlays", "Odporno\x9C\xE6 na alt-tab"},
    {"Presets", "Zestawy"},
    {"Use", "U\xBFyj"},
    {"In use", "W u\xBFyciu"},
    {"Load", "Wczytaj"},
    {"Save", "Zapisz"},
    {"Saved", "Zapisano"},
    {"Saved.", "Zapisano."},
    {"Empty", "Pusty"},
    {"Replace?", "Zast\xB9pi\xE6?"},
    {"Nothing is saved here yet.", "Nic tu jeszcze nie zapisano."},
    {"Press again to replace the saved preset.", "Naci\x9Cnij ponownie, aby zast\xB9pi\xE6."},
    {"Undo", "Cofnij"},
    {"Use it anyway?", "U\xBFy\xE6 mimo to?"},
    {"Press again to use it.", "Naci\x9Cnij ponownie, aby u\xBFy\xE6."},
    {"Undone: your own settings are back.", "Cofni\xEAto: wr\xF3" "ci\xB3y Twoje ustawienia."},
    {"Applied. OK keeps it, Cancel puts it back.", "Zastosowano. OK zachowuje, Anuluj cofa."},
    {"Applied, %d of %d after a restart. OK keeps it.", "Zastosowano, po restarcie: %d z %d."},
    {"Applies when you press OK.", "Dzia\xB3" "a po naci\x9Cni\xEA" "ciu OK."},
    {"OK saves it. It applies at the next game start.", "OK zapisuje. Dzia\xB3" "a po restarcie gry."},
    {"It has no effect on this PC, see the help.", "Na tym PC nie dzia\xB3" "a, patrz opis."},
    {"Only matters while the game starts.", "Dzia\xB3" "a tylko podczas uruchamiania gry."},
    {"Restart needed for the changes above", "Zmiany wymagaj\xB9 restartu gry"},
};

}  // namespace

void SetLanguage(Lang lang) { g_lang = lang; }
const char* T(const char* en) {
    if (g_lang == Lang::En) return en;
    for (const Tr& t : kTr)
        if (!std::strcmp(t.en, en)) return t.pl;
    return en;
}

}  // namespace options
