# VDTplay

VDTplay は、X68000 向けの動画を Windows 11（x64）で再生するプレーヤーです。

## 対応形式

| 形式 | 拡張子 | 備考 |
| --- | --- | --- |
| SiV | `.vdt`、`.v16` |  |
| VPK | `.vpk` |  |
| SjV | `.svd`、`.svx` | 圧縮映像は未対応。 |
| MACS | `.mcs` | GOTO、CALL、パン制御、拡張圧縮は未対応。 |
| CGA | `.cga` |  |
| VTR3 | `.vtr` | VTR0〜2は未対応。 |

検証用データがないため、一部の圧縮方式や拡張機能には対応していません。

## 使い方

VDTplay.exe を起動し、動画ファイルをウィンドウにドロップするか、フォルダーアイコンから開きます。歯車アイコンからテーマ、ウィンドウの表示位置、初期倍率、ループ再生を設定できます。

| キー | 操作 |
| --- | --- |
| O / Ctrl + , | ファイルを開く / 設定を開く |
| Space / Home | 再生・一時停止 / 先頭で停止 |
| ← / → | 1秒戻す / 進める |
| M / L | ミュート / ループの切り替え |
| 1〜4 | 表示倍率の変更 |
| Esc | 終了 |

## コマンドライン

```text
VDTplay.exe [-open | -play] [-close] [-loop | -noloop] [-1 | -2 | -3 | -4] [ファイル]
```

既定では開くとすぐに再生します。停止状態で開くには `-open`、再生終了時にアプリを閉じるには `-close` を指定します。ループと倍率の指定は、その起動中だけ保存済みの設定より優先されます。

## ビルド

Visual Studio 2026 の「C++ によるデスクトップ開発」、Windows SDK、CMake 4.2 以降を使用する例です。

```powershell
cmake -S . -B _build -G "Visual Studio 18 2026" -A x64
cmake --build _build --config Release
```

実行ファイルは `_build/Release/VDTplay.exe` に生成されます。
