#!/bin/sh
# Run every checked-in conformance suite and fixture validator.
#
# Usage:
#   [TEYRA=/path/to/teyra] tools/conformance_all.sh [--jobs N]
#       [--receipt-dir PATH] [--work-dir PATH] [--keep-work]
#
# Suites run in a bounded process pool. Each suite gets a private work tree
# with its own .teyra build cache and dist directory, so concurrent suites do
# not share the compiler build lock or overwrite one another's artifacts. The
# checked-in tools remain read-only: the runner copies only the suite entry
# file and links the source trees it may import.
#
# --jobs N      Run at most N suites concurrently. 0 (the default) selects the
#               number of online CPUs capped at 4. The maximum is 64.
# --receipt-dir Keep the detailed JSON receipts in PATH and write a merged
#               receipts.json there in suite order.
# --work-dir    Use PATH as the private build root. It must be new or empty and
#               is kept for inspection.
# --keep-work   Keep the automatically created private build root.
#
# Child stdout and stderr are captured and replayed in declared suite order, so
# the console summary and exit status do not depend on scheduling. A failure
# stops new suites from starting; already running suites finish and are
# collected. Exit 0 means every suite passed or reported only declared known
# failures. A missing manifest, malformed receipt, undeclared failure or
# unexpected pass fails the run.
set -u

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root" || exit 2
teyra=${TEYRA:-"$root/bin/teyra"}

usage() {
    echo "usage: tools/conformance_all.sh [--jobs N] [--receipt-dir PATH]" >&2
    echo "       [--work-dir PATH] [--keep-work]" >&2
}

jobs_value=""
receipt_dir=""
work_dir=""
keep_work=0
while [ "$#" -gt 0 ]; do
    case $1 in
        --jobs)
            if [ "$#" -lt 2 ]; then
                echo "conformance: --jobs needs a count" >&2
                exit 2
            fi
            jobs_value=$2
            shift 2
            ;;
        --receipt-dir)
            if [ "$#" -lt 2 ]; then
                echo "conformance: --receipt-dir needs a path" >&2
                exit 2
            fi
            receipt_dir=$2
            shift 2
            ;;
        --work-dir)
            if [ "$#" -lt 2 ]; then
                echo "conformance: --work-dir needs a path" >&2
                exit 2
            fi
            work_dir=$2
            shift 2
            ;;
        --keep-work)
            keep_work=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "conformance: unknown argument $1" >&2
            usage
            exit 2
            ;;
    esac
done

if [ ! -x "$teyra" ]; then
    echo "conformance: compiler is not executable: $teyra" >&2
    exit 2
fi

suites="json http1 http2 protobuf sql-plan unicode memory-spec"
set -- $suites
suite_count=$#

suite_name() {
    case $1 in
        0) echo json ;;
        1) echo http1 ;;
        2) echo http2 ;;
        3) echo protobuf ;;
        4) echo sql-plan ;;
        5) echo unicode ;;
        6) echo memory-spec ;;
        *) return 1 ;;
    esac
}

positive_count() {
    case $1 in
        ''|*[!0-9]*) return 1 ;;
    esac
    value=$(expr "$1" + 0 2>/dev/null) || return 1
    echo "$value"
}

default_jobs() {
    count=""
    if command -v getconf >/dev/null 2>&1; then
        count=$(getconf _NPROCESSORS_ONLN 2>/dev/null || true)
    fi
    if [ -z "$count" ] && command -v sysctl >/dev/null 2>&1; then
        count=$(sysctl -n hw.ncpu 2>/dev/null || true)
    fi
    count=$(positive_count "$count" 2>/dev/null || true)
    if [ -z "$count" ] || [ "$count" -lt 1 ]; then
        count=4
    fi
    if [ "$count" -gt 4 ]; then
        count=4
    fi
    echo "$count"
}

jobs=$(default_jobs)
if [ -n "$jobs_value" ]; then
    jobs=$(positive_count "$jobs_value" 2>/dev/null || true)
    if [ -z "$jobs" ]; then
        echo "conformance: --jobs needs a positive integer" >&2
        exit 2
    fi
    if [ "$jobs" -eq 0 ]; then
        jobs=$(default_jobs)
    fi
    if [ "$jobs" -gt 64 ]; then
        echo "conformance: --jobs exceeds its maximum of 64" >&2
        exit 2
    fi
fi
if [ "$jobs" -gt "$suite_count" ]; then
    jobs=$suite_count
fi

launched=""
running=""
work=""
own_work=0
own_receipts=0
keep_work_root=$keep_work

count_words() {
    set -- $1
    echo $#
}

kill_tree() {
    parent=$1
    if command -v pgrep >/dev/null 2>&1; then
        for child_pid in $(pgrep -P "$parent" 2>/dev/null || true); do
            kill_tree "$child_pid"
        done
    fi
    kill "$parent" 2>/dev/null || true
}

cleanup() {
    status=$?
    trap - EXIT HUP INT TERM
    for index in $running; do
        eval "child_pid=\$pid_$index"
        kill_tree "$child_pid"
    done
    for index in $launched; do
        eval "child_pid=\$pid_$index"
        wait "$child_pid" 2>/dev/null || true
    done
    if [ "$own_work" -eq 1 ] && [ "$keep_work_root" -eq 0 ]; then
        rm -rf "$work"
    fi
    if [ "$own_receipts" -eq 1 ]; then
        rm -rf "$receipt_dir"
    fi
    exit "$status"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

if [ -n "$receipt_dir" ]; then
    mkdir -p "$receipt_dir" || exit 2
else
    receipt_dir=$(mktemp -d "${TMPDIR:-/tmp}/teyra-conformance.XXXXXX") || exit 2
    own_receipts=1
fi

if [ -n "$work_dir" ]; then
    case $work_dir in
        /*) ;;
        *) work_dir=$root/$work_dir ;;
    esac
    if [ -e "$work_dir" ]; then
        if [ ! -d "$work_dir" ] || [ -n "$(ls -A "$work_dir" 2>/dev/null)" ]; then
            echo "conformance: --work-dir must be new or empty: $work_dir" >&2
            exit 2
        fi
    else
        mkdir -p "$work_dir" || exit 2
    fi
    work=$work_dir
else
    work=$(mktemp -d "${TMPDIR:-/tmp}/teyra-conformance-work.XXXXXX") || exit 2
    own_work=1
fi

prepare_suite() {
    name=$1
    folder=$work/$name
    mkdir -p "$folder/tools" || return 1
    case $name in
        json) script=conformance.te ;;
        http1) script=http1_conformance.te ;;
        http2) script=http2_conformance.te ;;
        protobuf) script=protobuf_conformance.te ;;
        sql-plan) script=sql_plan_conformance.te ;;
        unicode) script=unicode_conformance.te ;;
        memory-spec) script=memory_spec_fixtures.te ;;
        *) return 1 ;;
    esac
    cp "$root/tools/$script" "$folder/tools/$script" || return 1
    # Relative module imports such as ../std/protobuf/struct.te resolve inside
    # the private tree. Source roots are linked, never copied or modified.
    for resource in compiler std runtime extensions native tests docs fixtures third_party; do
        if [ -e "$root/$resource" ] && [ ! -e "$folder/$resource" ]; then
            ln -s "$root/$resource" "$folder/$resource" || return 1
        fi
    done
    return 0
}

run_suite() {
    name=$1
    folder=$work/$name
    case $name in
        json) script=conformance.te; set -- --manifest tests/conformance/manifest.json ;;
        http1) script=http1_conformance.te; set -- --manifest tests/conformance/http1/manifest.json ;;
        http2) script=http2_conformance.te; set -- --manifest tests/conformance/http2/manifest.json ;;
        protobuf) script=protobuf_conformance.te; set -- --manifest tests/conformance/protobuf/manifest.json ;;
        sql-plan) script=sql_plan_conformance.te; set -- --manifest tests/conformance/sql-plan/manifest.json ;;
        unicode) script=unicode_conformance.te; set -- --manifest tests/conformance/unicode-manifest.json ;;
        memory-spec) script=memory_spec_fixtures.te; set -- --root "$root" ;;
        *) return 1 ;;
    esac
    if [ "$name" != memory-spec ]; then
        set -- "$@" --receipt "$receipt_dir/$name.json"
    fi
    "$teyra" run "$folder/tools/$script" -- "$@" >"$folder/stdout" 2>"$folder/stderr"
    printf '%s\n' "$?" >"$folder/status"
}

index=0
while [ "$index" -lt "$suite_count" ]; do
    name=$(suite_name "$index")
    prepare_suite "$name" || {
        echo "conformance: cannot prepare the $name suite" >&2
        exit 2
    }
    index=$((index + 1))
done

# Validate the receipt as a JSON object and reject truncated or concatenated
# output. The field values themselves are checked by the shell below.
receipt_is_json_object() {
    awk -v file="$1" '
        BEGIN {
            text = ""
            while ((getline line < file) > 0) { text = text line "\n" }
            close(file)
            count = length(text)
            depth = 0; square = 0; quoted = 0; escaped = 0; bad = 0
            for (position = 1; position <= count; position += 1) {
                unit = substr(text, position, 1)
                if (quoted) {
                    if (escaped) { escaped = 0 }
                    else if (unit == "\\") { escaped = 1 }
                    else if (unit == "\"") { quoted = 0 }
                } else if (unit == "\"") { quoted = 1 }
                else if (unit == "{") { depth += 1 }
                else if (unit == "}") { depth -= 1; if (depth < 0) bad = 1 }
                else if (unit == "[") { square += 1 }
                else if (unit == "]") { square -= 1; if (square < 0) bad = 1 }
            }
            if (quoted || escaped || depth != 0 || square != 0) { bad = 1 }
            start = 1
            while (start <= count && substr(text, start, 1) ~ /[ \t\r\n]/) { start += 1 }
            finish = count
            while (finish >= 1 && substr(text, finish, 1) ~ /[ \t\r\n]/) { finish -= 1 }
            if (start > finish || substr(text, start, 1) != "{" || substr(text, finish, 1) != "}") { bad = 1 }
            exit bad
        }
    '
}

receipt_status() {
    grep -o '"status":"[a-z-]*"' "$1" 2>/dev/null | head -n 1 | sed 's/.*"status":"//; s/"$//'
}

receipt_number() {
    grep -o "\"$2\":[0-9][0-9]*" "$1" 2>/dev/null | head -n 1 | sed 's/.*://'
}

is_uint() {
    case $1 in
        ''|*[!0-9]*) return 1 ;;
    esac
    return 0
}

failures=""
failure_count=0
run_failed=0
sum_total=0
sum_passed=0
sum_failed=0
sum_known=0
sum_unexpected=0

check_receipt() {
    name=$1
    folder=$work/$name
    path=$receipt_dir/$name.json
    status=$(cat "$folder/status" 2>/dev/null || echo missing)
    problem=""

    if [ "$name" = memory-spec ]; then
        if [ "$status" != 0 ]; then
            problem="exit $status"
        elif ! grep -Eq '^memory spec fixtures: [0-9][0-9]* reject, [0-9][0-9]* accept$' "$folder/stdout"; then
            problem="malformed output"
        else
            negative=$(sed -n 's/^memory spec fixtures: \([0-9][0-9]*\) reject, \([0-9][0-9]*\) accept$/\1/p' "$folder/stdout")
            positive=$(sed -n 's/^memory spec fixtures: \([0-9][0-9]*\) reject, \([0-9][0-9]*\) accept$/\2/p' "$folder/stdout")
            suite_total=$((negative + positive))
            sum_total=$((sum_total + suite_total))
            sum_passed=$((sum_passed + suite_total))
        fi
    elif [ ! -s "$path" ]; then
        if [ "$status" = 0 ]; then
            problem="missing receipt"
        else
            problem="exit $status"
        fi
    elif ! receipt_is_json_object "$path"; then
        problem="malformed receipt"
    else
        receipt_state=$(receipt_status "$path")
        total=$(receipt_number "$path" total)
        passed=$(receipt_number "$path" passed)
        failed=$(receipt_number "$path" failed)
        known=$(receipt_number "$path" known_failing)
        unexpected=$(receipt_number "$path" unexpected_pass)
        if ! is_uint "$total" || ! is_uint "$passed" || ! is_uint "$failed" ||
           ! is_uint "$known" || ! is_uint "$unexpected"; then
            problem="malformed receipt"
        elif [ $((passed + failed + known + unexpected)) -ne "$total" ]; then
            problem="malformed receipt"
        elif [ "$unexpected" -ne 0 ]; then
            problem="unexpected-pass"
        elif [ "$failed" -ne 0 ]; then
            problem="failed"
        elif [ "$status" != 0 ]; then
            problem="exit $status"
        else
            case $receipt_state in
                pass)
                    if [ "$known" -ne 0 ] || [ "$failed" -ne 0 ] || [ "$unexpected" -ne 0 ]; then
                        problem="receipt-status"
                    fi
                    ;;
                pass-with-known-failures)
                    if [ "$known" -eq 0 ] || [ "$failed" -ne 0 ] || [ "$unexpected" -ne 0 ]; then
                        problem="receipt-status"
                    fi
                    ;;
                fail)
                    problem="receipt-status"
                    ;;
                *)
                    problem="malformed receipt"
                    ;;
            esac
        fi
        if [ -z "$problem" ]; then
            sum_total=$((sum_total + total))
            sum_passed=$((sum_passed + passed))
            sum_failed=$((sum_failed + failed))
            sum_known=$((sum_known + known))
            sum_unexpected=$((sum_unexpected + unexpected))
        fi
    fi

    if [ -n "$problem" ]; then
        failures="$failures $name($problem)"
        failure_count=$((failure_count + 1))
    fi
}

next=0
while :; do
    if [ "$run_failed" -eq 0 ]; then
        while [ "$(count_words "$running")" -lt "$jobs" ] && [ "$next" -lt "$suite_count" ]; do
            name=$(suite_name "$next")
            run_suite "$name" &
            pid=$!
            eval "pid_$next=$pid"
            launched="$launched $next"
            running="$running $next"
            next=$((next + 1))
        done
    fi
    if [ -z "$running" ]; then
        break
    fi
    still=""
    progressed=0
    for index in $running; do
        name=$(suite_name "$index")
        if [ -f "$work/$name/status" ]; then
            eval "pid=\$pid_$index"
            wait "$pid" 2>/dev/null || true
            progressed=1
            status=$(cat "$work/$name/status" 2>/dev/null || echo missing)
            if [ "$status" != 0 ]; then
                run_failed=1
            fi
        else
            still="$still $index"
        fi
    done
    running=$still
    if [ "$progressed" -eq 0 ]; then
        sleep 0.05
    fi
done

index=0
while [ "$index" -lt "$suite_count" ]; do
    name=$(suite_name "$index")
    folder=$work/$name
    echo "== $name =="
    if [ -f "$folder/stdout" ]; then
        cat "$folder/stdout"
    fi
    if [ -f "$folder/stderr" ]; then
        cat "$folder/stderr" >&2
    fi
    if [ ! -f "$folder/status" ]; then
        echo "not run (stopped after an earlier failure)"
    fi
    echo
    index=$((index + 1))
done

# Re-check receipt consistency now that every launched suite has finished.
# check_receipt records each failure once and covers unexpected passes, count
# mismatches and truncated receipts.
index=0
while [ "$index" -lt "$suite_count" ]; do
    name=$(suite_name "$index")
    if [ -f "$work/$name/status" ]; then
        check_receipt "$name"
    fi
    index=$((index + 1))
done

merged=$receipt_dir/receipts.json
merged_tmp=$receipt_dir/.receipts.json.$$
if [ "$failure_count" -eq 0 ] && [ "$sum_failed" -eq 0 ] && [ "$sum_unexpected" -eq 0 ]; then
    overall=pass
    if [ "$sum_known" -gt 0 ]; then
        overall=pass-with-known-failures
    fi
else
    overall=fail
fi
{
    printf '{"version":1,"status":"%s","receipts":[' "$overall"
    first=1
    index=0
    while [ "$index" -lt "$suite_count" ]; do
        name=$(suite_name "$index")
        path=$receipt_dir/$name.json
        if [ -s "$path" ] && receipt_is_json_object "$path"; then
            if [ "$first" -eq 0 ]; then
                printf ','
            fi
            tr -d '\n' <"$path"
            first=0
        fi
        index=$((index + 1))
    done
    printf ']}\n'
} >"$merged_tmp" && mv "$merged_tmp" "$merged"

if [ "$failure_count" -ne 0 ]; then
    echo "conformance: failed:$failures" >&2
    exit 1
fi
if [ "$overall" = fail ]; then
    echo "conformance: failed" >&2
    exit 1
fi
if [ "$overall" = pass-with-known-failures ]; then
    echo "conformance: all suites passed with $sum_known declared known failures"
else
    echo "conformance: all suites passed"
fi
echo "receipts: $receipt_dir"
if [ "$own_work" -eq 1 ] && [ "$keep_work_root" -eq 1 ]; then
    echo "work: $work"
fi
