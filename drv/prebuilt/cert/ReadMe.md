# HVCP 测试签名

本目录仅提供测试签名材料，不能用于正式发布。`HVCPTestSign.pfx` 含测试私钥，密码为 `HVCPTestSign!`。

- `HVCPTestSign.cer`：自签名测试证书公钥。
- `HVCPTestSign.pfx`：测试证书及私钥。
- `selfsign.cmd [amd64|i386|all]`：为 `prebuilt` 中对应架构的 DLL 嵌入签名，并用 Inf2Cat 生成、签名 `WUDF.cat`。
- `install.cmd`：在管理员命令提示符中运行；导入测试证书后，按当前系统架构安装已签名的驱动。

当前 `prebuilt/amd64` 与 `prebuilt/i386` 已使用本目录的测试证书签名并附带 `WUDF.cat`。安装测试签名驱动前需开启 Windows 的 Test Signing 模式。卸载可使用对应架构目录中的 `remove.cmd`。
