# 公开 API 快照

参照 Go 的 `api/next/`，`public_surface.txt` 记录已发布的名称，`next/*.txt` 登记待发布的新增项。
运行 `node scripts/check-public-api.mjs`，源码必须与两者的并集一致。`+` 表示未登记的新增项，`-` 表示可能破坏兼容性的删除项。改名或改变声明种类会同时出现两者。

1. 仅供内部使用的声明请用 `internal`。确需公开时，新建 `api/next/<slug>.txt`，逐行填写检查输出中的新增项（去掉 `+ `），并在 `doc/next/` 添加发布说明。例如：

   ```text
   pkg std.example | class Example
   pkg std.example | func parse
   ```

2. 删除或改名须先评审兼容性。PR 和 push 的 CI 只允许将上一版本基线和已登记片段的并集写入新基线。发布时先检查通过，再由维护者运行 `node scripts/check-public-api.mjs --update`，删除已归档的片段，保留 `.gitkeep`，重新检查。

扫描 `stdlib/libs/std/` 下非测试 `.cj` 文件，按包、种类和名称排序去重。记录显式 `public` 的顶层类型、函数、变量、常量、宏和扩展目标，不展开宏或导入，不检查成员、签名或同名重载的变化。
