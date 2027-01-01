/* pshome_settings.inc -- the settings menu, and keyboard and mouse in the game (part of pshome_menu.cpp).
 * Esc opens it. Everything works with the mouse, the keyboard and a controller; a change is seen at once. */
extern "C" float g_cellaudio_volume; extern "C" int g_cellpad_keys_elsewhere;
static int g_tab, g_bind = -1; static bool g_edit, g_typing, g_cfg_dirty; static std::string g_edit_s; static double g_cfg_t; static Mode g_from = CLOSED;
/* the chat: typed in a bar of ours, said by the game */
static bool g_say_skip; static std::string g_say, g_say_out; static std::mutex g_say_mu;
static void chat_open() { g_say.clear(); g_say_skip = false; g_typing = true; g_dirty = true; }
static void chat_char(uint32_t u) { if (u < 32 || u == 127 || u > 0xFFFF || (u >= 0xD800 && u < 0xE000) || g_say.size() > 120) return; if (u < 0x80) g_say += (char)u; else if (u < 0x800) { g_say += (char)(0xC0 | u >> 6); g_say += (char)(0x80 | (u & 63)); } else { g_say += (char)(0xE0 | u >> 12); g_say += (char)(0x80 | (u >> 6 & 63)); g_say += (char)(0x80 | (u & 63)); } }
static void chat_send() { g_typing = false; const size_t a = g_say.find_first_not_of(' '); if (a != std::string::npos) { std::lock_guard<std::mutex> l(g_say_mu); g_say_out = g_say.substr(a); } g_say.clear(); }
static InState g_in; static double g_kbm_t = -100, g_tip_t = -100; static bool g_kbm; static double g_in_home = -1;      /* until when the keys for Home's own menu are shown */
struct Hit { float x, y, w, h; int what, i; }; static std::vector<Hit> g_hit;          /* on the screen's points: 0 row, 1 left arrow, 2 right arrow, 3 slider, 4 tab, 5 back, 6 quit */
enum { H_ROW, H_LESS, H_MORE, H_SLIDE, H_TAB, H_BACK, H_QUIT, H_HOME };

static bool g_pshome_closing;
static void changed() { g_cfg_dirty = true; g_cfg_t = now_s(); g_dirty = true; }
/* What the game runs with is taken from, or put into, g_cfg. */
static void cfg_push()
{
    rsx_cfg r; if (rsx_cfg_get(&r)) { r.fullscreen = g_cfg.fullscreen; r.scale = g_cfg.res / 720.0f; r.autoq = g_cfg.autoq; r.super = g_cfg.extra ? 1.33f : 1.0f; r.fps = g_cfg.fps; r.aa = g_cfg.aa; r.fg = g_cfg.fg; r.sharpen = g_cfg.sharpen; rsx_cfg_set(&r); }
    changed();
}
static void cfg_light() { g_rsx_fx.on = g_cfg.fx; float* f[8] = { &g_rsx_fx.shade, &g_rsx_fx.bounce, &g_rsx_fx.glow, &g_rsx_fx.rays, &g_rsx_fx.colour, &g_rsx_fx.clarity, &g_rsx_fx.shine, &g_rsx_fx.figure }; for (int i = 0; i < 8; i++) *f[i] = g_cfg.fxp[i]; }
static void cfg_tone() { g_rsx_mod.bright = g_cfg.bright; g_rsx_mod.contrast = g_cfg.contrast; g_rsx_mod.sat = g_cfg.sat; g_pshome_fov = g_cfg.fov; g_cellaudio_volume = g_cfg.mute_back && g_in.here && !g_in.focus ? 0.0f : (g_cfg.volume / 100.0f) * (g_cfg.volume / 100.0f); }
static void cfg_pull()                                  /* the F keys and the mod menu change things too */
{
    rsx_cfg r; if (!rsx_cfg_get(&r)) return; static rsx_cfg was; static bool first = true; static int fx; static float fxp[8];
    const float* f[8] = { &g_rsx_fx.shade, &g_rsx_fx.bounce, &g_rsx_fx.glow, &g_rsx_fx.rays, &g_rsx_fx.colour, &g_rsx_fx.clarity, &g_rsx_fx.shine, &g_rsx_fx.figure };
    if (!first) {
        bool d = false; auto t = [&](auto a, auto b, auto& c, auto v) { if (a != b && c != v) { c = v; d = true; } };
        t(r.fullscreen, was.fullscreen, g_cfg.fullscreen, r.fullscreen); t(r.scale, was.scale, g_cfg.res, (int)(r.scale * 720 + 0.5f)); t(r.aa, was.aa, g_cfg.aa, r.aa); t(r.fg, was.fg, g_cfg.fg, r.fg > 0 ? 1 : r.fg); t(r.sharpen, was.sharpen, g_cfg.sharpen, r.sharpen);
        t(g_rsx_fx.on, fx, g_cfg.fx, g_rsx_fx.on); if (g_rsx_fx.on) for (int i = 0; i < 8; i++) t(*f[i], fxp[i], g_cfg.fxp[i], *f[i]); if (d) changed();
    }
    first = false; was = r; fx = g_rsx_fx.on; for (int i = 0; i < 8; i++) fxp[i] = *f[i];
}

static void go_home();
/* ---- the pages ---- */
static const char* const TABS[] = { "Beeld", "Licht en kleur", "Geluid", "Besturing", "Toetsen", "Spel" }; static const int NTAB = 6; static int g_tab_at[NTAB];
static Item with(Item i, const std::string& h) { i.help = h; return i; }
static Item pick(const std::string& n, int* v, std::vector<std::pair<int, std::string>> o, std::function<void()> after, const std::string& help)
{
    Item i; i.name = n; i.help = help; auto at = [=] { int b = 0; for (int k = 0; k < (int)o.size(); k++) { if (o[k].first == *v) return k; if (std::abs(o[k].first - *v) < std::abs(o[b].first - *v)) b = k; } return b; };
    i.value = [=] { return o[at()].second; }; i.change = [=](int d) { const int k = std::max(0, std::min((int)o.size() - 1, at() + d)); *v = o[k].first; after(); }; i.go = [=] { *v = o[(at() + 1) % o.size()].first; after(); }; return i;
}
static Item tick(const std::string& n, int* v, std::function<void()> after, const std::string& help) { Item i; i.name = n; i.help = help; i.sw = [=] { return *v != 0; }; i.go = [=] { *v = !*v; after(); }; i.change = [=](int d) { *v = d > 0; after(); }; return i; }
static Item slide(const std::string& n, std::function<float()> get, std::function<void(float)> set, float lo, float hi, float step, float normal, std::function<std::string(float)> say, const std::string& help)
{
    Item i; i.name = n; i.help = help; i.value = [=] { return say(get()); }; i.frac = [=] { return (get() - lo) / (hi - lo); }; auto put = [=](float v) { v = std::round(v / step) * step; set(std::min(hi, std::max(lo, v))); };
    i.setfrac = [=](float f) { put(lo + f * (hi - lo)); }; i.change = [=](int d) { put(get() + d * step * (g_rep > 1.2f ? 2 : 1)); }; i.go = [=] { set(normal); }; return i;
}
static Item slide_f(const std::string& n, float* v, float lo, float hi, float normal, std::function<void()> after, const std::string& help) { return slide(n, [=] { return *v; }, [=](float x) { *v = x; after(); }, lo, hi, 0.05f, normal, [](float x) { return std::to_string((int)std::lround(x * 100)) + "%"; }, help); }
static void light_done() { cfg_light(); changed(); }
static bool g_lang_new;
static void tone_done() { cfg_tone(); changed(); }
static void quality(int q)          /* 0 fast .. 3 all of it */
{
    static const int fx[4] = { 0, 1, 1, 2 }; g_cfg.extra = q >= 2; g_cfg.autoq = 1; g_cfg.res = q == 0 ? 720 : 0; g_cfg.aa = 2; g_cfg.sharpen = 35; g_cfg.aniso = q == 0 ? 4 : 16; rsx_fx_preset(fx[q]); g_cfg.fx = fx[q];
    const float f[8] = { g_rsx_fx.shade, g_rsx_fx.bounce, g_rsx_fx.glow, g_rsx_fx.rays, g_rsx_fx.colour, g_rsx_fx.clarity, g_rsx_fx.shine, g_rsx_fx.figure }; if (q) memcpy(g_cfg.fxp, f, sizeof f); light_done(); cfg_push();
}
static int quality_now() { if (g_cfg.aa != 2 || !g_cfg.autoq) return -1; if (g_cfg.res == 720 && !g_cfg.extra && g_cfg.fx == 0) return 0; if (g_cfg.res) return -1; return !g_cfg.extra && g_cfg.fx == 1 ? 1 : g_cfg.extra && g_cfg.fx == 1 ? 2 : g_cfg.extra && g_cfg.fx == 2 ? 3 : -1; }
static std::vector<Item> tab_items(int t)
{
    Cfg& c = g_cfg; std::vector<Item> r;
    if (t == 0) {
        static const char* const Q[] = { "Snel", "Normaal", "Mooi", "Ultra" };
        Item q; q.name = "Kwaliteit"; q.help = "Zet alles hieronder in één keer goed. Snel is voor een trage pc, Ultra voor een sterke videokaart."; q.value = [] { const int k = quality_now(); return std::string(k < 0 ? "Eigen keuze" : Q[k]); }; q.change = [](int d) { const int k = quality_now(); quality(k < 0 ? 2 : std::max(0, std::min(3, k + d))); }; q.go = [] { const int k = quality_now(); quality(k < 0 ? 2 : (k + 1) % 4); }; r.push_back(q);
        r.push_back(tick("Volledig scherm", &c.fullscreen, cfg_push, "Ook met F11 of Alt+Enter."));
        r.push_back(pick("Resolutie", &c.res, { { 0, "Automatisch" }, { 720, "1280 x 720" }, { 900, "1600 x 900" }, { 1080, "1920 x 1080" }, { 1440, "2560 x 1440" }, { 2160, "3840 x 2160" } }, cfg_push, "Automatisch is zo groot als je venster of scherm. Hoger is scherper, maar zwaarder."));
        r.push_back(tick("Extra scherp", &c.extra, cfg_push, "Tekent groter dan je scherm en verkleint het dan netjes. Werkt bij de automatische resolutie."));
        r.push_back(tick("Snelheid bewaken", &c.autoq, cfg_push, "Redt je videokaart de 60 beelden niet, dan wordt de 3D-wereld even kleiner getekend."));
        r.push_back(pick("Gladde randen", &c.aa, { { 0, "Uit" }, { 1, "SMAA" }, { 2, "AMD FSR 3.1" } }, cfg_push, "FSR 3.1 is het mooist en het snelst. De moderne shaders hebben het nodig."));
        r.push_back(pick("Frame generation", &c.fg, { { 0, "Uit" }, { -1, "Automatisch" }, { 1, "Aan" } }, cfg_push, "Maakt tussenbeelden voor schermen vanaf 90 Hz. Automatisch kijkt zelf naar je scherm."));
        r.push_back(pick("Hoogste aantal beelden", &c.fps, { { 30, "30 per seconde" }, { 60, "60 per seconde" }, { 90, "90 per seconde" }, { 120, "120 per seconde" }, { 144, "144 per seconde" }, { -1, "Zoals je scherm" }, { 0, "Geen grens" } }, cfg_push, "Zoals je scherm is rustig en zuinig."));
        r.push_back(slide("Scherpte", [&c] { return (float)c.sharpen; }, [&c](float v) { c.sharpen = (int)std::lround(v); cfg_push(); }, 0, 100, 5, 35, [](float v) { return std::to_string((int)std::lround(v)) + "%"; }, "Hoe strak FSR het beeld aanzet."));
        r.push_back(pick("Scherpe vloeren in de verte", &c.aniso, { { 1, "Uit" }, { 4, "4x" }, { 8, "8x" }, { 16, "16x" } }, changed, "Werkt na de volgende start van het spel."));
        r.push_back(slide_f("Beeldhoek", &c.fov, 0.7f, 1.6f, 1, tone_done, "Hoger is een wijder beeld: je ziet meer van de wereld om je heen."));
        r.push_back(tick("Beelden per seconde tonen", &c.showfps, changed, "Klein tellertje rechtsboven."));
    } else if (t == 1) {
        Item m = pick("Moderne shaders", &c.fx, { { 0, "Uit" }, { 1, "Mooi" }, { 2, "Extra" } }, [] { rsx_fx_preset(g_cfg.fx); const float f[8] = { g_rsx_fx.shade, g_rsx_fx.bounce, g_rsx_fx.glow, g_rsx_fx.rays, g_rsx_fx.colour, g_rsx_fx.clarity, g_rsx_fx.shine, g_rsx_fx.figure }; if (g_cfg.fx) memcpy(g_cfg.fxp, f, sizeof f); light_done(); if (g_cfg.fx && !rsx_fx_works()) note("Dit werkt alleen met AMD FSR 3.1 (tabblad Beeld)"); }, "Modern licht over de hele wereld. Uit is zoals op de PS3. Ook met F4."); r.push_back(m);
        static const char* const N[8][2] = { { "Schaduw in hoeken", "Zachte schaduw waar dingen elkaar raken." }, { "Weerkaatst licht", "Gekleurd licht dat van muren en vloeren terugkomt." }, { "Gloed rond lampen", "Felle lampen stralen een beetje uit." }, { "Lichtstralen", "Stralen van de zon en grote lampen." }, { "Rijkere kleuren", "Donkere plekken komen op en kleuren worden voller. Je speler blijft natuurlijk." }, { "Diepte en detail", "Kleine verschillen komen duidelijker uit." }, { "Glanzende vloer", "Weerspiegeling in gladde vloeren binnen." }, { "Licht op figuren", "Extra licht op mensen, zodat ze niet donker zijn." } };
        for (int i = 0; i < 8; i++) { static const float nm[8] = { .85f, .9f, .7f, .9f, .85f, .7f, .4f, 1.15f }; r.push_back(slide_f(N[i][0], &c.fxp[i], 0, 2, nm[i], light_done, N[i][1])); }
        r.push_back(slide_f("Helderheid", &c.bright, 0.5f, 1.5f, 1, tone_done, "Van het hele beeld.")); r.push_back(slide_f("Contrast", &c.contrast, 0.5f, 1.5f, 1, tone_done, "Verschil tussen licht en donker.")); r.push_back(slide_f("Kleur", &c.sat, 0, 2, 1, tone_done, "0% is zwart-wit."));
    } else if (t == 2) {
        r.push_back(slide("Volume", [&c] { return (float)c.volume; }, [&c](float v) { c.volume = (int)std::lround(v); tone_done(); }, 0, 100, 5, 100, [](float v) { return std::to_string((int)std::lround(v)) + "%"; }, "Van alles samen: muziek, stemmen en geluiden."));
        r.push_back(tick("Stil als je weg bent", &c.mute_back, tone_done, "Geen geluid zolang een ander venster vooraan staat."));
    } else if (t == 3) {
        r.push_back(tick("Muis", &c.mouse, changed, "Klik in het beeld en kijk rond met de muis. Esc laat de muis weer los."));
        r.push_back(slide_f("Gevoeligheid van de muis", &c.sens, 0.1f, 4, 1, changed, "Hoe ver de camera draait als je de muis beweegt."));
        r.push_back(tick("Muis omhoog en omlaag omkeren", &c.invy, changed, "Muis naar voren is dan naar beneden kijken."));
        r.push_back(tick("Altijd rennen", &c.run, changed, "Uit: je wandelt, en rent zolang je de toets voor rennen ingedrukt houdt."));
        r.push_back(tick("Controller omhoog en omlaag omkeren", &c.pad_invy, changed, "Voor de rechterstick van je controller."));
    } else if (t == 4) {
        for (int a = 0; a < A_COUNT; a++) { Item i; i.name = ACT_NAME[a]; i.help = a == A_CROSS ? "Kies deze regel en druk dan op de nieuwe toets of muisknop." : "Kies deze regel en druk dan op de nieuwe toets. De linkermuisknop hoort bij het kruisje."; i.value = [a] { if (g_bind == a) return std::string("Druk op een toets..."); std::string s; for (int k : g_cfg.keys[a]) if (k) s += (s.empty() ? "" : ", ") + in_key_name(k); return s.empty() ? std::string("geen") : s; }; i.go = [a] { g_bind = a; g_dirty = true; }; r.push_back(i); }
        r.push_back(with(act("Alle toetsen weer standaard", [] { cfg_default_keys(g_cfg); changed(); note("Alle toetsen staan weer standaard"); }), "WASD-blok, pijltjes en muis."));
    } else {
        Item n; n.name = "Je naam"; n.help = "Zo heet je in Home, vanaf de volgende start. Kies de regel en typ."; n.value = [] { return g_edit ? g_edit_s + "_" : g_cfg.name.empty() ? std::string("-") : g_cfg.name; }; n.go = [] { g_edit = true; g_edit_s = g_cfg.name; g_dirty = true; }; r.push_back(n);
        r.push_back(with(act("Menu van Home openen", go_home), "Werelden, kleren, je appartement en je vrienden. In het spel ook met Tab of M, op de controller met START."));
        r.push_back(pick("Taal", &c.lang, { { 0, "Zoals Windows" }, { 1, "Nederlands" }, { 2, "English" } }, [] { changed(); g_lang_new = true; }, "Van de instellingen en het mod menu."));
        r.push_back(tick("Ontbrekende bestanden ophalen", &c.download, changed, "Haalt werelden die je nog niet hebt bij homeheadquarters.net. Werkt na de volgende start."));
        r.push_back(with(act("Mod menu", [] { g_mode = CLOSED; open_menu(); }), "Het MrBrentSke mod menu: vrije camera, no clip, filters en meer. Ook met F1."));
        r.push_back(with(act("Alle instellingen weer standaard", [] { const std::string nm = g_cfg.name; const int fs = g_cfg.fullscreen; g_cfg = Cfg(); cfg_default_keys(g_cfg); g_cfg.name = nm; g_cfg.fullscreen = fs; cfg_light(); cfg_tone(); cfg_push(); note("Alles staat weer standaard"); }), "Je naam blijft."));
    }
    return r;
}
static void set_open() { fonts(); g_from = g_mode == CLOSED ? CLOSED : MENU; cfg_pull(); g_mode = SETTINGS; g_bind = -1; g_edit = false; g_rsx_mod.sel_on = 0; g_note_t = -10; g_dirty = true; }
static void set_close() { g_bind = -1; g_edit = false; if (g_from == CLOSED) close_menu(); else { g_mode = MENU; g_rebuild = g_dirty = true; } if (g_cfg_dirty) { g_cfg_dirty = false; cfg_save(); } }


static void go_home()          /* Home's own menu: worlds, clothes, the apartment */
{
    if (g_mode == SETTINGS) { g_from = CLOSED; set_close(); } else if (g_mode != CLOSED) close_menu(); if (S.freecam) set_freecam(false); g_home_t = now_s(); g_tip_t = -5; g_in_home = now_s() + 14; g_dirty = true;
}

/* ---- painting ---- */
static void paint_settings()
{
    fonts(); uint32_t sw, sh; rsx_mod_screen(&sw, &sh); const float s = sh / 1080.0f, W = 1420 * s, H = 900 * s, X = (sw - W) / 2, Y = (sh - H) / 2, L = 330 * s; static Canvas back; Canvas& c = g_cv; const int px = (int)(22 * s);
    if (back.w != (int)W || back.h != (int)H || g_lang_new) { g_lang_new = false; back.reset((int)W, (int)H); back.box(0, 0, W, H, 20 * s, 0x131831, 0x080B19, 0.95f); back.box(0, 0, L, H, 20 * s, 0x1B2450, 0x101633, 0.75f); back.box(L - 2 * s, 0, 2 * s, H, 0, 0x35A7FF, 0xB06CFF, 0.55f); back.text(34 * s, 62 * s, "Instellingen", (int)(36 * s), 1, 0xFFFFFF); back.text(34 * s, 92 * s, "PlayStation Home: Unbound", (int)(17 * s), 0, 0x8FA0D8); }
    c.w = back.w; c.h = back.h; c.px = back.px; g_hit.clear(); auto hit = [&](float x, float y, float w, float h, int what, int i) { g_hit.push_back({ X + x, Y + y, w, h, what, i }); };
    for (int t = 0; t < NTAB; t++) { const float y = (134 + t * 60) * s; const bool on = t == g_tab; if (on) c.box(18 * s, y, L - 38 * s, 50 * s, 11 * s, 0x2B63D9, 0x7A45DC, 0.95f, true); c.text(38 * s, y + 33 * s, TABS[t], (int)(23 * s), on, on ? 0xFFFFFF : 0xC3CCEC); hit(18 * s, y, L - 38 * s, 50 * s, H_TAB, t); }
    { const float y = H - 214 * s; c.box(18 * s, y, L - 38 * s, 56 * s, 11 * s, 0x1F7A6B, 0x2B63D9, 0.95f, true); c.text(38 * s, y + 37 * s, "Menu van Home", (int)(21 * s), 1, 0xFFFFFF, 1, L - 110 * s); const std::string k = in_key_name(g_cfg.keys[A_START][0]); c.text(L - 38 * s - c.width(k, (int)(18 * s), 0), y + 36 * s, k, (int)(18 * s), 0, 0xCFE6FF); hit(18 * s, y, L - 38 * s, 56 * s, H_HOME, 0); }
    { const float y = H - 140 * s; c.box(18 * s, y, L - 38 * s, 50 * s, 11 * s, 0x26305F, 0x26305F, 0.9f); c.text(38 * s, y + 33 * s, g_from == CLOSED ? "Terug naar het spel" : "Terug naar het mod menu", (int)(21 * s), 0, 0xFFFFFF, 1, L - 76 * s); hit(18 * s, y, L - 38 * s, 50 * s, H_BACK, 0); c.box(18 * s, y + 62 * s, L - 38 * s, 50 * s, 11 * s, 0x5A2338, 0x5A2338, 0.9f); c.text(38 * s, y + 95 * s, "Spel afsluiten", (int)(21 * s), 0, 0xFFD5DD); hit(18 * s, y + 62 * s, L - 38 * s, 50 * s, H_QUIT, 0); }
    g_items = tab_items(g_tab); int& at = g_tab_at[g_tab]; const int n = (int)g_items.size(); at = std::max(0, std::min(at, n - 1)); static int top[NTAB]; const int room = 13; int& tp = top[g_tab]; if (at < tp) tp = at; if (at >= tp + room) tp = at - room + 1; tp = std::max(0, std::min(tp, n - std::min(n, room)));
    const float row = 52 * s, x0 = L + 26 * s, w0 = W - x0 - 30 * s, y0 = 78 * s; c.text(x0 + 14 * s, 54 * s, TABS[g_tab], (int)(28 * s), 1, 0x9FC4FF);
    { rsx_cfg q; if (rsx_cfg_get(&q)) { char b[96]; if (q.fg_on) snprintf(b, sizeof b, "%.0f beelden per seconde, getoond %.0f", q.made, q.shown); else snprintf(b, sizeof b, "%.0f beelden per seconde", q.made); std::string a = b; if (g_tab == 0) a = std::to_string(q.w) + " x " + std::to_string(q.h) + (q.ow != q.w ? " naar " + std::to_string(q.ow) + " x " + std::to_string(q.oh) : "") + ",  " + a; c.text(W - 32 * s - c.width(a, (int)(18 * s), 0), 52 * s, a, (int)(18 * s), 0, 0x8C98C6); } }
    for (int k = 0; k < std::min(n, room); k++) {
        const int i = tp + k; const Item& it = g_items[i]; const float y = y0 + k * row, mid = y + row / 2; const bool on = i == at; hit(x0, y, w0, row, H_ROW, i);
        if (on) c.box(x0, y + 2 * s, w0, row - 4 * s, 10 * s, 0x25336E, 0x2E2A66, 0.95f, true); float right = x0 + w0 - 18 * s;
        if (it.sw) { const bool v = it.sw(); c.box(right - 58 * s, mid - 15 * s, 58 * s, 30 * s, 15 * s, v ? 0x2F7BFF : 0x3A4266, v ? 0x8A4DF0 : 0x3A4266, 1, true); c.box(v ? right - 29 * s : right - 55 * s, mid - 12 * s, 24 * s, 24 * s, 12 * s, 0xFFFFFF, 0xFFFFFF, 1); right -= 80 * s; }
        else if (it.frac) { const float bw = 300 * s, bx = right - 86 * s - bw, f = std::min(1.0f, std::max(0.0f, it.frac())); c.box(bx, mid - 4 * s, bw, 8 * s, 4 * s, 0x3A4266, 0x3A4266, 1); if (f > 0.01f) c.box(bx, mid - 4 * s, bw * f, 8 * s, 4 * s, 0x2F7BFF, 0x8A4DF0, 1, true); c.box(bx + bw * f - 11 * s, mid - 11 * s, 22 * s, 22 * s, 11 * s, 0xFFFFFF, 0xDDE6FF, 1); const std::string v = it.value(); c.text(right - c.width(v, px, 1), mid + 8 * s, v, px, 1, 0xFFFFFF); hit(bx - 14 * s, y, bw + 28 * s, row, H_SLIDE, i); right = bx - 30 * s; }
        else if (it.value) { const std::string v = it.value(); const float vw = c.width(v, px, 1); if (it.change) { const float bw = 300 * s, bx = right - bw; const uint32_t q = on ? 0xFFFFFF : 0x8C98C6; c.line(bx + 12 * s, mid - 8 * s, bx + 4 * s, mid, 2.6f * s, q); c.line(bx + 4 * s, mid, bx + 12 * s, mid + 8 * s, 2.6f * s, q); c.line(right - 12 * s, mid - 8 * s, right - 4 * s, mid, 2.6f * s, q); c.line(right - 4 * s, mid, right - 12 * s, mid + 8 * s, 2.6f * s, q); c.text(bx + (bw - vw) / 2, mid + 8 * s, v, px, 1, 0xFFFFFF); hit(bx - 12 * s, y, bw / 2 + 12 * s, row, H_LESS, i); hit(bx + bw / 2, y, bw / 2 + 16 * s, row, H_MORE, i); right = bx - 24 * s; } else { const bool wait = g_tab == 4 && g_bind == i; const float mw = w0 * 0.56f, tw = std::min(vw, mw); c.text(right - tw, mid + 8 * s, v, px, 1, wait || (g_edit && g_tab == 5) ? 0xF2D35B : 0xFFFFFF, 1, mw); right -= tw + 24 * s; } }
        c.text(x0 + 16 * s, mid + 8 * s, it.name, px, on, on ? 0xFFFFFF : 0xDCE3FA, 1, right - x0 - 16 * s);
    }
    if (n > room) { const float bh = room * row, k = bh * room / n; c.box(W - 16 * s, y0 + (bh - k) * tp / std::max(1, n - room), 6 * s, k, 3 * s, 0x5B78D8, 0x8A5FE0, 0.9f); }
    const bool nt = now_s() - g_note_t < 5; c.text(x0 + 14 * s, H - 84 * s, nt ? g_note : g_items[at].help, (int)(20 * s), nt, nt ? 0xF2D35B : 0xAEB8DC, 1, w0);
    hint(c, x0 + 14 * s, H - 34 * s, s, g_bind >= 0 ? "Druk op een toets of muisknop|Esc annuleren|Delete geen toets" : g_edit ? "Typ je naam|Enter klaar|Esc annuleren" : g_kbm || !g_in.here ? "Muis klikken en slepen|Pijltjes kiezen en veranderen|Enter aan of uit|Q/E tabblad|Esc terug" : "x aan, uit of standaard|◄► veranderen|L1/R1 tabblad|o terug");
    rsx_mod_panel(c.px.data(), (uint32_t)c.w, (uint32_t)c.h, (int)X, (int)Y);
}
static void paint_fps()
{
    fonts(); uint32_t sw, sh; rsx_mod_screen(&sw, &sh); const float s = sh / 1080.0f; rsx_cfg q; if (!rsx_cfg_get(&q)) { rsx_mod_panel(nullptr, 0, 0, 0, 0); return; } char b[48]; if (q.fg_on) snprintf(b, sizeof b, "%.0f > %.0f fps", q.made, q.shown); else snprintf(b, sizeof b, "%.0f fps", q.made);
    Canvas& c = g_cv; const int px = (int)(22 * s), w = (int)(c.width(b, px, 1) + 26 * s), h = (int)(38 * s); c.reset(w, h); c.box(0, 0, (float)w, (float)h, 9 * s, 0x0A0D1E, 0x0A0D1E, 0.62f); c.text(13 * s, 27 * s, b, px, 1, q.made < 45 ? 0xFFB36B : 0x8DF0B4); rsx_mod_panel(c.px.data(), (uint32_t)w, (uint32_t)h, (int)(sw - w - 24 * s), (int)(24 * s));
}

/* ---- choosing ---- */
static void set_press(uint16_t b, bool again)
{
    if (g_bind >= 0 || g_edit) return; const int dir = b & B_RIGHT ? 1 : b & B_LEFT ? -1 : 0, ver = b & B_DOWN ? 1 : b & B_UP ? -1 : 0; g_dirty = true;
    if (!again && (b & (B_L1 | B_R1))) { g_tab = (g_tab + (b & B_R1 ? 1 : NTAB - 1)) % NTAB; g_items = tab_items(g_tab); return; }
    if (!again && (b & B_O)) { set_close(); return; }
    g_items = tab_items(g_tab); int& at = g_tab_at[g_tab]; const int n = (int)g_items.size(); at = std::max(0, std::min(at, n - 1));
    if (ver) { const int k = at + ver; if (k >= 0 && k < n) at = k; else if (!again) at = (k + n) % n; return; }
    const Item it = g_items[at]; if (dir && it.change) { it.change(dir); return; } if (!again && (b & B_X) && it.go) it.go();
}
static bool inside(const Hit& h, float x, float y) { return x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h; }
static void mouse_menu(const std::vector<InEvent>& ev)        /* the pointer on a panel: both menus */
{
    uint32_t sw, sh; rsx_mod_screen(&sw, &sh); if (!g_in.cw || !g_in.ch || !sw || !sh) return; const float k = std::min(g_in.cw / (float)sw, g_in.ch / (float)sh), x = (g_in.mx - (g_in.cw - sw * k) / 2) / k, y = (g_in.my - (g_in.ch - sh * k) / 2) / k;
    static float lx, ly; const bool moved = x != lx || y != ly; lx = x; ly = y; static int drag = -1; static Hit dh;
    if (!g_in.down[K_LMB]) drag = -1;
    if (drag >= 0 && g_mode == SETTINGS && moved && drag < (int)g_items.size() && g_items[drag].setfrac) { uint32_t w2, h2; rsx_mod_screen(&w2, &h2); const float s = h2 / 1080.0f; const Item it = g_items[drag]; it.setfrac(std::min(1.0f, std::max(0.0f, (x - dh.x - 14 * s) / (dh.w - 28 * s)))); g_dirty = true; return; }
    int& at = g_mode == SETTINGS ? g_tab_at[g_tab] : g_pages.back().at;
    if (moved) for (auto& h : g_hit) if (h.what == H_ROW && inside(h, x, y) && h.i != at && h.i < (int)g_items.size() && !g_items[h.i].head) { at = h.i; if (g_mode == MENU && g_items[at].hover) g_items[at].hover(); g_dirty = true; }
    for (auto& e : ev) { if (!e.down) continue;
        if (e.key == K_WUP || e.key == K_WDOWN) { if (g_mode == SETTINGS) set_press(e.key == K_WUP ? B_UP : B_DOWN, true); else press(e.key == K_WUP ? B_UP : B_DOWN, true); return; }
        if (e.key == K_RMB) { if (g_mode == SETTINGS) set_close(); else press(B_O, false); return; }
        if (e.key != K_LMB) continue; const Hit* b = nullptr; for (auto& h : g_hit) if (inside(h, x, y)) b = &h; if (!b) return; const Hit h = *b; g_dirty = true;
        if (h.what == H_TAB) { g_tab = h.i; g_items = tab_items(g_tab); return; } if (h.what == H_BACK) { set_close(); return; } if (h.what == H_HOME) { go_home(); return; } if (h.what == H_QUIT) { if (g_cfg_dirty) cfg_save(); in_quit(); return; }
        if (h.i >= (int)g_items.size() || g_items[h.i].head) return; at = h.i; const Item it = g_items[h.i];
        if (h.what == H_SLIDE && it.setfrac) { uint32_t w2, h2; rsx_mod_screen(&w2, &h2); const float s = h2 / 1080.0f; drag = h.i; dh = h; it.setfrac(std::min(1.0f, std::max(0.0f, (x - h.x - 14 * s) / (h.w - 28 * s)))); return; }
        if ((h.what == H_LESS || h.what == H_MORE) && it.change) { it.change(h.what == H_MORE ? 1 : -1); return; }
        if (g_mode == SETTINGS) { if (it.sw || !it.change) { if (it.go) it.go(); } return; }
        press(B_X, false); return; }
}

/* ---- keyboard and mouse in the game: every time it asks for the controller ---- */
static bool is(int a, int key) { for (int k : g_cfg.keys[a]) if (k && k == key) return true; return false; }
static double g_until[K_COUNT];                /* a tap shorter than a frame is still a press */
static bool held(int a) { for (int k : g_cfg.keys[a]) if (k > 0 && k < K_COUNT && (g_in.down[k] || now_s() < g_until[k])) return true; return false; }
static void sprint()                         /* held, while always running: half as fast again */
{
    static bool was; const bool on = g_kbm && g_cfg.run && P.ok && g_mode == CLOSED && !S.freecam && !S.noclip && !g_typing && g_in.focus && held(A_SPRINT) && !held(A_WALK) && (held(A_FWD) || held(A_BACK) || held(A_LEFT) || held(A_RIGHT));
    if (on == was) return; was = on; if (on) lua("M.speed(" + num(S.walk * 1.5f) + ")"); else set_walk();
}
static uint32_t cam_ctl()                     /* the camera behind the player: +0x3E0C which way round, +0x3E10 up and down (-0.5 .. 0.5) */
{
    const uint32_t c = vm_read32(0x10500C1Cu); if (c < 0x10000u || c >= 0xE0000000u || !C.ok) return 0; const float y = rf(c + 0x3E0C), p = rf(c + 0x3E10); if (!(std::fabs(y) < 20) || !(std::fabs(p) <= 0.52f)) return 0;
    float d = std::remainder(std::atan2(C.fwd[0], C.fwd[2]) - y - 3.14159265f, 6.2831853f); return std::fabs(d) < 0.25f ? c : 0;            /* not when another camera has the picture */
}
static void kbm(uint16_t* bt, double t, float dt)
{
    static std::vector<InEvent> ev; in_read(&g_in, &ev); if (!g_in.here) return; g_cellpad_keys_elsewhere = 1;
    static uint32_t pulse; static double pulse_t[2]; static bool swallow_click; const bool shift = g_in.down[K_SHIFT] || g_in.down[K_RSHIFT], ctrl = g_in.down[K_CTRL] || g_in.down[K_CTRL | 0x80];
    uint16_t pad = (uint16_t)((bt[2] & 0xFF) | (bt[3] & 0xFF) << 8); if (pad || std::abs(bt[6] - 128) > 60 || std::abs(bt[7] - 128) > 60 || std::abs(bt[4] - 128) > 60 || std::abs(bt[5] - 128) > 60) { if (g_kbm) { g_kbm = false; g_dirty = true; } }
    uint16_t add = 0; bool eaten = false;
    { static bool was = true; if (was && !g_pshome_splash) { was = false; if (g_kbm && g_mode == CLOSED) { g_tip_t = t; g_dirty = true; } } }       /* the first menu: how to choose */
    { static bool told; if (!told && P.ok && C.ok && g_kbm && g_mode == CLOSED) { told = true; g_tip_t = t; g_dirty = true; } }       /* in the first world: now the keys are of use */
    for (size_t n = 0; n < ev.size(); n++) { const InEvent e = ev[n];
        if (e.down && e.key && !g_kbm) { g_kbm = true; g_dirty = true; if (g_tip_t < 0 && !g_pshome_splash) g_tip_t = t; }
        if (g_edit) { eaten = true; if (e.ch) { if (g_edit_s.size() < 16 && e.ch < 127 && (isalnum((int)e.ch) || e.ch == '-' || e.ch == '_')) g_edit_s += (char)e.ch; } else if (e.down && e.key == K_BACK) { if (!g_edit_s.empty()) g_edit_s.pop_back(); } else if (e.down && !e.again && e.key == K_ENTER) { g_edit = false; if (g_edit_s.size() >= 3) { g_cfg.name = g_edit_s; changed(); note("Je nieuwe naam geldt vanaf de volgende start"); } else note("Een naam heeft minstens 3 tekens"); } else if (e.down && e.key == K_ESC) g_edit = false; g_dirty = true; continue; }
        if (g_bind >= 0) { eaten = true; if (!e.down || e.again || !e.key) continue; if ((e.key != K_ESC || g_bind == A_MENU) && (e.key != K_LMB || g_bind == A_CROSS)) { if (e.key == K_DEL) { if (g_bind != A_MENU) memset(g_cfg.keys[g_bind], 0, sizeof g_cfg.keys[0]); } else { for (auto& a : g_cfg.keys) for (int& k : a) if (k == e.key) k = 0; for (auto& a : g_cfg.keys) if (!a[0]) { a[0] = a[1]; a[1] = a[2]; a[2] = 0; } g_cfg.keys[g_bind][0] = e.key; g_cfg.keys[g_bind][1] = g_cfg.keys[g_bind][2] = 0; } if (!g_cfg.keys[A_MENU][0]) g_cfg.keys[A_MENU][0] = K_ESC; changed(); } g_bind = -1; g_dirty = true; swallow_click = true; continue; }
        if (g_typing) { eaten = true; g_dirty = true; if (e.key && e.down && !e.again) g_say_skip = false; if (e.ch) { if (!g_say_skip) chat_char(e.ch); } else if (e.down && e.key == K_BACK) { while (!g_say.empty() && (g_say.back() & 0xC0) == 0x80) g_say.pop_back(); if (!g_say.empty()) g_say.pop_back(); } else if (e.down && !e.again && e.key == K_ENTER) chat_send(); else if (e.down && e.key == K_ESC) g_typing = false; continue; }
        if (!e.down || e.again || !e.key) continue;
        if (is(A_MENU, e.key)) { if (g_mode == SETTINGS) set_close(); else if (g_mode == MENU || g_mode == CLOSED) { if (g_mode == MENU && g_pages.size() > 1) press(B_O, false); else if (g_mode == MENU) close_menu(); else set_open(); } else press(B_O, false); eaten = true; continue; }
        if (is(A_MOD, e.key)) { if (g_mode == SETTINGS) { set_close(); if (g_mode == CLOSED) open_menu(); } else if (g_mode == CLOSED) open_menu(); else { if (g_mode == MODELS) leave_models(); close_menu(); } eaten = true; continue; }
        if (is(A_FREECAM, e.key) && (g_mode == CLOSED || g_mode == MENU)) { set_freecam(!S.freecam); g_rebuild = true; continue; }
        if (is(A_START, e.key) && g_mode == CLOSED) { static int times; if (S.freecam) { go_home(); eaten = true; continue; } g_tip_t = -5; if (P.ok && times++ < 3) g_in_home = t + 14; g_dirty = true; }
        if (is(A_CHAT, e.key) && g_mode == CLOSED && P.ok && !S.freecam) { chat_open(); g_say_skip = true; eaten = true; continue; }
        if (g_mode == CLOSED) { if (e.key != K_WUP && e.key != K_WDOWN) g_until[e.key] = t + 0.09; for (int k = 0; k < 2; k++) if (e.key == (k ? K_WDOWN : K_WUP)) { if (S.freecam) S.camspeed = std::min(80.0f, std::max(0.5f, S.camspeed * (k ? 0.87f : 1.15f))); else for (int a = 0; a < A_COUNT; a++) if (is(a, e.key)) { pulse |= 1u << a; pulse_t[k] = t + 0.07; } g_dirty = true; } if (e.key == K_LMB && !g_in.captured) swallow_click = true; }
    }
    if (!g_in.down[K_LMB]) swallow_click = false;
    if (t > pulse_t[0] && t > pulse_t[1]) pulse = 0;
    static bool after; if (eaten) after = true; else if (after) { bool any = false; for (bool b : g_in.down) any |= b; if (!any) after = false; }            /* what a menu took is not for the game until it is let go */
    const bool panel = g_mode == MENU || g_mode == SETTINGS; if (panel) mouse_menu(ev);
    /* the pointer: ours while playing with it, yours in a menu */
    static double seen_t; static int px, py; if (g_in.mx != px || g_in.my != py) { px = g_in.mx; py = g_in.my; seen_t = t; }
    static bool play; if (!g_in.focus || panel || g_typing) play = play && g_in.focus; else if (g_kbm) play = true;
    in_capture(g_cfg.mouse && g_in.focus && !panel && play && g_kbm); in_pointer(panel || t - seen_t < 2.5);
    if (g_typing || g_edit || g_bind >= 0 || !g_in.focus) return;
    auto put = [&](uint16_t b) { add |= b; };
    if (g_mode != CLOSED) {
        if (!after) { if (g_in.down[K_UP]) put(B_UP); if (g_in.down[K_DOWN]) put(B_DOWN); if (g_in.down[K_LEFT]) put(B_LEFT); if (g_in.down[K_RIGHT]) put(B_RIGHT); if (g_in.down[K_ENTER] || g_in.down[K_SPACE]) put(B_X); if (g_in.down[K_BACK]) put(B_O); if (g_in.down[0x10] || g_in.down[K_PGUP]) put(B_L1); if (g_in.down[0x12] || g_in.down[K_PGDN]) put(B_R1); if (g_in.down[0x21]) put(B_SQ); if (g_in.down[0x13]) put(B_TRI); if (g_mode != MENU && g_mode != SETTINGS) { if (g_in.down[K_CTRL]) put(B_L2); if (g_in.down[K_SHIFT]) put(B_R2); } }
    } else {
        static const uint16_t bit[][2] = { { A_CROSS, B_X }, { A_CIRCLE, B_O }, { A_SQUARE, B_SQ }, { A_TRIANGLE, B_TRI }, { A_L1, B_L1 }, { A_R1, B_R1 }, { A_L2, B_L2 }, { A_R2, B_R2 }, { A_L3, 2 }, { A_R3, 4 }, { A_START, B_START }, { A_SELECT, B_SELECT }, { A_DUP, B_UP }, { A_DDOWN, B_DOWN }, { A_DLEFT, B_LEFT }, { A_DRIGHT, B_RIGHT } };
        if (!after) for (auto& b : bit) if ((held(b[0]) || (pulse >> b[0] & 1)) && !(swallow_click && is(b[0], K_LMB)) && !(S.freecam && (is(b[0], K_LMB) || is(b[0], K_SPACE) || is(b[0], K_CTRL)))) put(b[1]);
        if (S.freecam) { if (g_in.down[K_SPACE]) put(B_R2); if (g_in.down[K_CTRL]) put(B_L2); }
    }
    if (!after && g_mode != SETTINGS && g_mode != MENU) {
        const int x = held(A_RIGHT) - held(A_LEFT), y = held(A_BACK) - held(A_FWD); const bool slow = (held(A_WALK) || (!g_cfg.run && !held(A_SPRINT))) && !S.freecam; const float a = slow ? 72 : 127.5f, l = x && y && slow ? 0.75f : 1;
        if (x || y) { bt[6] = (uint16_t)std::min(255.0f, std::max(0.0f, 128 + x * a * l)); bt[7] = (uint16_t)std::min(255.0f, std::max(0.0f, 128 + y * a * l)); }
    }
    bt[2] |= add & 0xFF; bt[3] |= add >> 8; static const uint16_t pb[12] = { B_RIGHT, B_LEFT, B_UP, B_DOWN, B_TRI, B_O, B_X, B_SQ, B_L1, B_R1, B_L2, B_R2 }; for (int i = 0; i < 12; i++) if (add & pb[i]) bt[8 + i] = 255;
    /* looking round: the camera turns as far as the hand went, at once; where the game has another camera, the mouse is the right stick */
    if (!g_in.captured || (!g_in.dx && !g_in.dy)) { static float vx, vy; (void)vx; (void)vy; return; }
    const float k = 0.0024f * g_cfg.sens, dx = g_in.dx * k, dy = g_in.dy * k * (g_cfg.invy ? -1 : 1);
    if (g_mode == MODELS) { g_mv_yaw += dx; g_mv_pitch = std::min(1.45f, std::max(-1.45f, g_mv_pitch - dy)); return; }
    if (S.freecam) { S.yaw -= dx; S.pitch = std::min(1.5f, std::max(-1.5f, S.pitch - dy)); return; }
    if (const uint32_t c = cam_ctl()) { wf(c + 0x3E0C, std::remainder(rf(c + 0x3E0C) - dx, 6.2831853f)); const float q = std::min(0.5f, std::max(-0.5f, rf(c + 0x3E10) + dy * 0.8f)); wf(c + 0x3E10, q); wf(c + 0x3E08, q); return; }
    const float f = 60 / std::max(0.004f, dt); bt[4] = (uint16_t)std::min(255.0f, std::max(0.0f, 128 + dx * f)); bt[5] = (uint16_t)std::min(255.0f, std::max(0.0f, 128 + dy * f));
}
void cfg_flush() { g_cellaudio_volume = 0; if (g_cfg_dirty) { g_cfg_dirty = false; cfg_save(); } g_pshome_closing = true; }      /* the window is being closed */
static void settings_frame(double t)
{
    if (g_pshome_closing) return;
    static double t0; static bool first; if (!first) { rsx_cfg r; if (rsx_cfg_get(&r)) { first = true; if (cfg_known()) { const float keep[8] = { g_cfg.fxp[0], g_cfg.fxp[1], g_cfg.fxp[2], g_cfg.fxp[3], g_cfg.fxp[4], g_cfg.fxp[5], g_cfg.fxp[6], g_cfg.fxp[7] }; (void)keep; cfg_light(); } cfg_tone(); cfg_pull(); } }
    if (t - t0 > 0.5) { t0 = t; if (first) { cfg_pull(); cfg_tone(); } if (g_cfg_dirty && t - g_cfg_t > 2) { g_cfg_dirty = false; cfg_save(); } if (g_mode == SETTINGS) g_dirty = true; }
}
