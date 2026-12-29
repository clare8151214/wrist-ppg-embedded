# Wrist PPG：ESP32-S3 光學脈搏監測

使用 **ESP32-S3-DevKitC-1 + MAX30102** 擷取 Red／IR 原始 PPG，
經 USB 傳到電腦，在本機網頁顯示波形、資料率、獨立 BPM 與 30 秒實驗血氧估算
GY-521（MPU6050）與 MAX30102 共用 I²C 匯流排，提供三軸加速度與動作標記

ESP32 以最近 6 秒 IR 波形估算 BPM，搭配加速度與光學條件輸出 SQI，電腦另行計算 10 秒 IR 脈率與實驗 SpO₂

> 本專案供光學感測與訊號處理的工程實驗使用
> BPM 取自 PPG 脈搏週期，SpO₂ 採用 AC/DC 比值與參考曲線
> 人體量測準確度及醫療應用需另做模組校正與參考儀器對照驗證

## TinyML 脈率品質判定

以相同的脈率候選值比較規則式 SQI、深度 5 的決策樹與 INT8 TinyMLP

每秒以最近 6 秒的波形做一次判斷，將候選值與 ECG 參考值相差不超過 5 BPM 的視窗標成合格
參考心率只用於產生標籤及計分，模型輸入來自板端光學訊號與動作紀錄

| 資料集 | 判定方法 | F1 | 誤信率 | 通過率 | 通過且合格 | 通過 MAE（BPM） |
|---|---|---:|---:|---:|---:|---:|
| WRIST | 規則式 | 0.405 | 31.60% | 4.69% | 210 | 11.29 |
| WRIST | 決策樹 | 0.485 | 36.98% | 6.99% | 288 | 8.79 |
| WRIST | INT8 TinyMLP | 0.442 | 27.27% | 4.88% | 232 | 5.81 |
| BIDMC | 規則式 | 0.955 | 4.43% | 88.22% | 21,217 | 1.24 |
| BIDMC | 決策樹 | 0.953 | 5.38% | 89.76% | 21,373 | 1.30 |
| BIDMC | INT8 TinyMLP | 0.965 | 4.74% | 90.71% | 21,743 | 1.22 |

**WRIST 上，決策樹保留的合格讀值最多，INT8 TinyMLP 誤信率最低**
兩種模型仍受腕部動作限制，跑步的 1,433 個視窗全部觸發共同的動作拒絕條件
BIDMC 的規則式誤信率最低，INT8 TinyMLP 有較高通過率

### 實驗設計

- [WRIST](https://physionet.org/content/wrist/1.0.0/) 有 8 人、19 段紀錄，共 6,541 窗，以胸前 ECG 的 R 峰為參考
- [BIDMC](https://physionet.org/content/bidmc/1.0.0/) 有 53 段紀錄，共 25,165 窗，以 ECG 衍生的 HR 欄位為參考，這組回放缺少腕部 IMU
- 八折分組交叉驗證，每折保留一位 WRIST 受試者和整筆 BIDMC 紀錄，合併其他組的可訓練視窗，兩個資料集依原始頻數共同訓練、分開報告
- 三種判定共用硬體與最低振幅檢查，動作、過期 IMU、飽和、無接觸等狀態會阻擋輸出
- F1 的正類為誤差合格的候選，分母包含遭拒的合格候選，誤信率為通過後超差的比例，通過率為通過數除以全部視窗
- WRIST 有 8 窗、BIDMC 有 6 窗缺候選值，計入通過率的分母，分類分數和 MAE 僅用有數值的視窗
- 公開波形經整段振幅標準化，先前規則設計也使用過這兩組資料，結果適合開發比較，實機泛化仍待獨立資料驗證

[成績表](experiments/2026-12-30-tinyml/metrics.csv) · [活動別](experiments/2026-12-30-tinyml/activity_metrics.csv) · [各組結果](experiments/2026-12-30-tinyml/group_metrics.csv) · [分折與參數](experiments/2026-12-30-tinyml/run.json)

### 板端比較與重現

預設韌體維持規則式控制 OLED、警示與自適應 LED，`tinyml` 比較版將特徵複本交給獨立的低優先權工作，非阻塞佇列滿時記錄掉件數

```powershell
pio run -e tinyml
pio run -e tinyml -t upload
pio device monitor -b 115200
```

依接線用 `i` 啟動中斷取樣或 `p` 啟動輪詢，約六秒後傳 `m` 查看最近一窗的 `rule`、`tree`、`mlp`，用 `x` 結束
`allowed` 表示是否符合模型評估條件，`drops` 表示模型佇列掉件數
固定 CPU 頻率下，將各模型的累積週期數除以 `eligible` 和 `cpu_mhz` 得到每次推論平均微秒數，須有至少一筆可評估視窗

10 個特徵涵蓋週期性、相對振幅、候選頻率、動作比例、頻譜分量、前後段穩定度及自相關峰形
TinyMLP 使用 10 → 16 → 8 → 1，訓練後量化為有號 8 位元權重與啟動值，偏置和累加使用 32 位元，輸出以 logit 大於零為通過
在每折保留資料上，Python 和 C++ 的兩個分類器逐窗一致，部署檔再用全部可訓練視窗重新擬合

決策樹節點陣列為 220 bytes，神經網路的權重與偏置為 396 bytes
ESP32-S3 同時加入兩個模型與比較任務後，編譯統計增加 3,868 bytes Flash 和 104 bytes 靜態 RAM
執行時的工作堆疊與佇列另計，板端延遲、整體耗能與四位組員的同步心率仍待實測

本機重現環境為 Python 3.9、NumPy 1.21.5、scikit-learn 1.0.2、WFDB 4.1.2、g++ 與 curl
以下指令會下載並檢查公開資料，重新訓練後將匯出檔寫入指定位置，資料保留在本機

```powershell
New-Item -ItemType Directory -Force -Path logs/tinyml
g++ -std=c++11 -O2 -DSQI_TINYML=1 -Ifirmware/include tests/pulse_quality_native.cpp firmware/src/pulse_quality.cpp -o logs/tinyml/features.exe
python tools/h23/wrist.py logs/tinyml/wrist logs/tinyml/features.exe logs/tinyml/cache
python tools/h23/bidmc.py logs/tinyml/bidmc logs/tinyml/features.exe logs/tinyml/cache
python tools/tinyml/train.py logs/tinyml/cache logs/tinyml/results --header logs/tinyml/sqi_models.h
```

資料引用　[Jarchi 與 Casson](https://doi.org/10.3390/data2010001) · [Pimentel 等人](https://doi.org/10.1109/TBME.2016.2613124) · [PhysioNet](https://doi.org/10.1038/s44360-026-00096-z)

## 功能概覽

| 功能 | 目前行為 |
|---|---|
| 原始波形 | 同時顯示 Red／IR 的 18-bit ADC 原始碼，保留 DC，縱軸自動縮放 |
| 資料率 | 感測器設定為每通道 100 Hz，畫面依實收樣本另外計算實測資料率 |
| 傳輸檢查 | 追蹤 I²C 錯誤、FIFO 溢位、遺失樣本下限、序號缺漏與外光溢位事件 |
| 板上 BPM 與 SQI | 每 100 對更新，回報有效脈率、動作、低訊號、飽和、疑似無接觸或 IMU 資料過期，連續無效達 3 秒觸發 GPIO7 警示 |
| 電腦端 BPM | 使用最近約 10 秒的 IR 資料，每秒更新，脈率與血氧各自執行品質判定 |
| 30 秒記錄 | 可保存原始腕部記錄，完成後另計算獨立 BPM 摘要 |
| 實驗 SpO₂ | 接觸穩定檢查通過後，記錄完整 30 秒，分開顯示波形品質與換算資格 |
| 本機保存 | 自動保存 CSV、序列紀錄、BPM 分析紀錄及量測結果 JSON |

## 程式架構

```mermaid
flowchart LR
    MAX["MAX30102<br/>Red / IR FIFO"] -->|"I²C：GPIO8 / GPIO9"| MCU["ESP32-S3<br/>擷取、序號、錯誤計數"]
    IMU["GY-521 / MPU6050<br/>三軸加速度"] -->|"共用 I²C"| MCU
    MCU --> SIG["處理佇列 → 板上 BPM 和 SQI"]
    SIG --> OUT["GPIO7 警示 · Wire1 OLED"]
    MCU -->|"USB UART：115200 baud"| READER["Python 串列讀取執行緒"]
    READER --> STATE["State<br/>樣本緩衝與量測狀態"]
    READER --> FILES["logs/<br/>CSV、JSON、JSONL"]
    STATE --> BPM["bpm_estimator.py<br/>IR 獨立脈率"]
    STATE --> SPO2["spo2_estimator.py<br/>Red / IR 血氧估算"]
    DSP["ppg_signal.py<br/>共用訊號處理函式"] --> BPM
    DSP --> SPO2
    BPM --> HTTP["本機 HTTP API<br/>127.0.0.1:8765"]
    SPO2 --> HTTP
    STATE --> HTTP
    HTTP --> UI["ppg_viewer.html<br/>瀏覽器波形與結果"]
```

ESP32 傳送原始樣本與裝置狀態，Python 的串列讀取執行緒負責接收、記錄與觸發分析
HTTP 服務提供狀態，前端每 200 ms 輪詢並用 Canvas 繪圖
瀏覽器負責顯示與操作，關閉分頁後 Python 仍持續執行擷取
服務綁定 `127.0.0.1`，前端使用原生 HTML／JavaScript，資料保存於本機檔案

### 主要檔案

```text
wrist-ppg-embedded/
├── platformio.ini                 開發板、框架、來源目錄與串列設定
├── firmware/
│   ├── include/board_config.h      腳位、I²C 位址與 MAX30102 設定
│   ├── include/ppg_stream.h        原始串流介面
│   ├── src/main.cpp               擷取模式、負載命令與識別檢查
│   ├── src/board_signal.cpp       處理佇列、樣本年齡統計與實體輸出
│   ├── src/pulse_quality.cpp      IR 自相關、品質規則與 3 秒警示
│   ├── src/capture_log.cpp        記錄佇列、UART 批次輸出與實驗負載
│   └── src/ppg_stream.cpp         MAX30102 設定、FIFO 讀取與錯誤處理
├── tools/
│   ├── requirements.txt           顯示服務的 Python 依賴：pyserial
│   ├── ppg_viewer.py              串列接收、量測狀態、檔案記錄與 HTTP API
│   ├── integrated_bench.py        固定負載對照、600 秒記錄及逐筆完整性核對
│   ├── ppg_viewer.html            網頁介面、Canvas 波形與按鈕
│   ├── ppg_signal.py              濾波、局部基線、週期性與雜訊分析
│   ├── bpm_estimator.py           獨立 IR 脈率與 30 秒脈率摘要
│   ├── spo2_estimator.py          血氧波形品質、R 與參考曲線換算
│   ├── start_ppg_viewer.ps1        使用 PlatformIO Python 的啟動捷徑
│   ├── diagnose_spo2.py           舊量測的離線診斷工具
│   └── verify_*.py                依賴歷史量測檔的回放工具
└── tests/
    ├── test_ppg_viewer.py         記錄與傳輸檢查
    ├── test_spo2.py               血氧估算與準備流程
    ├── test_bpm.py                脈率、獨立性與過期清除
    └── test_ppg_viewer_ui.js       前端狀態與顯示測試
```

韌體來源目錄是 **`firmware/src/`**，已在 `platformio.ini` 指定
`logs/` 由程式執行時建立，既有量測資料與其他專案文件保留於本機

## 硬體與接線

需要 ESP32-S3-DevKitC-1、MAX30102 模組、支援資料傳輸的 USB 線、跳線與固定感測器的材料
GY-521 為選用配件，PPG 擷取可由 MAX30102 獨立運作
雙模組識別檢查的 PASS 條件包含 MAX30102 與 MPU6050 兩者識別成功

先拔掉 USB 再接線，下表是本專案使用的 3.3 V 接法：
**MAX30102 模組須明確支援 3.3 V VIN 與相容的 I²C 邏輯電位**，
請依模組規格確認 VIN 輸入範圍與 I²C 上拉電位，並區分模組 VIN 與裸晶片 VDD 的供電節點

| ESP32-S3 | MAX30102 模組 | GY-521／MPU6050（選用） |
|---|---|---|
| 3V3 | VIN，確認模組規格後接入 | VCC，確認模組規格後接入 |
| GND | GND | GND、AD0 |
| GPIO8（板上標示 8） | SDA | SDA |
| GPIO9（板上標示 9） | SCL | SCL |

兩塊模組共地，SDA 接同一個節點，SCL 接另一個節點，GPIO 編號依板上絲印辨認
GY-521 也可改接獨立腳位，SDA 接 GPIO17，SCL 接 GPIO18，免去在麵包板上與 MAX30102 共用節點，韌體會先偵測這組腳位，沒有回應時才使用共用匯流排
3V3 針腳不夠時，GY-521 的 VCC 可接 GPIO16，韌體開機後會讓這支腳維持 3.3 V 輸出
MAX30102 位址為 `0x57`，MPU6050 的 AD0 接地時使用 `0x68`
四線模式使用 `p`，有相容邏輯電位的 MAX30102 INT 接至 GPIO6 後可使用中斷模式 `i`
警示會點亮開發板內建的 RGB LED（紅色，GPIO48，v1.1 板為 GPIO38，於 `board_config.h` 設定），也可另接外部 LED：GPIO7 經 1 kΩ 電阻接陽極，陰極接地
3V3 相容的 SSD1306 128×64 使用另一條 I²C 匯流排，SDA 接 GPIO4，SCL 接 GPIO5，程式於開機偵測 0x3C 與 0x3D
SD 測試使用 3V3 相容的 SPI 模組，CS 接 GPIO10，MOSI 接 GPIO11，SCK 接 GPIO12，MISO 接 GPIO13，所有模組共地

接好後使用開發板的 **COM／USB-to-UART 插座**，本版的 Upload 與串流走 UART，
請依板上標示辨認並選擇 COM／USB-to-UART 插座

## 從零架設：Windows / PowerShell

以下命令都在專案根目錄執行，`COM6` 是示例，請換成自己的連接埠

### 1 | 安裝工具並下載專案

安裝 Git、VS Code，以及 VS Code 的官方 **PlatformIO IDE** 擴充套件，
等待 PlatformIO 初始化完成，該擴充套件內建 PlatformIO Core
本專案透過 Arduino Wire 直接操作 MAX30102 暫存器，建置依賴由 PlatformIO 管理
安裝入口與步驟見 [PlatformIO 官方指南](https://docs.platformio.org/en/latest/integration/ide/vscode.html#installation)

```powershell
git clone https://github.com/clare8151214/wrist-ppg-embedded.git
cd wrist-ppg-embedded
```

在 VS Code 用「開啟資料夾」選取這一層，確認能看到 `platformio.ini`
本專案驗證環境為 Python 3.11.7、PlatformIO Core 6.2.0，
Espressif32 平台版本由 `platformio.ini` 固定為 `7.1.3`

### 2 | 建立 Python 環境

以下使用 PlatformIO 在 Windows 的預設 Python 路徑
若曾自訂 PlatformIO Core Directory，請將 `$PioPython` 改成該環境的 `python.exe` 路徑

```powershell
$PioPython = Join-Path $env:USERPROFILE '.platformio\penv\Scripts\python.exe'
& $PioPython --version
& $PioPython -m venv .venv
$PpgPython = Join-Path $PWD '.venv\Scripts\python.exe'
& $PpgPython -m pip install -r tools\requirements.txt
```

以上命令直接指定虛擬環境的 Python 執行檔，可沿用現有 PowerShell 執行原則
這種用法由 [Python venv 文件](https://docs.python.org/3/library/venv.html)支援
即時顯示只需要 `pyserial`，BPM／SpO₂ 計算使用 Python 標準函式庫

### 3 | 找連接埠、Build、Upload

接上 ESP32 的 COM USB，列出連接埠：

```powershell
& $PpgPython -m serial.tools.list_ports -v
```

可依拔插前後的差異確認哪個埠是開發板，列舉指令見
[pySerial 官方文件](https://pyserial.readthedocs.io/en/latest/tools.html#serial-tools-list-ports)
選好後執行：

```powershell
$BoardPort = 'COM6'
& $PioPython -m platformio run
& $PioPython -m platformio run --target upload --upload-port $BoardPort
```

第一次 Build 會下載工具鏈，需網路連線，也可使用 VS Code 的 PlatformIO Build／Upload 按鈕
**Upload、Serial Monitor、顯示服務只能由其中一個佔用同一個 COM 埠**，
上傳前先結束舊顯示服務，上傳完成後再啟動

### 4 | 啟動電腦顯示

```powershell
& $PpgPython tools\ppg_viewer.py --port $BoardPort --open
```

服務會自動傳送 `p` 啟動感測器串流，並開啟
[http://127.0.0.1:8765](http://127.0.0.1:8765)
也可在瀏覽器手動輸入這個網址

重新開啟 PowerShell 後，在專案根目錄可直接使用以下完整命令：

```powershell
& .\.venv\Scripts\python.exe tools\ppg_viewer.py --port COM6 --open
```

若要使用其他 HTTP 埠：

```powershell
& .\.venv\Scripts\python.exe tools\ppg_viewer.py --port COM6 --http-port 8766 --open
```

此時網址是 `http://127.0.0.1:8766`，命令列選項可用 `--help` 查看
目前實機驗證平台是 Windows，macOS／Linux 需另處理 Python 環境、序列埠名稱與存取權限

## 如何操作

### 看波形與 BPM

1) 確認頁面顯示「串流中」，Red／IR 波形持續更新、資料率接近每通道 100 Hz
2) 將光學窗穩定貼合指腹或手腕內側，遮住外光，手臂靠桌保持不動，避免用力壓迫或拉扯接線
3) 約 10 秒資料後，獨立 BPM 開始每秒判定，只有 IR 品質通過時才顯示數值
4) 若顯示「—」，查看拒絕原因，調整接觸後等待新的分析窗

電腦端 BPM 方法為 `ir_interval_bpm_v1`，用 IR 脈搏間隔，配合週期性、雜訊、漂移與間隔一致性檢查，
目前報告範圍為 40～180 BPM，IR 脈搏品質通過即可輸出獨立脈率
傳輸故障、IR 品質檢查失敗、停止或資料過期時會清除即時舊值

### 保存 30 秒原始資料

將感測器固定於手腕後按 **「30 秒原始腕部記錄」**，保持不動直到記錄結束
這個操作檢查資料率與傳輸完整性，完成後附上獨立 BPM 摘要，
摘要使用三個 10 秒區段，至少兩段合格且一致性通過才顯示
介面會將這個歷史摘要標成「非即時」

### 做 30 秒實驗 SpO₂ 換算

選擇實際測量位置，按 **「檢查穩定度並記錄 30 秒」**
先收集六秒波形，每秒檢查，連續三次通過才開始正式 30 秒記錄
準備最多 30 秒，超時則報告原因，正式量測使用準備完成後新收集的資料

SpO₂ 方法為 `continuous_acdc_reference_curve_v3`，以 Red／IR 的 AC/DC 比值求 R，
目前 R 換算範圍為 **0.3～1.84**，並另檢查波形及區段一致性
結果會分別顯示「波形品質」與「換算資格」，必要條件全部通過後才輸出百分比
R 由實測波形計算，0.3 是換算接受範圍的下界
畫面以一位小數呈現估值，實際準確度由模組校正及參考儀器對照確認

### 停止與關閉

- **停止擷取**：停止感測器並關閉 LED，取消進行中的記錄，HTTP 服務仍開著
- **重新擷取**：重新開始串流與累積 BPM 資料
- **關閉服務並釋放連接埠**，或終端機 `Ctrl+C`：停止服務並釋放 COM
- 只關閉瀏覽器分頁，背景程式仍會繼續記錄

## 資料保存與 API

每次啟動建立一個 `logs/ppg-日期-時間/` 資料夾，絕對路徑會顯示於終端機及網頁底部

| 檔案 | 內容 |
|---|---|
| `session.json` | 埠號、擷取設定、BPM／SpO₂ 版本與門檻 |
| `serial.log` | 收到的原始序列資料與狀態文字 |
| `raw.csv` | 整段服務期間收到的 Red／IR 原始樣本 |
| `bpm-live.jsonl` | 每秒 BPM 分析結果，無效時保留拒絕原因 |
| `wrist-*.csv`、`spo2-*.csv` | 單次記錄的原始資料，準備超時可能是空的正式記錄 |
| 同名 `.json`、`latest-measurement.json` | 單次量測檢查、BPM 摘要與可選的 SpO₂ 結果 |
| `summary.json` | 服務正常結束時的最後狀態 |

原始 CSV 欄位：

```text
host_elapsed_s,session,seq,read_elapsed_us,red_raw,ir_raw
```

`host_elapsed_s` 是電腦接收時間，`read_elapsed_us` 是裝置 FIFO 讀取完成時間
分析時間軸以 FIFO 讀取時間為依據，`red_raw`／`ir_raw` 單位是原始 ADC 碼
序列中的 `D` 為 Red／IR 樣本、`A` 為加速度、`M` 為裝置計數、`Q` 為記錄佇列統計、`T` 為中斷與處理統計、`S` 為板上 SQI 與警示、`H` 為結束時的樣本年齡直方圖

| API | 用途 |
|---|---|
| `GET /api/state` | 原始波形、資料率、錯誤、即時 BPM 與量測狀態 |
| `GET /api/bpm` | 獨立即時 BPM，無效時 `valid=false`、`bpm=null` |
| `GET /api/latest-result` | 最新量測結果 JSON，尚無結果時回傳 404 |
| `GET /api/latest.csv` | 最新量測的原始 CSV |
| `POST /api/start`、`POST /api/stop` | 啟動／停止擷取 |
| `POST /api/measure/wrist`、`POST /api/measure/bench` | 30 秒原始記錄，bench 由 API 啟動 |
| `POST /api/measure/spo2/finger`、`POST /api/measure/spo2/wrist` | 血氧準備與記錄流程 |
| `POST /api/shutdown` | 停止服務並釋放序列埠 |

例如，讀取目前的 BPM 狀態：

```powershell
Invoke-RestMethod http://127.0.0.1:8765/api/bpm
```

## 板上排程實驗

`b` 讓同一個迴圈處理感測、運算、顯示與記錄，`p` 讓四線板以輪詢讀 FIFO，分派運算與記錄到兩個各 128 筆的佇列，`i` 讓 GPIO6 下降沿喚醒感測任務
連接 INT 時可用 `ppg_viewer.py --port COM5 --interrupt` 啟動顯示服務，四線接法使用預設模式

關閉占用序列埠的顯示服務後，以下兩條命令可分別測現有四線配置與含 INT、SD 的配置
每次建立獨立輸出目錄，同一目錄可續跑已完成的相同設定

```powershell
& $PpgPython tools/integrated_bench.py --port COM5 --output logs/four-wire --acceptance queued-poll --modes inline queued-poll --loads idle 100ms 300ms 500ms cpu
& $PpgPython tools/integrated_bench.py --port COM5 --output logs/wired-int --acceptance irq --modes inline irq --loads idle 100ms 300ms 500ms sd cpu
```

每種負載每種模式各記錄 120 秒、重複三次，於第 5 秒開始每 10 秒注入一次
SD 校準會在實卡的 `/ppg-h1.bin` 附加 64 塊資料，每塊 4096 bytes 並執行 flush，測試時回報實寫時間並重現已量到的最長停頓
`results.json` 包含每次記錄的樣本數、實測 Hz、FIFO 遺失下限、兩個佇列各自的 drop 與樣本年齡分位數
樣本年齡估算依據同批 FIFO 內的位置、10 ms 公稱週期與處理任務開始時間，分位數採 1 ms 分箱，最大值保留微秒
壓力實驗出現溢位時會標記丟棄的 FIFO 並重啟品質視窗，600 秒驗收遇到資料遺失即停止

## 測試與開發

以下軟體測試使用專案內的合成訊號與狀態案例，可直接在電腦上執行：

```powershell
& .\.venv\Scripts\python.exe -m unittest discover -s tests -v
```

介面狀態測試使用 Node.js 內建模組，準備好 `node` 命令後直接執行：

```powershell
node tests\test_ppg_viewer_ui.js
```

2026-11-17 已通過 37 項 Python 測試、介面測試及 PlatformIO Build
測試涵蓋合成脈率、BPM／SpO₂ 獨立性、雜訊拒絕、掉樣與過期清除
人體量測準確度需另以參考儀器對照驗證

`tools/diagnose_spo2.py`、`tools/verify_*.py` 是針對特定舊資料的診斷／回放工具，
重現歷史回放時，需另外取得對應的 `logs/` 原始測資及封存版本
`diagnose_spo2.py` 另需 NumPy／Matplotlib，`verify_spo2_v2.py` 只適用封存的 v2 算法
一般啟動使用 `tools/requirements.txt`，單元測試使用 `tests/` 內的案例

修改腳位／LED／擷取設定請看 `firmware/include/board_config.h`，修改後重新 Build、Upload
修改 Python／HTML 後重新啟動顯示服務並重新整理頁面即可
品質門檻分別在 `bpm_estimator.py` 與 `spo2_estimator.py`，調整時應記錄算法版本並驗證拒絕案例

## 常見問題

| 現象 | 檢查方式 |
|---|---|
| 找不到 COM 埠 | 確認使用 COM 插座及資料 USB 線，查看裝置管理員，依 USB-UART 晶片安裝對應驅動 |
| `Access is denied`／埠被佔用 | 關閉 Serial Monitor 或舊 viewer，由舊頁面的關閉服務按鈕釋放 COM，再啟動 |
| `No module named serial` | 用啟動 viewer 的同一個 Python 執行 `-m pip install -r tools\requirements.txt` |
| 找不到 `$PioPython` 指向的執行檔 | 等待 PlatformIO 初始化完成，若使用自訂 Core Directory，調整變數路徑 |
| `Activate.ps1` 被阻擋 | 直接使用本 README 的 `.venv\Scripts\python.exe` 命令 |
| HTTP 埠被使用／WinError 10048 | 先關閉舊服務，也可用 `--http-port 8766`，但同一 COM 仍只能由一個服務使用 |
| `BUS_NOT_IDLE`／找不到 `0x57` | 拔掉 USB 後核對模組供電、共地、SDA→8、SCL→9，以及麵包板實際連通位置 |
| 服務有開但沒有樣本 | 確認韌體已上傳、接對 COM，看狀態訊息，修正後按「重新擷取」 |
| BPM 或 SpO₂ 顯示「—」 | 看拒絕原因，固定感測器、改善遮光並重新累積資料，待新結果出現後讀取 |
| 血氧失敗但 BPM 有數字 | 兩者判定獨立，BPM 只需 IR 脈搏，血氧還需要 Red、R 與跨區段一致性 |

要單獨診斷 I²C，先關閉 viewer，再開 115200 baud Serial Monitor：

```powershell
& $PioPython -m platformio device monitor --port COM6 --baud 115200
```

傳送 `s` 探測 `0x57`／`0x68`／`0x69`，`v` 重複檢查識別暫存器，
`p` 開始原始串流，`x` 停止並關閉 LED，`s`／`v` 會先停止串流
ACK 只代表該位址有回應，仍需看識別檢查與實際資料，完成後關閉 Monitor，才能重新開 viewer
