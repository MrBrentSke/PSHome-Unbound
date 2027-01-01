/* Unbound Launcher -- takes the player's own copy of PlayStation Home, has the kit build PSHome.exe from it, and starts it.
 * There is nothing of the game in here: no code, no pictures, no keys.
 *
 * Without a window, for other launchers and for tests:
 *   --prepare --game=<folder> [--rpcs3=<rpcs3.exe>] [--get-rpcs3] [--data=<folder>]   copies, opens and builds; prints "progress 0.42 text" or "error text"
 *   --play [--data=<folder>]                                                          starts the game and waits until it stops */
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
using std::min; using std::max;
#include <gdiplus.h>
#include "elf.h"
#include "rpcs3.h"
#include "sha256.h"
namespace G = Gdiplus;
typedef std::wstring W; typedef std::string A;

static bool g_nl;
static const wchar_t* T(const wchar_t* en, const wchar_t* nl) { return g_nl ? nl : en; }
static const char EBOOT_SHA[] = "4243b114c543b4a0def30e5ed427df5b5b0b21aa09292e1cf420ab64773a11b5";       /* NPIA00005, 1.87 */
static const wchar_t* const NEED[] = { L"COREDATA.SHARC", L"CORE_OBJECTS.SHARC", L"SCENE_APARTMENT.SHARC", L"SHADERS.SHARC" };
static const wchar_t SITE[] = L"https://github.com/MrBrentSke/PSHome-Unbound";

/* ---- files ---- */
static W g_dir, g_data;                     /* where the launcher is; where the game, its settings and its log go (the same, unless --data) */
static bool there(const W& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool is_dir(const W& p) { const DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static bool read_all(const W& p, A& out)
{
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0); if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER n; GetFileSizeEx(h, &n); if (n.QuadPart > 64 << 20) { CloseHandle(h); return false; }
    out.resize((size_t)n.QuadPart); DWORD k = 0; const BOOL ok = out.empty() || ReadFile(h, &out[0], (DWORD)out.size(), &k, 0); CloseHandle(h); return ok && k == out.size();
}
static bool write_all(const W& p, const A& s)      /* beside it first, then in its place: half a file must never stay behind */
{
    const W t = p + L".new"; HANDLE h = CreateFileW(t.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); if (h == INVALID_HANDLE_VALUE) return false;
    DWORD k = 0; const BOOL ok = WriteFile(h, s.data(), (DWORD)s.size(), &k, 0); CloseHandle(h);
    if (!ok || k != s.size() || !MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(t.c_str()); return false; } return true;
}
static void make_dirs(const W& p) { for (size_t i = 3; (i = p.find(L'\\', i)) != W::npos; i++) CreateDirectoryW(p.substr(0, i).c_str(), 0); CreateDirectoryW(p.c_str(), 0); }
static A trim(A s) { while (!s.empty() && strchr(" \t\r\n", s.back())) s.pop_back(); size_t i = 0; while (i < s.size() && strchr(" \t", s[i])) i++; return s.substr(i); }
static A u8(const W& w) { A s(w.size() * 3 + 1, 0); s.resize(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], (int)s.size(), 0, 0)); return s; }
static W w16(const A& s) { W w(s.size() + 1, 0); w.resize(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], (int)w.size())); return w; }
/* name=value files: one line changes, the rest stays */
static A get(const W& p, const char* name) { A s; if (!read_all(p, s)) return ""; for (size_t a = 0; a < s.size();) { size_t e = s.find('\n', a); if (e == A::npos) e = s.size(); const A r = trim(s.substr(a, e - a)); a = e + 1; const size_t q = r.find('='); if (q != A::npos && r.substr(0, q) == name) return trim(r.substr(q + 1)); } return ""; }
static bool put(const W& p, const char* name, const A& v)
{
    A s, o; if (there(p) && !read_all(p, s)) return false; bool done = false;
    for (size_t a = 0; a < s.size();) { size_t e = s.find('\n', a); if (e == A::npos) e = s.size(); const A r = trim(s.substr(a, e - a)); a = e + 1; if (r.substr(0, r.find('=')) == name && r.find('=') != A::npos) { if (!done) o += A(name) + "=" + v + "\n"; done = true; } else if (!r.empty()) o += r + "\n"; }
    if (!done) o += A(name) + "=" + v + "\n"; return write_all(p, o);
}
static W home_dir() { return g_data + L"\\data\\hdd0\\game\\NPIA00005"; }
static W settings() { return g_data + L"\\data\\instellingen.txt"; }
static W note_file() { return g_data + L"\\launcher.txt"; }
static bool good_elf(const W& p) { A s; return read_all(p, s) && sha256_hex(s.data(), s.size()) == EBOOT_SHA; }

/* Home needs its list of objects. No server has it any more: it is only in a copy that has been online before. 1 = American, 2 = European, 0 = not there */
static int catalogue(const W& usrdir) { const W g = usrdir + L"\\CACHE_HHQ\\GLOBALS\\"; return there(g + L"2571640985_DAT.HCDB") ? 1 : there(g + L"2849016813_DAT.HCDB") ? 2 : 0; }
static const wchar_t* no_catalogue() { return T(L"This copy has never been online, so a part is missing. Play Home once in RPCS3 with Home Headquarters, until you stand in a world. Then choose this folder again.", L"Deze kopie is nog nooit online geweest, dus er ontbreekt een stuk. Speel Home een keer in RPCS3 met Home Headquarters, tot je in een wereld staat. Kies daarna deze map opnieuw."); }

/* ---- what there is ---- */
struct State { W src; bool copy = false, elf = false, exe = false, kit = false, old = false, quick = false; bool ready() const { return copy && elf && exe; } } g;
static bool is_home(const W& m) { return there(m + L"\\USRDIR\\COREDATA.SHARC"); }
static W find_home(const W& m, int deep)           /* the folder that was chosen may also lie above it or in it */
{
    if (is_home(m)) return m; if (there(m + L"\\COREDATA.SHARC")) return m.substr(0, m.find_last_of(L'\\')); if (is_home(m + L"\\NPIA00005")) return m + L"\\NPIA00005"; if (deep <= 0) return L"";
    WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW((m + L"\\*").c_str(), &f); if (h == INVALID_HANDLE_VALUE) return L""; W r;
    do if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && f.cFileName[0] != '.') r = find_home(m + L"\\" + f.cFileName, deep - 1); while (r.empty() && FindNextFileW(h, &f));
    FindClose(h); return r;
}
static void look()
{
    State s; s.src = w16(get(note_file(), "game")); if (!is_home(s.src)) s.src.clear(); const W h = home_dir() + L"\\USRDIR"; s.copy = true; for (auto n : NEED) s.copy &= there(h + L"\\" + n); s.elf = good_elf(h + L"\\EBOOT.elf");
    s.kit = there(g_dir + L"\\kit\\build_game.py") && there(g_dir + L"\\kit\\python\\python.exe"); s.exe = there(g_data + L"\\PSHome.exe") && there(g_data + L"\\PSHome.exe.txt"); A st, kit, code, parts;
    if (s.exe && s.kit && read_all(g_data + L"\\PSHome.exe.txt", st) && read_all(g_dir + L"\\kit\\kit.txt", kit)) s.old = trim(kit).size() > 7 && st.find(trim(kit)) == A::npos;
    if (s.old && read_all(g_dir + L"\\kit\\code.txt", code) && read_all(g_data + L"\\parts\\parts.json", parts)) s.quick = trim(code).size() > 7 && parts.find("\"" + trim(code) + " ") != A::npos;
    g = s;
}

/* ---- setting it up, on its own thread: copy, open, build ---- */
enum Why { NOTHING, NO_RPCS3, OLD_RPCS3, NO_VC, STOPPED, OTHER };
static std::atomic<int> g_part{ 0 }, g_min{ -1 }; static std::atomic<bool> g_stop{ false }, g_done{ false }; static std::mutex g_lock; static W g_step, g_err; static Why g_why; static HANDLE g_thread, g_job; static bool g_cli; static W g_rpcs3; static bool g_get;
static void say(const A& t) { const A r = t + "\n"; DWORD n; const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE); if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, r.data(), (DWORD)r.size(), &n, 0); }
static void step(int part, const wchar_t* en, const wchar_t* nl, int minutes = -1) { { std::lock_guard<std::mutex> l(g_lock); g_step = T(en, nl); } g_part = part; g_min = minutes; if (g_cli) { char b[64]; snprintf(b, sizeof b, "progress %.3f ", part / 1000.0); say(b + u8(en)); } }
static bool fail(Why w, const wchar_t* en, const wchar_t* nl) { std::lock_guard<std::mutex> l(g_lock); g_why = w; g_err = T(en, nl); if (g_cli) say("error " + u8(en)); return false; }
static bool copy_tree(const W& a, const W& b, uint64_t& n)      /* never over something that is there already: that is the player's */
{
    make_dirs(b); WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW((a + L"\\*").c_str(), &f); if (h == INVALID_HANDLE_VALUE) return false; bool ok = true;
    do { const W x = f.cFileName; if (x == L"." || x == L".." || (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue; if (g_stop) { ok = false; break; }
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { ok = copy_tree(a + L"\\" + x, b + L"\\" + x, n); continue; } if (!lstrcmpiW(x.c_str(), L"RESERVED") || !_wcsnicmp(x.c_str(), L"EBOOT", 5)) continue;
        const W to = b + L"\\" + x; if (!there(to)) { ok = CopyFileW((a + L"\\" + x).c_str(), to.c_str(), TRUE); if (ok) SetFileAttributesW(to.c_str(), FILE_ATTRIBUTE_NORMAL); } n += f.nFileSizeLow; g_part = (int)min<uint64_t>(18, n >> 21);
    } while (ok && FindNextFileW(h, &f)); FindClose(h); return ok;
}
static bool open_code()                     /* EBOOT.BIN is encrypted; RPCS3 opens it */
{
    const W u = home_dir() + L"\\USRDIR", to = u + L"\\EBOOT.elf", s = g.src + L"\\USRDIR", tmp = g_data + L"\\eboot-temporary", own = g_data + L"\\rpcs3-temporary"; if (good_elf(to)) return true;
    for (const W& p : { s + L"\\EBOOT.elf", s + L"\\EBOOT.ELF", g_dir + L"\\EBOOT.elf" }) if (good_elf(p)) return CopyFileW(p.c_str(), to.c_str(), FALSE) ? true : fail(OTHER, L"Can't write here. Is the drive full?", L"Ik kan hier niet schrijven. Is je schijf vol?");
    const W bin = s + L"\\EBOOT.BIN"; if (!there(bin)) return fail(OTHER, L"EBOOT.BIN is missing from the USRDIR folder of your copy.", L"EBOOT.BIN ontbreekt in de map USRDIR van je kopie.");
    elf::Fout r;
    if (g_get) {
        step(20, L"Getting RPCS3 from its makers", L"RPCS3 ophalen bij de makers"); std::atomic<int> d{ 0 }; const rpcs3::Fout f = rpcs3::ophalen(own, d, g_stop);
        if (f == rpcs3::GESTOPT) return fail(STOPPED, L"Stopped.", L"Gestopt."); if (f == rpcs3::GEEN_NET) return fail(NO_RPCS3, L"Can't get RPCS3 right now. Check your internet and try again.", L"Ik kan RPCS3 nu niet ophalen. Kijk je internet na en probeer opnieuw.");
        if (f != rpcs3::GOED) return fail(NO_RPCS3, L"The download of RPCS3 wasn't right, so it isn't used. Try again, or choose your own rpcs3.exe.", L"De download van RPCS3 klopte niet, dus ik gebruik hem niet. Probeer opnieuw, of kies zelf rpcs3.exe.");
        step(25, L"Opening the game's code with RPCS3", L"De code van het spel openen met RPCS3"); r = elf::omzetten(own + L"\\rpcs3.exe", {}, bin, tmp, g_stop, true); rpcs3::weg(own);
    } else { step(25, L"Opening the game's code with RPCS3", L"De code van het spel openen met RPCS3"); r = elf::omzetten(g_rpcs3, { g.src, g_data, g_dir }, bin, tmp, g_stop); }
    const W e = tmp + L"\\EBOOT.elf"; bool ok = r == elf::GOED && good_elf(e); if (ok) ok = MoveFileExW(e.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED); DeleteFileW(e.c_str()); RemoveDirectoryW(tmp.c_str()); if (ok) return true;
    if (g_stop) return fail(STOPPED, L"Stopped.", L"Gestopt.");
    switch (r) {
    case elf::GOED: return fail(OTHER, L"This is another version of PlayStation Home. Only version 1.87 (NPIA00005) works for now.", L"Dit is een andere versie van PlayStation Home. Voorlopig werkt alleen versie 1.87 (NPIA00005).");
    case elf::GEEN_RPCS3: return fail(NO_RPCS3, L"The game's code is encrypted. The free program RPCS3 can open it. Shall I get it from its makers? I'll remove it again afterwards.", L"De code van het spel is versleuteld. Het gratis programma RPCS3 kan hem openen. Zal ik dat ophalen bij de makers? Daarna ruim ik het weer op.");
    case elf::TE_OUD: return fail(OLD_RPCS3, L"Your RPCS3 is too old for this. Shall I get the newest one from its makers? Your own stays as it is.", L"Je RPCS3 is hier te oud voor. Zal ik de nieuwste ophalen bij de makers? Die van jou blijft zoals hij is.");
    case elf::STAAT_OPEN: return fail(OTHER, L"RPCS3 is still open. Close it and try again.", L"RPCS3 staat nog open. Sluit het en probeer opnieuw.");
    default: if (!rpcs3::heeft_vc()) return fail(NO_VC, L"RPCS3 needs Microsoft Visual C++, which is missing on your PC. Install it (free) and try again.", L"RPCS3 heeft Visual C++ van Microsoft nodig en dat ontbreekt op je pc. Installeer het (gratis) en probeer opnieuw.");
        return fail(NO_RPCS3, L"RPCS3 couldn't open the game's code. Shall I get a fresh one from its makers?", L"RPCS3 kon de code van het spel niet openen. Zal ik een verse ophalen bij de makers?"); }
}
static bool build()
{
    step(40, L"Starting the build", L"Het bouwen begint"); SECURITY_ATTRIBUTES sa = { sizeof sa, 0, TRUE }; HANDLE in = 0, out = 0; if (!CreatePipe(&in, &out, &sa, 1 << 16)) return fail(OTHER, L"Building won't start.", L"Het bouwen start niet."); SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0), log = CreateFileW((g_data + L"\\build-log.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, 0, 0);
    /* everything in one job: when the launcher stops, the compilers stop too */
    HANDLE job = CreateJobObjectW(0, 0); JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {}; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    STARTUPINFOW si = { sizeof si }; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = nul; si.hStdOutput = si.hStdError = out; PROCESS_INFORMATION pi; const W py = g_dir + L"\\kit\\python\\python.exe";
    W c = L"\"" + py + L"\" -I -B -X utf8 \"" + g_dir + L"\\kit\\build_game.py\" --elf \"" + home_dir() + L"\\USRDIR\\EBOOT.elf\" --out \"" + g_data + L"\\PSHome.exe\" --work \"" + g_data + L"\\build\"";
    const BOOL ok = CreateProcessW(py.c_str(), &c[0], 0, 0, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, 0, g_dir.c_str(), &si, &pi); CloseHandle(out); CloseHandle(nul);
    if (!ok) { CloseHandle(in); CloseHandle(job); if (log != INVALID_HANDLE_VALUE) CloseHandle(log); return fail(OTHER, L"Building won't start. Your virus scanner may be blocking it.", L"Het bouwen start niet. Misschien houdt je virusscanner het tegen."); }
    AssignProcessToJobObject(job, pi.hProcess); g_job = job; ResumeThread(pi.hThread); CloseHandle(pi.hThread); SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); A r, err; char b[1024]; DWORD n, k;
    while (ReadFile(in, b, sizeof b, &n, 0) && n) { if (log != INVALID_HANDLE_VALUE) WriteFile(log, b, n, &k, 0);
        for (DWORD i = 0; i < n; i++) if (b[i] != '\n') r += b[i]; else {
            r = trim(r); if (!r.compare(0, 9, "progress ")) { const size_t m = r.find(", about "); const int p = 40 + (int)(atof(r.c_str() + 9) * 960); const int left = m == A::npos ? -1 : atoi(r.c_str() + m + 8);
                if (r.find("Translating") != A::npos) step(p, L"Translating the game's code", L"De code van het spel vertalen"); else if (r.find("Building") != A::npos) step(p, L"Building the game", L"Het spel bouwen", left); else step(p, L"Putting it all together", L"Alles in elkaar zetten"); }
            else if (!r.compare(0, 6, "error ")) err = r.substr(6); r.clear(); } }
    WaitForSingleObject(pi.hProcess, INFINITE); DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); g_job = 0; CloseHandle(pi.hProcess); CloseHandle(in); CloseHandle(job); if (log != INVALID_HANDLE_VALUE) CloseHandle(log); SetThreadExecutionState(ES_CONTINUOUS);
    if (g_stop) return fail(STOPPED, L"Stopped. Next time it continues where it was.", L"Gestopt. De volgende keer gaat het verder waar het was."); if (!code) return true;
    if (err.find("disk space") != A::npos || err.find("No space") != A::npos) return fail(OTHER, L"There is not enough disk space. Free up at least 4 GB and try again.", L"Er is niet genoeg plaats op je schijf. Maak minstens 4 GB vrij en probeer opnieuw.");
    if (err.find("denied") != A::npos || err.find("WinError 5") != A::npos) return fail(OTHER, L"Windows or your virus scanner is blocking the build. Put this folder in a normal place, such as Documents.", L"Windows of je virusscanner houdt het bouwen tegen. Zet deze map op een gewone plek, zoals Documenten.");
    return fail(OTHER, L"Building failed. Try again, it continues where it was. Details are in build-log.txt.", L"Het bouwen is mislukt. Probeer opnieuw, het gaat verder waar het was. Details staan in build-log.txt.");
}
static bool set_up()
{
    g_why = NOTHING; g_err.clear(); step(0, L"Copying your files", L"Je bestanden kopiëren"); const W h = home_dir(); make_dirs(g_data + L"\\data\\hdd1"); make_dirs(g_data + L"\\data\\shaders"); uint64_t n = 0;
    if (!g.src.empty()) for (auto x : { L"PARAM.SFO", L"USRDIR", L"TROPDIR" }) { const W a = g.src + L"\\" + x, b = h + L"\\" + x; if (!there(a)) continue; make_dirs(h); const bool ok = is_dir(a) ? copy_tree(a, b, n) : there(b) || CopyFileW(a.c_str(), b.c_str(), TRUE); if (g_stop) return fail(STOPPED, L"Stopped.", L"Gestopt."); if (!ok) return fail(OTHER, L"Can't copy your files. Is the drive full?", L"Ik kan je bestanden niet kopiëren. Is je schijf vol?"); }
    for (auto x : NEED) if (!there(h + L"\\USRDIR\\" + x)) return fail(OTHER, L"Your copy is not complete: some files are missing from USRDIR.", L"Je kopie is niet compleet: er ontbreken bestanden in USRDIR.");
    if (!open_code()) return false; if (!there(g_dir + L"\\kit\\build_game.py")) return fail(OTHER, L"The \"kit\" folder is missing. Unpack the whole download again.", L"De map \"kit\" ontbreekt. Pak de hele download opnieuw uit.");
    for (auto d : { L"amd_fidelityfx_vk.dll", L"avcodec-61.dll", L"avutil-59.dll" }) if (lstrcmpiW(g_dir.c_str(), g_data.c_str())) CopyFileW((g_dir + L"\\" + d).c_str(), (g_data + L"\\" + d).c_str(), FALSE);
    return build();
}

/* ---- playing ---- */
static bool may_download() { const A v = get(settings(), "downloaden"); return (v.empty() ? get(note_file(), "worlds") : v) == "1"; }
static bool asked() { return !get(note_file(), "worlds").empty(); }
static void set_download(bool on) { put(note_file(), "worlds", on ? "1" : "0"); if (there(settings())) put(settings(), "downloaden", on ? "1" : "0"); }
static bool have_start() { return is_dir(home_dir() + L"\\USRDIR\\OFFLINE\\homeheadquarters.net\\tss"); }       /* the page that Home starts from, kept from an earlier time */
static int which_copy() { const int a = catalogue(home_dir() + L"\\USRDIR"); return a || g.src.empty() ? a : catalogue(g.src + L"\\USRDIR"); }
static BOOL start(PROCESS_INFORMATION& pi)
{
    make_dirs(g_data + L"\\data\\hdd1"); make_dirs(g_data + L"\\data\\shaders");
    /* seen from its own folder: the game can't handle a folder name with letters such as é in it */
    const W d = L"data", h = d + L"\\hdd0\\game\\NPIA00005"; const bool plain = std::all_of(g.src.begin(), g.src.end(), [](wchar_t c) { return c < 128; });
    auto e = [](const wchar_t* n, const W& v) { if (!GetEnvironmentVariableW(n, 0, 0)) SetEnvironmentVariableW(n, v.c_str()); }; auto f = [](const wchar_t* n, const W& v) { SetEnvironmentVariableW(n, v.c_str()); };
    f(L"PS3_VFS_ROOT", h + L"\\USRDIR"); f(L"PS3_HDD0_ROOT", d + L"\\hdd0"); f(L"PS3_HDD1_ROOT", d + L"\\hdd1"); f(L"PS3_TITLE", L"PlayStation Home: Unbound"); f(L"PS3RECOMP_SPIRV_CACHE", d + L"\\shaders"); f(L"PS3RECOMP_VK_FSR_GUARD", d + L"\\fsr-stopped.txt"); if (plain && is_home(g.src)) f(L"PSHOME_SPARE", g.src + L"\\USRDIR");
    f(L"PSHOME_DOWNLOAD", may_download() ? L"1" : L"0");
    /* how it starts the first time; after that data\instellingen.txt, the settings screen in the game, decides */
    e(L"PSHOME_NAME", L"Player"); e(L"PSHOME_SERVER", L"builtin"); e(L"PSHOME_REGION", which_copy() == 2 ? L"gb" : L"us"); e(L"PSHOME_LOG", L"1"); e(L"PSHOME_STATE", L"1"); e(L"PS3RECOMP_VK_FPS", L"1"); e(L"AUDIO_RATE", L"1"); e(L"PS3RECOMP_VK_SCALE", L"0"); e(L"PS3RECOMP_VK_SCALE_AUTO", L"1"); e(L"PS3RECOMP_VK_SUPER", L"1.33"); e(L"PS3RECOMP_VK_FPS_CAP", L"auto");
    e(L"PS3RECOMP_VK_FSR", L"1"); e(L"PS3RECOMP_VK_FG", L"auto"); e(L"PS3RECOMP_VK_FX", L"1"); e(L"PS3RECOMP_VK_SMAA", L"1"); e(L"PS3RECOMP_VK_SHARPEN", L"35"); e(L"PS3RECOMP_VK_ANISO", L"16"); e(L"PS3RECOMP_VK_WINDOW_SIZE", L"1920x1080"); e(L"PS3RECOMP_VK_TITLE", L"1"); e(L"PSHOME_RENDERER", L"vulkan");
    MoveFileExW((g_data + L"\\log-previous-1.txt").c_str(), (g_data + L"\\log-previous-2.txt").c_str(), MOVEFILE_REPLACE_EXISTING); MoveFileExW((g_data + L"\\log.txt").c_str(), (g_data + L"\\log-previous-1.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    SECURITY_ATTRIBUTES sa = { sizeof sa, 0, TRUE }; HANDLE log = CreateFileW((g_data + L"\\log.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, 0), nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0);
    STARTUPINFOW si = { sizeof si }; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = nul; si.hStdOutput = si.hStdError = log; const W x = g_data + L"\\PSHome.exe"; W c = L"\"" + x + L"\" \"" + h + L"\\USRDIR\\EBOOT.elf\"";
    const BOOL ok = CreateProcessW(x.c_str(), &c[0], 0, 0, TRUE, CREATE_NO_WINDOW, 0, g_data.c_str(), &si, &pi); CloseHandle(log); CloseHandle(nul); if (ok) { CloseHandle(pi.hThread); AllowSetForegroundWindow(pi.dwProcessId); } return ok;
}

/* ---- the window ---- */
static const int LW = 960, LH = 600; static float S = 1; static int PW, PH; static HWND g_w; static HDC g_dc; static uint32_t* g_px; static std::vector<uint32_t> g_back; static G::Image* g_logo; static HANDLE g_game; static ULONGLONG g_since; static W g_msg; static bool g_bad, g_ask; static float g_time;
struct Area { float x, y, w, h; std::function<void()> go; }; static std::vector<Area> g_a; static int g_over = -1, g_focus = -1; static bool g_keys;
static const G::ARGB WHITE = 0xFFFFFFFF, SOFT = 0xFFB4C0EA, DIM = 0xFF7F8CC0, RED = 0xFFFF9A9A, GREEN = 0xFF8DF0B4;
static G::PrivateFontCollection* g_fc[2]; static G::FontFamily* g_ff[2];
#define FONT(z, bold) G::Font f(g_ff[bold], z, G::FontStyleRegular, G::UnitPixel)
static void fonts(HINSTANCE hi)      /* Montserrat, SIL Open Font License, see fonts */
{
    for (int i = 0; i < 2; i++) { g_fc[i] = new G::PrivateFontCollection; g_ff[i] = new G::FontFamily; int n = 0; if (HRSRC r = FindResourceW(hi, i ? L"FONT2" : L"FONT1", (LPCWSTR)RT_RCDATA)) g_fc[i]->AddMemoryFont(LockResource(LoadResource(hi, r)), (INT)SizeofResource(hi, r)); g_fc[i]->GetFamilies(1, g_ff[i], &n); if (!n || !g_ff[i]->IsAvailable()) g_ff[i] = new G::FontFamily(i ? L"Segoe UI Semibold" : L"Segoe UI"); }
}
static float wide(G::Graphics& q, float z, bool bold, const W& s) { FONT(z, bold); G::RectF r; q.MeasureString(s.c_str(), -1, &f, G::PointF(0, 0), G::StringFormat::GenericTypographic(), &r); return r.Width; }
static void text(G::Graphics& q, float z, bool bold, float x, float y, const W& s, G::ARGB c, int side = 1) { FONT(z, bold); G::StringFormat sf(G::StringFormat::GenericTypographic()); sf.SetFormatFlags(sf.GetFormatFlags() | G::StringFormatFlagsNoWrap | G::StringFormatFlagsNoClip); if (side) x -= wide(q, z, bold, s) * (side == 1 ? .5f : 1); G::SolidBrush b((G::Color(c))); q.DrawString(s.c_str(), -1, &f, G::PointF(x, y), &sf, &b); }
static float para(G::Graphics& q, float z, bool bold, float y, float w, const W& s, G::ARGB c) { W r; for (size_t a = 0; a <= s.size();) { size_t e = s.find(L' ', a); if (e == W::npos) e = s.size(); const W k = s.substr(a, e - a), p = r.empty() ? k : r + L" " + k; if (!r.empty() && wide(q, z, bold, p) > w) { text(q, z, bold, LW / 2, y, r, c); y += z * 1.45f; r = k; } else r = p; a = e + 1; } if (!r.empty()) { text(q, z, bold, LW / 2, y, r, c); y += z * 1.45f; } return y; }
static void round_box(G::GraphicsPath& p, float x, float y, float w, float h, float r) { p.AddArc(x, y, 2 * r, 2 * r, 180, 90); p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90); p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90); p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90); p.CloseFigure(); }
static bool lit(int i) { return g_keys ? i == g_focus : i == g_over; }
static int area(float x, float y, float w, float h, std::function<void()> f) { g_a.push_back({ x, y, w, h, f }); return (int)g_a.size() - 1; }
static void button(G::Graphics& q, float mx, float y, float w, float h, const W& s, std::function<void()> f, bool big = false)
{
    const int i = area(mx - w / 2, y, w, h, f); const bool a = lit(i); G::GraphicsPath p; round_box(p, mx - w / 2, y, w, h, big ? 14.f : 9.f);
    if (big) { if (a) { G::GraphicsPath o; round_box(o, mx - w / 2 - 6, y - 6, w + 12, h + 12, 19); G::SolidBrush b(G::Color(70, 120, 150, 255)); q.FillPath(&b, &o); } G::LinearGradientBrush b(G::PointF(mx - w / 2, 0), G::PointF(mx + w / 2, 0), G::Color(a ? 0xFF4A8BFF : 0xFF2F7BFF), G::Color(a ? 0xFFA566FF : 0xFF8A4DF0)); q.FillPath(&b, &p); }
    else { G::SolidBrush b(G::Color(a ? 0xFF35437F : 0xFF222C5A)); q.FillPath(&b, &p); G::Pen n(G::Color(a ? 0xFF7FA6FF : 0xFF46539A), 1); q.DrawPath(&n, &p); }
    const float z = big ? 26.f : 17.f; text(q, z, true, mx, y + h / 2 - z * .68f, s, WHITE);
}
static void link(G::Graphics& q, float mx, float y, const W& s, std::function<void()> f) { const float w = wide(q, 15, false, s); const int i = area(mx - w / 2 - 8, y - 5, w + 16, 30, f); text(q, 15, false, mx, y, s, lit(i) ? WHITE : SOFT); G::Pen p(G::Color(lit(i) ? WHITE : DIM), 1); q.DrawLine(&p, mx - w / 2, y + 21, mx + w / 2, y + 21); }
static void web(const wchar_t* u) { ShellExecuteW(0, L"open", u, 0, 0, SW_SHOWNORMAL); }
static void show_file(const W& p) { ShellExecuteW(0, L"open", L"explorer.exe", (L"/select,\"" + p + L"\"").c_str(), 0, SW_SHOWNORMAL); }
static W pick(bool folder, const wchar_t* title)
{
    IFileOpenDialog* d = 0; W r; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, 0, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d))) return r; DWORD o = 0; d->GetOptions(&o); d->SetOptions(o | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST)); d->SetTitle(title);
    const COMDLG_FILTERSPEC f[] = { { L"rpcs3.exe", L"rpcs3.exe" } }; if (!folder) d->SetFileTypes(1, f); IShellItem* i = 0; if (SUCCEEDED(d->Show(g_w)) && SUCCEEDED(d->GetResult(&i))) { PWSTR p = 0; if (SUCCEEDED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) { r = p; CoTaskMemFree(p); } i->Release(); } d->Release(); return r;
}
static DWORD WINAPI worker(LPVOID) { set_up(); g_done = true; return 0; }
static void begin(bool fetch = false) { if (g_thread) return; g_msg.clear(); g_get = fetch; g_stop = false; g_done = false; g_why = NOTHING; step(0, L"Starting", L"Even beginnen"); g_thread = CreateThread(0, 0, worker, 0, 0, 0); }
static void choose()
{
    const W m = pick(true, T(L"Choose the folder with your own PlayStation Home", L"Kies de map met je eigen PlayStation Home")); if (m.empty()) return; const W s = find_home(m, 4); g_why = NOTHING;
    if (s.empty()) { g_msg = T(L"There is no PlayStation Home in that folder. Choose the folder that has USRDIR in it.", L"In die map vind ik geen PlayStation Home. Kies de map waar USRDIR in zit."); g_bad = true; return; }
    if (!catalogue(s + L"\\USRDIR")) { g_msg = no_catalogue(); g_bad = true; return; }
    put(note_file(), "game", u8(s)); g_msg.clear(); look();
}
static void play()
{
    if (g_game) return; if (!which_copy()) { g_msg = no_catalogue(); g_bad = true; return; } if (!asked() && !have_start() && !may_download()) { g_ask = true; return; } PROCESS_INFORMATION pi;
    if (!start(pi)) { g_msg = T(L"PSHome.exe won't start. Your virus scanner may be blocking it.", L"PSHome.exe start niet. Misschien houdt je virusscanner het tegen."); g_bad = true; return; } g_game = pi.hProcess; g_since = GetTickCount64(); g_msg.clear(); ShowWindow(g_w, SW_HIDE);
}
static void played()
{
    DWORD c = 0; GetExitCodeProcess(g_game, &c); CloseHandle(g_game); g_game = 0;
    if (!c && GetTickCount64() - g_since > 20000) { PostMessageW(g_w, WM_CLOSE, 0, 0); return; }      /* who closes Home is done: no launcher that pops up again */
    look(); g_bad = c != 0; g_msg = c ? T(L"Home stopped unexpectedly. What happened is in log.txt.", L"Home is onverwacht gestopt. Wat er gebeurde, staat in log.txt.") : L""; ShowWindow(g_w, SW_SHOW); SetForegroundWindow(g_w);
}
static void background()
{
    g_back.resize(PW * PH); auto k = [](float v) { return (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
    for (int j = 0; j < PH; j++) for (int i = 0; i < PW; i++) { const float x = (float)i / PW, y = (float)j / PH, a = std::exp(-((x - .2f) * (x - .2f) * 6 + (y - .1f) * (y - .1f) * 5)), b = std::exp(-((x - .85f) * (x - .85f) * 7 + (y - .9f) * (y - .9f) * 5)); uint32_t h = (uint32_t)i * 374761393u + (uint32_t)j * 668265263u; h = (h ^ h >> 13) * 1274126177u; const float n = ((h >> 24) / 255.f - .5f) * 2.5f; g_back[(size_t)j * PW + i] = 0xFF000000u | k(10 + 16 * a + 52 * b + n) << 16 | k(13 + 36 * a + 14 * b + n) << 8 | k(32 + 92 * a + 74 * b + n); }
}
static void paint()
{
    memcpy(g_px, g_back.data(), (size_t)PW * PH * 4); g_a.clear(); G::Graphics q(g_dc); q.SetSmoothingMode(G::SmoothingModeAntiAlias); q.SetTextRenderingHint(G::TextRenderingHintAntiAlias); q.SetInterpolationMode(G::InterpolationModeHighQualityBicubic); q.ScaleTransform(S, S); const float M = LW / 2;
    for (int i = 0; i < 26; i++) { const float u = std::fmod(i * .618f + g_time * (.004f + .003f * (i % 4)), 1.0f), x = std::fmod(i * .381f, 1.0f) * LW + 14 * std::sin(g_time * .3f + i), y = LH * (1.05f - 1.1f * u), r = 3.f + (i * 7 % 11), l = std::sin(3.1416f * u); G::SolidBrush b(G::Color((BYTE)(26 * l), i % 3 ? 110 : 190, 130, 255)); q.FillEllipse(&b, x - r, y - r, 2 * r, 2 * r); }
    if (g_logo) { const float w = 560, h = w * g_logo->GetHeight() / g_logo->GetWidth(); q.DrawImage(g_logo, M - w / 2, 42.f, w, h); }
    text(q, 16, false, M, 208, T(L"Unofficial fan project by MrBrenske", L"Onofficieel fanproject van MrBrenske"), SOFT);
    { G::GraphicsPath p; round_box(p, 150, 250, 660, 262, 16); G::SolidBrush b(G::Color(150, 9, 12, 30)); q.FillPath(&b, &p); G::Pen n(G::Color(90, 120, 140, 230), 1); q.DrawPath(&n, &p); }
    const State& s = g;
    if (g_thread) {
        W st; { std::lock_guard<std::mutex> l(g_lock); st = g_step; } const int d = g_part, m = g_min; text(q, 24, true, M, 270, T(L"Setting up your game", L"Je spel wordt klaargezet"), WHITE); text(q, 17, false, M, 312, st, SOFT);
        G::GraphicsPath o; round_box(o, 210, 352, 540, 16, 8); G::SolidBrush b(G::Color(0xFF222C5A)); q.FillPath(&b, &o); { G::GraphicsPath v; round_box(v, 210, 352, 16 + 524.f * d / 1000, 16, 8); G::LinearGradientBrush c(G::PointF(209, 0), G::PointF(751, 0), G::Color(0xFF2F7BFF), G::Color(0xFFB06CFF)); q.FillPath(&c, &v); }
        W t = std::to_wstring(d / 10) + L"%"; if (m > 0) t += W(T(L"  ·  about ", L"  ·  nog ongeveer ")) + std::to_wstring(m) + (m == 1 ? T(L" minute left", L" minuut") : T(L" minutes left", L" minuten")); text(q, 17, true, M, 378, t, WHITE);
        para(q, 15, false, 412, 560, T(L"This happens once. Your PC works hard now; you can minimise this window and do something else.", L"Dit gebeurt één keer. Je pc werkt nu hard; je mag dit venster kleiner maken en iets anders doen."), DIM); button(q, M, 466, 150, 36, T(L"Stop", L"Stoppen"), [] { g_stop = true; if (const HANDLE j = g_job) TerminateJobObject(j, 9); });
    } else if (g_ask) {
        text(q, 23, true, M, 268, T(L"Get the worlds of Home?", L"De werelden van Home ophalen?"), WHITE);
        para(q, 16, false, 306, 600, T(L"The worlds are not in your copy. The fans of Home Headquarters keep them online. When you go somewhere for the first time, your PC gets that world once from homeheadquarters.net and keeps it. It only asks for the file; no name or account is sent.", L"De werelden zitten niet in je kopie. De fans van Home Headquarters houden ze online. Ga je ergens voor het eerst heen, dan haalt je pc die wereld één keer op bij homeheadquarters.net en bewaart hem. Hij vraagt alleen om het bestand; je naam of een account gaat niet mee."), SOFT);
        button(q, 350, 448, 230, 44, T(L"Yes, get worlds", L"Ja, haal werelden op"), [] { set_download(true); g_ask = false; play(); }, false); button(q, 610, 448, 230, 44, T(L"No", L"Nee"), [] { g_ask = false; g_bad = false; g_msg = T(L"Without its start page from there, Home can't start yet. You can still say yes later.", L"Zonder de startpagina van daar kan Home nog niet starten. Je kunt later nog ja zeggen."); });
    } else if (!s.ready() && s.src.empty() && !(s.copy && s.elf)) {
        text(q, 24, true, M, 268, T(L"Choose your own copy", L"Kies je eigen kopie"), WHITE);
        const float y = para(q, 17, false, 310, 580, T(L"There is no game in this download. You need your own copy of PlayStation Home, version 1.87 (NPIA00005): the folder that has USRDIR in it, for example from RPCS3.", L"In deze download zit geen spel. Je hebt je eigen kopie van PlayStation Home nodig, versie 1.87 (NPIA00005): de map waar USRDIR in zit, bijvoorbeeld uit RPCS3."), SOFT);
        if (!g_msg.empty()) para(q, 15, true, y + 2, 600, g_msg, g_bad ? RED : GREEN); button(q, M, 450, 240, 46, T(L"Choose folder", L"Map kiezen"), choose, true);
    } else if (!s.ready() || s.old) {
        text(q, 24, true, M, 268, s.old ? T(L"There is a new version", L"Er is een nieuwe versie") : T(L"Ready to build", L"Klaar om te bouwen"), WHITE); float y = 308;
        if (!g_msg.empty()) y = para(q, 16, true, y, 600, g_msg, g_bad ? RED : GREEN) + 4; else y = para(q, 17, false, y, 590, s.old ? s.quick ? T(L"Updating takes less than a minute.", L"Bijwerken duurt nog geen minuut.") : T(L"This takes as long as the first time. Your things in Home stay.", L"Dit duurt even lang als de eerste keer. Je spullen in Home blijven.") : T(L"Your PC now makes the game from your own copy. This happens once and takes between ten minutes and an hour. Your own files are only read.", L"Je pc maakt nu het spel uit je eigen kopie. Dat gebeurt één keer en duurt tussen tien minuten en een uur. Je eigen bestanden worden alleen gelezen."), SOFT);
        if (g_why == NO_RPCS3 || g_why == OLD_RPCS3) { button(q, 350, 446, 230, 48, T(L"Get RPCS3", L"RPCS3 ophalen"), [] { begin(true); }); button(q, 610, 446, 230, 48, T(L"Choose rpcs3.exe", L"rpcs3.exe kiezen"), [] { g_rpcs3 = pick(false, L"rpcs3.exe"); if (!g_rpcs3.empty()) begin(); }); }
        else { if (g_why == NO_VC) link(q, M, 410, T(L"Download Visual C++ (Microsoft)", L"Visual C++ downloaden (Microsoft)"), [] { web(L"https://aka.ms/vs/17/release/vc_redist.x64.exe"); }); button(q, M, 440, 280, 56, s.old ? T(L"UPDATE", L"BIJWERKEN") : T(L"BUILD GAME", L"SPEL BOUWEN"), [] { begin(); }, true); }
        if (s.old) link(q, M, 528, T(L"Not now, just play", L"Nu niet, gewoon spelen"), play); else link(q, M, 528, T(L"Choose another folder", L"Andere map kiezen"), choose);
    } else {
        button(q, M, 286, 320, 76, T(L"PLAY", L"SPELEN"), play, true);
        if (!g_msg.empty()) { para(q, 15, true, 378, 600, g_msg, g_bad ? RED : GREEN); } else { text(q, 15, false, M, 380, T(L"In the game:  Esc = settings    Tab = Home menu    Shift = sprint    F1 = mod menu", L"In het spel:  Esc = instellingen    Tab = menu van Home    Shift = rennen    F1 = mod menu"), SOFT); }
        const bool on = may_download(); button(q, M, 420, 460, 40, W(T(L"Get missing worlds from Home Headquarters: ", L"Werelden ophalen bij Home Headquarters: ")) + (on ? T(L"on", L"aan") : T(L"off", L"uit")), [on] { set_download(!on); });
        link(q, 340, 476, T(L"Show log file", L"Logboek tonen"), [] { show_file(g_data + L"\\log.txt"); }); link(q, 620, 476, T(L"Project page on GitHub", L"Projectpagina op GitHub"), [] { web(SITE); });
    }
    text(q, 12, false, M, 566, T(L"PlayStation Home belongs to Sony Interactive Entertainment. This project is not affiliated with or endorsed by Sony.", L"PlayStation Home is van Sony Interactive Entertainment. Dit project hoort niet bij Sony en is er niet door goedgekeurd."), DIM);
    const int a = area(872, 8, 36, 30, [] { ShowWindow(g_w, SW_MINIMIZE); }), b = area(914, 8, 36, 30, [] { PostMessageW(g_w, WM_CLOSE, 0, 0); }); G::Pen p(G::Color(lit(a) ? WHITE : SOFT), 2), r(G::Color(lit(b) ? WHITE : SOFT), 2); q.DrawLine(&p, 883.f, 25.f, 897.f, 25.f); q.DrawLine(&r, 926.f, 17.f, 938.f, 29.f); q.DrawLine(&r, 938.f, 17.f, 926.f, 29.f);
}
static int hit(int px, int py) { const float x = px / S, y = py / S; for (int i = (int)g_a.size() - 1; i >= 0; i--) { auto& v = g_a[i]; if (x >= v.x && x < v.x + v.w && y >= v.y && y < v.y + v.h) return i; } return -1; }
static void show() { paint(); HDC d = GetDC(g_w); BitBlt(d, 0, 0, PW, PH, g_dc, 0, 0, SRCCOPY); ReleaseDC(g_w, d); }
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_TIMER: if (g_game) { if (WaitForSingleObject(g_game, 0) == WAIT_OBJECT_0) played(); return 0; }
        if (g_done && g_thread) { WaitForSingleObject(g_thread, INFINITE); CloseHandle(g_thread); g_thread = 0; g_done = false; look(); g_bad = g_why > NOTHING && g_why != STOPPED; g_msg = g_err; if (g_why == NOTHING) g_msg = T(L"Your game is ready. Have fun!", L"Je spel is klaar. Veel plezier!"); FLASHWINFO f = { sizeof f, w, FLASHW_ALL | FLASHW_TIMERNOFG, 3, 0 }; FlashWindowEx(&f); }
        g_time += .033f; if (!IsIconic(w)) show(); return 0;
    case WM_MOUSEMOVE: { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, w, 0 }; TrackMouseEvent(&t); g_keys = false; g_over = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0; }
    case WM_MOUSELEAVE: g_over = -1; return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(0, (LPCWSTR)(g_over >= 0 ? IDC_HAND : IDC_ARROW))); return TRUE; } break;
    case WM_LBUTTONDOWN: { const int i = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); if (i < 0) { ReleaseCapture(); SendMessageW(w, WM_NCLBUTTONDOWN, HTCAPTION, 0); return 0; } const auto f = g_a[i].go; f(); return 0; }
    case WM_KEYDOWN: { const int n = (int)g_a.size(); if (!n) return 0; if (!g_keys || g_focus >= n) { const bool first = !g_keys; g_keys = true; g_focus = min(max(g_focus, 0), n - 1); if (first && wp != VK_RETURN) return 0; }
        if (wp == VK_RETURN || wp == VK_SPACE) { const auto f = g_a[g_focus].go; f(); } else if (wp == VK_DOWN || wp == VK_RIGHT || (wp == VK_TAB && !(GetKeyState(VK_SHIFT) & 0x8000))) g_focus = (g_focus + 1) % n; else if (wp == VK_UP || wp == VK_LEFT || wp == VK_TAB) g_focus = (g_focus + n - 1) % n; return 0; }
    case WM_PAINT: { PAINTSTRUCT p; HDC d = BeginPaint(w, &p); BitBlt(d, 0, 0, PW, PH, g_dc, 0, 0, SRCCOPY); EndPaint(w, &p); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: if (g_thread) { g_stop = true; if (const HANDLE j = g_job) TerminateJobObject(j, 9); WaitForSingleObject(g_thread, 15000); } DestroyWindow(w); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}
static W full(const W& p) { wchar_t b[2048]; const DWORD n = GetFullPathNameW(p.c_str(), 2048, b, 0); return n && n < 2048 ? W(b) : p; }
int WINAPI WinMain(HINSTANCE hi, HINSTANCE, LPSTR, int)
{
    wchar_t b[MAX_PATH]; GetModuleFileNameW(0, b, MAX_PATH); g_dir = b; g_dir.resize(g_dir.find_last_of(L"\\/")); g_data = g_dir; g_nl = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_DUTCH;
    int na = 0; LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &na); bool prepare = false, go = false, fetch = false, worlds = false; W game;
    for (int i = 1; av && i < na; i++) { const W a = av[i]; auto v = [&](const wchar_t* n) { const size_t l = wcslen(n); return a.compare(0, l, n) ? W() : full(a.substr(l)); }; if (a == L"--prepare") prepare = true; else if (a == L"--worlds") worlds = true; else if (a == L"--play") go = true; else if (a == L"--get-rpcs3") fetch = true; else if (a == L"--english") g_nl = false; else if (W x = v(L"--game="); !x.empty()) game = x; else if (W y = v(L"--rpcs3="); !y.empty()) g_rpcs3 = y; else if (W z = v(L"--data="); !z.empty()) g_data = z; }
    while (g_data.size() > 3 && g_data.back() == L'\\') g_data.pop_back(); make_dirs(g_data); g_cli = prepare || go;
    if (prepare) { if (!game.empty()) { const W s = find_home(game, 4); if (s.empty()) { say("wrong-input game There is no PlayStation Home in that folder. Choose the folder that has USRDIR in it (NPIA00005)."); return 1; } if (!catalogue(s + L"\\USRDIR")) { g_nl = false; say("wrong-input game " + u8(no_catalogue())); return 1; } put(note_file(), "game", u8(s)); } look(); if (g.src.empty() && !(g.copy && g.elf)) { say("error Choose your own copy of the game first (--game=<folder>)."); return 1; }
        if (worlds && (!asked() || !have_start())) set_download(true);          /* the player said yes to that on the setup screen of another launcher */
        if (!have_start() && !may_download() && !(!g.src.empty() && is_dir(g.src + L"\\USRDIR\\OFFLINE\\homeheadquarters.net\\tss"))) { say("error Home can't start without its worlds, and they are not in your copy. Turn on \"Get the worlds of Home\" and try again."); return 1; }
        if (g.ready() && !g.old && !there(g_data + L"\\build")) { say("progress 1 Already built"); return 0; }
        bool ok = set_up(); if (!ok && fetch && (g_why == NO_RPCS3 || g_why == OLD_RPCS3)) { g_get = true; ok = set_up(); } if (ok) say("progress 1 Ready to play"); return ok ? 0 : 1; }
    look(); if (go) { if (!g.exe) { say("error The game has not been built yet."); return 21; } if (!have_start() && !may_download()) { say("error Home can't start without its worlds."); return 23; } PROCESS_INFORMATION pi; if (!start(pi)) return 22; WaitForSingleObject(pi.hProcess, INFINITE); DWORD c = 0; GetExitCodeProcess(pi.hProcess, &c); return (int)c; }
    CreateMutexW(0, FALSE, L"PSHomeUnboundLauncher"); if (GetLastError() == ERROR_ALREADY_EXISTS) { if (HWND o = FindWindowW(L"PSHomeUnboundLauncher", 0)) if (IsWindowVisible(o)) { ShowWindow(o, SW_RESTORE); SetForegroundWindow(o); } return 0; }
    SetProcessDPIAware(); CoInitializeEx(0, COINIT_APARTMENTTHREADED); SetCurrentDirectoryW(g_dir.c_str()); G::GdiplusStartupInput gi; ULONG_PTR gt; G::GdiplusStartup(&gt, &gi, 0); fonts(hi);
    if (HRSRC r = FindResourceW(hi, L"LOGO", (LPCWSTR)RT_RCDATA)) { const DWORD n = SizeofResource(hi, r); HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, n); memcpy(GlobalLock(m), LockResource(LoadResource(hi, r)), n); GlobalUnlock(m); IStream* st = 0; if (SUCCEEDED(CreateStreamOnHGlobal(m, TRUE, &st))) { g_logo = G::Image::FromStream(st); if (g_logo && g_logo->GetLastStatus() != G::Ok) g_logo = 0; } }
    HDC sd = GetDC(0); S = GetDeviceCaps(sd, LOGPIXELSX) / 96.f; RECT wr; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wr, 0); S = max(.6f, min(S, min((wr.right - wr.left) / (float)LW, (wr.bottom - wr.top) / (float)LH))); PW = (int)(LW * S); PH = (int)(LH * S);
    BITMAPINFO bi = {}; bi.bmiHeader = { sizeof bi.bmiHeader, PW, -PH, 1, 32, BI_RGB }; g_dc = CreateCompatibleDC(sd); SelectObject(g_dc, CreateDIBSection(sd, &bi, DIB_RGB_COLORS, (void**)&g_px, 0, 0)); ReleaseDC(0, sd); if (!g_px) return 1; background();
    WNDCLASSW c = {}; c.lpfnWndProc = proc; c.hInstance = hi; c.hIcon = LoadIconW(hi, L"ICON1"); c.lpszClassName = L"PSHomeUnboundLauncher"; RegisterClassW(&c);
    g_w = CreateWindowExW(WS_EX_APPWINDOW, c.lpszClassName, L"Unbound Launcher", WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU, wr.left + (wr.right - wr.left - PW) / 2, wr.top + (wr.bottom - wr.top - PH) / 2, PW, PH, 0, 0, hi, 0); if (!g_w) return 1;
    paint(); ShowWindow(g_w, SW_SHOW); SetTimer(g_w, 1, 33, 0); MSG q; while (GetMessageW(&q, 0, 0, 0) > 0) { TranslateMessage(&q); DispatchMessageW(&q); } return 0;
}
