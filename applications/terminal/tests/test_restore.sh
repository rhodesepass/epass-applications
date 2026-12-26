#!/bin/sh
set -eu
script=$(dirname "$0")/../serial-session.sh
cleanup=$(sed -n '/^wait_role()/,/^trap .* EXIT$/p' "$script")
save=$(sed -n '/^reply=$(usbaioctl status)/,/^host=1$/p' "$script")
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cd "$dir"

run_case() (
    state=$1 func=$2 fault=$3
    power=. mode=mode role_state=role child= owned_modules= boost=1 detached=0 host=0
    polls=0
    sleep() { polls=$((polls + 1)); [ "$polls" -lt 70 ] || exit 8; }
    logger() { :; }
    grep() { [ "$fault" != role ]; }
    usbaioctl() {
        if [ "$1" = status ]; then
            echo "state=$state func=$func"
        else
            echo "$*" >>calls
            [ "$1:$fault" != resume:resume ]
        fi
    }
    fail() { exit 9; }
    eval "$cleanup"
    eval "$save"
    if [ "$fault" = power ]; then power=./missing; fi
    exit 0
)

verify() {
    rm -f mode bmc_control calls
    code=0
    run_case "$1" "$2" "$3" || code=$?
    [ "$code" = "$4" ] && [ "$(cat calls)" = "$(printf '%b' "$5")" ] || exit 1
    if [ "$3" = power ]; then
        [ ! -e mode ]
    else
        [ "$(cat bmc_control)" = otg-off ] && [ "$(cat mode)" = peripheral ] || exit 1
    fi
}

verify READY mtp none 0 'none\nselect mtp'
verify GREETER greeter none 0 'none\nresume'
verify RETRYING - none 0 'none\nresume'
verify NONE - none 0 none
verify READY mtp role 3 none
verify READY mtp power 3 none
verify RETRYING - resume 3 'none\nresume'
