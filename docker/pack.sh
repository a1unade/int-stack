#!/bin/sh
set -eu
output=${1:?usage: pack.sh OUTPUT}
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT HUP INT TERM
mkdir -p "$root/bin" "$root/dev" "$root/proc" "$root/sys" "$root/tmp" "$root/root"
cp "${BUSYBOX:-/bin/busybox}" "$root/bin/busybox"
for applet in $("$root/bin/busybox" --list); do
    [ "$applet" = busybox ] || ln -s busybox "$root/bin/$applet"
done
cp kernel_stack "$root/bin/kernel_stack"
cp int_stack.ko "$root/int_stack.ko"
cp docker/init "$root/init"
cp docker/demo-basic docker/demo-resize "$root/bin/"
chmod +x "$root/init" "$root/bin/demo-basic" "$root/bin/demo-resize"
(cd "$root" && find . -print0 | cpio --null -o --format=newc --owner=0:0) | gzip -9 > "$output"
