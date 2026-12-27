#!/bin/sh
# Linux, system Blender. Expose only this checkout, system files and a fresh /dev.
set -eu
cd "$(dirname "$0")/../.."
script=${1:?expected a script under tools/blender}
shift
exec nice -n 12 bwrap --die-with-parent --unshare-all --new-session \
    --ro-bind-try /opt /opt --ro-bind /usr /usr --ro-bind /etc /etc --symlink usr/bin /bin \
    --symlink usr/lib /lib --symlink usr/lib /lib64 --ro-bind /sys/devices/system/cpu /sys/devices/system/cpu \
    --proc /proc --dev /dev --tmpfs /tmp --bind "$PWD" /project --chdir /project \
    --clearenv --setenv HOME /tmp --setenv PATH /usr/bin --setenv LANG C.UTF-8 \
    --setenv ALSOFT_DRIVERS null --setenv PYTHONDONTWRITEBYTECODE 1 --setenv OPENBLAS_NUM_THREADS 1 \
    --setenv CUDA_VISIBLE_DEVICES '' --setenv HIP_VISIBLE_DEVICES '' \
    --setenv VK_DRIVER_FILES /dev/null --setenv LIBGL_ALWAYS_SOFTWARE 1 \
    -- bash -ec '
        for dev in /dev/dri /dev/nvidia* /dev/kfd; do
            if [ -e "$dev" ]; then echo "GPU device visible: $dev" >&2; exit 5; fi
        done
        exec blender --background --factory-startup --threads "$1" --engine CYCLES \
            --python-exit-code 1 --python "tools/blender/$2" -- --cycles-device CPU "${@:3}"
    ' sh "${THREADS:-10}" "$script" "$@"
