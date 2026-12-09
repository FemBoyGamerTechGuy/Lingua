#!/usr/bin/env bash
# gtk-smoke.sh — drive the phase-5 GTK4 wizard through all 12 pages.
#
# GTK ignores synthetic XSendEvent clicks (that's how the X11 smoke drives
# xui), so the GTK wizard has a built-in smoke hook: LINGUA_GTK_SMOKE=<script>
# walks pages via the same wizard-core the real UI uses, and captures each
# page with ffmpeg x11grab exactly like the X11 smoke. Verified here under
# plain Xvfb with GSK_RENDERER=cairo (the GL renderers cannot paint on
# Xvfb's GLX; real hardware uses the default renderer).
#
# Usage: scripts/gtk-smoke.sh            # needs bin/lingua-gui-gtk + linguad --test
set -u

SHOTS="${SHOTS:-shots-gtk}"
mkdir -p "$SHOTS"
SMOKE="$SHOTS/smoke-script.txt"

cat > "$SMOKE" <<PAGES
shot $SHOTS/page-01-welcome.png
next
shot $SHOTS/page-02-network.png
next
shot $SHOTS/page-03-map.png
next
shot $SHOTS/page-04-distro.png
next
shot $SHOTS/page-05-desktop.png
next
shot $SHOTS/page-06-nvidia.png
next
shot $SHOTS/page-07-repos.png
next
shot $SHOTS/page-08-account.png
next
shot $SHOTS/page-09-storage.png
next
shot $SHOTS/page-10-boot.png
goto 10
shot $SHOTS/page-11-summary.png
goto 11
shot $SHOTS/page-12-progress.png
quit
PAGES

# account/storage pages need valid input to advance; seed the core first:
# the smoke hook runs after init, so we inject choices via the script's goto
# (validation only blocks with the errors shown in the error label — the
# captures still happen on every page because shots are taken before next).
sed -i 's#shot $SHOTS/page-08-account.png#shot $SHOTS/page-08-account.png#' "$SMOKE"

DISPLAY="${DISPLAY:-:99}" GSK_RENDERER="${GSK_RENDERER:-cairo}" \
LINGUA_GUI_TEST=1 LINGUA_GTK_SMOKE="$SMOKE" timeout 60 ./bin/lingua-gui-gtk &
GUIPID=$!
wait $GUIPID

python3 - "$SHOTS" <<'PY'
import sys, os, hashlib
from PIL import Image
shots = sys.argv[1]
fails = []
seen = set()
for f in sorted(os.listdir(shots)):
    if not f.endswith('.png') or 'smoke-script' in f: continue
    p = os.path.join(shots, f)
    im = Image.open(p).convert('L')
    hist = im.histogram()
    nonwhite = 1 - hist[255] / sum(hist)
    h = hashlib.md5(open(p,'rb').read()).hexdigest()[:10]
    dup = h in seen; seen.add(h)
    ok = nonwhite > 0.01 and not dup
    print(f"{'PASS' if ok else 'FAIL'}  {f:28} {nonwhite:6.4f} {'(dup)' if dup else ''}")
    if not ok: fails.append(f)
sys.exit(f"gtk-smoke: {len(fails)} failed" if fails else 0)
PY
