[繁體中文](README.md) · **日本語** · [English](README.en.md)

# xsystem4：ドーナドーナ macOS 移植版（フォーク）

これは [xsystem4](https://github.com/nunuhara/xsystem4) のフォークです。xsystem4 はアリスソフトの「System 4」ゲームエンジンのオープンソース実装で、原作者は nunuhara さんです。

このフォークの目標はひとつだけです。『ドーナドーナ いっしょにわるいことをしよう』の繁体字中国語版（中国語版タイトル『多娜多娜』）を Apple Silicon の macOS でネイティブに動かし、最初からエンディングまで遊べるようにすることです。

このリポジトリにあるのはエンジンのソースコードだけで、ゲームのデータは一切含みません。遊ぶには正規に購入したゲーム本体が必要です。

ビルド済みの実行ファイルは今のところ提供していません。ソースコードからご自身でビルドする必要があります（「ビルド」を参照。macOS の手順は、クリーンな環境の Mac で一から検証したものではありません）。どこまで遊べるかは下の表をご覧ください。

## 現在の状況

2026-11-30 時点。

| 項目 | 状況 |
|---|---|
| 本編のプレイ | ゲーム内 89 日目まで（説明は表の下） |
| 自動テスト | テストモード 162 個を、2 種類の文字コード設定でそれぞれ実行。固定の自動プレイルート 9 本。オープニングムービーの音声と映像のずれを 3 回計測 |
| 最近の修正 | 戦闘中に仲間へ回復アイテムを使ったとき、以前はアイテムが減るのに数値が回復しませんでした。回復するように修正しました（2026-11-29） |
| 確認済みの環境 | Apple Silicon の macOS のみ |

本編のプレイについて：73 日目までは人がプレイしました。その後は 73 日目のセーブデータのコピーから自動プレイ（テスト用プログラムが画面を見て操作するもので、人の手ではありません）が引き継ぎ、現在 89 日目まで進んでいます。自動プレイには、テスト用の入力スイッチを追加したビルドを使っています。また、最近の回復アイテムの修正より前に実行したものです。このスイッチ（自動テスト専用で、既定ではオフ）は 2026-11-30 のコミットでこのフォークに入りました。自動プレイで使ったのは、そのコミットより前の版です。89 日目までの時点で、進行不能になる問題は見つかっていません（現時点での観察であり、保証ではありません）。

各修正の詳しい経緯・数値・証拠はトップページには載せていません。[最新状況（STATUS）](docs/checkpoints/2026-09-28/STATUS.md)と[引き継ぎ（HANDOFF）](docs/checkpoints/2026-09-28/HANDOFF.md)をご覧ください（どちらも繁体字中国語のみです）。

## 最近の修正

プレイヤー目線で書いています。日付はコードをコミットした日です。各項目の最後の「確認」は、どう確かめたかを示します。「実機（自動プレイ）」は自動プレイがゲーム内で実際にその場面を通って確かめたもの、「実機（自動テスト）」は固定の自動操作や、わざと問題を起こした状況で確かめたもの、「プログラム上のテストのみ」はゲーム画面では確かめていないもの、「スピーカーの音は未確認」はサウンドエンジンが受け取って再生したことだけを計測し、実際に耳で聴いた人はいないものです。

- **2026-11-29**　戦闘中に仲間へ回復アイテム（HP・MP・VP）を使ったとき：以前はアイテムが減るのに数値が回復しませんでした。回復するように修正しました。確認：実機（自動プレイ）。蘇生アイテムはプログラム上のテストのみ。（[調査](docs/checkpoints/2026-09-28/research/struct-assign-share/README.md)）
- **2026-11-29**　ゲーム内 73 日目に特定のストーリーダンジョンに入ったとき：以前は BGM が鳴らず、その後セーブできなくなっていました。正しい曲の再生をゲームが要求するようになり、そのダンジョンをクリアした後もセーブできるように修正しました。確認：実機（自動プレイ）。スピーカーの音は未確認。（[調査](docs/checkpoints/2026-09-28/research/struct-assign-string/README.md)）
- **2026-11-22**　リトライや回想用のデータを読み込めないとき：以前は黒画面で止まったり、何も表示せずに終了したりしていました。ほとんどの場合、メッセージボックスで知らせてから終了するように修正しました（より深刻に壊れた一部のファイルでは、そのまま終了することがあります）。確認：実機（自動テスト）。（[調査](docs/checkpoints/2026-09-28/research/resume-unreadable/README.md)）
- **2026-11-22**　BGM や効果音のフェードアウトが終わる前に、別のフェードが割り込んだとき：以前はオリジナル版（Windows 版のエンジン）と違う処理になっていました。オリジナル版と同じように処理するように修正しました。確認：実機（自動テスト）。スピーカーの音は未確認。（[調査](docs/checkpoints/2026-09-28/research/sound-fade-interrupt/README.md)）
- **2026-11-22**　戦闘で全滅した後の 2 種類のリトライと、鑑賞モードの回想の再生：以前は読み込み後に画面とストーリーが合わず、続けて遊べませんでした。読み込み後にそのまま続けて遊べるように修正しました。確認：実機（自動テスト）。（[調査](docs/checkpoints/2026-09-28/research/resume-scene-state/README.md)）
- **2026-11-16**　戦闘で全滅した後にリトライを選んだとき：以前はゲームが終了していました。終了しないように修正しました。確認：実機（自動テスト）。（[調査](docs/checkpoints/2026-09-28/research/resume-image/README.md)）
- **2026-11-15**　以前は、長く遊ぶほどマップ上の移動や戦闘の出入りで一瞬止まる時間（カクつき）が長くなっていました。長くならないように修正しました。確認：実機（自動テスト、連続 3 戦）。（[調査](docs/checkpoints/2026-09-28/research/wrap-local-init/README.md)）
- **2026-11-15**　セーブデータを読み込んだ後の次の戦闘：以前は撃破リザルト画面をクリックで閉じられないことがありました（セーブ内容による）。閉じられるように修正しました。確認：実機（自動テスト）。（[調査](docs/checkpoints/2026-09-28/research/array-enum-member/README.md)）
- **2026-11-13**　同じ種類の敵の 2 体目以降を倒したとき：以前は撃破演出が飛ばされ、画像がその場に残っていました。オリジナル版どおりに演出されるように修正しました。確認：実機（自動テスト）。（[調査](docs/checkpoints/2026-09-28/research/array-struct-copy/README.md)）
- **2026-11-10**　一部の UI パーツをドラッグしたとき：以前はカーソルについてきませんでした。ついてくるように修正しました。確認：プログラム上のテストのみ（たとえば戦闘の行動パネルのドラッグ範囲は、ゲーム画面では未確認）。（[調査](docs/checkpoints/2026-09-28/research/drag-flag/README.md)）

それより前の修正は [STATUS](docs/checkpoints/2026-09-28/STATUS.md) と [HANDOFF](docs/checkpoints/2026-09-28/HANDOFF.md) にあります。

## 既知の問題

主なもの（すべては HANDOFF を参照）：

- **戦闘中の蘇生アイテム**：実際のプレイではまだ試していません。倒れた仲間が復帰することは、プログラム上のテスト（実機以外）でのみ確認しています。
- 修正前に戦闘中に使って効果がなかったアイテムは戻りません。
- ゲームのスクリプトが報告するエラー（たとえばセーブに失敗したときなど）は、今のところ画面に表示されません。オリジナル版ではダイアログが出ます。今後対応予定です。
- リトライや回想の後、バックログの付随データが読み込めません（ログにエラーが 1 件残ります）。プレイヤーにどう影響するかはまだ確認していません。
- 設定画面のウィンドウ関連の項目のいくつか（フルスクリーンの比率、拡大方法、フォーカスを失ったときの最小化、ウィンドウの初期位置とサイズ）は、まだオリジナル版どおりに反映されません。今後対応予定です。
- リストを押したままドラッグしてスクロールすることはできません。ホイールかスクロールバーを使ってください。
- 音について：最近修正した「特定のダンジョンに入ると BGM が鳴らない」問題は、正しい曲の再生が要求されたことをプログラムで計測していますが、スピーカーから実際に音が出たかはまだ誰も聴いていません。それより前の音まわりの修正については、メンテナーが 2026-11-23 に自分で約 1 時間 40 分プレイし、音に不自然なところはなかったと報告していますが、個々の修正を一つずつ聴いて確かめたわけではありません。
- 確認しているのは Apple Silicon の macOS だけです。このフォークの変更の多くは新しいエンジン形式（AIN v14）でのみ有効になります。ほかのゲームやほかの環境では確認していません。

## 開発の進め方

このフォークの最近の修正は、同じ手順で進めています（上の「最近の修正」に挙げた 10 件はすべてこの手順を通っています。手順 1 でオリジナル版を調べる方法は修正ごとに少しずつ違います。各調査ページをご覧ください）。

1. **まずオリジナル版の動作を調べる**：主にオリジナル版の実行ファイルを静的解析（逆アセンブル）で読みます。オリジナル版のルールが分かったものはそれに合わせて直し、分からなかったものは移植版独自のやり方として明記します。推測だけで直すことはしません。
2. **先に失敗するテストを書く**：修正前のプログラムで、問題が本当にあることを示します。
3. **直す**。そのうえで自動テスト一式、自動プレイルート、オープニングの音声・映像計測をすべて再実行します。
4. **テストが本当に効いているか確かめる**：修正をわざと何か所か壊して、テストが検出できるかを見ます。検出できなかった箇所は正直に記録します。
5. **独立したレビュー**：修正に関わっていないレビュアーがコードと証拠を見ます。指摘はすべて、修正する・別件にする・記録に残す、のいずれかの対応を決めてからコミットします。コミットの後、プッシュの前に、別の人がもう一度確認します。
6. **確認できなかったことは正直に書く**：重要な記述には「コード読解」「逆アセンブル」「計測」「推測」のどれかを明記し、確認済みと未確認を分けて書きます。未確認のものを確認済みとは書きません。

公開文書には動作のルール、関数名、必要なアドレスだけを書き、ゲームの画像、セリフ、スクリプトの文字列、オリジナル版のコードの中身は載せません。

## プレイヤーの方へ

- **ゲーム本体（正規品、繁体字中国語版）を各自でご用意ください**。このリポジトリはゲームのデータを一切含まず、提供もしていません。
- 動作を確認しているのは **Apple Silicon の macOS** だけです。
- ソースコードからご自身でビルドし（下の「ビルド」を参照）、ゲームフォルダのパスを渡して起動します：

      build/src/xsystem4 /path/to/game_directory

- 文字コードは自動で判定します。必要なら `--encoding gbk` または `--encoding sjis` で指定できます。
- 大事な進行状況は、複数のセーブスロットにセーブしておくことをおすすめします。
- 今のところ、公開の不具合報告窓口はありません（このリポジトリでは Issues を開いていません）。どこで話題にする場合も、ゲームのスクリーンショット、セリフ、セーブデータは貼らないようお願いします。

## 開発者の方へ

詳しい技術文書は繁体字中国語のみです。

- [最新状況（STATUS）](docs/checkpoints/2026-09-28/STATUS.md)：各修正の根本原因、直し方、検証の数値。
- [引き継ぎ（HANDOFF）](docs/checkpoints/2026-09-28/HANDOFF.md)：引き継ぐ人向けの注意点と、現在の作業の優先順位。
- [検証環境（harness）](docs/checkpoints/2026-09-28/harness/README.md)：テストの実行方法と、各テストモードが何を確かめているか。
- [調査ページ](docs/checkpoints/2026-09-28/research/)：各修正のオリジナル版の動作、修正前後の比較、レビュー。
- 以前の資料：[9/26 の引き継ぎと次の手順](docs/checkpoints/2026-09-26/STATUS.md) · [再ビルド・再実行](docs/checkpoints/2026-09-26/REPRODUCE.md) · [調査報告の全文](docs/checkpoints/2026-09-26/outputs/xsystem4-原版逆向與原生路線研究-2026-09-20.md) · [API 対応マップ](docs/checkpoints/2026-09-26/outputs/原生研究-API地圖-2026-09-20.html)
- 本家（上流）の[ゲーム互換性表](game_compatibility.md)（英語）。

自動テストの再実行（正規に入手したゲームの**作業用コピー**が必要です。元のインストール先は指定しないでください）：

    export XS4_GAME=/path/to/game-workcopy XS4_MASTER_GAME=/path/to/original
    H=docs/checkpoints/2026-09-28/harness
    bash $H/setup.sh               # 初回のみ：ビルドツリーを 2 つ作成
    bash $H/verify-step.sh <tag>   # 再ビルドして 162 モードをすべて実行。最終行が VERDICT PASS/FAIL

新しいマシンで初めて実行する前に、[harness の説明](docs/checkpoints/2026-09-28/harness/README.md)の注意事項をお読みください（たとえば新しいマシンでの初回は、シェーダーのキャッシュがまだないため環境エラーになることがあります）。一部のテストケースは公開できないエンジンのスナップショットを必要とするため、上の手順では実行されません。詳しくは同じ説明をご覧ください。

## ビルド

### macOS（このフォークの検証環境）

このフォークは Apple Silicon の macOS と、Command Line Tools の clang で検証しています。必要な Homebrew パッケージ：

    brew install meson ninja pkg-config libffi sdl2 freetype libpng jpeg-turbo webp cglm libsndfile ffmpeg glew bison flex

実際に使っているビルド設定は [harness/setup.sh](docs/checkpoints/2026-09-28/harness/setup.sh) にあります（Homebrew のパス設定など）。macOS の手順も下の本家の汎用手順も、クリーンな環境の Mac で一から検証したものではありません。

### 本家のビルド手順

ここから「本家の実行手順」までは本家 xsystem4 の README の翻訳で、コマンドは原文のままです。見出しの階層はこのページに合わせて調整し、冒頭の 2 段落は引用の形にしています。括弧内の「このフォークは Windows では確認していません」は、このフォークで追加したものです。英語の原文は [README.en.md](README.en.md) にあります。

> xsystem4 は、アリスソフトの System 4 ゲームエンジンを Unix 系 OS 向けに実装したものです。
>
> **互換性：** xsystem4 で遊べるゲームの一覧は[ゲーム互換性表](game_compatibility.md)をご覧ください。

まず依存パッケージをインストールします（括弧内は対応する Debian パッケージ）：

* chibi-scheme [任意、デバッガ用]
* bison (bison)
* cglm (libcglm-dev) [任意、見つからなければ meson が取得]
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

次に git のサブモジュールを取得します：

    git submodule init
    git submodule update

（clone するときに `--recurse-submodules` を付けてもかまいません。）

続いて meson で xsystem4 の実行ファイルをビルドします：

    mkdir build
    meson build
    ninja -C build

最後にシステムへインストールします（任意）：

    ninja -C build install

#### Windows

（このフォークは Windows では確認していません。）

xsystem4 は MSYS2 を使って Windows でもビルドできます。

まず MSYS2 をインストールし、MINGW64 シェルを開いて次のコマンドを実行します：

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

FFmpeg に対応させるには、FFmpeg を静的ライブラリとしてコンパイルする必要があります：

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

続いて meson で xsystem4 の実行ファイルをビルドします：

    mkdir build
    meson build
    ninja -C build

ポータブルな実行ファイルにするには、いくつかの DLL を xsystem4.exe と同じフォルダにコピーする必要があります。必要な DLL は次のコマンドで調べられます：

    ldd build/src/xsystem4.exe | grep mingw64

`fonts` と `shaders` の 2 つのフォルダも、xsystem4.exe と一緒に配布する必要があります。

### 本家のインストール手順

ソースからビルドした場合は、

    ninja -C build install

を実行すると、xsystem4 がシステムにインストールされます。

#### Windows

Windows では、xsystem4 のフォルダをゲームフォルダの中にコピーする方法をおすすめします。たとえば戦国ランスが `C:\Games\AliceSoft\Sengoku Rance` にインストールされている場合、ファイル構成はおおよそ次のようになります：

    C:\
        Games\
            AliceSoft\
                Sengoku Rance\
                    System40.ini
                    xsystem4\
                        xsystem4.exe
                        ...
                    ...

### 本家の実行手順

ゲームフォルダのパスを xsystem4 の実行ファイルに渡すと、ゲームを起動できます：

    build/src/xsystem4 /path/to/game_directory

ゲームフォルダの中から xsystem4 を実行することもできます：

    cd /path/to/game_directory
    xsystem4

#### Windows

上の説明どおりに xsystem4 をゲームフォルダにインストールしていれば、`xsystem4.exe` をダブルクリックするだけでゲームが起動します。

## 本家との関係と謝辞

- このフォークは nunuhara さんの [xsystem4](https://github.com/nunuhara/xsystem4) をもとにしています。エンジンの大部分は本家の作者と貢献者の皆さんの成果です。心より感謝いたします。
- このフォークは、メンテナーの指示のもとで複数の AI アシスタントと協力して開発しています。独立したフォークであり、本家へのプルリクエストなどは行っていません。ここに書かれた内容は、本家や、ゲームの開発元・販売元の立場を代表するものではありません。
- ゲームおよび関連する商標は、それぞれの権利者に帰属します。

## ライセンス

本家と同じく、GNU General Public License バージョン 2（またはそれ以降の任意のバージョン）でライセンスされています。全文は [COPYING](COPYING) をご覧ください。個々のサードパーティ製ファイルは、それぞれのファイル冒頭に記載されたライセンスに従います。
