[繁體中文](README.md) · [日本語](README.ja.md) · **English**

# xsystem4: Dohna Dohna macOS port fork

This is a fork of [xsystem4](https://github.com/nunuhara/xsystem4), an open-source implementation of AliceSoft's System 4 game engine originally written by nunuhara.

This fork has one goal: to run the Traditional Chinese edition of *Dohna Dohna* (Japanese title *ドーナドーナ いっしょにわるいことをしよう*; Chinese title *多娜多娜*) natively on Apple Silicon macOS, and to make it playable from start to finish.

This repository contains engine source code only and no game data. You need your own legitimately purchased copy of the game.

There is no prebuilt executable at the moment; you need to build from source yourself (see "Building"; the macOS steps have not been verified from scratch on a clean Mac). How far the game can be played is shown in the table below.

## Where things stand

Updated 2026-12-26.

| Item | Status |
|---|---|
| Main story | In-game day 107, played by a person; not yet played from start to finish (see the notes below the table) |
| Automated tests | 181 test modes, each run under two string-encoding configurations. The 9 fixed automated play routes and the audio/video sync measurement of the opening movie were last run on 2026-12-07 and have not been rerun for the fixes from the 2026-12-14 "standard" ratio full screen item onwards |
| Long automated play | A test program played for 180 minutes without a break (see the notes below the table) |
| Latest fix | Pauses in dungeons that grew the longer you played; retries that brought back the unused part of old data; the extra menu after clearing the game that had no buttons (all 2026-12-26) |
| Verified platform | Apple Silicon macOS only |

Main story: a person (the maintainer) last played on the evening of 2026-12-15, for about 42 minutes, from day 101 to day 107; the program exited normally and the log has no errors (an observation so far, not a guarantee). That version had the five fixes of 2026-12-15 but not those of 2026-12-26. Earlier there was also an automated playthrough (a test program that reads the screen and sends input, not a human): on 2026-11-29 it went from a copy of the day-73 save to day 89, with a build that had an added test input switch, and before the recovery-item fix of the same day. That switch is for automated tests only and is off by default.

Long automated play: a test program starts from a copy of a day-107 save and repeats sorties, battles and day changes, to see whether pauses grow over time. It is not a human and does not advance the main story. The shop, business, staff management and long story scenes have not been played for that long; instead, each was repeated from a few to a few dozen times, and very little unused data was left each time.

The full story, numbers and evidence behind each fix are kept off this page. See [STATUS](docs/checkpoints/2026-09-28/STATUS.md) and [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md) (both in Traditional Chinese only).

## Recent fixes

Described as a player would see them. Dates are code commit dates. The "Checked" note at the end of each item says how it was verified: "on device (automated playthrough)" means the automated playthrough actually hit it in the game; "on device (automated test)" means fixed automated input, or a situation where the problem was deliberately provoked; "on device (log of a person playing)" means measurements left behind when the maintainer played; "program-level tests only" means it was not checked on the game screen; "speaker output not heard" means we only measured that the sound engine received and played the sound; nobody listened.

- **2026-12-26**  Pauses when walking on a dungeon map and when a battle starts: they used to get longer the longer one session went on, because some of the data the game was done with was never released; the main sources that were found are now fixed (a few small ones remain, see the research page). Checked: on device (automated test): over 180 minutes of continuous play the pause on a step went from 6.5 ms to 16.4 ms (about 14 ms within the first 10 minutes; after that, the median of each 10 minutes was between 12 and 19 ms); before the fix, 40 minutes took it from 6.3 ms to 52.8 ms (the computer was busy with other work then, so those numbers are on the high side). ([Research](docs/checkpoints/2026-09-28/research/heap-leaks/README.md))
- **2026-12-26**  Retrying from a map or a battle: the unused part of old data used to be read back as well, so the long pauses returned as soon as you continued; it is now removed while loading, about two thirds of one set of late-game data. Ordinary saves were never affected. Checked: on device (automated test), going on from data left by an earlier version; how much is removed was measured at program level with four sets of data from actual play. ([Research](docs/checkpoints/2026-09-28/research/heap-leaks/README.md))
- **2026-12-26**  The extra menu on the title screen after clearing the game: it used to have no buttons at all, so no episode could be chosen; all four buttons are now there, and all four episodes play to the end and return to the menu. Checked: on device (automated test), with a copy of a save folder changed to count as cleared; the game was not played from start to finish for this. ([Research](docs/checkpoints/2026-09-28/research/parts-copy/README.md))
- **2026-12-15**  Message backlog: it used to be empty after loading a save, and after a retry or replay it kept what was there before loading and one error was logged; it is now saved and loaded together with saves and retry data. Saves made by earlier versions do not contain it, so it cannot be restored for them. Checked: on device (automated test), the backlog has its text after loading a save; getting it back after a retry: program-level tests only. ([STATUS](docs/checkpoints/2026-09-28/STATUS.md))
- **2026-12-15**  When the game scripts report an error (for example when saving fails): it used to go to the log only, with nothing on screen; a message box with one button now appears, and the game goes on when you close it. The same error is shown once per run. Checked: on device (automated test), with the save folder made read-only, both in a window and in full screen. ([STATUS](docs/checkpoints/2026-09-28/STATUS.md))
- **2026-12-15**  On every step on a dungeon map and at the start of a battle: the game used to wait until all of the retry data was written; late in the game, the log of one session has 32 pauses of over 0.2 s; the file is now written in the background and the picture does not wait for it. Checked: on device (log of a person playing): over about 42 minutes each pause was 6.5 to 39.5 ms, growing as play went on (the growth is what the 2026-12-26 item fixes). ([STATUS](docs/checkpoints/2026-09-28/STATUS.md))
- **2026-12-15**  The confirm button on the dispatch screen: its text used to stay white under the cursor and was hard to read on the bright background; it now turns black under the cursor and back when the cursor leaves. Checked: on device (automated test); the color while pressed: program-level tests only. ([STATUS](docs/checkpoints/2026-09-28/STATUS.md))
- **2026-12-15**  Background music on dungeon maps: for 19 of the 22 dungeons the game data names a track other than the default (some dungeons share one), but the default used to play instead; the named tracks are now used. Checked: program-level tests; in addition, on device (automated test), five of the dungeons ask for the track the game data names; the others have not been checked one by one yet. ([STATUS](docs/checkpoints/2026-09-28/STATUS.md))
- **2026-12-14**  With the fullscreen aspect ratio set to "standard": full screen used to switch the screen resolution to 1280x720, and then other apps could not be switched to, the game was minimized to the Dock when it was not in front, after Cmd-Q and "No" the settings screen no longer matched the actual state, and the cursor jumped; it now does not switch the resolution and goes full screen at the existing resolution, like "fixed" (unlike the Windows original, which switches the resolution). Checked: on device (automated test); only one 1920x1080 display was tried, Cmd-Tab was not actually pressed on the keyboard, two of the points are inferred, and the version before the fix was not run through the same steps. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- **2026-12-14**  When the parts section of the data used for retries or replays (the engine image) is damaged: the game used to be able to crash, or stop updating the screen after loading; the load is now refused or fails by rule, the reason is written to the log, and the game does not crash (when it fails halfway, the screen went black in the case tried). When the save folder itself is read-only (the files in it can be written), this data used to fail to save; it is now written over the existing file. Checked: on device (automated test). ([Research](docs/checkpoints/2026-09-28/research/parts-load-failure/README.md))

Older fixes are listed in [STATUS](docs/checkpoints/2026-09-28/STATUS.md) and [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md).

## Known issues

The main ones (see HANDOFF for the full list):

- **The game has not been played from start to finish**: a person has played up to day 107. The extra menu after clearing the game was checked with a modified copy of a save folder; what lies between day 107 and the ending has not been checked.
- Long sessions: whether pauses grow over hours of play has only been measured with repeated sorties, battles and day changes; the shop, business, staff management and story scenes were measured by repeating them, not over such a long session. A few sources of unused data remain, each leaving only a little at a time. ([Research](docs/checkpoints/2026-09-28/research/heap-leaks/README.md))
- **Revival items in battle** have not been tried in actual play; they have only been checked in program-level tests, which confirm that a fallen ally comes back.
- Items that were used up without effect in battle before the fix are not returned.
- Unlike the Windows original (decided on purpose): the window setting "minimize on focus loss in full screen" on the settings screen has no effect on macOS. Full screen on macOS is a separate desktop space, and when you switch to another app the game stays in its own space; minimizing directly inside full screen did not minimize the window in one measurement on an earlier version, and doing it reliably would mean leaving full screen first and then minimizing, with two extra transition animations. With the fullscreen aspect ratio set to "standard", the screen resolution is not switched (the original switches it). Stretching the window in only one direction makes the picture blurry with the bicubic filter. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- Switching full screen stalls the picture for one frame, about 0.56 to 0.65 s (when entering full screen with "Full screen" or going back with "Window" on the settings screen, or when leaving the system's full screen with the green button): this is the macOS full screen transition animation, and SDL, which the engine uses, waits for it to finish (this time only the two buttons on the settings screen were measured, with the "fixed" ratio; the cause for the green button is inferred from reading the code). It is not being changed; it is recorded as known behavior. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- When a character's expression changes as the dialogue moves to the next line, one frame is sometimes a little slower (about 0.04 s): every new expression means decoding a full-size expression image, and the decoding is in the shared library; this has not been dealt with yet. A scene change also has one frame of about 0.1 s (the scene file is read synchronously). Neither affects play. ([Research](docs/checkpoints/2026-09-28/research/window-settings-2/README.md))
- Once during a test play, a line of dialogue stopped halfway and nothing would advance it. It has not been reproduced; only diagnostic logging was added.
- Lists cannot be scrolled by click-and-drag; use the mouse wheel or the scroll bar.
- Sound: for the background music on dungeon maps (2026-12-15), only five dungeons have been checked in the game for the track they ask for; the others have not been checked one by one. For the 2026-11-29 fix to "no background music after entering a certain dungeon", the program measured that the right track was requested, but nobody has yet listened to whether the speakers actually played it. For earlier sound fixes, the maintainer played for about an hour and forty minutes on 2026-11-23 and reported nothing that sounded off, but did not listen for each fix one by one.
- Only Apple Silicon macOS has been verified. Most changes in this fork only take effect for the newer engine format (AIN v14); other games and platforms have not been verified.

## How we work

Fixes in this fork follow the steps below. Starting with the 2026-12-14 fix for "standard" ratio full screen, the process was shortened: step 4 was skipped and the automated play routes and the opening audio/video measurement were not rerun; instead the full automated test suite was run, plus a small number of checks in the game. The commit messages of some of these fixes do not give test results from before the change (step 2), and the five fixes of 2026-12-15 were not checked once more by someone else after the commit (the end of step 5); before the push, only a script compared what had been committed. How step 1 looked into the original differs somewhat from fix to fix, and some fixes are the port's own way of doing things; see the research pages and commit messages.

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
- You need to build from source yourself (see "Building" below). Then, in Terminal and in this project's folder, type the line below with the path of your game folder; if the path contains spaces, put quotation marks around it:

      build/src/xsystem4 /path/to/game_directory

- The encoding of the game's text is detected automatically; if text appears garbled, add `--encoding gbk` (Traditional Chinese edition) or `--encoding sjis` (Japanese edition).
- Keep important progress in more than one save slot. Saves go under `~/.xsystem4/` in your home folder, not into the game folder; if they seem to be missing after you change `--encoding`, change it back.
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
    bash $H/verify-step.sh <tag>   # rebuilds and runs all 181 modes; last line is VERDICT PASS/FAIL

At the moment the last line is `VERDICT FAIL`, only because of one known item, `resume-unreadable`; the harness notes below have the details.

Before the first run on a new machine, read the caveats in the [harness notes](docs/checkpoints/2026-09-28/harness/README.md) (for example, the first run on a new machine can report an environment failure because there is no shader cache yet). A few test cases need an engine snapshot that cannot be published, so they are not run this way; see the same notes.

## Building

### macOS (this fork's verification setup)

This fork is verified on Apple Silicon macOS with the Command Line Tools clang. Homebrew packages needed:

    brew install meson ninja pkg-config libffi sdl2 freetype libpng jpeg-turbo webp cglm libsndfile ffmpeg glew bison flex

Then run these in the folder of this project, in this order (on macOS use this set, not the generic upstream steps below):

    export PATH="/opt/homebrew/opt/bison/bin:/opt/homebrew/opt/flex/bin:$PATH"
    export PKG_CONFIG_PATH="/opt/homebrew/opt/libffi/lib/pkgconfig"
    git submodule update --init
    meson setup build -Ddebugger=disabled -Dopengles=disabled --buildtype debugoptimized
    ninja -C build

- Do not leave out the first line: the bison that comes with macOS is too old for libsys4's grammar files, and the build stops there.
- Keep `-Ddebugger=disabled` as well: without it, an error in the game stops it and waits for input in the terminal, which looks like a freeze.

The build configuration of the automated tests is in [harness/setup.sh](docs/checkpoints/2026-09-28/harness/setup.sh). The steps above were gone through once on 2026-12-26 with a fresh copy of the source, on the maintainer's Mac, where the packages had long been installed; they have not been verified from scratch on a clean Mac, and neither have the generic upstream steps below.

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
