xsystem4
========

> **最新狀態（2026-11-29）：第 73 天背景音樂消失、之後存不了檔的修正已推送。進那個劇情地城走到終點的 5 趟、九條路線與片頭三趟用的是這個修正較早的一版建置：5 趟背景音樂的指標都正確，終點的戰鬥自動操作打不贏，所以打完地城之後的存檔實機沒有走到；試玩用的另一棵樹上的兩趟（也在提交之前）用的是提交的引擎檔，在提交後關卡之前，這是提交的程式碼在遊戲裡唯一跑過的地方。提交後關卡（程式提交上的全新建置）沒有不通過的項目：兩組各 160 模式、新模式四次、九條路線、片頭三趟與進地城的音樂指標一趟都照預期，和提交前的結果沒有矛盾、判準沒有放寬；進地城那一趟沒有打戰鬥，打完地城之後的三種存檔與讀回實機仍然沒有驗到。推送前覆核判程式提交可以推送（擋推送 0、建議修 0、只記錄 3）。**使用者實玩到遊戲內第 73 天，進一個劇情地城之後沒有背景音樂（語音與音效正常），之後的手動與自動存檔都失敗（使用者那一趟的紀錄有 8 次被拒，最後一次推論是在隔天開始時）。原因是 AIN v14 的 struct 整體指派（`SR_ASSIGN` → `heap_struct_assign` → `copy_page`）把宣告為 `option<string>` 的成員裡的字串當成頁面複製，複製出「型別是頁面、沒有頁面」的格：讀起來是空字串（音樂被換成空的曲名），`system.SerializeStruct` 把它當成無效的字串、整份拒寫；這條路從 v14 支援第一次提交就存在。原版（這個移植跑的那一版的執行檔，靜態反組譯，從未執行）的 `SR_ASSIGN`（`0x66f650`）逐成員就地指派，`option<string>` 的字串寫進目的端自己的字串物件、wrap 共用並多加一份參照。本組改引擎 2 個檔（`src/page.c`、`src/vm.c`），只在 AIN 14 起生效：整頁複製依宣告的內層與實際的格處理（`option<string>` 的字串複製成自己的一份、經過 wrap 的共用並加參照、壞格與不是活的 handle 在 `option<string>` 給新的空字串、其他格和修改前相同），`vm_copy` 遇到字串格時複製成字串。struct 整體指派仍是整頁複製、不是逐成員就地指派（另案，已記入佇列，先後未定）；較早建置寫的帶壞格快照讀回後仍存不了，直到腳本下一次寫進那個成員（讀程式推得，實機未驗）。程式 `15da6eb`（父提交 `8188c70`，模式 159 → 160）：新模式 `struct-assign-string` 34 案，父提交的引擎檔上 19 案失敗、修後 34／34；突變 19 列全部符合事先存檔的預測，存活檢查沒有案例保護；兩組各 160 模式通過（最後兩次修改之前的建置，由目的檔比對承接）。預期值有原版規則可依的照原版寫，其餘是移植版自己的選擇或「和修改前相同」，沒有任何案在原版上跑過。喇叭有沒有出聲沒有人聽過；打完那個地城之後的三種存檔與讀回、新版讀出事之後寫的舊快照、另一個可能的觸發點，實機都沒有驗到。詳見[交接](docs/checkpoints/2026-09-28/HANDOFF.md)；程式推送的三方核對也記在那裡。
> **給玩家**：第 73 天進那個劇情地城之後沒有背景音樂、之後存檔一直失敗的問題，已經修正：進那個地城時，自動測試量到遊戲交給音樂的是正確的曲子，聲音引擎也準備並播放了它；**沒有人實際聽過**。打完那個地城之後的存檔（終點的自動存檔、據點的手動存檔、換日的自動存檔），自動測試沒有走到（自動操作打不贏終點的戰鬥），只在程式層的測試裡確認存得進去；請打完那個地城之後存一次檔、再換一天，確認存檔成功、背景音樂有播，有問題請回報。出事之前存的一般存檔不受影響（出事之後的存檔本來就寫不進去），用修正後的版本讀最後一份就可以接著玩。詳見[研究](docs/checkpoints/2026-09-28/research/struct-assign-string/README.md)與[審查](docs/checkpoints/2026-09-28/research/struct-assign-string/review.md)。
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
