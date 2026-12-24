# Measurements on the phone's own screen, with idroid-bench and idroid-power in /data/local/tmp.
#   sh idroid-glass.sh flashed               the services as they run
#   sh idroid-glass.sh NAME HZ [FLAGS]       restarts them with ikernel --refresh HZ and FLAGS,
#                                            and restores them on exit
# NAME beta binds /data/local/tmp/idroid-beta's ikernel, gpuhost and libreims over the image's;
# NAME full also its fwprep and guest.tar, with an overlay on the root that takes what they
# change and is thrown away after; NAME copy runs gpuhost without the display link; any other
# NAME runs the image's own files. Each run counts the Mali platform HAL's lines in one scroll.
# POWER="off on" also measures without idroid-power's LAUNCH mode. 0.615 0.705 is the Settings
# icon on the test phone's first Home Screen page.
D=/data/local/tmp; B=$D/idroid-bench; T=/mnt/idroid-perf; I=/data/idroid; R=$I/root
POWER=${POWER:-on}
i=0; while ! mkdir $D/screen.lock 2>/dev/null; do sleep 2; i=$((i+1)); [ $i -gt 450 ] && { echo "lock busy"; exit 1; }; done
restarted=; mounted=; pid=
power() {
  [ -n "$pid" ] && kill $pid 2>/dev/null; pid=
  [ $1 = on ] || return 0
  $D/idroid-power --mode 5 >/dev/null 2>&1 & pid=$!
  sleep 0.5
}
restore() {
  power off
  $B gswipe 0.5 0.995 0.5 0.4 >/dev/null 2>&1
  if [ -n "$restarted" ]; then
    stop idroid-kernel; stop idroid-gpu; sleep 2
    for m in $mounted; do umount $m || umount -l $m; done
    # iOS's disk (sparse, 128 GiB long) and identity, as they were before the beta.
    if [ -e $I/perf-bak/ok ]; then
      toybox tar -C $I -xf $I/perf-bak/disks.tar && rm -rf $I/perf-bak
    fi
    rm -rf $I/ov
    umount $T; rmdir $T
    start idroid-gpu; start idroid-kernel
  fi
  rmdir $D/screen.lock
}
trap restore EXIT
trap 'exit 1' INT TERM HUP
over() {  # over FILE TARGET: a copy of FILE bound over TARGET, with TARGET's label
  c=$T/$(basename $2)
  cp $1 $c && chmod 755 $c && chcon $(ls -Z $2 | cut -d' ' -f1) $c && mount --bind $c $2 || exit 1
  mounted="$2 $mounted"
}
cfg=$1; shift
if [ $cfg != flashed ]; then
  hz=$1; shift
  mkdir -p $T && mount -t tmpfs -o mode=755 tmpfs $T || exit 1
  restarted=1
  stop idroid-kernel; stop idroid-gpu
  sed -e "s|--refresh [^ ]*|--refresh $hz $*|" /system_ext/bin/idroid-boot >$T/script
  if [ $cfg = beta ] || [ $cfg = full ]; then
    N=$D/idroid-beta
    over $N/libikernel.so /system_ext/bin/idroid/ikernel
    over $N/libgpuhost.so /system_ext/bin/idroid/gpuhost
    over $N/libreims_vgpu.so /system_ext/lib64/libreims_vgpu.so
    over $N/libreims_vgpu_compile.so /system_ext/lib64/libreims_vgpu_compile.so
  fi
  if [ $cfg = full ]; then
    over $N/libfwprep.so /system_ext/bin/idroid/fwprep
    over $N/guest.tar /system_ext/etc/idroid/guest.tar
    # The beta's job sets the lock screen itself (images before it lack the flag).
    grep -q -- '-lockscreen' $T/script || sed -i 's|-island-fill no$|-island-fill no -lockscreen yes|' $T/script
    rm -rf $I/ov $I/perf-bak
    mkdir -p $I/perf-bak $I/ov/up $I/ov/work || exit 1
    toybox tar -C $I -cSf $I/perf-bak/disks.tar disks device-identity.applied && touch $I/perf-bak/ok || exit 1
    chown $(stat -c %u:%g $R) $I/ov/up; chmod $(stat -c %a $R) $I/ov/up
    chcon $(ls -dZ $R | cut -d' ' -f1) $I/ov/up
    mount -t overlay -o lowerdir=$R,upperdir=$I/ov/up,workdir=$I/ov/work overlay $R || exit 1
    mounted="$R $mounted"
  fi
  [ $cfg = copy ] && sed -i 's| --display /system_ext/bin/idroid-display-relay||' $T/script
  grep -q -- "--refresh $hz" $T/script || { echo "boot script changed"; exit 1; }
  over $T/script /system_ext/bin/idroid-boot
  start idroid-gpu; start idroid-kernel
  sleep 60
fi
gpu() { cut -d' ' -f2 /sys/kernel/ged/hal/current_freqency 2>/dev/null; }  # MediaTek's: read only
power off
$B gwake >/dev/null
echo "== $cfg $hz $* $(tr '\0' ' ' </proc/$(pidof gpuhost)/cmdline) $($B temp)"
power $(echo $POWER | awk '{print $NF}')
echo "$cfg launch_cold $($B gtap 0.615 0.705 | tr '\n' ' ')"
for pass in 1 2 3; do
  for p in $POWER; do
    power $p
    (sleep 4; a=$(gpu); sleep 3; echo "$a,$(gpu)" >$D/idroid-gpu.txt) &
    r=$($B gscroll 0.5 0.75 0.5 0.3 8 | tr '\n' ' '); wait $!
    echo "$cfg scroll power=$p $r gpu=$(cat $D/idroid-gpu.txt 2>/dev/null)"
    sleep 2
  done
done
for p in $POWER $POWER $POWER; do
  power $p
  $B gswipe 0.5 0.995 0.5 0.4 >/dev/null; sleep 1
  # The Home Screen's pages back and forth: windows that move, not a list that scrolls.
  echo "$cfg pages power=$p $($B gscroll 0.8 0.5 0.2 0.5 6 | tr '\n' ' ')"
  $B gswipe 0.5 0.995 0.5 0.4 >/dev/null; sleep 1
  echo "$cfg launch_warm power=$p $($B gtap 0.615 0.705 | tr '\n' ' ')"
  sleep 1
done
tag=$(getprop log.tag.mali_platform_hal)
setprop log.tag.mali_platform_hal I
power on
t=$(date '+%m-%d %H:%M:%S.000')
r=$($B gscroll 0.5 0.75 0.5 0.3 8 | tr '\n' ' ')
echo "$cfg mali $(logcat -d -T "$t" -s mali_platform_hal | grep -c "pid=$(pidof gpuhost),") lines; $r"
setprop log.tag.mali_platform_hal "$tag"
rm -f $D/idroid-gpu.txt
