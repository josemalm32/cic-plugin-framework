# Shared by the USB installer and the package worker.
inst() {
 if "$V" verify "$2" "$1"; then echo "SAME $2"; return 0; fi
 cp "$1" "$2.new" || { echo "CP_FAIL $2"; rm -f "$2.new"; return 1; }
 "$V" verify "$2.new" "$1" || { echo "VERIFY_FAIL $2"; rm -f "$2.new"; return 1; }
 chmod "$3" "$2.new"
 mv -f "$2.new" "$2" || { echo "MV_FAIL $2"; return 1; }
 "$V" verify "$2" "$1" || { echo "FINAL_FAIL $2"; return 1; }
 echo "INSTALLED $2"; CHANGED=1
}

# EFS_RW=1 while the flash is writable: whoever is interrupted has to close it (flash_end).
EFS_RW=0
rw() { EFS_RW=1; mount -uw "$EFS" || mount -u -w /dev/fs0p3 "$EFS" || { EFS_RW=0; return 1; }; }
ro() { flush; mount -ur "$EFS" || mount -u -r /dev/fs0p3 "$EFS" || return 1; EFS_RW=0; flush; }
flash_end() {
 if [ "$EFS_RW" = 1 ]; then
  if ro; then echo FLASH_CLOSED; else echo REMOUNT_RO_FAIL; fi
 fi
}

# df_free PATH: FREE = KiB libres donde esta PATH (vacío si df no se puede leer).
df_free() {
 FREE=
 df -k "$1" > /tmp/cfw_df 2>/dev/null
 while read A B C D E; do
  case "$D" in
   *[!0-9]*|"") ;;
   *) FREE=$D;;
  esac
 done < /tmp/cfw_df
 rm -f /tmp/cfw_df
}
efs_free() { df_free "$EFS"; echo "EFS_FREE_KB ${FREE:-?}"; }

sync_slots() {
WANT="$DIR/.slots"  # /tmp has no directories on the CIC (mkdir: Function not implemented)
rm -rf "$WANT"; mkdir "$WANT" || { echo NO_TMP_SLOTS; return 1; }
: > "$WANT/routes.ini" || return 1
SEEN=" "
NSLOT=0
# An app keeps its entry number: HmiMain changes entries one by one while it runs.
KEEP=" "
if [ -f "$DIR/routes.ini" ]; then
 while IFS='=' read K VAL; do
  VAL=${VAL%%[!a-z0-9-]*}
  case " $SLOTS " in *" $K "*) ;; *) continue;; esac
  [ -n "$VAL" ] && [ -f "$DIR/apps/$VAL/active" ] && KEEP="$KEEP$K=$VAL "
 done < "$DIR/routes.ini"
fi
# HmiMain keeps the title and the section of an entry until it starts again. The XML it read first
# since then stays in /tmp (RAM), one file per entry.
ROWS=/tmp/cfw_row_
for R in $SLOTS; do
 if [ -f "$DIR/entries/$R.xml" ] && [ ! -f "$ROWS$R" ]; then
  cp "$DIR/entries/$R.xml" "$ROWS$R" || return 1
 fi
done
entry_xml() { "$V" tmpl "$PAY/slot.xml" "$WANT/$1.xml" "$PMENU" "$PNAME" "$1"; }
# Free entries, best first: its own removed one, one without a title yet, any other.
free_entry() {
 for WAY in same new any; do
  for S in $SLOTS; do
   [ -d "$WANT/$S" ] && continue
   case "$KEEP" in *" $S="*) continue;; esac
   if [ "$WAY" = same ]; then
    [ -f "$ROWS$S" ] && entry_xml "$S" && "$V" verify "$ROWS$S" "$WANT/$S.xml" || continue
   elif [ "$WAY" = new ]; then
    [ -f "$ROWS$S" ] && continue
   fi
   R=$S; return 0
  done
 done
}
add_slot() {
 PID=; PNAME=; PMENU=
 while IFS='=' read K VAL; do
  case "$K" in
   id) PID=$VAL;;
   name) PNAME=$VAL;;
   menu) PMENU=$VAL;;
  esac
 done < "$1"
 PID=${PID%%[!a-z0-9-]*}
 [ -n "$PID" ] && [ -n "$PNAME" ] || { echo "SLOT_SKIP_BAD_INI $1"; return 0; }
 case "$SEEN" in *" $PID "*) return 0;; esac
 case "$PMENU" in
  VehicleInformation*) PMENU=VehicleInformation;;
  Settings*) PMENU=Settings;;
  Navigation*) PMENU=Navigation;;
  Radio*) PMENU=Radio;;
  Phone*) PMENU=Phone;;
  OnlineServices*) PMENU=OnlineServices;;
  Addressbook*) PMENU=Addressbook;;
  *) PMENU=Multimedia;;
 esac
 R=
 for S in $SLOTS; do
  case "$KEEP" in *" $S=$PID "*) R=$S; break;; esac
 done
 [ -n "$R" ] || free_entry
 if [ -z "$R" ]; then echo "SLOT_LIMIT $PID (max $NSLOT entries; open it from Settings > CFW)"; return 0; fi
 NSLOT=$((NSLOT + 1))
 SEEN="$SEEN$PID "
 mkdir "$WANT/$R" &&
 entry_xml "$R" || {
  echo "SLOT_BUILD_FAIL $PID"; return 1; }
 echo "$R=$PID" >> "$WANT/routes.ini" || return 1
 echo "SLOT $R $PMENU $PID"
}
for A in "$DIR"/apps/*/active; do
 [ -f "$A" ] || continue
 read VER < "$A"
 VER=${VER%%[!A-Za-z0-9._-]*}
 [ -f "${A%/active}/$VER/plugin.ini" ] && { add_slot "${A%/active}/$VER/plugin.ini" || return 1; }
done
# CFW 0.9: a flash entry is only its manifest, which loads CFW.so and reads its XML from
# $DIR/entries on the HDD (deferred start in the bootstrap). Older entries also carried
# Rnn.so and Rnn.xml in flash: they are removed here.
mkdir -p "$DIR/entries" || { echo ENTRIES_DIR_FAIL; return 1; }
# Before the XML: a new entry can be opened as soon as its XML is there.
inst "$WANT/routes.ini" "$DIR/routes.ini" 644 || { echo ROUTES_WRITE_FAILED; return 1; }
for R in $SLOTS; do
 if [ -d "$WANT/$R" ]; then
  if [ -f "$ROWS$R" ] && ! "$V" verify "$ROWS$R" "$WANT/$R.xml"; then RESTART=1; echo "ENTRY_TITLE $R"; fi
  inst "$WANT/$R.xml" "$DIR/entries/$R.xml" 644 || { echo "ENTRY_XML_FAIL $R"; return 1; }
 elif [ -f "$DIR/entries/$R.xml" ]; then
  rm -f "$DIR/entries/$R.xml" && echo "ENTRY_XML_REMOVED $R"
 fi
done
# Every entry has its manifest in flash, also the unused ones: HmiMain only reads manifests while
# it starts, and shows an entry while its XML is there. Installing an app then needs no restart.
slot_changes() {
 SCHG=0
 for R in $SLOTS; do
  if [ -f "$WANT/$R.manifest" ]; then
   "$V" verify "$PLUG/$R/$R.manifest" "$WANT/$R.manifest" || SCHG=1
   { [ -f "$PLUG/$R/$R.so" ] || [ -f "$PLUG/$R/$R.xml" ]; } && SCHG=1
  elif [ -d "$PLUG/$R" ]; then
   SCHG=1
  fi
 done
}
# Connector ids: $DIR/menu/connector holds the one of CFW (written by the USB installer) and the
# entries take the next ones. HmiMain keeps its apps by id, so two entries cannot share one.
CONN=0
[ -f "$DIR/menu/connector" ] && read CONN < "$DIR/menu/connector"
case "$CONN" in ''|*[!0-9]*) CONN=0;; esac
for R in $SLOTS; do
 "$V" tmpl "$PAY/slot.manifest" "$WANT/$R.manifest" - - "$R" || { echo "SLOT_BUILD_FAIL $R"; return 1; }
 if [ "$CONN" -gt 0 ]; then
  CONN=$((CONN + 1))
  mv -f "$WANT/$R.manifest" "$WANT/$R.id0" && "$V" setid "$WANT/$R.id0" "$WANT/$R.manifest" "$CONN" &&
  rm -f "$WANT/$R.id0" || { echo "SLOT_ID_FAIL $R"; return 1; }
 fi
done
slot_changes
if [ "$SCHG" = 1 ]; then
 efs_free
 if [ -n "$FREE" ] && [ "$FREE" -lt $((MIN_FREE_KB + 32)) ]; then
  echo "EFS_LOW_ONLY_USED_SLOTS"
  for R in $SLOTS; do
   [ -d "$WANT/$R" ] || [ -f "$PLUG/$R/$R.manifest" ] || rm -f "$WANT/$R.manifest"
  done
  slot_changes
 fi
fi
if [ "$SCHG" = 1 ]; then
 if [ -n "$FREE" ] && [ "$FREE" -lt $((MIN_FREE_KB + 2 * NSLOT)) ]; then
  echo EFS_FULL_NO_SLOTS; return 1
 elif rw; then
  OK=1
  for R in $SLOTS; do
   if [ -f "$WANT/$R.manifest" ]; then
    mkdir -p "$PLUG/$R" || OK=0
    # old layout: free the flash first; the manifest switches the entry to CFW.so
    [ "$OK" = 1 ] && rm -f "$PLUG/$R/$R.so" "$PLUG/$R/$R.xml" "$PLUG/$R"/.$R.*.new
    S=manifest
    if [ "$OK" = 1 ] && ! "$V" verify "$PLUG/$R/$R.$S" "$WANT/$R.$S"; then
     cp "$WANT/$R.$S" "$PLUG/$R/.$R.$S.new" && chmod 555 "$PLUG/$R/.$R.$S.new" &&
     mv -f "$PLUG/$R/.$R.$S.new" "$PLUG/$R/$R.$S" && "$V" verify "$PLUG/$R/$R.$S" "$WANT/$R.$S" || OK=0
    fi
   elif [ -d "$PLUG/$R" ]; then
    rm -f "$PLUG/$R"/* && "$V" rmdir "$PLUG/$R" && echo "SLOT_REMOVED $R" || OK=0
   fi
  done
  ro || return 1
  if [ "$OK" = 1 ]; then echo SLOTS_INSTALLED; else echo "SLOTS_WRITE_FAILED"; ls -l "$PLUG"; return 1; fi
  CHANGED=1; RESTART=1
 else
  echo "REMOUNT_RW_FAIL_NO_SLOTS"; return 1
 fi
else
 echo SLOTS_SAME
fi

for ALT in "$HBUSER"/*/ro/Plugins; do
 [ -d "$ALT" ] || continue
 for R in $SLOTS; do
  if [ -f "$WANT/$R.manifest" ]; then
   "$V" verify "$ALT/$R/$R.manifest" "$WANT/$R.manifest" || RESTART=1
   mkdir -p "$ALT/$R" && inst "$WANT/$R.manifest" "$ALT/$R/$R.manifest" 644 || return 1
   [ -f "$ALT/$R/$R.xml" ] && { rm -f "$ALT/$R/$R.xml"; CHANGED=1; }
  elif [ -d "$ALT/$R" ]; then
   rm -f "$ALT/$R"/* && "$V" rmdir "$ALT/$R" && echo "ALT_REMOVED $ALT/$R" || return 1; CHANGED=1
  fi
 done
done
return 0
}
