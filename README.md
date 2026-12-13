**繁體中文** · [日本語](README.ja.md) · [English](README.en.md)

# xsystem4：多娜多娜 macOS 移植分支

這是 [xsystem4](https://github.com/nunuhara/xsystem4) 的一個分支。xsystem4 是 AliceSoft「System 4」遊戲引擎的開源實作，原作者是 nunuhara。

這個分支的目標只有一個：讓《多娜多娜》繁體中文版（日文原名《ドーナドーナ いっしょにわるいことをしよう》）在 Apple Silicon 的 macOS 上原生執行，從頭玩到破關。

這個儲存庫只有引擎的原始碼，不含任何遊戲資料；要玩需要自備正版遊戲。

目前沒有提供現成的執行檔，要自己從原始碼建置（見〈建置〉；macOS 的步驟沒有在一台乾淨的 Mac 上從頭驗過）。能玩到哪裡見下表。

## 現在到哪裡

2026-12-14 更新。

| 項目 | 狀態 |
|---|---|
| 主線試玩 | 遊戲內第 89 天（說明見表下） |
| 自動測試 | 167 個測試模式，兩種字串編碼設定各跑一次；9 條固定的自動遊玩路線；片頭影片的影音同步量測 3 次 |
| 最近修好 | 全螢幕比例選「標準」時不再切換螢幕解析度；重試或回想用的資料裡部件那一段壞掉時，遊戲不再當掉（都是 2026-12-14） |
| 驗過的平台 | 只有 Apple Silicon 的 macOS |

主線試玩：到第 73 天是人玩的；之後由自動試玩（測試程式看畫面操作，不是真人）從第 73 天的存檔複本接著玩，目前到第 89 天。自動試玩用的是加了測試用輸入開關的建置，而且是在 2026-11-29 的回復道具修正之前跑的。那個開關（只給自動測試用，預設關閉）已由 2026-11-30 的程式提交加進這個分支；當時自動試玩用的是提交之前的版本。到第 89 天為止沒有遇到卡住進度的問題（這是目前的觀察，不是保證）。

每一次修正的完整經過、數字與證據不放在首頁，請看[最新進度（STATUS）](docs/checkpoints/2026-09-28/STATUS.md)與[交接（HANDOFF）](docs/checkpoints/2026-09-28/HANDOFF.md)。

## 最近的修正

用玩家看得到的話說。日期是程式提交的日期。每一項最後的「驗證」說明是怎麼確認的：「實機（自動試玩）」是自動試玩在遊戲裡實際用到；「實機（自動測試）」是固定的自動操作，或故意製造出問題的情境；「只有程式層的測試」是沒有在遊戲畫面上確認；「喇叭沒有人聽過」是只量到聲音引擎收到並播放，沒有人實際聽。

- **2026-12-14**　全螢幕比例選「標準」時：以前會把螢幕解析度切到 1280×720，而且切不到別的程式、遊戲不在前景時被縮到 Dock、按 ⌘Q 再選「否」之後設定頁和實際狀態對不上、游標會跳開；現在和「固定」一樣不切換解析度、在原本的解析度上全螢幕（和 Windows 原版不同：原版會切換解析度）。驗證：實機（自動測試）；只試過一台 1920×1080 的螢幕，鍵盤的 ⌘Tab 沒有實際按過，其中兩點是推論，修正前的版本沒有跑同樣的步驟。（[研究](docs/checkpoints/2026-09-28/research/window-settings-2/README.md)）
- **2026-12-14**　重試或回想用的資料（引擎快照）裡部件那一段壞掉時：以前可能當掉，或讀回之後畫面不再更新；現在讀入會被拒絕或照規則失敗、在紀錄裡寫出原因，遊戲不當掉（讀到一半才失敗時，試過的那一次畫面變黑）。存檔資料夾本身設成唯讀（裡面的檔可以寫）時，這份資料以前寫不進去，現在直接覆寫原來的檔。驗證：實機（自動測試）。（[研究](docs/checkpoints/2026-09-28/research/parts-load-failure/README.md)）
- **2026-12-07**　設定頁「窗口」頁開著時：以前每秒張數掉到約 46（平常約 59）；現在和其他頁一樣約 58.8，設定頁的截圖和關掉這個修正時相同（會動的地方除外）。驗證：實機（自動測試）；遊戲裡出現選項的時候沒有驗到。（[研究](docs/checkpoints/2026-09-28/research/text-reuse/README.md)）
- **2026-12-06**　用視窗左上角的綠色按鈕（或手勢）進全螢幕之後，在全螢幕比例是「標準」時到設定頁切換全螢幕：以前遊戲會直接結束（2026-11-30 那一版帶進來的問題）；現在遊戲跟著系統的全螢幕，不會再結束。另外，遊戲自己進的全螢幕用綠色按鈕離開時，以前可能停住十幾秒；現在不會。F11 按住不放也只切換一次。驗證：實機（自動測試）；F11 按住那一點只有程式層的測試。（[研究](docs/checkpoints/2026-09-28/research/system-fullscreen/README.md)）
- **2026-11-30**　設定頁「窗口」頁的全螢幕比例、放大濾鏡、把視窗放回初始位置與大小：以前只記住設定、沒有作用；現在會生效（大致照原版的做法，已知的不同見研究頁；預設大小的視窗看起來和以前相同）。這一版用綠色按鈕進全螢幕之後，在比例是「標準」時到設定頁切換全螢幕，遊戲會直接結束，已在 2026-12-06 修正。驗證：實機（自動測試）。（[研究](docs/checkpoints/2026-09-28/research/window-settings/README.md)）
- **2026-11-29**　戰鬥中對同伴用回復道具（補 HP、MP、VP）：以前道具被扣、數值卻沒有加；現在會加上去。驗證：實機（自動試玩）；復活道具只有程式層的測試。（[研究](docs/checkpoints/2026-09-28/research/struct-assign-share/README.md)）
- **2026-11-29**　遊戲內第 73 天進某個劇情地城：以前沒有背景音樂、之後存不了檔；現在遊戲會要求播放正確的曲子，打完那個地城之後也存得了檔。驗證：實機（自動試玩）；喇叭沒有人聽過。（[研究](docs/checkpoints/2026-09-28/research/struct-assign-string/README.md)）
- **2026-11-22**　重試或回想用的資料讀不回來時：以前會黑畫面卡住或沒說一聲就關掉；現在大多數情形會跳出訊息框說明後關閉（少數壞得更嚴重的檔仍可能直接關掉）。驗證：實機（自動測試）。（[研究](docs/checkpoints/2026-09-28/research/resume-unreadable/README.md)）
- **2026-11-22**　背景音樂或音效的淡出還沒結束就被打斷時：以前的處理和原版不同；現在照原版處理。驗證：實機（自動測試）；喇叭沒有人聽過。（[研究](docs/checkpoints/2026-09-28/research/sound-fade-interrupt/README.md)）
- **2026-11-22**　戰鬥全滅後的兩種重試，以及鑑賞模式的回想重播：以前讀回之後畫面和劇情對不上、沒辦法接著玩；現在讀回之後可以接著玩。驗證：實機（自動測試）。（[研究](docs/checkpoints/2026-09-28/research/resume-scene-state/README.md)）

更早的修正見 [STATUS](docs/checkpoints/2026-09-28/STATUS.md) 與 [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md)。

## 已知問題

主要的幾項（完整的見 HANDOFF）：

- **戰鬥中的復活道具**：實際遊玩中還沒有測過，只在程式層的測試裡確認會讓倒下的同伴回來。
- 修正之前在戰鬥中白白用掉的道具不會回來。
- 遊戲腳本回報的錯誤（例如存檔失敗時）目前畫面上不會出現提示；原版是對話框，已排進待辦。
- 重試或回想之後，劇情回顧的附帶資料讀不回來（紀錄裡會有一筆錯誤）；對玩家有什麼影響還沒有量過。
- 和 Windows 原版不同（決定這樣做）：設定頁裡的視窗設定「全螢幕時失去焦點就最小化」在 macOS 版沒有作用。macOS 的全螢幕是獨立的桌面空間，切到別的程式時遊戲留在自己的空間裡；在全螢幕裡直接最小化，在較早的版本上實測一次沒有縮下去；要可靠得先離開全螢幕再縮小，多兩次轉場動畫。全螢幕比例選「標準」時不切換螢幕解析度（原版會切）。只把視窗拉高或拉寬一邊時，雙三次濾鏡會讓畫面變糊。（[研究](docs/checkpoints/2026-09-28/research/window-settings-2/README.md)）
- 切換全螢幕的那一下畫面會停一格，約 0.56–0.65 秒（在設定頁按「全屏」進全螢幕、按「窗口」回視窗，或用綠色按鈕離開系統的全螢幕時）：這段時間是 macOS 的全螢幕轉場動畫，引擎用的 SDL 等它跑完才回來（這次量的是比例「固定」下設定頁的兩個按鈕；綠色按鈕那一種的原因是讀程式推的）；不修，記成已知行為。（[研究](docs/checkpoints/2026-09-28/research/window-settings-2/README.md)）
- 換句子時人物換表情的那一下，偶爾有一格稍慢（約 0.04 秒）：每換一個表情就要解碼一張整張大小的表情圖，解碼在共用程式庫裡，還沒有處理。換場景時也有一格約 0.1 秒（同步讀場景檔）。都不影響遊戲進行。（[研究](docs/checkpoints/2026-09-28/research/window-settings-2/README.md)）
- 試玩時遇過一次對話顯示到一半就停住、按什麼都不前進；沒有重現，這一版只加了診斷用的紀錄。
- 清單不能按住拖曳捲動，只能用滾輪或捲軸。
- 聲音：最近修的「進特定地城後沒有背景音樂」，程式量到曲子有被要求播放，喇叭實際有沒有出聲還沒有人聽過。較早的聲音修正，維護者 2026-11-23 自己試玩約 1 小時 40 分後回報聲音沒有突兀之處，但沒有針對個別修正逐項聽。
- 只在 Apple Silicon 的 macOS 上驗過。這個分支的修改大多只在新版引擎格式（AIN v14）上生效，其他遊戲與其他平台沒有驗。

## 我們怎麼做事

這個分支近來的修正都照同一套步驟（上面〈最近的修正〉列的十組都走過，只有 2026-12-14「標準」比例全螢幕那一筆沒有做第 4 步、也沒有重跑自動遊玩路線與片頭的影音量測；第 1 步每一組查原版的方法不完全一樣，見各研究頁）：

1. **先查原版怎麼做**：主要用靜態分析讀原版的執行檔（反組譯）；查得到原版規則的照原版改，查不到的照實寫成移植版自己的做法，不憑感覺改。
2. **先寫一個會失敗的測試**：在修改前的程式上證明問題真的存在。
3. **修**，然後把整套自動測試、自動遊玩路線與片頭的影音量測全部重跑。
4. **確認測試真的有效**：故意把修正改壞幾處，看測試抓不抓得到；抓不到的地方照實寫下來。
5. **獨立審查**：另外由沒有參與修改的審查者看程式與證據；每一條意見都要有處置（修、列為另案或照實記下）才提交；提交之後、推送之前再由另一位覆核一次。
6. **沒驗到的事照實寫出來**：重要的說法都標明是讀程式、反組譯、量測還是推論；已驗和沒驗分開寫，不把沒驗到的寫成已驗。

公開文件只寫行為規則、函式名稱與必要的位址，不放遊戲的圖片、對白、腳本字串或原版的程式內容。

## 給玩家

- 需要**自備正版遊戲**（繁體中文版）。這個儲存庫不含、也不提供任何遊戲資料。
- 目前只在 **Apple Silicon 的 macOS** 上驗過。
- 要自己從原始碼建置（見下面〈建置〉），然後把遊戲資料夾的路徑交給程式：

      build/src/xsystem4 /path/to/game_directory

- 字串編碼會自動判斷；需要時可以用 `--encoding gbk` 或 `--encoding sjis` 指定。
- 重要的進度請多存幾格。
- 目前沒有公開的問題回報管道（這個儲存庫沒有開 Issues）。不論在哪裡討論，請不要貼遊戲的截圖、對白或存檔。

## 給開發者

詳細的技術文件只有繁體中文。

- [最新進度（STATUS）](docs/checkpoints/2026-09-28/STATUS.md)：每一組修正的根因、修法與驗證數字。
- [交接（HANDOFF）](docs/checkpoints/2026-09-28/HANDOFF.md)：接手須知、目前的待辦順序。
- [驗證環境（harness）](docs/checkpoints/2026-09-28/harness/README.md)：測試怎麼跑、每個測試模式在驗什麼。
- [研究頁](docs/checkpoints/2026-09-28/research/)：每一組修正的原版行為、修前修後與審查。
- 較早的資料：[9/26 交接與下一步](docs/checkpoints/2026-09-26/STATUS.md) · [重建／重跑](docs/checkpoints/2026-09-26/REPRODUCE.md) · [完整研究報告](docs/checkpoints/2026-09-26/outputs/xsystem4-原版逆向與原生路線研究-2026-09-20.md) · [API 對照地圖](docs/checkpoints/2026-09-26/outputs/原生研究-API地圖-2026-09-20.html)
- 上游的[遊戲相容性表](game_compatibility.md)（英文）。

重跑自動測試（需要自己合法取得的遊戲**工作副本**，不要指向原始安裝目錄）：

    export XS4_GAME=/path/to/game-workcopy XS4_MASTER_GAME=/path/to/original
    H=docs/checkpoints/2026-09-28/harness
    bash $H/setup.sh               # 第一次：建兩棵建置樹
    bash $H/verify-step.sh <tag>   # 重建並跑全部 167 個模式；最後一行是 VERDICT PASS/FAIL

第一次在新機器上跑之前，請先看 [harness 說明](docs/checkpoints/2026-09-28/harness/README.md)的注意事項（例如新機器第一次跑，可能因為還沒有著色器快取而報環境失敗）。有幾個測試案例要一份不能公開的引擎快照，照上面的方式重跑時不會執行；詳見同一份說明。

## 建置

### macOS（這個分支的驗證環境）

這個分支在 Apple Silicon 的 macOS、Command Line Tools 的 clang 上驗證。需要的 Homebrew 套件：

    brew install meson ninja pkg-config libffi sdl2 freetype libpng jpeg-turbo webp cglm libsndfile ffmpeg glew bison flex

我們實際用的建置設定在 [harness/setup.sh](docs/checkpoints/2026-09-28/harness/setup.sh)（設定 Homebrew 的路徑等）。macOS 的步驟和下面上游的通用步驟，都沒有在一台乾淨的 Mac 上從頭驗過。

### 上游的建置說明

以下到〈上游的執行說明〉為止，翻譯自上游 xsystem4 的 README，指令照原文；標題層級配合這一頁調整過，開頭兩段改成引用格式；括號裡的「這個分支沒有在 Windows 上驗過」是本分支加的。英文原文見 [README.en.md](README.en.md)。

> xsystem4 是 AliceSoft 的 System 4 遊戲引擎在類 Unix 作業系統上的實作。
>
> **相容性：** 可以用 xsystem4 玩的遊戲列在[遊戲相容性表](game_compatibility.md)。

先安裝相依套件（括號內是對應的 Debian 套件）：

* chibi-scheme [選用，除錯器用]
* bison (bison)
* cglm (libcglm-dev) [選用，沒有時 meson 會自動抓]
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

接著取得 git 子模組：

    git submodule init
    git submodule update

（也可以在 clone 時加上 `--recurse-submodules`。）

然後用 meson 建置 xsystem4 執行檔：

    mkdir build
    meson build
    ninja -C build

最後安裝到系統（選用）：

    ninja -C build install

#### Windows

（這個分支沒有在 Windows 上驗過。）

xsystem4 可以用 MSYS2 在 Windows 上建置。

先安裝 MSYS2，開啟 MINGW64 shell，執行下面的指令：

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

要支援 FFmpeg，必須把 FFmpeg 編譯成靜態函式庫：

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

然後用 meson 建置 xsystem4 執行檔：

    mkdir build
    meson build
    ninja -C build

要做成可攜的執行檔，必須把一些 DLL 複製到 xsystem4.exe 所在的資料夾。需要哪些 DLL 可以用下面的指令查：

    ldd build/src/xsystem4.exe | grep mingw64

`fonts` 與 `shaders` 兩個資料夾也必須和 xsystem4.exe 放在一起。

### 上游的安裝說明

從原始碼建置時，執行：

    ninja -C build install

就會把 xsystem4 安裝到系統上。

#### Windows

在 Windows 上，建議的安裝方式是把 xsystem4 資料夾複製到遊戲資料夾裡。例如戰國蘭斯裝在 `C:\Games\AliceSoft\Sengoku Rance`，檔案結構大致會像這樣：

    C:\
        Games\
            AliceSoft\
                Sengoku Rance\
                    System40.ini
                    xsystem4\
                        xsystem4.exe
                        ...
                    ...

### 上游的執行說明

把遊戲資料夾的路徑交給 xsystem4 執行檔，就能執行遊戲：

    build/src/xsystem4 /path/to/game_directory

也可以在遊戲資料夾裡執行 xsystem4：

    cd /path/to/game_directory
    xsystem4

#### Windows

如果照上面的方式把 xsystem4 裝進了遊戲資料夾，直接雙擊 `xsystem4.exe` 就能執行遊戲。

## 和上游的關係與致謝

- 這個分支建立在 nunuhara 的 [xsystem4](https://github.com/nunuhara/xsystem4) 之上，引擎的絕大部分是上游作者與貢獻者的成果，在此致謝。
- 這個分支由維護者指示方向，與多個 AI 助理協作開發。它是獨立的分支，不向上游提交修改；這裡的說法不代表上游、遊戲開發商或發行商的立場。
- 遊戲與相關商標屬於各自的權利人。

## 授權

和上游相同，以 GNU General Public License 第 2 版（或任何更新的版本）授權，全文見 [COPYING](COPYING)。個別第三方檔案依各自檔頭的授權。
