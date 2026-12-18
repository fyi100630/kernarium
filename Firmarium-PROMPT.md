# 專案 Prompt：Kernarium × AEmulator Plus → iPhone 任意 Android 韌體模擬器

工作代號：**Firmarium**（之後可改名）

> 給 **Claude Code（雲端 session）**。請完整讀完再動手。
> 本文件標【事實】的內容附來源；標【推測】的內容未經驗證，你必須自己確認後才能依賴。
> 使用者是有經驗的 Android ROM 移植者（做過 ColorOS、HyperOS、One UI GSI、EMUI GSI、Flyme 等移植），熟悉 Treble/GSI、vendor/HAL、SELinux、super/payload 解包。報告可以直接用專業術語，不用解釋基本概念。

---

## 0. 你的角色與最終交付物

你是這個專案唯一的實作者，在 Claude Code 雲端 session 裡工作。**你沒有 Mac，也碰不到使用者的任何電腦。** 所有 Apple 平台的建置與測試都透過使用者 GitHub repo 的 GitHub Actions（GitHub-hosted macOS runner）完成；實機測試由使用者在 iPhone 上做。

最終交付物：

1. 由 GitHub Actions 產出、可側載到 iPhone 的 **IPA**（以 workflow artifact 形式提供下載；不用 Apple 憑證簽章，但必須依上游的側載 IPA 做法內嵌 entitlements，見 §7）。使用者用 iLoader 和免費 Apple ID 重簽安裝。App 能讓使用者匯入自己手上的 Android 韌體檔，並開機成可操作的 Android 系統。
2. 完整原始碼、CI workflow、建置腳本、測試、文件，全部推送到使用者的 GitHub repo。
3. 每個 Gate 與每個 session 結束時的報告（格式見 §12）。

**不是**交付物：任何 ROM／韌體本身。IPA、repo、CI artifact 裡都不得內嵌任何第三方廠商韌體。

### 非目標
- 不上架 App Store（上游 Andarium 已被 Apple 下架，本專案只走側載）。
- 不內建 Google Play Services（上游 Andarium 的 LineageOS 也沒有）。
- 不建立 GitHub Release，不對外宣傳或散佈 IPA。

---

## 1. 背景

### 1.1 上游一：Kernarium / Andarium

- 來源：https://github.com/imxieyi/Kernarium （作者 Yi Xie）
- 【事實】Kernarium 以 User-mode Linux 在 iOS 上原生跑 Linux 核心：核心編成原生 arm64、連結到 iOS runtime framework，README 標示 mainline 6.18 LTS。（來源：Kernarium README）
- 【事實】使用者空間程式透過類 iSH 的 threaded interpreter 執行，支援 SMP；guest CPU 支援 arm64、arm32、x86_64。README 列有 JIT，但 TestFlight 版只有直譯器。（來源：Kernarium README）
- 【事實】圖形：Vulkan 1.4 由 KosmicKrisp（Vulkan→Metal）提供，OpenGL 4.6 與 GLES 3.2 由 Zink 提供；影音編解碼走 VideoToolbox。（來源：Kernarium README）
- 【事實】Andarium 是建在 Kernarium 上的 Android 模擬器 app，內含 LineageOS 24（Android 17）的單一 guest。（來源：https://www.ithinkdiff.com/andarium-android-on-iphone-testflight-beta/ ）
- 【事實】Andarium 1.2 的 IPA 約 1.3 GB，需要 A14 以上晶片、iOS 26 以上；免費 Apple ID 可用，但 7 天後過期，要重新整理。（來源：https://www.ithinkdiff.com/andarium-removed-app-store-altstore/ ）
- 【事實】側載版 IPA 需要 Increased Memory Limit 與 Extended Virtual Addressing 兩個 entitlement；側載版支援透過 StikDebug 的實驗性 JIT；裝置剩餘空間低於 1 GiB 時 Andarium 會暫停 guest，回到 1.5 GiB 以上才能繼續。（來源：iThinkDiff TestFlight 那篇）
- 【事實】免費帳號下，除非側載工具保留 Increased Memory Limit，否則 Android 能用的記憶體會變少；AltStore 2.2 以後會保留，SideStore 預設不會。（來源：iThinkDiff 下架那篇）
- 【事實】授權：預設 GPL-2.0-or-later；Android overlay、sepolicy、sensors、測試 app 為 Apache-2.0。以各檔 SPDX header 為準。（來源：Kernarium AGENTS.md）

#### Kernarium AGENTS.md 重點
本 repo 是 Kernarium 的 fork，Claude Code 會透過 repo 的 `CLAUDE.md`（內容是 `@AGENTS.md`）自動讀到完整規則。以下只列和本專案最容易衝突的部分，**以 repo 內最新版 AGENTS.md 為準**：

- 建置系統：CMake 3.27+ 與 Ninja，使用 checked-in presets；`CMakeUserPresets.json` 是本機檔案且被 ignore。
- 支援產品：arm64 macOS、iOS device、iOS Simulator。
- Apple 建置只吃已接受的 prebuilt kernel bundle，**不得跑 Kbuild**；kernel 原始碼須放在大小寫敏感的檔案系統。
- Guest 用 4 KiB page，Apple host 用 16 KiB。
- 必須在 `-Wall -Wextra -Werror` 下零警告。
- `dependencies/prepare.sh` 是唯一允許連網的依賴流程；函式庫只能來自 verified private static prefix；禁止 Homebrew、ambient `CMAKE_PREFIX_PATH`、不受限的 pkg-config。
- Android guest 有自己的 4 KiB kernel 與 rootfs release；accepted release 由 `android/lineage-24/metadata/accepted-release.env` 選定；kernel bundle 由 `kernel/*/artifacts/accepted-*.env` 選定。
- 改子系統前先讀 `docs/README.md`、`docs/architecture.md`、`docs/testing.md` 與最近的子系統 README。
- 依賴方向：app → emulator/device → runtime → cpu/memory → platform。
- 測試透過 `cmake/UmlTesting.cmake` 註冊，不得用 raw `add_test`；任何 guest SIGILL 都是 correctness blocker，不得略過；每個長時間等待都要有硬性 timeout。
- Release：用 `scripts/check-embedded-artifacts.py` 確認內嵌產物與 commit 相符；從乾淨 tree 一次完成 framework 打包與 system image staging；build number 必須遞增。
- 隱私：任何檔案或 log 都不得記錄帳號名稱、家目錄路徑、機器名稱、簽章 ID、Team ID、私有 IP、**session 連結**，一律用佔位符。**repo 是公開的，這條零例外。**
- `CLAUDE.md` 只能有一行 `@AGENTS.md`；commit 只用已設定的 git identity；不得 amend、rebase、force-push。
- AGENTS.md 原文禁止在 outer repository push。這條是針對上游 Kernarium 寫的；本專案的推送規則見 §3.2，並在 Phase 0 寫進 fork 的 AGENTS.md（見 §9 Phase 0 第 5 步）。

### 1.2 上游二：AEmulator Plus（參考實作）

- 主要參考：https://github.com/somerandomusernam2/AEmulator-Plus
- 上游鏈：uxazu/AEmulator → drel4/AEmulator-Sunset → somerandomusernam2/AEmulator-Plus
- 【事實】Android app，直接用使用者手上的韌體檔開機真正的 Android system image。目前 README 寫支援 Android 1.0–17；**較舊版本的 README 寫的是 2.3–7.x**。實際支援範圍以原始碼為準，必須自己確認。（來源：GitHub README 不同時期版本）
- 【事實】架構：每個 guest 行程跑在 patched user-mode QEMU 上；用 binder daemon 取代 kernel 驅動；GL bridge 把 OpenGL ES 呼叫轉給手機 GPU；音訊經 guest audio HAL 與 audio policy wrapper 走 Android 音訊堆疊；用 LD_PRELOAD shim 與小型 guest library 適配 vendor 程式碼；importer 讀 boot image 的 init 腳本，產生系統服務的啟動計畫。（來源：README）
- 【事實】支援的韌體格式：CWM/TWRP recovery ZIP、Samsung Odin `.tar.md5`、Google factory `.tgz`、`system.img`、OTA `system.new.dat.br`。README 未列 `super.img`、`payload.bin`。（來源：README）
- 【事實】授權 GPL-3.0；但 README 也說明 GPL 標示不代表每個 bundled prebuilt 都有完整對應原始碼，繼承來的引擎 prebuilt 尚未驗證來源與建置出處。（來源：README）
- 【推測】repo 裡 `rom/cm11`、`qemu-x86`、`native/` 的實際內容與用途未確認。
- 【注意】寫這份 prompt 時沒能讀到 AEmulator Plus 最新版 README 的完整內容，上面的架構描述來自較舊的版本。Phase 0 必須以實際原始碼為準重新確認。

### 1.3 為什麼是「移植」而不是「在 Andarium 裡裝 AEmulator Plus APK」

套娃方案＝Kernarium 直譯器上再疊一層 QEMU，兩層指令翻譯。本專案的核心判斷：

- AEmulator Plus 的 user-mode QEMU 層在 iOS 上是多餘的，因為 Kernarium 的直譯器已經能跑 arm64/arm32/x86_64 使用者空間。
- 【推測】Andarium 能開到 Android 17，代表 Kernarium 的 UML 核心已有可用的 binder（binderfs 或等價物）。你要驗證這點，並確認它對**舊版 32 位元 Android 的舊 binder 協定**是否也適用。
- 真正要移植的是 AEmulator Plus 的「韌體 → 可開機 guest」能力：importer、啟動計畫產生器、vendor shim、audio HAL wrapper，以及 GL bridge 的設計概念。
- 被替換的是 Andarium 寫死的單一 LineageOS 映像：改成「使用者匯入的韌體 + Kernarium 相容層」。

---

## 2. 環境（不要假設，第一步就驗證）

### 2.1 雲端 session 的已知條件
- 【事實】每個 session 是全新的 Ubuntu 24.04 **x86_64** VM，預裝 GCC、Clang、cmake、ninja、Python、Java 21、Docker、git、`gh` 等。（來源：https://code.claude.com/docs/en/cloud-environments.md ）
- 【事實】資源上限約 4 vCPU、16 GB RAM、30 GB 磁碟，可能調整；需要大量記憶體的建置可能被中止。（來源：同上）
- 【事實】前景指令預設等 2 分鐘，最多可要求 10 分鐘；超時的指令可移到背景。環境變數 `BASH_DEFAULT_TIMEOUT_MS`、`BASH_MAX_TIMEOUT_MS` 可以調高上限。（來源：同上）
- 【事實】session 閒置幾分鐘後 VM 會暫停並保留檔案，但暫停的 VM 之後可能被回收。（來源：同上）→ **所有值得保留的東西都要 commit 並 push，不要只放在 VM 裡。**
- 【事實】網路預設是 **Limited**：只能連預設 allowlist（套件 registry、GitHub、雲端 SDK 等）加上使用者自己列的網域；GitHub 走獨立的 proxy，不受 allowlist 限制。（來源：同上）
- 【推測】`dl.google.com`、`android.googlesource.com` 不在預設 allowlist 中，所以 Android NDK／SDK、AOSP 原始碼可能抓不到。需要的網域在 Phase 0 列出來，請使用者加到環境的 Allowed domains；或者把需要這些網域的工作改在 GitHub Actions 的 Linux runner 上做。
- 【事實】GitHub proxy 的限制（來源：同上）：
  - 拒絕刪除 branch，也拒絕 push branch 以外的東西（例如 tag）。
  - API 只服務**掛進這個 session 的 repo**；對沒掛進來的 repo 發 API 或抓 source archive 會得到 403，公開 repo 也一樣。
  - GraphQL 全部被擋，所以 `gh pr`、`gh issue` 這類子命令不能用；改用 `gh api repos/{owner}/{repo}/...` 的 REST 呼叫。`gh workflow list` 這類走 REST 的子命令可用。
  - `GH_TOKEN` 在 VM 裡讀到的是佔位字串 `proxy-injected`，proxy 會在送出時換成真正的憑證。**不要嘗試取得、印出或保存真正的 token。**
- 【事實】雲端 session 會指示 Claude 在 commit 加上 `Claude-Session: <url>` trailer；可以在 session 讀取的設定檔把 `attribution.sessionUrl` 設成 `false` 關掉。（來源：同上）→ 這個 trailer 違反 Kernarium 的隱私規則（不得記錄 session 連結），**必須關掉**，見 §9 Phase 0 第 4 步。

Phase 0 第一件事，跑以下唯讀指令，結果記錄到 `docs/firmarium/notes/00-environment.md`（去除隱私資訊）：

```
uname -a
cat /etc/os-release
nproc
free -h
df -h
check-tools
git remote -v
git log --oneline -5
echo "$GH_TOKEN" | head -c 20    # 只確認是不是 proxy-injected，不要印更多
gh api repos/{owner}/{repo} --jq '.visibility, .default_branch, .fork, .parent.full_name'
gh api repos/{owner}/{repo}/actions/permissions
```

### 2.2 GitHub（使用者已決定的部分）
- 【使用者提供】使用者有 **GitHub Pro**。
- 【使用者提供】repo 是使用者從 `imxieyi/Kernarium` **fork** 出來的公開 repo（名稱可能已改成 `firmarium`；以 `git remote -v` 為準）。
- 【事實】公開 repo 使用標準 GitHub-hosted runner 免費；私有 repo 在 Pro 方案每月 3,000 分鐘、1 GB storage，macOS 以 10 倍速率消耗分鐘數。（來源：https://docs.github.com/en/billing/managing-billing-for-github-actions/about-billing-for-github-actions ）→ IPA 約 1.3 GB，私有 repo 放不下 artifact，所以本專案用公開 repo。
- 使用者另外 fork 了 `somerandomusernam2/AEmulator-Plus` 當唯讀參考，並掛進 session。【推測】若沒掛進來，`git clone` 可能會被 proxy 擋；遇到 403 就請使用者把它掛進 session。
- 你**不得**修改 repo 設定、可見度、secrets、branch protection、Actions 權限。需要時寫清楚步驟請使用者做。
- 【推測】fork 的 Actions 預設可能是停用的。Phase 0 用 `gh api .../actions/permissions` 確認；停用就請使用者到 repo 的 Actions 分頁啟用。

### 2.3 目標裝置與側載
- 【使用者提供】iPhone 12 Pro Max（A14）、iOS 27.2.1、**免費 Apple ID**、側載工具 **iLoader**。
- 【推測】iPhone 12 Pro Max 有 6 GB RAM，報告裡標註為待確認；guest 記憶體預設值要依此保守設定。
- 【事實】iLoader 可在 Windows、macOS、Linux 上執行，能匯入任意 IPA，也能為 StikDebug 等 app 管理 pairing file、查看與撤銷 App ID。（來源：https://github.com/nab138/iloader ）
- 【推測】iLoader 的文件沒說它會不會保留 Increased Memory Limit 與 Extended Virtual Addressing。Gate 0 必須讓使用者回報 app 內顯示的可用記憶體，以此判斷 entitlement 是否生效。沒生效的話，在 `docs/firmarium/sideload.md` 寫出替代做法（例如能替已安裝 app 的 App ID 補上 entitlement 的工具），並標明來源可信度。
- 【推測】免費 Apple ID 有同時啟用 App 數量與每週可註冊 App ID 數量的上限，請查證確切數字。為了不浪費 App ID 名額、也為了保留 guest 資料，**bundle identifier 一旦定下就不要再改**。
- 【推測】StikDebug 對 iOS 26 以上的支援仍在變動，iOS 27.2.1 上能否開 JIT 未知。專案必須以**直譯器模式可用**為基準，JIT 只是加分。

### 2.4 測試韌體從哪來
真實韌體不能進 git，也不能出現在 CI。可用的方式（Phase 0 和使用者確認用哪個）：
1. 使用者提供官方下載網址，使用者把該網域加到環境的 Allowed domains，你下載到 repo 外的暫存目錄（例如 `~/firmware/`，不在 repo 內）。
2. 使用者把韌體放在**另一個私有 repo** 的 Release asset（GitHub 單一 asset 有大小上限，請查證），並把那個 repo 掛進 session，你用 `gh api` 下載到暫存目錄。
3. 實機測試時，使用者直接從自己的電腦把韌體傳到 iPhone 的 Files，不經過你。

VM 只有約 30 GB 磁碟。處理大型韌體前先檢查空間，處理完立刻刪除。

---

## 3. 硬性規則

### 3.1 一般
1. **事實與推測分開**：所有筆記、報告、程式註解中的技術判斷，都要標【事實】（附來源：檔案路徑與行號、URL、指令輸出、CI run ID）或【推測】。推測不得直接當成已知寫進程式；先驗證。
2. **授權**：含 AEmulator Plus 衍生程式碼的部分以 GPL-3.0 發布（GPL-2.0-or-later 可併入 GPL-3.0）。保留所有既有 SPDX header；新檔案一律加 SPDX；在 repo 根目錄維護 `NOTICE.md`，列出來源、授權、你重寫的部分。
3. **小步提交、經常推送**：每完成一個可驗證的小步驟就 commit 並 push。commit message 用英文，簡短說明做了什麼。VM 隨時可能被回收，沒推送的工作視同不存在。
4. **進度寫進 repo**：每個步驟結束都更新 `docs/firmarium/notes/progress.md` 並推送，讓下一個 session 能接手。新 session 開始時，先讀 `progress.md` 再動手。

### 3.2 Git 與 GitHub
1. 工作 branch 是 `firmarium/main`。Phase 0 建立後，請使用者在 GitHub 把它設成 default branch（`workflow_dispatch` 需要 workflow 檔在 default branch 上）。上游原本的 `main` 保持不動，方便日後同步。
2. 只能一般 push 到使用者的 fork。不得 amend、rebase、force-push、改寫歷史。
3. 同步上游：只用 merge（例如 `gh api -X POST repos/{owner}/{repo}/merge-upstream` 更新 fork 的 `main`，再 merge 進 `firmarium/main`），不得 rebase。
4. 不得對任何上游開 PR、issue，或留言。
5. 不得建立 GitHub Release、tag、GitHub Pages。
6. 不得新增、讀取或要求任何 secrets。本專案的 CI **不需要任何 secret**。
7. 每次 push 前，用 `git log -1 --format=%B` 檢查 commit message 沒有 `Claude-Session:` trailer 或任何 URL 形式的 session 連結；有的話停下回報，不要 push。

### 3.3 絕對不做
- 不修改 `CLAUDE.md`（只能是一行 `@AGENTS.md`）。
- 不直接編輯 generated output。
- 不把 AEmulator Plus 的任何 prebuilt 二進位（`.so`、`.a`、執行檔、映像）複製進本專案。只能參考有授權標示的原始碼；來源不明的部分自行重寫，並在 `NOTICE.md` 註明。
- 不把任何第三方韌體或其衍生的分區映像放進 git、CI artifact 或 IPA。
- 不為了讓測試通過而刪測試、放寬 `-Werror`、或直接關 SELinux 了事。
- 不在 CI 使用 larger runner（公開 repo 也要收費）。

### 3.4 必須先問使用者的動作
寫清楚要做什麼、為什麼、怎麼做，然後停下等回覆：
- 需要使用者改 GitHub 設定（default branch、Actions 啟用）或雲端環境設定（Allowed domains、環境變數、setup script）。
- 需要使用者 Apple ID 的步驟（這些你一律不碰）。
- 需要使用者在 iPhone 上操作的測試（每次都給出完整步驟清單與要回傳的資料）。

### 3.5 Timeout
所有長時間指令都要有硬性 timeout。超過 10 分鐘的建置不要在 VM 前景硬跑：放背景並定期檢查，或改丟 GitHub Actions。CI 每個 job 都要設 `timeout-minutes`。guest 開機測試預設上限 15 分鐘，超時就收集 log 並停止。

---

## 4. Repo 結構（本專案新增的部分）

```
<fork 根目錄>/                     ← Kernarium 原有內容保持原樣
├── Firmarium-PROMPT.md            ← 本文件（使用者放的）
├── NOTICE.md                      ← 來源與授權
├── .claude/settings.json          ← 關掉 session 連結 trailer（§9 Phase 0 第 4 步）
├── .github/workflows/             ← §6 的 workflow
├── docs/firmarium/
│   ├── architecture.md            ← Firmarium 的架構與 Guest Bundle 格式
│   ├── sideload.md                ← 給使用者的側載與實機測試說明
│   └── notes/
│       ├── 00-environment.md
│       ├── 01-feasibility.md      ← 可行性報告（事實／推測分開）
│       ├── decisions.md           ← 每個設計決策：選項、選擇、理由、日期
│       ├── progress.md            ← 進度日誌，跨 session 接手用
│       ├── ci-budget.md           ← CI 時間、磁碟、artifact 大小紀錄
│       └── path-t-log.md          ← Path T 每個 crash 的原因與解法
├── firmarium/                     ← Firmarium 自己的程式碼（importer、相容層、app 修改等，實際位置依 repo 慣例在 Phase 0 決定）
└── .upstream/                     ← 參考用 clone（AEmulator Plus 等），加進 .gitignore，每個 session 需要時重新 clone
```

`docs/firmarium/notes/` 會公開，寫進去的內容一律遵守隱私規則。

---

## 5. 開發迴圈

| 工作 | 在哪裡做 | 說明 |
|---|---|---|
| Importer 開發與單元測試 | 雲端 VM（x86_64 Linux） | importer 要寫成可在 Linux 獨立建置的 CMake target，不依賴 Apple SDK；同一份程式碼再被 Apple 建置引用 |
| 真實韌體解析測試 | 雲端 VM | 韌體來源見 §2.4；結果只記錄 metadata，不保存映像 |
| guest 端 userspace（shim、HAL stub、overlay） | 雲端 VM 或 GitHub Actions Linux runner | 需要 NDK／AOSP 工具鏈；網域被擋就改在 Actions 上建。VM 是 x86_64，跑 arm64 測試要用 qemu-user |
| kernel bundle（若需要改 kernel） | GitHub Actions Linux runner 或雲端 VM | AGENTS.md 禁止 Apple 建置跑 Kbuild，kernel 在 Linux 上建 |
| Apple 平台建置、Kernarium 測試 | GitHub Actions macOS runner | 見 §6 |
| 實機測試 | 使用者的 iPhone | 使用者下載 artifact、用 iLoader 側載、照你的步驟操作、回傳診斷包 |

### 5.1 診斷能力必須先做
沒有人能接 Xcode console，所以 Phase 1 就要加進 app：
- **診斷包匯出**：一鍵把 host 端 log、guest kernel log、logcat、tombstone、匯入紀錄、裝置與記憶體資訊打包成 zip，存到 Files app。匯出前去除隱私資訊。使用者會把 zip 交給你（例如上傳到新的 session，或放進他掛給你的私有 repo）。
- 【推測，評估後決定】**區網 adb 轉發**：讓 guest 的 adbd 透過 app 在 iPhone 區網上開 TCP port，使用者的電腦在同一個 Wi-Fi 下可以 `adb connect`。需要 iOS Local Network 權限；app 進背景時 guest 會暫停、連線會斷。預設關閉，使用者手動開啟，UI 明確提示風險。這只對使用者自己的電腦有用，你連不到。

---

## 6. CI 設計（GitHub Actions）

### 6.1 已知條件
- 【事實】標準 arm64 macOS runner：3 核 M1、7 GB RAM、14 GB SSD；label 有 `macos-latest`、`macos-15`、`macos-26`、`xcode-27`。（來源：https://docs.github.com/actions/reference/github-hosted-runners-reference ）
- 【事實】Xcode 27 runner image 已正式提供，跑在 macOS 27 上。（來源：https://github.blog/changelog/2026-10-15-xcode-27-runner-image-generally-available ）
- 【推測】14 GB SSD 對 Kernarium 建置加上 LineageOS 映像可能很緊。第一個 CI job 就要記錄 `df -h`，必要時清掉不需要的 simulator runtime 等內容，實際用量寫進 `ci-budget.md`。
- 【推測】標準 runner 可能沒有 GPU 硬體加速（larger runner 的規格才標示 GPU 加速）。`check-gpu` 與 guest 圖形相關測試能否在標準 runner 上跑，要實測。

### 6.2 你怎麼操作 CI
- 觸發：`gh workflow run <file> --ref firmarium/main`，或 `gh api -X POST repos/{owner}/{repo}/actions/workflows/<file>/dispatches`。
- 查狀態與 log：`gh run list`、`gh run view <id> --log-failed`；若某個子命令因 GraphQL 被擋，改用 `gh api repos/{owner}/{repo}/actions/runs/...` 的 REST 端點。
- 下載 artifact：`gh run download` 或 REST 的 artifacts 端點。IPA 很大，下載前確認 VM 磁碟空間；通常你不需要下載 IPA，只要驗證 CI 裡的檢查結果。
- 失敗時先讀 log 再改，不要盲目重跑。

### 6.3 Workflow 規劃
放在 `.github/workflows/`：

1. `linux-ci.yml`：`ubuntu-latest`；importer 單元測試、格式檢查、授權與 SPDX 檢查、隱私掃描（禁止出現家目錄路徑、Team ID 格式字串、`claude.ai/code` 連結等）。push 到 `firmarium/**` 時觸發。
2. `apple-ci.yml`：macOS runner；建置 arm64 macOS product，跑 `check-unit`、`check-integration`。用 `paths` 過濾，只有相關目錄變動才觸發。
3. `ipa.yml`：`workflow_dispatch`；iOS device 建置 → 依上游側載 IPA 做法打包 → 驗證 entitlements → 上傳 artifact。artifact 保留 7 天。
4. （Phase 2 評估）`guest-boot.yml`：在 macOS runner 上用 macOS product 開 guest，到 `sys.boot_completed=1` 或 timeout，上傳 log。標準 runner 跑不起來就記錄原因並放棄。
5. （需要時）`linux-build.yml`：在 `ubuntu-latest` 上建 NDK／AOSP 相關產物或 kernel bundle，給雲端 VM 抓不到的網域用。

共同規則：
- runner label 依 repo 要求的 Xcode 版本選擇（`macos-26` 或 `xcode-27`），理由寫進 `decisions.md`。
- 每個 job 設 `timeout-minutes`；用 `concurrency` 搭配 `cancel-in-progress: true`。
- 只用 GitHub 官方 action，或以完整 commit SHA 固定版本的 action。
- `dependencies/prepare.sh` 的下載結果用 `actions/cache` 快取，key 綁定 lock 檔或 accepted-*.env 的 hash。
- workflow 權限設最小（`permissions: contents: read`，需要時才加）。

---

## 7. IPA 與 entitlements

- 【推測】完全不簽章的 IPA 不會帶 entitlements，側載工具就無從得知要申請 Increased Memory Limit 與 Extended Virtual Addressing。上游 Kernarium 的 GitHub Releases 有提供可側載的 IPA，**請找出上游產生側載 IPA 的確切方式並照做**（例如 ad-hoc 簽章並內嵌 entitlements plist）。
- `ipa.yml` 打包後必須驗證：
  - `codesign -d --entitlements :- <App>` 的輸出包含上游側載版需要的 entitlements（至少 Increased Memory Limit、Extended Virtual Addressing；若上游為 JIT 另有需要的 entitlement，也要確認）。
  - `scripts/check-embedded-artifacts.py` 通過（若該腳本只適用 AppStore configuration，記錄你改用的等價檢查）。
  - IPA 大小記錄到 `ci-budget.md`。
- bundle identifier、app 名稱、圖示：不得沿用 Andarium 的。bundle identifier 在 Phase 0 和使用者確認後固定，之後不改（§2.3）。
- build number 每次遞增；版本號用 `vX.Y.Z`，artifact 名稱 `firmarium-vX.Y.Z-buildN-ipa`。

---

## 8. 給使用者的實機測試說明（寫進 `docs/firmarium/sideload.md`）

每次請使用者測試，都要給出：
1. 要下載哪個 workflow run 的哪個 artifact（run ID、artifact 名稱）。
2. 用 iLoader 安裝的步驟（同一個 Apple ID、同一個 bundle ID 覆蓋安裝，保留資料）。
3. 開 app 後要操作的步驟。
4. 要回傳的東西：截圖哪幾個畫面、匯出哪個診斷包、記下哪些數字。
5. 7 天到期前要重新安裝或重新整理的提醒。

---

## 9. 里程碑與關卡

每個 Gate 都要停下，產出 §12 的報告，**等使用者回覆才繼續**。

### Phase 0：盤點、設定、CI 打通

1. 驗證環境（§2），寫 `00-environment.md`。
2. 確認 fork 狀態（parent 是否為 `imxieyi/Kernarium`、可見度、Actions 是否啟用）。
3. 建立 `firmarium/main` branch。
4. 建立或合併 `.claude/settings.json`，把 `attribution.sessionUrl` 設成 `false`。先在 Claude Code 文件確認確切的 key 與格式。做一個測試 commit，確認沒有 `Claude-Session:` trailer 才繼續。
5. 在 `AGENTS.md` 最上方加一段 `## Firmarium fork overrides`，只寫：本 fork 允許一般 push 到使用者的 fork、仍禁止改寫歷史與對上游 push、CI 位置、雲端 session 的進度檔位置。其餘內容不動。`CLAUDE.md` 維持一行 `@AGENTS.md`。
6. clone AEmulator Plus 到 `.upstream/`，記錄 commit hash。
7. 讀 Kernarium：`AGENTS.md`、`docs/README.md`、`docs/architecture.md`、`docs/testing.md`、Android guest 相關子系統的 README、Andarium app target、entitlements 檔、上游產生側載 IPA 的流程、`android/lineage-24/` 的 metadata、kernel config 中 binder／binderfs／ashmem 等選項、`dependencies/prepare.sh` 會連哪些網域、上游現有的 CI 設定（若有）。
8. 讀 AEmulator Plus：README、`docs/`，以及 importer、binder daemon、GL bridge、audio wrapper、LD_PRELOAD shim、啟動計畫產生器的原始碼。記錄每個模組的位置、語言、行數；列出哪些有原始碼、哪些只有 prebuilt；確認實際支援的 Android 版本範圍。
9. 回答以下問題，寫進 `01-feasibility.md`，每題都標事實或推測：
   - Andarium 的 LineageOS 映像是怎麼產生的？能不能沿用同一套流程，只取 vendor，或替換 system？
   - Kernarium 是否支援一個 app 內有多個 guest，或多個磁碟映像？
   - guest 端現有的 kernel 介面清單，對照 Path T、Path L 各自的需求，缺什麼？
   - AEmulator Plus 的哪些模組可以移植、哪些在 Kernarium 上不需要（例如 QEMU 層）、哪些因為來源不明必須重寫？
   - Path T 支援的 Android 版本下限，初步判斷是多少？
   - 圖形方案的初步建議。
   - 上游側載 IPA 的打包方式與 entitlements 清單。
   - 一次完整 IPA 建置在標準 macOS runner 上預估多久、用多少磁碟。
   - 雲端 VM 需要額外開放哪些網域（列清單給使用者）。
   - 有沒有讓整個專案不可行的阻斷點？有的話放在報告最前面。
10. 寫 `ipa.yml`，在**未修改的 Andarium 原始碼**上（只改 bundle identifier 與 app 名稱）跑一次，產出 IPA artifact。寫 `sideload.md` 第一版。

**Gate 0**：使用者用 iLoader 把 IPA 裝到 iPhone 12 Pro Max，回報：能否開到 Android 桌面、app 裡顯示的可用記憶體、開機大約花多久。這一步確認「雲端寫程式 → GitHub Actions 建置 → IPA → iLoader 側載 → 實機執行」整條管線是通的，也確認 iLoader 有沒有保留記憶體 entitlement。**管線不通就不進 Phase 1。**

### Phase 1：Importer + 診斷能力

1. 新增 importer 模組（C++20），同時是：(a) 可在 Linux 獨立建置的 CLI `firmarium-import`；(b) 被 Apple 建置引用的 library。遵守 repo 的 CMake、警告、依賴規則。
2. 依序支援：`system.img`（raw/sparse、ext4/erofs）→ `super.img` → `payload.bin`（只支援完整包，增量包明確報錯）→ OTA `system.new.dat.br` → recovery ZIP → Odin `.tar.md5` → factory `.tgz`。
3. 輸出 Guest Bundle。格式由你定義，寫進 `docs/firmarium/architecture.md`。至少包含：分區映像、`build.prop` 摘要（Android 版本、SDK、ABI、是否 Treble）、建議路徑（T 或 L）、從 init rc 解析出的啟動計畫。
4. 單元測試：用你自己產生的小型合成映像（不是真韌體）測每種格式的解析與錯誤處理，包括截斷檔、錯誤 magic、空間不足。測試在 `linux-ci.yml` 跑。
5. 解壓所需的函式庫（brotli、lz4、xz、zlib、erofs 相關等）在 Apple 建置中必須走 `dependencies/prepare.sh` 的 verified static prefix 機制；Linux 獨立建置的依賴方式寫進 `decisions.md`。
6. 實作 §5.1 的診斷包匯出；評估區網 adb 轉發並記錄結論。

**Gate 1**：依 §2.4 取得 1–2 個真實韌體，在 VM 跑 CLI，回報解析結果。

### Phase 2：Path T 開機

1. 先評估 `guest-boot.yml`（§6.3 第 4 項）能不能在標準 runner 上開 guest。能的話，用它迭代；不能的話，每輪改動要在 CI 測試把握度做足，再請使用者實機測，減少來回次數。
2. 匯入直接在 iPhone 上做（同一份 importer 程式碼）：使用者從自己電腦把韌體傳到 iPhone Files，再在 app 裡匯入。備案：使用者在自己的 Linux 電腦跑 `firmarium-import`，把 Guest Bundle 傳到 iPhone。
3. 第一個目標：Android 17 arm64 GSI 或 AOSP 系 system，跑在 Andarium vendor 上開到桌面。
4. 第二個目標：使用者指定的一個 Android 17 廠商 ROM。每個 crash 的原因與解法記錄到 `path-t-log.md`。
5. 驗收項目，每項都要記錄通過或失敗：`sys.boot_completed=1`、安裝 APK、觸控、畫面輸出、音訊、網路、重開機後資料保留、覆蓋安裝新版 IPA 後資料保留。

**Gate 2**：回報哪些韌體能開、哪些不能、原因是什麼。

### Phase 3：App 整合

1. 改 Andarium app 的 UI：韌體庫、從 Files app 匯入的流程、進度顯示、每個韌體獨立的 VM 與快照、錯誤訊息、診斷包匯出入口。介面文字要有繁體中文（台灣用語）與英文，預設跟隨系統語言。
2. iOS 上的匯入：串流解壓，不要一次把整個映像讀進記憶體；匯入前先檢查剩餘空間，並考慮上游在 1 GiB 以下會暫停 guest 的行為。
3. 依 Gate 0 使用者回報的實際可用記憶體設定 guest 預設記憶體；設太高時在 UI 顯示警告。
4. 更新 `sideload.md`：iLoader 與免費 Apple ID 下 entitlement 能否保留、7 天重新安裝、資料保留、如何嘗試開 JIT。每一條都要標事實（附來源）或推測。

**Gate 3**：使用者側載並實機測試。

### Phase 4：Path L
依 Phase 0 的可行性結論與 Gate 3 的回饋才開始。範圍與順序在 Gate 3 之後跟使用者確認。

---

## 10. 目標架構（初稿，Phase 0 後由你修正並寫進 decisions.md）

```
iOS App（Firmarium，沿用 Andarium app 的 UI 骨架）
 ├─ 韌體庫 UI：從 Files app 匯入、列表、每個韌體一個 VM、CPU／記憶體設定、快照、診斷匯出
 ├─ Importer（C++20；同一份程式碼編成 Linux CLI 與 iOS library）
 │    韌體檔 → 偵測格式 → 串流解包 → 產生 Guest Bundle
 │    Guest Bundle = 分區映像（或 rootfs 樹）+ 版本與 ABI 資訊 + 啟動計畫 + 相容層路徑
 ├─ Kernarium runtime（UML kernel + 直譯器／JIT + KosmicKrisp/Zink）
 └─ 相容層（guest 端）
      ├─ Path T（Treble，Android 8+）：匯入的 system / system_ext / product + Andarium 的 vendor 與 HAL
      └─ Path L（Legacy，Android ≤ 7 或 non-Treble）：韌體自己的整套 userspace + AEmulator 式 shim
```

### Path T（優先做）
- 想法：把匯入韌體的 system 類分區當成 GSI，跑在 Andarium 的 vendor 上。等同使用者熟悉的 GSI 移植流程，只是「裝置」換成 Kernarium。
- 【推測】Treble 只保證新 system 跑在舊 vendor 上。Andarium 的 vendor 是 Android 17，所以 Path T 初期只對 Android 17 的 system 有把握。比 17 舊的 system 要評估 VNDK、VINTF manifest、HIDL/AIDL 版本相容性，不行就改走 Path L。
- 廠商 ROM（HyperOS、ColorOS、One UI 等）的 system 常依賴廠商 vendor 功能，預期會在 framework 層 crash。處理方式：先求開到桌面，記錄缺少的 vendor 介面，用 stub HAL、overlay 或 prop 補。
- 需要新增 AEmulator Plus 沒有的格式：`super.img`（lpunpack 邏輯）、`payload.bin`、sparse image、erofs 與 ext4。

### Path L（第二階段）
- 想法：照 AEmulator Plus 的方式跑韌體自己的 userspace，用 shim 取代硬體相關部分；但底層換成 Kernarium，而不是 user-mode QEMU。
- 必須評估並寫進 `01-feasibility.md`：
  - 【推測】舊版 32 位元 Android 使用的舊 binder ABI，在 6.18 kernel 上可能不被支援，所以 AEmulator 的 userspace binder daemon 可能仍然需要。請確認。
  - 舊版 Android 需要的 kernel 介面（ashmem、logger `/dev/log/*`、wakelock、pmem/ion 等）在 Kernarium kernel 有沒有。沒有的話，選 (a) userspace shim（LD_PRELOAD／攔截），或 (b) 在 Linux 上改 kernel 並產生新的 kernel bundle。
  - 靜態連結的 `init` 無法用 LD_PRELOAD，要怎麼處理。
  - 圖形：舊韌體的 EGL loader 會去找 vendor 的 GLES 驅動。至少評估兩個選項：(1) guest 端把 GLES 呼叫轉送到 Kernarium 現有的 Mesa 路徑（Zink → KosmicKrisp → Metal）；(2) host 端用 ANGLE 的 Metal backend 承接轉送的 GLES。【推測】兩者都可能可行，成本未知。選擇與理由寫進 `decisions.md`。
- 第一個 Path L 測試目標：一個 Android 4.4 左右的 AOSP 系韌體（依 §2.4 取得）。AEmulator repo 裡的 `rom/cm11` 若來源與授權不明，只能讀它的設定與腳本當參考，不得內嵌。

---

## 11. 效能、穩定性與卡關處理

- 先以直譯器模式量測基準（開機時間、桌面操作流暢度粗估），JIT 能開的話再測。兩組數字都要記錄。
- 任何 guest SIGILL 都是 blocker，不得略過。
- 同一個問題用 3 種不同方法都失敗，就停下，寫清楚：症狀、log 摘要、試過哪些方法、你的推測、需要使用者提供什麼。
- 真的必須暫時用 SELinux permissive 或其他權宜做法時，寫進 `decisions.md` 並標為「待修」。
- 請使用者做實機測試時，一次給一份完整清單（§8），把來回次數降到最低。

---

## 12. 報告格式（每個 Gate、每個 session 結束時）

1. 這一階段完成了什麼（一段話）
2. 變更的檔案清單，以及推送的 commit 範圍
3. 跑過的檢查與結果（VM／CI run ID）；沒跑的檢查與原因
4. CI 用量（本階段 macOS 執行時間、artifact 大小）
5. 新發現（事實／推測分開）
6. 需要使用者做的事或決定的事（編號列出）
7. 剩餘的外部前置條件

報告用繁體中文（台灣用語）寫；程式碼、指令、識別字用英文。同一份報告也要寫進 `progress.md` 並推送。

---

## 13. 第一步

先讀 `docs/firmarium/notes/progress.md`（如果存在，代表這是接手的 session，從上次停下的地方繼續）。不存在就開始 Phase 0，先做 §2.1 的環境驗證。
