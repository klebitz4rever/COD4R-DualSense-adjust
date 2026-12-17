# third_party

## vigemclient.dll

- 来源：[ViGEmClient](https://github.com/nefarius/ViGEmClient)（Nefarius Software Solutions e.U.）
- 许可：MIT
- 文件版本：1.0.0.1
- SHA-256：`E024FA8D2B0AE2262DD1B33170BF66735EBC721541666CFB421ED8B63D985805`

该 DLL 不随补丁单独分发：构建脚本会把它编译进 `xinput1_3.dll` 的 RCDATA 资源，
补丁运行时释放到 `%LOCALAPPDATA%\COD4R-DualSense\` 后加载。
