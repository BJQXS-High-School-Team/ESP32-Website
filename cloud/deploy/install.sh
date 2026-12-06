#!/bin/sh
# Install / update the cloud backend on the server. Idempotent: every step
# either does nothing or produces the same result again.
#
#   sh /opt/esp32-cloud/cloud/deploy/install.sh
#
# It does NOT create an account, and it does NOT touch the page relay.
set -eu

SRC_DIR=$(cd "$(dirname "$0")/.." && pwd)
DEST=/opt/esp32-cloud/cloud
DATA=/var/lib/esp32-cloud

echo "== user + directories"
id -u esp32cloud >/dev/null 2>&1 || useradd --system --home "$DATA" --shell /usr/sbin/nologin esp32cloud
install -d -m 0755 /opt/esp32-cloud
install -d -m 0750 -o esp32cloud -g esp32cloud "$DATA"

echo "== code -> $DEST"
rm -rf "$DEST.new"
mkdir -p "$DEST.new"
cp -a "$SRC_DIR"/. "$DEST.new"/
rm -rf "$DEST.new/deploy"
find "$DEST.new" -name '__pycache__' -type d -prune -exec rm -rf {} +
rm -f "$DEST.new/tests"/*.pyc
chown -R root:root "$DEST.new"
# Swap in one rename so a half-copied tree is never the live one.
rm -rf "$DEST.old"
[ -d "$DEST" ] && mv "$DEST" "$DEST.old"
mv "$DEST.new" "$DEST"
rm -rf "$DEST.old"

echo "== database"
if [ ! -f "$DATA/cloud.db" ]; then
    su -s /bin/sh esp32cloud -c "python3 $DEST/main.py --data $DATA init"
else
    echo "   already there: $DATA/cloud.db"
fi

echo "== systemd"
install -m 0644 "$SRC_DIR/deploy/esp32-cloud.service" /etc/systemd/system/esp32-cloud.service
systemctl daemon-reload
systemctl enable esp32-cloud.service >/dev/null
systemctl restart esp32-cloud.service
sleep 1
systemctl --no-pager --lines=15 status esp32-cloud.service || true

echo "== health (loopback)"
curl -fsS --max-time 5 http://127.0.0.1:8094/api/v1/healthz && echo

echo
echo "next, by hand:"
echo "  python3 $DEST/main.py --data $DATA account-add <name> --role admin"
echo "  python3 $DEST/main.py --data $DATA device-add <name> --name board1"
