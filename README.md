# 26Fall-CN-Lab

哈尔滨工业大学（深圳）2026 秋季计算机网络实验。

| 实验 | 内容 | 状态 |
| --- | --- | --- |
| Lab 2 | 以太网帧收发、首部处理、最小帧填充 | 完成 |
| Lab 3 | ARP 请求、响应与待发报文缓存 | 完成 |
| Lab 5 | IPv4 收发、校验和、发送分片 | 完成 |
| Lab 6 | ICMP 回显、协议与端口不可达 | 完成 |
| Lab 7 | UDP 收发、校验和与在线回显 | 完成 |
| Lab 9 | TCP 连接与回显、HTTP 静态资源与 404 响应 | 完成 |

协议实现位于 [`net-lab/src/`](net-lab/src/)，HTTP 服务位于 [`net-lab/app/web_server.c`](net-lab/app/web_server.c)。课程组件测试使用固定输入。

## 实验环境

使用 [Docker 环境](docker/compose.yaml)：Ubuntu 22.04、GCC、CMake、libpcap、GDB、tcpdump/tshark。源码挂载到容器内的 `/app`。

首次启动（宿主机需已安装 Docker 和 Compose）：

```sh
cd docker
printf 'LAB_UID=%s\nLAB_GID=%s\n' "$(id -u)" "$(id -g)" > .env
docker compose up -d --build
docker compose exec lab bash
```

## 快速运行

在容器的 `/app` 中执行：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j2
ctest --test-dir build --output-on-failure
python3 tools/verify_pcaps.py eth_in eth_out arp_test ip_test icmp_test udp_test
```

在线测试时在容器内运行 `setup-net-lab`，随后从 `veth1` 的地址访问协议栈 `192.168.254.2`。UDP 和 TCP 回显端口为 `60000`，HTTP 端口为 `80`。

## 材料与提交

- [离线指导书](comp-network-guide/index.html) / [全量目录](comp-network-guide/mirror-catalog.html)，更新工具为 [`tools/mirror_network_guide.py`](tools/mirror_network_guide.py)。
- 协议代码提交后，在仓库根目录执行 `python3 tools/export_lab_patch.py`，生成相对课程初始版本的 `private/submissions/commit.patch`。
- 报告覆盖七项协议，报告、截图、日志、抓包与提交补丁保存在 Git 忽略的 `private/`。
