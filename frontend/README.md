# DDS MCP Vue 可视化 Demo

该页面用于观察和操作常驻 DDSService，包含：

- 本地 DomainParticipant、Topic、端点和 TypeAdapter 总览；
- 与硅基流动模型进行自然语言对话，并显示真实 MCP 工具调用轨迹；
- 最多同时建立 6 个相互隔离的对话，可分别作为发送端和接收端；
- IDL 异步生成及 DLL 编译进度；
- 任务队列状态、结果查看和取消；
- Participant、Adapter、Topic、Publisher、Subscriber、Writer、Reader 操作；
- JSON 样本发布和同步/异步接收。

浏览器不直接连接 DDSService TCP 端口。根目录的 `web_api.py` 提供本地 HTTP
桥接，但不保存 DDS 实体状态，也不会启动 DDSService。模型对话使用
`web_chat_agent.py` 维护一个 MCP ClientSession，从现有 `server.py` 动态读取工具，
不会在 Web 层复制一套 MCP 定义。异步任务完成后会自动追加模型播报消息。

每个 Web 对话拥有独立的模型上下文和 MCP ClientSession，但它们连接同一个
DDSService，因此 DDS 实体和任务状态是共享的。例如，可以在“接收端”对话中调用
`take_data(timeout_ms=60000)`，随后切换到“发送端”对话调用 `publish_data`。

## 工作空间

- **模型对话**：左侧管理独立会话，正文独立滚动，输入区始终可见；工具调用和后台任务结果可展开。
- **运行总览**：资源计数、参与者切换、弹性拓扑与资源清单。空网络显示真实空状态。
- **IDL 构建**：CodeMirror 编辑器提供行号、缩进、查找和语法高亮；生成操作提交到后台任务。
- **任务中心**：按状态筛选、按任务/操作/请求 ID 搜索，查看进度、完整返回及取消任务。
- **实体操作**：资源配置、数据收发、资源回收三个入口，保留全部创建、加载、注册、收发及删除操作。

顶部始终提供后台任务、运行环境与操作记录入口；操作结果通过通知和记录面板反馈。
窄屏切换为底部导航，对话列表通过标题栏按钮展开。输入内容和实体操作位置在页面切换时保留。
图标使用 Lucide，IDL / JSON 编辑器按需加载；IDL 高亮借用 C++ 语法，不替代后端 IDL 编译检查。

## 界面回归

```powershell
npm test
npm run test:ui
npm run build
```

`test:ui` 使用 Playwright 和本机 Microsoft Edge，自动在 5183 端口启动开发服务器。
全部 API 都由测试夹具拦截，不修改实际 DDS 资源。测试覆盖桌面/平板/手机布局、对话管理、
IDL 编辑、后台任务、实体操作、错误反馈、键盘焦点和有数据时的拓扑交互。

## 开发模式

先启动 DDSService，再启动 Web API。模型连接可以在页面右上角的“模型设置”中填写；
也可以使用以下环境变量作为默认值：

```powershell
Set-Location 'D:\Program\ZRDDS\DDSMCP'
$env:SILICONFLOW_API_KEY = '你的 API Key'
# 以下两项可选：
$env:SILICONFLOW_MODEL = 'Pro/zai-org/GLM-5.1'
$env:SILICONFLOW_BASE_URL = 'https://api.siliconflow.cn/v1'
$env:DDS_SERVICE_PORT = '45890'
python web_api.py
```

另开终端启动 Vue：

```powershell
Set-Location 'D:\Program\ZRDDS\DDSMCP\frontend'
npm install
npm run dev
```

浏览器打开 `http://127.0.0.1:5173`。Vite 会把 `/api` 代理到
`http://127.0.0.1:5179`。

## 构建模式

```powershell
Set-Location 'D:\Program\ZRDDS\DDSMCP\frontend'
npm run build
Set-Location '..'
python web_api.py
```

构建完成后由 `web_api.py` 直接托管 `frontend/dist`，浏览器打开
`http://127.0.0.1:5179` 即可。

## 组内演示：局域网访问

运行中的 Web 服务默认只监听 `127.0.0.1:5179`。Windows 可以将本机局域网的
`5180` 端口转发到这个服务，让同事访问同一套页面、对话和资源，无需重启当前服务。
电脑、DDSService 和 Web 服务都需要保持运行。

先用 `Get-NetIPConfiguration` 查看实际联网网卡的 IPv4 地址。以下命令在**管理员
PowerShell**中执行，将示例 `192.168.1.10` 替换为本机局域网地址：

```powershell
$demoIp = '192.168.1.10'
netsh interface portproxy add v4tov4 listenaddress=$demoIp listenport=5180 connectaddress=127.0.0.1 connectport=5179
New-NetFirewallRule -Name 'DDSMCP-Team-Demo' -DisplayName 'DDSMCP Team Demo' -Direction Inbound -Action Allow -Protocol TCP -LocalAddress $demoIp -LocalPort 5180 -RemoteAddress LocalSubnet
```

同一内网且网络允许设备互访的组员打开 `http://192.168.1.10:5180/`。只需开放 Web 端口，
DDSService 的 `45890` 仍保持本地访问。若学校或公司的无线网络启用了设备隔离，需要使用
允许互访的网络或组内 VPN；本机打开页面不等于已验证其他电脑可以连接。

页面目前没有账号与权限隔离。访问者可以看到会话、使用模型、操作同一套 DDS 资源并修改
模型设置，因此这个入口适用于可信组内演示。局域网 IP 改变后需要更新转发规则。

演示结束后，在同一管理员窗口撤销入口：

```powershell
netsh interface portproxy delete v4tov4 listenaddress=$demoIp listenport=5180
Remove-NetFirewallRule -Name 'DDSMCP-Team-Demo'
```

命令参考：[Windows 端口转发](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/netsh-interface)、
[Windows 防火墙规则](https://learn.microsoft.com/en-us/powershell/module/netsecurity/new-netfirewallrule)。

## 模型设置

右上角的设置按钮可填写 **Base URL、模型名称、API Key**。Base URL 填写 API 根地址
（例如 `https://api.siliconflow.cn/v1`），无需追加 `/chat/completions`。
保存后所有 Web 对话从下一条消息起使用新配置，正在执行的请求、MCP 会话和历史不受影响。

- 本机配置优先于环境变量，重启 Web 服务后保留；“恢复环境配置”删除本机覆盖。
- API Key 留空表示保留已有密钥；切换服务地址时必须重新填写对应密钥。
- 页面只读取密钥是否已配置，不回显已有密钥，也不使用浏览器 localStorage 保存。
- 配置存于项目 `.local/model-settings.json`，已加入 Git 忽略。Windows 密钥采用当前用户的
  [DPAPI](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata) 加密，
  不应把该配置文件当作可跨电脑或跨用户迁移的配置。非 Windows 系统可沿用环境变量密钥。
- CLI 客户端继续读取环境变量；页面设置仅作用于当前 Web 服务。

保存会检查配置格式；模型名是否可用、账户权限和额度由实际对话请求验证。

如果要连接第二个 DDSService，在启动 `web_api.py` 前设置对应控制端口：

```powershell
$env:DDS_SERVICE_PORT = '45891'
python web_api.py --port 5180
```

## 本地实体拓扑：弹性布局

拓扑图使用 **Cytoscape.js + D3 Force**：前者负责绘制、选中、缩放和平移，
后者负责连线弹簧、节点排斥、碰撞避让和运动阻尼。拖动节点时会重新启动模拟，
相邻节点随之移动；松手后自然收敛，稳定时停止计算。

- 默认开启弹性，可在工具栏暂停 / 恢复；暂停时仍可手动拖动。
- 点击节点查看详情和相邻关系，可固定 / 取消固定节点。
- “适应画布”显示所有节点；“重新布局”释放固定节点并恢复弹性。
- 实线显示实体归属；带箭头的虚线显示 Writer 发布、Reader 订阅的 Topic。
- 快照增量更新保留位置、选中项、固定状态和视角；仅元数据变化不重新启动布局。
  切换 Participant 时重置布局，避免跨参与者复用相同端点编号的位置。

选型参考：

- [D3 Force](https://d3js.org/d3-force/simulation)：可与现有绘图层结合，支持拖拽时
  重新加热模拟、固定节点和自然冷却。本项目采用此方案，保留原有图形和详情交互。
- [vis-network](https://visjs.github.io/vis-network/docs/network/physics.html)：提供完整的
  网络图交互与弹簧物理引擎，适合同时替换渲染与交互层。
- [Neo4j NVL](https://neo4j.com/docs/api/nvl/current/)：Neo4j 官方可视化库，提供
  力导向布局及交互组件；若未来需要完整迁移到 Neo4j 风格渲染，可进一步评估。

不需要部署 Neo4j，所有布局均在浏览器本地执行。运行布局回归测试：

```powershell
npm test
npm run build
```
