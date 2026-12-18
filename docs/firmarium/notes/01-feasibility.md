# 01 — 可行性報告（Phase 0）

日期：2026-12-18。標記規則：【事實】附來源；【推測】未驗證，不得直接寫進程式。
AEmulator Plus 參考版本：`be052f303f652853a4e3b2ecb1ff6c1fdc7e692e`（clone 在 `.upstream/AEmulator-Plus`）。
Kernarium 基準：上游 `main` `25a7873`。

## 0. 阻斷點（先講結論）

**目前沒有找到讓整個專案不可行的阻斷點。** 但有四個高風險項，任何一個都可能大幅縮小範圍：

1. **Andarium 的 instance／release 模型綁死單一已簽章 release。**
   【事實】Andarium 的 VM 以 system disk 的 SHA-256 與 release ID 決定沿用或重建 instance；未簽章的 proof image 只在開發版、而且只能開新的 instance（`Andarium/AndariumCore/Tests/AndariumCoreTests/InstanceTests.swift:596-641`），Release archive 拒收 proof image（`Andarium/README.md` Build 段）。
   → 使用者匯入的韌體必然是「未簽章」的 system disk，Phase 2/3 一定要改 AndariumCore 的 instance 決策與 release 驗證，讓每個匯入韌體有自己的 release 身分。這是可做的程式工作，不是阻斷，但牽動 Release archive 的 gate（`scripts/check-embedded-artifacts.py`）。
2. **iLoader 能否保留 Increased Memory Limit 未知。**
   【事實】Andarium 要求 Increased Memory Limit，Extended Virtual Addressing 為選用（`Andarium/README.md` Targets 段），guest 記憶體下限 1.5 GiB（`Limits.minimumMemoryMiB`，README Model and storage 段）。【推測】iLoader 若不保留，免費 Apple ID 下可用記憶體可能低於 1.5 GiB 而無法開機。Gate 0 要實測。
3. **Path T 只對 Android 17 system 有把握。**
   【事實】Andarium vendor 是 Android 17（LineageOS 24，`android/lineage-24/README.md`）。【推測】Treble 只保證「新 system + 舊 vendor」，比 17 舊的 system 跑在 17 vendor 上屬於反方向，VINTF、sepolicy plat/vendor 版本對應、HAL 版本都可能不合。
4. **Path L（舊版 32 位元 Android）在 6.18 kernel 上缺多個介面**，見 §3、§5。需要 kernel patch 或使用者空間替代，而且 AEmulator Plus 的舊版 binder daemon 沒有原始碼。

## 1. Andarium 的 LineageOS 映像怎麼產生？能否只取 vendor、替換 system？

- 【事實】LineageOS 24（AOSP `android-17.0.0_r1` + LineageOS fork），產品 `lineage_andarium`（Cuttlefish + `common_full_tablet_wifionly`），在 x86_64 Linux builder 上建，`build/prepare-sources.sh` 是唯一連網步驟（`android/lineage-24/README.md` 開頭與 Android product 段）。
- 【事實】發行物是一個**靜態 GPT system disk**，7 個分區：`init_boot`、`recovery`、`system`、`product`、`system_ext`、`vendor`、`odm`，**沒有 super／dynamic partitions**（`guest/partition-layout.json`，release `20261214-los24-r39`，本 session 用 `install-release.py` 驗證通過）。
- 【事實】guest 只有兩顆 block device：唯讀 system disk `ubd0r` 與可寫 data disk `ubd1`（`misc`、`metadata`、`userdata`），開機時只驗證 GPT metadata，不讀 payload（`darwin/device/block/README.md`）。
- 【事實】kernel command line 用 `androidboot.hardware=cutf_cvm`、`androidboot.hardware.egl=kernarium`、`androidboot.hardware.vulkan=virtio`、`gralloc=minigbm`、`hwcomposer=drm_hwcomposer`，SELinux enforcing（release 的 `boot/kernel-command-line.txt`）。
- 【推測】Path T 的機械部分很直接：保留 `init_boot`、`recovery`、`vendor`、`odm`，把 `system`、`system_ext`、`product` 換成匯入韌體的對應分區（GSI 只有 `system` 時，`system_ext`／`product` 可用空映像或沿用 Andarium 的），用與 `tools/ubd-disk.py` 相同規則產生新 GPT 與 layout。難點不在映像，而在 §0-1 的 instance 模型與 sepolicy／VINTF 相容性。
- 【推測】要從頭重建 LineageOS 映像需要 AOSP 等級 builder，GitHub 標準 runner 與雲端 VM 都不夠；本專案沿用上游 release 的預建映像（`firmarium/ci/upstream-prebuilts.tsv`，SHA-256 固定）。

## 2. Kernarium 是否支援一個 app 多個 guest／多個磁碟映像？

- 【事實】Andarium 1.3 有「profiles」：一台裝置多個 Android VM，各有自己的 app、帳號、檔案（`sideload/source.json` 1.3 release notes；`Andarium/README.md` Virtual machines 段），但**共用同一個內建 release**，一個 process 一個 guest。
- 【事實】Kernarium 開發者 app 可以載入 guest bundle（`Kernarium/scripts/make-guest-bundle.py`，`docs/testing.md` Apple builds 段）。
- 【事實】Android guest 固定兩顆磁碟，host 端拒絕額外的 `ubd*`／`initrd*` 參數（`darwin/device/block/README.md` Exactly two disks 段）。
- 結論：多個韌體＝多個 system disk，每個韌體一個 VM；需要把「VM → release」的對應從「全 app 一個」改成「每個 VM 各自一個」。【推測】UML 層不用改，改動集中在 AndariumCore 與 `uml_android_boot`。

## 3. guest 端 kernel 介面清單 vs. Path T／Path L 需求

| 介面 | Andarium kernel（6.18 android product） | Path T | Path L（≤ 7、舊 32 位元） |
|---|---|---|---|
| binder | 【事實】`ANDROID_BINDER_IPC=y`、`ANDROID_BINDERFS=y`、devices `binder,hwbinder,vndbinder`（`kernel/mainline-6.18/config/android.fragment:61-64`） | 足夠 | 【事實】6.18 已無 `ANDROID_BINDER_IPC_32BIT`，只有 protocol 8，32 位元 process 走 `compat_ptr_ioctl`（Linux v6.18 `drivers/android/Kconfig`、`include/uapi/linux/android/binder.h:192-195`、`drivers/android/binder.c:6977`）。【推測】以 32 位元 binder（protocol 7）建的舊韌體（多數 ≤ 4.4 的 32 位元機）`ProcessState` 會因版本不符直接中止 → 需要 userspace binder daemon 或 kernel 補回 v7 |
| ashmem | 【事實】沒有，`/dev/ashmem` 不存在，必須設 `sys.use_memfd`（`kernel/mainline-6.18/README.md` Android product 段） | 17 已用 memfd，足夠 | 【推測】≤ 9 的 libcutils 直接開 `/dev/ashmem`，需要 kernel misc device 或 shim |
| logger `/dev/log/*` | 【推測】mainline 早已移除，6.18 沒有 | 不需要（logd） | ≤ 4.4 需要；5.0 起改 logd |
| wakelock `/sys/power/wake_lock` | 【事實】`CONFIG_PM_WAKELOCKS=y`、`PM_AUTOSLEEP` 未設（android kernel bundle `20261213-k61867r2` 的 `kernel/config:337-341`） | 不影響 | 介面存在 |
| pmem／ion | 【推測】沒有 | 不需要（minigbm） | 舊 gralloc 需要；Path L 必須換掉 gralloc |
| arm32 userspace | 【事實】`CONFIG_COMPAT`、`CONFIG_KUSER_HELPERS` 必備，guest 4 KiB page 供 4 KiB 對齊的 `armeabi-v7a`（`kernel/mainline-6.18/README.md`）；直譯器支援 arm32（Kernarium README） | 32 位元 app 可用 | 可跑；但舊韌體是否有非 4 KiB 對齊或 ARMv5 指令要實測，任何 SIGILL 都是 blocker |
| SELinux | 【事實】enforcing，kernel 支援 SELinux | vendor sepolicy 與 GSI plat policy 要合 | 4.3 以前沒有 SELinux，可用 permissive／disabled（要寫進 decisions.md 並標待修） |

## 4. AEmulator Plus 模組：可移植／不需要／必須重寫

【事實】AEmulator Plus 現在的架構與舊 README 描述不同：Android 5.0–17（API 21–37）的 arm64 韌體由 **native arm64 engine**（`aemu64`，用 seccomp 攔截 path／ioctl／id 呼叫）直接在手機 kernel 上執行，每個 API level 一份；QEMU 只用在 GB/KK 等 32 位元舊韌體與 x86 guest（`native/guest64/build.sh:1-20`、`docs/kernel-features.md`）。

| 模組 | 位置／語言／規模 | 原始碼 | 在 Kernarium 上 |
|---|---|---|---|
| Importer | `app/src/main/java/app/aemu/importer/`，Kotlin，約 11,900 行（`Importer.kt` 4,431、`Yaffs2Reader` 981、`Analyzer` 496、`BootImage` 487、`ErofsReader` 405、`Ext4Reader` 303、`Simg2Img` 202 …） | 有 | **移植（改寫成 C++20）**：格式解析邏輯可參考；GPL-3.0 衍生 |
| 啟動計畫（init rc 解析） | `Analyzer.kt`、`Importer.kt`、`BootImage.kt`、`AbLayout.kt` | 有 | Path L 需要；Path T 由真 init 自己跑 rc，不需要 |
| 64 位元 binder daemon | `native/guest64/<api>/binderd.c`（API 34 版 754 行，另有 `bclient.c` 682 行），C | 有 | **Path T 不需要**（kernel binder）；Path L 只有 64 位元舊韌體時可參考 |
| 舊版 binder daemon | `libbinderd_gb.so`、`libbinderd_kk.so` | **只有 prebuilt**（`docs/license-audit.md` Unresolved 段） | 不得複製；若 Path L 走 userspace binder 必須重寫 |
| native arm64 engine | `native/guest64/<api>/run64.c`（API 34 版 3,188 行）、`start.S` | 有 | **不需要**：Kernarium 有真 kernel 與直譯器 |
| QEMU 層 | `native/qemu_kk_new_aemuplus/`（約 18,700 行）、`libqemu_*.so` | ARM translator 有原始碼，其餘 prebuilt | **不需要** |
| GL bridge | `native/glbridge/`（約 16,000 行）、`glroute`、`glsplit`、`glbuf`；`libglserverd_*.so` | glbridge 有；`libglserverd_*`、`libglbridge.so` 只有 prebuilt | Path T 不需要（Andarium 有 Mesa Venus/Zink）；Path L 只參考設計 |
| Vulkan bridge | `native/vkbridge/`（約 17,200 行） | 有 | 不需要（Andarium 有 Venus） |
| Audio HAL | `native/audiohal/audio_hal.c`（約 2,000 行） | 有（但 origins 未驗證，license-audit） | Path L 參考；Path T 用 Andarium 的 virtio-snd |
| SELinux／guest shim | `native/aemu_selinux/`（約 91,000 行）、`native/guestshim/`、`gueststubs` | 有 | 多數不需要（kernel 有 SELinux）；Path L 個案參考 |
| HAL stubs | `camerahal*`、`gnsshal`、`radiohal*`、`sensorhal`、`powerhal`、`hwcomposer`、`gralloc*` 等 | 大多有 | Path T 廠商 ROM 缺 HAL 時參考 |
| 其他 prebuilt | `libdhdrun_*`、`libdhdslot.so`、`libashmemshim.so`、多數 guest `libGLES*`、gralloc、audio-policy binaries | **來源不明** | 不得使用 |

【事實】支援範圍以原始碼為準：API 21–37 有 per-API engine（`native/guest64/` 目錄 21–37，缺 32）；README 寫 Android 1.0–17，GB/KK 走 QEMU engine。

## 5. Path T 支援的 Android 版本下限

- 【推測】初期下限 = **Android 17**（system 與 vendor 同版）。
- 【推測】Android 16 system on 17 vendor：可能可以，但要處理 sepolicy plat/vendor 版本對應（vendor 202604 對 16 的 plat mapping 不存在）、VINTF framework compatibility matrix、AIDL HAL 版本。屬 Phase 2 的延伸目標，不承諾。
- 【推測】≤ 15 建議直接走 Path L 的「整套 userspace」思路，而不是 Path T。

## 6. 圖形方案初步建議

- Path T：【事實】直接沿用 Andarium vendor 的圖形堆疊（guest Mesa Venus / Zink → host virglrenderer → KosmicKrisp → Metal），kernel command line 已指定 `androidboot.hardware.egl=kernarium`、`vulkan=virtio`。【推測】GSI／廠商 system 只要沒有自帶 vendor EGL 依賴就能用；廠商 ROM 的 framework 若依賴特定 GPU 擴充（例如 Adreno/Mali 專屬 prop）要用 prop／overlay 補。
- Path L：建議分兩段。
  1. 先用 guest 端軟體算繪（≤ 4.4 的 `libagl`，或 SwiftShader）求開到桌面，把圖形從關鍵路徑上拿掉。【推測】
  2. 再在兩個選項中選一：(1) 讓 guest 走 Kernarium 現有 Mesa 路徑（需要能在舊 bionic 上跑的 Mesa，成本高）；(2) guest 端 GLES 轉送 + host 端 ANGLE Metal backend（需要新的 host 裝置與新依賴）。【推測】兩者成本都未知，等 Path L 開到桌面後量測再決定，寫進 `decisions.md`。

## 7. 上游側載 IPA 的打包方式與 entitlements

- 【事實】上游 `Andarium-1.3-20.ipa`（SHA-256 `d0dfe93f…5b0e`，與 release 頁一致）：
  - 主程式與 framework 都是 **ad-hoc 簽章**：CodeDirectory flags `0x2`（adhoc）、沒有 Team ID、CMS signature blob 為空；沒有 `embedded.mobileprovision`。
  - 主程式 entitlements：`com.apple.developer.kernel.extended-virtual-addressing`、`com.apple.developer.kernel.increased-memory-limit`、`get-task-allow`（XML 與 DER 兩種 blob 都有）。framework 沒有 entitlements。
  - `DTXcode` 2720、`DTXcodeBuild` 27B52（Xcode 27.2）、SDK `iphoneos27.2`、`MinimumOSVersion` 26.0、`UIRequiredDeviceCapabilities` = `arm64`, `metal`。
  - 內含 `KRuntime_Android_6_18_4K.framework`（約 46 MB）、`UmlArm64Aot.framework`（約 465 MB）、`andarium-system/guest/system.img`（1,099,382,784 bytes），解壓後總計約 1.68 GB，IPA 本身約 1.27 GB。
  - 來源：本 session 用自寫的 Mach-O code signature parser 解析（不在 repo 內）。
- 本專案照做：`firmarium/ci/package-ipa.sh` 在 unsigned Release archive 上逐一 ad-hoc 簽 framework，再用 `firmarium/ci/sideload.entitlements`（同上三個 key）簽 app，並在 CI 驗證三個 key 都在。

## 8. 一次完整 IPA 建置的時間與磁碟

- 【事實】`xcode-27` 標準 runner：無依賴快取時依賴（GLib/libslirp 2–2.5 分、Mesa/virglrenderer/libepoxy 8–10 分）約 13 分；有快取時整個 `ipa` job 17.6 分（run 50276255378）。
- 【事實】磁碟：開始時 42 GiB 可用，刪掉其他三個 Xcode 後 52 GiB，建完依賴 49 GiB；IPA 1,273,568,638 bytes（與上游 1.3 的 1,274,099,672 bytes 相近）。
- 細節見 `ci-budget.md`。

## 9. 雲端 VM 需要額外開放的網域

- 【事實】目前不需要：Apple 依賴只在 macOS runner 上建；上游 release 與 AEmulator Plus 都能從 `github.com` 取得；`dl.google.com` 已可連。
- 【推測】日後若要在 VM 上建 Android guest 端產物（NDK 已可從 `dl.google.com` 取得），或抓 AOSP 原始碼，才需要 `android.googlesource.com`。屆時再請使用者加入 Allowed domains；或改在 GitHub Actions Linux runner 上做。

## 10. Phase 1 期間的新發現（2026-12-18）

- 【事實】Andarium release r39 的 system、system_ext、product、vendor 四個 EROFS 分區只用 **zstd** 壓縮（superblock `available_compr_algs=0x8`）。importer 已支援並以真實資料驗證：四個分區 7,164 個檔案、約 2 GiB 全部讀出無錯；125 個 jar/apk/apex（377 MiB）的 ZIP CRC 全部正確。Ubuntu 的 `fsck.erofs` 1.7.1 不支援 zstd，不能當比對基準。
- 【事實】Andarium 的 `fstab.uml` 把 system、system_ext、product、vendor、odm 都寫成 `erofs ro wait,first_stage_mount`，**沒有 ext4 的備援行**。所以 ext4 的 GSI／廠商 system 在 Path T 下會在 first stage mount 失敗。【事實】first stage 讀的 fstab 在 init_boot ramdisk 的 `first_stage_ramdisk/system/etc/fstab.uml`（ramdisk 是未壓縮的 newc cpio）；LineageOS 24 的 `FirstStageMount::MountPartition`（`init/first_stage_mount.cpp:217-225`）會依序嘗試同一 mount point 的相鄰 fstab 項目，直到一個成功。所以只要在 init_boot 的 fstab 裡，緊接在 EROFS 那行後面加一行 ext4，不必改 vendor。`path-t-release.py` 已實作：只重建 init_boot（35 個 cpio 項目只有 fstab 改變）、拿掉 boot signature 區段、不帶 base 的 Magisk root 檔案（它們由原本的 init_boot 產生）。【事實】ext4 system 實際開機已驗證：guest-boot run 50325663409 把 Andarium 的 system 轉成 ext4（保留 SELinux label、capability、owner）、匯入、組成 Path T proof 後，Simulator 的第一次開機測試 478 秒通過。system disk 裡的 system 分區只有 ext4 檔案系統，EROFS 那行不可能掛上，所以開機成功代表新增的 ext4 fstab 行確實生效。
- 【事實】round-trip 驗證：把 Andarium 自己的五個分區打包成 ZIP → `firmarium-import` → `path-t-release.py` 重組，得到的 system disk 與上游發布的 **SHA-256 完全相同**（`4d54991a…`），也通過上游 `ubd-disk.py verify --hash --policy`。
- 【事實】macOS launcher（`tools/boot_android.py --release DIR`）只要求 release 目錄有 manifest、kernel command line、`guest/system.img` 與 layout，以及 manifest 的 release ID、fingerprint、build number、security patch 欄位；`path-t-release.py` 產生的 unsigned-proof release 符合這些條件。
- 【事實】Andarium 已有「Create bug report」：Android `bugreportz` 加上 container-scrubbed 的 host session／MetricKit 紀錄（`BugReportAttachments`，`Andarium/README.md`）。guest 能開機時，§5.1 的診斷需求已由上游滿足；guest 開不了機（沒有 adb）而且 build 沒有 feedback 收件位址時，還缺一個匯出 host 端開機紀錄的入口。
- 【事實】區網 adb（§5.1 的評估項）上游已有：「ADB over network」以一般 socket 轉送 IPv4 TCP 5555（含 `127.0.0.1`）到 guest `adbd` 的 vsock stream，每次啟動預設關閉、需要 guest 開 USB 偵錯、只在前景時運作；「Port forwarding」可把任一 TCP／UDP port 轉到 Android 並可選擇開放給其他裝置（`Andarium/README.md` Port forwarding 段）。結論：不另外實作，使用者電腦在同一 Wi-Fi 下 `adb connect <iPhone IP>:5555` 即可；風險提示沿用上游 UI。
- 【事實】Andarium 的 console 行用 `print()` 寫到 stdout（`Andarium/Andarium/Live/LiveRuntime.swift`），整個 Send feedback（含 masked start log）只在 `FEEDBACK_MAIL` 下編譯；本專案的 IPA 沒有 feedback 收件位址，所以開機失敗時目前沒有任何匯出管道。【推測】stdout 不會進 device 的 unified log，`idevicesyslog` 也看不到。計畫：Phase 3 在 `FEEDBACK_MAIL` 之外新增「分享開機紀錄」入口（重用 `SendFeedbackStartLog` 與其 masking，走 share sheet），字串要補齊所有 app 語言。
- 【推測】把 importer 放進 iOS app 需要 zstd（必要）與 liblzma（MicroLZMA，選用）。iOS SDK 都沒有，必須照 `dependencies/` 的規則新增 verified prefix product；zlib、bzip2 用 SDK，brotli 可用 `libcompression`。

- 【事實】標準 `xcode-27` runner 上 macOS launcher 無法開 guest：`MESA: error: ZINK: failed to choose pdev` → `Zink/KosmicKrisp EGL initialization failed` → `failed to initialize in-process Virgl renderer`（guest-boot run 50291794269）。KosmicKrisp 需要 Metal 4（`docs/graphics.md`）。【推測】runner 的虛擬 GPU 沒有 Metal 4。
- 【事實】iOS Simulator 用 CPU 算繪（llvmpipe／lavapipe，`docs/graphics.md` iOS Simulator software renderer 段），上游的 `NoGoogleNoticeUITests` 會在 Simulator 裡建立 VM、開機並等到第一次開機結束。`guest-boot.yml` 的 `simulator` job 用它當 CI 的開機檢查，**在標準 runner 上通過**（run 50309878813）：上游 release 的第一次開機測試 572 秒通過；接著把同一份 release 以 importer + `path-t-release.py` round trip（system disk SHA-256 與上游相同）並以 unsigned proof staged 後，第一次開機測試 674 秒通過。→ 「匯入 → Path T 組裝 → 開機」整條路在 CI 上可驗證，不需要實機，也不需要第三方韌體。
- 【事實】`Andarium/scripts/stage-system-image.py --release <path-t-release> --unsigned-proof` 直接接受 `path-t-release.py` 的產物（本 session 在 VM 驗證）。限制：只能用在 developer build（Release archive 拒收 proof）、只能在全新或隔離的 guest instance 啟動、而且 AOT artifact 依 system 而定，換了 system 就要停用或重產 AOT（`tools/aot/release_artifact.py`）。→ Phase 2 在手機上跑 Path T，需要一個 Debug configuration 的 IPA，或另外調整 Release 的 gate。

## 11. 待驗證清單（下一步）

1. ~~第一個 `ipa` run 的成敗、時間、磁碟、IPA 大小~~（已完成，見 `ci-budget.md`）。
2. ~~`guest-boot`：標準 macOS runner 能否開機~~（Simulator lane 可以，見 §10；macOS launcher 不行）。
3. Gate 0 實機：iLoader 安裝、可用記憶體、是否開到桌面、開機時間。
4. Andarium kernel `.config` 其餘舊版 Android 相關選項（logger、ion）逐項確認。
5. Andarium 的 release 簽章驗證在 host 端的確切位置與可替換性（Phase 2 前）。
