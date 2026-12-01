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

options=(-o Acquire::http::Timeout=30 -o Acquire::Retries=3 -o Acquire::ForceIPv4=true)
waits=(30 60 120 240 480 0)
use_archive
for attempt in 1 2 3 4 5 6; do
  # Attempts 4 to 6 use the Azure mirror, in case the main archive is what is down.
  if [ "$attempt" -eq 4 ]; then
    echo "::warning title=apt::the main archive failed three times; trying the Azure mirror"
    use_azure
  fi
  if timeout 600 sudo apt-get update -q "${options[@]}" &&
     timeout 1200 sudo apt-get install -y -q "${options[@]}" "$@"; then
    exit 0
  fi
  wait=${waits[$((attempt - 1))]}
  if [ "$wait" -gt 0 ]; then
    echo "::warning title=apt::attempt $attempt failed; retrying in ${wait}s"
    sleep "$wait"
  fi
done
echo "::error title=apt::the packages could not be installed in 6 attempts"
exit 1
