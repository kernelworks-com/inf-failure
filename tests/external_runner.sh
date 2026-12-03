#!/bin/sh
# Test runner for inf-failure reduce-external, invoked as: sh external_runner.sh MODE [ARGS...] CANDIDATE
# The candidate file is always the last argument; the exit code is the verdict.
for candidate; do :; done
mode=$1
case $mode in
  pair)  # the target failure needs both needle lines
    grep -q needle-a "$candidate" && grep -q needle-b "$candidate" && exit 0
    exit 1 ;;
  mixed)  # needle-a alone is a different failure, needle-b alone an invalid case
    if grep -q needle-a "$candidate"; then
      grep -q needle-b "$candidate" && exit 0
      exit 2
    fi
    grep -q needle-b "$candidate" && exit 3
    exit 1 ;;
  exit)
    exit "$2" ;;
  signal)
    kill -KILL $$ ;;
  sleep)  # a child in the same process group writes MARKER unless it is killed too
    (sleep 2; : > "$2") &
    sleep 30
    exit 0 ;;
  flaky)  # succeeds for the first two trials only, counted in COUNTER
    count=$(cat "$2" 2>/dev/null || echo 0)
    count=$((count + 1))
    echo "$count" > "$2"
    [ "$count" -le 2 ] && exit 0
    exit 1 ;;
  record)  # writes the target, the arguments after OUT, and the candidate's content to OUT
    out=$2
    shift 2
    {
      printf 'target=%s\n' "$INF_FAILURE_TARGET"
      printf 'argc=%s\n' "$#"
      for arg; do printf 'arg=%s\n' "$arg"; done
      printf 'content='
      cat "$candidate"
    } > "$out"
    echo runner-stdout-noise
    echo runner-stderr-noise >&2
    exit 0 ;;
esac
exit 99
