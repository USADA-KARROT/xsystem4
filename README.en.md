[繁體中文](README.md) · [日本語](README.ja.md) · **English**

# xsystem4: Dohna Dohna macOS port fork

This is a fork of [xsystem4](https://github.com/nunuhara/xsystem4), an open-source implementation of AliceSoft's System 4 game engine originally written by nunuhara.

This fork has one goal: to run the Traditional Chinese edition of *Dohna Dohna* (Japanese title *ドーナドーナ いっしょにわるいことをしよう*; Chinese title *多娜多娜*) natively on Apple Silicon macOS, and to make it playable from start to finish.

This repository contains engine source code only and no game data. You need your own legitimately purchased copy of the game.

There is no prebuilt executable at the moment; you need to build from source yourself (see "Building"; the macOS steps have not been verified from scratch on a clean Mac). How far the game can be played is shown in the table below.

## Where things stand

Updated 2026-12-14.

| Item | Status |
|---|---|
| Main story | In-game day 89 (see the note below the table) |
| Automated tests | 167 test modes, each run under two string-encoding configurations; 9 fixed automated play routes; 3 audio/video sync measurements of the opening movie |
| Latest fix | With the fullscreen aspect ratio set to "standard", full screen no longer switches the screen resolution; when the parts section of the data used for retries or replays is damaged, the game no longer crashes (both 2026-12-14) |
| Verified platform | Apple Silicon macOS only |

Main story: up to day 73 the game was played by a person; after that, an automated playthrough (a test program that reads the screen and sends input, not a human) took over from a copy of the day-73 save and has now reached day 89. The automated playthrough uses a build with an added test input switch, and it ran before the 2026-11-29 recovery-item fix. That switch (for automated tests only, off by default) entered this fork with a commit dated 2026-11-30; the automated playthrough used a version from before that commit. No progress-blocking issues have been found up to day 89 (an observation so far, not a guarantee).

The full story, numbers and evidence behind each fix are kept off this page. See [STATUS](docs/checkpoints/2026-09-28/STATUS.md) and [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md) (both in Traditional Chinese only).

## Recent fixes

Described as a player would see them. Dates are code commit dates. The "Checked" note at the end of each item says how it was verified: "on device (automated playthrough)" means the automated playthrough actually hit it in the game; "on device (automated test)" means fixed automated input, or a situation where the problem was deliberately provoked; "program-level tests only" means it was not checked on the game screen; "speaker output not heard" means we only measured that the sound engine received and played the sound; nobody listened.

- **2026-12-14**  With the fullscreen aspect ratio set to "standard": full screen used to switch the screen resolution to 1280x720, and then other apps could not be switched to, the game was minimized to the Dock when it was not in front, after Cmd-Q and "No" the settings screen no longer matched the actual state, and the cursor jumped; it now does not switch the resolution and goes full screen at the existing resolution, like "fixed" (unlike the Windows original, which switches the resolution). Checked: on device (automated test); only one 1920x1080 display was tried, Cmd-Tab was not actually pressed on the keyboard, two of the points are inferred, and the version before the fix was not run through the same steps. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- **2026-12-14**  When the parts section of the data used for retries or replays (the engine image) is damaged: the game used to be able to crash, or stop updating the screen after loading; the load is now refused or fails by rule, the reason is written to the log, and the game does not crash (when it fails halfway, the screen went black in the case tried). When the save folder itself is read-only (the files in it can be written), this data used to fail to save; it is now written over the existing file. Checked: on device (automated test). ([Research](docs/checkpoints/2026-09-28/research/parts-load-failure/README.md))
- **2026-12-07**  While the Window page of the settings screen is open: the frame rate used to drop to about 46 frames per second (usually about 59); it is now about 58.8, like the other pages, and screenshots of the settings screen match those taken with the fix switched off (apart from moving parts). Checked: on device (automated test); not checked while choices appear in the game. ([Research](docs/checkpoints/2026-09-28/research/text-reuse/README.md))
- **2026-12-06**  After entering full screen with the green button at the top left of the window (or a gesture), switching full screen on the settings screen with the fullscreen aspect ratio set to "standard" used to quit the game (a problem brought in by the 2026-11-30 version); the game now follows the system's full screen and no longer quits. Leaving a full screen the game entered itself with the green button used to be able to freeze the game for more than ten seconds; it no longer does. Holding F11 down toggles only once. Checked: on device (automated test); holding F11: program-level tests only. ([Research](docs/checkpoints/2026-09-28/research/system-fullscreen/README.md))
- **2026-11-30**  The fullscreen aspect ratio, the scaling filter and resetting the window to its initial position and size, on the Window page of the settings screen: they used to be remembered without any effect; they now take effect (mostly the way the original does it; known differences are on the research page; a window of the default size looks the same as before). In this version, after entering full screen with the green button, switching full screen on the settings screen with the aspect ratio set to "standard" quit the game; fixed on 2026-12-06. Checked: on device (automated test). ([Research](docs/checkpoints/2026-09-28/research/window-settings/README.md))
- **2026-11-29**  Using a recovery item (HP, MP or VP) on an ally in battle: it used to use up the item without restoring anything; it now restores the value. Checked: on device (automated playthrough); revival items: program-level tests only. ([Research](docs/checkpoints/2026-09-28/research/struct-assign-share/README.md))
- **2026-11-29**  Entering a certain story dungeon on in-game day 73: the background music used to be silent and saving failed from then on; the game now requests the right track, and saving works after clearing that dungeon. Checked: on device (automated playthrough); speaker output not heard. ([Research](docs/checkpoints/2026-09-28/research/struct-assign-string/README.md))
- **2026-11-22**  When the data used for retries or replays cannot be read back: the game used to hang on a black screen or quit silently; in most cases it now shows a message box and then exits (a few more badly damaged files can still make it quit directly). Checked: on device (automated test). ([Research](docs/checkpoints/2026-09-28/research/resume-unreadable/README.md))
- **2026-11-22**  When a music or sound-effect fade-out is interrupted before it finishes: it used to be handled differently from the original; it is now handled the way the original does. Checked: on device (automated test); speaker output not heard. ([Research](docs/checkpoints/2026-09-28/research/sound-fade-interrupt/README.md))
- **2026-11-22**  Both retry options after a party wipe, and gallery replays: after loading, the screen and the story used to fall out of step so you could not keep playing; they now let you keep playing after loading. Checked: on device (automated test). ([Research](docs/checkpoints/2026-09-28/research/resume-scene-state/README.md))

Older fixes are listed in [STATUS](docs/checkpoints/2026-09-28/STATUS.md) and [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md).

## Known issues

The main ones (see HANDOFF for the full list):

- **Revival items in battle** have not been tried in actual play; they have only been checked in program-level tests, which confirm that a fallen ally comes back.
- Items that were used up without effect in battle before the fix are not returned.
- Errors reported by the game scripts (for example when saving fails) are not shown on screen yet. The original shows a dialog; this is on the to-do list.
- After a retry or replay, the extra data for the message backlog is not read back (one error is logged). The effect on players has not been measured.
- Unlike the Windows original (decided on purpose): the window setting "minimize on focus loss in full screen" on the settings screen has no effect on macOS. Full screen on macOS is a separate desktop space, and when you switch to another app the game stays in its own space; minimizing directly inside full screen did not minimize the window in one measurement on an earlier version, and doing it reliably would mean leaving full screen first and then minimizing, with two extra transition animations. With the fullscreen aspect ratio set to "standard", the screen resolution is not switched (the original switches it). Stretching the window in only one direction makes the picture blurry with the bicubic filter. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- Switching full screen stalls the picture for one frame, about 0.56 to 0.65 s (when entering full screen with "Full screen" or going back with "Window" on the settings screen, or when leaving the system's full screen with the green button): this is the macOS full screen transition animation, and SDL, which the engine uses, waits for it to finish (this time only the two buttons on the settings screen were measured, with the "fixed" ratio; the cause for the green button is inferred from reading the code). It is not being changed; it is recorded as known behavior. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- When a character's expression changes as the dialogue moves to the next line, one frame is sometimes a little slower (about 0.04 s): every new expression means decoding a full-size expression image, and the decoding is in the shared library; this has not been dealt with yet. A scene change also has one frame of about 0.1 s (the scene file is read synchronously). Neither affects play. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- Once during a test play, a line of dialogue stopped halfway and nothing would advance it. It has not been reproduced; this version only adds diagnostic logging.
- Lists cannot be scrolled by click-and-drag; use the mouse wheel or the scroll bar.
- Sound: for the recent fix to "no background music after entering a certain dungeon", the program measured that the right track was requested, but nobody has yet listened to whether the speakers actually played it. For earlier sound fixes, the maintainer played for about an hour and forty minutes on 2026-11-23 and reported nothing that sounded off, but did not listen for each fix one by one.
- Only Apple Silicon macOS has been verified. Most changes in this fork only take effect for the newer engine format (AIN v14); other games and platforms have not been verified.

## How we work

Recent fixes in this fork follow the same steps (all ten under "Recent fixes" above went through them, except that the 2026-12-14 fix for "standard" ratio full screen skipped step 4 and did not rerun the automated play routes or the opening audio/video measurement; how step 1 looked into the original differs somewhat from fix to fix, see each research page):

1. **Check what the original does first**: mainly by reading the original executable through static analysis (disassembly). Where the original's rule can be found, follow it; where it cannot, say plainly that the port is doing its own thing, rather than guessing.
2. **Write a failing test first**: show that the problem really exists in the code before the change.
3. **Fix it**, then rerun the full automated test suite, the automated play routes and the opening audio/video measurement.
4. **Check that the tests actually catch mistakes**: deliberately break the fix in several places and see whether the tests catch it. Places they do not catch are written down as such.
5. **Independent review**: reviewers who did not write the change look at the code and the evidence; every finding gets a disposition (fixed, split into a separate task, or recorded as is) before the commit, and someone else checks once more after the commit and before the push.
6. **Say plainly what was not verified**: important claims are labeled as read from code, disassembly, measured or inferred, and verified and unverified items are kept apart. Nothing unverified is presented as verified.

Public documents describe only behavior rules, function names and the addresses needed; they contain no game images, dialogue, script strings or code from the original.

## For players

- **You need your own legitimate copy of the game** (Traditional Chinese edition). This repository neither contains nor provides any game data.
- So far only **Apple Silicon macOS** has been verified.
- You need to build from source yourself (see "Building" below), then pass the path of the game folder to the program:

      build/src/xsystem4 /path/to/game_directory

- The string encoding is detected automatically; if needed you can force it with `--encoding gbk` or `--encoding sjis`.
- Keep important progress in more than one save slot.
- There is no public channel for reporting problems at the moment (Issues are not enabled on this repository). Wherever you discuss the game, please do not post game screenshots, dialogue or save files.

## For developers

Detailed technical documents are in Traditional Chinese only.

- [STATUS](docs/checkpoints/2026-09-28/STATUS.md): root cause, fix and verification numbers for each fix.
- [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md): notes for whoever picks up the work, and the current order of work.
- [Test harness](docs/checkpoints/2026-09-28/harness/README.md): how to run the tests and what each test mode checks.
- [Research pages](docs/checkpoints/2026-09-28/research/): the original's behavior, before/after comparisons and reviews for each fix.
- Older material: [9/26 handoff and next steps](docs/checkpoints/2026-09-26/STATUS.md) · [Rebuild / rerun](docs/checkpoints/2026-09-26/REPRODUCE.md) · [Full research report](docs/checkpoints/2026-09-26/outputs/xsystem4-原版逆向與原生路線研究-2026-09-20.md) · [API map](docs/checkpoints/2026-09-26/outputs/原生研究-API地圖-2026-09-20.html)
- Upstream's [game compatibility table](game_compatibility.md).

Rerunning the automated tests (you need a **working copy** of a legitimately obtained game; do not point it at the original install folder):

    export XS4_GAME=/path/to/game-workcopy XS4_MASTER_GAME=/path/to/original
    H=docs/checkpoints/2026-09-28/harness
    bash $H/setup.sh               # first time only: sets up two build trees
    bash $H/verify-step.sh <tag>   # rebuilds and runs all 167 modes; last line is VERDICT PASS/FAIL

Before the first run on a new machine, read the caveats in the [harness notes](docs/checkpoints/2026-09-28/harness/README.md) (for example, the first run on a new machine can report an environment failure because there is no shader cache yet). A few test cases need an engine snapshot that cannot be published, so they are not run this way; see the same notes.

## Building

### macOS (this fork's verification setup)

This fork is verified on Apple Silicon macOS with the Command Line Tools clang. Homebrew packages needed:

    brew install meson ninja pkg-config libffi sdl2 freetype libpng jpeg-turbo webp cglm libsndfile ffmpeg glew bison flex

The build configuration we actually use is in [harness/setup.sh](docs/checkpoints/2026-09-28/harness/setup.sh) (Homebrew paths and so on). Neither the macOS steps nor the generic upstream steps below have been verified from scratch on a clean Mac.

### Upstream build instructions

The text from here through "Upstream running instructions" is upstream xsystem4's README; the commands are unchanged, the headings were adjusted to fit this page, the opening paragraphs are shown as a quote, and notes added by this fork are in parentheses.

> xsystem4 is an implementation of AliceSoft's System 4 game engine for unix-like
> operating systems.
>
> **Compatiblity:** See the [game compatibility table](game_compatibility.md) for a list of games
> that can be played on xsystem4.

First install the dependencies (corresponding Debian package in parentheses):

* chibi-scheme [optional, for debugger]
* bison (bison)
* cglm (libcglm-dev) [optional, fetched by meson if not available]
* flex (flex)
* freetype (libfreetype-dev)
* glew (libglew-dev)
* meson (meson)
* libffi (libffi-dev)
* libpng (libpng-dev)
* libsndfile (libsndfile-dev)
* libturbojpeg (libturbojpeg0-dev)
* libwebp (libwebp-dev)
* SDL2 (libsdl2-dev)
* zlib (zlib1g-dev)

Then fetch the git submodules,

    git submodule init
    git submodule update

(Alternatively, pass `--recurse-submodules` when cloning this repository)

Then build the xsystem4 executable with meson,

    mkdir build
    meson build
    ninja -C build
    
Finally install it to your system (optional),

    ninja -C build install

#### Windows

(This fork has not been verified on Windows.)

xsystem4 can be built on Windows using MSYS2.

First install MSYS2, and then open the MINGW64 shell and run the following command,

    pacman -S make flex bison \
        mingw-w64-x86_64-gcc \
        mingw-w64-x86_64-meson \
        mingw-w64-x86_64-pkg-config \
        mingw-w64-x86_64-SDL2 \
        mingw-w64-x86_64-freetype \
        mingw-w64-x86_64-libjpeg-turbo \
        mingw-w64-x86_64-libwebp \
        mingw-w64-x86_64-libsndfile \
        mingw-w64-x86_64-glew \
        mingw-w64-x86_64-nasm \
        mingw-w64-x86_64-diffutils

To build with FFmpeg support, you must compile FFmpeg as a static library:

    git clone https://github.com/FFmpeg/FFmpeg.git
    cd FFmpeg
    git checkout n7.1.2
    ./configure --disable-everything \
        --enable-decoder=mpegvideo \
        --enable-decoder=mpeg1video \
        --enable-decoder=mpeg2video \
        --enable-decoder=mp2 \
        --enable-parser=mpegaudio \
        --enable-parser=mpegvideo \
        --enable-demuxer=mpegps \
        --enable-demuxer=mpegts \
        --enable-demuxer=mpegtsraw \
        --enable-demuxer=mpegvideo \
        --enable-decoder=vc1 \
        --enable-decoder=wmapro \
        --enable-parser=vc1 \
        --enable-hwaccel=vc1_d3d11va \
        --enable-hwaccel=vc1_d3d11va2 \
        --enable-hwaccel=vc1_dxva2 \
        --enable-demuxer=asf \
        --enable-protocol=file \
        --enable-filter=scale \
        --enable-static \
        --disable-shared \
        --extra-libs=-static \
        --extra-cflags=--static
    make
    make install
    cd ..
    export PKG_CONFIG_PATH="/usr/local/lib/pkgconfig:$PKG_CONFIG_PATH"

Then build the xsystem4 executable with meson,

    mkdir build
    meson build
    ninja -C build

To create a portable executable, it is neccessary to copy some DLLs into the same directory as xsystem4.exe.
You can determine the required DLLs with the following command,

    ldd build/src/xsystem4.exe | grep mingw64

The `fonts` and `shaders` directories must also be shipped together with xsystem4.exe.

### Upstream installing instructions

If building from source, run:

    ninja -C build install

to install xsystem4 on your system.

#### Windows

The recommended way to install on Windows is to copy the xsystem4 directory
into the game directory. E.g. if Sengoku Rance is installed at
`C:\Games\AliceSoft\Sengoku Rance`, then your filesystem should look something
like this:

    C:\
        Games\
            AliceSoft\
                Sengoku Rance\
                    System40.ini
                    xsystem4\
                        xsystem4.exe
                        ...
                    ...

### Upstream running instructions

You can run a game by passing the path to its game directory to the xsystem4
executable,

    build/src/xsystem4 /path/to/game_directory

Alternatively, run xsystem4 from within the game directory,

    cd /path/to/game_directory
    xsystem4

#### Windows

If you've installed xsystem4 into the game directory as described above, simply
double-click `xsystem4.exe` to run the game.

## Relationship to upstream and acknowledgements

- This fork builds on nunuhara's [xsystem4](https://github.com/nunuhara/xsystem4). Most of the engine is the work of the upstream author and contributors, and we are grateful for it.
- This fork is developed with several AI assistants, under the maintainer's direction. It is an independent fork and does not submit changes upstream. Nothing here speaks for upstream or for the game's developer or publishers.
- The game and related trademarks belong to their respective owners.

## License

Like upstream, licensed under the GNU General Public License version 2 (or, at your option, any later version). See [COPYING](COPYING) for the full text. Individual third-party files are under the licenses stated in their own headers.
