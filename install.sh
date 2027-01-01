#!/usr/bin/env bash
# Install OpenGate on the Raspberry Pi 5, or update it: packages, build, all
# tests, MQTT broker, the three services, and a check of the result.
# The guide is docs/INSTALL-PI5.md.
#
# Usage: ./install.sh [options]        (without sudo; it asks when it needs it)
#
#   --area <name>     the gate area in the MQTT topics, for example main
#   --site <name>     the name of this installation in the log
#                     The first installation asks for both if they are not given.
#   --new-password    set another MQTT password in the broker and the services
#   --skip-tests      do not run the tests
#   --no-time-check   accept a clock that is not synchronized (container, CI)
#   --help            this text
#
# Until all tests have passed, it only installs missing Debian packages. It can
# be run again at any time: the files in /etc/opengate, the password and the
# stored credential blocks stay.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
build="$repo/build/pi"
services=(logger validator code-manager)
packages=(build-essential cmake git ca-certificates python3 libmosquitto-dev
  mosquitto mosquitto-clients avahi-daemon iproute2 procps)

die() {
  echo "install: $*" >&2
  exit 1
}

usage() {
  sed -n '2,18p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

area=""
site=""
new_password=false
run_tests=true
check_options=()
while [ $# -gt 0 ]; do
  case "$1" in
    --area | --site)
      [ -n "${2:-}" ] || die "$1 needs a name"
      declare "${1#--}=$2"
      shift
      ;;
    --new-password) new_password=true ;;
    --skip-tests) run_tests=false ;;
    --no-time-check) check_options+=(--no-time-check) ;;
    --help) usage; exit 0 ;;
    *)
      echo "install: unknown option $1" >&2
      usage >&2
      exit 2
      ;;
  esac
  shift
done

private=""     # a directory for files with the password
sudo_keeper=""
installing=false
checked=false
finish() {
  local status=$?
  [ -z "$sudo_keeper" ] || kill "$sudo_keeper" 2> /dev/null || true
  [ -z "$private" ] || rm -rf "$private"
  if [ "$status" -eq 0 ] || $checked; then
    return
  elif $installing; then
    echo "install: stopped before the end. Solve the problem above and run ./install.sh again." >&2
  else
    echo "install: stopped. The broker and the services were not changed." >&2
  fi
}

# --- What it runs on --------------------------------------------------------

if [ ! -d /run/systemd/system ] || ! command -v apt-get > /dev/null; then
  die "this needs Raspberry Pi OS or another Debian system with systemd"
fi
if [ "$(id -u)" -eq 0 ]; then
  # The build must not leave files of root in the user's directory.
  [ -z "${SUDO_USER:-}" ] || die "run it without sudo: ./install.sh"
  as_root() { "$@"; }
else
  as_root() { sudo "$@"; }
  sudo true
  # sudo forgets the password after a few minutes; build and tests take longer.
  while sleep 30 && kill -0 $$ && sudo -n true; do :; done > /dev/null 2>&1 &
  sudo_keeper=$!
fi
trap finish EXIT

# --- What it has to know, asked before the long part -------------------------

config_of() { echo "/etc/opengate/$1.json"; }
# field <service> <name>: a value from an installed configuration
field() {
  as_root cat "$(config_of "$1")" |
    python3 -c 'import json, sys; print(json.load(sys.stdin)[sys.argv[1]])' "$2" 2> /dev/null ||
    die "$(config_of "$1") has no readable $2"
}

# The longest name made from it, <area>-code-manager-<area>, has 64 characters.
valid_area() { [[ "$1" =~ ^[A-Za-z0-9_-]{1,25}$ ]]; }
valid_site() { [ "$(printf '%s' "$1" | wc -c)" -le 128 ] && [[ ! "$1" =~ [[:cntrl:]] ]]; }

# ask <area|site> <question> <suggestion> <rule>
ask() {
  local -n value="$1"
  if [ -z "$value" ]; then
    [ -t 0 ] || die "the first installation needs --$1 <name> when nobody can be asked"
    while true; do
      read -r -p "$2 [$3]: " value
      value="${value:-$3}"
      if "valid_$1" "$value"; then return; fi
      echo "  $4"
    done
  fi
  "valid_$1" "$value" || die "--$1: $4"
}

password=""
ask_password() {
  local again
  while [ -t 0 ]; do
    IFS= read -r -s -p "MQTT password (Enter: generate one): " password
    echo
    if [ -z "$password" ]; then
      break
    elif ! valid_site "$password"; then
      echo "  At most 128 characters, no control characters."
      continue
    fi
    IFS= read -r -s -p "The same again: " again
    echo
    if [ "$password" = "$again" ]; then return; fi
    echo "  That was not the same."
  done
  # 16 characters that are easy to tell apart when they are typed into a phone.
  password="$(head -c 1024 /dev/urandom | LC_ALL=C tr -dc 'a-hjkmnp-z2-9' | cut -c 1-16 |
    sed 's/..../&-/g; s/-$//')"
}

installed=""   # the first service that has a configuration
missing=()
for name in "${services[@]}"; do
  if [ -f "$(config_of "$name")" ]; then
    installed="${installed:-$name}"
  else
    missing+=("$name")
  fi
done

if [ -n "$installed" ]; then
  present="$(field "$installed" area)"
  if [ -n "$area" ] && [ "$area" != "$present" ]; then
    die "$(config_of "$installed") is for the area $present; see docs/INSTALL-PI5.md, \"Change a setting\""
  fi
  area="$present"
  password="$(field "$installed" mqtt_password)"
  if [[ "$password" == REPLACE_* ]] && ! $new_password; then
    die "$(config_of "$installed") has no password yet; run ./install.sh --new-password"
  fi
fi
if [[ " ${missing[*]-} " == *" logger "* ]]; then
  if [ -t 0 ]; then echo "Press Enter to accept a value in brackets."; fi
  ask area "Gate area, part of every MQTT topic" main \
    "1 to 25 letters, digits, hyphens or underscores."
  ask site "Name of this installation in the log" hoa-demo \
    "At most 128 characters, no control characters."
elif [ -n "$site" ]; then
  [ "$site" = "$(field logger site)" ] ||
    die "$(config_of logger) has another site name; see docs/INSTALL-PI5.md, \"Change a setting\""
fi
if [ -z "$installed" ] || $new_password; then
  new_password=true
  echo "All boards and services use one MQTT password. If boards are set up already,"
  echo "enter theirs, or change it in each of them afterwards."
  ask_password
fi

# --- Packages, build, tests --------------------------------------------------

echo "== Packages"
wanted=()
for package in "${packages[@]}"; do
  state="$(dpkg-query -W -f='${db:Status-Status}' "$package" 2> /dev/null || true)"
  [ "$state" = installed ] || wanted+=("$package")
done
if [ "${#wanted[@]}" -eq 0 ]; then
  echo "All needed packages are installed."
else
  echo "To install: ${wanted[*]}"
  # Another program, such as the automatic updates, may be using apt.
  apt=(env DEBIAN_FRONTEND=noninteractive apt-get -q -o DPkg::Lock::Timeout=300)
  as_root "${apt[@]}" update
  as_root "${apt[@]}" install -y "${wanted[@]}"
fi

# The compiler takes up to 460 MB for one of the test files.
jobs=$(($(awk '/^MemAvailable:/ {print $2}' /proc/meminfo) / 600000))
if [ "$jobs" -gt "$(nproc)" ]; then jobs="$(nproc)"; fi
if [ "$jobs" -lt 1 ]; then jobs=1; fi

version="$(git -C "$repo" describe --always --dirty 2> /dev/null || echo unknown)"
echo "== Build of $version, $jobs at a time"
cmake -S "$repo" -B "$build" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$build" --parallel "$jobs"

if $run_tests; then
  echo "== Tests (they use a broker of their own, not the one of this system)"
  ctest --test-dir "$build" --output-on-failure --parallel "$jobs"
else
  echo "== Tests skipped"
fi

# --- Configurations, checked with the new programs before anything changes ----

# configure <file> <new|installed>: prints the file with this site's values
configure() {
  OPENGATE_PASSWORD="$password" python3 - "$1" "$2" "$area" "$site" << 'EOF'
import json, os, re, sys

path, kind, area, site = sys.argv[1:]
text = open(path, encoding="utf-8").read()
quoted = lambda value: json.dumps(value, ensure_ascii=False)
if kind == "new":  # a sample: "main" is the area wherever it appears
    text = re.sub(r"\bmain\b", area, text)
    text = re.sub(r'("site": )"[^"]*"', lambda m: m[1] + quoted(site), text)
text = re.sub(r'("mqtt_password"\s*:\s*)"(?:[^"\\]|\\.)*"',
              lambda m: m[1] + quoted(os.environ["OPENGATE_PASSWORD"]), text)
sys.stdout.reconfigure(encoding="utf-8")
sys.stdout.write(text)
EOF
}

echo "== Configuration"
private="$(mktemp -d)"
for name in "${services[@]}"; do
  prepared="$private/$name.json"
  if [ ! -f "$(config_of "$name")" ]; then
    configure "$repo/config/examples/$name.json" new > "$prepared"
  elif $new_password; then
    as_root cat "$(config_of "$name")" > "$private/installed"
    configure "$private/installed" installed > "$prepared"
  else
    as_root cat "$(config_of "$name")" > "$prepared"
  fi
  "$build/projects/$name/opengate-$name" --check-config --config "$prepared" ||
    die "the new version does not accept $(config_of "$name"); correct the fields named above"
done

# --- Installation --------------------------------------------------------------

echo "== Files (those that are new or different are listed)"
installing=true
changed=false
# put <mode> <owner> <group> <source> <target>
put() {
  if as_root cmp -s "$4" "$5"; then
    as_root chown "$2:$3" "$5"
    as_root chmod "$1" "$5"
  else
    as_root install -D -m "$1" -o "$2" -g "$3" "$4" "$5"
    changed=true
    echo "$5"
  fi
}

as_root cmake --install "$build"
getent group opengate > /dev/null || as_root groupadd --system opengate
as_root install -d -m 755 /etc/opengate
for name in "${services[@]}"; do
  account="opengate-$name"
  id "$account" > /dev/null 2>&1 ||
    as_root useradd --system --gid opengate --no-create-home --shell /usr/sbin/nologin "$account"
  put 600 "$account" opengate "$private/$name.json" "$(config_of "$name")"
  put 644 root root "$repo/config/systemd/$account.service" "/etc/systemd/system/$account.service"
done

changed=false  # from here on: whether the broker needs a restart
broker_config=/etc/mosquitto/mosquitto.conf
broker_example="$repo/projects/mqtt-broker/mosquitto.conf.example"
# An unchanged earlier version of the example is still in the Git history.
from_repository() { git -C "$repo" cat-file -e "$(git -C "$repo" hash-object "$1")" 2> /dev/null; }
if ! grep -q OpenGate "$broker_config" 2> /dev/null; then
  if [ -f "$broker_config" ]; then
    as_root cp --backup=numbered "$broker_config" "$broker_config.dist"
    echo "$broker_config.dist (the previous $broker_config)"
  fi
  put 644 root root "$broker_example" "$broker_config"
elif cmp -s "$broker_example" "$broker_config" || from_repository "$broker_config"; then
  put 644 root root "$broker_example" "$broker_config"
else
  echo "$broker_config was changed on this Pi and stays as it is. Its differences"
  echo "from $broker_example:"
  diff "$broker_example" "$broker_config" || true
fi
put 644 root root "$repo/config/systemd/mosquitto.service.d/opengate.conf" \
  /etc/systemd/system/mosquitto.service.d/opengate.conf

logins=/etc/mosquitto/passwd
if $new_password || ! as_root grep -q '^opengate:' "$logins" 2> /dev/null; then
  create=()
  as_root test -f "$logins" || create=(-c)
  # It reads the password twice. An argument would be visible to every user.
  printf '%s\n%s\n' "$password" "$password" |
    as_root mosquitto_passwd "${create[@]}" "$logins" opengate > /dev/null
  echo "$logins"
  changed=true
fi
as_root chown mosquitto:mosquitto "$logins"
as_root chmod 600 "$logins"

echo "== Start"
units=("${services[@]/#/opengate-}")
as_root systemctl daemon-reload
as_root systemctl enable --quiet mosquitto avahi-daemon "${units[@]}"
as_root systemctl start avahi-daemon
if $changed || ! systemctl is-active --quiet mosquitto; then
  as_root systemctl restart mosquitto
fi
as_root systemctl restart "${units[@]}"
sleep 5  # to connect, and for the first credential blocks

checked=true
if ! as_root "$repo/scripts/check-pi-services.sh" "${check_options[@]}"; then
  echo "Version $version is installed, but not everything works; see FAIL above."
  exit 1
fi

cat << EOF

OpenGate $version is installed and runs.

Each ESP32 board needs in its Configuration tab:
  Area              $area
  Broker addresses  the .local name printed above, port 1883
  User name         opengate
  Password          shown by: sudo grep mqtt_password $(config_of logger)

Next: restart the Pi, then run sudo scripts/check-pi-services.sh again.

For the bench only. The Code Manager installs two access codes that are printed
in the public repository. Do not use this system with a real gate.
EOF
