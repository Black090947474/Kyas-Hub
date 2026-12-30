# Kyas Hub

GoldHEN plugin for Rocket League (PS4): a rule-based bot with a drawn menu and a match logger.

## Status

Builds, and passes its PC tests (engine calibration against 200 synthetic memory layouts, bot
logic, controls). **Not confirmed on a console yet.** The overlay approach comes from Vanta.prx,
where the drawn menu was not confirmed either; notifications replace the menu if drawing fails.

## Install

Copy `kyas_hub.sprx` to `/data/GoldHEN/plugins/` and add it to `/data/GoldHEN/plugins.ini`:

```ini
[default]
/data/GoldHEN/plugins/kyas_hub.sprx
```

In games other than Rocket League it stays off and says so once. To avoid that, use a section with
your Rocket League title ID instead of `[default]`.

## Controls

| Input | Effect |
|---|---|
| L3+R3 | menu |
| L3+D-pad up | bot on/off without the menu |
| D-pad, X, L1/R1, O | move and change, select, switch tab, close |

The bot always starts switched off and expects the default Rocket League controls. Your own input
takes over from it for the set pause length.

## Files in /data/KyasHub

- `status.txt`: what was found in the running game. Send this one when something does not work.
- `kyas_datalog.txt`: match snapshots, when logging is on.

## How it works

No game offsets are hardcoded. `reflect.cpp` finds the engine's name and object tables and derives
each structure offset from known relations between UE3 classes; a failed step is named in
`status.txt`. `ue3.cpp` reads the match, `planner.cpp` picks an action, `mechanics.cpp` and
`aerial.cpp` carry it out, `pad.cpp` puts the result into the game's controller reads.

## Build

Needs clang, lld, [OpenOrbis v0.5.2](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases)
and a built [GoldHEN_Plugins_SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK).

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
make test && make
```

GitHub Actions does the same on every push; the plugin is attached to the run as `kyas_hub`.
