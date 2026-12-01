#!/usr/bin/env bash
# Install Ubuntu packages on a hosted runner, surviving an archive outage.
#
#   ci-scripts/apt_install.sh PACKAGE...
#
# The runner's Azure mirror has stalled downloads for an hour, so the main archive is tried
# first; archive.ubuntu.com and security.ubuntu.com have also been unreachable for close to
# half an hour (IPv6 unreachable, IPv4 timing out). Each attempt is bounded, the waits grow
# to cover such an outage, and the later attempts go back to the Azure mirror. IPv6 is not
# tried: the hosted runners have no IPv6 route.
#
# APT_INSTALL_OPTIONS holds further apt-get install options of one job, separated by spaces
# (the Qt 6 job's --no-install-recommends and its cached Dir::Cache::archives). A failed
# attempt is reported with the last lines apt printed, and dpkg finishes what it was doing
# before the next one.
set -uo pipefail

if [ "$#" -eq 0 ]; then
  echo "usage: $0 PACKAGE..." >&2
  exit 2
fi

# Processing the man-db trigger can take most of an hour on the hosted images.
echo 'set man-db/auto-update false' | sudo debconf-communicate >/dev/null || true
sudo rm -f /var/lib/man-db/auto-update

sources=(/etc/apt/apt-mirrors.txt /etc/apt/sources.list.d/*.sources /etc/apt/sources.list)
use_archive() {
  sudo sed -i 's|http://azure.archive.ubuntu.com/ubuntu|http://archive.ubuntu.com/ubuntu|g' \
    "${sources[@]}" 2>/dev/null || true
}
use_azure() {
  sudo sed -i 's|http://archive.ubuntu.com/ubuntu|http://azure.archive.ubuntu.com/ubuntu|g' \
    "${sources[@]}" 2>/dev/null || true
}

options=(-o Acquire::http::Timeout=30 -o Acquire::Retries=3 -o Acquire::ForceIPv4=true
  -o Dpkg::Use-Pty=0)
extra=()
if [ -n "${APT_INSTALL_OPTIONS:-}" ]; then
  read -r -a extra <<< "$APT_INSTALL_OPTIONS"
fi
log=$(mktemp)
trap 'rm -f "$log"' EXIT

# The last lines apt printed, as one annotation line.
tail_of_log() {
  tail -n "$1" "$log" | tr -d '\r' | sed -e ':a;N;$!ba;s/\n/%0A/g'
}

waits=(30 60 120 240 480 0)
use_archive
for attempt in 1 2 3 4 5 6; do
  # Attempts 4 to 6 use the Azure mirror, in case the main archive is what is down.
  if [ "$attempt" -eq 4 ]; then
    echo "::warning title=apt::the main archive failed three times; trying the Azure mirror"
    use_azure
  fi
  # pipefail: the attempt fails when apt does, and tee has finished the log by then.
  if { timeout 600 sudo apt-get update -q "${options[@]}" &&
       timeout 1200 sudo apt-get install -y -q "${options[@]}" "${extra[@]}" "$@"; } 2>&1 |
       tee "$log"; then
    exit 0
  fi
  sudo dpkg --configure -a >/dev/null 2>&1 || true
  wait=${waits[$((attempt - 1))]}
  if [ "$wait" -gt 0 ]; then
    echo "::warning title=apt::attempt $attempt failed; retrying in ${wait}s:%0A$(tail_of_log 4)"
    sleep "$wait"
  fi
done
echo "::error title=apt::the packages could not be installed in 6 attempts:%0A$(tail_of_log 15)"
exit 1
