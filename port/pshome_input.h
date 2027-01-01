/* pshome_input.h -- keyboard and mouse of the PC, and the settings that are kept (pshome_input.cpp). */
#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct ppu_context;

/* A key is its place on the keyboard (scan code; +0x80 for the second group), so
 * W A S D is the same four keys on AZERTY. The mouse follows at 256. */
enum { K_ESC = 0x01, K_BACK = 0x0E, K_TAB = 0x0F, K_ENTER = 0x1C, K_CTRL = 0x1D, K_SHIFT = 0x2A, K_RSHIFT = 0x36, K_ALT = 0x38, K_SPACE = 0x39, K_F1 = 0x3B, K_F2 = 0x3C, K_F3 = 0x3D, K_F12 = 0x58,
       K_UP = 0xC8, K_LEFT = 0xCB, K_RIGHT = 0xCD, K_DOWN = 0xD0, K_PGUP = 0xC9, K_PGDN = 0xD1, K_DEL = 0xD3, K_HOME = 0xC7, K_END = 0xCF,
       K_LMB = 256, K_RMB, K_MMB, K_MB4, K_MB5, K_WUP, K_WDOWN, K_COUNT };
struct InEvent { int key; bool down, again; uint32_t ch; };      /* ch: a character typed (key = 0) */
struct InState { bool down[K_COUNT]; int dx, dy; int mx, my, cw, ch; bool focus, captured, here; };   /* dx, dy: since the last read; mx, my in the window's own points */
void in_read(InState* s, std::vector<InEvent>* ev);              /* once a frame, on the game's thread */
void in_capture(bool on);                                        /* hide the pointer and keep it */
void in_pointer(bool seen);                                      /* not captured: show it at all? */
std::string in_key_name(int key);
void in_quit();                                                  /* as the window's cross */

/* the game's own keyboard (chat) */
void kb_char(uint32_t ch); void kb_key(int key, bool shift, bool ctrl);

enum Act { A_FWD, A_BACK, A_LEFT, A_RIGHT, A_WALK, A_CROSS, A_CIRCLE, A_SQUARE, A_TRIANGLE, A_L1, A_R1, A_L2, A_R2, A_L3, A_R3, A_START, A_SELECT, A_DUP, A_DDOWN, A_DLEFT, A_DRIGHT, A_CHAT, A_MENU, A_MOD, A_FREECAM, A_SPRINT, A_COUNT };
struct Cfg {
    int fullscreen = 0, res = 0, autoq = 1, extra = 1, fps = -1, aa = 2, fg = -1, sharpen = 35, aniso = 16, showfps = 0; float fov = 1;
    int fx = 1; float fxp[8] = { .85f, .9f, .7f, .9f, .85f, .7f, .4f, 1.15f }; float bright = 1, contrast = 1, sat = 1;
    int volume = 100, mute_back = 0;
    int mouse = 1, invy = 0, pad_invy = 0, run = 1; float sens = 1;
    int keys[A_COUNT][3];
    std::string name; int download = 1, lang = 0;            /* lang: 0 as Windows, 1 Dutch, 2 English */
};
extern Cfg g_cfg;
extern const char* const ACT_NAME[A_COUNT];
void cfg_default_keys(Cfg& c);
void cfg_boot();                 /* before anything else: the file, and what the rest of the program reads at its start */
void cfg_save();
void cfg_flush();                /* the window closes: keep what was changed, and be quiet */
std::string tr(const std::string& s); bool cfg_english();       /* pshome_taal.cpp */
bool cfg_known();                /* there is a file of an earlier time */
