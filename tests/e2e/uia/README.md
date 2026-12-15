# Windows UIA 合成测试

[接口说明](../../../endpoints/windows/host/uia/README.md)列出权限、输入和受保护内容的限制。下面的片段适用于现有 C++20 工程。已有同名目标时只引用缺少的条目。

```cmake
add_executable(uia_request_test tests/e2e/uia/request_test.cpp)
add_test(NAME uia_request_policy COMMAND uia_request_test)
if(WIN32)
  set(uia_sources endpoints/windows/host/uia/uia.cpp
                  endpoints/windows/host/uia/provider.cpp)
  target_sources(ZephpaneHost PRIVATE ${uia_sources})
  target_link_libraries(ZephpaneHost PRIVATE uiautomationcore bcrypt oleaut32)
  add_executable(uia_test tests/e2e/uia/uia_test.cpp ${uia_sources})
  target_compile_options(uia_request_test PRIVATE /utf-8)
  target_compile_options(uia_test PRIVATE /utf-8 /bigobj)
  target_compile_definitions(uia_test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(uia_test PRIVATE windowsapp ole32 oleaut32 user32 gdi32 dwmapi bcrypt advapi32 uiautomationcore)
  add_test(NAME uia_host_contract COMMAND uia_test)
endif()
```

### 可移植契约

从仓库根目录运行。覆盖动作白名单、逐项权限、查询筛选、上下限、令牌格式和 UTF-16。此项不需要 Windows 或图形桌面。

```sh
clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined tests/e2e/uia/request_test.cpp -o build/uia_request_test
./build/uia_request_test
```

### Windows 主机

从已配置 MSVC 和 Windows SDK 的 x64 开发者命令提示符运行。下面的独立构建不加载 WebRTC。无参数执行仅验证请求结构和前置拒绝，可以在非交互环境运行。

```bat
if not exist build\uia mkdir build\uia
pushd build\uia
cl /nologo /std:c++20 /EHsc /utf-8 /bigobj /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN ..\..\tests\e2e\uia\uia_test.cpp ..\..\endpoints\windows\host\uia\uia.cpp ..\..\endpoints\windows\host\uia\provider.cpp /Fe:uia_test.exe /link windowsapp.lib ole32.lib oleaut32.lib user32.lib gdi32.lib dwmapi.lib bcrypt.lib advapi32.lib uiautomationcore.lib
uia_test.exe
popd
```

### Windows 交互桌面

仅在已登录、未锁定且允许使用前台的测试会话，独立运行 `build\uia\uia_test.exe --live`。如果使用现有 CMake 构建，改用其输出目录下的 `uia_test.exe --live`。无需启动真实共享、打开私人文档或授予系统权限。请避免同时进行其他桌面操作。

程序创建一对同标题、同 PID 的独立顶层窗口，控件使用合成标记。测试自身维护消息泵，子进程采用与主机相同的匿名管道。测试结束销毁自建窗口。依次验证下列行为。

1. 树深度与数量、坐标边界、同进程其他窗口和隐藏控件排除、密码否决、错误 PID 和旧边框。
2. 拒绝错误授权代际、实例、几何、伪造元素和漂移控件，验证按钮单次调用、复选、列表选择和组合框展开与收起。
3. 仅在正确 Edit 获得焦点后写入中文，分别通过控件和 UIA 复读。只读查询按 `focused:true` 和角色筛选，确保不返回编辑值或动作。核对树遍历的 `limit` 和 `depth` 截断原因。检查带目标和按焦点查插入点，拒绝只读和动态密码框。
4. 以另一自建窗口遮挡和抢占焦点，最小化主窗，移除密码框后确认即使无检测风险仍然没有截图许可。仅对自建窗口尝试显示保护并恢复，系统不支持时单列。
5. 测试程序仅在自己的进程环境短暂设置延迟标识，让测试工作进程在读取请求前停顿。检查无排队、进行中撤权、5 秒超时、释放工作进程和正常重试。

返回码 0 且末行打印 `Synthetic Win32 UIA integration OK` 表示合成链完成。失败时只记录固定步骤、错误名或 HRESULT。合成结果不能代替两种视图、真实记事本、Edge、计算器、旧式应用或双机权限测试。

### 跨端合成窗口

如需从真实主机进程调用本模块，可在 Windows 交互桌面单独启动 `uia_test.exe --fixture` 或 `uia_test.exe --fixture-clear`。前者显示 `Zephpane UIA synthetic masked`，含模拟密码框。后者显示 `Zephpane UIA synthetic clear`，不创建该框。两者各自只创建一个可见窗口，不主动调用 UIA，三分钟后或关窗时退出。主机仍需按实际目录实例、设备和应用授权，不能仅凭标题认定窗口可信。

1. 精确选中本轮测试实例，以 `protection` 核对两种状态，检查普通查询与截图权限各自生效。
2. 通过 `find` 查找 `role=Button` 且 `name=Synthetic Invoke` 的按钮。召回并确认 Windows 前台后，各执行一次只读拒绝和准许调用。窗口进程的 `synthetic-invocations` 应合计只增加 1。
3. 查找唯一可见的普通 `Edit`，先 `focus` 再 `setValue` 写合成标记，用 `state` 复核。程序只输出变化次数，不打印编辑框正文。重新查询时禁止使用已过期令牌。
