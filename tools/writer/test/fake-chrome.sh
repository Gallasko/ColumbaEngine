#!/usr/bin/env bash
# A stand-in for headless Chrome in the writing tool's tests: writes "PNG" where --screenshot= says
for arg in "$@"; do
    case "$arg" in
        --screenshot=*) printf 'PNG' > "${arg#--screenshot=}" ;;
    esac
done
