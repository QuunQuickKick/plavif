# ビルドとテスト

現在のバージョン: **0.1.2**

## 必要な環境

- Windows 10/11 x64
- Visual Studio 2022 Build Tools（C++ x64 ツールチェーン、CMake、Ninja を含む）
- Git（Perl 同梱の Git for Windows を推奨）
- PowerShell 5.1 以上
- Python 3（テスト用）
- ネットワーク接続（初回のサブモジュール取得と NASM ダウンロード）

NASM（2.16.03）は `build.ps1` が `deps\nasm` に自動取得します。手動インストールは不要です。libaom のビルドには Perl を使いますが、Git for Windows の `usr\bin\perl.exe` を自動的に検出します。

## セットアップとビルド

```powershell
git clone <repository-url> plavif
cd plavif
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt
.\build.ps1
```

`build.ps1` は以下を順に実行します。

1. `VERSION` / `README.md` / `docs\build.md` のバージョン整合チェック（`tools\check-version.ps1`）
2. Visual Studio・CMake・Ninja の探索、NASM の取得（SHA-256 検証）と Perl の探索
3. サブモジュール（`libavif`、`SVT-AV1`、`aom`）の不足分取得
4. SVT-AV1 のビルド（静的、`/MT`、`SvtAv1Enc.lib`、API ヘッダを `build\svt\include\svt-av1` にコピー）
5. libaom のビルド（静的、エンコーダのみ、`/MT`、`build\aom\aom.lib`）
6. libavif のビルド（静的、`/MT`、`build\libavif\avif.lib`）
7. `plavif.exe` のビルドと `dist\` の作成（ドキュメント・ライセンス同梱、`--version` 検証）
8. `.venv` があれば Python テストを実行（無ければスキップ）

オプション：

- `.\build.ps1 -Clean` — `build\` と `dist\` を削除してからビルド（`deps\nasm` は再利用）
- `.\build.ps1 -SkipTests` — テストを省略

初回はサブモジュール取得と 3 ライブラリのコンパイルで数分かかります。2 回目以降は Ninja の差分ビルドになります。

> 注意: `.venv\Scripts\python.exe` が無いと `build.ps1` はテストをスキップしたまま成功します。テストを実行したか必ず確認してください。

## 個別にテストする

```powershell
.\build.ps1 -SkipTests
.\.venv\Scripts\python.exe tests\make_testdata.py   # 必要なら（tests\data を生成）
.\.venv\Scripts\python.exe tests\run_tests.py
```

- テストは `build\plavif\plavif.exe` を実行します（`dist\` の exe ではありません）。
- `tests\data` と `tests\work` は生成物なのでコミットしません。
- Pillow が AVIF に非対応の環境ではテスト冒頭で明示的に失敗します（Pillow 13 のホイールは AVIF 対応）。
- テストに単体実行の絞り込み機能はありません。個別のケースは `tests\run_tests.py` に追記するか、生成済みの `tests\data` に対して exe を直接実行して確認します。

## バージョン管理

- バージョンの正はリポジトリルートの `VERSION` です。
- `README.md` の `**バージョン: X**`、`docs\build.md` の `現在のバージョン: **X**` を一致させます。手動で複数箇所を書き換えず、通常は `tools\release.ps1` を使ってください。
- `build.ps1` は `tools\check-version.ps1` を通し、パッケージ後の `plavif.exe --version` が `plavif <version> ` で始まることも検証します。

### バージョン履歴

- `0.1.0` — 初期リリース。PhotoLab 9 中間ファイルの自動処理、TIFF / PNG / JPEG / BMP / GIF 入力、AVIF エンコード（既定 4:2:0・`quality=80`・`effort=5`、16bit 入力は 10bit、`--depth 12` 対応）、SVT-AV1 / libaom の自動選択、グレースケール 4:0:0、8bit ロスレス（4:4:4・identity 行列）、ICC / EXIF / XMP 保持、Orientation の `irot`/`imir` 反映、進捗表示、複数入力の並列処理（`jobs` / `--jobs`）、libavif v1.4.2・SVT-AV1 v4.3.1・libaom v3.15.3 以降の main 修正（固定コミット `32150627` / `2b58f5bf` / `1ac0eace`）を含む
- `0.1.1` — ライセンス表記・同梱物の修正（機能変更なし）。libaom 同梱の fastfeat が `aom.lib` にリンクされることを `THIRD_PARTY_NOTICES.md` / `docs\technical.md` に反映し、aom 側の fastfeat ライセンス全文を `licenses\LICENSE.aom-fastfeat` として追加同梱（`dist\licenses\` は 11 ファイル）。テスト専用依存 Pillow のライセンス表記を `MIT-CMU License` に統一
- `0.1.2` — 共通コアの WIC デコーダー（`pl::DecodeImageWithWic()`）へ移行（機能追加なし）。TIFF / PNG / JPEG / BMP / GIF の画素デコードと ICC / EXIF / XMP / IPTC の取得処理を `common/pltools-common` に統一し、plavif 側の `win_decode.cc` を削除。入出力形式・メタデータ保持・画質は従来どおり。WebP 入力と 65,535 画素超過時のエラー文言を明確化

### リリース手順

```powershell
.\tools\release.ps1 -Bump patch          # 0.1.0 -> 0.1.1
.\tools\release.ps1 -Version 0.2.0       # 明示指定
.\tools\release.ps1 -Bump minor -Push    # main とタグを origin へ push
```

- 現在の `VERSION` より大きい値、クリーンな `main` が必要です。
- `VERSION`・`README.md`・`docs\build.md` を更新し、チェックと全テスト後に `Release vX` コミットと注釈付きタグ `vX` を作成します。
- 既定ではローカルのみです。push・タグ・リリースは明示的な指示があるときだけ行ってください。
- 既に `VERSION` を更新済みの場合は手動でリリースコミット・タグを作成し、`.\tools\check-version.ps1 -Tag vX -RequireHeadTag` で検証します。

## CI / GitHub Actions

`.github\workflows\build.yml` は `main` への push と Pull Request でビルドとテストを実行し、`v*` タグの push で `plavif-<version>-windows-x64.zip` を作成して GitHub Release を公開します。

- ランナーは `windows-latest`、Python は 3.13、`build.ps1` が NASM を自動取得します。
- リリース zip は `dist\*` を圧縮したものです（`plavif.exe`、`plavif.ini`、`README.md`、`LICENSE`、`THIRD_PARTY_NOTICES.md`、`docs\`、`licenses\`）。

## トラブルシューティング

| 症状 | 対処 |
|---|---|
| `NASM archive SHA-256 mismatch` | `deps\nasm-2.16.03-win64.zip` が壊れているか別物。ファイルを削除して再実行 |
| `nasm.exe not found` / `Unable to find assembler` | `deps\nasm` の展開に失敗している。`build.ps1 -Clean` か `deps\nasm*` を削除して再実行 |
| `perl.exe not found` | Git for Windows をインストールするか、PATH に `perl` を通す |
| `git submodule update failed` | ネットワーク・プロキシを確認。手動で `git submodule update --init libavif SVT-AV1 aom` を実行 |
| `Required static library not found` | 先に SVT-AV1 / libaom / libavif のビルドが成功している必要がある。`build.ps1` のログ（`build\*.log`）を確認 |
| `binary version check failed` | `VERSION` と exe のビルド結果が不整合。`build.ps1 -Clean` を試す |
| バージョン整合チェックに失敗する | `VERSION`・`README.md`・`docs\build.md` のバージョン表記を確認（`tools\check-version.ps1`） |
| テストがスキップされる | `.venv\Scripts\python.exe` が無い。上記のセットアップ手順で venv を作成 |
| テストが AVIF 非対応で失敗する | `pillow>=13` が入っているか確認（`pip install -r tests\requirements.txt`） |
