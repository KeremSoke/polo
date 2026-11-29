#!/bin/bash
# Copyright 2026 Kerem Soke
# SPDX-License-Identifier: GPL-3.0-or-later
#
# tools/hw-soak.sh [--no-root] [--asan] USER@HOST SECONDS [SEED] [VAR=VALUE...]
#
# Runs tests/hw/hw-soak.c on a test laptop's real GPU: copies this tree to
# HOST:~/polo-hw/src, builds ~/polo-hw/build there, starts the run and copies
# its directory back to ~/.cache/polo-hc-watch/hw/HOST/STAMP.
#
# With root (the sudo password in ~/.config/polo-hw/sudo-pass, or
# sudo-pass-<last octet>), hw-agent.sh starts Polo on tty8 and fakes monitors.
# --no-root runs Polo in the active console session instead (it takes over
# that screen until the run ends) with no fake monitors. VAR=VALUE pairs go to
# the soak (HW_CONNECTORS, HW_ACTIONS, POLO_TEST_DEBUG, ...).
set -euo pipefail
root=1 asan=0
while [ $# -gt 0 ]; do
	case $1 in
	--no-root) root=0; shift ;;
	--asan) asan=1; shift ;;
	*) break ;;
	esac
done
host=$1 seconds=$2 seed=${3:-$(date +%s)}
shift 2; [ $# -gt 0 ] && shift
extra=("$@")

src=$(cd "$(dirname "$0")/.." && pwd)
stamp=$(date +%Y%m%d-%H%M%S)
local_dir=$HOME/.cache/polo-hc-watch/hw/${host#*@}/$stamp
mkdir -p "$local_dir"
pass=$HOME/.config/polo-hw/sudo-pass
[ -f "$pass-${host##*.}" ] && pass=$pass-${host##*.}
ssh_opts=(-o BatchMode=yes -i "$HOME/.ssh/id_ed25519" -i "$HOME/.ssh/id_ed25519_gitlab")
ssh_() { ssh "${ssh_opts[@]}" "$host" "$@"; }

echo "== sync and build on $host"
ssh_ "mkdir -p polo-hw/src polo-hw/runs"
rsync -e "ssh ${ssh_opts[*]}" -a --delete --exclude /build --exclude /build-* --exclude /.git \
	--exclude /subprojects/weston --exclude /.serena \
	"$src/" "$host:polo-hw/src/"
builddir=build
setup="-Dtest-protocol=true -Ddebug-kill=true"
if [ $asan = 1 ]; then
	builddir=build-asan
	setup="$setup -Db_sanitize=address,undefined -Db_lundef=false"
fi
ssh_ "cd polo-hw/src && { [ -f ../$builddir/build.ninja ] || { rm -rf ../$builddir; false; } || meson setup ../$builddir $setup > ../setup.log 2>&1 || { tail -20 ../setup.log; exit 1; }; } && nice ninja -C ../$builddir > ../build.log 2>&1 || { tail -40 ../build.log; exit 1; }"

rhome=$(ssh_ 'echo $HOME')
b=$rhome/polo-hw/$builddir
w=$b/subprojects/weston/libweston
env_vars=(
	"WESTON_MODULE_MAP=drm-backend.so=$w/backend-drm/drm-backend.so;headless-backend.so=$w/backend-headless/headless-backend.so;wayland-backend.so=$w/backend-wayland/wayland-backend.so;gl-renderer.so=$w/renderer-gl/gl-renderer.so;color-lcms.so=$w/color-lcms/color-lcms.so"
	"LD_LIBRARY_PATH=$w"
	"GSETTINGS_BACKEND=memory"
	"GSETTINGS_SCHEMA_DIR=$b/data:$b/tests/schemas"
	"POLO_SHELL_UI="
	"HW_SECONDS=$seconds"
	"HW_SEED=$seed"
	"POLO_TEST_LOG=RUNDIR/polo.log"
	"POLO_TEST_KILL=1"
	"ASAN_OPTIONS=abort_on_error=1:detect_leaks=0"
	"${extra[@]}"
)
quoted=$(printf "'%s' " "${env_vars[@]}")
rundir=polo-hw/runs/$stamp

echo "== run $seconds s, seed $seed, $([ $root = 1 ] && echo 'with fake monitors' || echo 'no root')"
if [ $root = 1 ]; then
	[ -f "$pass" ] || { echo "no $pass; use --no-root"; exit 1; }
	ssh_ "mkdir -p $rundir && cd $rundir && sudo -S -p '' bash \$HOME/polo-hw/src/tests/hw/hw-agent.sh \$PWD \$(id -un) $seconds -- \
		/usr/bin/env $(echo "$quoted" | sed "s|RUNDIR|$rhome/$rundir|g") \
		\$HOME/polo-hw/$builddir/tests/protocol/hw-soak \$HOME/polo-hw/$builddir/src/polo" < "$pass" || true
else
	ssh_ "mkdir -p $rundir && cd $rundir && \
		sid=\$(loginctl list-sessions --no-legend | awk -v u=\$(id -un) '\$3==u && \$4==\"seat0\"{print \$1}' | while read s; do [ \"\$(loginctl show-session \$s -p Active --value)\" = yes ] && echo \$s; done | head -1); \
		[ -n \"\$sid\" ] || { echo 'no active console session of this user'; exit 1; }; \
		echo session \$sid; journalctl -k -n0 --show-cursor -q > kcursor 2>/dev/null; \
		timeout -k 10 $((seconds + 120)) env XDG_SESSION_ID=\$sid HW_DIR=\$PWD $(echo "$quoted" | sed "s|RUNDIR|$rhome/$rundir|g") \
		\$HOME/polo-hw/$builddir/tests/protocol/hw-soak \$HOME/polo-hw/$builddir/src/polo > soak.out 2> soak.err; echo \$? > exit-status; \
		journalctl -k -o short-monotonic --since \"-$((seconds + 180))s\" > kernel.log 2>&1; \
		coredumpctl info --since \"-$((seconds + 180))s\" > coredumps.txt 2>&1; true" || true
fi

rsync -e "ssh ${ssh_opts[*]}" -a "$host:$rundir/" "$local_dir/"
echo "== results in $local_dir"
tail -3 "$local_dir/actions.log" 2>/dev/null || true
cat "$local_dir/exit-status" "$local_dir/unit-result.txt" 2>/dev/null || true
grep -Ei 'amdgpu|i915|xe |drm' "$local_dir/kernel.log" 2>/dev/null | grep -Ei 'error|timeout|timed out|fail|reset|hang|warn' | head -20 || true
grep -E 'Assertion|SIGABRT|SIGSEGV|crashed|ERROR: AddressSanitizer' "$local_dir"/polo.log "$local_dir"/soak.err 2>/dev/null | head -10 || true
if grep -q '\[repaint\]' "$local_dir/polo.log" 2>/dev/null; then
	echo "== plane coverage"
	grep -oE 'paint node .* on (primary|overlay|cursor) plane' "$local_dir/polo.log" | grep -oE '(primary|overlay|cursor) plane' | sort | uniq -c
	grep -oE 'Using [a-z-]+ composition' "$local_dir/polo.log" | sort | uniq -c
fi
