# 設定ファイル（`plavif.ini`）

`plavif.exe` と同じフォルダにある `plavif.ini` を起動時に読み込みます。`--config PATH` で別のファイルを指定できます。コマンドライン引数は ini の設定より優先されます（`-q` と `--lossless` は後から指定した方が優先）。

書式は `キー=値` の 1 行形式です。`#` または `;` で始まる行はコメント、前後の空白は無視されます。

## 設定項目

### エンコード

| キー | 既定値 | 説明 |
|---|---|---|
| `quality` | `80` | 0〜100。libavif の `quality` にそのまま渡す。100 は量子化 0 だが 4:2:0 のままなら画素ロスレスではない |
| `lossless` | `false` | `true` で画素ロスレス（4:4:4、identity 行列、量子化 0）。16bit 入力は 12bit に丸められる。`true` のときは `quality` / `subsampling` / `depth` より優先 |
| `effort` | `5` | 1〜10。大きいほど低速で高圧縮。libavif の `speed = 11 - effort` に変換（0 が最遅、10 が最速）。既定の 5 は速度と圧縮率のバランスを優先した値 |
| `encoder` | `auto` | `auto` / `svt` / `aom`。`auto` は 4:2:0 8/10bit のカラー損失ありだけ SVT-AV1 を選び、グレースケール・ロスレス・4:2:2/4:4:4・12bit は最初から libaom を使う。SVT-AV1 実行時だけ失敗時に libaom へフォールバックして `note:` を出す |
| `subsampling` | `420` | `444` / `420` / `422` / `400` / `auto`。既定の 420 はサイズと速度を優先し、SVT-AV1 の高速エンコードも使います。444 は PhotoLab の JPEG 出力と同じフルクロマで libaom が担当。`400` はグレースケール入力専用。グレースケール入力は常に 4:0:0。`lossless=true` では 4:4:4 固定。`auto` はカラーで 4:2:0 |
| `depth` | `auto` | `auto` / `8` / `10` / `12`。`auto` は 8bit 入力→8bit、16bit 入力→10bit。`lossless=true` では無視され、8bit 入力→8bit、16bit 入力→12bit |
| `threads` | `0` | ワーカースレッド数。0 = 自動（論理コア数）、1 = 単一スレッド、上限 256 |
| `jobs` | `0` | 同時に処理する入力ファイル数。`0` は自動（既定。論理 CPU 数を使用し上限 4）、`1` は逐次実行、2 以上は明示指定。`threads=0` のとき、`jobs` が 2 以上なら画像内スレッド数を `最大1（論理 CPU 数 ÷ jobs）` に分割する。`threads` を明示した場合はその値を 1 ファイルあたりに使う。CLI の `--jobs N` で上書きできる |

### メタデータ

| キー | 既定値 | 説明 |
|---|---|---|
| `keep_exif` | `true` | EXIF を保持。TIFF はクラシック TIFF の IFD を直接解析し、IFD0 の未知タグ・Rating、ExifIFD / GPS / Interop の全タグ、MakerNote のバイト列を保持する（画像構造タグと IFD1 サムネイルは除く）。BigTIFF・解析失敗時は WIC 再構築にフォールバックして `note:` を出し、上限超過時は MakerNote など大きなタグから省略して `note:` を出す。壊れた EXIF は警告を出してスキップ。Orientation は `keep_exif=false` でも `irot`/`imir` として保持 |
| `keep_icc` | `true` | ICC プロファイルをそのまま埋め込む。サイズ（128B〜約 16MiB）と `acsp` 署名、色空間（RGB 画像には `RGB `、グレー画像には `GRAY`）を検証し、合わなければ埋め込まない |
| `keep_xmp` | `true` | XMP を保持（16 MiB 以下）。PNG は iTXt / tEXt / zTXt の `XML:com.adobe.xmp`（非圧縮・zlib 圧縮）、JPEG は標準 XMP APP1 のみ。Extended XMP は非対応 |

ICC を埋め込まない場合（`keep_icc=false`、ICC なし、ICC が不正でスキップ）は、画像を sRGB としてタグ付けします（原色 BT.709、伝達特性 sRGB、行列係数 BT.601、フルレンジ）。

### 出力

| キー | 既定値 | 説明 |
|---|---|---|
| `outdir` | 空 | 出力先フォルダ。空 = 入力と同じフォルダ。`%USERPROFILE%` などの環境変数を展開。相対パスは exe のフォルダ基準 |
| `suffix` | `_avif` | 出力名の元名に付ける接尾辞。パス区切り文字やファイル名に使えない文字は不可。空も指定可 |
| `temp_suffixes` | `_DxO, _openWith` | PhotoLab の中間ファイルとみなす接尾辞（カンマ・セミコロン・空白区切り、大文字小文字を区別しない、長いものから一致）。一致したファイルは出力名から接尾辞を除き、成功後に削除する |
| `overwrite` | `true` | 既存出力を上書きする。`false` は `-1`, `-2` … の別名を付ける。`true` でも既存出力がロック／読み取り専用なら別名保存し `note:` を出す。同じ実行内の別入力や生成済み出力とは衝突させず、常に別名へ退避する |
| `delete_temp` | `true` | 中間ファイルをエンコード成功後に削除する |

### 診断

| キー | 既定値 | 説明 |
|---|---|---|
| `log` | `true` | `%LOCALAPPDATA%\plavif\plavif.log` に追記（2MB で `.old` にローテーション） |
| `gui_errors` | `true` | コンソールなしで起動された場合（PhotoLab からなど）にエラーをメッセージボックスで表示 |
| `progress` | `true` | 進捗表示。コンソールでは 2 ファイル以上で 1 行バー、コンソールなし＆リダイレクトなしなら小さな進捗ウィンドウ（1 ファイルでも表示）。`--no-progress` / `--quiet` でも無効 |

不明なキーや不正な値は `config: ...` という警告を出し、その項目だけ無視して続行します。

## おすすめ設定

### 汎用（既定）

```ini
quality=80
lossless=false
effort=5
encoder=auto
subsampling=420
depth=auto
```

8bit 入力は 8bit、16bit 入力は 10bit の 4:2:0 になり、SVT-AV1 による高速エンコードと小さいファイルサイズを両立します。8bit 4:2:0 は互換性も高く、10bit 4:2:0 は HDR 用途でも広く使われています。色エッジのディテールを優先する場合は `subsampling=444`（libaom、PhotoLab の JPEG 出力と同じフルクロマ）を指定してください。

### 画質重視（時間をかけてよい場合）

```ini
quality=88
lossless=false
effort=8
encoder=auto
subsampling=444
depth=auto
```

### 8bit 素材の画素ロスレス（アーカイブ向け）

```ini
lossless=true
```

libaom の 4:4:4・identity 行列でエンコードされます。8bit 入力は画素完全一致。16bit 入力は 12bit に丸められるため完全一致になりません（`note:` が出ます）。

### 色ディテール重視（4:4:4）

```ini
quality=80
subsampling=444
depth=auto
encoder=auto
```

4:4:4 は PhotoLab の JPEG 出力と同じフルクロマで、色エッジが綺麗に残ります。libaom が処理するため 4:2:0 より時間がかかり、ファイルは大きくなります。4:4:4・4:2:2・12bit は AV1 の High / Professional プロファイルになるため、対応デコーダが限られます。

## 圧縮サイズの目安

- AVIF（AV1）は写真では JPEG より小さくなりやすく、4:2:0・10bit は特に高圧縮です。
- 4:4:4 は色ディテールを保つ分だけ 4:2:0 よりサイズが大きくなります。ロスレス（4:4:4・量子化 0）は元 TIFF より小さくなる程度です。
- 具体的なサイズは画像の内容・解像度・`quality`・`effort` に大きく依存します。まずは既定値で試し、必要なら `quality` と `effort` を調整してください。

## 制限事項

- **アルファチャンネルは v1 では非対応**（透過は破棄）。
- **16bit の完全ロスレスは不可**（AV1 の最大ビット深度は 12bit）。
- **AVIF 入力のデコードは非対応**。入力は TIFF / PNG / JPEG / BMP / GIF（WIC が読める形式）。
- **アニメーション AVIF・プログレッシブ AVIF** は非対応（静止画 1 枚のみ）。
- **IPTC（IIM）は保持しません**。JPEG APP13 / TIFF タグ 34377・33723 / PNG の `Raw profile type iptc` から検出した場合は `note:` を出してスキップします（XMP にミラーされた情報は XMP として保持）。
- ICC を保持した場合の CICP は原色・伝達特性 unspecified、行列係数 BT.601 です。HDR / PQ の ICC を一部ビューアで正しく表示できない可能性があります。
- 本ビルドの SVT-AV1 は 4:2:0 の 8bit/10bit のみエンコードできます。4:2:2・4:4:4・12bit・ロスレスを SVT-AV1 で明示すると失敗します。`encoder=auto` はそれらを最初から libaom で処理します。
- 画像サイズは WIC の上限（65535×65535）およびピクセルバッファ 2GiB の上限に従います。
