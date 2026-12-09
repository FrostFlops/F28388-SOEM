# upstream_candidates/

将来可以提交给上游 SOEM 的文件。本项目自己的构建不使用它们（构建用 `cm/build/build.py`），原因见 `../UPSTREAM.md` 第 8 节。

- `cmake/f2838x_cm.cmake`：平台文件，对应上游的 `cmake/<CMAKE_SYSTEM_NAME>.cmake`，写法同 `cmake/rt-kernel.cmake`。
- `cmake/toolchain-f2838x_cm-armcl.cmake`：工具链示例（TI armcl 20.2.7，C2000Ware CM 工程的选项）。
- `cmake/Platform/f2838x_cm.cmake`：CMake 平台模块（等同于 Generic）。

`../tools/test_upstream_candidate.py` 会把上游 pinned commit 用 `git archive` 导出成副本，再把 port 和这里的文件叠加进去，然后用上游自己的 CMake 加 Ninja 和 armcl 构建 `soem` 库。2026-12-09 实测通过，结果见 `../UPSTREAM.md` 第 8、9 节。
