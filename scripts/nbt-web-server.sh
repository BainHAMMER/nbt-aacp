#!/bin/sh
# "Enable web server" (Advanced, 2026-12-16; docs/REMOTE.md): nbt_remote runs while the package has the file web-server, and
# not at all without it. Run by the plugin when the box is ticked or unticked, or the settings are reset (no argument), and
# by boot.sh (boot). It makes what runs fit the file, one at a time, so the last change wins.
# nbt_remote --service only waits for a connection (no CPU); what it needs of the car it opens while somebody is connected.
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
case $0 in */*) S=${0%/*} ;; *) S=. ;; esac
R=/fs/ram3/nbt-web-server
LOG=/fs/ram3/nbt-web-server.log
LOCK=/fs/ram3/nbt-web-server.lock
running() { pidin -p nbt_remote arg 2>/dev/null | grep -q nbt_remote; }

if test "$1" = boot; then sleep 30; fi     # the head unit has enough to do at its start
n=0
while ! mkdir $LOCK 2>/dev/null; do
  n=$((n+1))
  if test $n -gt 30; then break; fi        # left by one that was killed
  sleep 1
done
CERT=$P/remote.pem                         # https: made when the server is enabled, deleted when it is not
if test -e $P/web-server -a ! -e $P/disabled; then
  if ! test -s $CERT -a -f $S/nbt_remote; then
    mkdir -p $R
    cp $S/nbt_remote $R/nbt_remote.cert && chmod 700 $R/nbt_remote.cert && $R/nbt_remote.cert --make-cert $CERT >> $LOG 2>&1
    rm -f $R/nbt_remote.cert
  fi
  if running; then
    echo "`date +%T` runs already" >> $LOG
  elif test -f $S/nbt_remote; then
    mkdir -p $R
    cp $S/nbt_remote $R/nbt_remote && chmod 700 $R/nbt_remote
    (cd $R; LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib $R/nbt_remote --service </dev/null >> $LOG 2>&1 &)
    echo "`date +%T` started" >> $LOG
  fi
else
  rm -f $CERT
  if running; then
    slay -f -Q -s TERM nbt_remote          # lets go of held keys, ends its picture
    n=0
    while running && test $n -lt 10; do sleep 1; n=$((n+1)); done
    if running; then slay -f -Q -s KILL nbt_remote; fi
    rm -rf /fs/ram3/nbt-web-server
    echo "`date +%T` stopped" >> $LOG
  fi
fi
rmdir $LOCK 2>/dev/null
exit 0
