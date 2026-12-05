cmake_minimum_required(VERSION 3.16)
project(myplacement LANGUAGES CXX)

# Eigen3 优先走标准 Config 包；若环境只提供头文件（例如手动解压的 SDK），
# 回退到 find_path，仍向下游暴露同一个 Eigen3::Eigen 目标。
find_package(Eigen3 3.4 QUIET NO_MODULE)
if(NOT TARGET Eigen3::Eigen)
    find_path(EIGEN3_INCLUDE_DIR NAMES Eigen/Core PATH_SUFFIXES eigen3)
    if(NOT EIGEN3_INCLUDE_DIR)
        message(FATAL_ERROR
            "Eigen3 3.4 headers not found; install Eigen3 or pass -DEIGEN3_INCLUDE_DIR=<path>")
    endif()
    add_library(Eigen3::Eigen INTERFACE IMPORTED)
    set_target_properties(Eigen3::Eigen PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${EIGEN3_INCLUDE_DIR}")
    message(STATUS "Using Eigen3 headers from ${EIGEN3_INCLUDE_DIR}")
endif()

# 主线(解析 / 初始布局 / 全局布局 / 报告) 与支线(合法化 / 可视化)
# 统一编入同一个可执行程序，才能形成完整的自动化布局流水线。
add_executable(myplace
    myplace_main.cpp
    MyPlace/GlobalPlacement.cpp
    MyPlace/myplace.cpp
    MyPlace/initial_place_io.cpp
    MyPlace/placement_report.cpp
    PlaceData/placedata.cpp
    legalizer/legalcheck.cpp
    legalizer/legalizer.cpp
    Plot/plot.cpp
)
target_include_directories(myplace PRIVATE . MyPlace PlaceData Common legalizer Plot)
target_link_libraries(myplace PRIVATE Eigen3::Eigen)
if(WIN32)
    # 读取原始 Unicode 命令行参数，避免文件名在进入程序前被替换。
    target_link_libraries(myplace PRIVATE shell32)
endif()
set_target_properties(myplace PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
)
if(MSVC)
    target_compile_options(myplace PRIVATE /W4 /utf-8)
else()
    target_compile_options(myplace PRIVATE -Wall -Wextra -pedantic)
endif()

# test_data 按团队约定被忽略；正式构建不引用仅存在于本机的测试文件。
# Plot/CImg.h 以 cimg_display=0 编译，无需链接 X11/GDI。
