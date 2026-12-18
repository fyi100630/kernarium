# CI 用量紀錄

公開 repo 的標準 runner 不計費；這裡記錄時間、磁碟與 artifact 大小，作為規劃依據。

| 日期 | workflow / run ID | 結果 | 時間 | 磁碟 | artifact |
|---|---|---|---|---|---|
| 2026-12-18 | linux-ci 50269344376 | 失敗（shellcheck SC1007） | ~1 分 | — | — |
| 2026-12-18 | linux-ci 50269536734 | 成功 | ~1 分 | — | — |
| 2026-12-18 | ipa 50269344296 | 取消（被新 push 取代，未開始） | — | — | — |
| 2026-12-18 | ipa 50269536657 | 失敗：`install-release.py` 解不開 xz（setup-python 的 liblzma）；依賴快取因 job 失敗未存 | 17 分（ios-network 2.5 分、Mesa 等 10 分、預建產物下載 + 驗證 0.5 分） | 開始可用 42 GiB，刪掉其他 Xcode 後 52 GiB，依賴建完 50 GiB | — |
| 2026-12-18 | ipa 50272773333 | 失敗：architecture audit 拒絕根目錄的 `NOTICE.md`、`Firmarium-PROMPT.md`；依賴快取已存 | 20 分（預建產物 3.5 分、ios-network 2 分、Mesa 8 分、runtime 3.5 分） | — | — |
