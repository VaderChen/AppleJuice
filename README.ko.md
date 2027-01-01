[![AppleJuice — Windows Gaming. Squeezed for Apple Silicon.](docs/images/branding/hero.svg)](https://vaderchen.github.io/AppleJuice/?lang=ko)

<a href="https://vaderchen.github.io/AppleJuice/?lang=ko"><img src="docs/images/branding/web-ko.svg" alt="웹 버전 열기" align="absmiddle"></a> &nbsp; [English](README.md) · [繁體中文](README.zh-TW.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

# AppleJuice

AppleJuice는 무료로 사용할 수 있으며 소스 코드도 공개되어 있습니다. Apple Silicon Mac에서 지원되는 Windows 게임을 실행하세요. AppleJuice는 자체 CPU 변환기로 x86/x64 코드를 실행하고 Direct3D 그래픽을 Metal로 변환합니다.

**[Mac용 다운로드](https://github.com/VaderChen/AppleJuice/releases/latest)** · [릴리스 노트](https://github.com/VaderChen/AppleJuice/releases) · **[게임 호환성](https://vaderchen.github.io/AppleJuice/tested/?lang=ko)** · [빠른 시작](#start) · [기술 안내서](docs/product/guide.ko.md) · [실제 플레이 영상](#games)

[☕ Buy Me a Coffee](https://buymeacoffee.com/vaderchen)

[![Release](https://img.shields.io/github/v/release/VaderChen/AppleJuice)](https://github.com/VaderChen/AppleJuice/releases/latest) ![macOS 13+](https://img.shields.io/badge/macOS-13%2B-394a40) ![Apple Silicon](https://img.shields.io/badge/architecture-ARM64-394a40) [![Source available](https://img.shields.io/badge/license-source--available-394a40)](LICENSE.ko.md)

<a id="start"></a>

## 빠른 시작

Apple Silicon · macOS 13 이상. 배포 앱에 런타임이 포함되어 있습니다.

1. 릴리스 페이지에서 arm64 DMG를 내려받아 Finder에서 열고 AppleJuice.app을 응용 프로그램 폴더로 드래그하세요.
2. AppleJuice에서 ‘EXE 추가’를 눌러 게임을 선택하세요. 작업 폴더와 드라이브 매핑을 설정하고 저장에 필요한 쓰기 권한을 허용한 뒤 재생 버튼을 누르세요.

[설치 및 문제 해결](docs/product/install.md) · [Steam 설치 영상 보기](https://vaderchen.github.io/AppleJuice/?lang=ko#steam-install)

<a id="games"></a>

## 실제 플레이 영상

**[플레이 영상 보기](https://vaderchen.github.io/AppleJuice/?lang=ko#gameplay)** · 0:00 Steam 라이브러리에서 실행

Apple M4 Pro, 64 GiB 통합 메모리, macOS 27.2.1에서 1920 × 1080으로 녹화했습니다. 프런티어 헌터는 AppleJuice 0.26.1126 빌드 727과 CPU 2코어를, 나머지 게임은 빌드 1536과 CPU 4코어를 사용했습니다. 툼 레이더의 마지막 장면에서만 프레임 보간을 켰습니다.

<table>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=12,44"><img src="docs/images/gameplay/frontier-hunter.png" width="400" alt=""><br><strong>0:12 · 프런티어 헌터: 엘사의 운명의 바퀴</strong></a><br>D3D11 · CPU 2코어 · 보간 끔</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=44,83.933"><img src="docs/images/gameplay/tales-of-arise.png" width="400" alt=""><br><strong>0:44 · 테일즈 오브 어라이즈</strong></a><br>D3D11 · CPU 4코어 · 보간 끔</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=83.933"><img src="docs/images/gameplay/witcher-3.jpg" width="400" alt=""><br><strong>1:24 · 더 위쳐 3</strong></a><br>D3D12 · CPU 4코어 · 보간 끔</td>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=113.933"><img src="docs/images/gameplay/tomb-raider-native.jpg" width="400" alt=""><br><strong>1:54 · 섀도우 오브 더 툼 레이더</strong></a><br>D3D12 · CPU 4코어 · 보간 끔</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="https://vaderchen.github.io/AppleJuice/media/gameplay/applejuice-gameplay.mp4#t=154"><img src="docs/images/gameplay/tomb-raider-interpolated.jpg" width="400" alt=""><br><strong>2:34 · 섀도우 오브 더 툼 레이더</strong></a><br>D3D12 · CPU 4코어 · 보간 켬</td>
<td></td></tr>
</table>

## 게임 호환성

<!-- compatibility:start -->

**테스트한 게임 · 66** (2027-01-02) · 별도 집계 도구 · 5

- <img src="docs/images/support-levels/good.png" width="16" alt=""> 원활 · 54
- <img src="docs/images/support-levels/metalfx.png" width="16" alt=""> 원활 (MetalFX) · 4
- <img src="docs/images/support-levels/playable.png" width="16" alt=""> 플레이 가능 · 2
- <img src="docs/images/support-levels/slow.png" width="16" alt=""> 저효율 · 3
- <img src="docs/images/support-levels/menu.png" width="16" alt=""> 실행 가능 · 2
- <img src="docs/images/support-levels/none.png" width="16" alt=""> 미작동·작업 중 · 1

<!-- compatibility:end -->

"원활 (MetalFX)"는 Launcher의 프레임 보간 또는 2배 확대(MetalFX)를 켜면 원활 기준을 충족한다는 뜻이며, 끄면 플레이 가능 또는 저효율에 해당합니다. "플레이 가능"은 약 30～45 FPS이거나, 더 높지만 50 FPS를 안정적으로 넘지 못하는 상태입니다.

"원활"은 50 FPS를 안정적으로 초과하거나 프로그램 자체의 프레임률 상한에 도달한 경우를 뜻합니다.

실측 기록은 당시 버전과 설정 기준이며, 전체 게임 진행, 다른 버전 또는 모든 설정에서의 동작을 의미하지 않습니다.

[게임 호환성 ↗](https://vaderchen.github.io/AppleJuice/tested/?lang=ko) · [게임 호환성 제보](https://github.com/VaderChen/AppleJuice/issues/new?template=game.md)

<!-- benchmark:start -->

## CPU 벤치마크

같은 Apple M4 Pro에서 같은 코어 수와 같은 작업량으로 AppleJuice, Rosetta 2, 네이티브 ARM64의 Geekbench 7 CPU 점수를 비교했습니다. 점수가 높을수록 좋으며, 구성마다 전체 테스트를 한 번 실행했습니다.

![AppleJuice / Rosetta 2 / ARM64: 1 CPU 1,551 / 1,344 / 3,293; 2 CPU 2,647 / 2,144 / 5,395; 4 CPU 4,845 / 3,756 / 10,912](docs/images/geekbench7-scores-2026-12-24/cpu.png)

### 항목별 점수

![1 CPU 항목별 점수](docs/images/geekbench7-scores-2026-12-24/workloads-1.png)

![2 CPU 항목별 점수](docs/images/geekbench7-scores-2026-12-24/workloads-2.png)

![4 CPU 항목별 점수](docs/images/geekbench7-scores-2026-12-24/workloads-4.png)

[대화형 차트와 전체 점수](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=ko) · 2026-12-24 · Launcher 0.26.1224 build 1231

<!-- benchmark:end -->

## 아키텍처

상주 AOT는 게스트 명령을 ARM64 코드로 변환하여 상주 워커에서 실행합니다. 런처에서는 게임별 CPU 수를 설정할 수 있습니다. Direct3D 9~12의 지원 범위는 서로 다르며 D3D12는 부분 지원입니다.

MetalFX 2배 업스케일링과 HRTF 헤드폰 믹싱을 선택할 수 있습니다. 프레임 보간에는 macOS 26 이상과 지원 하드웨어가 필요합니다. 표시 프레임이 늘어나도 게임 자체의 업데이트 속도는 그대로입니다.

![PE / ARM64 / Metal](docs/images/branding/runtime.svg)

[기술 안내서](docs/product/guide.ko.md) · [PE → ARM64 / Direct3D → Metal](https://vaderchen.github.io/AppleJuice/architecture/?lang=ko) · [벤치마크](https://vaderchen.github.io/AppleJuice/geekbench7/?lang=ko)

## 개발 방향

Windows API 지원을 확대하고 게임 호환성과 성능을 개선합니다.

자체 소스 공개 라이선스는 비판매 목적의 이용, 수정 및 무료 배포를 허용합니다. 판매와 유료 서비스에는 제한이 있습니다.

[Support](SUPPORT.md) · [Contributing](CONTRIBUTING.md) · [License](LICENSE.ko.md) · [Third-party notices](THIRD-PARTY-NOTICES.md)

게임에는 각 배급사의 라이선스가 적용됩니다. AppleJuice는 Apple 및 Microsoft와 독립된 프로젝트입니다.
