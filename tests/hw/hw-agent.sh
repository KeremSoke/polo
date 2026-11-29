#!/bin/bash
# Copyright 2026 Kerem Soke
# SPDX-License-Identifier: GPL-3.0-or-later
#
# hw-agent.sh RUNDIR USER SECONDS -- COMMAND...
#
# Run as root on a test laptop. Starts COMMAND as USER in a logind session on
# tty8 and switches to it, so Polo gets DRM master like a normal login, then
# serves the soak's requests on RUNDIR/cmd (replies on RUNDIR/reply):
#   edid CONN FILE|reset    EDID override (FILE inside RUNDIR)
#   force CONN on|off|detect
#   vt N
#   ping
# Only external connectors (HDMI, DP, DVI, VGA) are accepted. On exit every
# override and forced connector is reset, the VT that was active comes back
# and the kernel log of the run is saved in RUNDIR.
set -u
rundir=$(realpath "$1")
user=$2
seconds=$3
shift 4

unit=polo-hw-$$
start=$(date +%s)
prev_vt=$(sed 's/^tty//' /sys/class/tty/tty0/active)
declare -A touched=()

debugfs_dir() {
	local d
	for d in /sys/kernel/debug/dri/*/; do
		[ -d "$d$1" ] && { echo "$d$1"; return 0; }
	done
	return 1
}

restore() {
	local c dir
	systemctl stop "$unit" 2>/dev/null
	systemctl reset-failed "$unit" 2>/dev/null
	for c in "${!touched[@]}"; do
		dir=$(debugfs_dir "$c") && printf reset > "$dir/edid_override" 2>/dev/null
		for s in /sys/class/drm/card*-"$c"/status; do
			echo detect > "$s" 2>/dev/null
		done
		hotplug "$c" 0
	done
	chvt "$prev_vt" 2>/dev/null
	journalctl -k -o short-monotonic --since "@$start" > "$rundir/kernel.log" 2>&1
	coredumpctl info --since "@$start" > "$rundir/coredumps.txt" 2>&1
	chown -R "$user:" "$rundir"
}
trap restore EXIT
trap 'exit 1' INT TERM HUP

# Writing the sysfs status sends no uevent on amdgpu; its debugfs
# trigger_hotplug does, as a real HPD would.
hotplug() {
	local dir
	dir=$(debugfs_dir "$1") || return 0
	[ -w "$dir/trigger_hotplug" ] && echo "$2" > "$dir/trigger_hotplug" 2>/dev/null
	return 0
}

valid_connector() {
	[[ $1 =~ ^(HDMI-A|HDMI-B|DP|DVI-D|DVI-I|VGA)-[0-9]+$ ]] || return 1
	compgen -G "/sys/class/drm/card*-$1" > /dev/null
}

handle() {
	local verb=$1 conn=${2:-} arg=${3:-} dir file s
	case $verb in
	ping)
		echo ok ;;
	vt)
		[[ $conn =~ ^([1-9]|1[0-2])$ ]] || { echo "err bad vt"; return; }
		chvt "$conn" && echo ok || echo "err chvt" ;;
	edid)
		valid_connector "$conn" || { echo "err bad connector"; return; }
		dir=$(debugfs_dir "$conn") || { echo "err no debugfs"; return; }
		touched[$conn]=1
		if [ "$arg" = reset ]; then
			printf reset > "$dir/edid_override" 2>/dev/null && echo ok || echo "err reset"
			return
		fi
		file=$(realpath -e "$arg" 2>/dev/null) || { echo "err no file"; return; }
		[[ $file == "$rundir"/* ]] || { echo "err file outside rundir"; return; }
		cat "$file" > "$dir/edid_override" 2>/dev/null && echo ok || echo "err rejected"
		;;
	force)
		valid_connector "$conn" || { echo "err bad connector"; return; }
		[[ $arg =~ ^(on|off|detect)$ ]] || { echo "err bad state"; return; }
		touched[$conn]=1
		for s in /sys/class/drm/card*-"$conn"/status; do
			echo "$arg" > "$s" 2>/dev/null || { echo "err write"; return; }
		done
		hotplug "$conn" "$([ "$arg" = on ] && echo 1 || echo 0)"
		echo ok ;;
	*)
		echo "err unknown" ;;
	esac
}

rm -f "$rundir/cmd" "$rundir/reply"
mkfifo -m 600 "$rundir/cmd" "$rundir/reply"
chown "$user:" "$rundir/cmd" "$rundir/reply"
exec 3<> "$rundir/cmd" 4<> "$rundir/reply"

systemd-run --quiet --unit "$unit" \
	-p PAMName=login -p User="$user" -p TTYPath=/dev/tty8 \
	-p StandardInput=tty -p StandardOutput=file:"$rundir/soak.out" \
	-p StandardError=file:"$rundir/soak.err" \
	-p TTYReset=yes -p TTYVHangup=yes -p TTYVTDisallocate=yes \
	-p WorkingDirectory="$rundir" -p RuntimeMaxSec="$((seconds + 120))" \
	--setenv=HW_DIR="$rundir" "$@" || exit 1
chvt 8

while systemctl is-active --quiet "$unit"; do
	if read -r -t 1 -u 3 line; then
		echo "$(date +%s.%N) $line" >> "$rundir/agent.log"
		# shellcheck disable=SC2086
		handle $line >&4
	fi
done
systemctl show "$unit" -p Result -p ExecMainStatus -p ExecMainCode > "$rundir/unit-result.txt" 2>&1
