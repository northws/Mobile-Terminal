# Android 与 Linux 后端通信

## 终端帧与命令块

每个标签启动独立的 tawcroot 进程及 Warp 后端。通过标准输入与标准输出通信，标准错误用于进程诊断。Bash 及其子进程使用后端创建的 PTY。

每条消息由四字节无符号大端长度、一字节类型和消息体构成。长度包含类型字节，取值为 1 到 262144。类型 0 为 UTF-8 JSON，类型 1 为原始 PTY 字节。接收端按长度读取，允许消息拆成多次读取。

| 方向 | 类型 | 内容 |
|---|---|---|
| 后端 → Android | `hello` | `version` 等于 2，且为第一条消息。可选的 `directory_fallback` 为 `true` 时表示快捷方式的工作目录不可用，Bash 已改从主目录启动 |
| 后端 → Android | `prompt` | `directory` 是下一条命令的工作目录，Bash 完成提示符绘制后发送 |
| 后端 → Android | `started` | `command` 来自 Warp Bash preexec 事件 |
| 后端 → Android | `output` | `text`、`foreground`（可空的 RGB 整数）、`bold` |
| 后端 → Android | `line_edit` | `operation` 为 `column`（从 0 起的 `column` 字段）、`backspace`、`clear_right`、`clear_left` 或 `clear_all`，只影响命令块当前行 |
| 后端 → Android | `status_line` | `text` 是当前命令独立状态行的快照，`null` 表示清除。它不写入命令块或复制输出 |
| 后端 → Android | `finished` | `code` 为交互命令退出码 |
| 后端 → Android | `screen` | `alternate` 更新全屏终端状态 |
| 后端 → Android | `exit` | `code` 为 shell 的退出状态 |
| Android → 后端 | `resize` | `rows`、`columns` 用于 PTY 窗口大小 |
| Android → 后端 | `close` | 当前标签请求关闭会话 |
| 双向 | 原始字节 | 后端发送 PTY 原始输出以绘制终端，Android 发送键入、粘贴、终端回复 |

Warp 解析器读取整条 PTY 输出流并验证 Bash 会话标识。复制命令时优先使用 Android 编辑框提交的完整内容，保留多行、管道和引用。命令块中保留前景色与粗体，终端网格通过 Termux 渲染光标与备用屏幕。标准输入关闭或收到 `close` 时请求结束当前 Bash 会话。

命令块事件层暂存普通回车（CR）。同一批内紧邻的 CRLF 合并为 `output` 中的换行。遇到其他动作或到达本次 `send_events` 边界时，先提交独立回车 `line_edit(column=0)`。跨批 CR 和 LF 分别生效。协议版本仍为 2，PTY 原始字节不变。

`column` 按从零开始的显示列定位。Android 根据 Termux `WcWidth` 计算宽度，宽字符占两列，零宽组合符跟随主体，制表符前进到下一个八列制表位。纯追加保留 HT。回车或定位后，HT 只移动光标，保留跨过的字形及颜色，直到写入时才补足行尾空格。连续改写复用当前行，简单单列字形只重建最早变动列起的后缀。复杂行重建整行，换行、恢复追加或封存命令块时释放编辑缓存。换行结束当前行。当前行刷新会保留先前已完成的输出行。APT 等程序设置滚动区域并保留最后一行时，对该行的绘制显示为一条临时状态，光标恢复后继续记录正常输出。完整的 VT 光标和屏幕操作由终端网格处理。

## UML 视频会话交接

`UMV1` 首包是六个大端 32 位字，依次为魔数、模式、宽、高、帧率和比特率。成功应答保留编解码器名称长度与名称。`0xffffffff` 表示通道在用，`0xfffffffe` 表示清理未结束，均无后续名称。旧客户将两者作为超长名称拒绝。宿主最多接收四个连接，模式 7 和模式 1–6 各持有一个独立名额。活动连接有 80 ms 的 EOF 检测宽限。流在写 EOS 结束标记之前或异常退出清理时进入关闭状态，直到释放编解码器、纹理和显示资源才允许接替。等待关闭最多 2,700 ms。关闭服务唤醒等待者。新 Chromium 在清理超时时等待 30 ms 后仅重试一次，临时忙碌不会触发同一名额的模式 4 握手。

## UML Vulkan 映射同步

新 ICD 仅在双方都支持 `UML_MAP_DELTA_BIT` 和 `UML_MAP_RANGE_BIT` 时使用 `MAP_DELTA` 建立大映射。旧宿主或启用 `UML_VK_LEGACY_MAP` 时回退到 `MAP`。自动差量同步继续合并同页不相交的改动。

对于非一致内存的显式操作，`vkFlushMappedMemoryRanges` 按指定范围从客体覆盖宿主，`vkInvalidateMappedMemoryRanges` 从宿主覆盖客体。差量映射使用 `UPLOAD_RANGE` 和 `DOWNLOAD_RANGE`，每块最多 8 MiB，同时更新两端快照。即使写回值与旧快照相同也传送。传统映射用 `UPLOAD` 和 `DOWNLOAD` 传送指定范围。
