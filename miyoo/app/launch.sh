#!/bin/sh
# Mario Kart DS recompilé, sur Miyoo Mini / Mini Plus / Mini Flip. La ROM va dans rom/mkds.nds.
DIR=$(cd "$(dirname "$0")" && pwd)
cd "$DIR" || exit 1
if [ ! -f rom/mkds.nds ]; then echo "ROM absente : rom/mkds.nds" > log.txt; exit 1; fi
# Son : le SDL de la console passe par /dev/dsp, fourni par l'audioserver et libpadsp.so
unset LD_PRELOAD
if pgrep audioserver > /dev/null 2>&1; then
    for P in /mnt/SDCARD/miyoo/lib/libpadsp.so /customer/lib/libpadsp.so; do
        [ -f "$P" ] && { export LD_PRELOAD="$P"; break; }
    done
fi
export SDL_AUDIODRIVER=dsp
export LD_LIBRARY_PATH="$DIR/lib:/mnt/SDCARD/miyoo/lib:/customer/lib:/config/lib:$LD_LIBRARY_PATH"
GOV=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
AVANT=$(cat $GOV 2>/dev/null)
echo performance > $GOV 2>/dev/null
[ "$(cat /sys/devices/system/cpu/cpu1/online 2>/dev/null)" = 0 ] && echo 1 > /sys/devices/system/cpu/cpu1/online
export MKDS_IDIOMA=2   # 1 anglais, 2 français, 3 allemand, 4 italien, 5 espagnol
export MKDS_FPS=60 MKDS_ESCALA=1 MKDS_FPS_LOG=1 MKDS_MIDE=1   # mesures dans log.txt (version de test)
[ -f log.txt ] && mv -f log.txt log_avant.txt   # garde le journal précédent (extinction, plantage)
{ date; uname -a; free; } > log.txt 2>&1
./mkds >> log.txt 2>&1 &
PID=$!
trap 'kill -TERM $PID' TERM
( sleep 40; [ -d /proc/$PID ] && { echo "--- mémoire après 40 s"; grep -E 'VmRSS|VmHWM|VmSwap|Threads' /proc/$PID/status; free; } >> log.txt 2>&1 ) &
wait $PID
echo "code de sortie : $?" >> log.txt
[ -n "$AVANT" ] && echo "$AVANT" > $GOV
