#!/system/bin/sh
# idroid-boot gpu|kernel: runs one of iDroid's two processes, as init.idroid.rc starts it.
D=/data/idroid
B=/system_ext/bin/idroid
LOG=$D/tmp
export HOME=$D/gpu XDG_CACHE_HOME=$D/gpu/.cache TMPDIR=$D/tmp
export LD_LIBRARY_PATH=/system_ext/lib64
# 1170 wide is the iPhone 14's panel; the height should follow the screen's aspect.
mode=$(getprop persist.idroid.mode)
mode=${mode:-1170x2532}

# The guest's root is prepared firmware; nothing in the image creates it yet.
while [ ! -e $D/root/sbin/launchd ]; do sleep 5; done

case $1 in
gpu)
    cd $D/gpu
    exec $B/gpuhost --mode $mode @idroid.gpu >$LOG/gpu.log 2>&1
    ;;
kernel)
    sleep 3
    # GPU workarounds the app chose for a Mali-G615; other GPUs need their own.
    env_args=
    for e in CA_DISABLE_PRECOMPILED_PIPELINES=1 CA_DISABLE_COMPRESSED_CG_IMAGES=1 \
        CA_VIBRANT_CLAMP_LIMIT=1 RB_DISABLE_GPU=0 CA_DISABLE_COMPUTE_BLUR=1 \
        CA_DISABLE_BACKDROP_COMPUTE=1 CA_DISABLE_COMPUTE_COPY_BASE_MIP=1 \
        CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1; do
        env_args="$env_args --system-env $e"
    done
    cd $D
    exec $B/ikernel --root $D/root --panel-port 27042 --audio-socket $LOG/audio.sock \
        --gpu @idroid.gpu $env_args --refresh 60 --phone-display $mode@3 \
        /sbin/launchd >$LOG/ikernel.log 2>&1
    ;;
esac
