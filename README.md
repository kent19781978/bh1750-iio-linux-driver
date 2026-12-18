# BH1750 IIO Linux Kernel Driver on Jetson Orin Nano

# 基於 Linux IIO 子系統之 BH1750 環境光感測器驅動設計與實作

An out-of-tree **Linux 6.8 I²C + IIO kernel driver** for the ROHM **BH1750FVI** ambient light sensor, running on an **NVIDIA Jetson Orin Nano Developer Kit Super**. The driver exposes illuminance through the standard IIO sysfs interface (`in_illuminance_raw`, `in_illuminance_scale`), and a small userspace C program samples it at a fixed interval and logs CSV.

本專題在 Jetson Orin Nano Developer Kit Super 上，以外掛（out-of-tree）核心模組讀取 BH1750FVI 環境光感測器，透過 Linux IIO 子系統的 `in_illuminance_raw` 與 `in_illuminance_scale` 提供照度資料；使用者空間 C 程式以固定間隔顯示照度並可寫入 CSV。另附 Device Tree overlay 原始檔與原始 I²C 基準測試腳本。

![Hardware setup](assets/hardware_setup.jpg)

## Highlights

- **I²C client driver**（`bh1750_course.c`）：支援 `0x23` 與 `0x5c` 兩個位址，透過 `of_match_table`（`compatible = "rohm,bh1750fvi"`）或 sysfs `new_device` 綁定。
- **IIO 整合**：註冊一條 `IIO_LIGHT` 通道，`read_raw` 提供 raw 與 scale；以 mutex 序列化整段量測流程，支援多程序同時讀取。
- **devres 資源管理**：`devm_iio_device_alloc`、`devm_iio_device_register`、`devm_add_action_or_reset`，卸載時先撤除 IIO 節點再讓感測器進入 Power Down。
- **Device Tree overlays**：針對 J12 40-pin header 上的 I²C 匯流排（`/bus@0/i2c@c250000`，Linux 上為 `i2c-7`）提供 `0x23` / `0x5c` 兩份 overlay。
- **使用者空間工具**：`bh1750_read.c` 自動尋找名稱為 `bh1750-course` 的 IIO 裝置、換算 lux、輸出時間戳並可寫 CSV；`scripts/bh1750-raw.sh` 以 `i2ctransfer` 做驅動載入前的原始 I²C 基準測試。

## Repository layout

```
.
├── bh1750_course.c        # Linux I2C + IIO kernel driver (out-of-tree module)
├── bh1750_read.c          # Userspace reader: lux conversion, interval sampling, CSV logging
├── Makefile               # Kbuild out-of-tree build + userspace + dtbo
├── overlay/
│   ├── bh1750-j12-23.dts  # DT overlay for address 0x23
│   └── bh1750-j12-5c.dts  # DT overlay for address 0x5c
├── scripts/
│   └── bh1750-raw.sh      # Raw I2C baseline via i2ctransfer (before the driver is bound)
├── records/               # Logs and CSV from the on-device verification (2026-11-18)
│   └── screenshots/
├── assets/hardware_setup.jpg
├── COPYING                # GPL-2.0
└── README.md
```

## 環境 / Test environment

| 項目 | 內容 |
| --- | --- |
| 平台 | NVIDIA Jetson Orin Nano Developer Kit Super（P3768-0000 載板 + P3767-0005 模組） |
| 系統 | Ubuntu 24.04 LTS、aarch64、JetPack 7.2.1、L4T R39.2.1 |
| 核心 | `6.8.12-1021-tegra`（含對應 kernel headers） |
| 工具 | GCC 13.3、GNU Make 4.3、DTC 1.7.0、i2c-tools 4.3 |
| 核心設定 | `CONFIG_I2C=y`、`CONFIG_I2C_TEGRA=y`、`CONFIG_I2C_CHARDEV=y`、`CONFIG_IIO=y`；主線 `CONFIG_BH1750` 未啟用 |

## 硬體接線 / Wiring (J12 40-pin header)

| BH1750 模組 | 線色 | J12 針腳 |
| --- | --- | --- |
| VCC | 紅 | Pin 1（3.3 V） |
| SDA | 白 | Pin 3（I²C 資料） |
| SCL | 褐 | Pin 5（I²C 時脈） |
| GND | 黑 | Pin 6（GND） |
| ADDR | 黃 | 懸空時實測為 `0x23`；低電位選 `0x23`，高電位選 `0x5c` |

> **注意：J12 Pin 4 是 5 V，Pin 6 才是 GND。** 請在斷電狀態下核對接線。

J12 Pin 3／5 在載板上對應 SoC 的 I2C8 控制器 `/bus@0/i2c@c250000`，也就是 overlay 的 `target-path`；在本機上它被列舉為 `/dev/i2c-7`（`i2c-7/name` = `c250000.i2c`）。

## 編譯 / Build

```bash
sudo apt install build-essential device-tree-compiler i2c-tools   # 若尚未安裝
git clone https://github.com/kent19781978/bh1750-iio-linux-driver.git
cd bh1750-iio-linux-driver
make all          # 產生 bh1750_course.ko、bh1750_read、overlay/*.dtbo
modinfo -F vermagic ./bh1750_course.ko
```

其他目標：`make module`（只編核心模組）、`make overlays`（只編 dtbo）、`make clean`。若 headers 不在預設位置，可用 `make KDIR=/path/to/kernel/build`。

## 使用 / Usage

### 1. 原始 I²C 基準（驅動尚未綁定時）

```bash
sudo ./scripts/bh1750-raw.sh auto     # 或 0x23 / 0x5c
```

腳本會確認匯流排 7 確實是 `c250000.i2c`、該位址沒有既有 client，再依序送出 Power On、Reset、MTreg、One-Time H-Resolution 命令並讀回 2 bytes。實測 `0x23` 回 `0x00 0x93` → raw 147 → 122.500 lx。

### 2. 載入驅動並以 sysfs 臨時註冊裝置

```bash
sudo insmod ./bh1750_course.ko
echo 'bh1750_course 0x23' | sudo tee /sys/bus/i2c/devices/i2c-7/new_device
readlink -f /sys/bus/i2c/devices/7-0023/driver        # -> /sys/bus/i2c/drivers/bh1750_course
```

### 3. 從 IIO sysfs 讀值

```bash
cat /sys/bus/i2c/devices/7-0023/iio:device*/name                 # bh1750-course
cat /sys/bus/i2c/devices/7-0023/iio:device*/in_illuminance_raw
cat /sys/bus/i2c/devices/7-0023/iio:device*/in_illuminance_scale # 0.833333333
```

或使用 `bh1750_read`：

```bash
./bh1750_read -n 1
./bh1750_read -i 1000 -n 5 -o records/demo.csv
./bh1750_read -d /sys/bus/iio/devices/iio:device0 -i 500
```

`-i` 取樣間隔（毫秒，預設 1000）、`-n` 筆數（省略則持續到 Ctrl+C）、`-o` 寫入新的 CSV（`timestamp,raw,scale,lux`）、`-d` 指定 IIO 節點。

### 4. 卸載

```bash
echo 0x23 | sudo tee /sys/bus/i2c/devices/i2c-7/delete_device
sudo rmmod bh1750_course
```

### 5. Device Tree overlay（開機自動建立裝置，選用）

```bash
dtc -@ -I dts -O dtb -o overlay/bh1750-j12-23.dtbo overlay/bh1750-j12-23.dts   # make overlays 也會做
sudo cp overlay/bh1750-j12-23.dtbo /boot/
# 在 /boot/extlinux/extlinux.conf 另外建立一個開機項目，加入：
#   OVERLAYS /boot/bh1750-j12-23.dtbo
# 並保留原本的 primary 項目作為復原入口
```

兩份 overlay 已用 `fdtoverlay` 與原廠 DTB 及執行中的 `/sys/firmware/fdt` 做離線合併並核對節點；實機量測是以 `new_device` 臨時註冊完成的，開機套用 overlay 尚未在實機驗證。

## 驅動設計 / Driver design

```mermaid
flowchart LR
    A[BH1750FVI] <-->|J12 I²C 0x23 / 0x5c| B[Tegra I2C8 控制器]
    B <-->|Linux i2c-7| C[bh1750_course.ko]
    C -->|IIO_LIGHT| D[IIO sysfs raw 與 scale]
    D --> E[bh1750_read]
    E --> F[照度顯示與 CSV]
```

- **`bh1750_probe()`**：只接受位址 `0x23` 或 `0x5c`，檢查 adapter 支援 `I2C_FUNC_I2C`；送出 Power Down（`0x00`）確認感測器有回應；註冊 devres 清理動作；建立一條 `IIO_LIGHT` 通道（`in_illuminance_raw`、`in_illuminance_scale`）並以 `devm_iio_device_register()` 註冊，IIO 名稱為 `bh1750-course`。
- **`bh1750_measure()`**：依序送 Power On（`0x01`）、Reset Data（`0x07`）、MTreg = 69（`0x42`、`0x65`），再以 `0x20` 啟動一次 H-Resolution 量測；`msleep(180)` 等待最長轉換時間後讀回 2 bytes，組合為 `(high << 8) | low`。任一步驟失敗都會嘗試 Power Down 並回傳錯誤。
- **`bh1750_read_raw()`**：`IIO_CHAN_INFO_RAW` 在 mutex 保護下執行完整量測；`IIO_CHAN_INFO_SCALE` 回傳分數 `5/6`（MTreg = 69 時 1 count = 1/1.2 lux），sysfs 顯示 `0.833333333`。
- **照度換算**：`lux = raw × scale = raw × 5 / 6`，例如 raw 147 → 122.500 lx。
- **卸載**：devres 以相反順序釋放，先移除 IIO 節點，再對感測器送 Power Down。

## 實測結果 / Results

2026-11-18 於 Jetson 本機量測，三種光線條件各取 5 筆（間隔約 1 秒）：

| 光線條件 | Raw 範圍 | 照度範圍（lx） | 資料 |
| --- | ---: | ---: | --- |
| 一般室內光線 | 144–150 | 120.000–125.000 | [indoor.csv](records/indoor.csv) |
| 遮住感測器 | 2 | 1.667 | [covered.csv](records/covered.csv) |
| 手機手電筒照光 | 1742–1867 | 1451.667–1555.833 | [illuminated.csv](records/illuminated.csv) |

遮光後照度明顯下降、手電筒照射後明顯上升，驗證了驅動能反映相對光線變化；絕對照度精度仍需以校正過的照度計比對。

範例輸出：

```
$ ./bh1750_read -i 1000 -n 5 -o records/indoor.csv
2026-11-18T10:57:26+0800 raw=149 scale=0.833333333 lux=124.167
2026-11-18T10:57:27+0800 raw=150 scale=0.833333333 lux=125.000
2026-11-18T10:57:28+0800 raw=144 scale=0.833333333 lux=120.000
2026-11-18T10:57:29+0800 raw=146 scale=0.833333333 lux=121.667
2026-11-18T10:57:30+0800 raw=147 scale=0.833333333 lux=122.500
```

![IIO bind](records/screenshots/04-iio-bind.png)

| 驗證項目 | 結果 | 紀錄 |
| --- | --- | --- |
| 環境與 I²C 映射 | J12 Pin 3／5 對應 `/dev/i2c-7` | [01-environment.log](records/01-environment.log) |
| 編譯 | 模組、使用者程式、兩份 dtbo 皆編譯成功 | [02-build.log](records/02-build.log) |
| 原始 I²C | `0x23` 回 raw 147；當時 `0x5c` 無回應 | [03-i2c-baseline.log](records/03-i2c-baseline.log) |
| 驅動綁定 | `7-0023` 綁定 `bh1750_course`，IIO raw／scale 可讀 | [04-iio-bind.log](records/04-iio-bind.log) |
| 卸載與重新載入 | 刪除 client、卸載後讀值入口消失，重新載入後恢復 | [09-lifecycle.log](records/09-lifecycle.log) |
| 並行讀取 | 兩個程序同時讀取三輪共六次皆成功，mutex 使兩次量測序列化（每輪約 0.38 s） | [10-repeat.log](records/10-repeat.log) |
| DT overlay | 兩份 overlay 離線合併檢查通過 | [08-overlay.log](records/08-overlay.log) |

## 授權 / License

原始碼標示 `SPDX-License-Identifier: GPL-2.0-only`，核心模組以 `MODULE_LICENSE("GPL")` 宣告，因此本專案以 **GPL-2.0** 發佈，全文見 [COPYING](COPYING)。Linux v6.8 主線 `drivers/iio/light/bh1750.c`（Tomasz Duszynski）僅用於核對 IIO 設計與別名。

## Author

Anson Wang（王育荏）— National Taiwan Ocean University, CSIE
