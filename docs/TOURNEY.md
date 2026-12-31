# Tourney mode (Online > Tourney)

A bracket tournament in your own private relay room: one player's game (the organizer's) runs the tourney's game
server, everyone else plays as usual. It comes as **OpenSmash-Tourney.zip**, for an OpenSmash installed with its
launcher (`build\ssbu_game.dll` there): no rebuild, no settings to type. Newest: `https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/OpenSmash-Tourney.zip`
(made by `.github/workflows/tourney-release.yml` from a `tourney-v<n>` tag).

### First-time setup (one command)

OpenSmash itself must be installed first with its own launcher (it needs your own game dump: see
[INSTALL.md](INSTALL.md)). Then close the game, open PowerShell (Start menu, type `powershell`) and paste:

```powershell
[Net.ServicePointManager]::SecurityProtocol = 'Tls12'; irm https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/latest/download/tourney-setup.ps1 | iex
```

It downloads the newest zip, finds your OpenSmash (or asks for its folder), installs tourney mode as `Install Tourney.bat`
does below, and keeps the unzipped files in `<OpenSmash>\Tourney` (`Tourney Server.bat` there for the organizer) and
`Update Tourney.bat` in the OpenSmash folder. Found no OpenSmash at all, it says so and changes nothing.
(The first part of the line turns on TLS 1.2, which Windows PowerShell 5.1 may not use by itself for GitHub.)

### Updating

- **On Play (v13 and later, by itself):** when the game starts and a newer tourney version is out (found in its first two
  minutes, not while in Local Wireless), it installs it in the background while you play (no window; the output in
  `build\tourney_update.log`): the running `build\ssbu.exe` is renamed aside and the new one put in its place. Once it is
  in, the game starts itself again (as the settings' "Restart now", which the launcher follows) - after a fight that is on,
  not in a Local Wireless or tourney room, an online match, the organizer's server game or the game hosting the relay room, and within six minutes of the start; else the new version is used from the next start. A failure is
  shown and changes nothing. Each release is tried by itself once per 30 minutes (`build\tourney_auto.txt`);
  `SSBU_TOURNEY_UPDATE_AUTO=0`: only the message. The game's tourney update button (below) does the same on request.
- **Desktop shortcut:** the install puts **Update Tourney** on the desktop (`Update Tourney.bat`, below; the uninstall
  removes it; `TOURNEY_NO_SHORTCUT=1`: none) - an update without starting the game.
- **In the game:** the tourney update button in the game's menu (Esc / Home button, Game page): installs the newest
  version while you play, as above, then the game starts again (v12's button closed the game first).
- **Or** double-click `Update Tourney.bat` in the OpenSmash folder. Both run `<OpenSmash>\Tourney\tourney\update.ps1`
  (copied to `%TEMP%` first, as the update replaces it); without it, the bat downloads the newest one.
- Running the one-command setup again does the same.

### Details

- **Install by hand:** close the game, unzip anywhere, double-click `Install Tourney.bat`. It finds OpenSmash (or asks for its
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
- **Update** (see Updating): the updater downloads the newest zip, installs it if it differs from the exe in place (or
  the launcher put its own back, e.g. after rebuilding HDR's plugins), and keeps the unzipped files in
  `<OpenSmash>\Tourney` (`Tourney Server.bat` for the organizer).
- **OpenSmash version:** tourney v17 and later are built on OpenSmash 0.6.7 and also run on 0.6.6 (0.6.5 is refused);
  v11-v16 on 0.6.5, v1-v10 on 0.6.3. Everyone in the room - players, the organizer and the relay host - needs the same
  OpenSmash version and the same tourney version (do not mix v16 and v17): update OpenSmash in its launcher first, let it
  finish its build, close the game, then the Update Tourney shortcut (the launcher's update puts its own game file
  back: no tourney update button then, and a room of 8). The game's own update of a newer tourney on an older OpenSmash
  says so once ("needs a newer OpenSmash") and is not tried by itself again for that version. Stuck on 0.6.5: v16 with
  `$env:TOURNEY_ZIP_URL='https://github.com/almoamenahmed/OpenSmash-Ultimate/releases/download/tourney-v16/OpenSmash-Tourney.zip'`
  before the setup command.
- **Mods (v17):** OpenSmash 0.6.6 stops an online match when the two games' gameplay mods differ (a plugin such as HDR's,
  .prc / .lua files). In a Tourney that would put both players out of the bracket, so there it is a warning and the
  match is played, as in a Battle Arena (`SSBU_TOURNEY_MODS=stop`: stopped). Different gameplay mods can still make the
  two games go apart: everyone the same mods (HDR all or none).
- **Players:** a relay room holds 24 (the host's game is one). The organizer's server takes up to 16 in one bracket
  (`SSBU_T201_PLAYERS=16`) and starts the smallest bracket of 8, 16 that holds who joined (`SSBU_T201_FIT=0`: always
  16); the made-up players are byes, one a match. The friend's relay needs v10 too for more than 8 in the room.
- **Ready list (v16):** joining Online > Tourney is being ready. While the waiting room fills, every game in the room
  shows a box at the top right: "Tourney: 6 / 8 ready", who is still to join ("you" if it is you) and when it starts
  anyway. "Everyone" is the relay room's members (the organizer's and the relay host's games too) not still in a running
  tourney. The bracket starts as soon as all of them joined (2 or more); the organizer can start it at once with **F12**
  in the server game (2 or more joined; alone, F12 twice within 5 s); the box shows in the waiting room's practice fight
  too (not in an online match); else it starts 10 minutes after the first join (`SSBU_T201_FILL_SECONDS=600`).
  Someone in the room who will not play: press F12. Players on an older tourney version see no box.
- **After a match (v14):** the loser's game leaving the match first used to make the winner's game, still on its results,
  take a connection error (-987) at the results' end and leave the tourney - its win then a forfeit. That error is no
  longer queued within a minute of a Tourney fight's normal end (`SSBU_TOURNEY_END_NOERR=0`: as before).
- **Uninstall:** `Uninstall Tourney.bat` puts `build\pre-tourney` back and removes `build\tourney.txt`.
- **After an OpenSmash update** (which puts its own runtime back): run `Install Tourney.bat` again. It refuses if the
  new version does not match - nothing changes then; wait for a new tourney zip.

Logic: `tools/tourney_install.ps1` (`tourney\install.ps1` in the zip) and `tools/tourney_update.ps1` (the updater and
first-time setup: `tourney\update.ps1` in the zip, the release asset `tourney-setup.ps1`; its parameters are at its
top). The runtime is built with
`SSBU_BUILD_COMMIT_CHECK=0` and dated at install, so the launcher does not ask to rebuild it (tools/build_commit.py).
