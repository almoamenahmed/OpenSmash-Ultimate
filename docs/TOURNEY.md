# Tourney mode (Online > Tourney)

A bracket tournament in your own private relay room: one player's game (the organizer's) runs the tourney's game
server, everyone else plays as usual. It comes as **OpenSmash-Tourney.zip**, for an OpenSmash installed with its
launcher (`build\ssbu_game.dll` there): no rebuild, no settings to type. Newest: `https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/OpenSmash-Tourney.zip`
(made by `.github/workflows/tourney-release.yml` from a `tourney-v<n>` tag).

- **Install:** close the game, unzip anywhere, double-click `Install Tourney.bat`. It finds OpenSmash (or asks for its
  folder), keeps the current `build\ssbu.exe` and `SDL3.dll` in `build\pre-tourney`, puts the tourney runtime in place
  for your `build\isa.txt` and checks it loads your game (`ssbu --game-library`); if not, it puts yours back.
- **Play:** start OpenSmash as usual, join the room, then Online > Tourney. Open it once the organizer's game is in the
  room; before that it says "not active" (back out and enter again).
- **Organizer:** double-click `Tourney Server.bat` in the unzipped folder (moved elsewhere, it needs its `tourney` folder beside it). It asks for the
  relay (default `47.14.23.118:39420`), the room and your name (defaults from `online_server.txt` / `online_name.txt`),
  starts the game with `SSBU_TOURNEY_SERVER=1`, log in `build\tourney_server.log`. The organizer joins the relay room
  like everyone; a game that Hosts the room itself (launcher Host) is not found by the others' Online > Tourney.
  While the organizer's game is in the room, every member's Online menus go to its game server, so keep it there for
  tourney nights only, or use a room of its own for them.
- **Update:** double-click `Update Tourney.bat` in the OpenSmash folder (Install puts it there): it downloads the
  newest zip, installs it if it differs from the exe in place (or the launcher put its own back, e.g. after rebuilding
  HDR's plugins), and keeps the unzipped files in `<OpenSmash>\Tourney` (`Tourney Server.bat` for the organizer).
- **OpenSmash version:** tourney v11 and later are built on OpenSmash 0.6.5 (v1-v10 on 0.6.3). Everyone in the room -
  players, the organizer and the relay host - needs the same OpenSmash version (the room refuses other simulation
  versions) and the same tourney version: update OpenSmash in its launcher first, then `Update Tourney.bat`.
- **Players:** a relay room holds 24 (the host's game is one). The organizer's server takes up to 16 in one bracket
  (`SSBU_T201_PLAYERS=16`) and starts the smallest bracket of 8, 16 that holds who joined (`SSBU_T201_FIT=0`: always
  16); the made-up players are byes, one a match. The friend's relay needs v10 too for more than 8 in the room.
- **Uninstall:** `Uninstall Tourney.bat` puts `build\pre-tourney` back and removes `build\tourney.txt`.
- **After an OpenSmash update** (which puts its own runtime back): run `Install Tourney.bat` again. It refuses if the
  new version does not match - nothing changes then; wait for a new tourney zip.

Logic: `tools/tourney_install.ps1` (`tourney\install.ps1` in the zip). The runtime is built with
`SSBU_BUILD_COMMIT_CHECK=0` and dated at install, so the launcher does not ask to rebuild it (tools/build_commit.py).
