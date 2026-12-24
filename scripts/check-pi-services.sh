#!/usr/bin/env bash
# Check the broker and the three OpenGate services installed on the Raspberry
# Pi (config/README.md, projects/mqtt-broker/README.md).
#
# Usage:
#   sudo scripts/check-pi-services.sh                 looks only, changes nothing
#   sudo scripts/check-pi-services.sh --restart-test  also kills and restarts each
#                                                     service and the broker, and checks
#                                                     that everything comes back
#   ... --no-time-check                               in a container, which cannot
#                                                     synchronize a clock
#
# Run it after the installation, and again after a reboot and after a power
# cut: then it shows that everything starts by itself. The restart test
# interrupts the gate system for about a minute. Use it on the bench.
#
# It reads the MQTT login from /etc/opengate and never prints it. Exit status 0
# means that every check passed.
set -uo pipefail

usage() {
  sed -n '2,19p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
  exit 2
}

restart_test=false
time_check=true
for option in "$@"; do
  case "$option" in
    --restart-test) restart_test=true ;;
    --no-time-check) time_check=false ;;
    *) usage ;;
  esac
done
if [ "$(id -u)" -ne 0 ]; then
  echo "Run this with sudo: it reads the services' configuration." >&2
  exit 2
fi
for tool in systemctl timedatectl mosquitto_sub python3 sha256sum ss; do
  if ! command -v "$tool" > /dev/null; then
    echo "'$tool' is not installed" >&2
    exit 2
  fi
done

services=(opengate-logger opengate-validator opengate-code-manager)
failures=0
ok() { echo "ok:   $*"; }
fail() {
  echo "FAIL: $*"
  failures=$((failures + 1))
}
# check <description> <command...>
check() {
  local text="$1"
  shift
  if "$@" > /dev/null 2>&1; then ok "$text"; else fail "$text"; fi
}
# wait_for <seconds> <command...>
wait_for() {
  local end=$((SECONDS + $1))
  shift
  until "$@"; do
    [ "$SECONDS" -lt "$end" ] || return 1
    sleep 0.5
  done
}

config_of() { echo "/etc/opengate/${1#opengate-}.json"; }
# field <service> <expression on the configuration c>
field() {
  python3 -c 'import json, sys
c = json.load(open(sys.argv[1]))
print(eval(sys.argv[2], {"c": c}))' "$(config_of "$1")" "$2" 2> /dev/null
}

# mosquitto_sub reads its options from here, so the password is not on a
# command line. Removed at the end.
private="$(mktemp -d)"
trap 'rm -rf "$private"' EXIT
chmod 700 "$private"

subscribe() {  # the retained message of a topic
  XDG_CONFIG_HOME="$private" timeout 6 mosquitto_sub -t "$1" -C 1 -W 4 2> /dev/null
}

echo "== Installation"
for unit in mosquitto "${services[@]}"; do
  check "$unit starts at boot" systemctl is-enabled --quiet "$unit"
  check "$unit is running" systemctl is-active --quiet "$unit"
done
for service in "${services[@]}"; do
  file="$(config_of "$service")"
  if [ ! -f "$file" ]; then
    fail "$file does not exist"
    continue
  fi
  owner="$(stat -c '%U %a' "$file")"
  if [ "$owner" = "$service 600" ]; then
    ok "$file is readable by $service only"
  else
    fail "$file must belong to $service with mode 600 (is: $owner)"
  fi
  if grep -q 'REPLACE_' "$file"; then
    fail "$file still contains a placeholder"
  fi
  check "$file is valid" \
    runuser -u "$service" -- "/usr/local/bin/$service" --check-config --config "$file"
done

echo "== Time"
if ! $time_check; then
  echo "skip: the clock is not checked"
elif [ "$(timedatectl show --property=NTPSynchronized --value)" = "yes" ]; then
  ok "the clock is synchronized ($(date -u '+%Y-%m-%d %H:%M:%S') UTC)"
else
  fail "the clock is not synchronized (timedatectl)"
fi

echo "== Broker"
umask 077
if ! python3 - "$(config_of opengate-validator)" "$private/mosquitto_sub" << 'EOF'
import json, sys
c = json.load(open(sys.argv[1]))
broker = c["mqtt_brokers"][0]
with open(sys.argv[2], "w") as out:
    out.write("-h %s\n-p %d\n-u %s\n-P %s\n" % (broker["host"], broker["port"],
                                               c["mqtt_username"], c["mqtt_password"]))
EOF
then
  fail "the MQTT login could not be read from $(config_of opengate-validator)"
fi
host="$(field opengate-validator 'c["mqtt_brokers"][0]["host"]')"
port="$(field opengate-validator 'c["mqtt_brokers"][0]["port"]')"
answer="$(XDG_CONFIG_HOME=/nonexistent HOME=/nonexistent timeout 6 \
  mosquitto_sub -h "$host" -p "$port" -t 'hoa/#' -C 1 -W 2 2>&1)"
if [[ "${answer,,}" == *"not authori"* ]]; then
  ok "the broker refuses a client without the login"
else
  fail "the broker must refuse a client without the login"
fi

main_pid() { systemctl show --property=MainPID --value "$1"; }
has_new_pid() { local now; now="$(main_pid "$1")"; [ "$now" != 0 ] && [ "$now" != "$2" ]; }
# A connection of the service itself: a retained "online" can be out of date.
connected() {
  local sockets
  sockets="$(ss -Htnp state established "( dport = :$port )")"
  [[ "$sockets" == *"pid=$(main_pid "$1"),"* ]]
}
status_topic() { echo "hoa/gate/$(field "$1" 'c["area"]')/$(field "$1" 'c["node_id"]')/status"; }
online() { connected "$1" && [ "$(subscribe "$(status_topic "$1")")" = "online" ]; }
inventory() {
  subscribe "hoa/gate/$(field opengate-validator 'c["area"]')/auth/codes/inventory/$(
    field opengate-validator 'c["node_id"]')"
}
inventory_blocks() { inventory | python3 -c 'import json, sys
m = json.load(sys.stdin); m.pop("timestamp", None); print(json.dumps(m, sort_keys=True))' 2> /dev/null; }
for service in "${services[@]}"; do
  check "$service is online at the broker" wait_for 10 online "$service"
done
if [ -n "$(inventory_blocks)" ]; then
  ok "the Validator has published its inventory of credential blocks"
else
  fail "the Validator has not published an inventory"
fi

stored_blocks() {
  (cd "$(field opengate-validator 'c["data_dir"]')" && sha256sum block-*.bin) 2> /dev/null
}

if $restart_test; then
  echo "== Restart test"
  blocks="$(stored_blocks)"
  if [ -n "$blocks" ]; then
    ok "$(echo "$blocks" | wc -l) credential blocks are stored"
  else
    fail "no credential block is stored; is the Code Manager running?"
  fi
  before="$(inventory_blocks)"

  for service in "${services[@]}"; do
    old="$(main_pid "$service")"
    systemctl kill --signal=KILL "$service"
    if wait_for 15 has_new_pid "$service" "$old" && wait_for 15 online "$service"; then
      ok "$service was killed and is online again"
    else
      fail "$service did not come back after it was killed"
    fi
  done
  if [ "$(stored_blocks)" = "$blocks" ]; then
    ok "the stored credential blocks are unchanged"
  else
    fail "the stored credential blocks changed"
  fi

  pids="$(for service in "${services[@]}"; do main_pid "$service"; done)"
  old="$(main_pid mosquitto)"
  systemctl kill --signal=KILL mosquitto
  if wait_for 20 has_new_pid mosquitto "$old"; then
    ok "the broker was killed and is running again"
  else
    fail "the broker did not come back after it was killed"
  fi
  for service in "${services[@]}"; do
    check "$service reconnected to the broker" wait_for 60 online "$service"
  done

  if [ "$(for service in "${services[@]}"; do main_pid "$service"; done)" = "$pids" ]; then
    ok "the services kept running while the broker was away"
  else
    fail "a service was restarted while the broker was away"
  fi

  # Without the Validator, which would publish its inventory again.
  systemctl stop opengate-validator
  systemctl restart mosquitto
  if [ -n "$before" ] && [ "$(inventory_blocks)" = "$before" ]; then
    ok "the retained inventory survived a restart of the broker"
  else
    fail "the retained inventory is missing or different after a restart of the broker"
  fi
  systemctl start opengate-validator
  for service in "${services[@]}"; do
    check "$service is online at the end" wait_for 60 online "$service"
  done
fi

echo
if [ "$failures" -eq 0 ]; then
  echo "All checks passed."
else
  echo "$failures check(s) failed. The journal says more: journalctl -u <service> -n 50"
  exit 1
fi
