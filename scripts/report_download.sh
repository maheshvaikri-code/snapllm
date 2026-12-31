#!/usr/bin/env bash
# Says how large a download is and how long its build took, on the page of the run on GitHub.
# Usage: report_download.sh <download> <program>; STARTED is the time of the start in seconds
set -euo pipefail

DOWNLOAD="${1:?usage: report_download.sh <download> <program>}"
PROGRAM="${2:?usage: report_download.sh <download> <program>}"
LIMIT=2147483648  # Files of a release on GitHub must be smaller

bytes() { wc -c < "$1" | tr -d ' '; }
SIZE="$(bytes "$DOWNLOAD")"
{
  echo "| Download | Size | Program | Time |"
  echo "|---|---|---|---|"
  echo "| $(basename "$DOWNLOAD") | $((SIZE / 1000000)) MB | $(($(bytes "$PROGRAM") / 1000000)) MB | $((($(date +%s) - STARTED) / 60)) min |"
} | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"

if [ "$SIZE" -ge "$LIMIT" ]; then
  echo "$DOWNLOAD is too large for a release on GitHub (2 GB)" >&2
  exit 1
fi
