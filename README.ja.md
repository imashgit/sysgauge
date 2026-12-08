# SysGauge

**SysGauge** は、SpaceX の計器のような黒いドーナツ型ゲージ（白いアークで使用率を表示）と数値表示を組み合わせ、CPU / メモリといった重要なマシンメトリクスの小さな常駐表示を行う、軽量なデスクトップガジェットです。

標準の **Resources** アプリよりずっと軽く動作することを意識しており、小さなネイティブ C + X11 + Cairo バイナリが `/proc/stat` と `/proc/meminfo` を直接読み取るため、重いランタイムやバックグラウンドサービスは不要で、常駐メモリは約 15 MB 程度です。

## デモ

![SysGauge demo](assets/sysgauge_demo.gif)

現在の見た目のデモ GIF です。

## 特徴

- **軽量**: C + X11 + Cairo の小さなネイティブバイナリ（Python/GTK ランタイム不要）
- **小さい表示**: 2 つのゲージ（CPU / MEM）だけのコンパクトなウィンドウ
- **アナログ + 数値**: 黒いドーナツのアークが白く埋まり、中央に % を表示
- **負荷の警告色**: 75% 以上でアンバー、90% 以上で赤に変化
- **常に前面表示**: override-redirect の X11 ウィンドウ（oneko と同じ方式）で他ウィンドウより前面
- **Resources への導線**: ダブルクリック / 右上の `R` / マウス中クリックで Resources を起動
- **アイコンから起動**: `~/.local/share/applications` にインストール済み
- **表示切替**: 右上の `×` ボタンまたは `Esc` で隠す。アプリアイコンをもう一度起動するとトグル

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
