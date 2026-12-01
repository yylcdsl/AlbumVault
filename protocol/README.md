# AlbumVault 跨端同步协议 v1

本协议用于 Windows 端 `pc/` 与 Android 端 `android/` 在同一局域网内发现、配对和传输文件。

## 拓扑

- PC 是服务端：UDP `51235` 广播服务信息，TCP `51234` 监听连接。
- Android 是客户端：监听 UDP 广播或主动探测，连接 PC 的 TCP 端口。

## 发现

PC 每 2 秒向 `255.255.255.255:51235` 广播：

```json
{"svc":"album-sync","dev_id":"...","name":"...","port":51234,"proto_ver":1}
```

Android 也可以用同样的 `svc=album-sync` 主动探测，PC 收到后单播回包。发现服务标识固定为 `album-sync`。

## 帧格式

帧头 16 字节，网络字节序：

```text
magic(4) = "ALBS"
ver(1)   = 1
type(1)
flags(2)
seq(4)
len(4)
```

帧尾可选 32 字节 HMAC-SHA256 tag，覆盖“收到的帧头原始字节 + payload 原始字节”。不允许重新序列化后再校验。

### 帧类型

| 值 | 名称 | 用途 |
| --- | --- | --- |
| `0x01` | `HELLO` | 客户端发起握手 |
| `0x02` | `HELLO_ACK` | 服务端返回 nonce / 是否需要配对 |
| `0x03` | `PAIR_REQ` | 首次配对请求 |
| `0x04` | `PAIR_OK` | 配对成功 |
| `0x05` | `AUTH` | 已配对设备鉴权 |
| `0x06` | `AUTH_OK` | 鉴权成功 |
| `0x10` | `OFFER` | 发送文件报价 |
| `0x11` | `ACCEPT` | 接收方确认 |
| `0x12` | `DATA` | 文件块 |
| `0x13` | `DATA_ACK` | 块确认 |
| `0x14` | `DONE` | 发送完成 |
| `0x15` | `RESULT` | 接收结果 |
| `0x16` | `CANCEL` | 取消 |
| `0x17` | `ERROR` | 错误 |
| `0x18` | `HEARTBEAT` | PC 空闲会话保活 |

> 兼容性说明：PC 端会发送 `0x18 HEARTBEAT`；Android 端当前没有声明该常量，等待循环会忽略未知帧。若后续要严格逐字段对齐，应在 `SyncProtocol.kt` 补上该类型并在两端测试中登记。

## 配对与鉴权

首次配对使用 PC 显示的 6 位配对码。两端用配对码 + 按字典序排序后的两个 `dev_id` 作为 PBKDF2 输入，派生 32 字节长期密钥；配对码本身不在网络上传输。

参数：

- PBKDF2-HMAC-SHA256
- 10000 轮
- 32 字节密钥
- 16 字节 nonce，传输时用 32 位小写 hex

流程：

```text
HELLO -> HELLO_ACK -> PAIR_REQ -> PAIR_OK
```

已配对设备后续使用：

```text
HELLO -> HELLO_ACK -> AUTH -> AUTH_OK
```

配对和鉴权证明都使用 HMAC-SHA256，接收方必须做常量时间比较。

## 文件类型

| 值 | 类型 |
| --- | --- |
| `1` | 图片 |
| `2` | 视频 / 音频 |
| `3` | 文档 |
| `4` | 漫画同步包 |

漫画同步包是一个 zip，路径相对于漫画根目录。Android 收到后整体覆盖 `PrivateAlbum/导入/comic/`，或按章节合并；失败时回滚到旧目录。

## 传输流程

```text
HELLO -> HELLO_ACK -> AUTH / PAIR -> OFFER -> ACCEPT
      -> DATA / DATA_ACK ... -> DONE -> RESULT
```

- 单块 4 MB，未确认块上限 4。
- 单文件上限 10 GB。
- 接收方按 `DONE` 里的 SHA-256 校验完整文件。
- 大漫画包解压期间，接收方用 `DATA_ACK` 保活，避免发送方读超时。

## 固定测试向量

`vectors.json` 记录了双端必须算出相同结果的帧头、HMAC、SHA-256、长期密钥和 AUTH 证明。当前两端测试分别内置同一组常量：

- PC：`pc/src/app/selftest.cpp` 的“跨端同步协议”段
- Android：`android/sync/src/test/java/com/example/sync/ProtocolVectorTest.kt`

修改协议时必须同时修改：

1. `pc/src/core/devicesync/protocol.h`
2. `android/sync/src/main/java/com/example/sync/protocol/SyncProtocol.kt`
3. 本文件
4. `vectors.json`
5. 两端测试
