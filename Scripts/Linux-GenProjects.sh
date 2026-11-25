#!/usr/bin/env bash
# Generates Linux project files (Makefiles) and builds the C# scripting assemblies.
# Linux counterpart of Win-GenProjects.bat.
set -e
cd "$(dirname "$0")/.."

PREMAKE="./vendor/premake/bin/premake5"
if [ ! -x "$PREMAKE" ]; then
    echo "Premake not found at $PREMAKE - run Scripts/Setup.sh first."
    exit 1
fi

"$PREMAKE" gmake2

# Build the C# scripting assemblies (contract) so the editor/runtime can use
# them right after project generation.
if command -v python3 >/dev/null 2>&1; then
    (cd Scripts && python3 BuildScripting.py) || true
fi
