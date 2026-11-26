import argparse
from collections import Counter, deque
from pathlib import Path
import time
import tkinter as tk
from tkinter import ttk

LAYERS = ('Eth', 'ARP', 'IPv4', 'ICMP', 'UDP', 'TCP')
WINDOW_SECONDS = 30


class EventLog:
    def __init__(self, path):
        self.path = path
        self.position = 0
        self.file_id = None

    def read(self):
        if not self.path.exists():
            return []
        events = []
        with self.path.open(encoding='utf-8') as file:
            stat = self.path.stat()
            file_id = (stat.st_dev, stat.st_ino)
            if file_id != self.file_id or stat.st_size < self.position:
                self.file_id = file_id
                self.position = 0
            file.seek(self.position)
            while row := file.readline():
                if not row.endswith('\n'):
                    break
                self.position = file.tell()
                fields = row[:-1].split('\t')
                if len(fields) == 4 and fields[0].isdigit():
                    events.append((int(fields[0]), *fields[1:]))
        return events


class Monitor:
    def __init__(self, root, path):
        self.root = root
        self.source = EventLog(path)
        self.metrics = Counter()
        self.history = {}
        self.recent = deque(maxlen=6)
        self.last_event = None
        self.root.title('协议栈实时监控')
        self.root.geometry('1080x690')
        self.root.minsize(800, 580)
        self.root.configure(bg='#f3f5f8')

        container = ttk.Frame(root, padding=18)
        container.pack(fill='both', expand=True)
        ttk.Label(container, text='协议栈实时监控', font=('Sans', 22, 'bold')).pack(anchor='w')
        self.status = tk.StringVar(value='等待协议栈写入事件')
        ttk.Label(container, textvariable=self.status).pack(anchor='w', pady=(4, 10))

        self.connections = tk.StringVar()
        ttk.Label(container, textvariable=self.connections, font=('Sans', 13, 'bold')).pack(anchor='w')

        columns = ('layer', 'rx', 'tx', 'errors', 'share')
        self.table = ttk.Treeview(container, columns=columns, show='headings', height=len(LAYERS))
        for column, label in zip(columns, ('协议层', '接收', '发送', '错误', '收发占比')):
            self.table.heading(column, text=label)
            self.table.column(column, anchor='center', width=135)
        for layer in LAYERS:
            self.table.insert('', 'end', iid=layer, values=(layer, 0, 0, 0, '0.0%'))
        self.table.pack(fill='x', pady=10)

        ttk.Label(container, text='最近 30 秒的以太网帧速率（帧/秒）').pack(anchor='w')
        self.graph = tk.Canvas(container, bg='white', height=150, highlightthickness=0)
        self.graph.pack(fill='both', expand=True, pady=(5, 10))

        ttk.Label(container, text='最近的错误与 TCP 状态变化').pack(anchor='w')
        self.activity = tk.StringVar(value='暂无事件')
        ttk.Label(container, textvariable=self.activity, justify='left').pack(anchor='w', pady=4)
        self.refresh()

    def account(self, timestamp, layer, event, detail):
        if event == 'start':
            self.metrics.clear()
            self.history.clear()
            self.recent.clear()
        elif layer in LAYERS:
            self.metrics[layer, event] += 1
            if layer == 'Eth' and event in ('rx', 'tx'):
                self.history.setdefault(timestamp, Counter())[event] += 1
            if event in ('error', 'opened', 'closing', 'closed'):
                description = {'error': '错误', 'opened': '已建立',
                               'closing': '关闭中', 'closed': '已关闭'}[event]
                local_time = time.strftime('%H:%M:%S', time.localtime(timestamp))
                self.recent.appendleft(f'{local_time}  {layer}  {description}  {detail}'.rstrip())
        self.last_event = timestamp

    def update_graph(self, now):
        low = now - WINDOW_SECONDS + 1
        self.history = {timestamp: count for timestamp, count in self.history.items() if timestamp >= low}
        scale = max(1, *(max(count.values()) for count in self.history.values())) if self.history else 1
        graph = self.graph
        graph.delete('all')
        left, top = 44, 22
        right, bottom = max(170, graph.winfo_width() - 18), max(80, graph.winfo_height() - 24)
        for value, y in ((scale, top), (0, bottom)):
            graph.create_line(left, y, right, y, fill='#d6dee8')
            graph.create_text(left - 7, y, text=str(value), anchor='e', fill='#3c5066')
        for event, label, color, offset in (('rx', '接收', '#0077b6', 0), ('tx', '发送', '#bf5700', 64)):
            points = []
            for index, timestamp in enumerate(range(low, now + 1)):
                count = self.history.get(timestamp, {}).get(event, 0)
                points.extend((left + index * (right - left) / (WINDOW_SECONDS - 1),
                               bottom - count * (bottom - top) / scale))
            graph.create_line(*points, fill=color, width=2)
            graph.create_text(right - offset - 6, 10, text=label, fill=color, anchor='e')
        graph.create_text(left, bottom + 11, text='−29 秒', anchor='w')
        graph.create_text(right, bottom + 11, text='现在', anchor='e')

    def refresh(self):
        for event in self.source.read():
            self.account(*event)

        total = sum(self.metrics[layer, event] for layer in LAYERS for event in ('rx', 'tx'))
        for layer in LAYERS:
            rx, tx, errors = (self.metrics[layer, name] for name in ('rx', 'tx', 'error'))
            share = 100 * (rx + tx) / total if total else 0
            self.table.item(layer, values=(layer, rx, tx, errors, f'{share:.1f}%'))

        opened = self.metrics['TCP', 'opened']
        closed = self.metrics['TCP', 'closed']
        self.connections.set(f'TCP 活跃连接 {opened - closed}    累计建立 {opened}    累计关闭 {closed}')
        self.activity.set('\n'.join(self.recent) or '暂无事件')
        if self.last_event is not None:
            last = time.strftime('%H:%M:%S', time.localtime(self.last_event))
            self.status.set(f'最近事件 {last}    数据每 0.25 秒刷新')
        self.update_graph(int(time.time()))
        self.root.after(250, self.refresh)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='实时显示协议栈事件')
    parser.add_argument('event_log', type=Path)
    args = parser.parse_args()
    window = tk.Tk(className='NetLabMonitor')
    Monitor(window, args.event_log)
    window.mainloop()
