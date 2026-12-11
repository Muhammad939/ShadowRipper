#!/bin/sh
# host_test.sh <host-binary>
#
# End-to-end test of the ripping engine on a normal computer. It builds a
# fake console filesystem (installed title mounted in pfsmnt, an unmounted
# title, an FPKG-style game folder and a raw .pkg), runs the payload built
# with -DSR_HOST_TEST, drives it through the real HTTP API, and then checks
# the dump with the system's own sha256 tool.
set -eu

bin="$1"
port="${SR_TEST_PORT:-18085}"
root="$(mktemp -d)"
cleanup() { [ -n "${pid:-}" ] && kill "$pid" 2>/dev/null || true; rm -rf "$root"; }
trap cleanup EXIT

if command -v sha256sum >/dev/null 2>&1; then SHACHECK="sha256sum -c --quiet"; else SHACHECK="shasum -a 256 -c --quiet"; fi

# --- fake console -----------------------------------------------------------
mkdir -p "$root/user/app/PPSA01234" "$root/user/app/PPSA09999" \
         "$root/pfsmnt/PPSA01234-app0/sce_sys" "$root/pfsmnt/PPSA01234-app0/data/sub dir" \
         "$root/appmeta/PPSA09999" "$root/games/MyFpkgGame/sce_sys" "$root/pkgs" "$root/usb0"

cat > "$root/pfsmnt/PPSA01234-app0/sce_sys/param.json" <<'EOF'
{"contentId":"UP0000-PPSA01234_00-TESTGAME00000000","contentVersion":"01.000.000",
 "localizedParameters":{"defaultLanguage":"en-US","en-US":{"titleName":"Test \"Retail\" Game"}},"titleId":"PPSA01234"}
EOF
head -c 5000000 /dev/urandom > "$root/pfsmnt/PPSA01234-app0/eboot.bin"
head -c 9000001 /dev/urandom > "$root/pfsmnt/PPSA01234-app0/data/sub dir/big.bin"
: > "$root/pfsmnt/PPSA01234-app0/data/empty.dat"
mkdir -p "$root/pfsmnt/PPSA01234-app0/data/emptydir"
ln -s eboot.bin "$root/pfsmnt/PPSA01234-app0/link-should-be-skipped"

echo '{"titleName":"Not Mounted Game","titleId":"PPSA09999"}' > "$root/appmeta/PPSA09999/param.json"

echo '{"titleId":"PPSA05555","titleName":"FPKG Folder Game","contentVersion":"01.010.000"}' \
  > "$root/games/MyFpkgGame/sce_sys/param.json"
head -c 300000 /dev/urandom > "$root/games/MyFpkgGame/eboot.bin"

printf '\177CNT' > "$root/pkgs/Some_Game.pkg"
head -c 2000000 /dev/urandom >> "$root/pkgs/Some_Game.pkg"

# --- run payload -------------------------------------------------------------
lport=$((port + 1))
SR_PIN=424242; export SR_PIN
SR_APP_ROOT="$root/user/app" SR_PFS_ROOT="$root/pfsmnt" SR_META_ROOT="$root/appmeta" \
SR_EXTRA_ROOTS="$root/games:$root/pkgs" SR_VOLUMES="$root/usb0" SR_PORT="$port" \
SR_PAYLOAD_DIR="$root/nopayloads" SR_LOADER_PORT="$lport" \
  "$bin" > "$root/payload.log" 2>&1 &
pid=$!

url="http://127.0.0.1:$port"
i=0
until curl -fs "$url/api/info" >/dev/null 2>&1; do
  i=$((i + 1)); [ $i -gt 50 ] && { echo "payload did not start"; cat "$root/payload.log"; exit 1; }
  sleep 0.1
done

fail() { echo "FAIL: $*"; echo "--- payload log"; cat "$root/payload.log"; exit 1; }

echo "== UI page"
curl -fs "$url/" | grep -q "<title>ShadowRipper</title>" || fail "UI page not served"

echo "== titles"
titles="$(curl -fs "$url/api/titles")"
echo "$titles"
echo "$titles" | grep -q '"name":"Test \\"Retail\\" Game"' || fail "retail title/name parse"
echo "$titles" | grep -q '"id":"PPSA09999"[^}]*"ready":false' || fail "unmounted title should not be ready"
echo "$titles" | grep -q '"id":"PPSA05555"[^}]*"kind":"folder"' || fail "fpkg folder"
echo "$titles" | grep -q '"kind":"pkg"[^}]*"pkg_magic":"7f434e54"' || fail "pkg file"

echo "== volumes"
curl -fs "$url/api/volumes" | grep -q '"exfat":true' || fail "volume"

echo "== POST without CSRF header is refused"
code="$(curl -s -o /dev/null -w '%{http_code}' -X POST "$url/api/rescan")"
[ "$code" = 403 ] || fail "expected 403, got $code"

echo "== start with a bad volume is refused"
echo "== POSTs need the PIN"
curl -s -X POST --data 'idx=0' "$url/api/rescan" | grep -q 'PIN required' || fail "POST without PIN accepted"
curl -s -X POST -H 'X-ShadowRipper: 1' --data 'idx=0' "$url/api/rescan" | grep -q 'Wrong PIN' || fail "wrong PIN accepted"
curl -s -X POST -H "X-ShadowRipper: $SR_PIN" "$url/api/rescan" | grep -q '"ok":true' || fail "right PIN refused"
curl -s -X POST -H "X-ShadowRipper: $SR_PIN" --data 'idx=0&volume=/etc' "$url/api/start" | grep -q '"ok":false' \
  || fail "bad volume accepted"

# indexes: find each by id from the titles JSON order
idx_of() { echo "$titles" | tr '{' '\n' | grep "\"id\":\"$1\"" | sed 's/.*"idx":\([0-9]*\).*/\1/' | head -n1; }
i_retail="$(idx_of PPSA01234)"; i_fpkg="$(idx_of PPSA05555)"; i_pkg="$(idx_of Some_Game)"

echo "== rip retail + fpkg folder + pkg file (indexes $i_retail,$i_fpkg,$i_pkg)"
curl -fs -X POST -H "X-ShadowRipper: $SR_PIN" \
  --data "idx=$i_retail,$i_fpkg,$i_pkg&volume=$root/usb0&verify=1" "$url/api/start" | grep -q '"ok":true' \
  || fail "start"

i=0
while :; do
  st="$(curl -fs "$url/api/status")"
  echo "$st" | grep -q '"busy":0' && break
  i=$((i + 1)); [ $i -gt 300 ] && fail "timeout"
  sleep 0.1
done
echo "$st"
echo "$st" | grep -q '"state":"done"' || fail "state not done"
[ "$(echo "$st" | grep -o '"status":"verified"' | wc -l | tr -d ' ')" = 3 ] || fail "expected 3 verified"
echo "$st" | grep -q '"pct":100.00' || fail "pct not 100"

games="$root/usb0/homebrew"; sr="$root/usb0/ShadowRipper"
find "$root/usb0" -maxdepth 3 | sort
[ -d "$games/PPSA01234" ] && [ -d "$games/PPSA05555" ] || fail "game folders not in homebrew/"
[ -f "$sr/pkg/Some_Game/Some_Game.pkg" ] || fail "pkg not in ShadowRipper/pkg"
[ -f "$games/PPSA01234/sce_sys/param.json" ] && [ -f "$games/PPSA01234/eboot.bin" ] || fail "game root layout (sce_sys + eboot.bin)"
[ ! -e "$games/PPSA01234.sha256" ] && [ ! -e "$games/PPSA01234/PPSA01234.sha256" ] || fail "manifest must live outside the game folder"
[ -z "$(ls -A "$sr/work")" ] || fail "work folder not empty after success"
[ "$(ls "$games" | wc -l | tr -d ' ')" = 2 ] || fail "homebrew/ should hold only the 2 game folders"
[ -d "$games/PPSA01234/data/emptydir" ] || fail "empty dir not recreated"
[ ! -e "$games/PPSA01234/link-should-be-skipped" ] || fail "symlink copied"

echo "== independent verification with the system sha256 tool"
for id in PPSA01234 PPSA05555; do
  (cd "$games/$id" && $SHACHECK "$sr/manifests/$id.sha256") || fail "manifest check $id"
done
(cd "$sr/pkg/Some_Game" && $SHACHECK "$sr/manifests/Some_Game.pkg.sha256") || fail "manifest check pkg"
cmp "$root/pfsmnt/PPSA01234-app0/data/sub dir/big.bin" "$games/PPSA01234/data/sub dir/big.bin" || fail "cmp"

echo "== re-rip of an existing dump is skipped, not overwritten"
curl -fs -X POST -H "X-ShadowRipper: $SR_PIN" --data "idx=$i_retail&volume=$root/usb0&verify=1" "$url/api/start" >/dev/null
i=0
while :; do
  st="$(curl -fs "$url/api/status")"
  echo "$st" | grep -q '"busy":0' && break
  i=$((i + 1)); [ $i -gt 100 ] && fail "timeout"
  sleep 0.1
done
echo "$st" | grep -q '"status":"skipped"' || fail "existing dump not skipped"

echo "== corruption is detected by the manifest"
printf 'X' | dd of="$games/PPSA01234/eboot.bin" bs=1 seek=100 conv=notrunc 2>/dev/null
if (cd "$games/PPSA01234" && $SHACHECK "$sr/manifests/PPSA01234.sha256" >/dev/null 2>&1); then fail "corruption not detected"; fi

echo "== async rescan and request limits"
curl -fs "$url/api/scan" | grep -q '"scanning":' || fail "/api/scan"
code="$(curl -s -o /dev/null -w '%{http_code}' "$url/api/dumps?volume=$(head -c 300 /dev/zero | tr '\0' a)")"
[ "$code" = 414 ] || fail "oversize query not refused (got $code)"

echo "== check a finished dump against its manifest"
vd="$root/usb0"
curl -fs -X POST -H "X-ShadowRipper: $SR_PIN" --data "volume=$vd&kind=homebrew&name=PPSA05555" "$url/api/verifydump" | grep -q '"ok":true' || fail "check not started"
i=0; until curl -fs "$url/api/verifydump" | grep -q '"running":false'; do i=$((i + 1)); [ $i -gt 100 ] && fail "check timeout"; sleep 0.1; done
curl -fs "$url/api/verifydump" | grep -q '"ok":true' || fail "intact dump reported bad"
# PPSA01234 was corrupted above: the check must say so and name the file
curl -fs -X POST -H "X-ShadowRipper: $SR_PIN" --data "volume=$vd&kind=homebrew&name=PPSA01234" "$url/api/verifydump" >/dev/null
i=0; until curl -fs "$url/api/verifydump" | grep -q '"running":false'; do i=$((i + 1)); [ $i -gt 100 ] && fail "check timeout"; sleep 0.1; done
res="$(curl -fs "$url/api/verifydump")"
echo "$res" | grep -q '"ok":false' && echo "$res" | grep -q 'eboot.bin' || fail "corrupted dump not caught: $res"

echo "== PS5Upload helper detection (port only)"
curl -fs "$url/api/helpers" | grep -q '"ps5upload":false' || fail "helper reported although nothing listens"

echo "== dumps API: list and delete"
dl="$(curl -fs "$url/api/dumps?volume=$root/usb0")"
echo "$dl" | grep -q '"kind":"homebrew","name":"PPSA05555"' || fail "homebrew dump not listed"
echo "$dl" | grep -q '"kind":"pkg","name":"Some_Game"' || fail "pkg dump not listed"
bad="$(curl -s -X POST -H "X-ShadowRipper: $SR_PIN" --data "volume=$root/usb0&kind=pkg&name=../homebrew" "$url/api/delete")"
echo "$bad" | grep -q '"ok":false' || fail "path traversal in delete accepted"
curl -fs -X POST -H "X-ShadowRipper: $SR_PIN" --data "volume=$root/usb0&kind=pkg&name=Some_Game" "$url/api/delete" | grep -q '"ok":true' || fail "pkg delete"
[ ! -e "$sr/pkg/Some_Game" ] && [ ! -e "$sr/manifests/Some_Game.pkg.sha256" ] || fail "pkg dump or its manifest left behind"

echo "== Stop & run another payload"
mkdir -p "$root/usb0/payloads"
head -c 7000 /dev/urandom > "$root/usb0/payloads/other.elf"
curl -fs "$url/api/payloads" | grep -q 'other.elf' || fail "payload not listed"
curl -s -X POST -H "X-ShadowRipper: $SR_PIN" --data-urlencode "path=/etc/passwd" "$url/api/runpayload" | grep -q '"ok":false' || fail "arbitrary path accepted"
curl -s -X POST -H "X-ShadowRipper: $SR_PIN" --data-urlencode "path=$root/usb0/payloads/other.elf" "$url/api/runpayload" | grep -q 'not reachable' || fail "missing loader not reported"
curl -fs "$url/api/info" >/dev/null || fail "payload stopped although the loader was missing"
python3 - "$lport" "$root/got" <<'PY' &
import socket, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", int(sys.argv[1]))); s.listen(2)
n = 0
while True:
    c, _ = s.accept()
    got = 0
    while True:
        d = c.recv(65536)
        if not d: break
        got += len(d)
    c.close()
    if got:
        open(sys.argv[2], "w").write(str(got)); break
PY
sleep 0.5
curl -fs -X POST -H "X-ShadowRipper: $SR_PIN" --data-urlencode "path=$root/usb0/payloads/other.elf" "$url/api/runpayload" | grep -q '"ok":true' || fail "run payload refused"
i=0; while kill -0 "$pid" 2>/dev/null; do i=$((i + 1)); [ $i -gt 50 ] && fail "payload did not stop"; sleep 0.1; done
sleep 0.3
[ "$(cat "$root/got" 2>/dev/null)" = 7000 ] || fail "loader did not receive the 7000-byte ELF"
wait "$pid" 2>/dev/null || true
pid=
echo
echo "ALL HOST TESTS PASSED"
