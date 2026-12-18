# CI 用量紀錄

公開 repo 的標準 runner 不計費；這裡記錄時間、磁碟與 artifact 大小，作為規劃依據。

| 日期 | workflow / run ID | 結果 | 時間 | 磁碟 | artifact |
|---|---|---|---|---|---|
| 2026-12-18 | linux-ci 50269344376 | 失敗（shellcheck SC1007） | ~1 分 | — | — |
| 2026-12-18 | linux-ci 50269536734 | 成功 | ~1 分 | — | — |
| 2026-12-18 | ipa 50269344296 | 取消（被新 push 取代，未開始） | — | — | — |
| 2026-12-18 | ipa 50269536657 | 失敗：`install-release.py` 解不開 xz（setup-python 的 liblzma）；依賴快取因 job 失敗未存 | 17 分（ios-network 2.5 分、Mesa 等 10 分、預建產物下載 + 驗證 0.5 分） | 開始可用 42 GiB，刪掉其他 Xcode 後 52 GiB，依賴建完 50 GiB | — |
| 2026-12-18 | ipa 50272773333 | 失敗：architecture audit 拒絕根目錄的 `NOTICE.md`、`Firmarium-PROMPT.md`；依賴快取已存 | 20 分（預建產物 3.5 分、ios-network 2 分、Mesa 8 分、runtime 3.5 分） | — | — |
| 2026-12-18 | ipa 50276255378 | **成功**，產出 `firmarium-v0.0.1-build4-ipa`；`check-embedded-artifacts` 全過；codesign verify 通過，三個 entitlements 都在 | 17.6 分（依賴快取命中；預建產物 3.5 分、runtime 4.5 分、archive 5 分、打包簽章 1 分） | 開始 42 GiB 可用，刪 Xcode 後 52 GiB，依賴後 49 GiB | IPA 1,273,568,638 bytes；artifact 1,273,568,806 bytes，保留到 2026-12-25 |

## 小結

- 無快取的首次完整建置估計約 30 分（依賴 13 分 + 其餘 17 分）；有快取約 18 分。
- 磁碟不是瓶頸（全程 ≥ 42 GiB 可用）。
- 雲端 VM 無法下載 Actions artifact（blob storage 網域被 proxy 擋），IPA 內容只能靠 CI 內的檢查驗證。

## apple-ci check-unit（2026-12-18，run 50297437648）

- 【事實】667 個 unit test 通過 650 個。失敗的 17 個集中在：SME（`arm64-instruction-corpus-sme-native-v2` 報 `gadgets-skipped-by-host-feature=28356`，runner 是沒有 SME 的 M1）、GPU 與影像編解碼（Metal 4／硬體 codec）、以及 tsan 與計時相關的 timeout（3 核心）。都在 Firmarium 沒改過的上游程式碼裡，也沒有 guest SIGILL。
- 【事實】第三次 run（50307601626）失敗 19 個：其中 4 個不在前兩次（camera-background-video、kernarium-loader-audio-activity、platform-video-encoder-recovery、vhost-user-request-gate-quiet），而前兩次 timeout 的 memory-domain-heap、memory-frame-holders 這次通過 → runner 上有一部分是間歇性失敗，baseline 改為歷次失敗的聯集。
- 【推測】個別失敗的確切原因未逐一確認。清單記在 `firmarium/ci/check-unit-runner-baseline.txt`；`ctest-baseline.py` 只在清單外出現新失敗時讓 job 失敗，清單內的測試若通過會提示縮小清單。

## guest-boot simulator（2026-12-18，run 50309878813，成功）

| 步驟 | 時間 |
|---|---|
| runner set-up + 預建產物 | 約 7 分 |
| ios-network（Simulator）／software GPU prefix（含 LLVM） | 快取命中（第一次建置：network 2 分、GPU + LLVM 30 分，run 50302502924） |
| Simulator Android runtime + stage | 5.5 分 |
| 開 Simulator | 8 分 |
| 上游 release 第一次開機 UI test（含 Xcode 建置） | 33 分（測試本身 572 秒） |
| importer + round trip + stage proof | 2 分 |
| Path T proof 第一次開機 UI test | 14 分（測試本身 674 秒） |
| 合計 | 約 61 分 |

- 標準 runner 的同時 macOS job 數有限：ipa run 50309974238 在排隊 15 分鐘後沒拿到 runner 就被取消（job 沒有任何 step），之後手動 re-run。

## guest-boot simulator 加 ext4 lane（2026-12-18，run 50325663409，成功）

- 【事實】`ext4-bundle`（ubuntu-latest）：carve system → `firmarium-fs extract` → `mke2fs -t ext4 -d` → import，約 4 分；artifact 約 542 MiB，保留 1 天。
- 【事實】第一次嘗試的 `simulator` job 排隊 15 分鐘沒拿到 macOS runner 就被取消（0 個 step），re-run failed jobs 後第二次嘗試正常下載第一次的 artifact。
- 【事實】`simulator` job 69 分：三次第一次開機測試各 513、538、478 秒（上游 release、round-trip Path T、ext4 Path T），都是 `TEST SUCCEEDED`。

## ipa 加 Path T proof IPA（2026-12-18，run 50345611131，成功）

- 【事實】兩個 artifact：`firmarium-v0.0.1-build13-ipa`（1,273,568,806 B）與 `firmarium-v0.0.1-build13-path-t-proof-ipa`（1,277,521,300 B），都保留到 2026-12-25。
- 【事實】proof 的部分（Homebrew importer、round trip、stage、Debug archive、打包、上傳）從 17:29 到 17:35，大約多 6 分鐘；兩個 app 都通過 `codesign --verify --deep --strict`。

## guest-boot simulator 加 app 內匯入（2026-12-18，run 50355900321，成功）

| 步驟 | 時間 |
|---|---|
| runner set-up + 預建產物 | 約 7 分 |
| ios-importer prefix（Simulator，第一次建置）+ importer 函式庫 | 1 分 |
| Simulator runtime + stage | 4 分 |
| 開 Simulator | 9 分 |
| 上游 release 第一次開機（含 Xcode 建置） | 22 分（測試 331 秒） |
| app 內匯入 + 重開 + 第一次開機 | 10 分（測試 436 秒） |
| ext4 Path T stage + 第一次開機 | 11 分（測試 491 秒） |
| 合計 | 約 63 分 |
