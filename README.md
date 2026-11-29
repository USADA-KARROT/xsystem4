xsystem4
========

> **最新狀態（2026-11-29）：戰鬥中對同伴用回復道具、道具被扣而數值不加的修正已推送。修後的實機都是自動試玩（測試程式看截圖操作，不是使用者），用的是組合建置（引擎檔加一個測試用的執行中輸入開關，不是提交物）：較早一版的引擎檔 10 例、最後一版的引擎檔 6 例，數值都有加；用過之後的換日自動存檔、手動存檔與隔天的自動存檔都寫得出來，另開一趟讀回和存檔當下相同。復活道具手上與商店都沒有，實機沒有測，只在探針裡驗。九條路線與片頭三趟用最後一版引擎檔的遊戲執行檔（沒有開關，提交之前）照既有判準通過。提交後關卡（程式提交上的全新建置）沒有不通過的項目：兩組各 161 模式、新模式與上一組的模式各四次、九條路線、片頭三趟都照預期，和提交前的結果沒有矛盾、判準沒有放寬；片頭三趟的組平均是歷次最大、仍在界線內；這一關沒有實機（正式建置沒有那個開關）。推送前覆核判程式提交可以推送（擋推送 0、建議修 0、只記錄 3）。**自動試玩時發現：戰鬥中對同伴用補 HP 的道具，道具數量有扣、HP 不加（之後也看到補 MP、補 VP 的道具一樣）；補血技能與地圖上用道具正常。原因是 AIN v14 的 struct 整體指派（`SR_ASSIGN` → `heap_struct_assign` → `copy_page`）把宣告為 wrap 或 interface 的成員所指的物件深複製成新物件；戰鬥腳本用一次整體指派把道具的效果寫進目標的結果 struct，它的第一個成員是 `wrap<struct>`、指要被補的單位，複製之後效果加到單位的複本上；這條路從 v14 支援第一次提交就存在。原版（這個移植跑的那一版的執行檔，靜態反組譯，從未執行）的 `SR_ASSIGN`（`0x66f650`）逐成員就地指派，wrap 與 interface 共用並多加一份參照（`0x656f7c`）。本組改引擎 2 個檔（`src/page.c`、`src/heap.c`），只在 AIN 14 起生效：wrap、interface、interface 的 wrap 與它們的 option 成員，以及元素是 wrap（內層不是字串）或 interface、或是這幾種與 interface 的 wrap 的 option 的陣列成員，在整頁複製時改成共用並多一份參照；`heap_struct_assign` 先做新頁再拆目的端的舊頁。struct 整體指派仍是整頁複製、不是逐成員就地指派（另案，已記入佇列，先後未定）。上一組探針裡預期 `wrap<struct>` 與 interface「照舊深複製」的兩案改成預期共用。程式 `6209fc3`（父提交 `e80d2d3`，模式 160 → 161）：新模式 `struct-assign-share` 29 案（沒有設 `XS4_SHARE_IMAGE` 時 22 案；公開的 `verify-step.sh` 不帶這個變數，根因的那幾案不在那 22 案裡），父提交的引擎檔上 22 案失敗（沒有快照時 17 案）、修後全過；突變 24 列 23 列符合事先存檔的預測，三處沒有案例保護；兩組各 161 模式通過（探針補兩處註解之前的建置，引擎檔相同）。預期值有原版規則可依的照原版寫，其餘是移植版自己的選擇或「和修改前相同」，沒有任何案在原版上跑過。上一組文件的更正：打完第 73 天那個地城之後的三種存檔與讀回，之後已由自動試玩實機驗到，用的是上一組提交的引擎檔加測試用開關的組合建置（不是這一組的修正，也不是提交後的正式建置）；`wrap<struct>` 與 interface 現在是共用。詳見[交接](docs/checkpoints/2026-09-28/HANDOFF.md)。
> **給玩家**：戰鬥中對同伴用的回復道具（補 HP、補 MP、補 VP），以前道具會被扣掉、數值卻沒有加，現在會加上去；在戰鬥中用過之後的存檔與讀回也試過一次、正常。復活道具還沒有在實際遊玩中測過（手上和商店都沒有），只在程式層的測試裡確認會讓倒下的同伴回來。之前在戰鬥中白白用掉的道具不會回來。如果戰鬥中用了回復道具、數值還是沒有變，或之後存檔、讀檔有問題，請回報用的是哪一類道具（補 HP、MP、VP 或復活）、用在第幾位同伴身上、用之前和之後的數值。詳見[研究](docs/checkpoints/2026-09-28/research/struct-assign-share/README.md)與[審查](docs/checkpoints/2026-09-28/research/struct-assign-share/review.md)。
> [最新進度](docs/checkpoints/2026-09-28/STATUS.md) · [9/26 交接與下一步](docs/checkpoints/2026-09-26/STATUS.md) · [重建／重跑](docs/checkpoints/2026-09-26/REPRODUCE.md) · [完整研究報告](docs/checkpoints/2026-09-26/outputs/xsystem4-原版逆向與原生路線研究-2026-09-20.md) · [API對照地圖](docs/checkpoints/2026-09-26/outputs/原生研究-API地圖-2026-09-20.html)

xsystem4 is an implementation of AliceSoft's System 4 game engine for unix-like
operating systems.

Compatiblity
------------

See the [game compatibility table](game_compatibility.md) for a list of games
that can be played on xsystem4.

Building
--------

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

### Windows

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

Installing
----------

If building from source, run:

    ninja -C build install

to install xsystem4 on your system.

### Windows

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

Running
-------

You can run a game by passing the path to its game directory to the xsystem4
executable,

    build/src/xsystem4 /path/to/game_directory

Alternatively, run xsystem4 from within the game directory,

    cd /path/to/game_directory
    xsystem4

### Windows

If you've installed xsystem4 into the game directory as described above, simply
double-click `xsystem4.exe` to run the game.
