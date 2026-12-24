# TaskQueueDemo

这个项目用一个独立、无 DDS 依赖的控制台程序演示任务队列。它对应后续 DDSService 的异步执行层，但目前 worker 只通过休眠模拟耗时操作。

## 演示目标

```text
调用方 submit
  -> 立即得到 accepted、task_id 和 task_status=queued
  -> worker 后台改为 running
  -> 调用方继续交互或查询 status
  -> 最终得到 succeeded / failed / cancelled
```

程序使用一个 worker，故多个任务会按提交顺序串行执行。这与后续把 DDS 实体生命周期操作集中到一个工作线程的思路一致。

## 构建和运行

在 `DDSService.sln` 中选择 `TaskQueueDemo`，使用 `Debug|x64` 或 `Release|x64` 构建。然后运行对应的 `TaskQueueDemo.exe`。

这个项目只使用 C++ 标准库，不需要配置 ZRDDS 头文件或库。

## 最短演示

启动后输入：

```text
demo
list
status task-1
wait task-1 5000
list
```

`demo` 会提交三个任务：

1. `prepare_idl`，执行 2000 ms 并成功。
2. `create_topic`，执行 800 ms 并成功。
3. `fail:take_data`，执行 1200 ms 后模拟失败。

提交操作立即输出类似结果。`status=accepted` 表示请求已被服务接受，`task_status=queued` 才是此时的任务状态：

```json
{"ok":true,"status":"accepted","task_status":"queued","task_id":"task-1","request_id":"request-1","operation":"prepare_idl"}
```

## 命令

| 命令 | 说明 |
|---|---|
| `submit <duration_ms> <operation>` | 提交模拟任务，耗时范围为 100-60000 ms |
| `status <task_id>` | 查询一个任务，不阻塞 |
| `list` | 查看全部任务快照 |
| `wait <task_id> [timeout_ms]` | 有限等待任务结束，默认 5000 ms |
| `cancel <task_id>` | 请求取消排队中或运行中的任务 |
| `demo` | 提交三个演示任务 |
| `exit` | 取消未完成任务并安全停止 worker |

可以使用以下命令单独演示：

```text
submit 5000 wait_for_data
status task-1
cancel task-1
status task-1
```

## 与 MCP/DDSService 的对应关系

| Demo 代码 | 后续真实实现 |
|---|---|
| `TaskQueue::submit` | DDSService 接收 MCP 请求后登记任务 |
| `task_id` / `request_id` | MCP 工具立即返回的关联标识 |
| `TaskQueue::get` | `get_task_status` 查询 |
| `TaskQueue::wait` | 有限等待接口，不允许无限阻塞 |
| `worker_loop` | 调用 `prepare_idl`、DDS wait/read/write 等真实操作 |
| `cancel_requested` | 长任务在可取消边界检查取消请求 |
| `TaskSnapshot` | 统一任务结果 envelope |

接入 DDSService 时不应直接复制整个 `main`。应提取 `TaskQueue`/`TaskManager` 为独立模块，让 DDSService 的网络线程只负责校验、提交和查询，worker 才能调用 DDS API。

## 当前示例的边界

- 任务只保存在内存中，程序重启后丢失。
- 只有一个 worker，没有任务优先级。
- 取消采用协作式取消，无法强制中断正在执行的不可取消系统调用。
- 没有 TCP、MCP 或模型 API；本项目只解释 DDSService 内部任务状态机。
- `wait` 有明确超时，不能用它替代任务完成事件或持久化结果。
