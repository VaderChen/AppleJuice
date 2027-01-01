[![AppleJuice — Windows Gaming. Squeezed for Apple Silicon.](docs/images/branding/hero.svg)](https://vaderchen.github.io/AppleJuice/?lang=zh)

<a href="https://vaderchen.github.io/AppleJuice/?lang=zh"><img src="docs/images/branding/web-zh.svg" alt="開啟網頁版" align="absmiddle"></a> &nbsp; [English](README.md) · [繁體中文](README.zh-TW.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

# AppleJuice

AppleJuice 可免費使用，原始碼公開。在 Apple Silicon Mac 上玩支援的 Windows 遊戲。AppleJuice 以自研 CPU 轉譯器執行 x86／x64 程式，並將 Direct3D 繪圖接到 Metal。

**[下載 Mac 版](https://github.com/VaderChen/AppleJuice/releases/latest)** · [版本說明](https://github.com/VaderChen/AppleJuice/releases) · **[遊戲相容性](https://vaderchen.github.io/AppleJuice/tested/?lang=zh)** · [快速開始](#start) · [技術手冊](docs/product/guide.zh.md) · [實機遊玩展示](#games)

[☕ Buy Me a Coffee](https://buymeacoffee.com/vaderchen)

[![Release](https://img.shields.io/github/v/release/VaderChen/AppleJuice)](https://github.com/VaderChen/AppleJuice/releases/latest) ![macOS 13+](https://img.shields.io/badge/macOS-13%2B-394a40) ![Apple Silicon](https://img.shields.io/badge/architecture-ARM64-394a40) [![Source available](https://img.shields.io/badge/license-source--available-394a40)](LICENSE.md)

<a id="start"></a>

## 快速開始

Apple Silicon · macOS 13 以上。下載版已內含執行環境。

1. 前往發行頁下載 arm64 DMG，在 Finder 開啟後將 AppleJuice.app 拖到「應用程式」。
2. 啟動 AppleJuice，按「加入 EXE」選取自己的遊戲，設定工作目錄與磁碟映射，開放存檔所需的寫入權限，再按播放。

[安裝與疑難排解](docs/product/install.md) · [觀看 Steam 安裝實錄](https://vaderchen.github.io/AppleJuice/?lang=zh#steam-install)

<a id="games"></a>

## 實機遊玩展示

**[觀看實機錄影](https://vaderchen.github.io/AppleJuice/?lang=zh#gameplay)** · 0:00 從 Steam 收藏庫啟動

錄製環境為 Apple M4 Pro、64 GiB 統一記憶體、macOS 27.2.1，解析度 1920 × 1080。《邊境獵人》使用 AppleJuice 0.26.1126 build 727 與 2 個 CPU 核心，其餘遊戲使用 build 1536 與 4 個 CPU 核心。只有《古墓奇兵：暗影》的最後一段開啟畫面內插。

<table>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=12,44"><img src="docs/images/gameplay/frontier-hunter.png" width="400" alt=""><br><strong>0:12 · 邊境獵人：艾爾莎的命運之輪</strong></a><br>D3D11 · 2 個 CPU 核心 · 關閉內插</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=44,83.933"><img src="docs/images/gameplay/tales-of-arise.png" width="400" alt=""><br><strong>0:44 · 破曉傳奇</strong></a><br>D3D11 · 4 個 CPU 核心 · 關閉內插</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=83.933"><img src="docs/images/gameplay/witcher-3.jpg" width="400" alt=""><br><strong>1:24 · 巫師 3</strong></a><br>D3D12 · 4 個 CPU 核心 · 關閉內插</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=113.933"><img src="docs/images/gameplay/tomb-raider-native.jpg" width="400" alt=""><br><strong>1:54 · 古墓奇兵：暗影</strong></a><br>D3D12 · 4 個 CPU 核心 · 關閉內插</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=154"><img src="docs/images/gameplay/tomb-raider-interpolated.jpg" width="400" alt=""><br><strong>2:34 · 古墓奇兵：暗影</strong></a><br>D3D12 · 4 個 CPU 核心 · 開啟內插</td>
<td></td></tr>
</table>

## 遊戲相容性

<!-- compatibility:start -->

**實測遊戲 · 66** (2027-01-02) · 另列工具 · 5

- <img src="docs/images/support-levels/good.png" width="16" alt=""> 運作良好 · 54
- <img src="docs/images/support-levels/metalfx.png" width="16" alt=""> 運作良好 (MetalFX) · 4
- <img src="docs/images/support-levels/playable.png" width="16" alt=""> 可玩 · 2
- <img src="docs/images/support-levels/slow.png" width="16" alt=""> 效率不高 · 3
- <img src="docs/images/support-levels/menu.png" width="16" alt=""> 可開啟 · 2
- <img src="docs/images/support-levels/none.png" width="16" alt=""> 無法運作、處理中 · 1

<!-- compatibility:end -->

「運作良好 (MetalFX)」表示開啟 Launcher 的畫面內插或 2 倍放大（MetalFX）後達到運作良好標準；未開啟時屬於「可玩」或「效率不高」。「可玩」表示實測約 30～45 FPS，或較高但尚未穩定超過 50 FPS。

「運作良好」須穩定超過 50 FPS，或達到程式本身的幀率上限。

實測紀錄依當時版本與設定，不代表完整遊戲流程、其他版本或所有設定均可使用。

[遊戲相容性 ↗](https://vaderchen.github.io/AppleJuice/tested/?lang=zh) · [回報遊戲](https://github.com/VaderChen/AppleJuice/issues/new?template=game.md)

<!-- benchmark:start -->

## CPU 效能測試

在同一台 Apple M4 Pro 上，以相同核心數與相同工作量比較 AppleJuice、Rosetta 2 與原生 ARM64 的 Geekbench 7 CPU 分數。分數越高越好，各配置取一輪完整測試。

![AppleJuice / Rosetta 2 / ARM64: 1 CPU 1,551 / 1,344 / 3,293; 2 CPU 2,647 / 2,144 / 5,395; 4 CPU 4,845 / 3,756 / 10,912](docs/images/geekbench7-scores-2026-12-24/cpu.png)

### 各測項分數

![1 CPU 各測項分數](docs/images/geekbench7-scores-2026-12-24/workloads-1.png)

![2 CPU 各測項分數](docs/images/geekbench7-scores-2026-12-24/workloads-2.png)

![4 CPU 各測項分數](docs/images/geekbench7-scores-2026-12-24/workloads-4.png)

[互動圖表與完整分數](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=zh) · 2026-12-24 · Launcher 0.26.1224 build 1231

<!-- benchmark:end -->

## 技術架構

resident AOT 將客體指令轉成 ARM64 區段，交由常駐 worker 執行。原生 Launcher 可按遊戲設定 CPU 核心數。Direct3D 9–12 各路徑涵蓋程度不同，D3D12 為部分支援。

可選用 MetalFX 兩倍放大及 HRTF 耳機混音。畫面內插需要 macOS 26 以上與支援的硬體；遊戲更新率與內插後的顯示幀率分開計算。

![PE / ARM64 / Metal](docs/images/branding/runtime.svg)

[技術手冊](docs/product/guide.zh.md) · [PE → ARM64 / Direct3D → Metal](https://vaderchen.github.io/AppleJuice/architecture/?lang=zh) · [效能測試](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=zh)

## 開發方向

擴充 Windows API 支援，改善遊戲相容性與執行效能。

自訂原始碼可用授權允許非銷售使用、修改與免費散布，並限制販售及付費服務。

[Support](SUPPORT.md) · [Contributing](CONTRIBUTING.md) · [License](LICENSE.md) · [Third-party notices](THIRD-PARTY-NOTICES.md)

遊戲各自適用發行商授權。AppleJuice 為獨立專案，與 Apple 及 Microsoft 無隸屬關係。
