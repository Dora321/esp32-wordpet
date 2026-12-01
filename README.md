# 词宠 WordPet v3.0 — ESP32 小喵掌机背单词 × 像素电子宠物

为**学而思 ESP32 小喵掌机**（ESP32-D0WD + GD32F3x0 USB 协处理器 + ST7735 160×128 彩屏）打造的背单词与电子宠物深度结合完整固件。背词即养宠，进化绑定长期记忆，支持电脑 USB WebSerial、手机 Wi-Fi 家长模式、整机 `.wpb` 一键备份/还原与 ESP-NOW 双机联机！

- **在线伴侣页（GitHub Pages · USB-C WebSerial）**：`https://dora321.github.io/esp32-wordpet/`

---

## 核心特性（v2.0 P0 + v2.5 P1 + v3.0 P2 完整版）

### 学习与记忆系统
- **Leitner 7 盒长期记忆引擎**：复习间隔 `{1, 2, 4, 7, 14, 30, 60}` 学习日，Box 3→4 产出题门控，防开关机刷学习日。
- **600 词 A–Z 均衡词库 + 34,942 词真题书架（`.wpk` 3 槽位）**：100% 同词性干扰项（99.8% 长度差 ≤2、87.2% 同首字母）；在线伴侣页内置 **9 大系列 · 39 册 · 34,942 词**（小学 / 中考 / 高考 3500 / 四级 / 六级 / 考研 / 雅思 / 托福 / 程序员），每册 A–Z 均衡分册，一键刷入掌机 LittleFS `/packs/p1..3.wpk` 三个自定义槽位。
- **全量 GB2312 12×12 压缩点阵字库**：内置全部 6,763 个 GB2312 一二级汉字 + 标点（共 6,784 字，18B/字，总占 135KB PROGMEM，逐像素零裁切），导入任意中文词库均不缺字。
- **五大题型与挑战模式**：
  - **十字一键直选**：英→中 / 中→英 / 混淆缺字母（上下全宽 + 左右双行智能槽位，40ms 十字防串键 + 250ms 新题锁 + A 键无惩罚「不会」）。
  - **60 秒快判冲刺**：左不对 / 右正确高速连击。
  - **3 段音节拼词**：音节切分拼写完整英文词。

### 养宠深度与硬件互动
- **3 分支四阶段进化**：进化只看长期记忆词盒数（Box 3/4/5），二阶起按学习习惯自动分化为 **学霸喵（高正确率/+升级经验）**、**闪电喵（快答/12秒狂热）**、**坚持喵（高学习日/减饱食衰减）**。
- **程序化像素「词怪」与词怪图鉴**：单词哈希生成独一无二的对称像素词怪，驯服后收录进图鉴可随时翻阅。
- **7 日「遗忘魔王」Boss 战（物理光感躲闪）**：每周学习日由高频错词组成 5 血 Boss；Boss 蓄力攻击时，**用手捂住板载光照传感器（GPIO 36）骤降 ≥35% 即可触发完美护盾躲避**！击败掉落黄金宝箱（可开出限定家具或鱼干）。
- **零羞耻「纸箱救援战」**：宠物永不死亡；逾期词 ≥15 个或跨 3 天未见时小喵躲进纸箱，打赢 3 个真实逾期词的救援战即可团聚领回归礼。
- **房间装扮 & 节日活动 & 近黑星空屏保**：可购置并摆放木书架、猫爬架、暖台灯（夜晚发光）、游鱼小鱼缸；对时后自动触发元旦/春节/儿童节/中秋/圣诞横幅；闲置 90 秒自动切入 5fps 近黑星空屏保（避免 TN 屏 `SLPIN` 发白，保持主频稳定不断连）。

### 备份、同步与双机联机
- **板载双备份原子存档**：NVS `wp2` 双代际乒乓快照 + LittleFS 4 槽位独立词盒进度 `/state/p0..p3.bin` & `.bak`（切词书互不覆盖，关机重启自动保留当前词书）+ 365 天循环学习日志 `/log/days.bin`。
- **双通道统一伴侣页（WebSerial + Wi-Fi SoftAP 家长模式）**：
  - 电脑插 USB-C 打开 GitHub Pages（Chrome/Edge），或手机连接掌机按需热点 `WordPet-XXXX` 访问 `http://192.168.4.1`（页面 Gzip 17KB 内置在 Flash 中，零外网依赖）。
  - 支持 **一键对时、Leitner 词盒看板、薄弱词与 CSV 报表导出、浏览器内编译导入 `.wpk` 自定义词库**，以及 **整机存档一键备份 (`.wpb`) & 一键还原**（CRC32 分块校验）。
- **ESP-NOW 双机无线联机**：免路由器零配对，支持 5 题同屏抢答对战与宠物串门赠礼。

---

## 硬件引脚定义（学而思 ESP32 小喵掌机）

| 功能 | ESP32 GPIO | 备注 |
| :--- | :---: | :--- |
| 上 / 右 / 下 / 左 | `2 / 35 / 13 / 27` | `35` 外部上拉仅输入，其余 `INPUT_PULLUP` |
| A 键 / B 键 | `34 / 12` | `34` 外部上拉仅输入，`12` 为 Strapping 引脚 |
| TFT ST7735 | `SCK=18, MOSI=23, CS=5, DC=4, RES=19` | 160×128 RGB565，`MADCTL=0x68`，`INVOFF` |
| 无源蜂鸣器 | `GPIO 14` | LEDC PWM 五声音阶连击与 8-bit 音效 |
| 光照 / 温度传感器 | `GPIO 36` / `GPIO 39` | ADC1 仅输入（日夜切换 + Boss 遮光躲闪 + 室温） |

## 按键操作速查

| 页面 | `方向键` | `A` 键 | `B` 键 |
| :--- | :--- | :--- | :--- |
| **主界面** | 左/右切底部标签（远征或救援 / 闪卡 / 商店 / 图鉴） | 进入功能 | 直达「玩法与设置」菜单（第 1 项音效开关，第 2 项一键切换词书） |
| **答题 / 魔王 / 救援** | 上/右/下/左 **一键直选对应卡片** | **不会**（无惩罚看答案） | 退出并存档 |
| **60秒快判 / 音节拼词** | 快判：左不对/右对；音节：左上右依次拼词 | 音节模式：撤销上一步 | 返回主界面 |
| **商店（零食 / 装扮）** | 左/右切零食或家具；上/下选条目 | 购买 / 喂食 / 摆放切换 | 返回主界面 |
| **图鉴与联机中心** | 左/右翻 3 页（成长词盒 / 词怪图鉴 / 玩法联机设置）；上/下选条目 | 进入玩法 / 开热点 / 联机 / 切音效；末项长按 1.5s 清空存档 | 返回主界面 |

## 目录结构

```text
├── WordPet/
│   ├── WordPet.ino           # v3.0 完整主程序与全页面状态机
│   ├── wordpet_engine.h      # Leitner 7 盒引擎、学习日推进、远征与槽位算法
│   ├── gameplay_v3.h         # 3 分支进化、纸箱救援、7 日 Boss、快判/音节、装饰/图鉴/节日/日志
│   ├── storage_v2.h          # NVS + LittleFS 双备份 CRC32 原子存储与 v1 迁移
│   ├── backup_v3.h           # 整机存档 .wpb (WPB1) 序列化、反序列化与 CRC32 校验
│   ├── vocab_data.h          # 自动生成的 600 词 A–Z 均衡词库
│   ├── vocab_pack.h          # 内置词库与 LittleFS 动态 .wpk 词包管理器
│   ├── cn_font12.h           # 全量 6,784 字 GB2312 12x12 压缩点阵字库
│   ├── display_st7735.h      # ST7735 160x128 RGB565 全帧缓冲与双行 UTF-8 渲染
│   ├── sprites.h / sprites_v3.h # 四阶段 + 三分支宠物、家具、纸箱、Boss、节日与来访像素美术
│   ├── monsters.h / juice.h  # 程序化词怪、顿帧/震屏/飘字/抛物线接鱼与星空屏保
│   ├── input_v2.h / sound.h  # 40ms 十字防串键 + 250ms 输入锁 + 五声音阶音效
│   ├── companion_proto.h     # WebSerial / HTTP 双通道统一 JSON 协议与 .wpb/.wpk 传输
│   ├── wifi_portal.h         # 按需 Wi-Fi SoftAP 家长模式与 Captive Portal
│   ├── espnow_multi.h        # ESP-NOW 双机抢答对战与宠物串门
│   └── companion_web_gz.h    # Gzip 压缩内嵌伴侣页（由 tools/pack_web.py 生成）
├── docs/
│   └── index.html            # GitHub Pages & SoftAP 共用的零依赖双通道伴侣网页
├── tools/
│   ├── gen_assets.py / verify_vocab.py     # 600 词库生成与质检
│   ├── gen_gb2312_font.py / verify_gb2312.py # 全量 GB2312 12x12 字库生成与逐像素校验
│   └── pack_web.py           # 伴侣网页 Gzip 打包脚本
└── tests/
    ├── test_engine.cpp       # 核心引擎与存储单测（9 组）
    ├── test_gameplay_v3.cpp  # v3 玩法、Boss、音节、节日与日志单测（7 组）
    └── test_backup.cpp       # .wpb 整机备份/还原与防篡改单测
```

## 测试、编译与烧录

环境要求：ESP32 Arduino Core `3.x`（测试于 `esp32:esp32 3.3.11`，默认 4MB 分区表）、Python 3 + Pillow、MinGW `g++`。

```bash
# 1. 校验 600 词库与全量 GB2312 字库、打包伴侣网页
py tools/verify_vocab.py
py tools/verify_gb2312.py
py tools/pack_web.py

# 2. 运行全部主机 C++17 单元测试
g++ -std=c++17 -Wall -Wextra -IWordPet tests/test_engine.cpp -o tests/t1.exe && ./tests/t1.exe
g++ -std=c++17 -Wall -Wextra -IWordPet tests/test_gameplay_v3.cpp -o tests/t2.exe && ./tests/t2.exe
g++ -std=c++17 -Wall -Wextra -IWordPet tests/test_backup.cpp -o tests/t3.exe && ./tests/t3.exe

# 3. 编译并烧录到掌机（将 COM12 替换为你的串口）
arduino-cli compile --fqbn esp32:esp32:esp32 --output-dir build WordPet
arduino-cli upload --fqbn esp32:esp32:esp32 -p COM12 --input-dir build WordPet
```
