# Kyas Hub

PS4 Rocket League Bot — GoldHEN SPRX Plugin (UE3/Orbis)

## Features

- **Rule-based bot** with utility scoring (10 actions: chase, shoot, clear, rotate, shadow, demo, aerial, kickoff, get boost)
- **Ball physics prediction** (120Hz sim, 3-second lookahead, arena collision)
- **PID aerial controller** (3-axis pitch/yaw/roll)
- **Advanced mechanics**: Speed Flip, Wave Dash, Air Dribble, Flip Reset detection
- **ImGui overlay menu** (L3+R3 toggle)
- **UE3 engine reflection** (GNames/GObjects runtime scan, property chain walking)
- **Splitscreen support** (scePad hooks for P2/P3)
- **Item Changer** (client-side cosmetics)
- **120 FPS unlock** (PS4 Pro)
- **Data Logger** (structured match snapshots to file)
- **Profile system** (4 config slots)

## Build

Requires [OpenOrbis SDK](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain).

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis
make
```

Output: `kyas-hub.sprx`

## Install

1. Copy `kyas-hub.sprx` to `/data/GoldHEN/plugins/` on PS4
2. Add to `/data/GoldHEN/plugins.ini`:
   ```
   /data/GoldHEN/plugins/kyas-hub.sprx
   ```
3. Reboot — plugin loads automatically with Rocket League

## Config

- Main config: `/data/GoldHEN/kyas_cfg.bin`
- Profiles: `/data/GoldHEN/kyas_profile_N.bin`
- Data log: `/data/KyasHub/kyas_datalog.txt`
- UE3 debug: `/data/KyasHub/ue3.log`

## Architecture

```
main.cpp          — GoldHEN entry, worker thread (UE3 tick + bot tick)
ue3.cpp           — UE3 reflection: GNames, GObjects, class/property discovery
bot.cpp           — Decision engine, mechanics dispatcher
planner.cpp       — Utility-based action scoring
physics.cpp       — Ball trajectory simulation
aerial.cpp        — PID aerial controller
mechanics.cpp     — Speed flip, wave dash, air dribble, flip reset
overlay.cpp       — GNM/VideoOut hooks for ImGui rendering
pad.cpp           — scePad hooks for input injection + splitscreen
menu.cpp          — ImGui tabbed menu system
config.cpp        — Binary config serialization + profiles
features.cpp      — 120 FPS unlock, item changer framework
datalog.cpp       — Match state logger for analysis
```

## License

Private.
