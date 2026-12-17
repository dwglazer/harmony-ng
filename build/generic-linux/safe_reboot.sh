#!/bin/sh
# generic-linux: the web UI's restart (POST /api/system-action reboot), through systemd
exec systemctl reboot
