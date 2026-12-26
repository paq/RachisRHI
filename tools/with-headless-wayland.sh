#!/usr/bin/env bash
# A locked desktop can stop releasing swapchain images. Give the test its own
# compositor and use GL so hardware Vulkan clients can share DMA-BUF images.
set -euo pipefail

if (( $# == 0 )); then
    echo "Usage: $0 command [args...]" >&2
    exit 2
fi

runtime=$(mktemp -d)
export XDG_RUNTIME_DIR="$runtime" WAYLAND_DISPLAY=wayland-test
unset DISPLAY WAYLAND_SOCKET
weston --backend=headless --renderer=gl --socket="$WAYLAND_DISPLAY" \
    --no-config --idle-time=0 >"$runtime/weston.log" 2>&1 &
pid=$!
trap '
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    rm -rf -- "$runtime"
' EXIT

for ((i = 0; i < 200; ++i)); do
    kill -0 "$pid" 2>/dev/null || break
    if [[ -S "$runtime/$WAYLAND_DISPLAY" ]]; then
        "$@"
        exit 0
    fi
    sleep 0.05
done
echo "Weston did not start" >&2
cat "$runtime/weston.log" >&2
exit 1
