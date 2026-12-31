# plavif

[libavif](https://github.com/AOMediaCodec/libavif) と AV1 エンコーダ（SVT-AV1 / libaom）を Windows x64 向けにビルドし、DxO PhotoLab 9 の「アプリケーションへエクスポート」から使えるようにした非公式ツールです。TIFF / PNG（8/16bit）などを Windows 標準の WIC で読み、ICC プロファイル・EXIF・XMP を保持したまま AVIF（`.avif`）にエンコードします。

> **非公式プロジェクトについて**
> 本プロジェクトは DxO Labs、AOMedia、SVT-AV1 / libaom / libavif の各プロジェクトとは無関係の非公式ツールであり、提携・承認・スポンサー関係はありません。
> DxO および PhotoLab は DxO Labs の商標です。AV1 / AVIF / AOMedia は Alliance for Open Media の商標またはプロジェクトです。その他の名称は各所有者の商標です。

**バージョン: 0.1.0**（初期プレビュー） ／ Windows 10・11 x64 ／ ライセンス: BSD-3-Clause

## 特徴

- PhotoLab 9 の中間ファイル（`元名_DxO.tif`、`元名_openWith.tif`）を自動処理し、`元名_avif.avif` を生成して中間 TIFF を削除
- 16bit 入力は既定で **10bit AVIF** に変換（8bit 入力は 8bit のまま）。`--depth 12` で 12bit も選択可能
- 既定は 4:2:0・`quality=80`・`effort=5`。4:2:0 は SVT-AV1 が担当し、4:4:4（PhotoLab の JPEG 出力と同じフルクロマ）は libaom が担当します。`--subsampling 444` などで調整可能
- **ロスレス**（`--lossless` / `lossless=true`）は 4:4:4・identity 行列・量子化 0 でエンコード。8bit 入力は画素完全一致。16bit 入力は AV1 の上限である 12bit に丸められるため完全一致にはならない
- エンコーダは **SVT-AV1**（高速、4:2:0 の 8/10bit 向け）と **libaom**（グレースケール・ロスレス・4:4:4/4:2:2/12bit、SVT 失敗時のフォールバック）を内蔵。`encoder=auto` は 4:2:0 8/10bit カラーだけ SVT-AV1 を選び、それ以外は最初から libaom を使う
- グレースケール入力は libaom の 4:0:0（モノクロ）でエンコード
- ICC プロファイル・EXIF（カメラ・レンズ・露出・撮影日時・GPS など）・XMP を保持。EXIF の Orientation は AVIF の `irot`/`imir` として常に反映（`--no-exif` でも保持）。IPTC（IIM）は AVIF の標準メタデータとして保持できないため、検出時に `note:` を出してスキップします
- ICC を埋め込まない場合は sRGB（BT.709 原色／sRGB 伝達特性／BT.601 行列・フルレンジ）としてタグ付け
- アルファチャンネルは v1 では非対応（透過は破棄）
- 進捗表示: ターミナルでは複数ファイル処理時に簡単な進捗バー、PhotoLab から起動された場合（コンソールなし）は小さな進捗ウィンドウを表示（`--no-progress` / `progress=false` で無効）
- 静的リンクの x64 バイナリ（VC++ ランタイム不要）。`plavif-<version>-windows-x64.zip` の 1 配布物

## ダウンロード

GitHub の Releases から **`plavif-<version>-windows-x64.zip`** をダウンロードできます。

展開し、`plavif.exe` と `plavif.ini` を同じフォルダに置いたまま使います。

## クイックスタート（PhotoLab 9）

1. zip を任意のフォルダ（例: `C:\Tools\avif\`）に展開する
2. PhotoLab 9 で画像を選択 → **「画像」→「エクスポート」→「アプリケーション…」**（英語 UI: Image → Export to → Application…）
3. **「参照 / Browse」** で `plavif.exe` を選択
4. 形式を **TIFF**、ビット深度を **16 ビット**、カラープロファイルを埋め込み、EXIF を含める設定にしてエクスポート
5. 元画像と同じフォルダに **`元名_avif.avif`** が生成され、中間の `元名_DxO.tif` は自動削除されます

詳しい手順・注意点は [docs/usage.md](docs/usage.md) を参照してください。

## コマンドライン例

```powershell
# 既定設定でエンコード（photo.tif -> photo_avif.avif、SVT-AV1、quality 80、4:2:0）
.\dist\plavif.exe photo.tif

# 16bit 入力を 10bit のまま高画質で（SVT-AV1、quality 85、effort 7）
.\dist\plavif.exe -q 85 -e 7 photo.tif

# 8bit 入力を画素ロスレスで（libaom、4:4:4、identity 行列）
.\dist\plavif.exe --lossless photo.png

# 12bit・4:4:4 でエンコード（libaom）
.\dist\plavif.exe --encoder aom --subsampling 444 --depth 12 photo.tif

# グレースケール画像（自動的に libaom のモノクロ 4:0:0）
.\dist\plavif.exe gray.tif

# 出力先と接尾辞を指定
.\dist\plavif.exe -o D:\Export --suffix "" -q 85 photo.tif

# PhotoLab の中間ファイルを処理（NZ6_1222_DxO.tif -> NZ6_1222_avif.avif）
.\dist\plavif.exe NZ6_1222_DxO.tif
```

オプション一覧・終了コード・トラブルシューティングは [docs/usage.md](docs/usage.md)、設定ファイルは [docs/configuration.md](docs/configuration.md) を参照してください。

## ドキュメント

| ドキュメント | 内容 |
|---|---|
| [docs/usage.md](docs/usage.md) | PhotoLab 9 との連携手順、CLI リファレンス、トラブルシューティング |
| [docs/configuration.md](docs/configuration.md) | `plavif.ini` の設定項目、おすすめ設定、制限事項 |
| [docs/build.md](docs/build.md) | ビルド・テスト手順、CI/CD、タグリリース運用、バージョン運用 |
| [docs/technical.md](docs/technical.md) | 処理フロー、安全性設計、libavif API の使い方、依存・リンク構成、サブモジュール |
| [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) | 依存ライブラリのライセンス一覧 |
| [LICENSE](LICENSE) | 本プロジェクトのライセンス（BSD-3-Clause） |

## ビルド

```powershell
git clone <repository-url> plavif
cd plavif
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt
.\build.ps1
```

- 必要なもの: Windows 10/11 x64、Visual Studio 2022 Build Tools（C++ x64、CMake、Ninja）、Git（Perl 同梱の Git for Windows を推奨）、PowerShell 5.1+、テスト用に Python 3
- NASM は `build.ps1` が固定バージョンを `deps\nasm` にダウンロードして SHA-256 を検証します
- `libavif` / `SVT-AV1` / `aom` はサブモジュールとして commit 固定で参照します（現在は v1.4.2 / v4.3.1 / v3.15.3 以降の main 修正を含む固定コミット。詳細は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。リポジトリにソースは含めません
- クリーンビルドは `-Clean`、テスト省略は `-SkipTests`。バージョンは `VERSION` ファイルで管理し、更新は `tools\release.ps1` で行います（[docs/build.md](docs/build.md) 参照）

## ライセンス

- 本プロジェクトのコードは **BSD-3-Clause**（Copyright (c) 2026 QQK）です。[LICENSE](LICENSE) を参照してください。
- 共通コア（`common\pltools-common\`、[plcommon](https://github.com/QuunQuickKick/plcommon) の固定コミット取り込み）は BSD-3-Clause（Copyright (c) 2026 QQK）です。ライセンス全文は `dist\licenses\LICENSE.pltools-common` に同梱しています。
- 同梱する依存ライブラリはそれぞれのライセンスのまま含まれます：libavif（BSD-2-Clause、同梱 libyuv 部分は BSD-3-Clause）、SVT-AV1（BSD-3-Clause Clear ＋ AOM Patent License 1.0）、fastfeat（BSD-3-Clause、SVT-AV1 / libaom 同梱）、libaom（BSD-2-Clause ＋ AOM Patent License 1.0）、x86inc（ISC）。いずれも BSD-3-Clause と互換です。
- ライセンス全文と著作権表示は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) および配布 zip の `licenses\` を参照してください。
