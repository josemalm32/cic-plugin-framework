#!/bin/sh
# CFW plugin installer (docs/develop/plugins.md). Launched by runtime.so as a separate
# process; never runs on the HMI thread. One operation at a time (pkg.lock).
#   sh pkg.sh install <src-dir> <id> <version>
#   sh pkg.sh remove <id>
# id and version are validated by the runtime ([a-z0-9-] / [A-Za-z0-9._-]).
PATH=/bin:/usr/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin:/opt/bin:$PATH
case "$0" in */*) root=${0%/*} ;; *) root=. ;; esac
lock=$root/pkg.lock
status=$root/pkg.status
apps=$root/apps
pkglog=/dev/null
menulog=/dev/null
err=/dev/null
if [ -f "$root/logs.on" ]; then
    pkglog=$root/pkg.log
    menulog=$root/menu.log
    err=$root/pkg.err
fi

if ! (set -C; : > "$lock") 2>/dev/null; then
    echo "busy $1" >> "$pkglog"
    exit 1
fi
tool=$root/menu/cfwtool
phase() { echo "$op $id $*" >> "$pkglog"; }
persist() {
    if [ -f "$tool" ]; then "$tool" sync; else sync; fi
}
finish() {
    rm -f "$lock" && persist || {
        echo "error $op $id unlock-sync" > "$status"
        exit 1
    }
}
trap finish 0
trap 'exit 129' 1
trap 'exit 130' 2
trap 'exit 143' 15
rm -f "$status" || exit 1

# Leftovers of an earlier failed removal: app folders without an active file.
for d in "$apps"/*; do
    [ -d "$d" ] && [ ! -f "$d/active" ] && rm -rf "$d"
done

fail() {
    phase "error $1"
    echo "error $op $id $1" > "$status"
    exit 1
}

op=$1
case "$op" in
install)
    src=$2 id=$3 ver=$4
    [ -n "$src" ] && [ -n "$id" ] && [ -n "$ver" ] || fail args
    [ -f "$src/plugin.ini" ] || fail no-plugin.ini
    dir=$apps/$id
    [ -d "$apps" ] || mkdir "$apps" || fail mkdir
    [ -d "$dir" ] || mkdir "$dir" || fail mkdir
    rm -rf "$dir/$ver.tmp"
    # Espacio: /mnt/hbdebug es pequeno. Se compara lo que ocupa el origen con lo libre
    # antes de copiar.
    need=0
    for x in $(du -sk "$src" 2>/dev/null); do need=$x; break; done
    rm -rf "$dir"/*.tmp
    free=
    df -k "$root" > "$root/pkg.df" 2>/dev/null
    while read a b c d e; do
        case "$d" in *[!0-9]*|"") ;; *) free=$d ;; esac
    done < "$root/pkg.df"
    rm -f "$root/pkg.df"
    if [ -n "$free" ] && [ "$need" -gt "$free" ]; then
        { echo "need=${need}KB free=${free}KB"; du -sk "$root"/* "$apps"/* 2>&1; } > "$err"
        fail "no-space need=${need}KB free=${free}KB"
    fi
    phase "copy $ver"
    if ! cp -R "$src" "$dir/$ver.tmp" 2> "$err"; then
        # Keep the reason: the first stderr line goes into pkg.status, the rest stays in pkg.err.
        { echo "src=$src"; echo "dst=$dir/$ver.tmp"; ls -ld "$dir" "$dir/$ver.tmp"; } >> "$err" 2>&1
        read why < "$err"
        rm -rf "$dir/$ver.tmp"
        fail "copy: $why"
    fi
    phase verify
    if [ -f "$tool" ]; then
        "$tool" verify-tree "$src" "$dir/$ver.tmp" 2>> "$err" || fail verify
    else
        # Standalone host lab without the CIC helper.
        diff -r "$src" "$dir/$ver.tmp" 2>> "$err" || fail verify
    fi
    phase activate
    for f in "$dir/$ver.tmp"/*; do
        [ -f "$f" ] && chmod +x "$f"
    done
    rm -rf "$dir/$ver"
    mv "$dir/$ver.tmp" "$dir/$ver" || fail rename
    echo "$ver" > "$dir/active.tmp" || fail active
    mv -f "$dir/active.tmp" "$dir/active" || fail active
    # Old versions go only once the new one is active.
    for d in "$dir"/*; do
        n=${d##*/}
        [ "$n" = active ] || [ "$n" = "$ver" ] || rm -rf "$d"
    done
    rm -f "$root/removed/$id"
    rm -f "$root/autostart.fail"   # app nueva: el autoarranque vuelve a intentarse
    result="ok install $id $ver"
    ;;
remove)
    id=$2
    [ -n "$id" ] || fail args
    [ -d "$apps/$id" ] || fail not-installed
    phase remove
    # The USB installer does not bring back what the user removed.
    [ -d "$root/removed" ] || mkdir "$root/removed"
    : > "$root/removed/$id"
    # Drop active first: the runtime stops listing the app at once.
    rm -f "$apps/$id/active" || fail remove
    rm -f "$root/autostart.fail"
    rm -rf "$apps/$id" || fail remove
    result="ok remove $id"
    ;;
*)
    id=-
    fail unknown-op
    ;;
esac

# Run under pkg.lock, outside HmiMain. Never reboot from the worker.
phase menu
if [ -f "$root/menu/slots.sh" ]; then
 (
  DIR=$root
  PAY=$DIR/menu
  V=$PAY/cfwtool
  EFS=/mnt/EFS_RO
  PLUG=$EFS/Hmi/data/ro/Plugins
  HBUSER=/mnt/hbuser
  SLOTS="R00 R01 R02 R03 R04 R05 R06 R07 R08 R09 R10 R11 R12 R13 R14 R15"
  MIN_FREE_KB=64
  CHANGED=0
  RESTART=0
  flush() { persist; }
  . "$PAY/slots.sh" || exit 1
  trap 'if [ "$EFS_RW" = 1 ]; then ro; fi' 0
  trap 'exit 129' 1
  trap 'exit 130' 2
  trap 'exit 143' 15
  sync_slots || exit 1
  # Only new manifests need HmiMain to start again; it follows the rest by itself.
  if [ "$RESTART" = 1 ]; then : > /tmp/cfw_menu_restart || exit 1; fi
  if [ "$CHANGED" = 1 ]; then flush; fi
 ) > "$menulog" 2>&1 || fail menu-sync
fi

phase sync
persist || fail sync
if [ "$op" = install ]; then
    read active < "$dir/active" && [ "$active" = "$ver" ] &&
        [ -f "$dir/$ver/plugin.ini" ] || fail check-active
fi
phase "$result"
echo "$result" > "$status.tmp" && mv -f "$status.tmp" "$status" || fail status
persist || fail sync-status
