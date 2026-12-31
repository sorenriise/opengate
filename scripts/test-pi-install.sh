#!/usr/bin/env bash
# Install OpenGate with install.sh under a real systemd, as docs/INSTALL-PI5.md
# describes, run it again in the situations it has to handle, and check that the
# broker and the services start, recover and keep their data
# (scripts/check-pi-services.sh).
#
# For a throwaway machine only, such as a CI runner or a container: it creates
# accounts, writes /etc/mosquitto and /etc/opengate and removes nothing. It
# refuses to run where /etc/opengate exists.
#
# Usage: sudo scripts/test-pi-install.sh --throwaway-machine
#
# A network namespace on a virtual cable plays an ESP32 node on the Pi's LAN.
set -euo pipefail

if [ "${1:-}" != "--throwaway-machine" ] || [ "$(id -u)" -ne 0 ]; then
  sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
  exit 2
fi
if [ -e /etc/opengate ]; then
  echo "/etc/opengate exists: this is not a throwaway machine" >&2
  exit 2
fi
cd "$(dirname "${BASH_SOURCE[0]}")/.."

fail() {
  echo "FAIL: $*" >&2
  exit 1
}
expect() {  # expect <text> <output>
  if [[ "$2" != *"$1"* ]]; then
    printf 'FAIL: expected "%s" in:\n%s\n' "$1" "$2" >&2
    exit 1
  fi
}
# The script belongs to an ordinary user, who may use sudo without a password.
as_user() {
  if [ -n "${SUDO_USER:-}" ]; then sudo -H -u "$SUDO_USER" env -u SUDO_USER "$@"; else "$@"; fi
}
install_again() { as_user ./install.sh --skip-tests --no-time-check "$@" < /dev/null 2>&1; }
site_files() { sha256sum /etc/opengate/*.json /etc/mosquitto/passwd /etc/mosquitto/mosquitto.conf; }
blocks() { sha256sum /var/lib/opengate/validator-main/block-*.bin; }
main_pid() { systemctl show --property=MainPID --value "$1"; }
password_of() {
  python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["mqtt_password"])' \
    "/etc/opengate/$1.json"
}

echo "== First installation"
as_user ./install.sh --area main --site ci --no-time-check < /dev/null
password="$(password_of logger)"
[ "${#password}" -ge 16 ] || fail "no password was generated"
echo "ok:   install.sh built, tested, installed and checked everything"

echo "== Installing again"
files="$(site_files)"
stored="$(blocks)"
broker_pid="$(main_pid mosquitto)"
# As after an installation that was interrupted between two files.
rm /etc/opengate/code-manager.json
install_again
[ "$(site_files)" = "$files" ] || fail "the second installation changed the site's files"
[ "$(blocks)" = "$stored" ] || fail "the second installation changed the stored blocks"
[ "$(main_pid mosquitto)" = "$broker_pid" ] || fail "the broker was restarted without a reason"
echo "ok:   a second installation completes the files and keeps what is there"

install_again --new-password
for name in logger validator code-manager; do
  [ "$(password_of "$name")" != "$password" ] || fail "$name.json has the old password"
done
password="$(password_of logger)"
echo "ok:   a new password is set in the broker and in all services"

validator_pid="$(main_pid opengate-validator)"
sed -i 's/"schema_version": 1/"schema_version": 99/' /etc/opengate/logger.json
if output="$(install_again)"; then fail "an invalid configuration was accepted"; fi
expect "schema_version" "$output"
expect "The broker and the services were not changed" "$output"
[ "$(main_pid opengate-validator)" = "$validator_pid" ] || fail "a service was restarted"
sed -i 's/"schema_version": 99/"schema_version": 1/' /etc/opengate/logger.json
echo "ok:   an invalid configuration stops the installation before it changes anything"

# A documentation address (RFC 5737) in place of the Pi's LAN address.
lan_address=192.0.2.10

echo "== A broker bound to addresses"
# The variant for a Pi that is in a second network too.
sed -i "s/^listener 1883 0\.0\.0\.0\$/listener 1883 $lan_address\nlistener 1883 127.0.0.1/" \
  /etc/mosquitto/mosquitto.conf
# After a power cut the Pi can be up before its network has an address. Such a
# broker cannot listen yet and must go on trying, also past systemd's usual limit
# of 5 starts in 10 seconds.
systemctl restart mosquitto || true
sleep 15
if systemctl is-active --quiet mosquitto; then
  fail "the broker runs without the LAN address; this test proves nothing"
fi
ip address add "$lan_address/32" dev lo
for _ in $(seq 20); do
  systemctl is-active --quiet mosquitto && break
  sleep 0.5
done
sleep 1
if ! systemctl is-active --quiet mosquitto; then
  systemctl status --no-pager mosquitto >&2 || true
  fail "the broker gave up before the network was there"
fi
echo "ok:   the broker waited 15 s for the LAN address and started"
if output="$(install_again)"; then fail "the check must report a broker bound to addresses"; fi
expect "was changed on this Pi and stays as it is" "$output"
expect "FAIL: the broker listens at" "$output"
grep -q "^listener 1883 $lan_address\$" /etc/mosquitto/mosquitto.conf ||
  fail "the installation overwrote the changed broker configuration"
echo "ok:   an installation keeps a changed broker configuration"
ip address delete "$lan_address/32" dev lo

# From here on the file as it is: every address, now or later.
cp projects/mqtt-broker/mosquitto.conf.example /etc/mosquitto/mosquitto.conf
systemctl restart mosquitto

echo "== Recovery"
# An invalid configuration must stop the service, not restart it forever.
sed -i 's/"schema_version": 1/"schema_version": 99/' /etc/opengate/logger.json
systemctl restart opengate-logger || true
sleep 7
state="$(systemctl show --property=ActiveState --property=ExecMainStatus --property=NRestarts \
  opengate-logger | sort | tr '\n' ' ')"
if [ "$state" != "ActiveState=failed ExecMainStatus=78 NRestarts=0 " ]; then
  journalctl --no-pager -u opengate-logger -n 30 >&2 || true
  fail "with an invalid configuration the Logger is: $state"
fi
if ! journalctl --no-pager -u opengate-logger | grep schema_version > /dev/null; then
  fail "the journal does not name the wrong field"
fi
echo "ok:   an invalid configuration stops the Logger with status 78, and the journal says why"
sed -i 's/"schema_version": 99/"schema_version": 1/' /etc/opengate/logger.json
systemctl restart opengate-logger
sleep 3
scripts/check-pi-services.sh --restart-test --no-time-check

# A wrong password leaves a service "running". Its journal and the check must say
# what is wrong, and the check must not go on to kill services.
echo "== A login that the broker refuses"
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
broker_pid="$(main_pid mosquitto)"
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
    systemctl status --no-pager avahi-daemon >&2 || true
    fail "the node finds $name at '$answered' instead of $address"
  fi
  XDG_CONFIG_HOME="$node_login" ip netns exec node timeout 6 \
    mosquitto_sub -h "$answered" -t opengate/check -E -W 4
  echo "ok:   a node finds $name at $address and logs in to the broker there"
done
rm -r "$node_login"
if [ "$(main_pid mosquitto)" != "$broker_pid" ]; then
  fail "the broker was restarted"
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
