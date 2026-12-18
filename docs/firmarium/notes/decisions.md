# 設計決策紀錄

每條：選項、選擇、理由、日期、狀態。

## D1 工作 branch（2026-12-18，已定）
- 選項：`firmarium/main`（專案 prompt §3.2）；雲端 session 指定的 `claude/*` branch。
- 選擇：`firmarium/main` 為工作 branch，所有 commit 一般 push 到這裡；`main` 保持與上游一致。
- 待使用者：把 `firmarium/main` 設成 fork 的 default branch，`workflow_dispatch` 才能從 Actions 頁面觸發。

## D2 macOS runner 與 Xcode（2026-12-18，已定）
- 選項：`macos-26`、`macos-latest`、`xcode-27`。
- 選擇：`xcode-27`（標準 arm64 runner），`xcode-select` 到 `/Applications/Xcode_27.2.app`。
- 理由：【事實】`Andarium.xcodeproj/project.xcproj` 是 Xcode 27 的 JSON 格式（`Andarium/README.md`）；上游 1.3 IPA 的 `DTXcodeBuild` 是 27B52（Xcode 27.2）；runner-images 的 `xcode-27-arm64-Readme.md` 列出 `Xcode_27.2.app`（27B52），預設是 27.1。不用 `-xlarge`（larger runner 收費）。

## D3 側載 IPA 的簽章方式（2026-12-18，已定）
- 選項：完全不簽章；ad-hoc 簽章 + entitlements；開發者憑證簽章。
- 選擇：ad-hoc（`codesign -s -`），app 帶 `sideload.entitlements`（Increased Memory Limit、Extended Virtual Addressing、`get-task-allow`），framework 不帶 entitlements。
- 理由：【事實】與上游 `Andarium-1.3-20.ipa` 的簽章結構逐項一致（見 `01-feasibility.md` §7）；不需要任何 secret。

## D4 bundle identifier 與名稱的套用方式（2026-12-18，Gate 0 暫定）
- 選項：改 `project.xcproj`；`xcodebuild` 命令列覆寫 `PRODUCT_BUNDLE_IDENTIFIER`；archive 後改 `Info.plist` 再簽章。
- 選擇（Gate 0）：archive 後由 `firmarium/ci/package-ipa.sh` 改 `CFBundleIdentifier`、`CFBundleDisplayName`、版本號，再 ad-hoc 簽章。
- 理由：Gate 0 要求「未修改的 Andarium 原始碼」；命令列覆寫會套到 Swift package 的資源 bundle。Phase 3 改 app UI 時改成在 xcconfig 正式設定，並換掉 Andarium 的圖示。

## D5 bundle identifier（2026-12-18，**待使用者確認**）
- 提案：`dev.firmarium.app`，名稱 `Firmarium`。
- 一旦用 iLoader 安裝就不再改（免費 Apple ID 的 App ID 名額、guest 資料保留）。`ipa.yml` 的 `bundle_id` 輸入預設即此值。

## D6 上游預建產物（2026-12-18，已定）
- 選擇：kernel bundle、Android release、AOT artifact 一律取自上游 release `andarium-1.3`，以 SHA-256 固定（`firmarium/ci/upstream-prebuilts.tsv`），與 `accepted-*.env` 選定的 ID 一致。
- 理由：【事實】AOSP 等級的 Android 建置無法在標準 runner 上完成；上游 README 指示使用 release 的預建映像。

## D7 `ipa.yml` 的 push 觸發（2026-12-18，暫時）
- 選擇：除 `workflow_dispatch` 外，push 到 `firmarium/main` 時也跑（只改 `docs/**` 或 `*.md` 時不跑）。
- 理由：default branch 還不是 `firmarium/main` 時，`workflow_dispatch` 無法觸發；CI 管線穩定後移除。

## D8 授權（2026-12-18，暫定）
- 選擇：自己從零寫的 Firmarium 程式碼用 GPL-2.0-or-later（與 Kernarium 相同，`repository-license-headers` 預設規則）。第一個從 AEmulator Plus 衍生的檔案出現時，該檔案用 GPL-3.0-or-later，並同時：加 `LICENSES/GPL-3.0-or-later.txt`、在 `tests/tooling/cmake/check_license_headers.py` 為該位置加規則、在 `NOTICE.md` 列出。
- 理由：GPL-2.0-or-later 可以併入 GPL-3.0 的整體作品；只在真的衍生時才改，避免整個 repo 被迫改授權。

## D9 Firmarium 程式碼位置（2026-12-18，暫定）
- 選擇：頂層 `firmarium/`（`firmarium/ci/` CI 輔助；`firmarium/importer/` Phase 1 的 C++20 importer）。
- 理由：AGENTS.md 只保留 repo 根目錄的「檔案」，頂層子系統目錄（`android/`、`tools/`…）是既有慣例。

## D10 根目錄的 Firmarium 文件（2026-12-18，已定）
- 問題：【事實】`scripts/audit-source-tree.cmake` 的 architecture audit 只允許根目錄有 `AGENTS.md`、`CLAUDE.md`、`README.md`，第二次 `ipa` run（50272773333）因 `NOTICE.md`、`Firmarium-PROMPT.md` 失敗。
- 選項：把兩個檔案移進 `docs/firmarium/`；擴充 audit 的 allowlist。
- 選擇：擴充 allowlist（只加這兩個檔名），與 AGENTS.md 的 fork override 一致，符合專案 prompt 的 repo 結構。`linux-ci` 同時跑這個 audit，提早抓到。

## D11 Importer 的解壓與相依（2026-12-18，已定）
- 選項：Linux 與 Apple 都用系統函式庫；新增進 `dependencies/` 的 verified prefix；自寫解碼器。
- 選擇：LZ4（block 與 frame）自己寫（EROFS 需要部分解碼，而且 Apple 的 `libcompression` 沒有對應的部分解碼）；zlib、bzip2、liblzma、brotli、zstd 在 Linux 獨立建置時用系統函式庫（`find_package`／明確的 `find_library`，不用 pkg-config）。Apple 建置（Phase 1 後段）改用 `libcompression`（zlib、LZMA、brotli）與 SDK 的 libz／libbz2，zstd 需另外評估。
- 理由：【事實】真實的 Android 17（Andarium release r39）四個 EROFS 分區都只用 zstd（`available_compr_algs=0x8`），所以 zstd 是必要的，不是選配。

## D12 Path 建議的判斷（2026-12-18，暫定）
- 選擇：Treble + arm64 + API ≥ 36 → `T`；其他 ARM → `L`；非 ARM → `unsupported`；讀不到 build.prop → `unknown`。
- 理由：見 `01-feasibility.md` §5；API 36 的界線在 Phase 2 實測後調整。
