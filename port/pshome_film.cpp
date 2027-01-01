/* pshome_film.cpp -- filming on a machine that is far too slow for it (Linux, tests and trailers).
 * PSHOME_FILM=file. The file names a shot: "nanoseconds-a-picture pictures output hide-menus", then a line a picture:
 * x y z yaw pitch fov split. fov 0: the game's own camera.
 * hide-menus + 2: the camera lies on its side, for a standing picture (1080x1920) out of a lying one. Written anew = filmed at once. Every picture goes to
 * `output` as RGBA, and the game's clock goes one step a picture (ps3_film_clock). */
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
extern "C" { extern int g_rsx_film_fd, g_rsx_film_noui; extern void (*g_rsx_flip_hook)(void); extern float g_rsx_fx_split; void ps3_film_clock(int64_t step); }
struct Row { float v[7]; }; static std::vector<Row> g_rows; static volatile int g_at = -1; static int g_side;
struct Ev { int at; char path[200], text[400]; }; static std::vector<Ev> g_ev;
static void events() { for (auto& e : g_ev) if (e.at == g_at) { FILE* f = fopen(e.path, "w"); if (f) { for (const char* p = e.text; *p; p++) fputc(*p == '|' ? '\n' : *p, f); fputc('\n', f); fclose(f); } } }   /* "@picture file text": input at an exact moment */
 static const char* g_path;
static void flip()
{
    if (g_at >= 0) {
        ps3_film_clock(-1); if (g_at + 1 >= (int)g_rows.size()) { const int f = g_rsx_film_fd; g_at = -1; g_rsx_film_fd = -1; g_rsx_film_noui = 0; g_rsx_fx_split = 0; if (f >= 0) close(f); ps3_film_clock(0); fprintf(stderr, "[film] klaar\n"); fflush(stderr); return; }
        g_at = g_at + 1; g_rsx_fx_split = g_rows[g_at].v[6]; events(); return;
    }
    static long long seen = -1; static int n; if (++n % 5) return; struct stat st; if (stat(g_path, &st)) return; const long long id = (long long)st.st_mtim.tv_sec * 1000000007LL + st.st_mtim.tv_nsec + (long long)st.st_ino; if (id == seen) return; seen = id;
    FILE* f = fopen(g_path, "r"); if (!f) return; long long step; int k, ui; char out[300]; if (fscanf(f, "%lld %d %299s %d", &step, &k, out, &ui) != 4) { fclose(f); return; }
    g_rows.clear(); Row r; while (k-- > 0 && fscanf(f, "%f %f %f %f %f %f %f", &r.v[0], &r.v[1], &r.v[2], &r.v[3], &r.v[4], &r.v[5], &r.v[6]) == 7) g_rows.push_back(r);
    g_ev.clear(); Ev e; while (fscanf(f, " @%d %199s %399[^\n]", &e.at, e.path, e.text) == 3) g_ev.push_back(e); fclose(f); if (g_rows.empty()) return;
    const int fd = open(out, O_WRONLY); if (fd < 0) return; g_rsx_film_noui = ui & 1; g_side = ui >> 1 & 1; g_rsx_fx_split = g_rows[0].v[6]; ps3_film_clock(step); g_at = 0; g_rsx_film_fd = fd; fprintf(stderr, "[film] %d beelden naar %s\n", (int)g_rows.size(), out);
}
const float* pshome_film_camera() { const int a = g_at; return a >= 0 && a < (int)g_rows.size() && g_rows[a].v[5] > 0 ? g_rows[a].v : nullptr; }
bool pshome_film_side() { return g_side && pshome_film_camera(); }
void pshome_film_init() { g_path = getenv("PSHOME_FILM"); if (g_path) g_rsx_flip_hook = flip; }
#else
const float* pshome_film_camera() { return nullptr; }
bool pshome_film_side() { return false; }
void pshome_film_init() {}
#endif
