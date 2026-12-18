# 00 — 雲端 session 環境驗證

驗證日期：2026-12-18（Phase 0，第一個 session）。所有值都去除了帳號、機器與 session 識別資訊。

## 雲端 VM

| 項目 | 結果 | 標記 |
|---|---|---|
| OS | Ubuntu 24.04.5 LTS，x86_64，kernel 6.18.x | 【事實】`uname -a`、`/etc/os-release` |
| CPU / RAM | 4 vCPU、15 GiB RAM、無 swap | 【事實】`nproc`、`free -h` |
| 磁碟 | 根目錄約 60 GB 可用（`df` 顯示 252G 的檔案系統，但實際配額另計） | 【事實】`df -h`；配額以 session 說明為準 |
| 工具 | GCC 13.3、Clang 18.1、CMake 3.28.3、Ninja 1.11.1、Python 3.13、Java 21、Go 1.24、Rust 1.97、Docker | 【事實】`check-tools` |
| `GH_TOKEN` | 佔位字串 `proxy-injected` | 【事實】只印了前 20 字元 |
| Kernarium clone | shallow（約 325 個 commit），`main` = 上游 `25a7873` | 【事實】`git rev-parse --is-shallow-repository`、`git ls-remote` |

## GitHub

| 項目 | 結果 | 標記 |
|---|---|---|
| fork | 公開，`fork: true`，parent = `imxieyi/Kernarium`，default branch = `main` | 【事實】`gh api repos/{owner}/{repo}` |
| `actions/permissions` | proxy 擋下（HTTP 403，"not permitted through this proxy"），無法用 API 讀 | 【事實】 |
| `actions/workflows`、`actions/runs`、`actions/artifacts` | 可讀 | 【事實】 |
| Actions 是否啟用 | 已啟用：push workflow 後 `linux-ci`、`ipa` 立刻排入執行 | 【事實】`gh api .../actions/runs` |
| push | 一般 push 到 `firmarium/main` 成功 | 【事實】`git push` 輸出 |
| 第二個掛進 session 的 repo | **是使用者自建的空私有 repo（只有 README），不是 AEmulator-Plus 的 fork** | 【事實】`gh api`：`fork: false`、`size: 0` |
| AEmulator Plus 原始碼 | 公開 repo 可直接匿名 `git clone`，已 clone 到 `.upstream/AEmulator-Plus`（gitignored），commit `be052f303f652853a4e3b2ecb1ff6c1fdc7e692e` | 【事實】 |
| 上游 Kernarium release | 下載網址（`github.com/imxieyi/Kernarium/releases/download/...`）可直接下載；releases API 需 `add_repo`，HTML 頁面被 proxy 擋 | 【事實】 |

## 網路（VM 的 Limited allowlist）

| 網域 | 結果 |
|---|---|
| `github.com`（git、release 下載）、`pypi.org` | 可連 |
| `dl.google.com` | 可連（HTTP 302） |
| `android.googlesource.com`、`gitlab.freedesktop.org`、`gitlab.gnome.org`、`git.kernel.org`、`sourceware.org`、`snapshot.debian.org`、`docs.github.com` | proxy 拒絕（403） |

【事實】`dependencies/manifest.tsv` 會連 `github.com`、`gitlab.freedesktop.org`、`gitlab.gnome.org`、`git.savannah.gnu.org`、`git.kernel.org`、`sourceware.org`、`snapshot.debian.org`。Apple 依賴本來就只在 macOS runner 上建，所以 **VM 目前不需要額外開放網域**。之後若要在 VM 上建 AOSP 系 guest 產物，再依需要請使用者開放 `android.googlesource.com`。

## Claude Code 設定

- 【事實】`.claude/settings.json` 設定 `{"attribution": {"sessionUrl": false}}`（key 來自 Claude Code settings reference 的 `attribution.sessionUrl`）。
- 【事實】`/.claude/` 原本整個被 `.gitignore` 忽略；改成 `/.claude/*` 加 `!/.claude/settings.json`。
- 【推測】文件說多 repo 的 session 只從各 repo 讀 `enabledPlugins` 等少數 key，本 session 掛了兩個 repo，所以這個設定在本 session 可能不生效。不論設定是否生效，commit message 一律手動檢查，不含 `Claude-Session:`（§3.2 第 7 條）。
