# Conviction Link

Play **Tom Clancy's Splinter Cell: Conviction** co-op on PC over the internet, without Ubisoft's servers and without a VPN.

One player presses **HOST** and gets a short code like `TIGER-4821`. The other types it in. The two PCs connect
directly, and each game finds the other through its own LAN menu.

**This is an early test.** What we know so far (December 2026, Steam version):

- Two players in two homes finished a full co-op mission over it, at the game's normal 30 fps.
- On an earlier try, with the other player hosting, the joiner's game froze while the mission loaded. We don't know why yet.
- The Ubisoft Connect version and mixed versions are untested.

You need your own copy of the game. There are no game files here, and nothing that gets around ownership checks or unlocks DLC.

## How it works

- `link/`: the Conviction Link window. It carries the game's UDP traffic between the two PCs with
  [libjuice](https://github.com/paullouisageneau/libjuice) (ICE), encrypted with AES-256-GCM. The partner appears to
  the game at `127.77.0.2`. Only the game's own ports can be reached.
- `server/`: swaps the two players' connection details for a short code (a Cloudflare Worker). It holds them in memory
  for 15 minutes at most and never sees game traffic. A relay (Cloudflare TURN) is built in but switched off.
- `patches/`: small changes to [sccmods](https://github.com/sccmods)' LAN CO-OP and LIVE SETTINGS & CO-OP SYNC mods, so
  they look for the partner through the link. They also fix a Steam problem where Ubisoft's launcher inherits
  the sync mod's port and keeps it.
- `mods/`: **experimental** higher co-op frame rates. Co-op is lockstep, and the game caps it with
  `SyncMaxStepFrequency=30`. Raised to 120 with sccmods' ENGINE INI OVERRIDES mod, we played for 24 minutes, mostly at
  75 to 115 fps, but it **desynced** late in the mission and cutscenes ran at 15 fps. `tools/fps-meter.py` shows the real rate.
  Not recommended for normal play yet; both players need the same number.

## Build

Windows, Visual Studio 2022 or later with the x86 C++ tools, and git:

```
setup.bat
link\build.bat
```

That makes `link\out\ConvictionLink.exe` and runs its self-test. More tests, with Python 3:

```
python link\tests\pair.py            two copies connect and carry traffic
python link\tests\pair.py --relay    the same through a local relay
python link\tests\trouble.py         blocked connections and old codes
cd server && npm install && npm test
```

The mods are built from [sccmods/modmanager](https://github.com/sccmods/modmanager) (release `mods-2026.12.15.2`): apply
`scc-lan.patch` in `mods/LAN`, `scc-sync.patch` in `mods/Sync` and `modmanager.patch` in the root, then run `build.bat Sync LAN`.
`test-pack/READ ME FIRST.txt` has the instructions testers get.

Please run your own copy of the server for anything beyond a few test games: `cd server && npm run deploy`, then change the
address in `link/src/session.h`.

## Privacy and safety

You and your partner can see each other's internet address, and their PC can talk to your game, which is old. Only play with
people you trust.

## See also

[krazyjakee/scc-online](https://github.com/krazyjakee/scc-online) has the same goal and works from inside the game's own menus,
with invite codes, a relay and public matchmaking.

## Thanks

[sccmods](https://github.com/sccmods), [ThirteenAG](https://github.com/ThirteenAG), Ododo and Maksidrol, whose work and
research made this possible. Conviction Link was written with the help of Claude, an AI.

Our code is [MIT licensed](LICENSE). libjuice is MPL 2.0; our changes to it are in `patches/libjuice.patch`.
Not affiliated with or endorsed by Ubisoft.
