<div align="center">

<img src="assets/site/art/hero-wide.webp" alt="" width="100%">

<br>

<img src="assets/site/art/logo.png" alt="MKWRecompMP" width="420">

### Race online. On your terms.

**MKWRecompMP, the online mod for [mkw-recomp](https://github.com/adriadam10/mkw-recomp).**<br>
It takes the game online, on Nextendo Network or on community MKWRecompMP servers,<br>
with friends, voice chat and camera.

<br>

[![Discord](https://img.shields.io/badge/Discord-Join%20us-5865F2?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/gDuReeg3TG)
[![Latest release](https://img.shields.io/github/v/release/InfinityMP/MKWRecompMP?style=for-the-badge&logo=github&label=release&color=1553FA)](https://github.com/InfinityMP/MKWRecompMP/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/InfinityMP/MKWRecompMP/total?style=for-the-badge&color=00B4D8)](https://github.com/InfinityMP/MKWRecompMP/releases)
[![License: GPL-3.0](https://img.shields.io/github/license/InfinityMP/MKWRecompMP?style=for-the-badge&color=7B61FF)](LICENSE)
[![Stars](https://img.shields.io/github/stars/InfinityMP/MKWRecompMP?style=for-the-badge&color=F5A623)](https://github.com/InfinityMP/MKWRecompMP/stargazers)

![Windows](https://img.shields.io/badge/Windows-x64-0078D4?style=flat-square&logo=windows&logoColor=white)
![Linux](https://img.shields.io/badge/Linux%20%26%20Steam%20Deck-x64-1A9FFF?style=flat-square&logo=linux&logoColor=white)
![mkw-recomp](https://img.shields.io/badge/mkw--recomp-0.1.21%2B-E4002B?style=flat-square)
![Rust](https://img.shields.io/badge/server-Rust-B7410E?style=flat-square&logo=rust&logoColor=white)

**[Download the mod](https://github.com/InfinityMP/MKWRecompMP/releases/latest)** ·
**[Install guide](docs/MKW-RECOMP.md)** ·
**[Host a server](docs/HOSTING.md)** ·
**[What's new](CHANGELOG.md)** ·
**[Report a bug](https://github.com/InfinityMP/MKWRecompMP/issues/new/choose)** ·
**[Discord](https://discord.gg/gDuReeg3TG)**

<br>

💬 **Find players, get help and hear about new releases first: [join us on Discord](https://discord.gg/gDuReeg3TG).**

</div>

> [!NOTE]
> MKWRecompMP is an independent, open-source community project, **not affiliated with or endorsed by the game's publisher**, and it doesn't use the official servers. Our mods contain no game files; don't ask for or share ROMs or keys. All trademarks belong to their owners. See [Interoperability and legal notes](docs/LEGAL.md).

## Contents

- [Highlights](#highlights)
- [Get started](#get-started)
- [Host your own server](#host-your-own-server)
- [How it works](#how-it-works)
- [Build it yourself](#build-it-yourself)
- [Repository layout](#repository-layout)
- [Documentation](#documentation)
- [Reporting a bug](#reporting-a-bug)
- [Credits and license](#credits-and-license)

## Highlights

<table>
<tr>
<td width="33%" valign="top">
<img src="assets/site/art/empty-mods.webp" width="72" alt=""><br>
<b>Just a mod</b><br>
Drop it into mkw-recomp's <code>mods</code> folder. Its pages live in mkw-recomp's own menus: Mods › MKWRecompMP › Options, and an Online tab in the game.
</td>
<td width="33%" valign="top">
<img src="assets/site/art/step-online.webp" width="72" alt=""><br>
<b>One gamertag, two networks</b><br>
Play on Infinity's MKWRecompMP servers, the default, with a gamertag and a 6-digit PIN that also work in SpaceAnimalsMP. Or link your Nextendo account and play on Nextendo Network.
</td>
<td width="33%" valign="top">
<img src="assets/site/art/step-server.webp" width="72" alt=""><br>
<b>Community servers</b><br>
Anyone can host an MKWRecompMP server. Public servers list themselves in a live directory, and the mod shows the nearest first.
</td>
</tr>
<tr>
<td valign="top">
<img src="assets/site/art/empty-friends.webp" width="72" alt=""><br>
<b>Friends, voice and camera</b><br>
Friend requests, who's online and who's racing. Voice chat and camera work only in private friend rooms, never with strangers in matchmaking.
</td>
<td valign="top">
<img src="assets/site/art/step-pin.webp" width="72" alt=""><br>
<b>Signed updates</b><br>
The mod updates itself from GitHub releases, on the Stable or the Alpha channel (Options › About). Every download is checked against a signed <code>SHA256SUMS</code>.
</td>
<td valign="top">
<img src="assets/site/art/step-consent.webp" width="72" alt=""><br>
<b>Private by design</b><br>
18+ only. Your gamertag, a PIN hash, your friends and any reports you file are kept at Infinity, or on the server itself if it has its own accounts. Voice and camera are relayed live and never recorded.
</td>
</tr>
</table>

## Get started

You need **[mkw-recomp](https://github.com/adriadam10/mkw-recomp/releases/latest) 0.1.21 or newer**, set up and working. The mod plays game versions **1.9.0** (mkw-recomp 0.1.22 or newer) and **1.8.0** online, and players meet others on the same game version only.

Up to version 2.0.2 the mod was called MKWMP, and mkw-recomp's Mods page shows it under that name.

1. Download **`mkwmp-mod-<version>.zip`** from the [latest release](https://github.com/InfinityMP/MKWRecompMP/releases/latest).
2. Extract it into mkw-recomp's **`mods`** folder, so you get `mods/mkwmp/mod.json`. (Or use mkw-recomp's **Mods › Installed › Import zip**.)
3. Start mkw-recomp, make sure **MKWRecompMP** is on in Mods, and open **Mods › MKWRecompMP › Options** to pick an MKWRecompMP server and register a gamertag, or to link your Nextendo account.
4. Press **Play** and go to Online Play.

The step-by-step guide, including how to move over from the old MKWMP launcher with your gamertag and PIN: **[Play MKWRecompMP on mkw-recomp](docs/MKW-RECOMP.md)**.

> [!TIP]
> The MKWMP launcher is retired: its interface was merged into mkw-recomp 0.1.21. Releases from 1.7.0 ship only the mod and the server.

## Host your own server

<p align="center"><img src="assets/site/art/banner-server-3x1.webp" alt="" width="90%"></p>

The whole server is one program, **`server`** (`server.exe` on Windows), in the release's `mkwmp-server-<version>.zip`. It runs the seats, the game lobby and its own gamertags and friends, and it sets itself up on the first run. A server can also use [Infinity's accounts](docs/HOSTING.md#5-accounts-from-an-identity-provider-optional) instead of its own.

| Where | How | Good for |
| --- | --- | --- |
| **A cloud VM** (Vultr, Ubuntu 24.04, about US$5 a month) | `curl -fsSL https://raw.githubusercontent.com/InfinityMP/MKWRecompMP/main/deploy/deploy-mkwmp-server.sh \| sudo bash` | a public server for dozens of players, listed in everyone's mod; optional HTTPS with `--domain` |
| **Your own PC** (Windows or Linux) | unzip `mkwmp-server-<version>.zip`, run `server.exe` (or `./server`) | friends and LAN parties |
| **Docker Compose** (any Linux host) | `cp .env.example .env` (set `MKWMP_PUBLIC_IP`), then `docker compose up -d --build` | your own VM or home server |

The cloud script checks the download against the release's signed checksums, installs two systemd services (`mkwmp-seat` and `mkwmp-lobby`), opens the firewall, writes a privacy policy template for you to edit, and lists the server in the public directory (`--no-announce` keeps it out).

**Ports to open:**

| Port | Protocol | Used by |
| --- | --- | --- |
| 7000 | TCP | the mod: seats, and the server's own gamertags and friends (80/443 instead with a domain) |
| 8905, 8906 | TCP | the game: sign-in, matchmaking, sessions, Gamesync |
| 3478, 10025 | UDP | the game: TURN relay and NAT check |
| 8907 | UDP | voice chat and camera relay (friend rooms) |
| 49152–49407 | UDP | relayed race traffic |

<details>
<summary><b>Day-to-day admin</b></summary>

```sh
server host --public-ip 203.0.113.7 --name "Friday kart" --capacity 12   # change settings (they're saved)
server admin list            --config mkwmp-data/server.toml             # gamertags
server admin register <name> --config mkwmp-data/server.toml             # reserve a name and get its PIN
server admin reset-pin <name> --config mkwmp-data/server.toml            # forgotten PIN: a new one (old PINs can't be recovered)
server admin reports         --config mkwmp-data/server.toml             # voice and camera abuse reports
server admin bans            --config mkwmp-data/server.toml             # bans (name spoofing); `unban <name|ip>` lifts one
```

- The **gamertag** commands (`list`, `register`, `reset-pin`) and `reports` are for a server with its own accounts. With an Identity Provider's, the provider handles those; bans stay with your server.
- **Back up** `mkwmp-data` while the server is stopped, and keep it private: it holds your server's keys.
- **Update** by replacing the program with the newer release and starting it again (or re-run the cloud script).
- For an internet-facing server, put HTTPS in front of port 7000 (the script's `--domain`, the Docker `https` profile, or your own proxy): over plain `http://`, PINs cross the network unencrypted.
</details>

Everything else, including running the two parts separately under systemd and troubleshooting, is in **[docs/HOSTING.md](docs/HOSTING.md)**.

## How it works

```
 player PC                                         MKWRecompMP server (anyone can host one)
┌───────────────────────────────┐   seat API (HTTP/S)   ┌──────────────────────────────────────┐
│ mkw-recomp + MKWRecompMP      │ ────────────────────► │ server seat                          │
│  gamertag + PIN, friends,     │ ◄── queue / ticket ── │  seats + queue, signed tickets,      │
│  server list, updates         │                       │  its own bans; accounts too, unless  │
│                               │                       │  an Identity Provider keeps them     │
│                               │                       │        ▲ roster (localhost)          │
│  game services ───────────────┼── gRPC over TLS ─────►│ server lobby                         │
│  race traffic ◄───────────────┼── Pia UDP / TURN ────►│  matchmaking, sessions, referee,     │
│  voice + camera ◄─────────────┼── relay (UDP) ───────►│  friend rooms, TURN, voice relay     │
└───────────────────────────────┘                       └──────────────────────────────────────┘
                                                               │ announce
                                                               ▼
                                                  server directory (beholder): the live list

 the mod ── gamertag + PIN, friends (HTTPS) ──► Identity Provider (Infinity: id.anarqz.dev)
 the mod ◄── a sign-in signed for one server ── then shown to that server for a seat
```

- The **MKWRecompMP mod**, loaded by mkw-recomp through its plugin API, draws its pages in mkw-recomp's own interface. On an MKWRecompMP server it takes a seat (or waits in the queue) and hands the game a ticket signed with the server's Ed25519 key, then points the game's online services at that server's lobby. On Nextendo Network it signs in with your linked Nextendo account. It doesn't modify the game's files.
- The **lobby** is a from-scratch reimplementation of the online services MKW expects (MKWRecompMP never connects to the official servers): sign-in, matchmaking across any number of lobbies, sessions, match results, friend rooms, and a TURN relay for players who can't reach each other directly.
- The **Identity Provider** keeps the accounts: gamertag, PIN hash, friends, reports and the consent to its privacy policy. Infinity's (`id.anarqz.dev`) serves the official MKWRecompMP and SpaceAnimalsMP servers, so one gamertag works in both games. The mod sends the PIN only there and gives the game server a short-lived signed token. A community server keeps its own accounts unless its host chooses a provider. [How it works](https://github.com/InfinityMP/NobodyPlaysLonelyNow/blob/main/docs/identity-provider.md).
- **[Beholder](https://github.com/InfinityMP/beholder)** is the server directory: public servers announce themselves at `beholder.anarqz.dev`, and the mod lists them.

## Build it yourself

Everything builds from this repository. Releases are built by hand from the same sources and signed; no release is built by CI ([tools/release/README.md](tools/release/README.md)).

| Part | Needs |
| --- | --- |
| Server (`rust/`) | [Rust](https://rustup.rs) stable. The protobuf compiler is vendored. [cargo-zigbuild](https://github.com/rust-cross/cargo-zigbuild) for cross builds |
| MKWRecompMP mod (`native/`) | [Zig](https://ziglang.org) 0.15 and Python 3 |

**MKWRecompMP mod**

```sh
python native/voice/fetch.py                                   # once: the voice library's sources
python native/probe/build_plugin.py --target all --package     # -> native/probe/build/plugin/mkwmp-mod.zip
```

`--zig PATH` picks the Zig binary. `native/voice` and `native/camera` build the voice and camera libraries the mod packs when they're present.

**On the PS5 (MKWMP-PS5)**

MKWMP-PS5 is a native PS5 port of the game, built on [PortWorld-PS5](https://github.com/elmonomalvad0/PortWorld-PS5) by elmonomalvad0. It carries this repository as a git submodule. The console loads no libraries, so MKWMP-PS5 links the mod into its own title as a built-in plugin instead of loading it from a `mods` folder:

```sh
python native/probe/build_builtin.py           # writes builtin-plugin.json, fetches mbedTLS and Mozilla's CA roots (SHA-256 pinned)
python native/probe/build_builtin.py --check   # compiles and links the PS5 sources for x86_64-freebsd with Zig
# then, in MKWMP-PS5:  tools/build/build.py --target ps5 --plugin <this repo>/native/probe
```

The PS5 build defines `MKWMP_BUILTIN`. It has its own platform files (`plat_*_ps5.c`), HTTPS over mbedTLS with Mozilla's roots compiled in, name lookups through the console's resolver, and the Nextendo sign-in in the console's browser. Voice and camera are off there.

**Server**

The server's engine is [NobodyPlaysLonelyNow](https://github.com/InfinityMP/NobodyPlaysLonelyNow), a git submodule in `npln/`.

```sh
git submodule update --init      # once, and after a pull that moves it
cargo build --release --manifest-path rust/Cargo.toml -p mkwmp
# -> rust/target/release/server   (host | seat | lobby | keygen | admin; beholder: the older v1 directory)

# static Linux binary for a VM, from macOS or Linux:
cargo zigbuild --release --manifest-path rust/Cargo.toml -p mkwmp --target x86_64-unknown-linux-musl

# or the Docker image:
docker compose build
```

**Tests**

```sh
python native/probe/build_plugin.py --test-ui                 # the mod's pages, online core and updater (Windows or Linux)
python native/probe/build_plugin.py --test                    # the plugin against a fake mkw-recomp (Linux)
cargo test --manifest-path rust/Cargo.toml --workspace         # server: the game's rules, end-to-end runs of the real binary
cargo test --manifest-path npln/rust/Cargo.toml --workspace    # the engine
```

## Repository layout

| Path | What's there |
| --- | --- |
| [`native/`](native) | the MKWRecompMP mod for mkw-recomp (`probe`), and the voice and camera libraries |
| [`rust/mkwmp`](rust/mkwmp) | the server binary `server`: `host`, `seat`, `lobby`, `keygen`, `admin`, and `beholder`, the older v1 directory (the public one is [InfinityMP/beholder](https://github.com/InfinityMP/beholder)) |
| [`rust/rules`](rust/rules) | MKW's rules for the server: game versions, the referee, friend rooms, groups |
| `npln/` | the shared engine (git submodule): accounts and friends, seats and the queue, the lobby, its transport, the server directory, and the protocol definitions |
| [`config/`](config) | example server configuration |
| `compose.yaml`, [`deploy/`](deploy) | Docker Compose stack, Dockerfile, Caddy, systemd units, the cloud setup script |
| [`assets/`](assets) | MKWRecompMP's art: logos, banners, illustrations, icons, fonts and screenshots |
| [`tools/`](tools) | release scripts, mkw-recomp checks, the mod's translations |
| [`docs/`](docs) | guides and API contracts (below) |
| `resources/` | the original Python reference lobby and older prototypes |

## Documentation

| Guide | |
| --- | --- |
| [MKW-RECOMP.md](docs/MKW-RECOMP.md) | installing the mod in mkw-recomp, and moving over from the old launcher |
| [HOSTING.md](docs/HOSTING.md) | every way to run a server: cloud VM, your PC, Docker, systemd by hand |
| [LEGAL.md](docs/LEGAL.md) | interoperability notes: what MKWRecompMP contains and doesn't do |
| [CHANGELOG.md](CHANGELOG.md) | what changed in each release |

## Reporting a bug

Open an [issue](https://github.com/InfinityMP/MKWRecompMP/issues/new/choose) and fill in the form. Attach the mod's log (`mods/mkwmp/mkwmp.log` in mkw-recomp's folder) and mkw-recomp's (`logs/mkw.log`); after a crash, also `mkwmp-crash.log` and its dump. Never paste your PIN or a token.

Requests that help obtain or copy games, keys or firmware, unlock paid content or cheat against other players are out of scope ([LEGAL.md](docs/LEGAL.md#out-of-scope)).

## Credits and license

- Built on **[mkw-recomp](https://github.com/adriadam10/mkw-recomp)**, a static recompilation of MKW by [Adrià](https://github.com/adriadam10), released under the MIT License. Its new interface (0.1.21) comes from MKWRecompMP's launcher.
- On the PS5, MKWRecompMP runs inside **MKWMP-PS5**, a native PS5 port of the game built on **[PortWorld-PS5](https://github.com/elmonomalvad0/PortWorld-PS5)** by [elmonomalvad0](https://github.com/elmonomalvad0), released under the GNU General Public License, version 3 or later. MKWMP-PS5 builds this mod into its title (see "On the PS5" above). This repository contains none of PortWorld's code. A PS5 title built with the mod is a combined work under the GPL, version 3 or later: whoever distributes one must offer its complete source, both the port's and MKWRecompMP's.
- Third-party components and their licenses: [NOTICE.md](NOTICE.md). The art in this repository is MKWRecompMP's own.

MKWRecompMP is free software under the **GNU General Public License, version 3 or later**. See [LICENSE](LICENSE).

<p align="center"><img src="assets/site/art/glyph.png" alt="MKWRecompMP" width="56"></p>
