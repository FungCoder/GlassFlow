# 调研与实现决策

日期：2026-11-13。新建项目，可见范围为目标目录及本机工具链；没有既有 GlassFlow 代码或调用方。

## 需求与影响边界

真实需求：低占用桌面网速窗、应用排行、自由放置、可切换置顶、登录自启动、玻璃风格。
界面→快照→后台采样器；采样器组合网卡计数和 ETW 事件。持久化、启动项与 UI 分离。
位置及外观仅保存到当前用户注册表，不生成配置目录或文件；错误仅输出到 Windows 调试通道。
正式版移除预览和诊断文件导出功能，开发工具单独编译。MIT 许可及来源说明嵌入正式 EXE。
右键菜单分为窗口操作、外观与网卡、启动与采集、诊断与退出；移除菜单署名，保留面板底部单行署名。
采集失败必须显示不可用，不能伪装为零流量。计数回退、网卡切换、睡眠恢复重新建立基线。

## 复用

- Microsoft krabsetw：https://github.com/microsoft/krabsetw，MIT。复用原始头文件处理 ETW 会话、回调分派、TDH schema 解析和清理；不修改上游。
- Windows GetIfTable2 / MIB_IF_ROW2：网卡累计字节，不枚举 TCP 连接估算速度。
- Win32、Direct2D、DirectWrite、DWM：使用系统渲染和背景效果，无 WebView、Python 或 .NET 运行时依赖。
- Windows Task Scheduler COM API：用户主动启用的高级启动项；HKCU Run：普通登录启动。

## 已核实的主资料

- https://learn.microsoft.com/en-us/windows/win32/api/netioapi/nf-netioapi-getiftable2
- https://learn.microsoft.com/en-us/windows/win32/api/netioapi/ns-netioapi-mib_if_row2
- https://learn.microsoft.com/en-us/windows/win32/etw/tcpip-typegroup1
- https://learn.microsoft.com/en-us/windows/win32/etw/udpip-typegroup1
- https://learn.microsoft.com/en-us/windows/win32/api/evntrace/nf-evntrace-starttracew
- https://learn.microsoft.com/en-us/windows/win32/api/dwmapi/ne-dwmapi-dwm_systembackdrop_type
- https://learn.microsoft.com/en-us/windows/win32/taskschd/security-contexts-for-running-tasks

## 统计口径

总速度默认仅汇总已连接物理接口，避免将 VPN/虚拟交换机与底层接口双计；提供单网卡与全部接口选择。
ETW 按全系统 TCP/UDP IPv4/IPv6 send/receive 事件累计，按可执行文件完整路径分组。
不重复计算 retransmit 事件；ETW 应用流量与网卡字节不保证相等。VPN、代理、回环和协议开销影响归属。
ETW 启动需要管理员权限。普通模式可独立运行并显示总速度；应用排行有明确授权入口。

## 视觉

根据用户最新截图反馈收敛为 84×44 DIP 上下两行小窗，上传在上、下载在下；不显示标题或曲线。
面板 280×352 DIP，各显示前三名；琥珀色上传、薄荷绿下载，去掉占比条和大号数字。
每行按文字实际宽度将箭头、速度和单位整体居中；底部署名改为单行 9 DIP 小字，统一可点击区域。
用户实机反馈显示系统背景与独立区域裁剪仍会露出方形底板。最终采用 WS_EX_LAYERED + UpdateLayeredWindow 的逐像素 alpha。
复用现有 Direct2D/WIC 绘制代码；缓存每个窗口的 WIC 画布和 DIB，仅改变尺寸时重新分配。
圆角半径统一定义，小窗 10 DIP、面板 15 DIP；四角 alpha 为零，不再叠加矩形系统背景。
面板底部包含“风之翼灵'Blog / www.fungj.com”链接。
参考 Apple Liquid Glass 的柔和渐变和边缘高光。使用约 76% 基础不透明度的小窗色层、渐变边缘和内沿。
文字保持不透明；面板色层稍厚以便阅读。当前不包含背景模糊，不声称实现苹果系统专有折射。
参考：https://developer.apple.com/design/human-interface-guidelines/materials
展开和收起直接切换显示，避免混用分层窗口两种不兼容的 alpha API。紧凑窗与排行独立窗口，展开不改变拖动锚点。
右键及托盘提供所有操作；双击也能固定展开，支持键盘菜单、Esc 收起。
