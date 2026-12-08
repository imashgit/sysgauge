# SysGauge

**SysGauge** は、アナログドーナツ型ゲージ（白いアークで使用率を表示）と数値表示を組み合わせ、システムの重要なメトリクスを小さく常駐表示する軽量デスクトップガジェットです。デフォルトは CPU とメモリを表示し、GPU 使用率、ディスク使用率、スワップ、CPU/GPU 温度は右上のギアボタンから開く設定画面で有効化できます。

標準の **Resources** アプリよりずっと軽く動作することを意識しており、小さなネイティブ C + X11 + Cairo バイナリが `/proc/stat` と `/proc/meminfo` を直接読み取る（必要に応じて `statvfs`、DRM sysfs、hwmon も併用）ため、重いランタイムやバックグラウンドサービスは不要で、常駐メモリは約 15 MB 程度です。

## スクリーンショット

![SysGauge と設定画面](assets/sysgauge_settings.png)

*デフォルト表示（CPU/MEM）と、開いた設定画面。各メトリクスの表示/非表示と並び順を変更できます。*

## デモ

![SysGauge デモ - 設定でメトリクスを変更](assets/sysgauge_demo.gif)

ギアボタンで設定を開き、メトリクスの ON/OFF と並び替えを行う様子です。ゲージはリアルタイムに更新されます。

## 特徴

- **軽量**: C + X11 + Cairo の小さなネイティブバイナリ（Python/GTK ランタイム不要）、常駐メモリ約 15 MB
- **設定可能なメトリクス**: デフォルトは CPU + MEM。GPU / DISK / SWAP / CTEMP（CPU温度）/ GTEMP（GPU温度）を、右上のギアボタンから開く設定画面で個別に表示/非表示・並び替え可能
- **アナログ + 数値**: 黒いドーナツのアークが白く埋まり、中央に %（温度は℃）を表示
- **負荷の警告色**: 75% 以上でアンバー、90% 以上で赤に変化
- **常に前面表示**: override-redirect の X11 ウィンドウ（oneko と同じ方式）で他ウィンドウより前面
- **Resources への導線**: ダブルクリック / 右上の `R` / マウス中クリックで Resources を起動
- **アイコンから起動**: `~/.local/share/applications` にインストール済み
- **表示切替**: 右上の `×` ボタンまたは `Esc` で隠す。アプリアイコンをもう一度起動するとトグル
- **コンパクト表示**: `−` ボタンで、色付きアナログバー表示に切り替え

## 使い方

アプリ一覧から **SysGauge** を起動するか、ターミナルで:

```bash
/home/imash/sysgauge/sysgauge
```

## 操作

- **ドラッグ**: ウィンドウを移動
- **ギアボタン**: 設定画面を開く（メトリクスごとの ON/OFF、▲▼で並び替え）
- **ダブルクリック / 右上の `R` / マウス中クリック**: Resources を開く
- **`Esc` / 右上の `x` ボタン**: ゲージを隠す（OFF）
- **右上の `−` ボタン**: 通常表示 ⇔ コンパクト表示の切り替え（コンパクト表示は有効なメトリクスの色付きアナログバー付き）
- **アプリアイコンをもう一度クリック（再起動）**: 表示/非表示をトグル（単一インスタンス）
- **右クリック**: 終了

## 利用可能なメトリクス

| メトリクス | 取得元 |
|---|---|
| CPU | `/proc/stat` |
| MEM | `/proc/meminfo`（使用量/総量をサブテキストに表示） |
| GPU | `nvidia-smi`、なければ DRM sysfs の `gpu_busy_percent`（AMD） |
| DISK | ルートファイルシステムの使用率（`statvfs`） |
| SWAP | `/proc/meminfo` のスワップ使用率 |
| CTEMP | CPU 温度（hwmon の k10temp `Tctl`） |
| GTEMP | GPU 温度（hwmon の amdgpu `edge`） |

読み取れないメトリクスは `N/A` と表示されます。

## ビルド

```bash
cd /home/imash/sysgauge
gcc -O2 -Wall -Wextra -o sysgauge sysgauge.c $(pkg-config --cflags --libs cairo x11) -lm
```

## ライセンス

このプロジェクトは **PolyForm Noncommercial License 1.0.0** の下で公開されています。

個人利用・非商用利用のみ許可され、商用利用は禁止されています。詳細は [LICENSE](LICENSE) を参照してください。

## English version

See [README.md](README.md) for the English version of this document.
