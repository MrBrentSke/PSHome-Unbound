![PlayStation Home: Unbound](docs/logo.png)

# PlayStation Home: Unbound

An unofficial, work-in-progress native PC port of *PlayStation Home* (PlayStation 3, 2008–2015), by **MrBrenske**, built together with Claude (AI).
It uses static recompilation with [ps3recomp](https://github.com/sp00nznet/ps3recomp): the game's own code is translated to PC code, so no emulator runs while you play.

> **There is no game in here.** No game code, no game files and no keys, also not in the download.
> You need your own copy of PlayStation Home. Please don't ask for or share game files here.

## How to play

You need Windows 10 or 11 (64-bit), a processor with AVX2 (most PCs since 2014), a graphics card with Vulkan and up-to-date drivers, 4 GB of free space,
and your own copy of **PlayStation Home 1.87 (NPIA00005)**, as a folder that has `USRDIR` in it.

**Your copy must have been online once**, for example in RPCS3 with Home Headquarters, until you stood in a world. Home keeps its list of objects from that time, and
it can't start without it. The launcher checks this.

1. Download `PSHome-Unbound-…-Windows-x64.zip` from **[Releases](../../releases)** and unpack it in a normal folder, such as Documents.
2. Start **Unbound Launcher.exe** and choose the folder of your copy. Your own files are only read, never changed.
   If the code in it is still encrypted (`EBOOT.BIN`), the free program [RPCS3](https://rpcs3.net) opens it: the launcher uses the one on your PC, or, when you
   say yes, gets it from [its makers](https://github.com/RPCS3/rpcs3-binaries-win/releases) and removes it again afterwards.
3. Click **Build game**. Your PC now builds the game from your own copy. This happens once and takes between ten minutes and an hour.
4. Click **Play**. The first time, the launcher asks if it may get the worlds (see below).

`recomplauncher.json` in the download lets [RecompLauncher](https://recomplauncher.com) set the game up and start it for you.

Don't share the `PSHome.exe` that comes out: it holds the game's own code.

### Where do the worlds come from?

Most of Home never was on the console: it came from Sony's servers, which closed in 2015. The fans of [Home Headquarters](https://homeheadquarters.net) keep the
worlds online. When you say yes, the game gets a world from their server the first time you go there, once, and keeps it on your PC. Without their start page Home can't start, so
saying no means you can't play yet. This project does not belong to Home Headquarters. Please be kind to their server.

There are no accounts, and you are alone in Home: **this version has no multiplayer**.

### Which copies work?

Only the 1.87 client (NPIA00005) whose `EBOOT.elf` has this SHA-256:

`4243b114c543b4a0def30e5ed427df5b5b0b21aa09292e1cf420ab64773a11b5`

Every version has different code and needs its own work.

## What works

- Walking around, your apartment, changing clothes, and many public worlds and arcade games
- Keyboard and mouse or a controller (Xbox, PS4 and PS5, by cable or Bluetooth), every key can be changed
- The chat window, quick chat, gestures, and typing a message
- FSR 3.1 upscaling and frame generation, any resolution, full screen
- Modern lighting: soft shadows, bounce light, glow, reflections (F4)
- A settings screen (Esc), and a mod menu with free camera, object spawner, dances and filters (F1), in English and Dutch

| Key | |
|---|---|
| W A S D, mouse | move, look |
| Shift / Alt | sprint / walk slowly (hold) |
| Space / right mouse button | cross / circle |
| T or R (triangle) | type a chat message |
| Q / E (L1 / R1) | quick chat / gestures and dances |
| Arrow up | chat window; there F (square) is Options |
| Tab or M | the menu of Home: other worlds, clothes, your apartment |
| Esc | settings |
| F1 / F3 | mod menu / free camera |
| F4 / F5 / F8 | modern lighting / frame generation / smoothing |

## Known problems

- No multiplayer, no other people.
- Not every world was tested. Some may look wrong or stop the game.
- The first visit to a world can stutter while it is downloaded and prepared.
- Typing in the chat needs a keyboard, also when you play with a controller. PS4 and PS5 controllers do not vibrate yet.
- Button icons always show PlayStation buttons.

Something wrong? Open an [issue](../../issues) with your `log.txt` and what you did. Never post game files.

## What is in here

| Folder | Contents |
|---|---|
| `port/` | Everything written for this game: startup, input, menus, lighting controls, the built-in lobby |
| `patches/` | Our changes to ps3recomp (graphics, sound, video, speed) |
| `builder/` | Builds the game from the player's own copy |
| `launcher/` | The Windows launcher; `launcher/build.sh` builds it with mingw-w64 |

## Building

Players don't need this: the launcher does it all. For developers:

- Get [ps3recomp](https://github.com/sp00nznet/ps3recomp) at commit `e85647a33ce5f9391788f0e3f52ab395a7fe6a89` and apply `patches/ps3recomp.patch`.
- `builder/build_game.py` goes from `EBOOT.elf` to `PSHome.exe`: it checks the file, translates the PowerPC and SPU code, compiles the result and links it with our own code.
- `builder/make_kit.sh` puts together the kit that the launcher needs, and `builder/make_release.sh` makes the zip. `builder/check_kit.py` looks for pieces of the game in it.
- To work on the port itself: translate your own game with `build_game.py --keep`, put its `ppu` output in `recompiled/` and its `spu` output in `port/spu/`, and build `port/` with CMake.

The translated code is derived from the game. **Never commit it.** The `.gitignore` blocks the usual names. Comments in the code are partly in Dutch.

## Licence

Our own code is under the MIT licence, see `LICENSE`. Other parts are listed in `THIRD_PARTY.md`.

*PlayStation Home* is the property of Sony Interactive Entertainment. "PlayStation" is a trademark of Sony Interactive Entertainment.
This project is not affiliated with or endorsed by Sony.
