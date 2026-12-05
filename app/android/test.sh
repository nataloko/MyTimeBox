#!/usr/bin/env bash
# Run the unit tests inside the divoom-app container.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
distrobox enter divoom-app -- bash -lc "cd '$here' && JAVA_HOME=/usr/lib/jvm/java-25-openjdk ./gradlew --console=plain testDebugUnitTest"
