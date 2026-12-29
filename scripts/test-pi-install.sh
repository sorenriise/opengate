#!/usr/bin/env bash
# Install the broker and the three services as config/README.md and
# projects/mqtt-broker/README.md describe, under a real systemd, and check that
# they start, recover and keep their data (scripts/check-pi-services.sh).
#
# For a throwaway machine only, such as a CI runner or a container: it creates
# accounts, writes /etc/mosquitto and /etc/opengate and removes nothing. It
# refuses to run where /etc/opengate exists.
#
# Usage: sudo scripts/test-pi-install.sh --throwaway-machine [build directory]
#
# The build directory holds finished programs (cmake --build), by default
# build/release. Needs the packages of the two READMEs, python3 and iproute2.
# A network namespace on a virtual cable plays an ESP32 node on the Pi's LAN.
set -euo pipefail

if [ "${1:-}" != "--throwaway-machine" ] || [ "$(id -u)" -ne 0 ]; then
  sed -n '2,14p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
fi
if [ -e /etc/opengate ]; then
  echo "/etc/opengate exists: this is not a throwaway machine" >&2
  exit 2
fi
build="$(realpath "${2:-build/release}")"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

# A documentation address (RFC 5737) in place of the Pi's LAN address.
lan_address=192.0.2.10
password="$(python3 -c 'import secrets; print(secrets.token_hex(16))')"

echo "== Broker (projects/mqtt-broker/README.md)"
systemctl stop mosquitto
cp /etc/mosquitto/mosquitto.conf /etc/mosquitto/mosquitto.conf.dist
# First the variant for a Pi that is in a second network too: bound to addresses.
sed "s/^listener 1883 0\.0\.0\.0\$/listener 1883 $lan_address\nlistener 1883 127.0.0.1/" \
  projects/mqtt-broker/mosquitto.conf.example > /etc/mosquitto/mosquitto.conf
mosquitto_passwd -b -c /etc/mosquitto/passwd opengate "$password"
chown mosquitto:mosquitto /etc/mosquitto/passwd
chmod 600 /etc/mosquitto/passwd
install -D -m 644 config/systemd/mosquitto.service.d/opengate.conf \
  /etc/systemd/system/mosquitto.service.d/opengate.conf
systemctl daemon-reload

# After a power cut the Pi can be up before its network has an address. Such a
# broker cannot listen yet and must go on trying, also past systemd's usual limit
# of 5 starts in 10 seconds.
systemctl enable mosquitto
systemctl start mosquitto || true
sleep 15
if systemctl is-active --quiet mosquitto; then
  echo "FAIL: the broker runs without the LAN address; this test proves nothing" >&2
  exit 1
fi
ip address add "$lan_address/32" dev lo
for _ in $(seq 20); do
  systemctl is-active --quiet mosquitto && break
  sleep 0.5
done
sleep 1
if ! systemctl is-active --quiet mosquitto; then
  echo "FAIL: the broker gave up before the network was there" >&2
  systemctl status --no-pager mosquitto >&2 || true
  exit 1
fi
echo "ok:   the broker waited 15 s for the LAN address and started"
ip address delete "$lan_address/32" dev lo

# From here on the file as it is: every address, now or later.
cp projects/mqtt-broker/mosquitto.conf.example /etc/mosquitto/mosquitto.conf
systemctl restart mosquitto

echo "== Services (config/README.md)"
cmake --install "$build" > /dev/null
groupadd --system opengate
install -d -m 755 /etc/opengate
for name in logger validator code-manager; do
  account="opengate-$name"
  useradd --system --gid opengate --no-create-home --shell /usr/sbin/nologin "$account"
  install -m 600 -o "$account" -g opengate "config/examples/$name.json" /etc/opengate/
  install -m 644 "config/systemd/$account.service" /etc/systemd/system/
done
systemctl daemon-reload

# An invalid configuration must stop the service, not restart it forever.
sed -i 's/"schema_version": 1/"schema_version": 99/' /etc/opengate/logger.json
systemctl start opengate-logger || true
sleep 7
state="$(systemctl show --property=ActiveState --property=ExecMainStatus --property=NRestarts \
  opengate-logger | sort | tr '\n' ' ')"
if [ "$state" != "ActiveState=failed ExecMainStatus=78 NRestarts=0 " ]; then
  echo "FAIL: with an invalid configuration the Logger is: $state" >&2
  journalctl --no-pager -u opengate-logger -n 30 >&2 || true
  exit 1
fi
if ! journalctl --no-pager -u opengate-logger | grep schema_version > /dev/null; then
  echo "FAIL: the journal does not name the wrong field" >&2
  exit 1
fi
echo "ok:   an invalid configuration stops the Logger with status 78, and the journal says why"
sed -i 's/"schema_version": 99/"schema_version": 1/' /etc/opengate/logger.json

sed -i "s/REPLACE_MQTT_PASSWORD/$password/" /etc/opengate/*.json
systemctl enable --now opengate-logger opengate-validator opengate-code-manager

# A new installation needs a moment for the first credential blocks.
sleep 5
scripts/check-pi-services.sh --restart-test --no-time-check

# A wrong password leaves a service "running". Its journal and the check must say
# what is wrong, and the check must not go on to kill services.
echo "== A login that the broker refuses"
expect() {  # expect <text> <output>
  if [[ "$2" != *"$1"* ]]; then
    printf 'FAIL: expected "%s" in:\n%s\n' "$1" "$2" >&2
    exit 1
  fi
}
sed -i "s/$password/not-the-password/" /etc/opengate/validator.json
systemctl restart opengate-validator
sleep 3
systemctl is-active --quiet opengate-validator
expect "the broker refuses the login; check mqtt_username and mqtt_password" \
  "$(journalctl --no-pager -u opengate-validator -n 20)"
output="$(scripts/check-pi-services.sh --restart-test --no-time-check || true)"
expect "FAIL: opengate-validator cannot log in: the broker refuses mqtt_username or mqtt_password" \
  "$output"
expect "ok:   opengate-logger is online at the broker" "$output"
expect "skip: it needs an installation that passes the checks above" "$output"
# Corrected, but not restarted.
sleep 1
sed -i "s/not-the-password/$password/" /etc/opengate/validator.json
output="$(scripts/check-pi-services.sh --no-time-check || true)"
expect "FAIL: opengate-validator is not online at the broker" "$output"
expect "sudo systemctl restart opengate-validator" "$output"
systemctl restart opengate-validator
sleep 3
scripts/check-pi-services.sh --no-time-check > /dev/null
echo "ok:   the journal and the check name a refused login and a missing restart"

# A node knows the Pi by its name only. The router may give the Pi another
# address at any time; the broker must not need a restart for that.
echo "== The Pi's name and a new address"
ip netns add node
ip link add pi0 type veth peer name node0 netns node
ip link set pi0 up
ip -n node address add 192.0.2.50/24 dev node0
ip -n node link set node0 up
name="$(uname -n)"
name="${name%%.*}.local"
node_login="$(mktemp -d)"
printf '%s\n' "-u opengate" "-P $password" > "$node_login/mosquitto_sub"
broker_pid="$(systemctl show --property=MainPID --value mosquitto)"
old=""
for address in "$lan_address" 192.0.2.77; do
  [ -z "$old" ] || ip address delete "$old/24" dev pi0
  ip address add "$address/24" dev pi0
  old="$address"
  answered=""
  for _ in $(seq 10); do  # Avahi announces the address after about a second
    answered="$(ip netns exec node python3 scripts/mdns_lookup.py "$name" --from 192.0.2.50 \
      2> /dev/null || true)"
    [ "$answered" != "$address" ] || break
    sleep 0.5
  done
  if [ "$answered" != "$address" ]; then
    echo "FAIL: the node finds $name at '$answered' instead of $address" >&2
    systemctl status --no-pager avahi-daemon >&2 || true
    exit 1
  fi
  XDG_CONFIG_HOME="$node_login" ip netns exec node timeout 6 \
    mosquitto_sub -h "$answered" -t opengate/check -E -W 4
  echo "ok:   a node finds $name at $address and logs in to the broker there"
done
rm -r "$node_login"
if [ "$(systemctl show --property=MainPID --value mosquitto)" != "$broker_pid" ]; then
  echo "FAIL: the broker was restarted" >&2
  exit 1
fi

# The check must name what would keep the nodes from finding the broker.
sed -i "s/^listener 1883 0\.0\.0\.0\$/listener 1883 127.0.0.1/" /etc/mosquitto/mosquitto.conf
systemctl restart mosquitto
systemctl stop avahi-daemon.socket avahi-daemon
sleep 3
output="$(scripts/check-pi-services.sh --no-time-check || true)"
expect "FAIL: the broker listens at 127.0.0.1:1883 only" "$output"
expect "FAIL: avahi-daemon is not running" "$output"
systemctl start avahi-daemon
sleep 3
output="$(scripts/check-pi-services.sh --no-time-check || true)"
expect "FAIL: $name leads to 192.0.2.77, but no broker answers there" "$output"
echo "ok:   the check names a broker that listens on one address and a missing name"
