#!/bin/sh
# Started by hub_btstack.service, then becomes hub_btstack. It waits first:
# - while Bluetooth is off in the web UI (bt_disabled.conf: hub_daemon then kills hub_btstack and
#   systemd starts this again),
# - while a tool holds /tmp/hub_btstack.lock (at most 120 s, as init.sh on the Hub),
# - for hci0, which hciuart brings up late at boot (at most 60 s: then hub_btstack starts anyway
#   and logs that it found no controller).
_lock=0
_hci=0
while :; do
  if [ -f /data/harmony/bt_disabled.conf ]; then
    _hci=0
    sleep 5
    continue
  fi
  if [ -f /tmp/hub_btstack.lock ]; then
    _lock=$((_lock + 5))
    if [ "$_lock" -ge 120 ]; then
      echo "/tmp/hub_btstack.lock older than 120 s, removing it"
      rm -f /tmp/hub_btstack.lock
    fi
    sleep 5
    continue
  fi
  [ -e /sys/class/bluetooth/hci0 ] && break
  [ "$_hci" -ge 60 ] && { echo "no hci0 after 60 s, starting hub_btstack anyway"; break; }
  sleep 1
  _hci=$((_hci + 1))
done
exec /data/harmony/bin/hub_btstack
