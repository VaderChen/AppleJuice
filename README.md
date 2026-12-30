[![AppleJuice — Windows Gaming. Squeezed for Apple Silicon.](docs/images/branding/hero.svg)](https://vaderchen.github.io/AppleJuice/)

<a href="https://vaderchen.github.io/AppleJuice/"><img src="docs/images/branding/web-en.svg" alt="Open web version" align="absmiddle"></a> &nbsp; [English](README.md) · [繁體中文](README.zh-TW.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

# AppleJuice

AppleJuice is a free-to-use Windows gaming compatibility runtime for Apple Silicon. Its source code is publicly available. Play supported Windows games on your Mac with AppleJuice’s own CPU translator and Direct3D-to-Metal graphics.

**[Download for Mac](https://github.com/VaderChen/AppleJuice/releases/latest)** · [Release notes](https://github.com/VaderChen/AppleJuice/releases) · **[Game compatibility](https://vaderchen.github.io/AppleJuice/tested/?lang=en)** · [Quick start](#start) · [Technical guide](docs/product/guide.en.md) · [Gameplay showcase](#games)

[☕ Buy Me a Coffee](https://buymeacoffee.com/vaderchen)

[![Release](https://img.shields.io/github/v/release/VaderChen/AppleJuice)](https://github.com/VaderChen/AppleJuice/releases/latest) ![macOS 13+](https://img.shields.io/badge/macOS-13%2B-394a40) ![Apple Silicon](https://img.shields.io/badge/architecture-ARM64-394a40) [![Source available](https://img.shields.io/badge/license-source--available-394a40)](LICENSE.en.md)

<a id="start"></a>

## Quick start

Apple Silicon · macOS 13 or later. The packaged app includes the runtime.

1. Open the release and download the arm64 DMG. Open it in Finder and drag AppleJuice.app to Applications.
2. Launch AppleJuice, choose **Add EXE**, then select your copy of the Windows game. Set its working directory and drive mappings. Enable write access where the game needs to save, then press Play.

[Installation & troubleshooting](docs/product/install.md) · [Watch Steam install in AppleJuice](https://vaderchen.github.io/AppleJuice/?lang=en#steam-install)

<a id="games"></a>

## Gameplay showcase

**[Watch the gameplay capture](https://vaderchen.github.io/AppleJuice/?lang=en#gameplay)** · 0:00 Steam Library launch

Recorded on Apple M4 Pro with 64 GiB of unified memory and macOS 27.2.1 at 1920 × 1080. Frontier Hunter uses AppleJuice 0.26.1126 build 727 with 2 CPU cores. The other games use build 1536 with 4 CPU cores. Only the final Tomb Raider chapter enables frame interpolation.

<table>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=12,44"><img src="docs/images/gameplay/frontier-hunter.png" width="400" alt=""><br><strong>0:12 · Frontier Hunter: Erza’s Wheel of Fortune</strong></a><br>D3D11 · 2 CPU cores · Interpolation off</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=44,83.933"><img src="docs/images/gameplay/tales-of-arise.png" width="400" alt=""><br><strong>0:44 · Tales of Arise</strong></a><br>D3D11 · 4 CPU cores · Interpolation off</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=83.933"><img src="docs/images/gameplay/witcher-3.jpg" width="400" alt=""><br><strong>1:24 · The Witcher 3</strong></a><br>D3D12 · 4 CPU cores · Interpolation off</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=113.933"><img src="docs/images/gameplay/tomb-raider-native.jpg" width="400" alt=""><br><strong>1:54 · Shadow of the Tomb Raider</strong></a><br>D3D12 · 4 CPU cores · Interpolation off</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=154"><img src="docs/images/gameplay/tomb-raider-interpolated.jpg" width="400" alt=""><br><strong>2:34 · Shadow of the Tomb Raider</strong></a><br>D3D12 · 4 CPU cores · Interpolation on</td>
<td></td></tr>
</table>

## Game compatibility

<!-- compatibility:start -->

**Tested games · 62** (2026-12-30) · Tools listed separately · 5

- <img src="docs/images/support-levels/good.png" width="16" alt=""> Works well · 48
- <img src="docs/images/support-levels/metalfx.png" width="16" alt=""> Works well (MetalFX) · 5
- <img src="docs/images/support-levels/playable.png" width="16" alt=""> Playable · 3
- <img src="docs/images/support-levels/slow.png" width="16" alt=""> Slow · 3
- <img src="docs/images/support-levels/menu.png" width="16" alt=""> Launches · 2
- <img src="docs/images/support-levels/none.png" width="16" alt=""> Not working (WIP) · 1

<!-- compatibility:end -->

"Works well (MetalFX)" means the game meets the works-well criterion with the Launcher's frame interpolation or 2× upscaling (MetalFX) turned on; without them it is rated Playable or Slow. "Playable" means roughly 30–45 FPS, or faster but not consistently above 50 FPS.

"Works well" requires sustained performance above 50 FPS or reaching the application's own frame-rate cap.

Test records reflect the version and settings at the time and do not establish that complete gameplay, other versions or all settings work.

[Game compatibility ↗](https://vaderchen.github.io/AppleJuice/tested/?lang=en) · [Report a game](https://github.com/VaderChen/AppleJuice/issues/new?template=game.md)

<!-- benchmark:start -->

## CPU benchmarks

Geekbench 7 CPU scores for AppleJuice, Rosetta 2 and native ARM64 on the same Apple M4 Pro, with the same thread counts and workloads. Higher is better. Each configuration is one full run.

![AppleJuice / Rosetta 2 / ARM64: 1 CPU 1,551 / 1,344 / 3,293; 2 CPU 2,647 / 2,144 / 5,395; 4 CPU 4,845 / 3,756 / 10,912](docs/images/geekbench7-scores-2026-12-24/cpu.png)

### Scores by workload

![1 CPU: score by workload](docs/images/geekbench7-scores-2026-12-24/workloads-1.png)

![2 CPU: score by workload](docs/images/geekbench7-scores-2026-12-24/workloads-2.png)

![4 CPU: score by workload](docs/images/geekbench7-scores-2026-12-24/workloads-4.png)

[Interactive charts and exact scores](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=en) · 2026-12-24 · Launcher 0.26.1224 build 1231

<!-- benchmark:end -->

## Architecture

Resident AOT translates guest code into ARM64 regions and runs them on resident workers. The native Launcher provides per-game CPU settings. Direct3D 9–12 paths have different coverage; D3D12 support is partial.

Optional output features include 2× MetalFX upscaling and HRTF headphone mixing. Frame interpolation requires macOS 26 or later and supported hardware. It increases displayed frames while the game keeps its own update rate.

![PE / ARM64 / Metal](docs/images/branding/runtime.svg)

[Technical guide](docs/product/guide.en.md) · [PE → ARM64 / Direct3D → Metal](https://vaderchen.github.io/AppleJuice/architecture/?lang=en) · [Performance & methodology](docs/product/benchmark.md)

## Development priorities

Expand Windows API support and improve game compatibility and performance.

Free non-sale use, modification and free redistribution are permitted under the custom source-available license. Sales and paid services are restricted.

[Support](SUPPORT.md) · [Contributing](CONTRIBUTING.md) · [License](LICENSE.en.md) · [Third-party notices](THIRD-PARTY-NOTICES.md)

Windows games remain subject to their publishers’ licenses. AppleJuice is independent of Apple and Microsoft.
