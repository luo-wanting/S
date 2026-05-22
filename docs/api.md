# Short URL Service API 文档

本文档描述短链接服务当前支持的 HTTP API。

## 基础信息

默认服务地址：

```text
http://127.0.0.1:8080
```

如果部署时配置了 `PUBLIC_HOST`，返回的 `short_url` 会使用该地址作为前缀。

## 1. 生成短链接

### 请求

```http
POST /api/shorten HTTP/1.1
Host: 127.0.0.1:8080
Content-Type: application/x-www-form-urlencoded
```

### 请求参数

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| long_url | string | 是 | 原始长链接，当前要求以 `http://` 或 `https://` 开头 |

### 请求示例：form

```bash
curl -i -X POST http://127.0.0.1:8080/api/shorten \
  -H "Content-Type: application/x-www-form-urlencoded" \
  -d "long_url=https://example.com"
```

### 请求示例：raw body

当前服务也支持直接把 URL 放在请求体中：

```bash
curl -i -X POST http://127.0.0.1:8080/api/shorten \
  -d "https://example.com"
```

### 请求示例：简单 JSON

当前服务支持简单 JSON 格式：

```bash
curl -i -X POST http://127.0.0.1:8080/api/shorten \
  -H "Content-Type: application/json" \
  -d '{"long_url":"https://example.com"}'
```

> 当前 JSON 解析是轻量字符串解析，后续可替换为正式 JSON 库。

### 成功响应

```http
HTTP/1.1 200 OK
Content-Type: application/json; charset=utf-8
```

```json
{
  "short_code": "1",
  "short_url": "http://127.0.0.1:8080/1"
}
```

### 失败响应

#### long_url 非法

```http
HTTP/1.1 400 Bad Request
Content-Type: text/plain; charset=utf-8
```

```text
invalid long_url
```

#### 数据库插入失败

```http
HTTP/1.1 500 Internal Server Error
Content-Type: text/plain; charset=utf-8
```

```text
failed to save url
```

#### 短码回填失败

```http
HTTP/1.1 500 Internal Server Error
Content-Type: text/plain; charset=utf-8
```

```text
failed to update short_code
```

## 2. 访问短链接

### 请求

```http
GET /{short_code} HTTP/1.1
Host: 127.0.0.1:8080
```

### 路径参数

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| short_code | string | 是 | Base62 短码，当前最大长度 10，只允许 `0-9a-zA-Z` |

### 请求示例

```bash
curl -i http://127.0.0.1:8080/1
```

### 成功响应

```http
HTTP/1.1 302 Found
Location: https://example.com
Content-Type: text/plain; charset=utf-8
```

响应体示例：

```text
Redirecting to https://example.com
```

浏览器访问该地址时会自动跳转到原始长链接。

### 失败响应

#### short_code 非法

```http
HTTP/1.1 400 Bad Request
Content-Type: text/plain; charset=utf-8
```

```text
invalid short_code
```

#### 短码不存在

```http
HTTP/1.1 404 Not Found
Content-Type: text/plain; charset=utf-8
```

```text
short url not found
```

## 3. 指标接口

底层 WebServer 保留了 `/metrics` 接口。

### 请求

```bash
curl -i http://127.0.0.1:8080/metrics
```

### 响应示例

```text
active_connections 1
total_requests 10
success_requests 9
failed_requests 1
bytes_sent 2048
```

## 状态码说明

| 状态码 | 说明 |
|---|---|
| 200 | 生成短链接成功 |
| 302 | 短链接跳转成功 |
| 400 | 请求参数非法 |
| 404 | 短码不存在或静态资源不存在 |
| 500 | 服务内部错误，例如数据库写入失败 |

## 缓存策略

当前短码查询使用 Redis 缓存：

- 生成短链接成功后，写入 Redis
- 访问短链接时，优先查询 Redis
- Redis 未命中时查询 MySQL，并回写 Redis
- 默认缓存过期时间：24 小时

## 数据流说明

### 生成短链接

```text
long_url -> MySQL INSERT -> auto_increment id -> Base62 encode -> short_code -> MySQL UPDATE -> Redis SETEX -> response
```

### 访问短链接

```text
short_code -> Redis GET -> MySQL fallback -> Redis SETEX -> HTTP 302 Location
```

## 当前限制

- 请求体大小受 WebServer 读缓冲限制影响，当前适合普通 URL，不适合超大请求体
- 当前 MySQL 已使用简单连接池；Redis 仍是单连接加锁，后续可继续优化为连接池
- 当前 JSON 解析较简单，后续建议接入正式 JSON 库
- 当前没有做 URL 去重，相同长链接可能生成多个短码
- 当前没有短链过期时间和访问统计