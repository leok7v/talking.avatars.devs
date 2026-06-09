#!/bin/sh
# Refresh config/version.xcconfig with the date-based version scheme (same as
# md.too): MARKETING_VERSION = YY.MM.DD (the public/marketing version),
# CURRENT_PROJECT_VERSION = YYMMDD.HHMM in UTC (the unique build number). Run
# before an App Store archive/upload so each build gets a fresh build number.
set -e
cd "$(dirname "$0")/.."
mk=$(date -u +%y.%m.%d)
cp=$(date -u +%y%m%d.%H%M)
cat > config/version.xcconfig <<XC
// version.xcconfig — committed. Refreshed by config/version.sh.
// MARKETING_VERSION is YY.MM.DD; CURRENT_PROJECT_VERSION is YYMMDD.HHMM (UTC).
#include "platform.xcconfig"
MARKETING_VERSION = $mk
CURRENT_PROJECT_VERSION = $cp
XC
echo "version.xcconfig -> MARKETING $mk  BUILD $cp"
