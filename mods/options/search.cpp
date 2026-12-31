#include "search.h"
#include "language.h"
#include "rows.h"
#include <algorithm>
#include <cstring>

namespace options {
namespace {

// A letter without its accent, in the game's single-byte text (the Windows-1250 bytes of the Polish table and what the code pages share).
char Plain(unsigned char c) {
    static const struct { const char* from; char to; } map[] = {
        {"\xA5\xB9\xC1\xC4\xE1\xE4", 'a'}, {"\xC6\xC7\xE6\xE7", 'c'}, {"\xC8\xC9\xCA\xCB\xE8\xE9\xEA\xEB", 'e'}, {"\xCD\xCE\xED\xEE", 'i'},
        {"\xA3\xB3", 'l'}, {"\xD1\xF1", 'n'}, {"\xD3\xD4\xD6\xF3\xF4\xF6", 'o'}, {"\x8C\x9C", 's'}, {"\xDA\xDC\xFA\xFC", 'u'}, {"\x8F\x9F\xAF\xBF", 'z'}};
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return static_cast<char>(c);
    if (c)
        for (const auto& m : map)
            if (std::strchr(m.from, static_cast<char>(c))) return m.to;
    return ' ';
}
std::vector<std::string> Words(const std::string& text) {
    std::vector<std::string> out;
    std::string w;
    for (const char c : text) {
        const char p = Plain(static_cast<unsigned char>(c));
        if (p != ' ') w += p;
        else if (!w.empty()) { out.push_back(w); w.clear(); }
    }
    if (!w.empty()) out.push_back(w);
    return out;
}
// Adds a text to a searched field: its words with one space before each; a hyphenated word also as one ("anti aliasing antialiasing").
void Add(std::string& field, const std::string& text) {
    field += ' ';   // (two spaces between texts: a phrase does not run from one into the next)
    for (const std::string& w : Words(text)) field += ' ' + w;
    for (size_t i = 0; i < text.size();) {
        const size_t end = std::min(text.find(' ', i), text.size());
        const std::vector<std::string> parts = Words(text.substr(i, end - i));
        if (parts.size() > 1 && text.substr(i, end - i).find('-') != std::string::npos) {
            field += ' ';
            for (const std::string& p : parts) field += p;
        }
        i = end + 1;
    }
}
// "SSAORadius" -> "SSAO Radius", "AutoEngage" -> "Auto Engage".
std::string SplitKey(const std::string& key) {
    auto upper = [](char c) { return c >= 'A' && c <= 'Z'; };
    auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    std::string out;
    for (size_t i = 0; i < key.size(); ++i) {
        if (i && upper(key[i]) && (lower(key[i - 1]) || (upper(key[i - 1]) && i + 1 < key.size() && lower(key[i + 1])))) out += ' ';
        out += key[i];
    }
    return out;
}

// What players call a thing that the page calls something else. A typed word on the left also finds the words on the right.
const struct { const char* typed; const char* also; } kAlso[] = {
    {"fps", "frame rate"}, {"framerate", "frame rate"}, {"vsync", "frame rate"},
    {"aa", "anti aliasing"}, {"msaa", "anti aliasing"},
    {"ao", "ambient occlusion"}, {"ao", "contact shadow"},
    {"shadows", "shadow"},
    {"widescreen", "wide"}, {"widescreen", "resolution"},
    {"ui", "interface"}, {"hud", "interface"},
    {"cursor", "pointer"},
};

// 0 = at the beginning of a word, 1 = inside one, -1 = not there. Inside counts from three letters: two are found in almost any text.
int Found(const std::string& field, const std::string& word) {
    if (field.find(' ' + word) != std::string::npos) return 0;
    return word.size() >= 3 && field.find(word) != std::string::npos ? 1 : -1;
}

}  // namespace

std::vector<int> SearchRows(const std::string& query) {
    const std::vector<std::string> words = Words(query);
    if (words.empty()) return {};
    struct Hit { int worst, sum, row; };
    std::vector<Hit> hits;
    for (int cat = 0; cat < gen::kCategoryCount; ++cat) {
        for (const int row : CatRows(cat)) {
            const gen::Row& g = *g_rows[row].g;
            if (IsBetaCat(cat) && g.beta) continue;   // it is found in its own category
            std::string field[3];   // label; key and category; help
            Add(field[0], g.label);
            Add(field[1], g.key);
            Add(field[1], SplitKey(g.key));
            Add(field[1], gen::kCategories[cat]);
            if (g.beta) Add(field[1], "beta feature");
            Add(field[2], g.help);
            if (std::strcmp(T(g.label), g.label)) Add(field[0], T(g.label));
            if (std::strcmp(T(gen::kCategories[cat]), gen::kCategories[cat])) Add(field[1], T(gen::kCategories[cat]));
            Hit h{0, 0, row};
            bool all = true;
            for (const std::string& w : words) {
                std::vector<std::string> forms{w};
                for (const auto& a : kAlso)
                    if (w == a.typed) forms.push_back(a.also);
                int best = 6;
                for (int f = 0; f < 3 && best == 6; ++f)
                    for (const std::string& form : forms) {
                        const int at = Found(field[f], form);
                        if (at >= 0) best = std::min(best, f * 2 + at);
                    }
                if (best == 6) { all = false; break; }
                h.worst = std::max(h.worst, best);
                h.sum += best;
            }
            if (all) hits.push_back(h);
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.worst != b.worst ? a.worst < b.worst : a.sum < b.sum; });
    std::vector<int> rows;
    for (const Hit& h : hits) rows.push_back(h.row);
    return rows;
}

}  // namespace options
