# 协议栈实时监控

按基础实验的方法设置 veth，编译协议栈。Linux 运行环境需要 Python 3 和 Tkinter。

```sh
NET_LAB_MONITOR=/tmp/net-lab-events.tsv ./build/tcp_server
```

在另一个终端运行：

```sh
python3 tools/monitor.py /tmp/net-lab-events.tsv
```

从客户端建立 TCP 连接、发送回显内容，并关闭连接。也可以分别监控 `udp_server` 和 `web_server`，每个进程使用自己的事件文件。

- 每行记录时间戳、协议层、事件类型和说明。协议栈写入后会刷新文件，界面每 250 毫秒读取新事件。
- 收发占比以所有协议层的收发事件为分母。同一个帧可能经过多个协议层，因此每层的计数用于观察协议处理步骤。
- TCP 活跃连接数从握手结束时开始计入，收到最后一个 ACK、收到 RST 或关闭监听端口后扣除。
- 以太网速率用每秒帧计数表示。其余各层的发送计数记录该层交付给下一层的报文，因此地址查询、分片等会使各层的计数不同。
