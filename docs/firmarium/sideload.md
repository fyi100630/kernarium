# 側載與實機測試說明

給使用者：每次實機測試的步驟。每一條都標【事實】（附來源）或【推測】。

## 前提

- 【使用者提供】iPhone 12 Pro Max（A14）、iOS 27.2.1、免費 Apple ID、側載工具 iLoader。
- 【事實】Andarium 需要 A14 以上（Metal 4）與 iOS 26 以上（`Andarium/README.md` Devices 段；上游 IPA 的 `MinimumOSVersion` 26.0）。
- 【推測】免費 Apple ID 同時只能有 3 個側載 app、每 7 天最多註冊 10 個 App ID；app 7 天後過期。數字尚未查證。
- 【推測】iOS 16 以後側載的開發者簽章 app 需要先開「開發者模式」（設定 → 隱私權與安全性 → 開發者模式）。

## Gate 0：管線驗證（未修改的 Andarium，只改 bundle ID 與名稱）

### 1. 下載
1. 到 fork 的 Actions 分頁，打開 `ipa` workflow 的 run **50276255378**（Gate 0 用這個）。
2. 頁面最下方 Artifacts 下載 `firmarium-v0.0.1-build4-ipa`（GitHub 包成 zip，約 1.27 GB；需登入 GitHub；2026-12-25 前有效）。
3. 在電腦上解壓，得到 `firmarium-v0.0.1-build4.ipa`。

### 2. 用 iLoader 安裝
1. iPhone 用線接電腦，信任這台電腦。
2. 開 iLoader，登入你的免費 Apple ID。
3. 匯入上面的 `.ipa` 並安裝。
4. 第一次安裝後，iPhone 上到「設定 → 一般 → VPN 與裝置管理」信任你的 Apple ID 開發者描述檔（如果有出現）。
5. 之後更新：**同一個 Apple ID、同一個 iLoader、同一個 bundle ID 覆蓋安裝**，VM 資料會保留（【事實】上游 README Sideloading 段：同 Apple ID、同工具安裝新 IPA 會取代舊版並保留 VM）。

### 3. 操作
1. 打開 Firmarium（圖示暫時沿用 Andarium 的 DuskJade）。
2. 記下首頁是否出現 Increased Memory Limit 缺少的提示卡片（【事實】Andarium 在缺少該 entitlement 時顯示 `EntitlementNotice`，`Andarium/README.md` Model and storage 段）。
3. 看 VM 的記憶體設定可選的最大值，以及預設值。
4. 開機：從按下開始計時，到出現 Android 桌面（LineageOS launcher）為止。
5. 開機後在 Android 裡開「設定 → 關於平板」，截圖。
6. 若 app 有 Stats 畫面，截圖記憶體與 JIT 狀態。

### 4. 要回傳的東西
1. 首頁截圖（含／不含 entitlement 提示卡片）。
2. VM 記憶體設定的最大值與預設值（截圖或數字）。
3. 能否開到桌面；不能的話，失敗畫面截圖與畫面上的訊息。
4. 開機到桌面的秒數（大約即可）。
5. Android「關於」截圖。
6. iLoader 的版本號，以及安裝時 iLoader 有沒有顯示任何關於 entitlement／capability 的訊息。

### 5. 到期提醒
免費 Apple ID 簽的 app 7 天後過期，到期前用 iLoader 重新安裝同一個 IPA（或新 IPA），資料保留。

## Path T proof IPA（Gate 0 之後才用）

【事實】`ipa` workflow 每次 run 還會產出第二個 artifact `firmarium-v<版本>-build<號碼>-path-t-proof-ipa`：Debug configuration，內建由 Andarium 自己的分區 round trip（匯入 → Path T 組裝）做成的 unsigned proof。Release 版會拒收 proof（`scripts/check-embedded-artifacts.py`），所以 proof 只能放在 Debug 版。這份 proof 不含任何第三方韌體。

- bundle ID 是正式版加上 `.proof`，名稱是「Firmarium Proof」。它是另一個 app，有自己的資料，不會動到正式版的 VM。【事實】proof 只能在全新的 guest instance 上啟動（`Andarium/scripts/stage-system-image.py` 的說明）。
- 【使用者提供】目前只剩 1 個簽名名額，所以只裝正式版 IPA，不裝 proof IPA。【事實】正式版（Release）就能開在 app 裡匯入的系統：runtime 不擋 unsigned proof，只要求它在全新的虛擬機器上開機（`AndariumCore/Instance.swift`），所以 proof IPA 不是必要的。
- 【事實】proof 的 release ID 和上游的 AOT 不同，所以 AOT 不會啟用，全部走 engine（`darwin/cpu/arm64/aot/aot_runtime.cpp` 的 `select`）。【推測】開機會比正式版慢。
- 安裝與操作步驟同 Gate 0；要回傳的東西也一樣，另外要記下 app 顯示的系統版本（應以 `unsigned-proof-firmarium-` 開頭）。

## 在 app 裡匯入韌體（Gate 1 之後才用）

【事實】請用 `ipa` run 50453325773 的 `firmarium-v0.0.1-build16-ipa`（2026-12-26 前有效）或更新的版本。build15 也有匯入功能，但認不得以 build 命名的 GSI 檔名，也會把 Andarium 的 system_ext／product 掛在 GSI 上。

1. 把韌體檔（例如 GSI 的 `system.img`、OTA／recovery ZIP、`payload.bin`、`super.img`、Odin `.tar.md5`、factory `.tgz`）從電腦傳到 iPhone 的「檔案」app。
2. 打開 app。如果已經有虛擬機器，先在首頁的 Profiles 建一個新的 profile，選它為下次啟動，再關掉 app 重開，讓畫面停在「No virtual machine yet」。
3. 按「Import Android firmware」（繁中介面是「匯入Android韌體」），選剛剛那個檔案。【事實】選取時「檔案」會先複製一份到 app 裡（copy 模式，`Shared/CopyDocumentPicker.swift`）。副本在解開之後就會刪掉。以 DerpFest 17.0 或 Evolution X 12.4 的 GSI 為例，匯入過程中大約需要 10 GB 的剩餘空間，完成後約佔 4.7 GB（加上虛擬機器的資料碟）。
4. 等卡片顯示「Firmware imported」。【事實】匯入會保留至少 1 GiB 的剩餘空間（`LiveFirmwareImporter.reserveBytes`），空間不夠時會失敗，並說明原因。
5. 關掉 app 再打開，按「Set up virtual machine」→「Create」→「Start and set up」。
6. 【事實】目前只支援 Path T：Android 16 以上（SDK ≥ 36）、arm64、Treble 的 system。其他韌體會被拒絕，卡片上會顯示 importer 的英文原因。

開不了機時：在停止後的畫面按「Share diagnostics」（分享診斷資料），存到「檔案」後把 zip 交給學姊。zip 裡有 host 端的開機紀錄（含 kernel console 的最後一段）、失敗畫面上的報告、匯入紀錄；app 的容器路徑已經遮掉（`BugReportAttachments`）。【推測】韌體的檔名會出現在匯入紀錄裡，介意的話先改檔名再匯入。

## JIT（選用）
【事實】上游側載版支援透過 StikDebug 的實驗性 JIT，IPA 帶 `get-task-allow`（上游 README Sideloading 段；本專案 IPA 也帶）。【推測】StikDebug 在 iOS 27.2.1 上是否可用未知；本專案以直譯器模式為基準，Gate 0 不需要測 JIT。

## 從電腦連 adb（選用）

【事實】上游 Andarium 有「ADB over network」：打開後，app 在前景時把 TCP 5555 轉到 Android 的 `adbd`（`Andarium/README.md`）。需要先在 Android 開發人員選項開 USB 偵錯。電腦和 iPhone 在同一個 Wi-Fi 下：

```sh
adb connect <iPhone 的區網 IP>:5555
adb logcat -d > logcat.txt
```

App 進背景時 guest 會暫停、連線會斷。用完記得關掉。
