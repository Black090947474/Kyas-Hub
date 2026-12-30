# Kyas Hub

GoldHEN plugin for Rocket League (PS4): a rule-based bot with a drawn menu and a match logger.

## Status

Loading, the menu keys and switching the bot on work on a console. **Driving is not confirmed
there yet.** The bot itself is tuned and measured in RocketSim, with an arena rebuilt from its
dimensions and one frame of input delay, 1v1 only. 3.1 against 3.0.2 in that simulation:

| Test | 3.0.2 | 3.1.0 |
|---|---|---|
| Goals from 300 rolling balls, 15 s each | 43 | 241 |
| Goals from 300 high balls | 25 | 180 |
| 300 shots on its goal kept out | 4 | 106 |
| 40 minutes against each other | 8 | 81 |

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
| L3+D-pad down | send a log now |
| D-pad, X, L1/R1, O | move and change, select, switch tab, close |

The bot always starts switched off and expects the default Rocket League controls. Your own input
takes over from it for the set pause length.

## Files in /data/KyasHub

- `status.txt`: what was found in the running game. Send this one when something does not work.

## Sending logs

Off unless you ask for it: L3+D-pad down sends one log, the menu switch "Send logs by itself"
sends one every few minutes while the bot is on, at most ten per game start. A notification shows
the result. A log is the content of `status.txt`: title ID and version, loaded modules, engine
offsets, and positions and inputs of the last 150 seconds. No player names. It goes to
`cloudflare/worker.js` on the author's account and is deleted after about 14 days.

## More files

- `kyas_datalog.txt`: match snapshots, when logging is on.

## How it works

No game offsets are hardcoded. `reflect.cpp` finds the engine's name and object tables and derives
each structure offset from known relations between UE3 classes; a failed step is named in
`status.txt`. `ue3.cpp` reads the match, `predict.cpp` simulates the ball, `bot.cpp` finds a
contact and drives, jumps or flies there, `pad.cpp` puts the result into the game's controller reads.

## Build

Needs clang, lld, [OpenOrbis v0.5.2](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases)
and a built [GoldHEN_Plugins_SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK).

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
make test && make
```

GitHub Actions does the same on every push; the plugin is attached to the run as `kyas_hub`.
