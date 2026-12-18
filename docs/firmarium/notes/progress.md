# 進度日誌（跨 session 接手用）

新 session：先讀這個檔案，再讀 `decisions.md`、`01-feasibility.md`。

## 目前狀態

- Phase：**0 完成，停在 Gate 0**，等使用者實機回報。管線不通就不進 Phase 1。
- 工作 branch：`firmarium/main`。
- Gate 0 IPA：`ipa` run 50276255378，artifact `firmarium-v0.0.1-build4-ipa`（bundle ID `dev.firmarium.app`，名稱 Firmarium，2026-12-25 到期）。
- 下一步：使用者確認 bundle ID → iLoader 安裝 → 回報（`sideload.md` Gate 0 §4）→ 依結果進 Phase 1。

## 2026-12-18 session 1

完成：
1. 環境驗證（`00-environment.md`）。Actions 已啟用；`actions/permissions` API 被 proxy 擋，但 runs／jobs／logs 可讀。
2. 建立 `firmarium/main`；`.claude/settings.json` 設 `attribution.sessionUrl=false`；測試 commit 無 `Claude-Session:` trailer。
3. `AGENTS.md` 加 `## Firmarium fork overrides`；`CLAUDE.md` 未動。
4. AEmulator Plus clone 到 `.upstream/AEmulator-Plus`（`be052f303f652853a4e3b2ecb1ff6c1fdc7e692e`）。
   注意：session 掛進來的 `AemulatorPlus-iOS` repo 是使用者自建的空私有 repo，不是 AEmulator-Plus 的 fork。
5. 解析上游 `Andarium-1.3-20.ipa` 的簽章（ad-hoc + 三個 entitlements），寫進 `01-feasibility.md` §7。
6. 在 VM 上用 `install-release.py` 驗證上游 `andarium-1.3` 的 Android release + AOT artifact 可安裝。
7. 新增 `linux-ci.yml`（隱私、授權、commit message、shell 檢查，已綠）與 `ipa.yml`、`firmarium/ci/*`。
8. `01-feasibility.md`、`decisions.md`、`sideload.md`、`NOTICE.md`、`architecture.md` 第一版。


### Gate 0 報告（2026-12-18）

1. **完成了什麼**：雲端寫程式 → GitHub Actions（`xcode-27` 標準 runner）建置 → 側載 IPA 的管線打通。在未修改的 Andarium 原始碼上（只在打包時改 bundle ID 與名稱），從上游 `andarium-1.3` 的已接受預建產物建出 1.27 GB 的 IPA，ad-hoc 簽章並內嵌上游側載版同樣的三個 entitlements；上游的 `check-embedded-artifacts` gate 全部通過。
2. **變更檔案與 commit 範圍**：`4bf7e62..（本次）`，在 `firmarium/main`。新增 `.claude/settings.json`、`.github/workflows/{linux-ci,ipa}.yml`、`firmarium/ci/*`、`NOTICE.md`、`Firmarium-PROMPT.md`、`docs/firmarium/**`；修改 `.gitignore`、`AGENTS.md`（fork overrides）、`scripts/audit-source-tree.cmake`（根目錄 allowlist 加兩個檔名）。
3. **檢查**：
   - VM：`check_environment_portability.py`、`check_license_headers.py`、`audit-source-tree.cmake`、`install-release.py`（上游 release + AOT）皆通過。
   - CI：linux-ci 50276255343 成功；ipa 50276255378 成功（archive 內 `check-embedded-artifacts` 全過、`codesign --verify --deep --strict` 通過、entitlements 檢查通過）。
   - 沒跑：`check-unit`／`check-integration`（`apple-ci.yml` 還沒寫，Phase 0 範圍外）；`Andarium/scripts/check-release-archive.py` 在 log 中沒看到執行紀錄，不確定 unsigned archive 是否會觸發，未手動補跑；IPA 本身無法在 VM 下載檢查（artifact 的 blob 網域被 proxy 擋）。
4. **CI 用量**：macOS 共約 55 分（三次 ipa：17 分失敗、20 分失敗、17.6 分成功）；artifact 1.27 GB。
5. **新發現**：
   - 【事實】依賴建置比預期快很多（13 分），磁碟充足（≥ 42 GiB）。
   - 【事實】`actions/setup-python` 的 macOS Python 解不開上游 release 的 xz；改用 Homebrew Python 3.13 解決。
   - 【事實】上游的 architecture audit 禁止根目錄出現其他 `.md`。
   - 【事實】session 的 `AemulatorPlus-iOS` 是空私有 repo，不是 AEmulator-Plus 的 fork。
   - 其餘見 `01-feasibility.md`。
6. **需要使用者做的事**：見下方「待辦」。
7. **剩餘外部前置條件**：Gate 0 實機結果；`firmarium/main` 設為 default branch。

### 待辦（使用者）
1. 確認 bundle ID `dev.firmarium.app` 與名稱 `Firmarium`（一旦安裝就固定）；要換的話告訴我，重建約 18 分。
2. GitHub repo Settings → Branches → default branch 改成 `firmarium/main`（之後才能從 Actions 頁面手動觸發 `ipa`）。
3. 依 `docs/firmarium/sideload.md` 的 Gate 0 步驟安裝與回報。
4. 告訴我 Gate 1 的測試韌體要用 §2.4 的哪種方式取得。
