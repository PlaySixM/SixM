#!/usr/bin/env bash
# A010 Linux end-to-end checks (the Linux counterpart of loopback.ps1, gameplay-demo.ps1 and
# discovery.ps1; Linux server hosts have no PowerShell).
#   linux-smoke.sh loopback <sixm-server> <sixm-client>
#   linux-smoke.sh gameplay <sixm-server> <sixm-client> <sixm-directory>
# Needs bash, curl, grep, sed. Prints LOOPBACK PASSED / GAMEPLAY PASSED or exits 1.
set -u
mode=$1 server=$2 client=$3 directory=${4:-}
run=$(mktemp -d "${TMPDIR:-/tmp}/sixm-linux-$mode-XXXXXX")
declare -A pids=()

cleanup() { for p in "${pids[@]}"; do kill -9 "$p" 2>/dev/null; done; }
trap cleanup EXIT
fail() { echo "FAILED: $* (logs in $run)"; exit 1; }
expect() { # why command...: the check passes when the command succeeds
    local why=$1; shift
    if "$@"; then echo "  [ ok ] $why"; else fail "$why"; fi
}
has() { [[ $1 == *"$2"* ]]; }
launch() { # name exe args...
    local name=$1; shift
    "$@" > "$run/$name.jsonl" 2> "$run/$name.err" &
    pids[$name]=$!
}
rows() { grep -h "\"event\":\"$2\"" "$run/$1.jsonl" 2>/dev/null; }
count() { rows "$1" "$2" | wc -l; }
await() { # name event [count] [ms] -> prints the last matching line
    local n=${3:-1} ms=${4:-10000} waited=0
    while (( waited < ms )); do
        if (( $(count "$1" "$2") >= n )); then rows "$1" "$2" | tail -1; return 0; fi
        sleep 0.05; waited=$((waited + 50))
    done
    fail "$1 missing $2"
}
field() { sed -n "s/.*\"$1\":\(\"[^\"]*\"\|[^,}]*\).*/\1/p" <<< "$2" | tr -d '"' | head -1; }
finish() { # name [timeout s]: waits for a process and requires exit code 0
    local p=${pids[$1]} t=${2:-30} i=0
    while kill -0 "$p" 2>/dev/null && (( i < t * 20 )); do sleep 0.05; i=$((i + 1)); done
    kill -0 "$p" 2>/dev/null && fail "$1 did not finish"
    wait "$p"; local rc=$?
    unset "pids[$1]"
    expect "$1 exit code 0 $(head -c 300 "$run/$1.err")" test "$rc" -eq 0
}
crash() { kill -9 "${pids[$1]}"; wait "${pids[$1]}" 2>/dev/null; unset "pids[$1]"; }
results() { rows "$1" result; }
result() { results "$1" | sed -n "$(($2 + 1))p"; }
sees() { (( $(rows "$1" remote | grep -c "\"entity\":$2[,}]") > 3 )); }
listing() { curl -s ${1:+-H "Authorization: Bearer $1"} "http://127.0.0.1:$dport/v1/servers"; }

if [[ $mode == loopback ]]; then
    echo 'loopback: one server, two clients see each other move'
    launch server "$server" --port 0 --diagnostics-ms 0 --run-ms 8000
    port=$(field port "$(await server listen)")
    launch a "$client" --port "$port" --duration-ms 3000
    launch b "$client" --port "$port" --duration-ms 3000
    finish a; finish b
    expect 'client a sees client b moving' sees a "$(field entity "$(await b active)")"
    expect 'client b sees client a moving' sees b "$(field entity "$(await a active)")"
    expect 'client a leaves gracefully' test "$(count a leaving)" -eq 1
    kill -TERM "${pids[server]}"
    finish server 10
    echo "LOOPBACK PASSED logs=$run"
    exit 0
fi

[[ $mode == gameplay ]] || fail "unknown mode $mode"
cp -r "$(dirname "$server")/data" "$run/data"
rm -rf "$run/data/state"
head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$run/reg.token"
head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$run/dev.token"
chmod 600 "$run"/*.token
dev=$(cat "$run/dev.token")

echo 'phase 0: synthetic logins are never served on a public address by accident'
"$server" --bind 0.0.0.0 --port 0 --data "$run/data" --run-ms 2000 > "$run/public.jsonl" 2> "$run/public.err"; rc=$?
expect 'public bind with synthetic authentication refused' test "$rc" -ne 0
expect 'the refusal explains why' grep -q 'anyone could log in as any player' "$run/public.err"
rm -rf "$run/data/state"

echo 'phase 1: directory and server with gameplay data (Lua resources, SQLite)'
launch directory "$directory" --port 0 --token-file "$run/reg.token" --dev-token-file "$run/dev.token" --expire-s 10
dport=$(field port "$(await directory listen)")
sed -i -e "s|^url = \"\"|url = \"http://127.0.0.1:$dport\"|" -e "s|^token_file = \"\"|token_file = \"$run/reg.token\"|" \
       -e 's|^heartbeat_s = .*|heartbeat_s = 5|' "$run/data/gameplay.toml"
launch server "$server" --port 0 --data "$run/data" --diagnostics-ms 500
ready=$(await server gameplay_ready)
expect 'five Lua resources started' test "$(field resources "$ready")" = 5
port=$(field port "$(await server listen)")
await server directory_registered > /dev/null
expect 'SQLite database created' test -n "$(find "$run/data/state" -name '*.db' -size +0 2>/dev/null)"

echo 'phase 2: status query and directory'
launch query "$client" --port "$port" --query 1 --timeout-ms 3000
finish query 10
st=$(await query status)
expect 'status: capacity 32, no players, protocol 1.2, gameplay, region' \
    test "$(field capacity "$st")/$(field players "$st")/$(field protocol "$st")/$(field gameplay "$st")/$(field region "$st")" = 32/0/1.2/true/local
expect 'the query did not join the game' test "$(count server join)" -eq 0
start=$(date +%s%N)
"$client" --host 10.255.255.1 --port "$port" --query 1 --timeout-ms 1500 > "$run/unreachable.jsonl" 2>&1; rc=$?
elapsed=$(( ($(date +%s%N) - start) / 1000000 ))
expect "unreachable server fails within the timeout ($elapsed ms)" test "$rc" -ne 0 -a "$elapsed" -lt 5000
expect 'synthetic-auth server is not in the public listing' has "$(listing)" '"servers":[]'
mine=$(listing "$dev")
expect 'dev token sees the private entry' has "$mine" "\"port\":$port"
expect 'the entry is private' has "$mine" '"visibility":"private"'
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"name":"rogue","port":1}' "http://127.0.0.1:$dport/v1/servers")
expect 'registration without the token is refused (401)' test "$code" = 401

echo 'phase 3: two players, money, items, anti-cheat'
launch bob "$client" --port "$port" --login synthetic:bob --commands 'balance;duty courier' --duration-ms 60000
bobActive=$(await bob active)
bobSession=$(field session "$bobActive"); bobEntity=$(field entity "$bobActive")
expect 'bob logged in and plays Bob' has "$(await bob login)" 'playing Bob'
for probe in 1 2 3; do
    launch "probe$probe" "$client" --port "$port" --query 1 --timeout-ms 3000
    finish "probe$probe" 10
    expect "probe $probe still sees Bob" test "$(field players "$(await "probe$probe" status)")" -eq 1
done
launch alice "$client" --port "$port" --login synthetic:alice --duration-ms 2500 \
    --commands "balance;deposit 5000;pay $bobSession 1500 k1;pay $bobSession 1500 k1;buy water 2;inventory;script stop all;pay $bobSession 999999999 k2;help"
finish alice
expect 'alice logged in (character created on first login)' has "$(await alice login)" 'playing Alice'
expect 'starting cash 100.00' has "$(result alice 0)" 'cash\":10000'
expect 'alice pays bob 15.00' has "$(result alice 2)" 'replayed\":false'
expect 'the same request again is not paid twice' has "$(result alice 3)" 'replayed\":true'
expect 'items bought and in the inventory' has "$(result alice 5)" 'water\":2'
expect 'anti-cheat: admin command refused to a player' has "$(result alice 6)" 'unknown command'
expect 'anti-cheat: overspending refused' grep -qE 'insufficient-funds|amount-limit' <<< "$(result alice 7)"
expect 'alice sees bob moving' sees alice "$bobEntity"
for _ in $(seq 200); do rows bob notice | grep -q 'received 15.00 USD' && break; sleep 0.05; done
wallets=$(rows alice notice | grep 'wallet.changed')
expect "HUD: the active character's wallet is sent at login" has "$(head -1 <<< "$wallets")" 'cash\":100,\"bank\":0'
expect 'HUD: the wallet is refreshed after a shop purchase' has "$(tail -1 <<< "$wallets")" 'cash\":47,\"bank\":35'
expect 'bob is notified of exactly one payment' test "$(rows bob notice | grep -c 'received 15.00 USD')" -eq 1
launch dup "$client" --port "$port" --login synthetic:bob --duration-ms 300
finish dup
expect 'a second login of bob is refused' has "$(await dup login)" duplicate
spam=$(printf 'balance;%.0s' {1..25}); spam=${spam%;}
launch carol "$client" --port "$port" --login synthetic:carol --commands "$spam" --duration-ms 300
finish carol
expect 'command flood is rate limited' test "$(results carol | grep -c rate-limited)" -gt 0
launch intruder "$client" --port "$port" --login not-a-credential --duration-ms 1500
finish intruder
expect 'an invalid credential is refused' has "$(await intruder login)" '"ok":false'
sleep 6
expect 'heartbeat reports the player count' has "$(listing "$dev")" '"players":1'

echo 'phase 4: bob loses his connection, then the server crashes (SIGKILL)'
sleep 0.6
crash bob
for _ in $(seq 200); do
    rows server cleanup | grep -q "\"session\":$bobSession," && break
    sleep 0.05
done
expect 'real disconnect releases Bob once' test "$(rows server cleanup | grep -c "\"session\":$bobSession,")" -eq 1
expect 'probes never run player cleanup' test "$(rows server cleanup | grep -c '"session":0,')" -eq 0
window=$(rows server net_stats | tail -1)
total=$(field tick_max_us "$window")
parts=0
for phase in world views population output; do
    cost=$(field "slowest_${phase}_us" "$window")
    [[ $cost =~ ^[0-9]+$ ]] || fail "missing phase cost for $phase"
    parts=$((parts + cost))
done
expect 'phase costs describe the same slow tick (rounded to us)' test "$total" -gt 0 -a "$parts" -ge "$((total - 2))" -a "$parts" -le "$((total + 2))"
sleep 0.3
expect 'two players were playing at the same time' test "$(rows server server_stats | grep -c '"clients_playing":[2-9]')" -gt 0
expect 'diagnostics report the resident memory' test "$(rows server server_stats | grep -c '"working_set_bytes":[0-9]')" -gt 0
crash server

echo 'phase 5: restart; saved state is back; SIGTERM stops it gracefully'
launch server2 "$server" --port 0 --data "$run/data" --diagnostics-ms 0
ready2=$(await server2 gameplay_ready)
expect "bob's suspended session was recovered after the crash" test "$(field recovered_sessions "$ready2")" = 1
port2=$(field port "$(await server2 listen)")
await server2 directory_registered > /dev/null
launch bob2 "$client" --port "$port2" --login synthetic:bob --commands balance --duration-ms 500
finish bob2
expect 'bob resumes the same character' has "$(await bob2 login)" 'session resumed'
expect 'bob still has the payment' has "$(result bob2 0)" 'bank\":1500'
launch alice2 "$client" --port "$port2" --login synthetic:alice --commands 'balance;inventory;characters;character-create Alina;character-select Alice' --duration-ms 1500
finish alice2
expect "alice's bank balance persisted (SQLite)" has "$(result alice2 0)" 'bank\":3500'
expect "alice's cash persisted" has "$(result alice2 0)" 'cash\":4700'
expect "alice's items persisted" has "$(result alice2 1)" 'water\":2'
wallets2=$(rows alice2 notice | grep 'wallet.changed')
expect 'HUD: selecting a new character shows its own wallet' has "$(tail -2 <<< "$wallets2" | head -1)" 'cash\":100,\"bank\":0'
expect "HUD: switching back shows Alice's wallet again" has "$(tail -1 <<< "$wallets2")" 'cash\":47,\"bank\":35'
kill -TERM "${pids[server2]}"
finish server2 15
expect 'SIGTERM: the server removed its directory entry' test "$(count server2 directory_unregistered)" -eq 1
expect 'SIGTERM: graceful shutdown ran (anti-cheat summary written)' test "$(count server2 anticheat)" -eq 1
lst=$(listing "$dev")
expect 'the gracefully stopped server is no longer listed' test "${lst/\"port\":$port2/}" = "$lst"
expect 'the crashed server is still listed until it expires' has "$lst" "\"port\":$port"
sleep 11
expect 'the crashed server expired from the directory' has "$(listing "$dev")" '"servers":[]'
expect 'directory logged the expiry' test "$(count directory expired)" -eq 1
kill -TERM "${pids[directory]}"
finish directory 5
echo "GAMEPLAY PASSED logs=$run"
