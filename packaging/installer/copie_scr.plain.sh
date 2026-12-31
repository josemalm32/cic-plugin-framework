#!/bin/ksh
# Instalador USB de CIC Plugin Framework (CFW) para BMW CIC HIGH. Basado en el de
# AAPlugin (cic-aa-plugin/installer). El CIC ejecuta /fs/usb0/copie_scr.sh
# (codificado) al insertar el USB con el CIC ya arrancado; un USB ya puesto al
# arrancar no se ejecuta.
#
#  1. Exporta los logs compartidos del framework y sus plugins (CFWLOGS/).
#     Con CFW/logs_only, termina después de exportar.
#  2. Instala lo que difiera de la carga del USB (CFW/):
#       HDD   /mnt/hbdebug/cicfw : runtime.so pkg.sh
#       flash /mnt/EFS_RO/Hmi/data/ro/Plugins/CFW : CFW.so CFW.xml CFW.manifest
#       alt   /mnt/hbuser/*/ro/Plugins/CFW (si existe) : CFW.xml CFW.manifest
#       entradas por plugin: Plugins/R00..R15 (solo manifest -> CFW.so; XML en $DIR/entries)
#       (menu=), para las apps instaladas en el HDD;
#       routes.ini en el HDD asocia cada entrada a su ID.
#     Antes de cambiar la flash guarda la versión anterior en el USB (CFWBACKUP/).
#  3. Con CFW/uninstall en el USB: desinstala (flash, alt y runtime; las apps de
#     /mnt/hbdebug/cicfw/apps se conservan salvo que exista CFW/uninstall_apps).
#  4. Reinicia el CIC solo si algo cambió (nunca entra en bucle).
# Informe solo en el USB: CFWINSTALL.TXT. No toca AAP ni ningún otro plugin.
# Progreso en pantalla con CFW/cfwsplash (cicfw-gfx --progress, LVGL sobre el
# layermanager, como aapsplash): lee /tmp/cfw_progress y se cierra solo.
# Instala las apps nuevas de USB /plugins/<id> y actualiza las que traen una versión mayor.
# Una app borrada desde Ajustes > CFW no vuelve sola: se reinstala desde ese menú.
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/bin:/proc/boot
export PATH
umask 022
USB=/fs/usb0
# Algunas unidades montan el USB en otro sitio: vale la carpeta de este script.
for U in "${0%/*}" "$USB" /fs/usb1 /fs/usb2 /mnt/usb0 /mnt/usb1 /fs/umass0 /fs/umass1 /mnt/umass*; do
 if [ -d "$U/CFW" ]; then USB=$U; break; fi
done
PAY="$USB/CFW"
LOG="$USB/CFWINSTALL.TXT"
DIR=/mnt/hbdebug/cicfw
EFS=/mnt/EFS_RO
PLUG=$EFS/Hmi/data/ro/Plugins
TARGET="$PLUG/CFW"
HBUSER=/mnt/hbuser
HMI=/usr/Hmi/bin/HmiMain
AAPROFILE=/mnt/hbdebug/aap/hmi_profile.txt
MAN=/tmp/cfw_manifest
V=/tmp/cfwtool
PROG=/tmp/cfw_progress
SPL=/tmp/cfwsplash
SPLOWN=/tmp/cfwsplash.owner
SPLPID=
MIN_FREE_KB=64
ABI=@ABI@
SLOTS="R00 R01 R02 R03 R04 R05 R06 R07 R08 R09 R10 R11 R12 R13 R14 R15"
[ -d "$PAY" ] || exit 0
echo "CFW installer @VERSION@" > "$LOG" || exit 80
exec >> "$LOG" 2>&1
flush() { /bin/sync 2>/dev/null; sync 2>/dev/null; }
prog() { echo "$*" > "$PROG"; }
copy_log() {
 if cp "$1" "$2.new" && mv -f "$2.new" "$2"; then
  echo "LOG_COPIED $3"
  return 0
 fi
 rm -f "$2.new"
 echo "LOG_COPY_FAIL $3"
 return 1
}
# usbdir: crea un directorio bajo $USB nivel a nivel. "mkdir -p" del CIC intenta
# crear /fs y falla con "Function not implemented" (car 2026-12-13: backup abortado).
usbdir() {
 [ -d "$1" ] && return 0
 usbdir "${1%/*}" || return 1
 mkdir "$1" 2>/dev/null || [ -d "$1" ]
}
# disk_report: espacio libre y uso por carpeta de /mnt/hbdebug (solo informe).
disk_report() {
 DR="$1"
 {
  echo "== df -k /mnt/hbdebug =="; df -k /mnt/hbdebug 2>&1
  echo "== du -sk /mnt/hbdebug/* =="; du -sk /mnt/hbdebug/* 2>&1
  echo "== du -sk $DIR/* $DIR/.slots/* $DIR/apps/* $DIR/logs/* =="
  du -sk "$DIR"/* "$DIR"/.slots/* "$DIR"/apps/* "$DIR"/logs/* 2>&1
  echo "== ls -lR $DIR/apps (3 niveles) =="; ls -l "$DIR"/apps "$DIR"/apps/* 2>&1
 } > "$DR" 2>&1
}
export_logs() {
 [ -d "$DIR" ] || return 0
 DEST="$USB/CFWLOGS"
 usbdir "$DEST" || return 1
 disk_report "$DEST/disk.txt" && echo "LOG_COPIED disk.txt"
 LOG_RESULT=0
 for B in pkg.status pkg.err pkg.log menu.log autostart.fail; do
  [ -f "$DIR/$B" ] || continue
  copy_log "$DIR/$B" "$DEST/$B" "$B" || LOG_RESULT=1
 done
 if [ -f "$DIR/logs/framework.log" ]; then
  copy_log "$DIR/logs/framework.log" "$DEST/framework.log" framework.log || LOG_RESULT=1
 elif [ -f "$DIR/runtime.log" ]; then
  copy_log "$DIR/runtime.log" "$DEST/runtime.log" runtime.log || LOG_RESULT=1
 fi
 for F in "$DIR"/logs/*/plugin.log "$DIR"/logs/*/plugin.log.1; do
  [ -f "$F" ] || continue
  PLUGIN_DIR=${F%/*}
  PLUGIN_ID=${PLUGIN_DIR##*/}
  if usbdir "$DEST/$PLUGIN_ID"; then
   copy_log "$F" "$DEST/$PLUGIN_ID/${F##*/}" "$PLUGIN_ID/${F##*/}" || LOG_RESULT=1
  else
   echo "LOG_COPY_FAIL $PLUGIN_ID/${F##*/}"
   LOG_RESULT=1
  fi
 done
 return "$LOG_RESULT"
}
if [ -f "$PAY/logs_only" ]; then
 export_logs
 RESULT=$?
 flush
 exit "$RESULT"
fi
# Espera a que el splash se cierre (sale solo 4 s después de 100 o ERR) y, si no
# devolvió la pantalla al HMI, la restaura con su archivo de dueño.
splash_end() {
 [ -n "$SPLPID" ] || return 0
 N=0
 while kill -0 "$SPLPID" 2>/dev/null && [ "$N" -lt 10 ]; do sleep 1; N=$((N + 1)); done
 kill "$SPLPID" 2>/dev/null
 [ -f "$SPLOWN" ] && "$SPL" --restore "$SPLOWN" && echo "SPLASH_RESTORED"
 rm -f "$PROG"
 SPLPID=
}
# Cualquier salida con error se muestra en pantalla. Una interrupción con la flash abierta la
# deja otra vez en solo lectura (flash_end, de slots.sh).
EFS_RW=0
finish() {
 RC=$?
 trap '' HUP INT TERM
 if [ "$EFS_RW" = 1 ]; then flash_end; fi
 if [ "$RC" != 0 ]; then prog "ERR ERROR $RC - VER / SEE CFWINSTALL.TXT"; fi
 splash_end
 flush
}
trap finish EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
date 2>/dev/null
prog "2 INICIANDO / STARTING"
rm -f "$SPLOWN"
if [ -f "$PAY/cfwsplash" ]; then
 cp "$PAY/cfwsplash" "$SPL" && chmod 755 "$SPL" && {
  LD_LIBRARY_PATH=/usr/lib:/lib:/lib/dll:/proc/boot:$LD_LIBRARY_PATH "$SPL" --progress "$PROG" --owner "$SPLOWN" </dev/null >/dev/null 2>&1 &
  SPLPID=$!; echo "SPLASH_STARTED"; }
fi

# ---- ayudante (comparar bytes, reinicio limpio) desde el USB ----
cp "$PAY/cfwtool" "$V" && chmod 755 "$V" || { echo NO_HELPER; flush; exit 81; }
"$V" verify "$V" "$PAY/cfwtool" || { echo HELPER_BAD; flush; exit 81; }
CHANGED=0

# inst SRC DST MODE: copia solo si difiere, verifica y renombra
. "$PAY/slots.sh" || exit 81

# backup: copia la carpeta CFW actual de la flash al USB (CFWBACKUP/<n>/) una vez
# por estado: si la última copia es idéntica no repite.
backup() {
 [ -f "$TARGET/CFW.so" ] || { echo "BACKUP_NONE (no habia CFW en flash)"; return 0; }
 N=1
 while [ -d "$USB/CFWBACKUP/$N" ]; do N=$((N + 1)); done
 L=$((N - 1))
 if [ "$L" -gt 0 ]; then
  SAMEB=1
  for S in so xml manifest; do "$V" verify "$USB/CFWBACKUP/$L/CFW.$S" "$TARGET/CFW.$S" || SAMEB=0; done
  [ "$SAMEB" = 1 ] && { echo "BACKUP_EXISTS CFWBACKUP/$L"; return 0; }
 fi
 usbdir "$USB/CFWBACKUP/$N" || return 1
 cp "$TARGET"/CFW.* "$USB/CFWBACKUP/$N/" || return 1
 for S in so xml manifest; do
  [ -f "$TARGET/CFW.$S" ] || continue
  "$V" verify "$USB/CFWBACKUP/$N/CFW.$S" "$TARGET/CFW.$S" || return 1
 done
 echo "BACKUP_SAVED CFWBACKUP/$N"; flush
}

# ---- 1. logs CIC -> USB ----
prog "5 GUARDANDO LOGS / SAVING LOGS"
export_logs || echo "LOG_EXPORT_INCOMPLETE"

# Limpieza opcional (CFW/clean_space): restos de scripts USB anteriores en /mnt/hbdebug
# (CicCmd*, CicRecover*, CicMenuDemo*; en el coche ocupaban 135 de 168 MB). No toca cicfw,
# aap, cicaa, cicdsp*, cictls ni core. El estado antes ya esta en CFWLOGS/disk.txt.
if [ -f "$PAY/clean_space" ]; then
 echo "CLEAN_SPACE"
 for D in /mnt/hbdebug/CicCmd* /mnt/hbdebug/CicRecover* /mnt/hbdebug/CicMenuDemo*; do
  [ -d "$D" ] || continue
  rm -rf "$D" && echo "CLEANED $D" || echo "CLEAN_FAIL $D"
 done
 flush
 df -k /mnt/hbdebug 2>&1
fi

# ---- 3. desinstalar ----
# A folder or a .txt (Windows hides the ending) asks for the same.
asked() { [ -e "$PAY/$1" ] || [ -e "$PAY/$1.txt" ]; }
if asked uninstall; then
 echo "UNINSTALL"
 prog "30 DESINSTALANDO / UNINSTALLING"
 INFLASH=0
 for R in CFW $SLOTS; do
  if [ -d "$PLUG/$R" ]; then INFLASH=1; fi
 done
 if [ "$INFLASH" = 1 ]; then
  if [ -d "$TARGET" ]; then backup || { echo BACKUP_FAILED_NO_CHANGE; flush; exit 84; }; fi
  rw || { echo REMOUNT_RW_FAIL_NO_CHANGE; flush; exit 85; }   # una sola vez para todas las carpetas
  if [ -d "$TARGET" ]; then
   rm -f "$TARGET"/CFW.* "$TARGET"/.CFW.*.new && "$V" rmdir "$TARGET" && echo "FLASH_REMOVED" || echo "FLASH_REMOVE_FAILED"
  fi
  for R in $SLOTS; do
   [ -d "$PLUG/$R" ] || continue
   rm -f "$PLUG/$R"/* && "$V" rmdir "$PLUG/$R" && echo "SLOT_REMOVED $R" || echo "SLOT_REMOVE_FAILED $R"
  done
  ro || echo REMOUNT_RO_FAIL
  CHANGED=1
 fi
 for ALT in "$HBUSER"/*/ro/Plugins; do
  for R in CFW $SLOTS; do
   [ -d "$ALT/$R" ] || continue
   rm -f "$ALT/$R"/* && "$V" rmdir "$ALT/$R" && echo "ALT_REMOVED $ALT/$R"
   CHANGED=1
  done
 done
 if [ -d "$DIR" ]; then
  rm -rf "$DIR/menu"
  rm -f "$DIR/runtime.so" "$DIR/cfwdiagd" "$DIR/cicfw-app" "$DIR/libcicfw-gfx.so" "$DIR/libcicfw-lvgl8.so.1" "$DIR/libcicfw-ui.so.1" "$DIR/LVGL-LICENCE.txt" "$DIR/pkg.sh" "$DIR/pkg.lock" "$DIR/pkg.status" "$DIR/autostart.fail" "$DIR/routes.ini" && echo "RUNTIME_REMOVED"
  if asked uninstall_apps; then
   rm -rf "$DIR" && echo "APPS_REMOVED"
  else
   echo "APPS_KEPT $DIR/apps (CFW/uninstall_apps para borrarlas)"
  fi
  CHANGED=1
 fi
 flush
 if [ "$CHANGED" = 1 ]; then
  echo "UNINSTALLED_REBOOTING"; prog "100 DESINSTALADO - REINICIANDO CIC / REMOVED - RESTARTING CIC"; splash_end; flush; "$V" sysreboot
 else
  echo "NOTHING_TO_UNINSTALL"; prog "100 NADA QUE DESINSTALAR / NOTHING TO REMOVE"
 fi
 exit 0
fi

# ---- 2. id de conector: antes de escribir nada en el CIC ----
# Connector id of the manifests. HmiMain gives an app with id 0 a free one from B1009 on; the 2009
# builds up to B1008 load it but leave it out of the menus ("Application had no valid id."). There
# CFW takes 138 and R00..R15 the next ones, or the first free ids after 138 when another plugin has one
# of those: every app needs its own. The ids of an earlier installation stay while they are free.
# CFW/connector.txt with a number on the stick sets another first id (0 = automatic).
CONN=0
CMODE=auto
BUILD=$("$V" hmibuild "$HMI" 2>>"$LOG")
# In the cars the file did not give the build (HMI_BUILD ? in the reports of 0.12.0). Then: the profile
# that Android Auto found in the running HmiMain, else the size of BMW's DSP image, which another plugin
# may hide behind its own. Without any sign of a newer build an id of its own is the safe choice: the
# newer ones take it too (CarPlay has 137 on all of them).
SRC=file
case "$BUILD" in
 B[01][0-9][0-9][0-9]-*) ;;
 *)
  SRC=none; BUILD=
  if [ -f "$AAPROFILE" ]; then
   read BUILD < "$AAPROFILE"; BUILD=${BUILD%% *}
   case "$BUILD" in B[01][0-9][0-9][0-9]-*) SRC=androidauto;; *) BUILD=;; esac
  fi
  if [ -z "$BUILD" ]; then
   DSPSIZE=$("$V" size "$EFS/DSP/DM642/dvd_dm642.bin" 2>/dev/null)
   echo "DSP_IMAGE ${DSPSIZE:-?}"
   # A list of tests, not a case inside $( ): the ksh of the CIC cannot parse that.
   case "$DSPSIZE" in 2363004|2356132|2362340|2362232|3112420|3448740) SRC=dsp_newer;; esac
  fi;;
esac
case "$SRC:$BUILD" in
 *:B0909-500-*|*:B091[0-2]-500-*|*:B100[1-8]-500-*|none:) CONN=138;;
esac
if [ -f "$PAY/connector.txt" ]; then
 CN=; read CN < "$PAY/connector.txt"
 CN=${CN%%[!0-9]*}
 if [ -n "$CN" ]; then CONN=$CN; CMODE=force; else echo "CONNECTOR_IGNORED (digits only)"; fi
fi
KEEP=0
[ -f "$DIR/menu/connector" ] && read KEEP < "$DIR/menu/connector"
case "$KEEP" in ''|*[!0-9]*) KEEP=0;; esac
N=1; for R in $SLOTS; do N=$((N + 1)); done
"$V" connector "$MAN.id" "$CMODE" "$CONN" "$KEEP" "$N" "$PLUG" "$HBUSER"/*/ro/Plugins || { echo CONNECTOR_FAILED; flush; exit 86; }
CONN=0; read CONN < "$MAN.id"; rm -f "$MAN.id"
echo "HMI_BUILD ${BUILD:-?} ($SRC) CONNECTOR $CONN"
"$V" setid "$PAY/CFW.manifest" "$MAN" "$CONN" || { echo CONNECTOR_FAILED; flush; exit 86; }

# ---- 2a. HDD ----
prog "20 INSTALANDO RUNTIME / INSTALLING RUNTIME"
mkdir -p "$DIR" "$DIR/data" "$DIR/logs" || { echo NO_HDD_DIR; flush; exit 82; }
# pkg.lock de un pkg.sh cortado (reinicio/apagado a mitad): el menu queda "ocupado"
# para siempre y no ofrece instalar (car 2026-12-13: lock del 10-12). El instalador
# USB corre al insertar, fuera de Gestionar apps: se considera huerfano.
if [ -f "$DIR/pkg.lock" ]; then
 ls -l "$DIR/pkg.lock"
 rm -f "$DIR/pkg.lock" && echo "STALE_PKG_LOCK_REMOVED" || echo "STALE_PKG_LOCK_REMOVE_FAILED"
fi
# /mnt/hbdebug es pequeno y otros plugins escriben alli sus logs. Sin sitio las copias fallaban
# una a una con un ERROR 82 sin explicar. Cuenta lo que crece cada archivo que cambia, mas el mayor:
# inst deja el .new junto al anterior mientras lo verifica. Las apps las comprueba pkg.sh.
NEED=0
BIG=0
need() {
 "$V" verify "$2" "$1" >/dev/null 2>&1 && return 0
 NEW=0; OLD=0
 for X in $(du -sk "$1" 2>/dev/null); do NEW=$X; break; done
 if [ -f "$2" ]; then for X in $(du -sk "$2" 2>/dev/null); do OLD=$X; break; done; fi
 NEED=$((NEED + NEW - OLD))
 if [ "$NEW" -gt "$BIG" ]; then BIG=$NEW; fi
}
for F in runtime.so libcicfw-gfx.so LVGL-LICENCE.txt cfwdiagd cicfw-app pkg.sh; do need "$PAY/$F" "$DIR/$F"; done
for F in slots.sh cfwtool slot.xml slot.manifest; do need "$PAY/$F" "$DIR/menu/$F"; done
NEED=$((NEED + BIG))
df_free "$DIR"
echo "HDD_FREE_KB ${FREE:-?} NEED_KB $NEED"
if [ -n "$FREE" ] && [ "$BIG" -gt 0 ] && [ "$FREE" -lt "$NEED" ]; then
 echo "HDD_FULL_NO_CHANGE (/mnt/hbdebug: necesita / needs $NEED KiB)"
 du -sk "${DIR%/*}"/* 2>/dev/null
 flush; exit 89
fi
inst "$PAY/runtime.so" "$DIR/runtime.so" 644 || { flush; exit 82; }
inst "$PAY/libcicfw-gfx.so" "$DIR/libcicfw-gfx.so" 644 || { flush; exit 82; }
inst "$PAY/LVGL-LICENCE.txt" "$DIR/LVGL-LICENCE.txt" 644 || { flush; exit 82; }
inst "$PAY/cfwdiagd" "$DIR/cfwdiagd" 755 || { flush; exit 82; }
inst "$PAY/cicfw-app" "$DIR/cicfw-app" 755 || { flush; exit 82; }
inst "$PAY/pkg.sh" "$DIR/pkg.sh" 755 || { flush; exit 82; }

# ---- 2b. flash ----
prog "50 INSTALANDO PLUGIN CFW / INSTALLING CFW PLUGIN"
src() { case "$1" in manifest) echo "$MAN";; *) echo "$PAY/CFW.$1";; esac; }
PCHG=0
for S in so xml manifest; do "$V" verify "$TARGET/CFW.$S" "$(src $S)" || PCHG=1; done
if [ "$PCHG" = 1 ]; then
 # Espacio: la flash del CIC suele ir al 99 %. Sin df legible se sigue con aviso.
 # Sin case dentro de $( ): el pdksh del CIC no lo parsea (syntax error `;;').
 efs_free
 if [ -n "$FREE" ] && [ "$FREE" -lt "$MIN_FREE_KB" ]; then
  echo "EFS_FULL_NO_CHANGE (necesita $MIN_FREE_KB KiB)"; flush; exit 87
 fi
 backup || { echo BACKUP_FAILED_NO_CHANGE; flush; exit 84; }
 flush
 rw || { echo REMOUNT_RW_FAIL_NO_CHANGE; flush; exit 85; }
 OK=1
 mkdir -p "$TARGET" || OK=0
 for S in so xml manifest; do
  [ "$OK" = 1 ] || break
  cp "$(src $S)" "$TARGET/.CFW.$S.new" && "$V" verify "$TARGET/.CFW.$S.new" "$(src $S)" || OK=0
 done
 if [ "$OK" = 1 ]; then
  for S in so xml manifest; do
   chmod 555 "$TARGET/.CFW.$S.new"
   mv -f "$TARGET/.CFW.$S.new" "$TARGET/CFW.$S" && "$V" verify "$TARGET/CFW.$S" "$(src $S)" || OK=0
  done
 fi
 rm -f "$TARGET"/.CFW.*.new
 ro || echo REMOUNT_RO_FAIL
 if [ "$OK" != 1 ]; then echo "PLUGIN_WRITE_FAILED (ver CFWBACKUP)"; ls -l "$TARGET"; flush; exit 86; fi
 echo PLUGIN_INSTALLED; CHANGED=1
else
 echo PLUGIN_SAME
fi

# Keep the menu tools on HDD for removals without USB.
mkdir -p "$DIR/menu" || exit 82
for F in slots.sh cfwtool slot.xml slot.manifest; do
 inst "$PAY/$F" "$DIR/menu/$F" 755 || exit 82
done
echo "$CONN" > "$DIR/menu/connector" || exit 82   # slots.sh, also without the USB
rm -f "$DIR"/menu/R0[0-3].so  # pre-0.9 per-entry copies of the bootstrap
# ---- 2c. apps del USB ----
# newer A B: 0 si la versión A es mayor que B. Solo números separados por puntos
# (hasta 4); cualquier otra forma no se compara y se deja al usuario.
newer() {
 case "$1$2" in *[!0-9.]*) return 1;; esac
 OLDIFS=$IFS; IFS=.
 set -- $1 : $2
 IFS=$OLDIFS
 A1=0 A2=0 A3=0 A4=0 B1=0 B2=0 B3=0 B4=0
 N=0; W=A
 for X in "$@"; do
  if [ "$X" = : ]; then W=B; N=0; continue; fi
  N=$((N + 1))
  [ "$N" -le 4 ] && [ -n "$X" ] || return 1
  eval "$W$N=$X"
 done
 for N in 1 2 3 4; do
  eval "X=\$A$N; Y=\$B$N"
  [ "$X" -gt "$Y" ] && return 0
  [ "$X" -lt "$Y" ] && return 1
 done
 return 1
}
# Nunca baja de versión ni repone una app borrada por el usuario (removed/<id>, pkg.sh). Un fallo deja la app
# anterior (pkg.sh activa al final) y no detiene la instalación de CFW.
update_apps() {
 for SRC in "$USB"/plugins/*; do
  [ -f "$SRC/plugin.ini" ] || continue
  AID=${SRC##*/}
  HAVE=
  if [ -f "$DIR/apps/$AID/active" ]; then
   read HAVE < "$DIR/apps/$AID/active"
   HAVE=${HAVE%%[!A-Za-z0-9._-]*}
  elif [ -f "$DIR/removed/$AID" ]; then
   echo "APP_REMOVED_BY_USER $AID (Settings > CFW)"; continue
  fi
  IID=; IVER=; IMIN=0
  while IFS='=' read K VAL; do
   case "$K" in
    id) IID=${VAL%%[!a-z0-9-]*};;
    version) IVER=${VAL%%[!A-Za-z0-9._-]*};;
    min_framework) IMIN=${VAL%%[!0-9]*};;
   esac
  done < "$SRC/plugin.ini"
  [ "$IID" = "$AID" ] && [ -n "$IVER" ] || { echo "APP_SKIP_BAD_INI $AID"; continue; }
  [ "$IVER" = "$HAVE" ] && { echo "APP_SAME $AID $HAVE"; continue; }
  [ -z "$HAVE" ] || newer "$IVER" "$HAVE" || { echo "APP_KEPT $AID $HAVE (USB $IVER)"; continue; }
  [ "${IMIN:-0}" -le "$ABI" ] || { echo "APP_NEEDS_CFW $AID $IVER"; continue; }
  if [ -n "$HAVE" ]; then prog "60 ACTUALIZANDO / UPDATING $AID $IVER"
  else prog "60 INSTALANDO / INSTALLING $AID $IVER"; fi
  /bin/sh "$DIR/pkg.sh" install "$SRC" "$AID" "$IVER"
  NOW=; [ -f "$DIR/apps/$AID/active" ] && read NOW < "$DIR/apps/$AID/active"
  if [ "$NOW" = "$IVER" ]; then
   if [ -n "$HAVE" ]; then echo "APP_UPDATED $AID $HAVE -> $IVER"; else echo "APP_INSTALLED $AID $IVER"; fi
   CHANGED=1
  else
   if [ -n "$HAVE" ]; then echo "APP_UPDATE_FAILED $AID $HAVE"; else echo "APP_INSTALL_FAILED $AID $IVER"; fi
   WHY=; [ -f "$DIR/pkg.status" ] && read WHY < "$DIR/pkg.status"; echo "  $WHY"
  fi
 done
 return 0
}
update_apps
# ---- 2d. entradas por plugin (R00..R15) ----
# Una entrada BMW por app, en la sección de su plugin.ini (menu=; Apps o vacío =
# Multimedia). Fuentes: apps activas del HDD. Sin sed en el CIC: cfwtool tmpl.
prog "70 ENTRADAS DE APPS / APP ENTRIES"
sync_slots || { echo SLOT_SYNC_FAILED; exit 88; }
prog "85 COMPROBANDO / CHECKING"
# ---- 2e. HmiMain alternativo en /mnt/hbuser (lee manifiestos de su propio ro) ----
for ALT in "$HBUSER"/*/ro/Plugins; do
 [ -d "$ALT" ] || continue
 mkdir -p "$ALT/CFW" || { echo "ALT_DIR_FAIL $ALT"; continue; }
 for S in xml manifest; do inst "$(src $S)" "$ALT/CFW/CFW.$S" 644; done
 ls -l "$ALT/CFW"
done
ls -l "$TARGET" "$DIR"
flush
if [ "$CHANGED" = 1 ]; then
 echo "INSTALLED_REBOOTING"
 prog "100 HECHO - REINICIANDO CIC / DONE - RESTARTING CIC"
 splash_end
 flush
 "$V" sysreboot
else
 echo "UP_TO_DATE_NO_REBOOT"
 prog "100 YA ESTABA ACTUALIZADO / ALREADY UP TO DATE"
fi
flush
exit 0
