/* pshome_taal.cpp -- the menus in English. They are written in Dutch; every text passes through tr() on its way to the
 * screen. A line of keys ("x kiezen|o terug") is looked up piece by piece; a line with numbers in it is put together
 * from the PARTS. PSHOME_TAAL_LOG=1 names what has no English yet. */
#include "pshome_input.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif
static const char* const T[][2] = {
#include "pshome_taal.inc"
};
static const char* const PARTS[][2] = {
    { " menu van Home", " Home menu" }, { " beelden per seconde, getoond ", " frames per second, shown " }, { " beelden per seconde", " frames per second" }, { " naar ", " to " }, { "Snelheid ", "Speed " }, { "Grootte ", "Size " }, { ", gedraaid ", ", turned " },
    { " driehoeken", " triangles" }, { " delen, ", " parts, " }, { " van ", " of " }, { " bij ", " by " }, { " punten", " pixels" }, { "Textuur ", "Texture " }, { " m ver", " m away" }, { " geluiden", " sounds" }, { "Pakket ", "Pack " }, { "Toets ", "Key " },
    { "Voorwerp ", "Object " }, { "Kopie ", "Copy " }, { "Linkermuisknop", "Left mouse button" }, { "Rechtermuisknop", "Right mouse button" }, { "Middelste muisknop", "Middle mouse button" }, { "Muisknop ", "Mouse button " }, { "Muiswiel omhoog", "Mouse wheel up" }, { "Muiswiel omlaag", "Mouse wheel down" }, { "Spatie", "Space" },
    { "Pijl omhoog", "Up arrow" }, { "Pijl omlaag", "Down arrow" }, { "Pijl links", "Left arrow" }, { "Pijl rechts", "Right arrow" }, { " lopen", " walk" }, { " vliegen", " fly" }, { " stoppen", " stop" }, { " instellingen", " settings" }, { " mod menu", " mod menu" } };
bool cfg_english()
{
    if (g_cfg.lang) return g_cfg.lang == 2;
#ifdef _WIN32
    static const bool nl = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_DUTCH; return !nl;
#else
    const char* e = getenv("LANG"); return !(e && !strncmp(e, "nl", 2));
#endif
}
static const std::string* look(const std::string& s)
{
    static const std::unordered_map<std::string, std::string> m = [] { std::unordered_map<std::string, std::string> r; for (auto& t : T) r[t[0]] = t[1]; return r; }(); auto i = m.find(s); return i == m.end() ? nullptr : &i->second;
}
static std::string piece(const std::string& s)
{
    if (const std::string* p = look(s)) return *p;
    std::string r = s; bool hit = false; for (auto& p : PARTS) for (size_t a = 0; (a = r.find(p[0], a)) != std::string::npos; a += strlen(p[1])) { r.replace(a, strlen(p[0]), p[1]); hit = true; }
    static const bool log = getenv("PSHOME_TAAL_LOG") != nullptr; if (log && !hit) { static std::unordered_map<std::string, int> was; if (!was[s]++) { int n = 0; for (char c : s) n += isalpha((unsigned char)c) != 0; if (n > 1) fprintf(stderr, "[taal] geen Engels: %s\n", s.c_str()); } }
    return r;
}
std::string tr(const std::string& s)
{
    if (s.empty() || !cfg_english()) return s; if (const std::string* p = look(s)) return *p;
    std::string r; size_t a = 0; for (;;) { const size_t b = s.find('|', a); r += piece(s.substr(a, b == std::string::npos ? b : b - a)); if (b == std::string::npos) return r; r += '|'; a = b + 1; }
}
