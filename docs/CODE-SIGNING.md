# Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

## What is signed

- Only `RoadRashJailbreak.exe`, the Windows launcher in each release zip.
- It is built by the [Launcher workflow](../.github/workflows/launcher.yml) on GitHub's own runners, from this repository's source at a release tag (`v1.2.9` and so on). It is never built or signed on a personal PC.
- The compiler is the pinned toolchain archive in [`recipe/toolkit.json`](../recipe/toolkit.json), checked against its SHA-256 before use.
- The game itself is never built here and never signed. Each player's PC compiles it during setup from their own copy of the game. No game code, game data or BIOS is in this repository or in any release.

## Team roles

- Committer and reviewer: [Hotwire114](https://github.com/Hotwire114)
- Approver of each signing request: [Hotwire114](https://github.com/Hotwire114)

Most of the code is written with Claude, Anthropic's AI model (see "How this was made" in the [README](../README.md)). Every change is reviewed, tested and committed by the committer above, and nothing is signed without the approver's say-so.

## Privacy

The launcher only connects to other systems for these things:

- **Update check:** once a day at most, it asks GitHub (`api.github.com`) for this project's latest release. Set `check=0` under `[update]` in `launcher.ini` to turn this off; the Check for updates button still works.
- **Updates:** only when you say yes to one, it downloads the release zip from GitHub and checks it against GitHub's SHA-256 before installing it.
- **First setup and rebuilds:** it downloads the pinned build tools and libraries listed in [`recipe/`](../recipe) from GitHub, and checks each against its SHA-256.
- **Online play:** only when you choose to go online: the online lobby, the other players in your room, your router (to open a port for rooms with a code), and for public rooms a Discord sign-in in your web browser.

Nothing else is sent anywhere: no telemetry, no analytics, no game data, no files from your PC.
