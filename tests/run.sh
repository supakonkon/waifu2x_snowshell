#!/bin/bash
# Wineで全項目を並べて実行する。使い方: tests/run.sh <engines入りの実行フォルダー> <作業フォルダー> <vulkan-1.dllのないWINEPREFIX> [項目...]
# 項目 worker は、本物の worker-python を使う。NAS_WORKER に、フォルダーを1つ受け取り、その中の temp/snowshell を見て動き続けるコマンドを入れて指定する。
# 透過は tests/cutout.cpp にあり、これとは別に動かす。
# 実行フォルダーにはtest.exe、engines、cpuを置く。Vulkanはlavapipe、GPUの名前と故障はtests/fakegpu.cで作る。
set -u
here=$(cd "$(dirname "$0")" && pwd); app=$(realpath "$1"); work=$(realpath "$2"); nodll=$(realpath "$3"); shift 3
[ $# -gt 0 ] || set -- general avif place nas gpu software none nodll oom lost broken flaky cancel image large kit
cc -shared -fPIC -O1 -o "$work/libfakegpu.so" "$here/fakegpu.c" || exit 2
cat > "$work/fakegpu.json" <<J
{"file_format_version":"1.1.0","layer":{"name":"VK_LAYER_TEST_fakegpu","type":"GLOBAL","library_path":"$work/libfakegpu.so","api_version":"1.4.0","implementation_version":"1","description":"test",
"functions":{"vkGetInstanceProcAddr":"fakegpu_GetInstanceProcAddr","vkGetDeviceProcAddr":"fakegpu_GetDeviceProcAddr"}}}
J
lvp=/usr/share/vulkan/icd.d/lvp_icd.json
# 同じドライバーの写しをもう1つ読ませて、2台あるように見せる
cp /usr/lib/x86_64-linux-gnu/libvulkan_lvp.so "$work/libvulkan_lvp2.so"
sed "s#\"library_path\": \"[^\"]*\"#\"library_path\": \"$work/libvulkan_lvp2.so\"#" $lvp > "$work/lvp2.json"
export LC_ALL=C.UTF-8   # 日本語ファイル名のため
one() (
    item=$1; dir=$work/$item; rm -rf "$dir"; mkdir -p "$dir"
    export VK_LAYER_PATH=$work VK_INSTANCE_LAYERS=VK_LAYER_TEST_fakegpu VK_ICD_FILENAMES=$lvp
    export FAKEGPU_NAMES='NVIDIA GeForce GTX 1050 Ti=2' FAKEGPU_CONTROL=$dir/control
    args=("$item")
    case $item in
        general) args=();;
        gpu) export VK_ICD_FILENAMES=$lvp:$work/lvp2.json FAKEGPU_NAMES='Intel UHD Graphics 630=1;NVIDIA GeForce GTX 1050 Ti=2';;
        software) unset VK_INSTANCE_LAYERS; args=(none);;                         # ソフトウェアVulkanだけ
        none) unset VK_INSTANCE_LAYERS; export VK_ICD_FILENAMES=/nonexistent.json;;   # デバイス0個
        nodll) unset VK_INSTANCE_LAYERS; export WINEPREFIX=$nodll WINEDLLOVERRIDES=vulkan-1=n; args=(none);;
    esac
    [ ${#args[@]} -eq 0 ] || args+=("Z:${dir//\//\\}\\control")
    if [ $item = kit ]; then   # exe単体（ZIPの中からの直接起動）。画面がないので、案内は出した扱いですぐ閉じる
        unset DISPLAY; cp "$app/gpu-check.exe" "$dir/"
        timeout 60 wine "$dir/gpu-check.exe" > "$work/$item.log" 2>&1; code=$?
        [ $code -eq 2 ] && [ "$(ls "$dir")" = gpu-check.exe ] && echo "ok   refuses to run alone and leaves no result" >> "$work/$item.log" || echo "FAIL exit $code: $(ls "$dir")" >> "$work/$item.log"
        echo "$item: exit $code ok $(grep -c '^ok ' "$work/$item.log") FAIL $(grep -c '^FAIL' "$work/$item.log")"; exit
    fi
    if [ $item = place ] || [ $item = nas ] || [ $item = worker ]; then   # A:がないときと、作業フォルダーのaに割り当てたとき
        exec 9> "$work/a.lock"; flock 9   # A:は1つしかない
        drive=$WINEPREFIX/dosdevices/a:; first=0; helper=
        [ ! -L "$drive" ] || { echo "$item: $drive がすでにある"; exit; }
        : > "$work/$item.log"
        case $item in place) without=noplace;; nas) without=nodrive;; *) without=;; esac
        [ -z "$without" ] || { wine "$app/test.exe" "Z:${dir//\//\\}" $without >> "$work/$item.log" 2>&1 9>&-; first=$?; }
        # 本物のA:はRAMディスク。ワーカーは書くたびにディスクへの反映を待つので、混んだディスクに置くと返事が遅れる
        [ $item = worker ] && a=$(mktemp -d /dev/shm/snowshell.XXXXXX) || { a=$dir/a; mkdir "$a"; }
        ln -s "$a" "$drive"
        if [ $item = nas ]; then (while [ ! -e "$dir/vanish" ]; do sleep 0.1; done; rm "$drive") 9>&- & helper=$!; fi   # 途中でA:を外す役
        if [ $item = worker ]; then mkdir -p "$a/temp/snowshell"; setsid $NAS_WORKER "$a" > "$work/worker-python.log" 2>&1 9>&- & helper=$!; fi
        wine "$app/test.exe" "Z:${dir//\//\\}" $item >> "$work/$item.log" 2>&1 9>&-; code=$((first + $?))
        [ -z "$helper" ] || kill -- $([ $item = worker ] && echo -$helper || echo $helper) 2>/dev/null
        rm -f "$drive"
        [ $item != worker ] || rm -rf "$a"
    else
        wine "$app/test.exe" "Z:${dir//\//\\}" "${args[@]}" > "$work/$item.log" 2>&1; code=$?
    fi
    echo "$item: exit $code ok $(grep -c '^ok ' "$work/$item.log") FAIL $(grep -c '^FAIL' "$work/$item.log")"
)
running=0
for i in "$@"; do one "$i" & running=$((running + 1)); [ $((running % ${JOBS:-3})) -ne 0 ] || wait; done; wait
