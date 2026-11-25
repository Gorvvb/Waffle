#!/usr/bin/env bash
# Linux counterpart of Setup.bat: installs prerequisites, generates Makefiles.
set -e
cd "$(dirname "$0")/.."
python3 Scripts/Setup.py
