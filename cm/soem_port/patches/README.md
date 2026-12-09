# patches/

对上游 SOEM（`third_party/SOEM`，v2.0.1）的 patch：**目前 0 个**。

规则（详见 `../UPSTREAM.md` 第 7 节）：
- 能用编译选项、预定义宏、forced-include 兼容头解决的，就不写 patch。
- patch 文件名为 `NNNN-简短描述.patch`，用 `git format-patch` 格式，正文写明原因，并且写成可以提交上游的样子。
- 只打在构建时导出的副本上（`git archive` 导出到 `out/` 再 `git apply`），永远不改 `third_party/SOEM` 这个 checkout。
- 升级 SOEM 时，每个 patch 都要先过 `git apply --check`。打不上的，先查上游是否已经修复。
