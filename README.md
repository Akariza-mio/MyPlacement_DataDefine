# 芯片自动布局工具

## 项目结构

以算例adaptec1为例，该目录展示一次成功的布局流程执行后，目录应该是什么样子：

```text
MyPlacer/
├── CMakeLists.txt                   # 定义编译目标、源文件和依赖
├── myplace_main.cpp                 # 解析命令行、调度布局流程、保存结果报告
├── run.sh                           # 在 Linux 上一键构建并运行完整流程
├── .gitignore                       # 忽略本地算例、构建文件、运行结果和缓存
├── README.md                        # 项目结构、环境配置和使用说明
├── Common/                          # 坐标、单元、引脚、网络和布局行的公共定义
├── PlaceData/                       # 解析 Bookshelf 输入，建立布局数据库
├── MyPlace/                         # 输入预检、初始布局、全局布局和结果统计
├── legalizer/                       # 布局合法化及行、站点、边界和重叠检查
├── Plot/                            # 使用 CImg 绘制 BMP，并导出 GDSII
├── docs/                            # 算法开发说明和对比实验记录
├── web/                             # GUI布局控制台
├── build/                           # CMake 生成的构建文件和可执行程序
├── test_data/                       # 本地准备的原始输入算例
│   └── adaptec1/                    # adaptec1 的 Bookshelf 输入文件
└── res/                             # 运行时生成的文件
    └── adaptec1/
        └── run-1/                   # 这是本算例的第一次布局结果
            ├── placement/
            │   ├── initial.pl       # 初始布局后、全局布局前的单元坐标
            │   └── final.pl         # 合法化后的最终单元坐标
            ├── reports/
            │   ├── final.json       # HPWL、布局耗时、密度和合法性复查结果
            │   └── cluster-groups.csv # 单元所属的聚类编号，仅聚类初始化生成
            ├── logs/
            │   ├── build.log        # CMake 配置和编译日志
            │   ├── run.log          # 完整运行过程和合法化前后检查明细
            │   └── global-iterations.csv # 每轮的 HPWL、密度溢出率和密度权重
            ├── images/
            │   ├── before-legalize.bmp # 合法化前被检查器标记为与固定对象重叠的单元
            │   └── final.bmp        # 合法化后的布局概览
            └── gds/
                └── final.gds        # 可用 KLayout 交互查看的最终 GDSII 版图
```

- 请自行把需要测试的算例放在test_data文件夹里面。

`build/` 和 `res/` 由程序运行时创建。

## 环境配置

- 当前项目中有一键构建运行脚本run.sh。

一键脚本需要 Linux、Bash、支持 C++17 的编译器、CMake 3.16 或更新版本，以及 Eigen 3.4。

先安装eigen：

```bash
sudo apt update
sudo apt install build-essential cmake libeigen3-dev
```

KLayout 可选择安装，用于打开导出的 GDSII 文件（final.gds）。

在项目根目录准备 `test_data/adaptec1/`，放入以下六个 Bookshelf 输入文件。

| 输入文件 | 用途 |
| --- | --- |
| `adaptec1.aux` | 列出算例使用的输入文件 |
| `adaptec1.nodes` | 单元名称、尺寸和固定终端分类 |
| `adaptec1.nets` | 网络连接和引脚位置偏移 |
| `adaptec1.pl` | 原始位置、朝向和固定标记 |
| `adaptec1.scl` | 布局行位置、行高和站点参数 |
| `adaptec1.wts` | 网络或单元的权重记录，可只有文件头 |

脚本会寻找与算例目录同名的 `.aux`。如果没有同名文件，目录里须有且仅有一个 `.aux`。主程序要求 `.nodes`、`.nets`、`.pl` 和 `.scl` 与 `.aux` 的文件名前缀一致。

- 前端页面启动

在该项目目录下执行以下命令：

```bash
python3 web/server.py
```

然后在浏览器中打开：http://localhost:8765

若该端口被占用，可以手动传入"--port <端口号>" 

关闭使Ctrl + C停止运行即可。

## 构建与运行

- 以下为命令行的运行方法：

在项目根目录执行下列命令之一。脚本会增量构建 Release 版，运行完整流程，并在终端打印本次结果目录。

```bash
./run.sh adaptec1            # 默认使用聚类初始化
./run.sh adaptec1 random     # 使用均匀随机初始化
./run.sh adaptec1 quadratic  # 使用二次解析初始化
```

同一算例的结果依次写入 `res/adaptec1/run-1/`、`run-2/`、`run-3/`。编号取该算例现有的最大运行编号加一。

也可以手动构建，并单独调用程序。例如，以下命令只运行聚类初始化，结果默认写入 `res/adaptec1/cluster/`。

```bash
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --parallel 2
./build/release/myplace --input-dir test_data/adaptec1 --benchmark adaptec1 --method cluster
```

将 `--method` 换成 `random` 或 `quadratic` 可单独测试另一种初始化；使用 `--method global` 可直接从原始 `.pl` 开始全局布局。用 `./build/release/myplace --help` 查看完整参数。

- 前端页面运行方法：

在左侧的“布局流程”中输入算例的名字（这个算例需要按上面的格式已经被放置到test_data中）,再选择初始化方法，然后点击“开始布局流程”即可。

## 查看与分析结果

打开脚本打印的目录，先检查 `reports/final.json` 中的 `legalize.after_legal` 是否为 `true`，`legalize.overflow`、`out_of_bounds`、`fixed_changed` 是否均为 `0`。随后对照 `global_initial_hpwl`、`global_final_hpwl` 和 `hpwl`，分别比较全局布局开始时、全局布局结束时及合法化后的线长估计。密度溢出率和线长的逐轮变化可在 `logs/global-iterations.csv` 中查看，遇到错误可以查看 `logs/build.log` 或 `logs/run.log`。

直接打开 `images/final.bmp` 可以看布局概览。在有图形界面的系统上运行 KLayout，打开 `gds/final.gds` 可以看到最终的布局结果。
