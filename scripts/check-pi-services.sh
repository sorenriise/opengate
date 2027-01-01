#!/usr/bin/env bash
# Check the broker and the three OpenGate services installed on the Raspberry
# Pi (docs/INSTALL-PI5.md). install.sh runs it at its end.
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
# interrupts the gate system for about a minute. Use it on the bench. It is
# skipped if one of the other checks failed.
#
# It reads the MQTT login from /etc/opengate and never prints it. Exit status 0
# means that every check passed.
set -uo pipefail

usage() {
  sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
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
for tool in systemctl journalctl timedatectl mosquitto_sub python3 sha256sum ss ps ip; do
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
# command line. One directory for each service's login. Removed at the end.
private="$(mktemp -d)"
validator_stopped=false
clean_up() {
  rm -rf "$private"
  if $validator_stopped; then systemctl start opengate-validator; fi
}
trap clean_up EXIT
trap 'exit 130' INT TERM
chmod 700 "$private"

login=""  # the directory of a login that works
subscribe() {  # the retained message of a topic
  XDG_CONFIG_HOME="$login" timeout 6 mosquitto_sub -t "$1" -C 1 -W 4 2> /dev/null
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
# login_works <service>: logs in with the first broker address, the user name
# and the password of the service's configuration. Otherwise `answer` says why not.
login_works() {
  local file options="$private/$1"
  file="$(config_of "$1")"
  mkdir -p "$options"
  if ! python3 - "$file" "$options/mosquitto_sub" 2> /dev/null << 'EOF'
import json, sys
c = json.load(open(sys.argv[1]))
broker = c["mqtt_brokers"][0]
with open(sys.argv[2], "w") as out:
    out.write("-h %s\n-p %d\n-u %s\n-P %s\n" % (broker["host"], broker.get("port", 1883),
                                               c["mqtt_username"], c["mqtt_password"]))
EOF
  then
    answer="the login could not be read from $file"
    return 1
  fi
  # -E ends it as soon as the broker has accepted the subscription.
  if answer="$(XDG_CONFIG_HOME="$options" timeout 6 mosquitto_sub -t opengate/check -E -W 4 2>&1)"
  then
    return 0
  fi
  if [[ "${answer,,}" == *"not authori"* ]]; then
    answer="the broker refuses mqtt_username or mqtt_password in $file"
  else
    answer="the broker address in $file does not answer (${answer:-timeout})"
  fi
  return 1
}
host="$(field opengate-validator 'c["mqtt_brokers"][0]["host"]')"
port="$(field opengate-validator 'c["mqtt_brokers"][0].get("port", 1883)')"
# What a client without the login is told at this address.
knock() {
  XDG_CONFIG_HOME=/nonexistent HOME=/nonexistent timeout 6 \
    mosquitto_sub -h "$1" -p "$port" -t 'hoa/#' -C 1 -W 2 2>&1
}
answer="$(knock "$host")"
if [[ "${answer,,}" == *"not authori"* ]]; then
  ok "the broker refuses a client without the login"
elif [[ "$answer" == "Error: "* ]]; then
  fail "no broker answers at $host, port $port (${answer#Error: })"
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
# Why a service with a good login is not online, as far as this can be seen.
explain() {
  local pid age line
  pid="$(main_pid "$1")"
  age="$(ps -o etimes= -p "$pid" 2> /dev/null | tr -d ' ')"
  if [ -n "$age" ] && [ $(($(date +%s) - age)) -lt "$(stat -c %Y "$(config_of "$1")")" ]; then
    echo "      Its configuration was changed after it started: sudo systemctl restart $1"
  elif ! connected "$1"; then
    echo "      It has no connection to the broker."
  fi
  line="$(journalctl --quiet --no-pager --output=cat "_PID=$pid" 2> /dev/null | grep broker | tail -n 1)"
  if [ -n "$line" ]; then echo "      Its journal says: $line"; fi
}
refused=()
for service in "${services[@]}"; do
  if login_works "$service"; then
    login="${login:-$private/$service}"
  else
    fail "$service cannot log in: $answer"
    refused+=("$service")
  fi
done
for service in "${services[@]}"; do
  if [[ " ${refused[*]-} " == *" $service "* ]]; then
    continue
  elif wait_for 10 online "$service"; then
    ok "$service is online at the broker"
  else
    fail "$service is not online at the broker"
    explain "$service"
  fi
done
if [ -z "$login" ]; then
  echo "skip: the inventory cannot be read without a login"
elif [ -n "$(inventory_blocks)" ]; then
  ok "the Validator has published its inventory of credential blocks"
else
  fail "the Validator has not published an inventory"
fi

# The ESP32 nodes find the broker by this Pi's mDNS name, so that its address may
# change. Avahi answers for the name; `ps` shows the one it really uses.
echo "== The broker's name for the ESP32 nodes"
listening="$(ss -Hltn "( sport = :$port )" | awk '{print $4}' | sort | tr '\n' ' ')"
if [[ " $listening" == *" 0.0.0.0:$port "* || " $listening" == *" *:$port "* ]]; then
  ok "the broker listens on every address of this Pi"
else
  fail "the broker listens at ${listening:-no address }only, so the nodes lose it when the address changes"
  echo "      In /etc/mosquitto/mosquitto.conf replace the 'listener' lines by: listener $port 0.0.0.0"
  echo "      Then: sudo systemctl restart mosquitto"
fi
name="$(ps -C avahi-daemon -o args= | sed -n 's/.*\[\(.*\.local\)\].*/\1/p' | head -n 1)"
expected="$(uname -n)"
expected="${expected%%.*}"
if [ -z "$name" ]; then
  fail "avahi-daemon is not running, so this Pi has no .local name: sudo apt install avahi-daemon"
elif [[ "${name,,}" =~ ^"${expected,,}"-[0-9]+\.local$ ]]; then
  fail "another device is called $expected.local, so this Pi is $name for now"
  echo "      Give one of them another name (sudo raspi-config, System Options, Hostname) and restart it."
else
  # Ask in every network of this Pi as a node does, then try what was answered.
  found=""
  while read -r address; do
    while read -r answered; do
      [[ " $found " == *" $answered "* ]] || found="$found $answered"
    done < <(python3 "$(dirname "${BASH_SOURCE[0]}")/mdns_lookup.py" "$name" --from "$address" \
      2> /dev/null)
  done < <(ip -4 -o address show up scope global | awk '{split($4, a, "/"); print a[1]}')
  if [ -z "$found" ]; then
    fail "nothing answers to the name $name in the network"
  fi
  for address in $found; do
    answer="$(knock "$address")"
    if [[ "${answer,,}" == *"not authori"* ]]; then
      ok "$name leads to the broker (at $address now): enter this name in the nodes"
    else
      fail "$name leads to $address, but no broker answers there (${answer:-timeout})"
    fi
  done
fi

stored_blocks() {
  (cd "$(field opengate-validator 'c["data_dir"]')" && sha256sum block-*.bin) 2> /dev/null
}

if $restart_test && [ "$failures" -ne 0 ]; then
  echo "== Restart test"
  echo "skip: it needs an installation that passes the checks above"
elif $restart_test; then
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
  validator_stopped=true
  systemctl stop opengate-validator
  systemctl restart mosquitto
  if [ -n "$before" ] && [ "$(inventory_blocks)" = "$before" ]; then
    ok "the retained inventory survived a restart of the broker"
  else
    fail "the retained inventory is missing or different after a restart of the broker"
  fi
  systemctl start opengate-validator
  validator_stopped=false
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
