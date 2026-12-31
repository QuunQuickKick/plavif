# 使い方

## なぜ `plavif.exe` が必要か

DxO PhotoLab 9 は「アプリケーションへエクスポート」で外部 exe に画像を渡せますが、AVIF を直接出力する機能はありません。PhotoLab は指定した exe に、レンダリング済みの TIFF / PNG などの一時ファイルのパスを引数として渡します。

`plavif.exe` はその一時ファイルを WIC で読み込み、ICC プロファイル・EXIF・XMP を保持したまま AVIF にエンコードし、PhotoLab の一時ファイルを片付けます。

## DxO PhotoLab 9 での設定手順

1. `plavif-<version>-windows-x64.zip` を任意のフォルダ（例: `C:\Tools\avif\`）に展開する
2. PhotoLab で画像を選択し、**「画像」→「エクスポート」→「アプリケーション…」**（英語 UI: Image → Export to → Application…）を開く
3. **「参照 / Browse」** から `plavif.exe` を選択する
4. 出力形式を **TIFF**、ビット深度を **16 ビット**、カラープロファイルを「埋め込む」、EXIF を「含める」に設定する
5. エクスポートを実行すると、元画像と同じフォルダに `元名_avif.avif` が作られ、中間の `元名_DxO.tif` は削除される

PNG で出力した場合も同様に処理できます（PNG の 16bit / 8bit を判別します）。

### 注意点

- **アルファチャンネルは v1 では非対応**です。RGBA の PNG / TIFF を入力した場合、透過情報は破棄されます（色は保持）。
- **16bit 入力を 10bit AVIF に変換**します（AVIF は 16bit を保存できません）。`depth=12` で 12bit も選べますが、対応アプリは限られます。
- **`lossless=true`（`--lossless`）でも 16bit 入力は 12bit に丸められる**ため、完全なビット一致にはなりません。8bit 入力のロスレスは画素完全一致です。
- EXIF の Orientation は AVIF の `irot`/`imir` として書き込まれます。`--no-exif` でも向き情報は保持されます。
- ICC プロファイルを埋め込まない場合（`--no-icc` や元画像に ICC がない場合）は sRGB としてタグ付けされます。
- **IPTC（IIM）は保持しません**。JPEG の APP13 Photoshop IRB、TIFF タグ 34377・33723、PNG の `Raw profile type iptc` から検出した場合は `note:` を出してスキップします（XMP にミラーされた情報は XMP として保持されます）。
- グレースケール入力は libaom のモノクロ AVIF（4:0:0）でエンコードされます。`encoder=svt` を明示するとエラーになります。
- PhotoLab のバージョンによって中間ファイルの接尾辞が異なる場合は、`plavif.ini` の `temp_suffixes` に追加してください（既定: `_DxO`, `_openWith`）。

## AVIF の表示・互換性について

- AVIF は主要なブラウザ（Chrome / Edge / Firefox / Safari）で表示できます。
- Windows のフォトアプリやエクスプローラーで表示するには、Microsoft Store の **AV1 Video Extension** が必要な場合があります。
- AVIF を扱えないアプリでは開けません。PhotoLab への再取り込みや他アプリでの閲覧は、各アプリの AVIF 対応状況に依存します。
- 既定の 4:2:0 はサイズと速度を優先し、SVT-AV1 の高速エンコードを使います。8bit 4:2:0 が最も互換性が高く、10bit 4:2:0 は HDR 用途で広く使われています。4:4:4 は PhotoLab の JPEG 出力と同じフルクロマで色エッジが綺麗に残りますが、AV1 の High / Professional プロファイルになりデコーダによっては非対応です（`--subsampling 444` で選択、libaom が処理）。
- 本ツールは入力としての AVIF デコードには対応しません（AVIF → AVIF の再エンコードはできません）。

## コマンドラインでの使い方

```powershell
plavif.exe [OPTIONS] INPUT [INPUT...]
```

`INPUT` は TIFF（8/16bit）、PNG（8/16bit）、JPEG、BMP、GIF に対応しています。複数指定でき、1 つが失敗しても残りを処理します。

### オプション一覧

| オプション | 説明 |
|---|---|
| `-q, --quality N` | 画質 0〜100（大きいほど高画質、既定 80）。100 は量子化 0 になるが、クロマサブサンプリングがあるため画素ロスレスではない。画素ロスレスは `--lossless` |
| `--lossless` | 画素ロスレス（4:4:4、identity 行列、量子化 0）。16bit 入力は 12bit に丸められる。`-q` と同時指定時は後勝ち |
| `-e, --effort N` | エンコーダの努力量 1〜10（大きいほど低速・高圧縮、既定 5）。libavif の speed に `11 - N` として渡す |
| `--encoder NAME` | AV1 エンコーダ: `auto`（既定）、`svt`（SVT-AV1）、`aom`（libaom） |
| `--subsampling FMT` | クロマ形式: `420`（既定）、`444`（PhotoLab の JPEG と同じフルクロマ）、`422`、`400`（グレー入力のみ）、`auto` |
| `--depth N` | 出力ビット深度: `auto`（既定: 8bit 入力→8、16bit 入力→10）、`8`、`10`、`12`。`--lossless` 時は無視される |
| `-j, --threads N` | ワーカースレッド数。0 = 自動（既定）、1 = 単一スレッド |
| `--no-exif` / `--no-icc` / `--no-xmp` | EXIF / ICC / XMP を埋め込まない |
| `-o, --out DIR` | 出力先ディレクトリ（既定: 入力と同じフォルダ） |
| `--suffix STR` | 出力名に付ける接尾辞（既定 `_avif`）。空文字も指定可 |
| `--overwrite` / `--no-overwrite` | 既存出力を上書き（既定）するか、`-1`, `-2` … の別名を付けるか |
| `--delete-temp` / `--keep-temp` | PhotoLab の中間ファイルを削除する（既定）か残すか |
| `--temp-suffix STR` | 中間ファイルとみなす接尾辞を追加（複数指定可） |
| `--config PATH` | `plavif.ini` の代わりに指定した設定ファイルを読む |
| `--quiet` / `--verbose` | 出力を抑える / 詳細を表示する |
| `--no-gui` | エラー時にメッセージボックスを出さない |
| `--no-progress` | 進捗表示を無効にする |
| `--jobs N` | 同時に処理する入力ファイル数（既定 `0` = 自動、`1` = 逐次） |
| `-h, --help` / `--version` | ヘルプ / バージョン表示 |

### 終了コード

| コード | 意味 |
|---|---|
| `0` | すべて成功 |
| `1` | 1 つ以上のファイルの処理に失敗（引数エラーを除く） |
| `2` | 引数・設定エラー、入力ファイル未指定 |

### 実行例

```powershell
# 既定設定（SVT-AV1、quality 80、4:2:0。8bit 入力は 8bit、16bit 入力は 10bit）
plavif.exe photo.tif

# 高画質・低速（quality 85、effort 7）
plavif.exe -q 85 -e 7 photo.tif

# 8bit 入力を画素ロスレスで（libaom、4:4:4、identity 行列）
plavif.exe --lossless photo.png

# 12bit・4:4:4（libaom）
plavif.exe --encoder aom --subsampling 444 --depth 12 photo.tif

# 4:2:0・10bit を SVT-AV1 で明示
plavif.exe --encoder svt --subsampling 420 --depth 10 photo.tif

# グレースケール（自動的に libaom のモノクロ）
plavif.exe gray.tif

# PhotoLab の中間ファイルを処理（NZ6_1222_DxO.tif -> NZ6_1222_avif.avif、中間ファイルは削除）
plavif.exe NZ6_1222_DxO.tif

# 出力先と接尾辞を指定、中間ファイルを残す
plavif.exe -o D:\Export --suffix "" --keep-temp NZ6_1222_DxO.tif
```

## 出力名

- 既定では、PhotoLab の中間接尾辞（`_DxO` / `_openWith`）を除いた名前に `_avif` を付けた `<名前>_avif.avif` を出力します。
- `元名_DxO.tif` → `元名_avif.avif`
- `元名_openWith.tif` → `元名_avif.avif`
- `--suffix ""` を指定すると `元名.avif` になります。

## トラブルシューティング

| 症状 | 対処 |
|---|---|
| `invalid encoder` などの引数エラーで終了コード 2 | 値の範囲を確認（`quality` 0〜100、`effort` 1〜10、`encoder` は auto/svt/aom、`subsampling` は 420/422/444/400/auto、`depth` は auto/8/10/12） |
| `SVT-AV1 does not support grayscale AVIF; use encoder=aom` | グレースケール入力に `--encoder svt` を指定した。`auto` または `aom` にする |
| `SVT-AV1 encoding failed ... retried with libaom` の note が出る | SVT-AV1 が対応しない組み合わせ（4:2:2・4:4:4・12bit・ロスレスなど）だったため libaom で成功した。`encoder=aom` を明示すれば note は出ない |
| `libavif encoding failed: ... Encoding of color planes failed` | `--encoder svt` 明示時に SVT-AV1 が未対応の設定（4:2:2・4:4:4・12bit・ロスレス。SVT-AV1 は 4:2:0 の 8/10bit のみ対応）。`--encoder aom` または `auto` を使う |
| 出力が既存ファイルと置き換わらず `-1` が付いた | 既存出力が他プロセスに開かれているか読み取り専用。既存ファイルを閉じてから再実行するか、`-1` 付きのファイルを使う |
| 途中の TIFF が残っている | エンコードに失敗したか `--keep-temp` / `delete_temp=false` が有効。ログ（`%LOCALAPPDATA%\plavif\plavif.log`）を確認 |
| ログを確認したい | `%LOCALAPPDATA%\plavif\plavif.log`（2MB を超えると `.old` にローテーション）。`log=false` で無効化 |
| エンコードが遅い | `effort` を下げる（例: 4）。SVT-AV1 は `quality` を下げるのも有効。`threads` が 0（自動）であることを確認 |
| 出力ファイルの色がおかしい | 元画像に ICC があるか確認。`--no-icc` を付けると sRGB として扱われる。HDR / PQ の ICC は CICP を unspecified で書くため、ビューアによっては正しく表示されないことがある |
