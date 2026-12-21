#!/usr/bin/env bash
# Start or stop an isolated Mosquitto broker for tests and development.
#
# The broker listens on 127.0.0.1 only, uses a generated password and keeps
# all of its files in one directory. Its configuration is derived from
# projects/mqtt-broker/mosquitto.conf.example, so it has the production
# settings (no anonymous access, persistence, 4096-byte packets). It never
# touches a system Mosquitto service or its files.
#
# Usage:
#   scripts/test-broker.sh start <dir> [port]   start in the background (default port 18883)
#   scripts/test-broker.sh stop <dir>           stop it; its files stay for a later start
#   scripts/test-broker.sh info <dir>           print host, port, user and password
#
# <dir> is created if needed. After `start` it holds:
#   port, password       connection details (user: opengate)
#   mosquitto.conf       the generated configuration
#   mosquitto.log        the broker's log
#   mosquitto.out        anything the broker printed
#   state/               persistence (retained messages survive stop/start)
#
# Environment: MOSQUITTO and MOSQUITTO_PASSWD name the executables if they are
# not found on PATH or in the usual sbin directories.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
example="$repo_root/projects/mqtt-broker/mosquitto.conf.example"
user="opengate"

usage() {
  sed -n '2,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
  exit 2
}

find_tool() {
  local name="$1" override="$2" dir
  if [ -n "$override" ]; then
    echo "$override"
    return
  fi
  if command -v "$name" > /dev/null 2>&1; then
    command -v "$name"
    return
  fi
  for dir in /usr/sbin /usr/local/sbin /opt/homebrew/sbin /opt/homebrew/opt/mosquitto/sbin \
             /usr/local/opt/mosquitto/sbin /opt/homebrew/bin /usr/local/bin; do
    if [ -x "$dir/$name" ]; then
      echo "$dir/$name"
      return
    fi
  done
  echo "test-broker: '$name' not found; install Mosquitto (apt install mosquitto, brew install mosquitto)" >&2
  exit 1
}

is_running() {
  [ -f "$dir/pid" ] && kill -0 "$(cat "$dir/pid")" 2> /dev/null
}

start() {
  local port="${1:-18883}"
  local mosquitto mosquitto_passwd
  mosquitto="$(find_tool mosquitto "${MOSQUITTO:-}")"
  mosquitto_passwd="$(find_tool mosquitto_passwd "${MOSQUITTO_PASSWD:-}")"

  if is_running; then
    echo "test-broker: already running in $dir (pid $(cat "$dir/pid"))" >&2
    exit 1
  fi
  mkdir -p "$dir/state"
  chmod 700 "$dir"

  # A new random password for a new directory; kept across stop/start.
  if [ ! -f "$dir/password" ]; then
    local generated
    generated="$(head -c 16 /dev/urandom | od -An -tx1 | tr -d ' \n')"
    (umask 077; printf '%s' "$generated" > "$dir/password")
  fi
  rm -f "$dir/passwd"
  (umask 077; "$mosquitto_passwd" -b -c "$dir/passwd" "$user" "$(cat "$dir/password")" > /dev/null)
  echo "$port" > "$dir/port"

  # Production settings with the test's listener, files and log.
  sed -e '/^listener 1883 192\.168\.50\.10$/d' \
      -e "s|^listener 1883 127\\.0\\.0\\.1\$|listener $port 127.0.0.1|" \
      -e "s|^password_file .*|password_file $dir/passwd|" \
      -e "s|^persistence_location .*|persistence_location $dir/state/|" \
      -e "s|^log_dest syslog\$|log_dest file $dir/mosquitto.log|" \
      "$example" > "$dir/mosquitto.conf"
  if [ "$(id -u)" = "0" ]; then
    # Containers often run tests as root; do not switch to a `mosquitto` user
    # that cannot read this directory.
    echo "user root" >> "$dir/mosquitto.conf"
  fi
  # Refuse to start anything that is not loopback-only.
  if [ "$(grep -c '^listener ' "$dir/mosquitto.conf")" != "1" ] ||
     ! grep -q "^listener $port 127\\.0\\.0\\.1\$" "$dir/mosquitto.conf"; then
    echo "test-broker: generated configuration is not loopback-only; check $example" >&2
    exit 1
  fi

  : > "$dir/mosquitto.log"
  # The broker's own output (for example a configuration error) is kept too.
  "$mosquitto" -c "$dir/mosquitto.conf" > "$dir/mosquitto.out" 2>&1 < /dev/null &
  echo $! > "$dir/pid"

  local waited=0
  # Ready when the listener accepts a TCP connection.
  until (exec 3<> "/dev/tcp/127.0.0.1/$port") 2> /dev/null; do
    if ! is_running || [ "$waited" -ge 100 ]; then
      echo "test-broker: broker did not start ($("$mosquitto" -h 2> /dev/null | head -n 1 || true)); its output and log follow" >&2
      sed 's/^/test-broker: output: /' "$dir/mosquitto.out" >&2 || true
      sed 's/^/test-broker: log: /' "$dir/mosquitto.log" >&2 || true
      if grep -q 'Unable to open config file' "$dir/mosquitto.out" 2> /dev/null &&
         ls /etc/apparmor.d/*mosquitto* > /dev/null 2>&1; then
        echo "test-broker: an AppArmor profile for mosquitto is installed; it probably keeps" >&2
        echo "test-broker: the broker from reading files outside its system paths. See" >&2
        echo "test-broker: projects/mqtt-broker/README.md, \"Isolated test broker\"." >&2
      fi
      rm -f "$dir/pid"
      exit 1
    fi
    sleep 0.1
    waited=$((waited + 1))
  done
}

stop() {
  if ! is_running; then
    rm -f "$dir/pid"
    return 0
  fi
  local pid waited=0
  pid="$(cat "$dir/pid")"
  kill -TERM "$pid"   # clean shutdown: Mosquitto saves its retained messages
  while kill -0 "$pid" 2> /dev/null; do
    if [ "$waited" -ge 100 ]; then
      kill -KILL "$pid" 2> /dev/null || true
      break
    fi
    sleep 0.1
    waited=$((waited + 1))
  done
  rm -f "$dir/pid"
}

[ $# -ge 2 ] || usage
command="$1"
dir="$2"
case "$dir" in
  *[[:space:]]*) echo "test-broker: the directory must not contain spaces" >&2; exit 2 ;;
esac
mkdir -p "$dir"
dir="$(cd "$dir" && pwd)"

case "$command" in
  start) start "${3:-}" ;;
  stop) stop ;;
  info)
    [ -f "$dir/port" ] || { echo "test-broker: no broker was started in $dir" >&2; exit 1; }
    echo "host 127.0.0.1"
    echo "port $(cat "$dir/port")"
    echo "user $user"
    echo "password $(cat "$dir/password")"
    ;;
  *) usage ;;
esac
