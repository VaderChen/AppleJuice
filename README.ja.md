[![AppleJuice — Windows Gaming. Squeezed for Apple Silicon.](docs/images/branding/hero.svg)](https://vaderchen.github.io/AppleJuice/?lang=ja)

<a href="https://vaderchen.github.io/AppleJuice/?lang=ja"><img src="docs/images/branding/web-ja.svg" alt="ウェブ版を開く" align="absmiddle"></a> &nbsp; [English](README.md) · [繁體中文](README.zh-TW.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

# AppleJuice

AppleJuice は無料で利用でき、ソースコードも公開しています。Apple Silicon Mac で対応する Windows ゲームをプレイできます。独自の CPU 変換器で x86／x64 コードを実行し、Direct3D の描画を Metal に変換します。

**[Mac 版をダウンロード](https://github.com/VaderChen/AppleJuice/releases/latest)** · [リリースノート](https://github.com/VaderChen/AppleJuice/releases) · **[ゲーム互換性](https://vaderchen.github.io/AppleJuice/tested/?lang=ja)** · [クイックスタート](#start) · [技術ガイド](docs/product/guide.ja.md) · [実機プレイ映像](#games)

[☕ Buy Me a Coffee](https://buymeacoffee.com/vaderchen)

[![Release](https://img.shields.io/github/v/release/VaderChen/AppleJuice)](https://github.com/VaderChen/AppleJuice/releases/latest) ![macOS 13+](https://img.shields.io/badge/macOS-13%2B-394a40) ![Apple Silicon](https://img.shields.io/badge/architecture-ARM64-394a40) [![Source available](https://img.shields.io/badge/license-source--available-394a40)](LICENSE.ja.md)

<a id="start"></a>

## クイックスタート

Apple Silicon · macOS 13 以降。配布版にはランタイムが含まれます。

1. リリースページから arm64 用 DMG をダウンロードし、Finder で開いて AppleJuice.app を「アプリケーション」にドラッグします。
2. AppleJuice の「EXE を追加」でゲームを選び、作業フォルダとドライブを設定します。セーブに必要な書き込みを許可し、再生ボタンを押します。

[インストールとトラブル対処](docs/product/install.md) · [Steam のインストール手順を見る](https://vaderchen.github.io/AppleJuice/?lang=ja#steam-install)

<a id="games"></a>

## 実機プレイ映像

**[プレイ映像を見る](https://vaderchen.github.io/AppleJuice/?lang=ja#gameplay)** · 0:00 Steam ライブラリから起動

Apple M4 Pro、64 GiB のユニファイドメモリ、macOS 27.2.1 で 1920 × 1080 の映像を収録しました。フロンティアハンターは AppleJuice 0.26.1126 ビルド 727、CPU 2 コア、ほかの作品はビルド 1536、CPU 4 コアです。フレーム補間はトゥームレイダーの最後の章でのみ有効です。

<table>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=12,44"><img src="docs/images/gameplay/frontier-hunter.png" width="400" alt=""><br><strong>0:12 · フロンティアハンター ～エルザの運命の輪～</strong></a><br>D3D11 · CPU 2 コア · 補間オフ</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=44,83.933"><img src="docs/images/gameplay/tales-of-arise.png" width="400" alt=""><br><strong>0:44 · テイルズ オブ アライズ</strong></a><br>D3D11 · CPU 4 コア · 補間オフ</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=83.933"><img src="docs/images/gameplay/witcher-3.jpg" width="400" alt=""><br><strong>1:24 · ウィッチャー3</strong></a><br>D3D12 · CPU 4 コア · 補間オフ</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=113.933"><img src="docs/images/gameplay/tomb-raider-native.jpg" width="400" alt=""><br><strong>1:54 · シャドウ オブ ザ トゥームレイダー</strong></a><br>D3D12 · CPU 4 コア · 補間オフ</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=154"><img src="docs/images/gameplay/tomb-raider-interpolated.jpg" width="400" alt=""><br><strong>2:34 · シャドウ オブ ザ トゥームレイダー</strong></a><br>D3D12 · CPU 4 コア · 補間オン</td>
<td></td></tr>
</table>

## ゲーム互換性

<!-- compatibility:start -->

**動作確認済みゲーム · 66** (2027-01-02) · 別掲のツール · 5

- <img src="docs/images/support-levels/good.png" width="16" alt=""> 良好 · 54
- <img src="docs/images/support-levels/metalfx.png" width="16" alt=""> 良好（MetalFX） · 4
- <img src="docs/images/support-levels/playable.png" width="16" alt=""> プレイ可 · 2
- <img src="docs/images/support-levels/slow.png" width="16" alt=""> 低効率 · 3
- <img src="docs/images/support-levels/menu.png" width="16" alt=""> 起動可 · 2
- <img src="docs/images/support-levels/none.png" width="16" alt=""> 動作不可・対応中 · 1

<!-- compatibility:end -->

「良好（MetalFX）」は、Launcher のフレーム補間または 2 倍拡大（MetalFX）を有効にすると「良好」の基準を満たすことを示します。無効の場合は「プレイ可」または「低効率」です。「プレイ可」は約 30～45 FPS、またはそれ以上でも安定して 50 FPS を超えない状態です。

「良好」は安定して 50 FPS を超えるか、アプリ自身のフレームレート上限に達することを基準とします。

記録は当時のバージョンと設定によるもので、ゲーム全体の流れ、他のバージョン、すべての設定での動作を示すものではありません。

[ゲーム互換性 ↗](https://vaderchen.github.io/AppleJuice/tested/?lang=ja) · [ゲームの動作を報告](https://github.com/VaderChen/AppleJuice/issues/new?template=game.md)

<!-- benchmark:start -->

## CPU ベンチマーク

同じ Apple M4 Pro で、同じコア数と同じ処理量の Geekbench 7 CPU スコアを AppleJuice、Rosetta 2、ネイティブ ARM64 で比較しました。数値が高いほど高速です。各構成とも全項目を 1 回測定しています。

![AppleJuice / Rosetta 2 / ARM64: 1 CPU 1,551 / 1,344 / 3,293; 2 CPU 2,647 / 2,144 / 5,395; 4 CPU 4,845 / 3,756 / 10,912](docs/images/geekbench7-scores-2026-12-24/cpu.png)

### 項目別スコア

![1 CPU の項目別スコア](docs/images/geekbench7-scores-2026-12-24/workloads-1.png)

![2 CPU の項目別スコア](docs/images/geekbench7-scores-2026-12-24/workloads-2.png)

![4 CPU の項目別スコア](docs/images/geekbench7-scores-2026-12-24/workloads-4.png)

[インタラクティブなグラフと全スコア](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=ja) · 2026-12-24 · Launcher 0.26.1224 build 1231

<!-- benchmark:end -->

## アーキテクチャ

常駐 AOT はゲストの命令を ARM64 コードに変換し、常駐ワーカーで実行します。ランチャーではゲームごとに CPU 数を設定できます。Direct3D 9〜12 の対応範囲は異なり、D3D12 は部分対応です。

MetalFX による 2 倍拡大と HRTF ヘッドフォンミキシングを選択できます。フレーム補間には macOS 26 以降と対応機器が必要です。補間で表示フレームが増えてもゲーム自体の更新頻度は変わりません。

![PE / ARM64 / Metal](docs/images/branding/runtime.svg)

[技術ガイド](docs/product/guide.ja.md) · [PE → ARM64 / Direct3D → Metal](https://vaderchen.github.io/AppleJuice/architecture/?lang=ja) · [ベンチマーク](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=ja)

## 開発方針

Windows API の対応範囲を広げ、ゲームの互換性とパフォーマンスを改善します。

独自のソース公開ライセンスでは、非販売目的の利用、改変、無償配布が認められています。販売と有償サービスには制限があります。

[Support](SUPPORT.md) · [Contributing](CONTRIBUTING.md) · [License](LICENSE.ja.md) · [Third-party notices](THIRD-PARTY-NOTICES.md)

各ゲームには販売元のライセンスが適用されます。AppleJuice は Apple および Microsoft から独立したプロジェクトです。
