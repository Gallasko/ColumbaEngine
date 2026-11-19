#!/usr/bin/env bash
# A stand-in for headless Chrome in the writing tool's tests: writes "PNG" where --screenshot= says,
# and makes its profile folder where --user-data-dir= says, as Chrome does
for arg in "$@"; do
    case "$arg" in
        --screenshot=*) printf 'PNG' > "${arg#--screenshot=}" ;;
        --user-data-dir=*) mkdir -p "${arg#--user-data-dir=}/Default" ;;
    esac
done
