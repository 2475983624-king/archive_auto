# archive_auto — 网盘下载自动解压工具

自动监听网盘下载目录,帮你把下载的一堆压缩包**自动去水印改名 + 递归解压 + 内容整理到统一目录**,全程不用手动点。

![Language](https://img.shields.io/badge/language-C%2B%2B20-blue)
![Platform](https://img.shields.io/badge/platform-Windows-green)
![License](https://img.shields.io/badge/license-MIT-orange)

---

## 为什么需要这个工具

经常从网盘下载资源的人应该深有体会:

- 下载下来的文件名末尾被加上 2 个汉字水印(`xxx.rar游戏`)
- 压缩包是套娃的(压缩包套压缩包,一层套一层)
- 资源带密码,每次解压要手动输
- 解压完一堆文件夹散得到处都是,想玩的游戏反而找不到

`archive_auto` 就是解决这些痛点的:**下载完自动处理,解压好的内容自动平铺到一个目录**,删掉原压缩包,一劳永逸。

---

## 功能特性

| 功能 | 说明 |
|---|---|
| 自动监听 | 后台监视网盘下载目录,新文件一到就处理 |
| 去水印改名 | 自动去掉文件名末尾的 2 个中文字符水印(`xxx.rar游戏` → `xxx.rar`) |
| 自动解压 | 调用 WinRAR,自动使用配置好的密码,无需手动干预 |
| 套娃递归解压 | 自动解开 N 层嵌套压缩包(rar / zip / 7z / iso / tar 等),直到只剩真正的内容 |
| 统一输出 | 所有解压结果平铺进同一个 `已解压的解压` 目录,不再有 `kr (1)` 这种垃圾子文件夹 |
| 自动清理 | 解压成功后自动删除原压缩包和中间垃圾,只留最终内容 |
| 稳定等待 | 检测到文件还在写入/被占用时会等待,不会解压半个文件 |
| 防卡死 | WinRAR 卡住超过 60 分钟自动终止,不会无限挂起 |
| 完整日志 | 每个文件的处理结果都记录在 UTF-8 日志里,可回溯 |

---

## 工作原理

```
网盘下载目录 (DownloadDir)
        │  实时监听 (ReadDirectoryChangesW)
        ▼
新文件 `xxx.rar游戏` 到达
        │
        ▼
① 等待文件稳定(不再写入)     ── 避免解压到一半的文件
        │
        ▼
② 去水印改名 → `xxx.rar`
        │
        ▼
③ WinRAR 解压(自动带密码)
        │
        ▼
④ 递归解开套娃压缩包(最多 10 层)
        │
        ▼
⑤ 内容平铺进 `已解压的解压`
        │
        ▼
⑥ 删除原压缩包 + 中间垃圾   ── 最终只留能直接打开玩的游戏
```

---

## 环境要求

- **系统**:Windows 10 / 11
- **依赖**:需要安装 [WinRAR](https://www.win-rar.com/)(默认路径 `C:\Program Files\WinRAR\WinRAR.exe`)

---

## 快速开始

### 1. 下载

从 [Releases](https://github.com/2475983624-king/archive_auto/releases) 下载 `archive_auto.exe`,放到任意目录。

### 2. 修改配置

同目录下打开 `config.ini`,把下载目录改成你自己的:

```ini
[Paths]
DownloadDir=C:\Users\Administrator\BaiduNetdiskDownload
```

> 首次运行会自动生成一个默认 `config.ini` 模板。

### 3. 运行

```bat
archive_auto.exe watch
```

然后就可以去干别的了。网盘每下完一个文件,它都会自动处理。

---

## 命令行用法

| 命令 | 说明 |
|---|---|
| `archive_auto.exe watch` | **后台监视模式(默认)**,持续监听下载目录 |
| `archive_auto.exe scan [dir]` | 手动扫描指定目录,一次性处理所有带水印的文件 |
| `archive_auto.exe extract <文件>` | 只处理单个文件 |
| `archive_auto.exe fix` | 清理旧版本留下的垃圾文件夹,重新整理到统一目录 |
| `archive_auto.exe help` | 显示帮助 |

---

## 配置说明 (`config.ini`)

| 配置项 | 默认值 | 说明 |
|---|---|---|
| `DownloadDir` | *(必改)* | 网盘下载目录,程序监视这个文件夹 |
| `OutputDir` | 下载目录\已解压的解压 | 解压输出目录,留空则用默认 |
| `WinRARPath` | `C:\Program Files\WinRAR\WinRAR.exe` | WinRAR 路径 |
| `Password` | 空 | 压缩包密码,没有密码可留空 |
| `Overwrite` | `1` | 解压时是否覆盖已存在的文件 |
| `DeleteArchiveAfterExtract` | `1` | 解压成功后是否删除原压缩包 |
| `LogFile` | `archive_auto.log` | 日志文件名(默认在 exe 同目录) |

---

## 从源码编译

环境:MinGW-w64 / WinLibs(`g++` 需支持 C++20)

```bash
g++ -std=c++20 -O2 -static -municode archive_auto.cpp -o archive_auto.exe
```

---

## 日志

所有操作都会写入 `archive_auto.log`(UTF-8 编码),格式:

```
[2026-08-07 21:47:00] found: xxx.rar游戏
[2026-08-07 21:47:01] renamed: xxx.rar游戏 -> xxx.rar
[2026-08-07 21:47:30] EXTRACTED OK: xxx.rar -> C:\...\已解压的解压
```

可以用 VS Code 等支持 UTF-8 的编辑器打开查看。

---

## 常见问题

**Q:提示 "DownloadDir does not exist"?**
A:检查 `config.ini` 里的 `DownloadDir` 路径是否正确。

**Q:有些压缩包没解开?**
A:解压失败的文件会移到输出目录下的 `_提取失败` 文件夹,可以在日志里看具体失败原因(通常是密码错误)。

**Q:程序占着窗口不舒服?**
A:把 exe 加入计划任务开机自启,或最小化运行即可。日志能告诉你它处理了什么。

**Q:可以同时处理多个文件吗?**
A:当前是单文件串行处理,为的是避免多个 WinRAR 同时解压互相冲突。

---

## 免责声明

本工具仅用于**个人自动化处理**。请只对你有权处理的内容使用本工具,尊重原作者的版权与劳动成果。因使用本工具产生的任何问题,作者不承担相关责任。

---

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。

## 致谢

- 解压功能依赖 [WinRAR](https://www.win-rar.com/) 命令行工具
- 构建工具链:MinGW-w64 / WinLibs
