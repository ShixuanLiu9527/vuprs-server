# *FPGA 控制器命令工具使用说明*

[← 返回项目主页](./README_cn.md)

<p align="center">
  <a href="./ug-fpga-tool.md">English</a> &nbsp;|&nbsp; <b>简体中文</b>
</p>

## 命令参数

| 命令 | 说明 | 取值 |
| :--- | :--- | :--- |
| `-p` | 操作 | `r`: 读, `w`: 写, `l`: 列出所有寄存器 |
| `-m` | 模块名 | 设备读写时 - `adc`: ADC 控制器, `dma`: AXI DMA, `cbuf`: 环形缓冲, `fir`: FIR 滤波器组, `pdly`: 预延迟单元. 内存读写时 - `ddr`: DDR RAM, `fir-bram`: FIR BRAM, `sg-bram`: SG BRAM, `cbuf-bram`: 环形缓冲 BRAM |
| `-f` | 偏移 | 地址偏移(设备中为寄存器偏移, 内存中为内存偏移). 注意: 必须 4 字节对齐 |
| `-v` | 值 | 要写入的值. 注意: 无符号 32 位整数 |
| `-s` | 传输大小 | 注意: 无符号 32 位整数 |
| `-i`, `-o` | 输入/输出文件名 | 有效的文件名 |

# 用法 1 - 读写设备寄存器

### *读取 `ADC Controller` 寄存器*

寄存器偏移 = `0x04`  
模块名 = `adc`  

```bash
controller -p r -m adc -f 0x04  # argc = 7
```

### *列出 `DMA` 的所有寄存器*

模块名 = `dma`  

```bash
controller -p l -m dma  # argc = 5
controller -p r -m dma  # argc = 5
```

### *向 `ADC Controller` 寄存器写入值*

寄存器偏移 = `0x0c`  
模块名 = `adc`  
写入值 = `0x00`  

```bash
controller -p w -m adc -f 0x0c -v 0x00  # argc = 9
```

# 用法 2 - 读写内存中的字

### *从 DDR 读取字*

内存偏移 = `0x0c`  
模块名 = `ddr`  

```bash
controller -p r -m ddr -f 0x0c  # argc = 7
```

### *向 DDR 写入字*

内存偏移 = `0x0c`  
模块名 = `ddr`  
写入值 = `0xFF`  

```bash
controller -p w -m ddr -f 0x0c -v 0xFF  # argc = 9
```

# 用法 3 - 读写内存中的数据

### *从内存读取数据到文件*

内存偏移 = `0x00`  
模块名 = `sg_bram`  
传输大小 = `65536`  
输出文件 = `r_data.bin`  

```bash
controller -p r -m sg_bram -f 0x00 -s 65536 -o r_data.bin  # argc = 11
```

如果 `内存偏移 = 0`, 则可忽略 `-f`:  

```bash
controller -p r -m sg_bram -s 65536 -o r_data.bin  # argc = 9
```

### *将文件数据写入内存*

内存偏移 = `0x04`  
模块名 = `sg_bram`  
传输大小 = `1024`  
输入文件 = `w_data.bin`  

```bash
controller -p w -m sg_bram -f 0x04 -s 1024 -i w_data.bin  # argc = 11
```

如果 `内存偏移 = 0`, 则可忽略 `-f`.  

```bash
controller -p w -m sg_bram -s 1024 -i w_data.bin  # argc = 9
```

如果 `内存偏移 = 0` 且 `传输大小 = 写入数据文件的大小`, 则可忽略 `-f` 和 `-s`:  

```bash
controller -p w -m sg_bram -i w_data.bin  # argc = 7
```

---
shixuanliu2025
