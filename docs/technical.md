# 技術メモ

## `plavif.exe` の処理フロー

1. **起動・設定**
   - GUI サブシステムの exe（`wWinMain`）。PhotoLab から起動してもコンソールウィンドウを出さない。ターミナルから起動された場合は親のコンソールへ進捗を書き出し、リダイレクト時は進捗を表示しない。コンソールがなく、標準出力・標準エラーがパイプやファイルへリダイレクトされていない場合だけ進捗ウィンドウを表示する。
   - `CommandLineToArgvW` で引数を取得（PhotoLab は `"パス"` 形式で渡す）。
   - exe と同じフォルダの `plavif.ini` を読み込み、CLI 引数で上書きする。
   - ログは `%LOCALAPPDATA%\plavif\plavif.log` に追記（2MB で `.old` にローテーション）。コンソールがない状態でエラーになった場合はメッセージボックスを表示。
   - **進捗表示**（`Output` クラスと `progress_window.cc`）: `pljxl` と同じ仕組み。`progress=true` かつ `--quiet` でないとき、コンソールありなら 2 ファイル以上で 1 行バー、コンソールなし＆リダイレクトなしなら 1 ファイルでも進捗ウィンドウを表示。`--no-progress` / `progress=false` で無効化。
2. **デコード（共通コアの `pl::DecodeImageWithWic()`）**
   - ファイル先頭のマジックバイトで形式（TIFF / PNG / JPEG / BMP / GIF）を判定し、WIC で 1 フレーム目を読み込む。デコード本体は `common/pltools-common` の `src/wic_decode.cc` にあり、plavif は既定の `WicDecodeOptions`（`kRgb` モード）で呼び出す。
   - ネイティブのピクセル形式から 8/16bit・RGB/グレーを判定し、`24bppRGB` / `48bppRGB` / `8bppGray` / `16bppGray` に変換する。RGBA 入力のアルファは WIC 変換で落ちる（v1 はアルファ非対応）。
   - ICC は `GetColorContexts`（PNG の iCCP、TIFF のタグ 34675 へのフォールバックあり）。EXIF は JPEG の APP1、PNG の `eXIf`、TIFF はクラシック TIFF の IFD を直接解析して APP1 を構築する（IFD0 の未知タグ・Rating、ExifIFD / GPS / Interop の全タグ、MakerNote のバイト列を保持。画像構造タグと IFD1 サムネイルは除外）。BigTIFF や解析失敗時は WIC のメタデータから再構築し `note:` を出す。XMP は JPEG の APP1、PNG の iTXt（非圧縮・zlib 圧縮）、TIFF の WIC タグ 700 → クラシック TIFF 直接解析から取得。BMP / GIF は EXIF / XMP なし。IPTC（JPEG APP13 / TIFF タグ 33723・34377 / PNG の `Raw profile type iptc`）は AVIF の標準メタデータとして保持できないため、検出時は `main.cc` が `note:` を出してスキップする（XMP にミラーされた情報は XMP として保持）。
   - 16bit は 16bit のまま保持。画素バッファは 2GiB 上限、寸法は 65535×65535 上限。
3. **出力名の決定**
   - `temp_suffixes`（既定 `_DxO` / `_openWith`）に一致する接尾辞を除去し、`元名 + suffix（既定 _avif） + .avif` を生成する。
   - 出力先は入力と同じフォルダ、または `outdir`。入力と同一ファイルになる場合は `_avif` を付けて回避する。
4. **エンコード（`encode.cc`、libavif 1.4.2 公開 C API）**
   - **エンコーダ選択**:
     - `encoder=auto`: グレースケール（1 チャンネル）、`lossless=true`、4:2:2/4:4:4、12bit は最初から **libaom** を選ぶ。4:2:0 の 8/10bit カラー損失ありだけ **SVT-AV1** を選び、失敗したら `note:` を出して libaom にフォールバックする（`encoder=svt` 明示時は、SVT が未対応の設定ならエラー）。
     - `encoder=svt`: SVT-AV1 のみ（グレースケールはエラー、SVT が未対応の設定ではエラー）。
     - `encoder=aom`: libaom のみ。
     - 起動時に `svt_av1_set_log_callback()` で SVT-AV1 の標準出力ログを抑制する（GUI ツールのため）。
   - **出力ビット深度**:
     - `lossless=true` → 8bit 入力は 8bit、16bit 入力は 12bit（AV1 の最大）。16bit では `note:` を出す。
     - それ以外は `depth` 指定（8/10/12）、`auto` は 8bit 入力→8bit、16bit 入力→10bit。
   - **クロマ形式**: グレースケールは常に 4:0:0。`lossless=true` のカラーは 4:4:4。それ以外は `subsampling`（既定 4:2:0、SVT-AV1 の高速処理と小さいサイズを優先。4:4:4 は PhotoLab の JPEG 出力と同じフルクロマ）。`400` をカラー入力に指定するとエラー。
   - **CICP**: ICC を埋め込む場合は原色・伝達特性 unspecified、行列係数 BT.601、フルレンジ（avifenc 既定と同じ）。ICC を埋め込まない場合は原色 BT.709、伝達特性 sRGB、行列係数 BT.601、フルレンジ。ロスレスのカラーは行列係数 identity、フルレンジ。
   - **画素変換**:
     - RGB: カラー RGB は、フルレンジ・BT.601（ロスレス時は identity）の RGB→YUV 変換を `src/rgb_to_yuv.cc` の自前実装で行う。libavif の内蔵変換と同じ式・丸めを使い、2 行単位のバンドを `threads` の範囲で並列処理する。4:4:4 / 4:2:2 / 4:2:0、8/16bit 入力、8/10/12bit 出力に対応し、対応外の条件では `avifImageRGBToYUV()` にフォールバックする。
     - グレースケール: `avifImageAllocatePlanes(AVIF_PLANES_YUV)` で Y プレーンだけを確保し、8bit/16bit のグレー値を `round(src * ((1<<depth)-1) / src_max)` でスケーリングして直接充填する。`avifImageRGBToYUV` は使わない。
   - **メタデータ**:
     - **EXIF**: `img.exif` は `"Exif\0\0" + TIFF`。6 バイト目以降の TIFF 部を `avifImageSetMetadataExif()` に渡す（libavif が HEIF の 4 バイトオフセットを付けて格納する）。TIFF ヘッダ（`II*\0` / `MM\0*`）を事前検証し、不正なら `note:` を出してスキップ。それでも `AVIF_RESULT_INVALID_EXIF_PAYLOAD` になった場合は EXIF なしで 1 回再試行する。
     - **Orientation**: `ExifOrientation(img.exif)`（IFD0 タグ 274、1〜8）を libavif と同じ規則で `irot`（angle 0〜3）と `imir`（axis 0/1）に変換し、`avifImageSetMetadataExif()` の後で必ず設定する。`keep_exif=false` でも向き情報は保持される。
     - **ICC**: `IsIccCompatible()`（サイズ 128B〜約 16MiB、`acsp`、`RGB ` / `GRAY` の一致）を満たす場合のみ `avifImageSetProfileICC()`。グレー画像に RGB ICC が付いていれば埋め込まない。
     - **XMP**: 16 MiB 以下なら `avifImageSetMetadataXMP()`（libavif は `mime` アイテム、`application/rdf+xml` として格納）。超過は `note:` でスキップ。
   - **エンコーダ設定**:
     - `encoder->codecChoice`（`AVIF_CODEC_CHOICE_SVT` / `AVIF_CODEC_CHOICE_AOM`）
     - `encoder->quality = lossless ? 100 : quality`（0〜100）
     - `encoder->speed = 11 - effort`（effort 1 = 最速、10 = 最遅）
     - `encoder->maxThreads = threads > 0 ? threads : 論理コア数`（1〜256。libavif は 2 未満でシングルスレッド）
     - `encoder->autoTiling = AVIF_TRUE`
     - `avifEncoderAddImage(enc, image, 1, AVIF_ADD_IMAGE_FLAG_SINGLE)` → `avifEncoderFinish(enc, &data)`
   - **エラー**: `avifResultToString()` と `encoder->diag.error` をメッセージに含める。auto の SVT 失敗時は `SVT-AV1: ...; libaom: ...` のように両方を出す。
5. **書き込みと後片付け（`ProcessFile`）**
   - 出力先フォルダが無ければ作成。GUID ベースのランダムな一時名を `CREATE_NEW` で作成し、書き込み・`FlushFileBuffers` 後に `MoveFileExW` で本番ファイルへ移動（原子的置き換え）。
   - `MoveFileExW` がアクセス拒否／共有違反／ロック違反で失敗した場合は 60ms 間隔で最大 4 回試行。
   - `overwrite=false` または上書きできない場合（ロック／読み取り専用）は `-1`, `-2` … の別名で保存し `note:` を出す。既存ファイルは変更しない。
   - 入力が中間ファイル（`temp_suffixes` 一致）で `delete_temp=true` かつ入出力が同一ファイルでない場合に限り、書き込み成功後に元ファイルを削除。
   - 1 ファイルごとに「入力 → 出力、解像度、元形式、画質設定（または lossless）、effort、実際の encoder、サブサンプリング、深度、サイズ、bpp、ICC/EXIF/XMP の有無（実際に埋め込まれたか）、処理時間、temp removed」を出力する。
   - `jobs`（既定 0 = 自動、1 = 逐次、`--jobs N` で上書き）が 2 以上の場合、入力をワーカーへ配分して並列処理する。自動時は最大 4 ジョブ。各ワーカーは COM と WIC ファクトリを個別に初期化する。`threads=0` のときは 1 ファイルあたりの `maxThreads` を「最大 1（論理 CPU 数 ÷ jobs）」に分割し、`threads` 明示時はその値を 1 ファイルあたりに使う。出力名の決定と `OutputReservations` への予約は 1 つのミューテックスで直列化し、実際のファイル書き込みは並列に実行する。
6. **エラー時の動作**
   - 複数ファイルは 1 つ失敗しても残りを続行し、1 つでも失敗があれば終了コード 1（引数エラーは 2、成功は 0）。
   - ファイル処理ごと・`wWinMain` 全体で例外を捕捉し、異常終了しない。

## 安全性・堅牢性の設計

| 項目 | 内容 |
|---|---|
| 入出力の同一判定 | `GetFullPathNameW` による正規化比較に加え、既存ファイルは `GetFileInformationByHandle` のボリュームシリアル＋ファイル ID で比較 |
| 上書き | `--no-overwrite` は置換なし移動＋連番リトライ。`overwrite=true` でも既存出力がロック／読み取り専用で置換できない場合は `-1`, `-2` … の別名で保存する。同じ実行に含まれる他の入力や、それ以前に生成した出力とは衝突させず、常に `-1`, `-2` … へ退避する |
| 一時ファイル | GUID ベースのランダム名を `CREATE_NEW` で作成（予測可能な名前・既存ファイルの切り詰めを回避） |
| パス検証 | `suffix` にパス区切りや不正なファイル名文字を許可しない |
| サイズ上限 | 画素バッファ 2GiB、寸法 65535×65535、ICC は 128 バイト以上・約 16MB 以下＋`acsp` 検証＋色空間シグネチャとチャンネル数の一致を確認、XMP は 16 MiB 以下（読み込み・埋め込み共通、超過は warning）、TIFF の直接 EXIF 抽出は 16 MiB 以下（上限超過時は MakerNote → UserComment などの順で省略）、TIFF/PNG/JPEG のメタデータ読み込み上限 64MB |
| メタデータ形式 | PNG iTXt は境界チェック付きで解析。TIFF タグ 700 は WIC の複数型とクラシック TIFF 直接解析（LE/BE、シーク読み出し）の両経路。BMP/GIF は EXIF/XMP を取得しない |
| メタデータ読み込み | WIC の PROPVARIANT は null・巨大配列をガード。EXIF は TIFF ヘッダーに加えて IFD0 の範囲と次 IFD ポインターまで検証し、壊れた EXIF/XMP は警告して続行 |
| Orientation 読み取り | EXIF の IFD0 を境界チェック付きで走査（リトル／ビッグエンディアン対応、不正値は 1） |
| 例外安全 | `std::bad_alloc` やファイルシステム例外を捕捉してエラー報告 |
| 入力形式 | マジックバイトで形式を判定し、WIC のデコーダでデコード。RAW/DNG、AVIF 入力は非対応 |
| libavif エラー | `avifResultToString()` と診断メッセージをエラーメッセージに含める。SVT-AV1 のログはコールバックで抑制 |

## 依存関係・リンク構成

| コンポーネント | バージョン（固定） | ライセンス | `plavif.exe` |
|---|---|---|---|
| libavif（同梱 libyuv サブセット含む） | v1.4.2 + main 修正（`32150627f2fa8dc3215e492c20d9e90836489cbe`、2026-12-30） | BSD-2-Clause（libyuv 部分 BSD-3-Clause） | ✓（`avif.lib`） |
| SVT-AV1（`SvtAv1Enc`） | v4.3.1 + main 修正（`2b58f5bf1c63c14972979094cb7eed2f99f6a1ad`、2026-12-28） | BSD-3-Clause Clear ＋ AOM Patent License 1.0 | ✓（`SvtAv1Enc.lib`） |
| fastfeat（SVT-AV1 同梱） | SVT-AV1 固定コミット同梱 | BSD-3-Clause（Edward Rosten / University of Cambridge） | ✓（`SvtAv1Enc` にリンク。`LICENSE.SVT-AV1-fastfeat` で同梱） |
| x86.h（SVT-AV1 同梱 `third_party/aom/aom_ports`） | SVT-AV1 固定コミット同梱 | BSD-2-Clause ＋ AOM Patent License 1.0 | ✓（`common_dsp_rtcd.c` が include。`LICENSE.aom`／`PATENTS.aom` で同梱） |
| libaom（エンコーダのみ） | v3.15.3 + main 修正（`1ac0eace3fe5dfe4ce32421573ac4c4cc528306c`、2026-12-21） | BSD-2-Clause ＋ AOM Patent License 1.0 | ✓（`aom.lib`） |
| fastfeat（libaom 同梱） | libaom 固定コミット同梱 | BSD-3-Clause（Edward Rosten / University of Cambridge） | ✓（`aom.lib` にリンク。`LICENSE.aom-fastfeat` で同梱） |
| x86inc.asm（libaom 同梱） | libaom 固定コミット同梱 | ISC（x264 project） | ✓（x86 アセンブリに使用） |
| safestringlib（SVT-AV1 同梱） | SVT-AV1 固定コミット同梱 | MIT | –（MSVC では未コンパイル） |
| Highway（libaom 同梱） | libaom 固定コミット同梱 | BSD-3-Clause | –（`CONFIG_HIGHWAY=0`） |
| libwebm / libyuv（libaom 同梱） | libaom 固定コミット同梱 | BSD 系 | –（ライブラリには未リンク） |
| テスト用: Pillow / numpy / tifffile / imagecodecs | requirements.txt | 各ライセンス | –（配布物に含めない） |

- `plavif.exe` は libavif（`avif.lib`）、SVT-AV1（`SvtAv1Enc.lib`）、libaom（`aom.lib`）、および Windows 標準の WIC／システム DLL のみに依存する。すべて x64・静的リンク（`/MT`）。
- ライセンス全文は `dist\licenses\`、`THIRD_PARTY_NOTICES.md`、および各サブモジュール内を参照。
- AVIF のコンテナ／メタデータ処理（ICC/Exif/XMP、`irot`/`imir`、CICP）は libavif が行う。EXIF の `Exif\0\0` 除去、Orientation の独立適用、CICP フォールバックは plavif 側のコード。

## ビルドの仕組み

- サブモジュール：`libavif`（`32150627`、v1.4.2 + main 修正）、`SVT-AV1`（`2b58f5bf`、v4.3.1 + main 修正）、`aom`（`1ac0eace`、v3.15.3 + main 修正）を固定コミットで参照。`build.ps1` は不足分だけ `git submodule update --init --depth 1` で取得する（浅い取得に失敗したら通常取得にフォールバック）。
- **NASM**: `build.ps1` が固定バージョン 2.16.03 の win64 zip を `deps\nasm` にダウンロードし、SHA-256（`3EE47822…26E6`）を検証して展開する。SVT-AV1 と libaom の x86 SIMD アセンブリに使用。
- **Perl**: libaom の CMake が rtcd 生成に Perl を使う。Git for Windows 同梱の `usr\bin\perl.exe` を優先し、無ければ PATH 上の `perl` を使う。
- 各プロジェクトは CMake + Ninja + MSVC で Release ビルドし、`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`（`/MT`）を統一する。SVT-AV1 は `BUILD_APPS=OFF`, `BUILD_TESTING=OFF`, `CMAKE_OUTPUT_DIRECTORY=build\svt\bin`、ヘッダは `build\svt\include\svt-av1\` にコピーして libavif の `Findsvt.cmake` に渡す。libaom は `CONFIG_AV1_ENCODER=1`, `CONFIG_AV1_DECODER=0`, tests/tools/docs/examples OFF、`ENABLE_NASM=ON`。libavif は静的ビルド（`BUILD_SHARED_LIBS=OFF`）で apps/tests/examples OFF、`AVIF_CODEC_SVT=SYSTEM`、`AVIF_CODEC_AOM=SYSTEM`（`AVIF_CODEC_AOM_ENCODE=ON`, `AVIF_CODEC_AOM_DECODE=OFF`）、`AVIF_LIBYUV=OFF`、その他の外部依存（zlib/libpng/libjpeg/libxml2/argparse）も OFF。`AVIF_LIBYUV=OFF` でも libavif 同梱の libyuv サブセットはコンパイルされる。
- `plavif\trim_paths.cmake` を `CMAKE_PROJECT_INCLUDE` で SVT-AV1・libaom・libavif・plavif の全 configure に注入し、MSVC の `/d1trimfile:<リポジトリルート>` でビルド環境の絶対パスをバイナリから除去する（`PLAVIF_TRIM_ROOT` は build.ps1 が渡し、リポジトリにはハードコードしない）。
- `build.ps1` は `dist\licenses\` に `LICENSE.plavif`、`LICENSE.pltools-common`、`LICENSE.libavif`、`LICENSE.SVT-AV1`、`PATENTS.SVT-AV1`、`LICENSE.SVT-AV1-fastfeat`、`LICENSE.aom`、`PATENTS.aom`、`LICENSE.aom-fastfeat`、`LICENSE.aom-x86inc.txt`、`LICENSE.aom-highway` を同梱する。

## テスト

- `tests\run_tests.py` は E2E テスト（Pillow 13 の AVIF デコード、numpy での画素比較、`tests\avif_check.py` の簡易 ISOBMFF パーサでのコンテナ検証）。
- `tests\avif_check.py` は `ftyp`、`meta`/`iinf`/`iloc`/`pitm`/`iprp`、アイテム（`av01`/`Exif`/`mime`）、プロパティ（`ispe`/`pixi`/`av1C`/`colr`/`irot`/`imir`）と Exif/XMP ペイロードを解析する。10/12bit やプロファイル、行列係数など Pillow から取得できない情報の検証に使う。
- `tests\make_testdata.py` は合成画像・合成 ICC・合成 EXIF（GPS を含む）・合成 XMP・8/16bit の TIFF/PNG/JPEG/BMP/GIF、RGBA PNG、8bit/16bit グレー、Orientation=6 の PNG を生成する。外部の著作物に依存しない。
- 主な検証内容：既定設定、`quality=100` とロスレスの違い、16bit→10bit、ロスレス 8bit の完全一致と 16bit の 12bit 丸め note、グレースケール（AOM・4:0:0）、4:4:4/4:2:2/12bit、既定 4:2:0（SVT-AV1）と 4:4:4 指定時の libaom 直接選択、メタデータの保持/除去、ICC なし時の sRGB CICP、Orientation の `irot`/`imir`、壊れた EXIF のスキップ、16MiB 超 XMP のスキップ、RGBA のアルファ破棄、各入力形式、命名・中間ファイル削除・上書き・ロック時別名、INI/CLI の優先順位、複数入力・終了コード。
