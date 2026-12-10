#!/usr/bin/env bash
# preflight-kernel-test.sh — exercise build-kernel.sh's preflight() in isolation.
# This harness is HERMETIC: it simulates the missing tools/headers itself
# instead of assuming the host lacks them (the real build host has them all).
set -u

PF_SRC="$(cd "$(dirname "$0")/../.." && pwd)/scripts/build-kernel.sh"
extract() {
    sed -n '/^# ---------------------------------------------------------------- preflight/,/^preflight() {/p' "$PF_SRC" | head -n -1
    sed -n '/^preflight() {/,/^}/p' "$PF_SRC"
}
extract > /tmp/pf.sh
grep -q "^preflight() {" /tmp/pf.sh || { echo "extract failed"; exit 2; }

PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); echo "  ok: $1"; }
bad() { FAIL=$((FAIL+1)); echo "  FAIL: $1"; }

echo "== T1: simulated host missing the kernel-only tools + libelf headers =="
# hermetic host: base tools fake-pass, the five kernel-only tools absent, and
# a gcc that accepts <openssl/ssl.h> but rejects <libelf.h>/<gelf.h>.
rm -rf /tmp/pf-t1 /tmp/pf-t1bin && mkdir -p /tmp/pf-t1bin
for t in curl xz tar make perl python3 rsync; do
    printf '#!/bin/sh\nexit 0\n' > /tmp/pf-t1bin/$t && chmod +x /tmp/pf-t1bin/$t
done
cat > /tmp/pf-t1bin/gcc <<'EOF'
#!/bin/sh
# pretend libelf is missing; openssl (and everything else) compiles fine
case " $* " in
*" -fsyntax-only "*)
    input="$(/bin/cat)"
    case "$input" in
    *gelf.h*|*libelf.h*) exit 1 ;;
    *) exit 0 ;;
    esac
    ;;
esac
exec /usr/bin/gcc "$@"
EOF
chmod +x /tmp/pf-t1bin/gcc
( export PATH=/tmp/pf-t1bin
  source /tmp/pf.sh; preflight ) >/tmp/t1.log 2>&1; rc=$?
[[ $rc -eq 1 ]] && ok "rc=1: simulated host lacks kernel tools, preflight catches it" || bad "rc=$rc on a tool-less host?"
for tool in flex bison bc cpio kmod; do
    grep -q "missing host tool: ${tool}\$" /tmp/t1.log && ok "reports ${tool}" || bad "did not report ${tool}"
done
grep -q "libelf headers not usable" /tmp/t1.log && ok "libelf correctly reported missing" || bad "libelf miss not caught"
grep -q "libssl headers not usable" /tmp/t1.log && bad "libssl FALSELY reported missing (fake gcc accepts it)" || ok "libssl not falsely flagged"
grep -q "apt install" /tmp/t1.log && ok "Debian-family line printed (detected from os-release)" || bad "no apt line"

echo
echo "== T2: all tools hidden — every tool reported + all 4 distro lines =="
mkdir -p /tmp/emptybin
( export PATH=/tmp/emptybin
  source /tmp/pf.sh; preflight ) >/tmp/t2.log 2>&1; rc=$?
[[ $rc -eq 1 ]] && ok "fails with hidden tools" || bad "rc=$rc"
for tool in curl xz tar flex bison bc gcc make perl python3 cpio kmod rsync; do
    grep -q "missing host tool: ${tool}\$" /tmp/t2.log && ok "reports ${tool}" || bad "did not report ${tool}"
done
for line in "apt install" "pacman -S" "dnf install" "xbps-install"; do
    grep -q "$line" /tmp/t2.log && ok "shows '$line' line" || bad "missing '$line' install line"
done
grep -q "libssl-dev libelf-dev" /tmp/t2.log && ok "Debian line names the dev headers" || bad "Debian line wrong"

echo
echo "== T3: os-release family detection — each family prints ITS line first =="
for fam in debian arch fedora void; do
    case $fam in
        debian) want="apt install" ;;
        arch)   want="pacman -S" ;;
        fedora) want="dnf install" ;;
        void)   want="xbps-install" ;;
    esac
    mkdir -p /tmp/pf-$fam/etc
    echo "ID=$fam" > /tmp/pf-$fam/etc/os-release
    /usr/bin/sed "s|/etc/os-release|/tmp/pf-$fam/etc/os-release|g" /tmp/pf.sh > /tmp/pf-$fam/pf.sh
    ( export PATH=/tmp/emptybin
      source /tmp/pf-$fam/pf.sh; preflight ) >/tmp/t3-$fam.log 2>&1
    first=$(grep -A1 "install the missing" /tmp/t3-$fam.log | /usr/bin/tail -1)
    [[ "$first" == *"$want"* ]] && ok "$fam: first install line is '$want'" \
        || { bad "$fam: first line was '$first'"; /usr/bin/cat /tmp/t3-$fam.log; }
done

echo
echo "== T4: header probe really invokes the compiler =="
rm -f /tmp/gccwrap.log
mkdir -p /tmp/gccwrap
printf '#!/bin/sh\necho "GCC-PROBED $*" >> /tmp/gccwrap.log\nexec /usr/bin/gcc "$@"\n' > /tmp/gccwrap/gcc
chmod +x /tmp/gccwrap/gcc
( export PATH=/tmp/gccwrap:/usr/bin:/bin
  source /tmp/pf.sh; preflight ) >/tmp/t4.log 2>&1
grep -q "GCC-PROBED -fsyntax-only" /tmp/gccwrap.log 2>/dev/null \
    && ok "header probe really compiles with gcc" || { bad "probe never called gcc"; /usr/bin/cat /tmp/gccwrap.log 2>/dev/null; }

echo
echo "== T5: compiler that ALWAYS fails -> BOTH header complaints =="
mkdir -p /tmp/ccfail
printf '#!/bin/sh\nexit 1\n' > /tmp/ccfail/gcc && chmod +x /tmp/ccfail/gcc
mkdir -p /tmp/faketools                                   # fake-pass all the plain tools
for t in curl xz tar flex bison bc make perl python3 cpio kmod rsync; do
    printf '#!/bin/sh\nexit 0\n' > /tmp/faketools/$t && chmod +x /tmp/faketools/$t
done
( export PATH=/tmp/ccfail:/tmp/faketools:/usr/bin:/bin
  source /tmp/pf.sh; preflight ) >/tmp/t5.log 2>&1; rc=$?
[[ $rc -eq 1 ]] && ok "rc=1 when headers cannot be compiled" || bad "rc=$rc"
grep -q "libssl headers not usable" /tmp/t5.log && ok "libssl complaint printed" || bad "no libssl complaint"
grep -q "libelf headers not usable" /tmp/t5.log && ok "libelf complaint printed" || bad "no libelf complaint"

echo
echo "== T6: everything fake-passes (tools + headers) -> PREFLIGHT OK =="
mkdir -p /tmp/ccok
printf '#!/bin/sh\ncase " $* " in *" -fsyntax-only "*) exit 0;; esac\nexec /usr/bin/gcc "$@"\n' > /tmp/ccok/gcc
chmod +x /tmp/ccok/gcc
( export PATH=/tmp/ccok:/tmp/faketools:/usr/bin:/bin
  source /tmp/pf.sh; preflight ) >/tmp/t6.log 2>&1; rc=$?
[[ $rc -eq 0 ]] && ok "rc=0: all-pass host gets the green light" || { bad "rc=$rc"; /usr/bin/cat /tmp/t6.log; }
grep -q "host tools + libssl/libelf headers OK" /tmp/t6.log && ok "OK message printed" || bad "missing OK message"

echo
echo "==============================="
echo "PASS=$PASS FAIL=$FAIL"
exit $((FAIL>0 ? 1 : 0))
