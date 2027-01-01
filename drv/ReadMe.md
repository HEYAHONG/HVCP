# 说明

Windows下虚拟串口驱动。

特点如下:

- 每个虚拟串口设备节点生成一个串口，默认可被多个进程各自打开一个实例；同一进程重复打开同一虚拟串口会失败。
- 默认情况下数据投递到组0，组0只在本串口内投递。
- 非0组可跨串口投递,即当多个串口在同一个组时类似同一串口。
- 发送成员自身不回显，即发送者不会接收到自身发送的数据，但可接收同组内其它成员发送的数据。
- 可通过 DeviceIoControl 查询/设置串口是否可被多次打开及组号，控制码和结构定义见 [HVCPControl.h](../lib/HVCPControl.h)。

已知限制:

- 接收者不读取时，接收缓冲区满后多余字节会被丢弃。
- 某些串口工具可能不兼容。

# 兼容列表

以下表明可兼容的应用及库(若未说明一般指最新版):

- [putty](https://github.com/github/putty.git)
- [Qt](https://www.qt.io)（QSerialPort）

- SSCOM 5.13.1（BY 大虾丁丁）

# 目录说明

- [prebuilt](prebuilt):预构建的二进制文件，包括需要用到的工具、DDK的redist包中的文件及由源代码编译的驱动文件
- [prebuilt/cert](prebuilt/cert):测试签名证书、自签名及安装脚本
- [HVCPDriver](HVCPDriver):驱动源代码

# 驱动安装

驱动安装时需要打开测试模式或者开机时禁用驱动强制签名，由于采用的是UMDF驱动，安装后默认不会对dll文件签名进行校验（同sys驱动不同），因此无需保持测试模式可以正常使用。

驱动使用自签名测试证书签名，需在支持测试签名的环境中安装（如开启 Windows Test Signing）。

驱动跟操作系统的架构需要一一对应，不可混用。

## 安装

使用预构建的驱动时，以管理员身份运行 `prebuilt\cert\install.cmd`，脚本会导入测试证书并按系统架构安装驱动；每执行成功一次将产生一个虚拟串口。

从源码重新构建后，将新生成的 DLL、INF 放入对应架构的 prebuilt 目录，运行 `prebuilt\cert\selfsign.cmd` 重新签名后再安装。

注意:

- 一定要使用管理员权限的cmd。
- 若仅是简单测试，可在虚拟机中安装windows xp及windows 7的32位版本(i386)进行测试。

## 卸载

见驱动目录下的remove.cmd,在具有管理员权限的cmd执行该脚本即可成功,将删除所有虚拟串口。

# 截图

![HVCPDriver_putty_test](HVCPDriver_putty_test.png)