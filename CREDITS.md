# Credits

The Thumbsons is built on other people's work. This file says whose work it is, what it does for the app, and
under which license. `tools/gather_notices.sh` collects the full license texts, and the app carries them in
`Contents/Resources/Notices/`.

The Thumbsons is an independent, non-commercial project. It isn't affiliated with, endorsed or sponsored by
Electronic Arts, Fox or Disney. The names of the game and the show are their trademarks. The app contains none of
their files: the player supplies the game.

## People and projects

### mcpelauncher, by the minecraft-linux contributors
<https://github.com/minecraft-linux/mcpelauncher-manifest>

mcpelauncher runs Android builds of Minecraft on Linux and macOS. Its approach is what made The Thumbsons possible:
load an Android game's own arm64 engine with an Android linker, map its system calls onto the host, and stand in
for its Java side in C++. The app builds in, or carries, these parts of it:

| Part | What it does for the app | License |
| --- | --- | --- |
| mcpelauncher-linker | Loads the game's engine libraries. Contains Android code (bionic's linker, parts of libc and libdl, and libbase, liblog, libcutils and libziparchive from system/core). | MIT; the Android code is Apache-2.0 and BSD |
| libc-shim | Maps the engine's Android C library calls onto macOS | No license file of its own: GPL-3.0 here (below) |
| mcpelauncher-core, mcpelauncher-common | Loader helpers | No license file of their own: GPL-3.0 here (below) |
| android-support-headers | Android headers used while building | No license file of its own: GPL-3.0 here (below) |
| logger, file-util | Logging and file helpers | Unlicense |
| epoll-shim (minecraft-linux's copy of Jan Kokemüller's <https://github.com/jiixyj/epoll-shim>) | Linux epoll calls on macOS | MIT |
| mcpelauncher-mac-bin | The Android-side libc.so, liblog.so and libjnivmsupport.so the engine links against, prebuilt; the app carries them. libc.so is built from LLVM's libc, the other two from ChristopherHX's mcpelauncher-updates. | No license file of its own: GPL-3.0 here (below); libc.so: LLVM's license (Apache-2.0 with LLVM exceptions) |

The app's engine-loading steps in `host/src/main.cpp`, and the way its ClassLoader stand-in answers
`findClass` in `host/src/java/game_java.cpp`, follow mcpelauncher-client's code. Both places carry an "Origin:"
note. mcpelauncher-client also has no license file of its own.

The Thumbsons distributes the parts with no license file of their own, and its code that follows
mcpelauncher-client, under GPL-3.0: the license of mcpelauncher's main repository and of the builds the mcpelauncher
project publishes. Their authors are asked to confirm that. If they see it differently, those parts will be
replaced.

### libjnivm, by ChristopherHX
<https://github.com/ChristopherHX/libjnivm>

A fake Java VM for native Android code (Baron and fake-jni). The app fills it with the Java classes the game
expects. MIT.

### Tapped Out: Reborn contributors
<https://github.com/TappedOutReborn>

- GameServer-Reborn (<https://github.com/TappedOutReborn/GameServer-Reborn>): the save server that runs inside
  The Thumbsons. The app carries its source, with our changes from `deps/patches/gameserver-reborn.patch`, less the
  picture its user dashboard shows (the app doesn't use the dashboards).
  Our changes fix a reply type, keep its config, log, content and saves in the data folder it runs from, add content
  downloads that the player switches on, and make it refuse requests addressed to other hosts. Its npm packages,
  and their licenses, are listed in the app's `Notices/gameserver-reborn/`. GPL-3.0.
- DLC-Downloader (<https://github.com/TappedOutReborn/DLC-Downloader>): used by `tools/download_content.sh` to fetch
  the game's content from EA's servers onto the player's Mac. GPL-3.0.

### tehfens
`patch_native.py` in Tapped Out: Reborn's Patch-Apk (<https://github.com/TappedOutReborn/Patch-Apk>, GPL-3.0)
showed that a server address can be rewritten inside the engine file. It also gave the known-good fingerprint of
the 4.69.5 engine that the app checks against. The app's own rewrite, `patchContentBase` in
`host/src/host_paths.cpp`, is separate code.

### Libraries
| Library | What it does for the app | License |
| --- | --- | --- |
| SDL3 (sdl3, <https://libsdl.org>) | Window, input and the OpenGL ES context | zlib |
| ANGLE (angle, <https://chromium.googlesource.com/angle/angle>) | OpenGL ES on Metal. The libraries come from an Electron build: see `third_party/angle/README.md`. | BSD-3-Clause, plus the notices of the code inside it |
| curl (<https://curl.se>) | The host's loopback-only HTTP client, built for plain http | curl license (MIT-style) |
| nlohmann/json (nlohmann-json, <https://github.com/nlohmann/json>) | JSON in the host | MIT |
| Node.js (node, <https://nodejs.org>) | Runs the save server | MIT, plus the licenses of its bundled parts |
| zlib | Compression. It's part of macOS, so the app doesn't carry it. | zlib |

Sound plays through macOS's own OpenAL framework.

## The Thumbsons' own code
The Thumbsons' own code is licensed under GPL-3.0 (`LICENSE`).

`tools/analysis/overlap.sh` lists every line of the host that also appears, word for word, in mcpelauncher's code.
Run it before sharing anything. A block of three or more such lines must carry an "Origin:" note.
