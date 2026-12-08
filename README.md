# SysGauge

Ubuntu 向けの軽量なシステム監視ガジェットです。SpaceX の計器のような黒いドーナツ型ゲージ（白いアークで使用率を表示）と数値表示を組み合わせ、CPU / メモリの重要指標を小さく常駐表示します。

標準の **Resources** アプリよりずっと軽く動くことを意識した、負荷確認用の入口アプリです。負荷が高いと気づいたら、このガジェットから Resources を開いて詳細確認・タスク終了に進めます。

## 構成

- `sysgauge` — C/X11/Cairo 製の本体バイナリ（軽量）
- `sysgauge.c` — ソース
- `sysgauge.py` — 旧 Python 版（参考）
- `sysgauge.desktop` / `sysgauge.svg` — ランチャー/アイコン

## 特徴

- **軽量**: C + X11 + Cairo の小さなネイティブバイナリ（Python/GTK ランタイム不要）
- **小さい表示**: 2 つのゲージ（CPU / MEM）だけのコンパクトなウィンドウ
- **アナログ + 数値**: 黒いドーナツのアークが白く埋まり、中央に % を表示
- **負荷の警告色**: 75% 以上でアンバー、90% 以上で赤に変化
- **常に前面表示**: override-redirect の X11 ウィンドウ（oneko と同じ方式）で他ウィンドウより前面
- **Resources への導線**: ダブルクリック / 右上の `R` / マウス中クリックで Resources を起動
- **アイコンから起動**: `~/.local/share/applications` にインストール済み

## 使い方

アプリ一覧から **SysGauge** を起動するか、ターミナルで:

```bash
/home/imash/sysgauge/sysgauge
```

## 操作

- **ドラッグ**: ウィンドウを移動
- **ダブルクリック / 右上の `R` / マウス中クリック**: Resources を開く
- **`Esc` / 右上の `x` ボタン**: ゲージを隠す（OFF）
- **右上の `−` ボタン**: 通常表示 ⇔ コンパクト表示の切り替え（コンパクト表示には CPU/MEM の色付きアナログバー付き）
- **アプリアイコンをもう一度クリック（再起動）**: 表示/非表示をトグル（単一インスタンス）
- **右クリック**: 終了

## デモ

![SysGauge demo](assets/sysgauge_demo.gif)

現在の見た目のデモ GIF（通常表示時の黒いドーナツゲージ + 数値）。

## ビルド

```bash
cd /home/imash/sysgauge
gcc -O2 -Wall -Wextra -o sysgauge sysgauge.c $(pkg-config --cflags --libs cairo x11) -lm
```

## メモ

- Wayland セッション上でも XWayland（X11）で動作するため、前面表示が安定します。
- CPU は `/proc/stat`、メモリは `/proc/meminfo` を直接読むため追加の常駐サービスは不要です。
