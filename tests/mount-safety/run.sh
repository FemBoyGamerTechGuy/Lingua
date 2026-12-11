#!/usr/bin/env bash
# mount-safety-test.sh — verify build-iso.sh's mount cleanup logic with REAL mounts.
# Runs inside: unshare --user --map-root-user --mount --pid --fork
set -uo pipefail   # NOT -e: we are testing failure paths deliberately

SCRIPT="$(cd "$(dirname "$0")/../.." && pwd)/scripts/build-iso.sh"

# scratch space: mktemp -d (never write into a predictable shared path) and
# an EXIT trap that unmounts anything we left behind and removes the dir.
MTDIR="$(mktemp -d /tmp/lingua-mt.XXXXXX)" || { echo "mktemp failed"; exit 2; }

# NEVER use the repo's build/live-root / iso-root here: the tests below
# rm -rf "$WORK" on purpose, and an earlier version of this script wiped
# the real live root (forcing a full debootstrap) when run on the host.
WORK="${MTDIR}/live-root"
STAGE="${MTDIR}/iso-root"   # mirror the real script's vars, but isolated
CACHE="${MTDIR}/cache"
OUT_ISO="${MTDIR}/out.iso"
export CACHE OUT_ISO

cleanup() {
    local m
    for m in $(findmnt -rn -o TARGET 2>/dev/null | grep -F "${MTDIR}/"); do
        /bin/umount "$m" 2>/dev/null || true
    done
    rm -rf "$MTDIR"
}
trap cleanup EXIT
PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); echo "  ok: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  FAIL: $1"; }

# ---- pull the REAL functions + traps out of build-iso.sh (die, mounts_under,
# ---- cleanup_mounts, assert_unmounted, push_mount) exactly as shipped
extract() {
    sed -n '/^die()/,/^}/p' "$SCRIPT"
    sed -n '/^CHROOT_MOUNTS=/p' "$SCRIPT"
    sed -n '/^push_mount()/,/^}/p' "$SCRIPT"
    sed -n '/^mounts_under()/,/^}/p' "$SCRIPT"
    sed -n '/^cleanup_mounts()/,/^}/p' "$SCRIPT"
    sed -n '/^fix_ownership()/,/^}/p' "$SCRIPT"
    sed -n '/^assert_unmounted()/,/^}/p' "$SCRIPT"
    sed -n "/^trap 'rc=/p" "$SCRIPT"
    sed -n '/^trap .exit 130. INT/p' "$SCRIPT"
    sed -n '/^trap .exit 143. TERM/p' "$SCRIPT"
}
extract > ${MTDIR}/functions.sh || { echo "cannot extract"; exit 2; }
grep -q "^cleanup_mounts()" ${MTDIR}/functions.sh || { echo "extract incomplete"; exit 2; }

echo "== T1: forced failure AFTER mounts -> EXIT trap unmounts everything =="
rm -rf "$WORK"; mkdir -p "$WORK/proc" "$WORK/lib/modules" "$WORK/x"
mkdir -p ${MTDIR}/modules-src; echo mod > ${MTDIR}/modules-src/a.ko
( export STAGE WORK
  source ${MTDIR}/functions.sh   # the real vars for the guard functions
  mount --bind ${MTDIR}/modules-src "$WORK/proc"         && push_mount "$WORK/proc"
  mount --bind ${MTDIR}/modules-src "$WORK/lib/modules" && push_mount "$WORK/lib/modules"
  mount --bind ${MTDIR}/modules-src "$WORK/x"           && push_mount "$WORK/x"
  mountpoint -q "$WORK/proc" && mountpoint -q "$WORK/lib/modules" && mountpoint -q "$WORK/x" \
      && echo "  (3 mounts are up)" || echo "  (mount setup FAILED - test invalid)"
  die "simulated failure after mounts" ) ; rc=$?
[[ $rc -eq 1 ]] && ok "died with rc=1" || bad "expected rc=1, got $rc"
n=$(findmnt -rn -o TARGET | grep -cF "$WORK/")
[[ $n -eq 0 ]] && ok "nothing stays mounted under \$WORK ($n)" || bad "$n mounts still up: $(findmnt -rn -o TARGET | grep -F "$WORK/")"
[[ -d "$WORK/proc" ]] && ok "WORK tree still on disk (rm not run, --one-file-system not needed)" || bad "WORK tree vanished?"

echo
echo "== T3: umount ORDER is reverse (wrapper logs the order) =="
rm -rf "$WORK"; mkdir -p "$WORK/proc" "$WORK/lib/modules" "$WORK/x"
mkdir -p ${MTDIR}/bin
cat > ${MTDIR}/bin/umount <<W
#!/bin/bash
echo "\$*" >> ${MTDIR}/order.log
exec /bin/umount "\$@"
W
chmod +x ${MTDIR}/bin/umount
rm -f ${MTDIR}/order.log
( export STAGE WORK
  source ${MTDIR}/functions.sh
  PATH=${MTDIR}/bin:$PATH
  mount --bind ${MTDIR}/modules-src "$WORK/proc"        && push_mount "$WORK/proc"
  mount --bind ${MTDIR}/modules-src "$WORK/lib/modules" && push_mount "$WORK/lib/modules"
  mount --bind ${MTDIR}/modules-src "$WORK/x"           && push_mount "$WORK/x"
  die "order test" )
O=$(cat ${MTDIR}/order.log)
first=$(echo "$O" | head -1); last=$(echo "$O" | tail -1)
[[ "$first" == *"/x" ]] && ok "first unmount = ${first} (last mounted, reverse order)" || bad "first was: $first"
[[ "$last"  == *"/proc" ]] && ok "last unmount = ${last} (first mounted)" || bad "last was: $last"
[[ $(echo "$O" | wc -l) -eq 3 ]] && ok "exactly 3 umounts" || bad "expected 3 umounts, got $(echo "$O" | wc -l)"

echo
echo "== T4: loud failure when a umount fails (busy mount held by a process) =="
rm -rf "$WORK"; mkdir -p "$WORK/proc" "$WORK/lib/modules" "$WORK/x"
mkdir -p ${MTDIR}/bin-fail
cat > ${MTDIR}/bin-fail/umount <<'W'
#!/bin/bash
echo "umount: simulated EBUSY: $*" >&2
exit 1
W
chmod +x ${MTDIR}/bin-fail/umount
( export STAGE WORK
  source ${MTDIR}/functions.sh
  mount --bind ${MTDIR}/modules-src "$WORK/x" && push_mount "$WORK/x"
  export PATH=${MTDIR}/bin-fail:$PATH  # sabotage umount so it fails (simulates EBUSY)
  die "busy-mount test" ) 2>${MTDIR}/loud.log; rc=$?
grep -q "FAILED" ${MTDIR}/loud.log && ok "loud '!!! umount ... FAILED' message present" || { bad "no loud failure message"; cat ${MTDIR}/loud.log; }
grep -q "MOUNT CLEANUP FAILED" ${MTDIR}/loud.log && ok "summary 'MOUNT CLEANUP FAILED' present" || bad "missing cleanup-failed summary"
# T4's mounts are DELIBERATELY left behind (umount was sabotaged) — clean them
# with the real umount so T5 starts from a clean slate:
/bin/umount "$WORK/x" 2>/dev/null || /bin/umount -l "$WORK/x"
mountpoint -q "$WORK/x" && bad "T4 leftover could not be cleaned" || ok "T4 leftover cleaned with real umount"

echo
echo "== T5: assert_unmounted refuses to delete a mounted tree =="
rm -rf "$WORK"; mkdir -p "$WORK/x"
( export STAGE WORK
  source ${MTDIR}/functions.sh
  mount --bind ${MTDIR}/modules-src "$WORK/x"
  assert_unmounted "$WORK" "live userspace" ) 2>${MTDIR}/guard.log; rc=$?
[[ $rc -eq 1 ]] && ok "abort rc=1 while mounted" || bad "rc=$rc, guard did not abort"
grep -q "refusing to delete" ${MTDIR}/guard.log && ok "clear 'refusing to delete' message" || bad "guard message unclear"
# and after unmounting, the guard passes:
( export STAGE WORK
  source ${MTDIR}/functions.sh
  assert_unmounted "$WORK" "live userspace" ) && ok "guard passes once unmounted" || bad "guard false-positive after unmount"
umount "$WORK/x"

echo
echo "== T6: cleanup catches mounts NOT on the stack (debootstrap leftovers) =="
rm -rf "$WORK"; mkdir -p "$WORK/x"
mount --bind ${MTDIR}/modules-src "$WORK/x"     # NOT pushed — simulates a leftover
( export STAGE WORK
  source ${MTDIR}/functions.sh
  cleanup_mounts ) 2>${MTDIR}/sweep.log; rc=$?
[[ $rc -eq 0 ]] && ok "sweep unmounted the leftover (rc=0)" || bad "sweep failed rc=$rc"
mountpoint -q "$WORK/x" && bad "leftover still mounted" || ok "leftover is gone"

echo
echo "== T7: --one-file-system semantics: rm -rf --one-file-system will NOT cross a mount =="
rm -rf "$WORK"; mkdir -p "$WORK/deep/under"
mount --bind ${MTDIR}/modules-src "$WORK/deep/under"
rm -rf --one-file-system "$WORK"; rc=$?
mountpoint -q "$WORK/deep/under" && ok "mountpoint survived the --one-file-system rm (rc=$rc: rm refuses rmdir of the busy mount)" || bad "rm removed the mountpoint dir"
# KNOWN GNU rm SEMANTICS (verified): --one-file-system detects mounts by DEVICE NUMBER;
# a bind mount shares the source st_dev, so rm DELETES CONTENT THROUGH the bind and only
# refuses the final rmdir. The findmnt assert_unmounted guard is therefore the primary
# protection in build-iso.sh; --one-file-system is the backstop. Both are in place.
umount "$WORK/deep/under"; rm -rf "$WORK"

echo
echo "=================================================="
echo "PASS=$PASS FAIL=$FAIL"
exit $((FAIL>0 ? 1 : 0))
