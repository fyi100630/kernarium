# 進度日誌（跨 session 接手用）

新 session：先讀這個檔案，再讀 `decisions.md`、`01-feasibility.md`。

## 目前狀態

- Phase：**0 完成；使用者要求先不做實機測試、把不需要 iPhone 的工作全部做完**（2026-12-18），所以 Phase 1 的 importer 與 Phase 2 的工具先做，Gate 0 實機延後。
- 工作 branch：`firmarium/main`。
- Gate 0 IPA：`ipa` run 50276255378，artifact `firmarium-v0.0.1-build4-ipa`（bundle ID `dev.firmarium.app`，名稱 Firmarium，2026-12-25 到期）。
- 下一步：不需實機的工作已做完（見「續五」）。接下來需要使用者：Gate 0 實機、Gate 1 的韌體來源、bundle ID 確認。
- 最新 IPA：`ipa` run 50453325773，`firmarium-v0.0.1-build16-ipa`（含 app 內匯入、Share diagnostics、GSI 的 carries 與以 build 命名的映像），2026-12-26 到期。使用者只有 1 個簽名名額，所以只裝這個，不裝 proof IPA。需要實機或使用者決定的事見 Gate 0 待辦。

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

## 2026-12-18 session 1（續）：不需實機的工作

完成：
1. `firmarium/importer`：C++20 library、`firmarium-import`、`firmarium-fs`、plain-C API（可取消）。格式：raw／sparse、ext4／ext2（extents 與 block map）、EROFS（LZ4／MicroLZMA／DEFLATE／zstd，compact／full index，big pcluster，ztailpacking）、super（LP metadata）、full A/B payload（拒收 incremental）、block OTA（transfer list + brotli）、ZIP（含 zip64）、tar／Odin `.tar.md5`、gzip／xz／bzip2／lz4／zstd、boot image v0–v4 與 vendor_boot 的 ramdisk。
2. 測試：20 個 unit case（記憶體內合成映像）、fixture test（mke2fs／mkfs.erofs 各壓縮模式 + 各容器端到端）、Path T fixture test。GCC 與 Clang 都 `-Werror` 乾淨。`linux-ci` 跑全部。
3. 真實資料驗證（不進 repo、不進 CI）：Andarium r39 的五個分區，全檔案讀取 0 錯誤；round-trip 重組的 system disk 與上游 SHA-256 相同。
4. `firmarium/tools/path-t-release.py`：bundle + Andarium release → unsigned-proof Path T release。
5. CI：`apple-ci.yml`（check-unit）、`guest-boot.yml`（macOS runner 開機評估）、共用的 `.github/actions/macos-setup`、`firmarium/ci/retry.sh`。

進行中：apple-ci 50287448314（check-unit）、guest-boot 50291794269、ipa 50291794285。
待推送：`apple-ci.yml` 的 retry 與 macOS importer job（等 check-unit 跑完再推，避免取消）。

## 2026-12-18 session 1（續二）：CI 開機與 Apple 建置

完成：
1. 【事實】`guest-boot` 的 Simulator lane 在標準 runner 上通過：上游 release 與 round-trip Path T proof 都開機到第一次開機結束（run 50309878813）。
2. 【事實】macOS launcher 在標準 runner 上不能開 guest（KosmicKrisp 需要 Metal 4，Zink 找不到裝置）；該 job 改為手動觸發。
3. `ios-importer` dependency product（zstd 1.5.7、xz 5.8.5）；importer 在 macOS（Apple clang＋Compression framework）建置測試通過，iOS device 交叉編譯通過（apple-ci 50302305889）。
4. `check-unit` 在 runner 上 667 個通過 650 個，兩次獨立 run 失敗的都是同樣 17 個（SME／Metal 4／硬體 codec／計時）；改成與 `firmarium/ci/check-unit-runner-baseline.txt` 比對。
5. CI 可靠性：依賴快取 `restore-keys` 與 `dependency-prefix.sh`（沿用仍能驗證的舊 prefix）、`retry.sh`、apple-ci 與 guest-boot 改成新 push 排隊不取消、Simulator 每個 prefix 建好就存。

## 2026-12-18 session 1（續三）：ext4 Path T

完成：
1. 【事實】`path-t-release.py` 遇到 ext4 分區時重建 init_boot：只在 fstab 的 EROFS 行後加一行 ext4、拿掉 boot signature 區段。
2. 【事實】`guest-boot` 的 `ext4-bundle` job 在 Linux 上做出 ext4 system 的 bundle；Simulator lane 第三次開機用它組成的 Path T proof，第一次開機測試通過（run 50325663409）。
3. check-unit baseline 改為歷次 runner 失敗的聯集（含間歇性項目）。
4. `ipa` workflow 加了第二個 IPA：Debug configuration、內建 round-trip proof、bundle ID 後綴 `.proof`（`docs/firmarium/sideload.md`）。

## 2026-12-18 session 1（續四）：app 內匯入

完成：
1. 【事實】`firmarium::assemblePathT`（C API `firmarium_assemble_path_t`、CLI `firmarium-path-t`）：C++ 版的 Path T 組裝，iPhone 上不需要 Python。在 r39 上：ext4 bundle 的輸出與 `path-t-release.py` 逐 byte 相同（只差 `directory_name`）；EROFS round trip 的 system disk SHA-256 等於上游的 `4d54991a…`，`ubd-disk.py verify --hash --policy` 通過。fixture 測試同時跑兩個實作並逐檔比對。
2. 【事實】runtime 沒有「Release 版拒收 proof」的檢查；只有建置時的 `check-embedded-artifacts.py` 擋 bundle 內的 proof。proof 只要求全新的 instance（`AndariumCore/Instance.swift`）。所以匯入的系統放在新 profile（`Library/Guests/<id>/`）的資料夾裡，Release 版也能開。

設計（進行中）：
- 匯入的 release 放在 profile 資料夾的 `firmarium-system/`；`AppEntry.makeModel` 在該 profile 有這個資料夾時用它，取代 bundle 內的 `andarium-system`。
- 匯入流程：建立新 profile → `firmarium_import` 到 profile 內的暫存 bundle → `firmarium_assemble_path_t`（base 是 app bundle 的 `andarium-system`）→ 刪掉暫存 bundle → 選為下次啟動。
- importer 的 iOS／Simulator 靜態函式庫由 CI 先建（`ios-importer` prefix），Andarium target 以 xcconfig 連結。

## 2026-12-18 session 1（續五）：app 內匯入通過 Simulator 開機

完成：
1. 【事實】歡迎畫面（還沒設定虛擬機器時）新增「Import Android firmware」（`Shared/FirmwareImport.swift`、`Live/FirmwareImporter.swift`）：「檔案」以 copy 模式交出檔案 → `firmarium_import` → `firmarium_assemble_path_t`（base 是 app 內的 `andarium-system`）→ 放到該虛擬機器 guest 資料夾的 `firmarium-system/`；下次啟動 `AppEntry.makeModel` 就用它。字串補齊六種語言，`localization.py check` 通過。
2. 【事實】importer 以 `Andarium/Config/Firmarium.xcconfig` 連結進 Andarium target；`firmarium/ci/build-importer-apple.sh` 從 verified 的 `ios-importer` prefix 建 Simulator／device 版函式庫。
3. 【事實】guest-boot run 50355900321（commit 5b49455）：Simulator 上三次第一次開機都通過。上游 release 331 秒；`FirmwareImportUITests` 在 app 裡匯入 1,078,907,504 bytes 的韌體 ZIP（上游自己的四個分區）、重開 app、設定並開到第一次開機結束，共 436 秒；ext4 Path T 491 秒。
4. 【事實】停止畫面新增「Share diagnostics」：一個 zip，內容是 `BugReportAttachments` 的 host 紀錄（含開機 console）、失敗畫面的報告、entitlement、匯入紀錄（`firmarium-import.log`、bundle 與 Path T 紀錄），透過分享選單存到「檔案」。【事實】Simulator 編譯通過；【推測】還沒有 UI 測試實際按過這個按鈕。
5. 【事實】apple-ci run 50347787203 的 `check-unit` 在聯集 baseline 下通過。
6. 【事實】`ipa` run 50355900343（第 3 次嘗試才拿到 runner）：device 版 Release archive 連結 `libfirmarium.a`（arm64）成功，上游的 `check-embedded-artifacts`、`check-release-archive` 都通過；artifact `firmarium-v0.0.1-build15-ipa`（1,273,844,550 B）與 proof IPA（1,277,838,291 B）。

注意：
- 【事實】`xcode-27` 的 job 常因為「The job was not acquired by Runner of type hosted even after multiple attempts」在排隊 15 分鐘後被取消（ipa 50351738983、50355900343 兩次）；同一時間大多只分到一台 macOS runner。push 時避免同時觸發多個 macOS workflow。

## 2026-12-19 session 1（續六）：Gate 1 候選與第一個真實 GSI

- 【使用者提供】只剩 1 個簽名名額：實機只裝正式版 IPA（build15 之後的都可以在 app 裡匯入）。
- 候選來自 AEmulator Plus 的 ROM 目錄（社群投稿，477 筆；Android 16 以上大約 60 筆）。只讀目錄的 metadata，tracked 檔案不記下載來源。
- 【事實】第一個真實韌體，在 VM 上解析（映像不進 git、不進 CI，用完刪除）：Android 17 AOSP GSI，aosp_arm64，CP2A.260605.012，SHA-256 `8e545e1e1e977c3b43b4e54a3af463f3e7d1c3177b120e772138334e15f48f75`（954,207,230 B）。ZIP 裡有 `system.img`（ext4，1,904,779,264 B）、`vbmeta.img`、`build.prop`。匯入 14 秒；SDK 37、Treble、arm64，建議路徑 T；init 有 83 個 service、174 個 trigger。
- 【事實】這個 GSI 的 `/system_ext`、`/product` 是 symlink，指向 `/system/system_ext`、`/system/product`，兩者都有完整內容；Andarium 自己的 system 剛好相反（`/system/system_ext` 是 symlink 指向 `/system_ext`）。原本的組法會把 LineageOS 的 system_ext／product 掛在 GSI 上，【推測】很可能 crash。改成：importer 在 system 分區記下 `carries`，兩個組裝器都把這些分區的 fstab 行拿掉，slot 改放空 EROFS。在這個 GSI 上 Python 與 C++ 的輸出逐 byte 相同，`ubd-disk.py verify --hash --policy` 通過，系統碟 2,025,422,848 B。
- 【推測】還沒開機驗證：真實 GSI 不能進 CI，要等實機。

## 2026-12-19 session 1（續七）：EvoX 與 DerpFest

- 【使用者提供】Gate 1 用 Evolution X，有 DerpFest 更好；bundle ID `dev.firmarium.app` 確認。
- 【事實】GitHub 在 2026-12-18 約 19:58Z 有一段 runner 連不上 github.com（linux-ci 34 的 checkout 失敗），之後 `5d56d5c` 的 push 沒有觸發任何 workflow。
- 【事實】importer 的 bug：GSI 通常只有一個以 build 命名的映像（例如 `…-GSI_treble_arm64-ab-…img.xz`），原本只靠檔名判斷分區，所以會回報找不到 system。改成：檔名認不出來、但檔案系統裡有 Android system（`/system/build.prop` 加 `/system/framework`，或舊式的 `/build.prop` 加 `/framework`）時，就當成 system。fixture 有以 build 命名的 xz GSI，以及不含 system 的 `cust.img` 被拒。
- 【事實】VM 解析（映像用完刪除，只記 metadata）：
  - Evolution X 12.4 GSI（arm64-ab，GApps，20261201），SHA-256 `97807d3ad821df5fd0c1ba3c67402d4e5de3fdcf4afb230f7b2ab2906d4df821`：xz 1,539,954,492 B → ext4 system 4,273,803,264 B；CP2A.260605.016，SDK 37，路徑 T，carries system_ext、product；系統碟 4,394,446,848 B，verify 通過，Python 與 C++ 逐 byte 相同。
  - DerpFest 17.0 GSI（arm64-ab，GApps，20261204），SHA-256 `1d7898a88d0ffed1fc8508eeef57399a429a011405ce92c8ddb14f6e67aefd3f`（與發布頁相同）：xz 1,850,960,188 B → ext4 system 4,588,216,320 B；CP2A.260605.016，SDK 37，路徑 T，carries system_ext、product；系統碟 4,708,859,904 B，verify 通過，兩個實作逐 byte 相同。
- 【事實】兩個 GSI 的 system 幾乎沒有全零區塊（EvoX < 1%），稀疏檔省不了空間。手機上匯入時的峰值大約是：「檔案」交出的副本（1.5–1.9 GB）＋ bundle 的 system（約 4.3 GB）＋ release（約 4.7 GB）≈ 11 GB，完成後剩下 release 加資料碟。
- 【推測】兩者都是 GApps 版本，在 6 GB RAM 的 iPhone 12 Pro Max 上可能偏吃記憶體；開機能否完成要等實機。
- 【事實】原因：這個 fork 的 Actions 曾被停用（使用者在 Actions 頁面看到 disabled 的提示，重新啟用後就恢復了）。停用期間的兩次 push（`5d56d5c`、`f040b84`）都沒有建立 run，也不會補跑；之後 `5449a9f` 的 push 正常觸發。帳號的 Budgets 頁面上五個 $0 budget 都顯示「Usage blocked」，但花費都是 $0，【推測】和這次停用無關。
- 【事實】`5449a9f`：「檔案」交出的副本在 importer 解開之後就刪除，GSI 匯入的空間峰值約少 1.5–1.9 GB。ipa run 50453325773 成功，產出 `firmarium-v0.0.1-build16-ipa`（1,273,846,933 B）。
- 【事實】guest-boot run 50453325798（`5449a9f`）：Simulator 上三次第一次開機都通過。上游 release 331 秒、app 內匯入 245 秒、ext4 Path T 442 秒。
