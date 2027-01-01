#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct ppu_context;
/* A piece of script in an environment of the game's; only while pshome_lua_enter() has the main thread. */
bool pshome_lua_run(ppu_context* c, uint32_t env, const char* text, std::string* out);
int  pshome_lua_libs(ppu_context* c, uint32_t env, const char* only = nullptr, std::string* names = nullptr);
struct pshome_snd_name { std::string name; int index; };
struct pshome_snd_bank { uint32_t addr; int count; std::string hint; };
std::vector<pshome_snd_bank> pshome_snd_banks(void);
std::vector<pshome_snd_name> pshome_snd_list(uint32_t bank);
bool pshome_snd_play(uint32_t bank, int index);
bool pshome_chat_asked(ppu_context* c);       /* triangle was pressed: Home wants something typed */
void pshome_chat_say(ppu_context* c, const char* text);
