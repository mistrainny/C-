# C-
便捷的Windows网络编程头文件：internet.h
# internet.h

Windows Winsock 的 C++ 轻量封装，减少原始 socket 样板代码，提供更直观的 API 和 RAII 生命周期管理。

> 仅支持 Windows（Winsock2），使用 MSVC 编译。

## 特性

- RAII 管理 `SOCKET`，析构自动 `closesocket`
- 异常统一：`net::NetError`，带 WSA 错误码
- 直观别名：`net::IPv4` / `net::IPv6` / `net::Readable` 等，不用直接记 `AF_INET`、`POLLRDNORM`
- 默认 IPv4，工厂函数直接 `tcp_server()` / `tcp_client()` / `udp_socket()`
- 支持 IPv4 / IPv6 地址解析与绑定（基于 `getaddrinfo`）
- 阻塞与非阻塞连接
- `send_all` / `recv` / `recv_all`
- `Poller` 封装 `WSAPoll`，单线程多路复用
- 常用选项链式调用：`reuse_addr`、`no_delay`、`timeout`、`keepalive`、`nonblocking`
- 自动初始化/清理 Winsock（全局 RAII，无需手写 `WSAStartup`）

## 环境要求

- Windows 10/11
- Visual Studio（MSVC）
- 头文件已 `#pragma comment(lib, "ws2_32.lib")`，无需手动链接

## 使用

把 `internet.h` 放进项目，包含即可：

```cpp
#include "internet.h"
