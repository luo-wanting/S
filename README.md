# Short URL Service

Short URL Service 是一个基于 C++ 实现的短链接系统。项目使用自定义高性能 Web 服务器作为网络通信层，通过 MySQL 持久化存储短链接映射关系，并使用 Redis 缓存热点短链接数据。

项目主要目标是实现一个结构清晰、模块化的短链接服务，包括短链接生成、短链接跳转、数据库访问、缓存访问和基础 Web 路由接入。

## 功能说明

当前已支持以下功能：

- 将长链接转换为短链接
- 使用 Base62 算法生成短码
- 使用 MySQL 保存短码与长链接的映射关系
- 使用 Redis 缓存短码查询结果
- 访问短链接时返回 HTTP 302 重定向
- 提供基础运行指标接口 `/metrics`
- MySQL 数据访问层支持简单连接池

## 技术栈

| 类型 | 技术 |
|---|---|
| 编程语言 | C++11/14 |
| 网络模型 | epoll、非阻塞 socket、线程池 |
| 数据库 | MySQL |
| MySQL 客户端库 | libmysqlclient |
| 缓存 | Redis |
| Redis 客户端库 | hiredis |
| 构建工具 | CMake |
| 运行环境 | Ubuntu Linux |

## 项目结构

```text
ShortUrlProject/
├── include/
│   ├── Base62.h              # Base62 编码模块
│   ├── CacheStore.h          # Redis 缓存封装
│   ├── SqlStore.h            # MySQL 数据访问封装与连接池
│   └── ShortUrlService.h     # 短链接业务服务
├── src/
│   ├── Base62.cpp
│   ├── CacheStore.cpp
│   ├── SqlStore.cpp
│   ├── ShortUrlService.cpp
│   └── main.cpp              # 独立业务集成示例
├── sql/
│   └── init.sql              # 数据库初始化脚本
├── docs/
│   └── api.md                # API 文档
├── third_party/
│   └── myWebServer/          # 底层 WebServer
├── CMakeLists.txt
├── .gitignore
└── README.md
```

## 模块说明

### Base62

文件：

```text
include/Base62.h
src/Base62.cpp
```

负责将 MySQL 自增 ID 编码为 Base62 短码。例如：

```text
1    -> 1
62   -> 10
3844 -> 100
```

### SqlStore

文件：

```text
include/SqlStore.h
src/SqlStore.cpp
```

负责 MySQL 数据访问，当前包含：

- 初始化 MySQL 连接池
- 插入长链接并返回自增 ID
- 根据短码查询长链接
- 根据 ID 回填短码
- 释放 MySQL 连接资源

### CacheStore

文件：

```text
include/CacheStore.h
src/CacheStore.cpp
```

负责 Redis 缓存访问，当前包含：

- 初始化 Redis 连接
- 写入短码缓存
- 查询短码缓存
- 设置缓存过期时间，默认 24 小时

### ShortUrlService

文件：

```text
include/ShortUrlService.h
src/ShortUrlService.cpp
```

负责短链接核心业务逻辑：

- 处理长链接转短链接
- 处理短码跳转
- 协调 MySQL 和 Redis
- 生成 HTTP 响应

### myWebServer

目录：

```text
third_party/myWebServer/
```

底层 WebServer 负责：

- socket 监听
- epoll 事件处理
- HTTP 请求解析
- 线程池任务调度
- 静态资源响应
- 动态路由分发

当前已在 `http_conn` 中接入动态路由能力，用于处理：

```text
POST /api/shorten
GET /{short_code}
```

## 系统架构

```mermaid
flowchart LR
    Client[Client] --> Server[myWebServer]
    Server --> Router[Dynamic Route]
    Router --> Service[ShortUrlService]
    Service --> Encoder[Base62]
    Service --> DB[(MySQL)]
    Service --> Cache[(Redis)]
```

## 请求流程

### 生成短链接

```text
Client
  -> POST /api/shorten
  -> myWebServer
  -> ShortUrlService
  -> MySQL 插入 long_url
  -> 获取自增 id
  -> Base62 编码生成 short_code
  -> MySQL 回填 short_code
  -> Redis 写入缓存
  -> 返回 short_url
```

### 访问短链接

```text
Client
  -> GET /{short_code}
  -> myWebServer
  -> ShortUrlService
  -> Redis 查询缓存
  -> 如果缓存未命中，则查询 MySQL
  -> 如果查询成功，则回写 Redis
  -> 返回 HTTP 302 Location
```

## 数据库初始化

初始化脚本位于：

```text
sql/init.sql
```

执行：

```bash
mysql -u root -p < sql/init.sql
```

核心表：

```sql
CREATE TABLE IF NOT EXISTS url_mapping (
    id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    short_code VARCHAR(10) NULL,
    long_url TEXT NOT NULL,
    create_time TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
    PRIMARY KEY (id),
    UNIQUE KEY uk_short_code (short_code)
);
```

## 环境依赖

Ubuntu 下安装依赖：

```bash
sudo apt update
sudo apt install -y build-essential cmake default-libmysqlclient-dev libhiredis-dev mysql-server redis-server
```

启动 MySQL 和 Redis：

```bash
sudo systemctl start mysql
sudo systemctl start redis-server
```

## 构建

构建集成后的 WebServer：

```bash
cd third_party/myWebServer
mkdir -p build
cd build
cmake ..
make -j
```

## 配置

服务支持通过环境变量配置 MySQL、Redis 和公开访问地址。

| 环境变量 | 默认值 | 说明 |
|---|---|---|
| MYSQL_HOST | 127.0.0.1 | MySQL 地址 |
| MYSQL_PORT | 3306 | MySQL 端口 |
| MYSQL_USER | root | MySQL 用户名 |
| MYSQL_PASSWORD | 空字符串 | MySQL 密码 |
| MYSQL_DATABASE | short_url_db | MySQL 数据库名 |
| MYSQL_POOL_SIZE | 8 | MySQL 连接池大小 |
| REDIS_HOST | 127.0.0.1 | Redis 地址 |
| REDIS_PORT | 6379 | Redis 端口 |
| REDIS_PASSWORD | 空字符串 | Redis 密码 |
| PUBLIC_HOST | http://127.0.0.1:端口 | 生成短链接时使用的访问前缀 |

示例：

```bash
export MYSQL_HOST=127.0.0.1
export MYSQL_PORT=3306
export MYSQL_USER=root
export MYSQL_PASSWORD=your_password
export MYSQL_DATABASE=short_url_db
export MYSQL_POOL_SIZE=8

export REDIS_HOST=127.0.0.1
export REDIS_PORT=6379
export REDIS_PASSWORD=
export PUBLIC_HOST=http://127.0.0.1:8080
```

项目提供了配置示例文件：

```text
.env.example
```

可以复制为本地配置文件后按需修改：

```bash
cp .env.example .env
```

注意：`.env` 用于本地配置，不应提交到仓库。

## 运行

```bash
cd third_party/myWebServer/build
./myWebServer 8080
```

其中 `8080` 为监听端口。

## API 简要说明

### 生成短链接

```bash
curl -i -X POST http://127.0.0.1:8080/api/shorten \
  -H "Content-Type: application/x-www-form-urlencoded" \
  -d "long_url=https://example.com"
```

响应示例：

```json
{"short_code":"1","short_url":"http://127.0.0.1:8080/1"}
```

### 访问短链接

```bash
curl -i http://127.0.0.1:8080/1
```

响应示例：

```http
HTTP/1.1 302 Found
Location: https://example.com
```

完整接口说明见：

```text
docs/api.md
```

## 当前限制

- Redis 当前使用单连接，业务层通过互斥锁保护访问
- 请求体大小受 WebServer 读缓冲区限制
- JSON 请求体解析较简单，仅支持基础格式
- 当前没有实现长链接去重
- 当前没有实现短链接过期时间
- 当前没有实现访问统计

## 后续计划

- Redis 连接池
- 长链接去重
- 访问统计
- 短链接过期时间
- 自定义短码
- 更完整的参数校验和 JSON 解析
- 单元测试
- 压测报告
- Docker Compose 部署支持
