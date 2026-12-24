# DDSService 生命周期分阶段复测记录（2026-09-11）

## 结果

本轮在两个常驻 DDSService 上完成：

- 仅创建/注册/创建 Topic/删除：12 轮，全部成功。
- 创建实体并发布、接收、删除：30 轮，全部成功。
- 两个服务始终保持监听，没有复现访问冲突或 `DataSampleNode` 分配失败。
- 测试结束快照中，发送端只保留原有 Domain 41 / Participant 1，接收端无 Participant；TypeAdapter 注册数为 0。

## 资源变化

“仅创建/删除”12 轮后，句柄由 193/174 增至 218/199，约每轮每进程增加 2 个句柄；没有发布或 take，因此句柄增长不依赖样本收发。

随后“发布/接收/删除”30 轮，句柄继续增至 282/263，仍约每轮每进程增加 2 个句柄。发送端线程由 5 增至 7，接收端由 3 增至 5；工作集和私有内存小幅增长。

## 判断

句柄增长同时出现在不含 Writer/Reader 的阶段，当前最可疑的是 Participant/Topic 创建销毁或 ZRDDS discovery 资源的释放，而不是 TypeAdapter JSON 转换或 `take_json` 单独造成的泄漏。线程增长只在含数据端点的阶段出现，还需继续区分 endpoint/discovery 线程是否可回收。

本轮没有足够证据断定具体泄漏对象。应在 Debugger 或 Application Verifier 下继续观察句柄类型，并比较只创建 Participant、创建 Topic、创建 Writer/Reader 三个更小阶段。

完整逐轮数据见 `DOC/lifecycle_isolation_20260911.jsonl`。
