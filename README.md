# UV-K5 V1 救援与自动应答信标定制固件（uv-k5-sos-firmware）

<img src="images/radio_picture.jpg" width="260" align="right"/>

本仓库基于开源项目 [kamilsss655/uv-k5-firmware-custom](https://github.com/kamilsss655/uv-k5-firmware-custom)（衍生自 Egzumer / OneOfEleven / DualTachyon）定制，**仅适用于泉盛 UV-K5 / UV-K5(8) / UV-K6 V1（`DP32G030` 主控）**。

> [!IMPORTANT]
> 预编译固件请直接前往 [Releases](https://github.com/xiangtailiang/uv-k5-sos-firmware/releases) 下载（提供 `firmware.bin` 与 `firmware.packed.bin`）。

---

## 核心特色

### 1. SOS 灾难救援信标模式（`ENABLE_SOS_BEACON`）
- **标准摩斯电码间歇呼救**：循环发射标准 `SOS`（`... --- ...` × 2 遍，800 Hz 单音，约 5.8 秒/次），发射时自动静音麦克风；
- **省电续航与双向监听**：发射间隔期间自动切回 **RX 接收监听** 并允许省电休眠，既保护功放不发热、最大化续航，也能第一时间听见救援人员呼叫；
- **信道礼让机制**：若检测到当前信道正在收到信号（如救援人员正在喊话），信标会自动延后发射，绝不压制对方语音；
- **手电筒同步闪烁 SOS**：支持在主菜单或救援界面内一键实时开关；
- **独立直观界面**：实时显示发射频点、发射次数、下次发射倒计时、间隔与手电筒状态。

### 2. 带背景音监听的自动应答信标（`ENABLE_RXTX_BEACON`，状态栏 `RXTX`）
- **手动进入待命，重启不留隐患**：需目标机提前手动开启进入 `RXTX` 待命，关机重启自动恢复普通模式；进入前自动校验当前信道发射合法性（频段 / FM 模式 / `RxOffs` / 电量）；
- **精准触发与半双工防互顶**：另一台对讲机在同频（以及匹配 RX 亚音，若已设置）发射持续 **≥ 400ms** 触发；目标机等待对方松开 PTT 并延迟 **400ms** 切收缓冲后，自动切入发射状态并打开麦克风实时回传周围环境音；
- **回传时长可配 & 防自激循环**：单次回传时长支持 `15s` / `30s`（默认）/ `60s` / `TOT`，结束后静默停发并进入 **1.5s 冷却期** 返回待命，支持重复触发；
- **静默防误触设计**：待命与收发全程静音目标机喇叭、禁用 Roger 尾音与 DTMF 侧音、收发不主动亮背光；自动隔离 VOX / 双守候 / 扫描 / FM 并锁定当前主信道，屏蔽除 `EXIT` 外的所有按键，待命期间支持正常省电休眠；
- **状态栏 `RXTX` 常驻标识**：状态栏中段独立显示紧凑 `RXTX` 图标，不遮挡左侧 `PS`/`R`/`T` 与右侧电压/电量显示。

### 3. 保留的增强功能与裁剪项
- **完整保留**：
  - **增强版频谱分析仪（`F + 5`）**：支持信道名显示、**4.5 倍速信道扫描**（200 信道约 4 秒）、频谱峰值一键拷入 VFO；
  - **FM 调频广播**（`F + 0`）；
  - **AM 航空波段 AGC 优化**（无爆音，接收更清晰）与宽频接收（`ENABLE_WIDE_RX`）；
  - **VOX 声控发射**（改进灵敏度与可调延迟 `VoxDel`）、**RSSI 信号条**、**Mic 音频电平条**、开机密码锁、单键信道拷贝至 VFO（`F + 1`）、可调静噪尾音（`SqTone`）、上变频偏移（`RxOffs`）。
- **为腾出 60 KB Flash 空间所裁剪**：
  - 关闭 `ENABLE_ENCRYPTION`（加密）、`ENABLE_MESSENGER`（短信/Mesh）与 `ENABLE_AIRCOPY`（无线对拷）。

---

## 快捷操作一览

### SOS 救援信标模式
| 操作 | 说明 |
| --- | --- |
| 主屏 **短按 `F` → 长按 `9`**（约 0.5–1 秒） | 进入 `SOS BEACON` 界面（2 秒缓冲后首次发射；直接长按 `9` 或 `F + 短按 9` 仍保留原 `1 Call` 功能） |
| **`0`** 或 侧键 **`FN1`** | 实时切换手电筒同步闪烁 SOS（`LED:ON` / `LED:OFF`，自动保存） |
| **`▲` / `▼`** | 实时切换发射间隔（`30s` / `60s` / `120s`，默认 `60s`，自动保存） |
| **`M`（MENU）** | 立即触发一次 SOS 发射（便于假负载测试） |
| **`EXIT`** 或 **`PTT`** | 立即停发、关闭手电筒并退出救援模式 |

### RXTX 自动应答监听信标模式
| 操作 | 说明 |
| --- | --- |
| 主屏 **短按 `F` → 长按 `8`**（约 0.5 秒） | 进入 `RXTX` 待命模式，状态栏显示 `RXTX`（直接长按 `8` 或 `F + 短按 8` 仍保留原倒频功能） |
| 另一台同频（+ 匹配亚音）按住 PTT 约 0.5–1 秒后松手 | 目标机约 0.4 秒后自动开麦回传环境音，结束后自动返回待命 |
| **`EXIT`** | 立即停发、恢复原双守候 / VOX 状态并退出（息屏时亦只需按一次 `EXIT`） |

### 新增主菜单配置项
以下配置共同保存在 EEPROM 空闲字节 `0x0EAA`，不破坏原有信道与出厂校准数据：

| 菜单项 | 可选项 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `SOSLED` | `OFF` / `ON` | `ON` | SOS 模式下手电筒同步闪烁默认开关 |
| `SOSInt` | `30 sec` / `60 sec` / `120 sec` | `60 sec` | SOS 发射间隔 |
| `RXTXTm` | `15 sec` / `30 sec` / `60 sec` / `TOT` | `30 sec` | RXTX 每次被触发后的自动回传时长 |

---

## 刷机与编译

### 固件体积（v1.1-sos）
- `firmware.bin`：**59,024 字节**（60 KB 上限下剩余 2,416 字节，适用于 `K5K1 Prog` / 命令行 `k5prog`）
- `firmware.packed.bin`：**59,042 字节**（适用于 `K5K1 Prog` / 官方升级软件 / 网页刷机工具）

### 本地编译
需安装 `arm-none-eabi-gcc` 工具链与 Python 3：
```bash
make clean && make
```
或使用 Docker 编译：
```bash
make docker
```

> [!WARNING]
> 1. 刷机前请务必备份原机出厂校准数据（macOS 推荐使用 `K5K1 Prog`）。
> 2. 首次刷入后请进菜单确认 **`RxOffs` 为 `0`**，避免读取到旧 EEPROM 中的随机偏移导致无法发射或频偏。
> 3. 请严格遵守当地无线电管理法规：日常测试请接假负载或在合规频段低功率短测，切勿在非紧急场合对外发射 `SOS` 信号，切勿将自动应答监听功能用于侵犯他人隐私等违法用途。使用者须自行承担刷机与使用风险。

---

## 致谢与许可

感谢原版与上游开源作者的杰出工作：
- [kamilsss655](https://github.com/kamilsss655/uv-k5-firmware-custom)
- [egzumer](https://github.com/egzumer/uv-k5-firmware-custom)
- [OneOfEleven](https://github.com/OneOfEleven)
- [DualTachyon](https://github.com/DualTachyon)
- [fagci](https://github.com/fagci)

本项目遵循 [Apache License 2.0](./LICENSE) 开源协议。
