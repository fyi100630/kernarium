# 進度日誌（跨 session 接手用）

新 session：先讀這個檔案，再讀 `decisions.md`、`01-feasibility.md`。

## 目前狀態

- Phase：**0**（盤點、設定、CI 打通）。
- 工作 branch：`firmarium/main`。
- 下一步：等 `ipa` workflow 第一次跑完 → 依 log 修正 → 產出 Gate 0 IPA → Gate 0 報告。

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

進行中：`ipa` run 50269536657。
