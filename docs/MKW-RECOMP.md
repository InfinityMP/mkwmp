# Play MKWMP on mkw-recomp

The MKWMP launcher's interface was merged into **[mkw-recomp](https://github.com/adriadam10/mkw-recomp)** itself
(release **0.1.21**: the new controller-first start screen and in-game menu). You no longer need the MKWMP launcher:
from version **1.6.5** on, it no longer starts the game. It only shows how to move over.

Online play now comes as a **mod**: you install mkw-recomp, drop the MKWMP mod into its `mods` folder, and play.
Everything the launcher did (profile, servers, friends, lobby, voice chat, Nextendo Network) is in the mod's own pages,
inside mkw-recomp.

## 1. Before you switch: write down your gamertag and PIN

Your MKWMP profile is your **gamertag** and its **6-digit PIN**. The mod signs in with them; without the PIN, nobody
can get that gamertag back.

Open the MKWMP launcher one last time. Its popup has **Show my gamertag and PIN**: write both down (and the server, if
you did not play on the default one). The same card shows where your game folder is.

If you played on **Nextendo Network** only, there is nothing to write down: you link your Nextendo account again in
the mod.

## 2. Get mkw-recomp 0.1.21 or newer

Download it from **[mkw-recomp's releases](https://github.com/adriadam10/mkw-recomp/releases/latest)**:

| You have | Download |
|---|---|
| Windows, a CPU with AVX2 (almost every PC since 2015) | `mkw-recomp-<version>-windows-x64.zip` |
| Windows, an older CPU without AVX2 | `mkw-recomp-<version>-windows-x64-noavx2.zip` |
| Linux, Steam Deck | `mkw-recomp-<version>-x86_64.AppImage` |
| Linux on ARM | `mkw-recomp-<version>-aarch64.AppImage` |

Then pick one of these two ways.

### A. Keep the game the MKWMP launcher set up (Windows)

The MKWMP launcher installed mkw-recomp into a folder of its own, usually **`mkw-recomp`** inside the launcher's folder
(the popup's **Show my gamertag and PIN** names it and has **Open the game folder**). Your game, settings and saves are in it, so this is the quickest way:

1. Close the MKWMP launcher and the game.
2. Extract the mkw-recomp zip **over that folder**, replacing the files it asks about (`mkw.exe` and its libraries).
3. Delete **`winmm.dll`** and **`mkwmp-voice.dll`** from that folder (not from `mods`): they were the MKWMP
   launcher's game patch and voice chat, and the mod does their job now.
4. Start **`mkw.exe`** from that folder. If mkw-recomp says the game must be rebuilt, let it (a few minutes, once).

### B. A new install

Follow **[mkw-recomp's own guide](https://github.com/adriadam10/mkw-recomp#readme)**: unpack it, open **Game files**,
point it at your Mario Kart World dump and press **Set up**. Use game version **1.9.0** (mkw-recomp 0.1.22 or newer)
or **1.8.0**: MKWMP plays both online, and players meet others on the same version only.

On Linux and the Steam Deck use the AppImage (`chmod +x` it first). The MKWMP launcher ran mkw-recomp's Windows build
under Proton; the AppImage runs natively and needs no Proton. To start it from Steam's Gaming Mode, add the AppImage
to Steam as a non-Steam game.

## 3. Install the MKWMP mod

1. Download **`mkwmp-mod-<version>.zip`** from **[MKWMP's latest release](https://github.com/InfinityMP/mkwmp/releases/latest)** (test versions are on the [release list](https://github.com/InfinityMP/mkwmp/releases), marked *Pre-release*).
2. Extract it into the **`mods`** folder of your mkw-recomp game folder (create `mods` if it is not there). You should
   end up with:

   ```
   <game folder>/
     mkw.exe                  (Windows; on Linux the game folder is ~/.local/share/mkw-recomp by default)
     mods/
       mkwmp/
         mod.json
         plugin/
         i18n/
         ...
   ```

   If `mods/mkwmp` is already there (the MKWMP launcher put an older copy there), replace it: delete that folder
   first, then extract.

   Inside the new interface you can also do it without unzipping: **Mods › Installed › Import zip**, and pick the zip.

The game folder is the one holding `mkw.exe` on Windows (unless you chose another one in **Game files**), and
`~/.local/share/mkw-recomp` on Linux unless you chose another one.

## 4. Turn on the new interface and the mod

The mod's pages live in mkw-recomp's **new** interface, which is off by default in 0.1.21:

1. Start mkw-recomp. If the start screen offers the new interface (**Try it**), take it. Otherwise open
   **Settings › General › Interface** and choose **New (preview)**.
2. Open **Mods** and make sure **MKWMP** is on. mkw-recomp marks it as a mod with a native plugin (a program of its
   own): it is MKWMP's, the same code the launcher shipped. Restart the game if mkw-recomp asks.
3. The mod's welcome takes you through the rest, once:
   - **Network**: **Nextendo Network** is the default: link your Nextendo account and you are done. To play on an
     MKWMP server instead (the launcher's players: your gamertag and PIN), choose **MKWMP**, then:
   - **Profile**: choose **I already have a PIN for this gamertag** and enter the gamertag and PIN you wrote down
     (or **Paste** them, on Windows; new players register a gamertag and get their PIN here);
   - **Privacy**: confirm you are 18 or older and accept the privacy policy, as in the launcher.

   A mod that already keeps an MKWMP PIN stays on MKWMP; you can switch at any time in **Options › Servers**.

Everything is under **Mods › MKWMP › Options** afterwards: Profile, Servers, Privacy, Voice & Camera, Notifications,
Anti-cheat, About. Friends are on the home screen (the dock, and **Y**).

## 5. Play

Press **Play** and go to **Online Play** in the game, as before. In the game, the menu shortcut (**F1**, or **− and +**
together on a controller, as set in **Settings › Controls › Menu shortcut**) opens mkw-recomp's menu with the
**Online** tab: the room, the lobby, previous races and voice chat.

## Updates

- **The mod** updates itself: **Mods › MKWMP › Options › About** shows a new version and installs it. From
  mkw-recomp's start screen (Windows) there is nothing to close: the next **Play** runs the new version; from the game
  it restarts the game. **Update channel** there picks **Stable** (finished versions) or **Alpha** (test versions too).
  New versions are also on [MKWMP's releases](https://github.com/InfinityMP/mkwmp/releases).
- **mkw-recomp** offers its own updates on its start screen (**Update to vX**). The mod runs on any mkw-recomp from
  0.1.20 on, also releases newer than the last one it was checked on (its log says so); a newer game version (after
  1.9.0) stays offline until a mod release supports it.

## Removing the MKWMP launcher

Once you have played online with the mod, you can delete the MKWMP launcher's folder, **but not the `mkw-recomp`
folder inside it if you chose way A**: that is your game now. Move it somewhere else first if you want the launcher's
folder gone. On Windows, also remove the launcher's shortcuts (Start menu, desktop, Steam).

## Trouble

- **The mod does not show in Mods**: the folder must be `mods/mkwmp/mod.json`, not `mods/mkwmp-mod-<version>/mkwmp/`
  or `mods/mod.json`.
- **"MKWMP needs mkw-recomp 0.1.20 or newer"**: your mkw-recomp is older. Update it (0.1.22 or newer for game 1.9.0).
- **"MKWMP does not support Mario Kart World X yet"**: play game version 1.9.0 or 1.8.0 online; a newer version needs
  a newer mod release.
- **No Options or Online pages**: the classic interface is on. Switch to **New (preview)** (step 4).
- **Wrong PIN**: a PIN belongs to one gamertag on one server: check both. A gamertag unused for a month expires on the
  server and comes back with its PIN.
- Anything else: open an [issue](https://github.com/InfinityMP/mkwmp/issues) with `mods/mkwmp/mkwmp.log` and mkw-recomp's
  `logs/mkw.log` from the game folder.
