# 发布约定

程序版本统一由 `CMakeLists.txt` 的 `project(GlassFlow VERSION ...)` 定义。
CMake 自动生成版本头文件、Windows VERSIONINFO 和应用清单；不要分别修改生成文件。

发布前运行 `scripts/build.ps1 -BuildOnly`，确认 CTest 和正式 EXE 的窗口 smoke 通过。
正式产物为 `build/bin/GlassFlow.exe`；文件版本和产品版本应与标签一致，Windows 清单版本多一位 `.0`。
开发工具、测试程序、构建目录、日志、配置和 PDB 均不作为发布附件。

源码提交到 `main`，使用 `v<版本号>` 的附注标签。发布页只附加一个 `GlassFlow.exe`，
在发布说明中记录 SHA-256。上传后应重新下载附件，确认版本和 SHA-256 与本地产物一致。
私有仓库发布时保持仓库私有属性不变。
