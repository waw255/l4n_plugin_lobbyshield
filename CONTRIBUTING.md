# 参与开发

1. 使用 x86 MSVC 构建。
2. 修改后运行 `ctest --test-dir build --output-on-failure`。
3. 按[源码分类](docs/development.md)放文件，头文件从 `src/` 根引用。
4. 注释说明线程、所有权、接口限制和处理原因。
5. 不提交 `build/`、`backups/`、`local-only/`、游戏 DLL、日志和个人路径。
6. 新功能补测试。
7. 提交说明写清改动和测试结果。
