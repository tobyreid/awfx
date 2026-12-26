# awfx

awfx controls the AlienFX lights on the Alienware AW3418DW monitor (the 34-inch ultrawide from 2018) without Alienware Command Center or Dell's AlienFX driver. It talks to the lighting controller inside the monitor over USB, and comes with a command-line tool, a replacement `LightFX.dll` for games that use Dell's lighting API, and a PAYDAY 2 mod.

## What is in the repository

| Path | Contents |
| --- | --- |
| `cli\` | The `awfx` command-line tool and pipe server (.NET 10, Windows only) |
| `lightfx\` | Replacement `LightFX.dll` (C), a test program `lfxtest.c` and `build.cmd` |
| `payday2-mod\AWFX Lights\` | PAYDAY 2 SuperBLT mod |

## Requirements

- An Alienware AW3418DW monitor, with its USB upstream cable connected to the PC. A DisplayPort cable alone is not enough.
- Windows 10 or 11.
- The .NET 10 SDK to build `awfx`.
- To build `LightFX.dll`: Visual Studio 2022 with the C++ tools.
- For the PAYDAY 2 mod: [SuperBLT](https://superblt.znix.xyz).

## Build and use awfx

From the repository root:

```powershell
dotnet build cli -c Release
cd cli\bin\Release\net10.0-windows
.\awfx.exe info
```

`info` finds the USB bridge and asks the lighting controller for its model name, which should be `AW3418DW`. Running `awfx` with no arguments, or with `--help`, prints the usage text.

```powershell
.\awfx.exe color 00c8ff                      # steady colour, all lights
.\awfx.exe color orange --brightness 40      # dimmed
.\awfx.exe color red --zones logo,front      # rear logo and front downlight only
.\awfx.exe pulse purple                      # pulsing colour
.\awfx.exe morph red blue                    # fade between two colours
.\awfx.exe morph red blue --tempo 12         # faster fade
.\awfx.exe off                               # all lights off
.\awfx.exe off --zones power                 # power button light off
```

| Option | Values | Default |
| --- | --- | --- |
| `--zones` | `all`, or a comma-separated list of `logo`, `front`, `power` or zone numbers | `all` |
| `--brightness` | 0 to 100 | 100 |
| `--tempo` | 0 to 255; sets the morph duration (higher is slower). It is also sent with `pulse`, with no visible effect | 30 |
| `--verbose`, `-v` | Print the HID reports | off |

A colour is six hex digits (`rrggbb`) or one of `red`, `green`, `blue`, `cyan`, `magenta`, `yellow`, `white`, `orange`, `purple`, `black`. `colour` is accepted as well as `color`.

### Server mode

```powershell
.\awfx.exe serve
```

`serve` keeps running and reads commands, one per line, from the named pipe `\\.\pipe\awfx`. A line is what you would type after `awfx`, for example `color ff0000 --zones front`. It prints each command it receives. Press Ctrl+C to stop it. Only one `awfx serve` can run at a time. The PAYDAY 2 mod depends on it.

### Raw and read

These are for exploring the protocol.

```powershell
.\awfx.exe raw 04 01 ff 00 00    # send these bytes to the controller: rear logo red
.\awfx.exe read F2 15            # select register F2, read 15 bytes (model name)
.\awfx.exe read F1 8             # 8 status bytes, meaning unknown
```

`raw` sends whatever you give it, so take care with bytes you do not understand.

### Exit codes

0 success, 1 bad command or option, 2 lighting bridge not found, 3 device I/O failed or (for `info`) no answer from the controller.

## Zones

Zones are a bit mask: zone n is bit n-1.

| Zone | Name | Bit | Light |
| --- | --- | --- | --- |
| 1 | `logo` | `01` | Rear Alienware logo |
| 2 | none | `02` | Lights nothing on the test monitor, which is on a VESA arm. Probably the light on the original stand (unverified) |
| 3 | `front` | `04` | Lower front downlight |
| 4 | `power` | `08` | Power button |

## LightFX.dll

`lightfx\LightFX.c` implements Dell's LightFX 2.0 game API and drives the monitor directly. A game that loads `LightFX.dll` from its own folder gets this copy.

It has been tested only with the included `lfxtest` program, not with a real game. Few current games still use LightFX. The current 64-bit build of PAYDAY 2 contains no LightFX references at all, which is why there is a separate mod for it.

### Build

`build.cmd` has the path to `vcvarsall.bat` for Visual Studio 2022 Professional written into it. For another edition, edit the `set "VCVARS=..."` line first.

```powershell
.\lightfx\build.cmd
```

This produces `LightFX.dll` and `lfxtest.exe` in `lightfx\out\x64` and `lightfx\out\x86`. To test, run `lfxtest.exe` from its output folder. It sets the lights green, then fades between red and blue, then sets them to red.

```powershell
.\lightfx\out\x64\lfxtest.exe
```

### Use

Copy the DLL that matches the game's bitness (x64 or x86) into the folder that holds the game's executable.

To get a log, set the environment variable `AWFX_LOG` to a file path before starting the game. The log records initialisation, release and failed writes, not every API call.

## PAYDAY 2 mod

The mod changes the lights according to what is happening in the game. The game's Lua can only do plain file I/O, and the C runtime refuses to open the HID device directly, so the mod writes one-line commands to the named pipe that `awfx serve` listens on.

It has been confirmed working in game (menu and heists) with SuperBLT on the December 2026 game build. Not every scene below has been individually confirmed.

### Install

1. Install [SuperBLT](https://superblt.znix.xyz).
2. Copy the `AWFX Lights` folder into the game's `mods` folder, by default `C:\Program Files (x86)\Steam\steamapps\common\PAYDAY 2\mods`.
3. Start `awfx serve`, then start the game.

```powershell
Copy-Item -Recurse ".\payday2-mod\AWFX Lights" "C:\Program Files (x86)\Steam\steamapps\common\PAYDAY 2\mods\"
```

### Scenes

| Situation | Scene | Lights |
| --- | --- | --- |
| Main menu | `menu` | Steady blue (`0064ff`) |
| Loading | `loading` | The same blue at 40% brightness |
| Stealth, while undetected | `stealth` | Steady white at 60% |
| Between assaults | `control` | Steady amber (`ff7800`) |
| Police assault | `assault` | Fast red and blue morph, tempo 12 |
| Point of no return | `ponr` | Red pulse |
| Downed | `downed` | Slow red throb, tempo 45 |
| Tased | `tased` | Fast blue and white flicker, tempo 3 |
| Cuffed | `cuffed` | Steady purple (`8000ff`) |
| Game closing | `quit` | Steady red, left on after the game exits |

Downed, tased and cuffed take priority over the point-of-no-return timer, which takes priority over the heist scenes.

The mod controls the rear logo and front downlight only. To change colours, edit the `scenes` table in `awfx.lua`; to include the power button, add `,power` to `zones` above it. Each scene is an `awfx` command without the `--zones` option.

### Start the server at logon

This registers a scheduled task called `awfx serve` that runs the server with no window. Replace the path with the location of your built `awfx.exe`, and keep the other files in that folder alongside it.

```powershell
$awfx = 'C:\path\to\awfx.exe'
$action = New-ScheduledTaskAction -Execute 'conhost.exe' -Argument "--headless `"$awfx`" serve"
$trigger = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
$settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
Register-ScheduledTask -TaskName 'awfx serve' -Action $action -Trigger $trigger -Settings $settings
Start-ScheduledTask -TaskName 'awfx serve'
```

To remove it:

```powershell
Unregister-ScheduledTask -TaskName 'awfx serve'
Stop-Process -Name awfx
```

### Troubleshooting

- **Lights do not react.** Check that `.\awfx.exe info` reports the model and that `awfx serve` is running. To watch the commands arrive, stop any hidden copy (`Stop-Process -Name awfx`) and run `.\awfx.exe serve` in a terminal.
- **`awfx serve is already running`.** A copy is already running, possibly the hidden one from the scheduled task.
- **The mod's log says `[AWFX] awfx serve is not running`.** Start the server. The mod tries again at the next scene change. SuperBLT writes its logs to `mods\logs`.
- **SuperBLT stops loading after a game update** (no new file in `mods\logs`). Update SuperBLT's `WSOCK32.dll`.

## How it works

The monitor's built-in USB hub exposes a Microchip "Hub Controller" HID device (VID `0424`, PID `274A`), which is a USB-to-I2C bridge. The lighting controller is an I2C device at address `0x48` behind it. Standard DDC/CI over DisplayPort does not respond on this monitor, and nothing answers at the DDC address `0x37` on the bridge either.

The protocol was worked out by reading Dell's own driver binaries (`AlienFX64_VID_0424&PID_274A.dll` and `USBtoI2C_PID274A.dll`, from "Alienware Gaming Monitor AlienFX Driver").

Bridge HID reports are 65 bytes, padded with `FF`:

```text
write:  00 92 <addr> <len> 00 <data...>
read:   00 93 <addr> <len, 4 bytes little-endian>
reply:  00 94 <addr> <len> 00 <data...>
```

Lighting commands, sent as I2C data to `0x48`:

```text
04 <zones> R G B                           steady colour
02 <zones> R G B 1E                        pulse
01 <zones> R G B R2 G2 B2 <t1> <t2> FF FF  morph between two colours
F2                                         then read 15 bytes: model name
F1                                         then read 8 status bytes (meaning unknown)
```

There is no separate brightness value; brightness is applied by scaling R, G and B.

Timing, from testing:

- Pulse: the trailing byte has no visible effect (1, 30 and 200 look the same). The pulse speed seems to be fixed by the monitor.
- Morph, `t1`: the duration of each colour change, roughly 16 ms per unit. 1 is almost a blink and 255 is about 4 seconds. Dell's driver always sends 30 (`0x1E`).
- Morph, `t2`: Dell's driver sends 100 (`0x64`). 1 made the fade extremely slow and 255 was slower than 100, so treat 100 as the normal value. Its exact meaning is not understood. `--tempo` sets only `t1`.

## Limitations and untested things

- Only the AW3418DW has been tested. Dell's driver registry also lists PID `274B` (AW3418HW) and `274C` (AW2518H) as sibling devices. They may use the same commands, but they are untested and `awfx` looks only for `274A`.
- Newer Alienware monitors use a different, DDC-wrapped protocol ("API v6"), documented by the alienfx-tools project. It does not work on the AW3418DW. If you have another model, look there.
- Whether a colour survives the monitor being power-cycled has not been tested.
- `LightFX.dll` has not been tested with a real game.

## Acknowledgements

[alienfx-tools](https://github.com/T-Troll/alienfx-tools) by T-Troll, for the bridge-based approach on newer monitor models.

## Licence

MIT. See [LICENSE](LICENSE).

## Disclaimer

This project is not affiliated with or endorsed by Dell or Alienware. It sends commands to your monitor's hardware, and you use it at your own risk.
