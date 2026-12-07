#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf '用法: %s <test_data 下的目录名> [random|cluster|quadratic]\n' "${0##*/}"
    printf '示例: %s adaptec1（默认聚类初始化）\n' "${0##*/}"
}

if [[ $# == 1 && ( $1 == --help || $1 == -h ) ]]; then
    usage
    exit 0
fi
if [[ $# -lt 1 || $# -gt 2 ]]; then
    usage >&2
    exit 2
fi

case_dir=$1
initial_method=${2:-cluster}
case "$case_dir" in
    ''|.|..|*/*|*\\*)
        printf '请输入 test_data 下的一个目录名。\n' >&2
        exit 2
        ;;
esac
case "$initial_method" in
    random) initial_label=均匀随机 ;;
    cluster) initial_label=聚类 ;;
    quadratic) initial_label=二次解析 ;;
    *) usage >&2; exit 2 ;;
esac

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
input_dir="test_data/$case_dir"
if [[ ! -d "$input_dir" ]]; then
    printf '找不到算例目录: %s\n' "$input_dir" >&2
    exit 2
fi

benchmark=$case_dir
if [[ ! -f "$input_dir/$benchmark.aux" ]]; then
    shopt -s nullglob
    aux_files=("$input_dir"/*.aux)
    if (( ${#aux_files[@]} != 1 )) || [[ ! -f "${aux_files[0]}" ]]; then
        printf '%s 中需要有与目录同名的 .aux，或恰好一个 .aux 文件。\n' "$input_dir" >&2
        exit 2
    fi
    benchmark=${aux_files[0]##*/}
    benchmark=${benchmark%.aux}
fi

result_root="res/$case_dir"
mkdir -p "$result_root"
run_number=0
for entry in "$result_root"/run-*; do
    if [[ ${entry##*/} =~ ^run-([1-9][0-9]*)$ ]]; then
        existing_number=${BASH_REMATCH[1]}
        if (( existing_number > run_number )); then
            run_number=$existing_number
        fi
    fi
done

# mkdir 原子占用编号。若另一个进程先创建了同名目录，就尝试下一个编号。
while true; do
    run_number=$((run_number + 1))
    output_dir="$result_root/run-$run_number"
    if mkdir -- "$output_dir" 2>/dev/null; then
        break
    fi
    if [[ ! -e "$output_dir" && ! -L "$output_dir" ]]; then
        printf '无法创建结果目录: %s\n' "$output_dir" >&2
        exit 1
    fi
done
mkdir "$output_dir/logs"
build_dir=build/release
build_log="$output_dir/logs/build.log"
run_log="$output_dir/logs/run.log"
printf '算例 %s · %s初始化\n' "$benchmark" "$initial_label"
printf '正在构建 Release 版…\n'
if ! {
    cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE=Release &&
    cmake --build "$build_dir" --config Release --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
} > "$build_log" 2>&1; then
    printf '构建失败，完整日志见 %s\n' "$build_log" >&2
    tail -n 15 "$build_log" >&2
    exit 1
fi

groups=()
if [[ "$initial_method" == cluster ]]; then
    groups=(--groups "$output_dir/reports/cluster-groups.csv")
fi

show_progress() {
    local line
    while IFS= read -r line; do
        case "$line" in
            '[进度] '*) printf '%s\n' "$line" ;;
            'ERROR:'*) printf '%s\n' "$line" >&2 ;;
        esac
    done
}

if "$build_dir/myplace" --input-dir "$input_dir" --benchmark "$benchmark" \
    --method global --initial "$initial_method" --legalize --progress --output-dir "$output_dir" \
    --plot "$output_dir/images/final.bmp" \
    --violations "$output_dir/images/before-legalize.bmp" \
    --gds "$output_dir/gds/final.gds" "${groups[@]}" 2>&1 |
    tee "$run_log" | show_progress; then
    printf '结果目录 %s/%s\n' "$PWD" "$output_dir"
    printf '最终坐标 placement/final.pl · 验收报告 reports/final.json · KLayout 版图 gds/final.gds\n'
else
    status=$?
    printf '运行失败，完整日志见 %s\n' "$run_log" >&2
    exit "$status"
fi
